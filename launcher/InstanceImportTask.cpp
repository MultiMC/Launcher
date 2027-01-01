/* Copyright 2013-2024 MultiMC Contributors
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "InstanceImportTask.h"
#include "BaseInstance.h"
#include "FileSystem.h"
#include "Application.h"
#include "MMCZip.h"
#include "NullInstance.h"
#include "settings/INISettingsObject.h"
#include "icons/IconUtils.h"
#include <QtConcurrentRun>

// FIXME: this does not belong here, it's Minecraft/Flame specific
#include "minecraft/MinecraftInstance.h"
#include "minecraft/PackProfile.h"
#include "Json.h"
#include <quazipdir.h>
#include "modplatform/modrinth/ModrinthPackManifest.h"
#include "modplatform/technic/TechnicPackProcessor.h"

#include "icons/IconList.h"
#include "Application.h"
#include "net/ChecksumValidator.h"
#include "net/SizeValidator.h"

#include <algorithm>
#include <iterator>

InstanceImportTask::InstanceImportTask(const QUrl &sourceUrl, const QString &projectId, const QString &versionId)
    : m_sourceUrl(sourceUrl), m_projectId(projectId), m_versionId(versionId)
{
}

void InstanceImportTask::executeTask()
{
    if (m_sourceUrl.isLocalFile())
    {
        m_archivePath = m_sourceUrl.toLocalFile();
        processZipPack();
    }
    else
    {
        setStatus(tr("Downloading modpack:\n%1").arg(m_sourceUrl.toString()));
        m_downloadRequired = true;

        const QString path = m_sourceUrl.host() + '/' + m_sourceUrl.path();
        auto entry = APPLICATION->metacache()->resolveEntry("general", path);
        entry->setStale(true);
        m_filesNetJob = new NetJob(tr("Modpack download"), APPLICATION->network());
        m_filesNetJob->addNetAction(Net::Download::makeCached(m_sourceUrl, entry));
        m_archivePath = entry->getFullPath();
        auto job = m_filesNetJob.get();
        connect(job, &NetJob::succeeded, this, &InstanceImportTask::downloadSucceeded);
        connect(job, &NetJob::progress, this, &InstanceImportTask::downloadProgressChanged);
        connect(job, &NetJob::failed, this, &InstanceImportTask::downloadFailed);
        m_filesNetJob->start();
    }
}

bool InstanceImportTask::abort()
{
    if (m_stopModrinthWork && isRunning())
        *m_stopModrinthWork = true;
    if (!m_filesNetJob)
    {
        return m_stopModrinthWork && isRunning();
    }
    m_stopped = true;
    return m_filesNetJob->abort();
}

void InstanceImportTask::downloadSucceeded()
{
    processZipPack();
    m_filesNetJob.reset();
}

void InstanceImportTask::downloadFailed(QString reason)
{
    emitFailed(m_stopped ? tr("Instance import was stopped.") : reason);
    m_filesNetJob.reset();
}

void InstanceImportTask::downloadProgressChanged(qint64 current, qint64 total)
{
    setProgress(current / 2, total);
}

void InstanceImportTask::processZipPack()
{
    setStatus(tr("Extracting modpack"));
    QDir extractDir(m_stagingPath);
    qDebug() << "Attempting to create instance from" << m_archivePath;

    // open the zip and find relevant files in it
    m_packZip.reset(new QuaZip(m_archivePath));
    if (!m_packZip->open(QuaZip::mdUnzip))
    {
        emitFailed(tr("Unable to open supplied modpack zip file."));
        return;
    }

    QStringList blacklist = {"instance.cfg", "manifest.json"};
    QString mmcFound = MMCZip::findFolderOfFileInZip(m_packZip.get(), "instance.cfg");

    QString root;
    if (!mmcFound.isNull())
    {
        // process as MultiMC instance/pack
        qDebug() << "MultiMC:" << mmcFound;
        root = mmcFound;
        m_modpackType = ModpackType::MultiMC;
    }
    if (m_modpackType == ModpackType::Unknown) {
        bool technicFound = QuaZipDir(m_packZip.get()).exists("/bin/modpack.jar") || QuaZipDir(m_packZip.get()).exists("/bin/version.json");
        if (technicFound)
        {
            // process as Technic pack
            qDebug() << "Technic:" << technicFound;
            extractDir.mkpath(".minecraft");
            extractDir.cd(".minecraft");
            m_modpackType = ModpackType::Technic;
        }
    }
    if (m_modpackType == ModpackType::Unknown)
    {
        QString modrinthFound = MMCZip::findFolderOfFileInZip(m_packZip.get(), "modrinth.index.json");

        if(!modrinthFound.isNull())
        {
            // process as Modrinth pack
            qDebug() << "Modrinth:" << modrinthFound;
            m_packZip.reset();
            processModrinth();
            return;
        }
    }
    if(m_modpackType == ModpackType::Unknown)
    {
        emitFailed(tr("Archive does not contain a recognized modpack type."));
        return;
    }

    // make sure we extract just the pack
    m_extractFuture = QtConcurrent::run(QThreadPool::globalInstance(), MMCZip::extractSubDir, m_packZip.get(), root, extractDir.absolutePath());
    connect(&m_extractFutureWatcher, &QFutureWatcher<QStringList>::finished, this, &InstanceImportTask::extractFinished);
    connect(&m_extractFutureWatcher, &QFutureWatcher<QStringList>::canceled, this, &InstanceImportTask::extractAborted);
    m_extractFutureWatcher.setFuture(m_extractFuture);
}

void InstanceImportTask::extractFinished()
{
    m_packZip.reset();
    if (!m_extractFuture.result())
    {
        emitFailed(tr("Failed to extract modpack"));
        return;
    }
    QDir extractDir(m_stagingPath);

    qDebug() << "Fixing permissions for extracted pack files...";
    QDirIterator it(extractDir, QDirIterator::Subdirectories);
    while (it.hasNext())
    {
        auto filepath = it.next();
        QFileInfo file(filepath);
        auto permissions = QFile::permissions(filepath);
        auto origPermissions = permissions;
        if(file.isDir())
        {
            // Folder +rwx for current user
            permissions |= QFileDevice::Permission::ReadUser | QFileDevice::Permission::WriteUser | QFileDevice::Permission::ExeUser;
        }
        else
        {
            // File +rw for current user
            permissions |= QFileDevice::Permission::ReadUser | QFileDevice::Permission::WriteUser;
        }
        if(origPermissions != permissions)
        {
            if(!QFile::setPermissions(filepath, permissions))
            {
                logWarning(tr("Could not fix permissions for %1").arg(filepath));
            }
            else
            {
                qDebug() << "Fixed" << filepath;
            }
        }
    }

    switch(m_modpackType)
    {
        case ModpackType::MultiMC:
            processMultiMC();
            return;
        case ModpackType::Technic:
            processTechnic();
            return;
        case ModpackType::Unknown:
            emitFailed(tr("Archive does not contain a recognized modpack type."));
            return;
    }
}

void InstanceImportTask::extractAborted()
{
    emitFailed(tr("Instance import has been stopped."));
    return;
}

void InstanceImportTask::processTechnic()
{
    shared_qobject_ptr<Technic::TechnicPackProcessor> packProcessor = new Technic::TechnicPackProcessor();
    connect(packProcessor.get(), &Technic::TechnicPackProcessor::succeeded, this, &InstanceImportTask::emitSucceeded);
    connect(packProcessor.get(), &Technic::TechnicPackProcessor::failed, this, &InstanceImportTask::emitFailed);
    packProcessor->run(m_globalSettings, m_instName, m_instIcon, m_stagingPath);
}

void InstanceImportTask::processMultiMC()
{
    QString configPath = FS::PathCombine(m_stagingPath, "instance.cfg");
    auto instanceSettings = std::make_shared<INISettingsObject>(configPath);
    instanceSettings->registerSetting("InstanceType", "Legacy");

    NullInstance instance(m_globalSettings, instanceSettings, m_stagingPath);

    // reset time played on import... because packs.
    instance.resetTimePlayed();

    // set a new nice name
    instance.setName(m_instName);

    // if the icon was specified by user, use that. otherwise pull icon from the pack
    if (m_instIcon != "default")
    {
        instance.setIconKey(m_instIcon);
    }
    else
    {
        m_instIcon = instance.iconKey();

        auto importIconPath = IconUtils::findBestIconIn(instance.instanceRoot(), m_instIcon);
        if (!importIconPath.isNull() && QFile::exists(importIconPath))
        {
            // import icon
            auto iconList = APPLICATION->icons();
            if (iconList->iconFileExists(m_instIcon))
            {
                iconList->deleteIcon(m_instIcon);
            }
            iconList->installIcons({importIconPath});
        }
    }
    emitSucceeded();
}

void InstanceImportTask::processModrinth()
{
    m_stopModrinthWork = std::make_shared<std::atomic_bool>(false);
    const auto stopped = m_stopModrinthWork;
    auto pack = std::make_shared<Modrinth::PackManifest>();
    auto watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher, pack] {
        auto error = watcher->result();
        watcher->deleteLater();
        if (*m_stopModrinthWork) {
            emitAborted();
            return;
        }
        if (!error.isEmpty()) {
            emitFailed(error);
            return;
        }
        pack->projectId = m_projectId;
        pack->versionId = m_versionId;
        downloadModrinthFiles(pack);
    });
    const auto archive = m_archivePath;
    const auto staging = m_stagingPath;
    watcher->setFuture(QtConcurrent::run([archive, staging, pack, stopped]() -> QString {
        try {
            QTemporaryDir temp(QDir(staging).filePath("pack-XXXXXX"));
            if (!temp.isValid())
                return tr("Cannot create a temporary folder for the modpack.");
            *pack = Modrinth::PackManifest::readArchive(archive, QDir(temp.path()), Modrinth::caseInsensitivePaths(QDir(staging)));
            if (!*stopped)
                pack->installOverrides(QDir(temp.path()), QDir(staging).filePath(".minecraft"));
        } catch (const Exception &error) {
            return error.cause();
        }
        return {};
    }));
}

void InstanceImportTask::downloadModrinthFiles(const std::shared_ptr<Modrinth::PackManifest> &pack)
{
    QString configPath = FS::PathCombine(m_stagingPath, "instance.cfg");
    auto instanceSettings = std::make_shared<INISettingsObject>(configPath);
    instanceSettings->registerSetting("InstanceType", "Legacy");
    instanceSettings->set("InstanceType", "OneSix");
    MinecraftInstance instance(m_globalSettings, instanceSettings, m_stagingPath);
    auto components = instance.getPackProfile();
    components->buildingFromScratch();
    components->setComponentVersion("net.minecraft", pack->components.value("minecraft"), true);
    for (auto it = pack->components.cbegin(); it != pack->components.cend(); ++it) {
        if (it.key() != "minecraft")
            components->setComponentVersion(Modrinth::componentIds().value(it.key()), it.value(), true);
    }
    if (m_instIcon != "default")
    {
        instance.setIconKey(m_instIcon);
    }
    instance.setName(m_instName);
    instance.saveNow();

    m_filesNetJob = new NetJob(tr("Mod download"), APPLICATION->network());
    for (const auto &file : pack->files)
    {
        if (file.source != "index")
            continue;
        auto path = FS::PathCombine(m_stagingPath, ".minecraft", file.diskPath());
        qDebug() << "Will download" << file.download << "to" << path;
        auto dl = Net::Download::makeFile(file.download, path);
        dl->addValidator(new Net::ChecksumValidator(file.hashAlgorithm, file.hash));
        if (file.size >= 0)
        {
            dl->addValidator(new Net::SizeValidator(file.size));
        }
        m_filesNetJob->addNetAction(dl);
    }
    connect(m_filesNetJob.get(), &NetJob::succeeded, this, [this, pack]()
    {
        m_filesNetJob.reset();
        setStatus(tr("Verifying pack files…"));
        const auto stopped = m_stopModrinthWork;
        const QDir staging(m_stagingPath);
        auto watcher = new QFutureWatcher<QString>(this);
        connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher] {
            const auto error = watcher->result();
            watcher->deleteLater();
            if (*m_stopModrinthWork)
                emitAborted();
            else if (error.isEmpty())
                emitSucceeded();
            else
                emitFailed(error);
        });
        watcher->setFuture(QtConcurrent::run([staging, pack, stopped]() -> QString {
            try {
                pack->verifyInstallation(QDir(staging.filePath(".minecraft")), stopped.get());
                if (!*stopped)
                    pack->save(staging);
                return {};
            } catch (const Exception &error) {
                return error.cause();
            }
        }));
    });
    connect(m_filesNetJob.get(), &NetJob::failed, this, [this](const QString &reason)
    {
        m_filesNetJob.reset();
        emitFailed(m_stopped ? tr("Instance import was stopped.") : reason);
    });
    connect(m_filesNetJob.get(), &NetJob::progress, this, [this](qint64 current, qint64 total)
    {
        setProgress(current, total);
    });
    setStatus(tr("Downloading mods..."));
    m_filesNetJob->start();
}
