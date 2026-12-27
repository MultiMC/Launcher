#include "ModUpdateDialog.h"

#include "Application.h"
#include "BaseInstance.h"
#include "Exception.h"
#include "ProgressDialog.h"
#include "minecraft/mod/ModFolderModel.h"
#include "modplatform/ModUpdateTask.h"
#include "modplatform/modrinth/ModIdentification.h"
#include "modplatform/modrinth/ModrinthPackManifest.h"
#include "net/ChecksumValidator.h"
#include "net/Download.h"

#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QVBoxLayout>

using namespace ModCatalog;

static void showMessage(QWidget *parent, QMessageBox::Icon icon, const QString &text, const QStringList &details = {})
{
    QMessageBox box(icon, QObject::tr("Check for Updates"), text, QMessageBox::Ok, parent);
    if (!details.isEmpty())
        box.setDetailedText(details.join('\n'));
    box.exec();
}

static QList<Update> chooseUpdates(QWidget *parent, const QList<Update> &updates, const QMap<QString, QString> &names,
                                   const QStringList &unchecked)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Check for Updates"));
    dialog.resize(900, 460);
    auto layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(QObject::tr("Updates available: %1. The old files will be replaced.").arg(updates.size())));
    auto table = new QTreeWidget;
    table->setRootIsDecorated(false);
    table->setAlternatingRowColors(true);
    table->setUniformRowHeights(true);
    table->setHeaderLabels({QObject::tr("Mod"), QObject::tr("Installed"), QObject::tr("Update"), QObject::tr("Notes")});
    for (const auto &update : updates) {
        const auto file = update.file.fileName();
        QStringList notes;
        if (file.endsWith(".disabled"))
            notes.append(QObject::tr("Stays disabled"));
        if (update.newDependencies)
            notes.append(QObject::tr("New dependencies to install: %1").arg(update.newDependencies));
        auto row = new QTreeWidgetItem(table, {names.value(file, file), update.installed, update.release.label(), notes.join(", ")});
        row->setCheckState(0, Qt::Checked);
        row->setToolTip(0, file);
        row->setToolTip(2, update.release.filename);
    }
    table->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    layout->addWidget(table, 1);
    if (!unchecked.isEmpty()) {
        auto label = new QLabel(QObject::tr("Not found on Modrinth or FTB: %1").arg(unchecked.size()));
        label->setToolTip(unchecked.join('\n'));
        layout->addWidget(label);
    }
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto apply = buttons->addButton(QObject::tr("Update"), QDialogButtonBox::AcceptRole);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto chosen = [&] {
        QList<Update> result;
        for (int i = 0; i < updates.size(); ++i) {
            if (table->topLevelItem(i)->checkState(0) == Qt::Checked)
                result.append(updates[i]);
        }
        return result;
    };
    QObject::connect(table, &QTreeWidget::itemChanged, &dialog, [&] { apply->setEnabled(!chosen().isEmpty()); });
    return dialog.exec() == QDialog::Accepted ? chosen() : QList<Update>();
}

void updateMods(QWidget *parent, BaseInstance *instance, ModFolderModel &mods, const Catalog &catalog, const QStringList &selected)
{
    UpdateTask task(mods.dir(), selected, catalog);
    {
        ProgressDialog progress(parent);
        progress.setWindowTitle(QObject::tr("Check for Updates"));
        progress.setSkipButton(true, QObject::tr("Cancel"));
        if (progress.execWithTask(&task) != QDialog::Accepted) {
            if (!task.wasAborted())
                showMessage(parent, QMessageBox::Warning, task.failReason());
            return;
        }
    }
    if (task.updates.isEmpty()) {
        const int checked = selected.size() - task.unchecked.size();
        auto text = QObject::tr("No updates found. Mods checked: %1").arg(checked);
        if (!task.unchecked.isEmpty())
            text += "\n" + QObject::tr("Not found on Modrinth or FTB: %1").arg(task.unchecked.size());
        showMessage(parent, QMessageBox::Information, text, task.unchecked);
        return;
    }

    QMap<QString, QString> names;
    for (const auto &mod : mods.allMods())
        names.insert(mod.filename().fileName(), mod.name());
    const auto updates = chooseUpdates(parent, task.updates, names, task.unchecked);
    if (updates.isEmpty())
        return;

    QTemporaryDir staging(QDir::cleanPath(mods.dir().absoluteFilePath("../.mod-update-XXXXXX")));
    if (!staging.isValid()) {
        showMessage(parent, QMessageBox::Warning, QObject::tr("Could not create a temporary folder. No changes made."));
        return;
    }
    auto stagedPath = [&](int i) { return QDir(staging.path()).filePath(QString::number(i) + ".jar"); };
    NetJob job(QObject::tr("Mod updates"), APPLICATION->network());
    for (int i = 0; i < updates.size(); ++i) {
        auto action = Net::Download::makeFile(updates[i].release.url, stagedPath(i));
        action->setStallTimeout(30000);
        action->addValidator(new Net::ChecksumValidator(QCryptographicHash::Sha512, updates[i].release.sha512));
        job.addNetAction(action);
    }
    {
        ProgressDialog progress(parent);
        progress.setWindowTitle(QObject::tr("Downloading updates"));
        progress.setSkipButton(true, QObject::tr("Cancel"));
        if (progress.execWithTask(&job) != QDialog::Accepted) {
            showMessage(parent, QMessageBox::Warning, QObject::tr("Download unsuccessful. No changes made."));
            return;
        }
    }
    if (instance->isRunning()) {
        showMessage(parent, QMessageBox::Warning, QObject::tr("The instance is running. No changes made."));
        return;
    }

    QStringList failed;
    Modrinth::Identities identities;
    for (int i = 0; i < updates.size(); ++i) {
        const auto &update = updates[i];
        const auto old = update.file.fileName();
        QString error;
        try {
            if (Modrinth::sha512(update.file.filePath()) != update.sha512)
                error = QObject::tr("The file changed during the update.");
        } catch (const Exception &e) {
            error = e.cause();
        }
        if (error.isEmpty())
            error = replaceMods(mods.dir(), {old}, stagedPath(i),
                                update.release.filename + (old.endsWith(".disabled") ? ".disabled" : ""));
        if (!error.isEmpty())
            failed.append(old + ": " + error);
        else if (!update.projectId.isEmpty())
            identities.insert(QString::fromLatin1(update.release.sha512.toHex()),
                              {update.projectId, update.release.versionId, update.release.version, {}});
    }
    Modrinth::rememberIdentities(identities);
    mods.update();
    if (failed.isEmpty())
        showMessage(parent, QMessageBox::Information, QObject::tr("Mods updated: %1").arg(updates.size()));
    else
        showMessage(parent, QMessageBox::Warning, QObject::tr("Mods updated: %1. Could not be updated: %2").arg(updates.size() - failed.size()).arg(failed.size()), failed);
}
