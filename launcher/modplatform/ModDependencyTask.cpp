#include "ModDependencyTask.h"

#include "Application.h"
#include "BuildConfig.h"
#include "modplatform/modrinth/ModIdentification.h"

#include <QFutureWatcher>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTimer>
#include <QtConcurrentRun>

namespace ModCatalog {
namespace {

constexpr int MaxLookups = 128;
constexpr qint64 MaxMetadataResponse = 8 * 1024 * 1024;
constexpr qint64 MaxMetadataTotal = 32 * 1024 * 1024;

bool validId(const QString &id)
{
    static const QRegularExpression identifier(R"(\A[A-Za-z0-9]{1,64}\z)");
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

QList<Release> compatibleVersions(Catalog catalog, const QString &project, const QString &pin,
                                  const QMap<QUrl, QJsonDocument> &responses, QUrl &request)
{
    const QStringList loaders = catalog.loader == "quilt" ? QStringList{"quilt", "fabric"} : QStringList{catalog.loader};
    QList<Release> choices;
    for (const auto &loader : loaders) {
        catalog.loader = loader;
        const auto url = pin.isEmpty() ? catalog.versionsUrl(project) : versionUrl(pin);
        const auto found = responses.constFind(url);
        if (found == responses.cend()) {
            request = url;
            return {};
        }
        if (pin.isEmpty()) {
            choices.append(catalog.releases(*found, project));
        } else if (found->object().value("id") == pin) {
            const auto release = catalog.release(found->object(), project);
            if (release)
                choices.append(*release);
        }
    }
    return choices;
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
                    || (project.isEmpty() && edge.versionId.isEmpty())) {
                    result.error = QObject::tr("%1 has a required dependency that Modrinth cannot resolve automatically: %2.")
                                   .arg(parent.filename, edge.filename.isEmpty() ? QObject::tr("unknown file") : edge.filename);
                    continue;
                }

                if (project.isEmpty()) {
                    const auto url = versionUrl(edge.versionId);
                    if (!responses.contains(url))
                        return need(url);
                    project = responses.value(url).object().value("project_id").toString();
                    if (!validId(project)) {
                        result.error = QObject::tr("Modrinth did not return a project for version %1.").arg(edge.versionId);
                        continue;
                    }
                }
                if (!edge.versionId.isEmpty()) {
                    const auto existing = requiredPins.value(project);
                    if (!existing.isEmpty() && existing != edge.versionId) {
                        // Other edges can still replace one of the releases that introduced these pins.
                        result.error = QObject::tr("Required versions of project %1 conflict (%2 and %3).")
                                       .arg(project, existing, edge.versionId);
                        continue;
                    }
                    requiredPins.insert(project, edge.versionId);
                }

                const auto pin = requiredPins.value(project, pins.value(project));
                const auto previous = selected.constFind(project);
                if (previous != selected.cend()) {
                    if (pin.isEmpty() || previous->versionId == pin)
                        continue;
                    if (selectedRoots.contains(project)) {
                        if (requiredPins.contains(project))
                            result.error = QObject::tr("%1 requires a different version of selected mod %2.")
                                           .arg(parent.filename, previous->filename);
                        continue;
                    }
                    pins.insert(project, pin);
                    retry = true;
                    break;
                }

                QUrl request;
                const auto choices = compatibleVersions(catalog, project, pin, responses, request);
                if (!request.isEmpty())
                    return need(request);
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

DependencyTask::~DependencyTask()
{
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
    }
}

bool DependencyTask::abort()
{
    *m_cancelled = true;
    if (m_reply)
        m_reply->abort();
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
    const qint64 limit = qMin(MaxMetadataResponse, MaxMetadataTotal - m_metadataBytes);
    if (m_responses.size() >= MaxLookups || limit <= 0) {
        emitFailed(tr("This installation requires too much dependency information."));
        return;
    }

    setStatus(tr("Resolving required mods on Modrinth…"));
    setProgress(0, 0);
    const auto url = plan.request;
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, BuildConfig.USER_AGENT);
    auto reply = APPLICATION->network()->get(request);
    m_reply = reply;
    reply->setReadBufferSize(limit + 1);
    QTimer::singleShot(15000, reply, &QNetworkReply::abort);
    connect(reply, &QNetworkReply::readyRead, this, [reply, limit] {
        if (reply->bytesAvailable() > limit)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply, url, limit] {
        m_reply = nullptr;
        if (wasAborted()) {
            emitAborted();
            return;
        }
        if (reply->error() != QNetworkReply::NoError || reply->bytesAvailable() > limit) {
            emitFailed(tr("Could not load required mod information from Modrinth."));
            return;
        }
        const auto bytes = reply->read(limit + 1);
        const auto response = QJsonDocument::fromJson(bytes);
        if (bytes.size() > limit || response.isNull()) {
            emitFailed(tr("Modrinth returned invalid dependency information."));
            return;
        }
        m_metadataBytes += bytes.size();
        m_responses.insert(url, response);
        resolve();
    });
}

}
