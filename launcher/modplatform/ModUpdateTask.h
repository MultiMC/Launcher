#pragma once

#include "ModCatalog.h"
#include "modplatform/modrinth/ModrinthHashLookupRequest.h"
#include "net/NetJob.h"
#include <functional>

namespace ModCatalog {

struct Update
{
    QFileInfo file;
    QString sha512;
    QString installed;
    QString projectId;
    Release release;
    int newDependencies;
};

struct UpdateGroup
{
    QString loader;
    QStringList channels;
};

UpdateGroup updateGroup(const QJsonObject &installed, const QString &loader);
QList<Update> modrinthUpdates(const QList<Modrinth::HashLookupData> &files, const QStringList &selected,
                              const QJsonObject &installed, const QJsonObject &latest, const Catalog &catalog);

class UpdateTask : public Task
{
public:
    UpdateTask(const QDir &mods, const QStringList &selected, const Catalog &catalog);
    bool canAbort() const override { return true; }
    bool abort() override;
    bool wasAborted() const { return m_aborted; }

    QList<Update> updates;
    QStringList unchecked;

protected:
    void executeTask() override;

private:
    struct FtbMod
    {
        Modrinth::HashLookupData file;
        QString id;
        QString version;
        QByteArray index;
        QByteArray checksum;
        Release release;
    };

    void runJob(NetJob *job, bool required, std::function<void()> next);
    void findInstalled();
    void findLatest();
    void findFtb();
    void findFtbChecksums();
    void finish();

    QDir m_mods;
    QStringList m_selected;
    Catalog m_catalog;
    bool m_aborted = false;
    NetJob::Ptr m_job;
    QList<Modrinth::HashLookupData> m_files;
    std::shared_ptr<QJsonObject> m_installed = std::make_shared<QJsonObject>();
    std::shared_ptr<QJsonObject> m_latest = std::make_shared<QJsonObject>();
    QList<std::shared_ptr<FtbMod>> m_ftb;
};

}
