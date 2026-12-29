#include "ModCatalog.h"
#include "minecraft/mod/LocalModParseTask.h"
#include "modplatform/modrinth/ModrinthPackManifest.h"
#include "Exception.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QUrlQuery>

namespace ModCatalog {

QByteArray parseSha512(const QByteArray &text)
{
    auto hex = text.trimmed().toLower();
    auto digest = QByteArray::fromHex(hex);
    return digest.size() == 64 && digest.toHex() == hex ? digest : QByteArray();
}

QString installedFile(const QDir &mods, qint64 size, const QByteArray &sha512)
{
    const auto files = mods.entryInfoList({"*.jar", "*.jar.disabled"}, QDir::Files | QDir::NoSymLinks);
    for (const auto &entry : files) {
        if (entry.size() != size)
            continue;
        QFile file(entry.filePath());
        QCryptographicHash hash(QCryptographicHash::Sha512);
        if (file.open(QIODevice::ReadOnly) && hash.addData(&file) && hash.result() == sha512)
            return entry.fileName();
    }
    return {};
}

static bool validFilename(const QString &name)
{
    static const QRegularExpression invalid(R"([/\\:*?"<>|\x00-\x1f])");
    return name.size() > 4 && !name.startsWith('.') && name.endsWith(".jar", Qt::CaseInsensitive)
        && !name.contains(invalid);
}

static bool occupied(const QString &path)
{
    const QFileInfo info(path);
    return info.exists() || info.isSymLink();
}

bool available(const QDir &mods, const QString &name)
{
    return validFilename(name) && !occupied(mods.filePath(name)) && !occupied(mods.filePath(name + ".disabled"));
}

QString modId(const QFileInfo &jar)
{
    LocalModParseTask task(0, Mod::MOD_ZIPFILE, jar);
    task.run();
    const auto details = task.result()->details;
    return details ? details->mod_id : QString();
}

QMultiMap<QString, QString> enabledMods(const QDir &mods)
{
    QMultiMap<QString, QString> files;
    for (const auto &entry : mods.entryInfoList({"*.jar"}, QDir::Files)) {
        const auto id = modId(entry);
        if (!id.isEmpty())
            files.insert(id, entry.fileName());
    }
    return files;
}

static bool regularFile(const QString &path)
{
    const QFileInfo info(path);
    return info.isFile() && !info.isSymLink();
}

InstallPlan planInstall(const QDir &mods, const QString &staged, const Release &release)
{
    const auto existing = installedFile(mods, QFileInfo(staged).size(), release.sha512);
    if (!existing.isEmpty())
        return {{}, QObject::tr("Already installed as %1.").arg(existing)};
    const auto id = modId(QFileInfo(staged));
    Originals originals;
    if (!id.isEmpty()) {
        for (const auto &name : enabledMods(mods).values(id)) {
            const auto path = mods.filePath(name);
            if (!regularFile(path))
                return {{}, QObject::tr("Cannot replace a linked or missing mod: %1").arg(name)};
            try {
                originals.insert(name, Modrinth::sha512(path));
            } catch (const Exception &e) {
                return {{}, e.cause()};
            }
            if (modId(QFileInfo(path)) != id)
                return {{}, QObject::tr("The file changed: %1").arg(name)};
        }
    }
    if (!available(mods, release.filename)) {
        const QFileInfo target(mods.filePath(release.filename));
        bool replacingTarget = false;
        for (auto it = originals.cbegin(); it != originals.cend(); ++it)
            replacingTarget |= target == QFileInfo(mods.filePath(it.key()));
        if (!replacingTarget || target.isSymLink() || occupied(target.filePath() + ".disabled"))
            return {{}, QObject::tr("Another file already uses the name %1.").arg(release.filename)};
    }
    return {originals, {}};
}

QString replaceMods(const QDir &mods, const Originals &old, const QString &staged, const Release &release,
                    const std::atomic_bool &cancelled)
{
    if (!validFilename(release.filename))
        return QObject::tr("Invalid filename: %1").arg(release.filename);
    const bool disabled = old.size() == 1 && old.cbegin().key().endsWith(".disabled");
    const auto name = release.filename + (disabled ? ".disabled" : "");
    if (!regularFile(staged))
        return QObject::tr("The downloaded file is missing.");
    // The download may have been sitting in staging during a prompt or
    // while other updates were downloading. Recheck it before moving any mods.
    try {
        if (Modrinth::sha512(staged) != QString::fromLatin1(release.sha512.toHex()))
            return QObject::tr("The downloaded file changed: %1").arg(name);
    } catch (const Exception &e) {
        return e.cause();
    }
    for (auto it = old.cbegin(); it != old.cend(); ++it) {
        const auto file = it.key();
        if (QFileInfo(file).fileName() != file || !regularFile(mods.filePath(file)))
            return QObject::tr("The file changed: %1").arg(file);
    }
    QTemporaryDir backup(QDir::cleanPath(mods.absoluteFilePath("../.mod-backup-XXXXXX")));
    if (!backup.isValid())
        return QObject::tr("Could not create a temporary folder.");
    // Never let recursive cleanup delete something substituted for a JAR.
    backup.setAutoRemove(false);
    const QDir saved(backup.path());
    QStringList moved;
    QString error;
    for (auto it = old.cbegin(); it != old.cend(); ++it) {
        const auto file = it.key();
        const auto path = saved.filePath(file);
        if (cancelled || !QFile::rename(mods.filePath(file), path))
            break;
        moved.append(file);
        // Check the actual file we took out of service, closing the gap
        // between the confirmation prompt and the rename.
        try {
            if (!regularFile(path) || Modrinth::sha512(path) != it.value())
                error = QObject::tr("The file changed: %1").arg(file);
        } catch (const Exception &e) {
            error = e.cause();
        }
        if (!error.isEmpty())
            break;
    }
    if (!cancelled && error.isEmpty() && moved.size() == old.size() && available(mods, release.filename)
        && QFile::rename(staged, mods.filePath(name))) {
        for (const auto &file : moved)
            QFile::remove(saved.filePath(file));
        QDir().rmdir(saved.path());
        return {};
    }
    QStringList unrestored;
    for (const auto &file : moved) {
        if (occupied(mods.filePath(file)) || !QFile::rename(saved.filePath(file), mods.filePath(file)))
            unrestored.append(file);
    }
    if (!unrestored.isEmpty())
        return QObject::tr("Could not restore %1. A copy is in %2").arg(unrestored.join(", "), backup.path());
    QDir().rmdir(saved.path());
    if (!error.isEmpty())
        return error;
    return QObject::tr("Could not replace the file. It may be in use.");
}

static QString jsonParameter(const QJsonArray &array)
{
    return QString::fromLatin1(QUrl::toPercentEncoding(QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact))));
}

QUrl Catalog::searchUrl(const QString &query, int offset) const
{
    QUrl url("https://api.modrinth.com/v2/search");
    QUrlQuery params;
    params.addQueryItem("query", QString::fromLatin1(QUrl::toPercentEncoding(query)));
    params.addQueryItem("facets", jsonParameter({ QJsonArray{"project_type:mod"}, QJsonArray{"versions:" + minecraft},
                                                QJsonArray{"categories:" + loader}, QJsonArray{"client_side!=unsupported"} }));
    params.addQueryItem("offset", QString::number(offset));
    params.addQueryItem("limit", "25");
    url.setQuery(params);
    return url;
}

static QUrl modrinthImage(const QJsonValue &value)
{
    QUrl url(value.toString(), QUrl::StrictMode);
    if (url.isValid() && url.scheme() == "https" && url.host() == "cdn.modrinth.com" && url.path().startsWith("/data/"))
        return url;
    return {};
}

QList<Project> Catalog::projects(const QJsonDocument &document) const
{
    QList<Project> results;
    static const QRegularExpression projectId("^[a-zA-Z0-9]+$");
    for (const auto &entry : document.object().value("hits").toArray()) {
        auto hit = entry.toObject();
        auto id = hit.value("project_id").toString();
        if (!projectId.match(id).hasMatch() || hit.value("project_type") != "mod" || hit.value("client_side") == "unsupported")
            continue;
        QList<QUrl> gallery;
        auto images = hit.value("gallery").toArray();
        images.prepend(hit.value("featured_gallery"));
        for (const auto &image : images) {
            auto url = modrinthImage(image);
            if (!url.isEmpty() && !gallery.contains(url))
                gallery.append(url);
        }
        auto author = hit.value("organization").toString(hit.value("author").toString());
        results.append(Project{id, hit.value("title").toString(), hit.value("description").toString(), author,
                               hit.value("downloads").toVariant().toLongLong(), modrinthImage(hit.value("icon_url")), gallery});
    }
    return results;
}

QUrl Catalog::versionsUrl(const QString &id) const
{
    QUrl url("https://api.modrinth.com/v2/project/" + id + "/version");
    QUrlQuery params;
    params.addQueryItem("loaders", jsonParameter({loader}));
    params.addQueryItem("game_versions", jsonParameter({minecraft}));
    params.addQueryItem("include_changelog", "false");
    url.setQuery(params);
    return url;
}

QString Release::label() const
{
    return channel.isEmpty() ? version : version + " (" + channel + ")";
}

QJsonObject primaryFile(const QJsonObject &version)
{
    const auto files = version.value("files").toArray();
    for (const auto &item : files) {
        if (item.toObject().value("primary").toBool())
            return item.toObject();
    }
    return files.first().toObject();
}

nonstd::optional<Release> Catalog::release(const QJsonObject &version, const QString &id) const
{
    if (version.value("project_id") != id || !version.value("game_versions").toArray().contains(minecraft)
        || !version.value("loaders").toArray().contains(loader))
        return nonstd::nullopt;
    const auto file = primaryFile(version);
    const auto name = file.value("filename").toString();
    const QUrl url(file.value("url").toString(), QUrl::StrictMode);
    const auto hash = parseSha512(file.value("hashes").toObject().value("sha512").toString().toLatin1());
    if (!validFilename(name) || hash.isEmpty() || !url.isValid() || url.scheme() != "https" || url.host() != "cdn.modrinth.com")
        return nonstd::nullopt;
    int required = 0;
    for (const auto &dep : version.value("dependencies").toArray()) {
        if (dep.toObject().value("dependency_type") == "required")
            ++required;
    }
    return Release{version.value("version_number").toString(), name, url, hash, version.value("id").toString(), required,
                   version.value("version_type").toString()};
}

QList<Release> Catalog::releases(const QJsonDocument &document, const QString &id) const
{
    QList<Release> results;
    for (const auto &entry : document.array()) {
        if (const auto match = release(entry.toObject(), id))
            results.append(*match);
    }
    return results;
}

}
