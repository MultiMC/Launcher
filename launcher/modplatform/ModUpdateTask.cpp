#include "ModUpdateTask.h"

#include "Application.h"
#include "modplatform/modrinth/ModIdentification.h"
#include "net/Download.h"

#include <QDateTime>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QRegularExpression>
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

QList<Update> modrinthUpdates(const QList<HashLookupData> &files, const QStringList &selected,
                              const QJsonObject &installed, const QJsonObject &latest, const Catalog &catalog)
{
    QSet<QString> hashes;
    QSet<QString> projects;
    for (const auto &file : files) {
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
        compatible.loader = updateGroup(current, catalog.loader).loader;
        const auto release = compatible.release(next, project);
        if (!release || !isPrimary(current, file.hash))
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
    m_aborted = true;
    if (m_job)
        m_job->abort();
    return true;
}

void UpdateTask::runJob(NetJob *job, bool required, std::function<void()> next)
{
    m_job = job;
    connect(job, &NetJob::progress, this, &UpdateTask::setProgress);
    connect(job, &Task::finished, this, [this, job, required, next] {
        if (m_aborted)
            emitAborted();
        else if (required && !job->wasSuccessful())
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
        if (m_aborted)
            emitAborted();
        else
            findInstalled();
    });
    watcher->setFuture(QtConcurrent::run(Modrinth::hashMods, m_mods));
}

void UpdateTask::findInstalled()
{
    if (m_files.isEmpty()) {
        finish();
        return;
    }
    setStatus(tr("Checking Modrinth for updates…"));
    auto job = new NetJob("Installed mod versions", APPLICATION->network());
    for (int i = 0; i < m_files.size(); i += 200)
        job->addNetAction(HashLookupRequest::versions(m_files.mid(i, 200), {}, m_installed));
    runJob(job, true, [this] { findLatest(); });
}

void UpdateTask::findLatest()
{
    QMap<QString, QList<HashLookupData>> groups;
    QMap<QString, QJsonObject> filters;
    for (const auto &file : m_files) {
        if (!m_selected.contains(file.fileInfo.fileName()) || !m_installed->contains(file.hash))
            continue;
        const auto group = updateGroup(m_installed->value(file.hash).toObject(), m_catalog.loader);
        const auto key = group.loader + group.channels.join(',');
        groups[key].append(file);
        filters.insert(key, QJsonObject{{"loaders", QJsonArray{group.loader}}, {"game_versions", QJsonArray{m_catalog.minecraft}},
                                        {"version_types", QJsonArray::fromStringList(group.channels)}});
    }
    if (groups.isEmpty()) {
        findFtb();
        return;
    }
    auto job = new NetJob("Latest mod versions", APPLICATION->network());
    for (auto it = groups.cbegin(); it != groups.cend(); ++it) {
        for (int i = 0; i < it->size(); i += 200)
            job->addNetAction(HashLookupRequest::versions(it->mid(i, 200), filters.value(it.key()), m_latest));
    }
    runJob(job, true, [this] { findFtb(); });
}

void UpdateTask::findFtb()
{
    static const QRegularExpression filename(R"(^(ftb-[a-z0-9-]+-(fabric|forge|neoforge))-(\d[\w.+-]*)\.jar(\.disabled)?$)");
    const Catalog catalog{Source::FTB, m_catalog.minecraft, m_catalog.loader};
    auto job = new NetJob("FTB mod versions", APPLICATION->network());
    for (const auto &file : m_files) {
        const auto match = filename.match(file.fileInfo.fileName());
        if (!m_selected.contains(file.fileInfo.fileName()) || m_installed->contains(file.hash) || !match.hasMatch()
            || match.captured(2) != m_catalog.loader)
            continue;
        auto mod = std::make_shared<FtbMod>();
        mod->file = file;
        mod->id = match.captured(1);
        mod->version = match.captured(3);
        m_ftb.append(mod);
        auto index = Net::Download::makeByteArray(catalog.versionsUrl(mod->id), &mod->index);
        auto checksum = Net::Download::makeByteArray(QUrl(ftbReleaseUrl(mod->id, mod->version).toString() + ".sha512"), &mod->checksum);
        for (const auto &action : {index, checksum}) {
            action->setStallTimeout(15000);
            job->addNetAction(action);
        }
    }
    if (m_ftb.isEmpty()) {
        delete job;
        finish();
        return;
    }
    setStatus(tr("Checking FTB for updates…"));
    runJob(job, false, [this] { findFtbChecksums(); });
}

void UpdateTask::findFtbChecksums()
{
    const Catalog catalog{Source::FTB, m_catalog.minecraft, m_catalog.loader};
    auto job = new NetJob("FTB checksums", APPLICATION->network());
    QList<std::shared_ptr<FtbMod>> confirmed;
    for (const auto &mod : m_ftb) {
        const auto index = QJsonDocument::fromJson(mod->index);
        if (index.isNull() || QString::fromLatin1(parseSha512(mod->checksum).toHex()) != mod->file.hash)
            continue;
        confirmed.append(mod);
        const auto releases = catalog.releases(index, mod->id);
        if (releases.isEmpty() || releases.first().version == mod->version)
            continue;
        mod->release = releases.first();
        mod->checksum.clear();
        auto action = Net::Download::makeByteArray(QUrl(mod->release.url.toString() + ".sha512"), &mod->checksum);
        action->setStallTimeout(15000);
        job->addNetAction(action);
    }
    m_ftb = confirmed;
    runJob(job, false, [this] { finish(); });
}

void UpdateTask::finish()
{
    updates = modrinthUpdates(m_files, m_selected, *m_installed, *m_latest, m_catalog);
    QSet<QString> hashes;
    QSet<QString> checked;
    for (const auto &file : m_files) {
        hashes.insert(file.hash);
        if (m_installed->contains(file.hash) && isPrimary(m_installed->value(file.hash).toObject(), file.hash))
            checked.insert(file.fileInfo.fileName());
    }
    for (const auto &mod : m_ftb) {
        if (!mod->release.version.isEmpty()) {
            mod->release.sha512 = parseSha512(mod->checksum);
            if (mod->release.sha512.isEmpty())
                continue;
            const auto hash = QString::fromLatin1(mod->release.sha512.toHex());
            if (!hashes.contains(hash))
                updates.append(Update{mod->file.fileInfo, mod->file.hash, mod->version, {}, mod->release, 0});
            hashes.insert(hash);
        }
        checked.insert(mod->file.fileInfo.fileName());
    }
    for (const auto &name : m_selected) {
        if (!checked.contains(name))
            unchecked.append(name);
    }
    emitSucceeded();
}

}
