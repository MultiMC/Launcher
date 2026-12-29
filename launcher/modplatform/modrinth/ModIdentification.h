#pragma once

#include "ModrinthHashLookupRequest.h"
#include "net/NetJob.h"
#include <QDir>
#include <atomic>

namespace Modrinth {

struct Identity
{
    QString projectId;
    QString versionId;
    QString version;
    QString title;
};

using Identities = QMap<QString, Identity>;
Identities cachedIdentities();
void rememberIdentities(const Identities &added);
QList<HashLookupData> hashMods(const QDir &mods, const std::shared_ptr<std::atomic_bool> &stopped);

class IdentifyTask : public Task
{
public:
    explicit IdentifyTask(const QDir &mods);
    bool canAbort() const override { return true; }
    bool abort() override;
    QList<HashLookupData> files;
    Identities matches;
    QSet<QString> unknown;

protected:
    void executeTask() override;

private:
    void lookup();
    void fetchTitles();
    void finish();

    QDir m_mods;
    std::shared_ptr<std::atomic_bool> m_aborted = std::make_shared<std::atomic_bool>(false);
    NetJob::Ptr m_job;
    HashLookupRequest::Results m_results;
    QList<std::shared_ptr<QByteArray>> m_titles;
};
}
