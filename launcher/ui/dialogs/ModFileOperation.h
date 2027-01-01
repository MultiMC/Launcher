#pragma once

#include "Application.h"
#include "BaseInstance.h"
#include "ProgressDialog.h"
#include "modplatform/ModCatalog.h"
#include "modplatform/modrinth/ModIdentification.h"
#include "net/ChecksumValidator.h"
#include "net/Download.h"
#include <QCloseEvent>
#include <QFutureWatcher>
#include <QProgressDialog>
#include <QtConcurrentRun>
#include <atomic>
#include <nonstd/optional>

namespace ModCatalog {

inline QString stagedModPath(const QDir &staging, int index)
{
    return staging.filePath(QString::number(index) + ".jar");
}

inline bool downloadModFiles(QWidget *parent, const QDir &staging, const QList<Release> &releases, const QString &title)
{
    NetJob job(title, APPLICATION->network());
    for (int i = 0; i < releases.size(); ++i) {
        const auto &release = releases.at(i);
        auto action = Net::Download::makeFile(release.url, stagedModPath(staging, i));
        action->setStallTimeout(30000);
        action->addValidator(new Net::ChecksumValidator(QCryptographicHash::Sha512, release.sha512));
        job.addNetAction(action);
    }
    ProgressDialog progress(parent);
    progress.setWindowTitle(title);
    progress.setSkipButton(true, QObject::tr("Cancel"));
    return progress.execWithTask(&job) == QDialog::Accepted;
}

inline void rememberModFiles(const QList<Release> &releases)
{
    Modrinth::Identities identities;
    for (const auto &release : releases) {
        identities.insert(QString::fromLatin1(release.sha512.toHex()),
                          {release.projectId, release.versionId, release.version, {}});
    }
    Modrinth::rememberIdentities(identities);
}

// The dialog must stay modal until a write has completed or rolled back.
// Read-only work owns its inputs and can finish after the dialog is dismissed.
class FileProgress : public QProgressDialog
{
public:
    FileProgress(QWidget *parent, const QString &label, bool cancellable)
        : QProgressDialog(label, cancellable ? tr("Cancel") : QString(), 0, 0, parent), m_cancellable(cancellable)
    {
        setWindowTitle(label);
        setMinimumDuration(0);
        if (!cancellable)
            setWindowFlags(windowFlags() & ~Qt::WindowCloseButtonHint);
    }

    void reject() override
    {
        if (m_cancellable)
            QProgressDialog::reject();
    }

    void closeEvent(QCloseEvent *event) override
    {
        if (m_cancellable)
            QProgressDialog::closeEvent(event);
        else
            event->ignore();
    }

private:
    bool m_cancellable;
};

template<typename Result, typename Work>
nonstd::optional<Result> runFileOperation(QWidget *parent, BaseInstance *instance, const QString &label,
                                         Work work, bool cancellable = false)
{
    if (instance->isRunning() || instance->currentStatus() == BaseInstance::Status::Gone)
        return nonstd::nullopt;
    FileProgress progress(parent, label, cancellable);
    auto stopped = std::make_shared<std::atomic_bool>(false);
    QObject::connect(instance, &BaseInstance::runningStatusChanged, &progress, [stopped](bool running) {
        if (running)
            *stopped = true;
    });
    QObject::connect(instance, &BaseInstance::statusChanged, &progress, [stopped](BaseInstance::Status, BaseInstance::Status status) {
        if (status == BaseInstance::Status::Gone)
            *stopped = true;
    });
    QFutureWatcher<Result> watcher;
    QObject::connect(&watcher, &QFutureWatcher<Result>::finished, &progress, &QDialog::accept);
    watcher.setFuture(QtConcurrent::run([work, stopped] { return work(*stopped); }));
    if (progress.exec() != QDialog::Accepted || !watcher.isFinished()) {
        *stopped = true;
        return nonstd::nullopt;
    }
    return watcher.result();
}

}
