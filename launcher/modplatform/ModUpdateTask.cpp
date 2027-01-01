#include "ModUpdateTask.h"

#include "Application.h"
#include "modplatform/modrinth/ModIdentification.h"

#include <QDateTime>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QSet>
#include <QtConcurrentRun>
#include <algorithm>

namespace ModCatalog {

using Modrinth::HashLookupData;
using Modrinth::HashLookupRequest;

static bool isDisabled(const QFileInfo &file)
{
    return file.fileName().endsWith(".disabled");
}

static bool isPrimary(const QJsonObject &version, const QString &sha512)
{
    return primaryFile(version).value("hashes").toObject().value("sha512").toString().toLower() == sha512;
}

static QSet<QString> requiredProjects(const QJsonObject &version)
{
    QSet<QString> projects;
    for (const auto &item : version.value("dependencies").toArray()) {
        const auto dependency = item.toObject();
        const auto project = dependency.value("project_id").toString();
        if (dependency.value("dependency_type") == "required" && !project.isEmpty())
            projects.insert(project);
    }
    return projects;
}

UpdateGroup updateGroup(const QJsonObject &installed, const QString &loader)
{
    const auto loaders = installed.value("loaders").toArray();
    const bool fabricOnQuilt = loader == "quilt" && !loaders.contains("quilt") && loaders.contains("fabric");
    QStringList channels = {"release"};
    const auto type = installed.value("version_type").toString();
    if (type == "beta" || type == "alpha")
        channels.append("beta");
    if (type == "alpha")
        channels.append("alpha");
    return {fabricOnQuilt ? "fabric" : loader, channels};
}

QList<HashLookupData> selectedMods(const QList<HashLookupData> &files, const QStringList &selected)
{
    const auto names = QSet<QString>::fromList(selected);
    QMap<QString, HashLookupData> unique;
    for (const auto &file : files) {
        if (!file.hash.isEmpty() && names.contains(file.fileInfo.fileName()))
            unique.insert(file.hash, file);
    }
    return unique.values();
}

QList<Update> modrinthUpdates(const QList<HashLookupData> &files, const QStringList &selected,
                              const QJsonObject &installed, const QJsonObject &latest, const Catalog &catalog,
                              QStringList *blocked)
{
    QSet<QString> hashes;
    QMap<QString, QString> disabled;
    QSet<QString> projects;
    for (const auto &file : files) {
        if (isDisabled(file.fileInfo)) {
            disabled.insert(file.hash, file.fileInfo.fileName());
            continue;
        }
        hashes.insert(file.hash);
        projects.insert(installed.value(file.hash).toObject().value("project_id").toString());
    }

    auto ordered = files;
    std::stable_sort(ordered.begin(), ordered.end(), [](const HashLookupData &a, const HashLookupData &b) {
        return !isDisabled(a.fileInfo) && isDisabled(b.fileInfo);
    });
    QList<Update> updates;
    for (const auto &file : ordered) {
        if (!selected.contains(file.fileInfo.fileName()) || !installed.contains(file.hash) || !latest.contains(file.hash))
            continue;
        const auto current = installed.value(file.hash).toObject();
        const auto next = latest.value(file.hash).toObject();
        const auto project = current.value("project_id").toString();
        auto compatible = catalog;
        const auto group = updateGroup(current, catalog.loader);
        compatible.loader = group.loader;
        const auto release = compatible.release(next, project);
        if (!release || !group.channels.contains(release->channel) || !isPrimary(current, file.hash))
            continue;
        const auto hash = QString::fromLatin1(release->sha512.toHex());
        if (hashes.contains(hash))
            continue;
        const bool runsHere = current.value("game_versions").toArray().contains(catalog.minecraft)
            && current.value("loaders").toArray().contains(compatible.loader);
        const auto published = QDateTime::fromString(current.value("date_published").toString(), Qt::ISODate);
        const auto nextPublished = QDateTime::fromString(next.value("date_published").toString(), Qt::ISODate);
        if (runsHere && !(published.isValid() && nextPublished > published))
            continue;
        if (disabled.contains(hash)) {
            if (blocked && !isDisabled(file.fileInfo))
                blocked->append(QObject::tr("%1: move the old version out of the mods folder before enabling %2.")
                                    .arg(file.fileInfo.fileName(), disabled.value(hash)));
            continue;
        }
        hashes.insert(hash);
        const auto dependencies = requiredProjects(next) - requiredProjects(current) - projects;
        updates.append(Update{file.fileInfo, file.hash, current.value("version_number").toString(), project,
                              *release, dependencies.size()});
    }
    return updates;
}

UpdateTask::UpdateTask(const QDir &mods, const QStringList &selected, const Catalog &catalog)
    : m_mods(mods), m_selected(selected), m_catalog(catalog)
{
}

bool UpdateTask::abort()
{
    *m_aborted = true;
    if (m_job)
        m_job->abort();
    return true;
}

void UpdateTask::runJob(NetJob *job, std::function<void()> next)
{
    m_job = job;
    connect(job, &NetJob::progress, this, &UpdateTask::setProgress);
    connect(job, &Task::finished, this, [this, job, next] {
        if (wasAborted())
            emitAborted();
        else if (!job->wasSuccessful())
            emitFailed(tr("Could not check Modrinth for updates. Try again later."));
        else
            next();
    });
    job->start();
}

void UpdateTask::executeTask()
{
    setStatus(tr("Reading installed mods…"));
    auto watcher = new QFutureWatcher<QList<HashLookupData>>(this);
    connect(watcher, &QFutureWatcher<QList<HashLookupData>>::finished, this, [this, watcher] {
        for (const auto &file : watcher->result()) {
            if (!file.hash.isEmpty())
                m_files.append(file);
        }
        watcher->deleteLater();
        if (wasAborted())
            emitAborted();
        else
            findInstalled();
    });
    watcher->setFuture(QtConcurrent::run(Modrinth::hashMods, m_mods, m_aborted));
}

void UpdateTask::findInstalled()
{
    // Local hashes let us detect renamed duplicates. Only the user-selected
    // files go to Modrinth, even during the initial version lookup.
    m_lookup = selectedMods(m_files, m_selected);
    if (m_lookup.isEmpty()) {
        finish();
        return;
    }
    setStatus(tr("Checking Modrinth for updates…"));
    auto job = new NetJob("Installed mod versions", APPLICATION->network());
    for (int i = 0; i < m_lookup.size(); i += 200)
        job->addNetAction(HashLookupRequest::versions(m_lookup.mid(i, 200), {}, m_installed));
    runJob(job, [this] { findLatest(); });
}

void UpdateTask::findLatest()
{
    QMap<QString, QList<HashLookupData>> groups;
    QMap<QString, QJsonObject> filters;
    for (const auto &file : m_lookup) {
        if (!m_installed->contains(file.hash))
            continue;
        const auto group = updateGroup(m_installed->value(file.hash).toObject(), m_catalog.loader);
        const auto key = group.loader + group.channels.join(',');
        groups[key].append(file);
        filters.insert(key, QJsonObject{{"loaders", QJsonArray{group.loader}}, {"game_versions", QJsonArray{m_catalog.minecraft}},
                                        {"version_types", QJsonArray::fromStringList(group.channels)}});
    }
    if (groups.isEmpty()) {
        finish();
        return;
    }
    auto job = new NetJob("Latest mod versions", APPLICATION->network());
    for (auto it = groups.cbegin(); it != groups.cend(); ++it) {
        for (int i = 0; i < it->size(); i += 200)
            job->addNetAction(HashLookupRequest::versions(it->mid(i, 200), filters.value(it.key()), m_latest));
    }
    runJob(job, [this] { finish(); });
}

void UpdateTask::finish()
{
    // Cached project IDs can satisfy dependencies, but are not a version
    // lookup and must never qualify a file for an update.
    auto installed = *m_installed;
    const auto known = Modrinth::cachedIdentities();
    QSet<QString> checked;
    for (const auto &file : m_files) {
        if (m_installed->contains(file.hash) && isPrimary(m_installed->value(file.hash).toObject(), file.hash))
            checked.insert(file.fileInfo.fileName());
        else if (!installed.contains(file.hash) && known.contains(file.hash))
            installed.insert(file.hash, QJsonObject{{"project_id", known.value(file.hash).projectId}});
    }
    updates = modrinthUpdates(m_files, m_selected, installed, *m_latest, m_catalog, &blocked);
    for (const auto &name : m_selected) {
        if (!checked.contains(name))
            unchecked.append(name);
    }
    emitSucceeded();
}

}
