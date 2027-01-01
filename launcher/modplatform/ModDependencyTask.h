#pragma once

#include "ModCatalog.h"
#include "modplatform/modrinth/ModrinthHashLookupRequest.h"
#include "tasks/Task.h"
#include <QPointer>
#include <memory>

class QNetworkReply;

namespace ModCatalog {

struct DependencyPlan {
    QList<Release> downloads;
    Originals installed;
    QUrl request;
    QString error;
};

DependencyPlan resolveDependencies(const Catalog &catalog, const QList<Release> &roots,
                                    const QList<Modrinth::HashLookupData> &files,
                                    const QMap<QUrl, QJsonDocument> &responses);

class DependencyTask : public Task
{
public:
    DependencyTask(const QDir &mods, const Catalog &catalog, const QList<Release> &roots, const QStringList &replaced = {});
    ~DependencyTask() override;
    bool canAbort() const override { return true; }
    bool abort() override;
    bool wasAborted() const { return *m_cancelled; }
    DependencyPlan plan;

protected:
    void executeTask() override;

private:
    void resolve();

    QDir m_mods;
    Catalog m_catalog;
    QList<Release> m_roots;
    QStringList m_replaced;
    QList<Modrinth::HashLookupData> m_files;
    QMap<QUrl, QJsonDocument> m_responses;
    std::shared_ptr<std::atomic_bool> m_cancelled = std::make_shared<std::atomic_bool>(false);
    qint64 m_metadataBytes = 0;
    QPointer<QNetworkReply> m_reply;
};

}
