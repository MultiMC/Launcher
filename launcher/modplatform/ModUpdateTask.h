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
QList<Modrinth::HashLookupData> selectedMods(const QList<Modrinth::HashLookupData> &files, const QStringList &selected);
QList<Update> modrinthUpdates(const QList<Modrinth::HashLookupData> &files, const QStringList &selected,
                              const QJsonObject &installed, const QJsonObject &latest, const Catalog &catalog,
                              QStringList *blocked = nullptr);

class UpdateTask : public Task
{
public:
    UpdateTask(const QDir &mods, const QStringList &selected, const Catalog &catalog);
    bool canAbort() const override { return true; }
    bool abort() override;
    bool wasAborted() const { return *m_aborted; }

    QList<Update> updates;
    QStringList unchecked;
    QStringList blocked;

protected:
    void executeTask() override;

private:
    void runJob(NetJob *job, std::function<void()> next);
    void findInstalled();
    void findLatest();
    void finish();

    QDir m_mods;
    QStringList m_selected;
    Catalog m_catalog;
    std::shared_ptr<std::atomic_bool> m_aborted = std::make_shared<std::atomic_bool>(false);
    NetJob::Ptr m_job;
    QList<Modrinth::HashLookupData> m_files;
    QList<Modrinth::HashLookupData> m_lookup;
    std::shared_ptr<QJsonObject> m_installed = std::make_shared<QJsonObject>();
    std::shared_ptr<QJsonObject> m_latest = std::make_shared<QJsonObject>();
};

}
