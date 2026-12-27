#include "ModCatalog.h"
#include "minecraft/mod/LocalModParseTask.h"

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

bool available(const QDir &mods, const QString &name)
{
    return validFilename(name) && !mods.exists(name) && !mods.exists(name + ".disabled");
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

QString replaceMods(const QDir &mods, const QStringList &old, const QString &staged, const QString &name)
{
    const auto jar = name.endsWith(".disabled") ? name.left(name.size() - 9) : name;
    if (!validFilename(jar))
        return QObject::tr("Invalid filename: %1").arg(name);
    for (const auto &existing : {jar, jar + ".disabled"}) {
        if (mods.exists(existing) && !old.contains(existing, Qt::CaseInsensitive))
            return QObject::tr("%1 already exists.").arg(existing);
    }
    QTemporaryDir backup(QDir::cleanPath(mods.absoluteFilePath("../.mod-backup-XXXXXX")));
    if (!backup.isValid())
        return QObject::tr("Could not create a temporary folder.");
    const QDir saved(backup.path());
    QStringList moved;
    for (const auto &file : old) {
        if (!QFile::rename(mods.filePath(file), saved.filePath(file)))
            break;
        moved.append(file);
    }
    if (moved.size() == old.size() && QFile::rename(staged, mods.filePath(name)))
        return {};
    for (const auto &file : moved) {
        if (!QFile::rename(saved.filePath(file), mods.filePath(file))) {
            backup.setAutoRemove(false);
            return QObject::tr("Could not restore %1. A copy is in %2").arg(file, backup.path());
        }
    }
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
