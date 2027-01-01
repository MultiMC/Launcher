#include "ModDependencyTask.h"

#include "Application.h"
#include "modplatform/modrinth/ModIdentification.h"
#include "net/Download.h"

#include <QFutureWatcher>
#include <QRegularExpression>
#include <QtConcurrentRun>

namespace ModCatalog {
namespace {

constexpr int MaxLookups = 128;

bool validId(const QString &id)
{
    static const QRegularExpression identifier("^[A-Za-z0-9]{1,64}$");
    return identifier.match(id).hasMatch();
}

QUrl versionUrl(const QString &id)
{
    return QUrl("https://api.modrinth.com/v2/version/" + id);
}

DependencyPlan need(const QUrl &url)
{
    return {{}, {}, url, {}};
}

DependencyPlan failed(const QString &message)
{
    return {{}, {}, {}, message};
}

QString hash(const Release &release)
{
    return QString::fromLatin1(release.sha512.toHex());
}

}

DependencyPlan resolveDependencies(const Catalog &catalog, const QList<Release> &roots,
                                    const QList<Modrinth::HashLookupData> &files,
                                    const QMap<QUrl, QJsonDocument> &responses)
{
    QMap<QString, Release> selectedRoots;
    for (const auto &root : roots) {
        if (selectedRoots.contains(root.projectId) && selectedRoots.value(root.projectId).versionId != root.versionId)
            return failed(QObject::tr("Two selected files require different versions of project %1.").arg(root.projectId));
        selectedRoots.insert(root.projectId, root);
    }
    QMap<QString, QString> enabled, disabled;
    for (const auto &file : files) {
        const auto name = file.fileInfo.fileName();
        auto &entries = name.endsWith(".disabled") ? disabled : enabled;
        entries.insert(file.hash, name);
    }

    // A pinned version discovered through another dependency can replace an
    // earlier project-only choice. Start over so its old dependencies are dropped.
    QMap<QString, QString> pins;
    for (int attempt = 0; attempt < MaxLookups; ++attempt) {
        auto selected = selectedRoots;
        auto pending = selected.values();
        QMap<QString, QString> requiredPins;
        DependencyPlan result;
        bool retry = false;
        for (int i = 0; i < pending.size() && !retry; ++i) {
            const auto parent = pending.at(i);
            for (const auto &edge : parent.dependencies) {
                auto project = edge.projectId;
                if ((!project.isEmpty() && !validId(project)) || (!edge.versionId.isEmpty() && !validId(edge.versionId))
                    || (project.isEmpty() && edge.versionId.isEmpty()))
                    return failed(QObject::tr("%1 has a required dependency that Modrinth cannot resolve automatically: %2.")
                                  .arg(parent.filename, edge.filename.isEmpty() ? QObject::tr("unknown file") : edge.filename));

                if (project.isEmpty()) {
                    const auto url = versionUrl(edge.versionId);
                    if (!responses.contains(url))
                        return need(url);
                    project = responses.value(url).object().value("project_id").toString();
                    if (!validId(project))
                        return failed(QObject::tr("Modrinth did not return a project for version %1.").arg(edge.versionId));
                }
                if (!edge.versionId.isEmpty()) {
                    const auto existing = requiredPins.value(project);
                    if (!existing.isEmpty() && existing != edge.versionId)
                        return failed(QObject::tr("Required versions of project %1 conflict (%2 and %3).")
                                      .arg(project, existing, edge.versionId));
                    requiredPins.insert(project, edge.versionId);
                }

                const auto pin = requiredPins.value(project, pins.value(project));
                const auto previous = selected.constFind(project);
                if (previous != selected.cend()) {
                    if (pin.isEmpty() || previous->versionId == pin)
                        continue;
                    if (selectedRoots.contains(project))
                        return failed(QObject::tr("%1 requires a different version of selected mod %2.")
                                      .arg(parent.filename, previous->filename));
                    pins.insert(project, pin);
                    retry = true;
                    break;
                }

                QList<Release> choices;
                auto compatible = catalog;
                const QStringList loaders = catalog.loader == "quilt" ? QStringList{"quilt", "fabric"} : QStringList{catalog.loader};
                for (const auto &loader : loaders) {
                    compatible.loader = loader;
                    const auto url = pin.isEmpty() ? compatible.versionsUrl(project) : versionUrl(pin);
                    if (!responses.contains(url))
                        return need(url);
                    const auto response = responses.value(url);
                    if (pin.isEmpty()) {
                        choices.append(compatible.releases(response, project));
                    } else if (response.object().value("id") == pin) {
                        const auto release = compatible.release(response.object(), project);
                        if (release)
                            choices.append(*release);
                    }
                }
                if (choices.isEmpty()) {
                    // Another branch may replace the version that introduced this requirement.
                    result.error = QObject::tr("No compatible version of required project %1 for %2.").arg(project, parent.filename);
                    continue;
                }

                const Release *chosen = nullptr;
                QString disabledFile;
                for (const auto &choice : choices) {
                    const auto digest = hash(choice);
                    if (enabled.contains(digest)) {
                        chosen = &choice;
                        result.installed.insert(enabled.value(digest), digest);
                        break;
                    }
                    if (disabled.contains(digest))
                        disabledFile = disabled.value(digest);
                }
                if (!chosen) {
                    if (!disabledFile.isEmpty()) {
                        result.error = QObject::tr("%1 requires %2, which is disabled. Enable it and try again.")
                                       .arg(parent.filename, disabledFile);
                        continue;
                    }
                    chosen = &choices.first();
                    for (const auto &choice : choices) {
                        if (choice.channel == "release") {
                            chosen = &choice;
                            break;
                        }
                    }
                    result.downloads.append(*chosen);
                }
                selected.insert(project, *chosen);
                pending.append(*chosen);
            }
        }
        if (!retry && pins == requiredPins)
            return result.error.isEmpty() ? result : failed(result.error);
        if (!retry)
            pins = requiredPins;
    }
    return failed(QObject::tr("Could not agree on required mod versions."));
}

DependencyTask::DependencyTask(const QDir &mods, const Catalog &catalog, const QList<Release> &roots, const QStringList &replaced)
    : m_mods(mods), m_catalog(catalog), m_roots(roots), m_replaced(replaced)
{
}

bool DependencyTask::abort()
{
    *m_cancelled = true;
    if (m_job)
        m_job->abort();
    return true;
}

void DependencyTask::executeTask()
{
    for (const auto &root : m_roots) {
        if (!root.dependencies.isEmpty()) {
            setStatus(tr("Reading installed mods…"));
            auto watcher = new QFutureWatcher<QList<Modrinth::HashLookupData>>(this);
            connect(watcher, &QFutureWatcher<QList<Modrinth::HashLookupData>>::finished, this, [this, watcher] {
                for (const auto &file : watcher->result()) {
                    if (!file.hash.isEmpty() && !m_replaced.contains(file.fileInfo.fileName()))
                        m_files.append(file);
                }
                watcher->deleteLater();
                resolve();
            });
            watcher->setFuture(QtConcurrent::run(Modrinth::hashMods, m_mods, m_cancelled));
            return;
        }
    }
    emitSucceeded();
}

void DependencyTask::resolve()
{
    if (wasAborted()) {
        emitAborted();
        return;
    }
    plan = resolveDependencies(m_catalog, m_roots, m_files, m_responses);
    if (!plan.error.isEmpty()) {
        emitFailed(plan.error);
        return;
    }
    if (plan.request.isEmpty()) {
        emitSucceeded();
        return;
    }
    if (m_responses.size() >= MaxLookups) {
        emitFailed(tr("This mod requires too many dependency lookups."));
        return;
    }

    setStatus(tr("Resolving required mods on Modrinth…"));
    const auto url = plan.request;
    m_response.clear();
    m_job = new NetJob(tr("Modrinth dependencies"), APPLICATION->network());
    auto action = Net::Download::makeByteArray(url, &m_response);
    action->setStallTimeout(15000);
    m_job->addNetAction(action);
    connect(m_job.get(), &Task::finished, this, [this, url] {
        if (wasAborted()) {
            emitAborted();
            return;
        }
        const auto response = QJsonDocument::fromJson(m_response);
        if (!m_job->wasSuccessful() || response.isNull()) {
            emitFailed(tr("Could not load required mod information from Modrinth."));
            return;
        }
        m_responses.insert(url, response);
        resolve();
    });
    m_job->start();
}

}
