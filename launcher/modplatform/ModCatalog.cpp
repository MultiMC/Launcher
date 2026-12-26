#include "ModCatalog.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrlQuery>

namespace ModCatalog {

static const QString ftbIndex = "https://maven.ftb.dev/api/maven/details/releases/dev/ftb/mods/";
static const QString ftbFiles = "https://maven.ftb.dev/releases/dev/ftb/mods/";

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

static QString jsonParameter(const QJsonArray &array)
{
    return QString::fromLatin1(QUrl::toPercentEncoding(QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact))));
}

QUrl Catalog::searchUrl(const QString &query, int offset) const
{
    if (source == Source::FTB)
        return QUrl(ftbIndex);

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

static QStringList directories(const QJsonDocument &document)
{
    static const QRegularExpression safeName("^[a-zA-Z0-9][a-zA-Z0-9._+-]*$");
    QStringList names;
    for (const auto &entry : document.object().value("files").toArray()) {
        auto file = entry.toObject();
        auto name = file.value("name").toString();
        if (file.value("type") == "DIRECTORY" && safeName.match(name).hasMatch())
            names.append(name);
    }
    return names;
}

QList<Project> Catalog::projects(const QJsonDocument &document, const QString &query) const
{
    QList<Project> results;
    if (source == Source::FTB) {
        const auto suffix = "-" + loader;
        for (const auto &id : directories(document)) {
            if (!id.startsWith("ftb-") || !id.endsWith(suffix))
                continue;
            auto words = id.left(id.size() - suffix.size()).split('-');
            words[0] = "FTB";
            for (auto &word : words) {
                if (!word.isEmpty())
                    word[0] = word[0].toUpper();
            }
            auto title = words.join(' ');
            if (title.contains(query, Qt::CaseInsensitive) || id.contains(query, Qt::CaseInsensitive))
                results.append(Project{id, title, id});
        }
        return results;
    }

    static const QRegularExpression projectId("^[a-zA-Z0-9]+$");
    for (const auto &entry : document.object().value("hits").toArray()) {
        auto hit = entry.toObject();
        auto id = hit.value("project_id").toString();
        if (projectId.match(id).hasMatch() && hit.value("project_type") == "mod" && hit.value("client_side") != "unsupported")
            results.append(Project{id, hit.value("title").toString(), hit.value("description").toString()});
    }
    return results;
}

QUrl Catalog::versionsUrl(const QString &id) const
{
    if (source == Source::FTB)
        return QUrl(ftbIndex + id);

    QUrl url("https://api.modrinth.com/v2/project/" + id + "/version");
    QUrlQuery params;
    params.addQueryItem("loaders", jsonParameter({loader}));
    params.addQueryItem("game_versions", jsonParameter({minecraft}));
    params.addQueryItem("include_changelog", "false");
    url.setQuery(params);
    return url;
}

static QString ftbVersionPrefix(const QString &minecraft)
{
    static const QRegularExpression legacy(R"(^1\.(\d{2})(?:\.(\d{1,2}))?$)");
    auto match = legacy.match(minecraft);
    if (match.hasMatch())
        return match.captured(1) + match.captured(2).rightJustified(2, '0') + ".";
    static const QRegularExpression current(R"(^(\d{2}\.\d+)(?:\.\d+)?$)");
    match = current.match(minecraft);
    return match.hasMatch() ? match.captured(1) + "." : QString();
}

QList<Release> Catalog::releases(const QJsonDocument &document, const QString &id) const
{
    QList<Release> results;
    if (source == Source::FTB) {
        const auto prefix = ftbVersionPrefix(minecraft);
        if (prefix.isEmpty())
            return results;
        for (const auto &version : directories(document)) {
            if (!version.startsWith(prefix))
                continue;
            auto filename = id + "-" + version + ".jar";
            results.prepend(Release{version, filename, QUrl(ftbFiles + id + "/" + version + "/" + filename), {}, {}, 0});
        }
        return results;
    }

    for (const auto &entry : document.array()) {
        auto version = entry.toObject();
        if (version.value("project_id") != id || !version.value("game_versions").toArray().contains(minecraft)
            || !version.value("loaders").toArray().contains(loader))
            continue;
        auto files = version.value("files").toArray();
        if (files.isEmpty())
            continue;
        auto file = files.first().toObject();
        for (const auto &item : files) {
            if (item.toObject().value("primary").toBool()) {
                file = item.toObject();
                break;
            }
        }
        auto name = file.value("filename").toString();
        QUrl url(file.value("url").toString(), QUrl::StrictMode);
        auto hash = parseSha512(file.value("hashes").toObject().value("sha512").toString().toLatin1());
        if (!validFilename(name) || hash.isEmpty() || !url.isValid() || url.scheme() != "https" || url.host() != "cdn.modrinth.com")
            continue;
        int required = 0;
        for (const auto &dep : version.value("dependencies").toArray()) {
            if (dep.toObject().value("dependency_type") == "required")
                ++required;
        }
        auto label = version.value("version_number").toString() + " (" + version.value("version_type").toString() + ")";
        results.append(Release{label, name, url, hash, version.value("id").toString(), required});
    }
    return results;
}

}
