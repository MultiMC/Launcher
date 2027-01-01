#include "ModIdentification.h"

#include "Application.h"
#include "Json.h"
#include "ModrinthPackManifest.h"
#include <QFutureWatcher>
#include <QtConcurrentRun>

namespace Modrinth {

static const QString cachePath = "cache/ModrinthPacks/sha512.json";

Identities cachedIdentities()
{
    Identities matches;
    QFile file(cachePath);
    if (!file.open(QIODevice::ReadOnly))
        return matches;
    auto data = QJsonDocument::fromJson(file.readAll()).object();
    for (auto it = data.begin(); it != data.end(); ++it) {
        const auto item = it.value().toObject();
        Identity id{item.value("project").toString(), item.value("id").toString(),
                    item.value("version").toString(), item.value("title").toString()};
        if (!id.projectId.isEmpty() && !id.versionId.isEmpty())
            matches.insert(it.key(), id);
    }
    return matches;
}

static void writeIdentities(const Identities &identities)
{
    QJsonObject cache;
    for (auto it = identities.begin(); it != identities.end(); ++it) {
        cache.insert(it.key(), QJsonObject{{"project", it->projectId}, {"id", it->versionId},
                                           {"version", it->version}, {"title", it->title}});
    }
    try {
        Json::write(cache, cachePath);
    } catch (const Exception &e) {
        qWarning() << "Could not save the mod lookup cache:" << e.cause();
    }
}

void rememberIdentities(const Identities &added)
{
    if (added.isEmpty())
        return;
    auto identities = cachedIdentities();
    for (auto it = added.begin(); it != added.end(); ++it)
        identities.insert(it.key(), it.value());
    writeIdentities(identities);
}

QList<HashLookupData> hashMods(const QDir &mods, const std::shared_ptr<std::atomic_bool> &stopped)
{
    QList<HashLookupData> results;
    for (const auto &entry : mods.entryInfoList({"*.jar", "*.jar.disabled"}, QDir::Files | QDir::NoSymLinks)) {
        if (*stopped)
            break;
        try {
            results.append(HashLookupData{entry, sha512(entry.filePath())});
        } catch (const Exception &) {
            results.append(HashLookupData{entry, {}});
        }
    }
    return results;
}

IdentifyTask::IdentifyTask(const QDir &mods) : m_mods(mods)
{
}

bool IdentifyTask::abort()
{
    *m_aborted = true;
    if (m_job)
        m_job->abort();
    return true;
}

void IdentifyTask::executeTask()
{
    setStatus(tr("Reading installed mods…"));
    auto watcher = new QFutureWatcher<QList<HashLookupData>>(this);
    connect(watcher, &QFutureWatcher<QList<HashLookupData>>::finished, this, [this, watcher] {
        files = watcher->result();
        watcher->deleteLater();
        if (*m_aborted)
            emitAborted();
        else
            lookup();
    });
    watcher->setFuture(QtConcurrent::run(hashMods, m_mods, m_aborted));
}

void IdentifyTask::lookup()
{
    matches = cachedIdentities();
    QMap<QString, HashLookupData> pending;
    for (const auto &file : files) {
        if (!file.hash.isEmpty() && !matches.contains(file.hash))
            pending.insert(file.hash, file);
    }
    if (pending.isEmpty()) {
        fetchTitles();
        return;
    }
    setStatus(tr("Looking up SHA-512 hashes on Modrinth…"));
    m_results = std::make_shared<QList<HashLookupResponseData>>();
    m_job = new NetJob("Modrinth file lookup", APPLICATION->network());
    const auto unique = pending.values();
    for (int i = 0; i < unique.size(); i += 200)
        m_job->addNetAction(HashLookupRequest::make(unique.mid(i, 200), m_results));
    connect(m_job.get(), &Task::finished, this, [this] {
        if (*m_aborted) {
            emitAborted();
            return;
        }
        for (const auto &result : *m_results) {
            if (result.found)
                matches.insert(result.sha512, Identity{result.projectId, result.versionId, result.versionNumber, {}});
            else
                unknown.insert(result.sha512);
        }
        fetchTitles();
    });
    m_job->start();
}

void IdentifyTask::fetchTitles()
{
    QSet<QString> projects;
    for (const auto &file : files) {
        const auto id = matches.value(file.hash);
        if (!id.projectId.isEmpty() && id.title.isEmpty())
            projects.insert(id.projectId);
    }
    if (projects.isEmpty()) {
        finish();
        return;
    }
    setStatus(tr("Loading Modrinth project names…"));
    const auto ids = projects.values();
    m_job = new NetJob("Modrinth projects", APPLICATION->network());
    for (int i = 0; i < ids.size(); i += 50) {
        auto query = QJsonDocument(QJsonArray::fromStringList(ids.mid(i, 50))).toJson(QJsonDocument::Compact);
        auto url = QUrl::fromEncoded("https://api.modrinth.com/v2/projects?ids=" + query.toPercentEncoding());
        auto bytes = std::make_shared<QByteArray>();
        m_titles.append(bytes);
        auto request = Net::Download::makeByteArray(url, bytes.get());
        request->setStallTimeout(15000);
        m_job->addNetAction(request);
    }
    connect(m_job.get(), &Task::finished, this, &IdentifyTask::finish);
    m_job->start();
}

void IdentifyTask::finish()
{
    if (*m_aborted) {
        emitAborted();
        return;
    }
    QMap<QString, QString> titles;
    for (const auto &response : m_titles) {
        for (const auto &item : QJsonDocument::fromJson(*response).array()) {
            const auto project = item.toObject();
            titles.insert(project.value("id").toString(), project.value("title").toString());
        }
    }
    for (auto &id : matches)
        id.title = titles.value(id.projectId, id.title);
    if (m_results || !m_titles.isEmpty())
        writeIdentities(matches);
    emitSucceeded();
}

}
