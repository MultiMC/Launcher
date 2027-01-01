#include "ModrinthTools.h"
#include "DesktopServices.h"
#include "ModFileOperation.h"
#include "ui/GuiUtil.h"
#include "ProgressDialog.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/PackProfile.h"
#include "modplatform/modrinth/ModIdentification.h"
#include "modplatform/modrinth/PackComparison.h"

#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFontDatabase>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace ModrinthTools {
using namespace Modrinth;

class Report : public QDialog
{
public:
    enum { PriorityRole = Qt::UserRole + 2 };

    Report(QWidget *parent, const QString &title, const QStringList &columns) : QDialog(parent)
    {
        setWindowTitle(title);
        auto layout = new QVBoxLayout(this);
        summary = new QLabel;
        summary->setTextFormat(Qt::PlainText);
        summary->setWordWrap(true);
        summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        layout->addWidget(summary);
        auto filter = new QLineEdit;
        filter->setPlaceholderText(tr("Filter results"));
        filter->setClearButtonEnabled(true);
        layout->addWidget(filter);
        table = new QTreeWidget;
        table->setRootIsDecorated(false);
        table->setAlternatingRowColors(true);
        table->setHeaderLabels(columns);
        table->setTextElideMode(Qt::ElideMiddle);
        table->header()->setSectionResizeMode(QHeaderView::Interactive);
        table->setUniformRowHeights(true);
        layout->addWidget(table, 1);
        buttons = new QDialogButtonBox(QDialogButtonBox::Close);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(filter, &QLineEdit::textChanged, this, &Report::filterRows);
    }

    void filterRows(const QString &query)
    {
        QTreeWidgetItem *first = nullptr;
        for (int i = 0; i < table->topLevelItemCount(); ++i) {
            auto row = table->topLevelItem(i);
            bool match = query.isEmpty();
            for (int j = 0; !match && j < table->columnCount(); ++j)
                match = row->text(j).contains(query, Qt::CaseInsensitive);
            row->setHidden(!match);
            if (match && (!first || row->data(0, PriorityRole).toInt() > first->data(0, PriorityRole).toInt()))
                first = row;
        }
        if (!table->currentItem() || table->currentItem()->isHidden())
            table->setCurrentItem(first);
    }

    QLabel *summary;
    QTreeWidget *table;
    QDialogButtonBox *buttons;
};

void identify(QWidget *parent, const QDir &mods)
{
    IdentifyTask task(mods);
    ProgressDialog progress(parent);
    progress.setWindowTitle(QObject::tr("Identify Mods"));
    progress.setSkipButton(true, QObject::tr("Cancel"));
    if (progress.execWithTask(&task) != QDialog::Accepted)
        return;

    Report report(parent, QObject::tr("Identify Mods"), {QObject::tr("Installed file"), QObject::tr("Modrinth project"),
                                                        QObject::tr("Version"), QObject::tr("SHA-512")});
    GuiUtil::resizeToScreen(&report, QSize(1080, 480));
    int found = 0;
    int pending = 0;
    for (const auto &file : task.files) {
        const auto id = task.matches.value(file.hash);
        QString title;
        if (!id.projectId.isEmpty()) {
            title = id.title.isEmpty() ? id.projectId : id.title;
            ++found;
        } else if (file.hash.isEmpty()) {
            title = QObject::tr("Unreadable");
        } else if (task.unknown.contains(file.hash)) {
            title = QObject::tr("No exact match");
        } else {
            title = QObject::tr("Lookup failed — retry later");
            ++pending;
        }
        auto row = new QTreeWidgetItem(report.table, {file.fileInfo.fileName(), title, id.version, file.hash});
        row->setData(0, Qt::UserRole, id.projectId);
        row->setData(0, Qt::UserRole + 1, id.versionId);
        row->setToolTip(0, file.fileInfo.fileName());
        row->setToolTip(2, id.version);
        row->setToolTip(3, file.hash);
    }
    report.summary->setText(QObject::tr("Identified %1 of %2 JARs, including disabled mods.").arg(found).arg(task.files.size()));
    if (pending)
        report.summary->setText(report.summary->text() + QObject::tr(" %1 lookups could not complete.").arg(pending));
    report.table->setColumnWidth(0, 400);
    report.table->setColumnWidth(1, 200);
    report.table->setColumnWidth(2, 270);
    auto open = report.buttons->addButton(QObject::tr("Open on Modrinth"), QDialogButtonBox::ActionRole);
    auto copy = report.buttons->addButton(QObject::tr("Copy SHA-512"), QDialogButtonBox::ActionRole);
    open->setEnabled(false);
    copy->setEnabled(false);
    QObject::connect(report.table, &QTreeWidget::currentItemChanged, &report, [open, copy](QTreeWidgetItem *row) {
        open->setEnabled(row && !row->data(0, Qt::UserRole).toString().isEmpty());
        copy->setEnabled(row && !row->text(3).isEmpty());
    });
    QObject::connect(copy, &QPushButton::clicked, &report, [&] {
        auto row = report.table->currentItem();
        if (row && !row->isHidden())
            QApplication::clipboard()->setText(row->text(3));
    });
    QObject::connect(open, &QPushButton::clicked, &report, [&] {
        auto row = report.table->currentItem();
        if (!row || row->isHidden())
            return;
        auto project = QUrl::toPercentEncoding(row->data(0, Qt::UserRole).toString());
        auto version = QUrl::toPercentEncoding(row->data(0, Qt::UserRole + 1).toString());
        DesktopServices::openUrl(QUrl::fromEncoded("https://modrinth.com/mod/" + project + "/version/" + version));
    });
    report.table->setSortingEnabled(true);
    report.table->sortByColumn(0, Qt::AscendingOrder);
    report.filterRows({});
    report.exec();
}

static QString recommendation(Decision decision, bool absent, bool added)
{
    switch (decision) {
    case Decision::Unchanged: return QObject::tr("Unchanged");
    case Decision::AlreadyMatches: return QObject::tr("Already matches");
    case Decision::KeepLocal: return QObject::tr("Keep local");
    case Decision::Conflict: return QObject::tr("Conflict");
    case Decision::Review: return QObject::tr("Check for replacement");
    case Decision::TakeIncoming:
        if (absent)
            return QObject::tr("Remove");
        return added ? QObject::tr("Add") : QObject::tr("Update");
    }
    return {};
}

static QString describe(const File &file)
{
    if (file.path.isEmpty())
        return QObject::tr("Absent");
    if (file.unreadable)
        return file.path + "\n" + QObject::tr("Cannot be read");
    return file.path + "\n" + (file.disabled ? QObject::tr("Disabled · ") : QString()) + file.sha512.left(12);
}

static void showComparison(QWidget *parent, const Comparison &data)
{
    Report report(parent, QObject::tr("Compare Pack"), {QObject::tr("Recommendation"), QObject::tr("Original pack"),
                                                       QObject::tr("Local instance"), QObject::tr("Incoming pack")});
    GuiUtil::resizeToScreen(&report, QSize(1140, 620));
    report.table->setUniformRowHeights(false);
    report.table->setWordWrap(false);
    report.table->setColumnWidth(0, 195);
    for (int i = 1; i <= 3; ++i)
        report.table->header()->setSectionResizeMode(i, QHeaderView::Stretch);
    auto previews = new QSplitter;
    QList<QPlainTextEdit *> texts;
    for (int i = 1; i <= 3; ++i) {
        auto pane = new QWidget;
        auto layout = new QVBoxLayout(pane);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(new QLabel(report.table->headerItem()->text(i)));
        auto text = new QPlainTextEdit;
        text->setReadOnly(true);
        text->setLineWrapMode(QPlainTextEdit::NoWrap);
        text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        texts << text;
        layout->addWidget(text);
        previews->addWidget(pane);
    }
    previews->hide();
    static_cast<QVBoxLayout *>(report.layout())->insertWidget(3, previews, 1);
    QObject::connect(report.table, &QTreeWidget::currentItemChanged, &report, [texts, previews](QTreeWidgetItem *row) {
        bool show = false;
        for (int i = 0; i < texts.size(); ++i) {
            auto value = row ? row->data(i + 1, Qt::UserRole) : QVariant();
            show |= value.isValid();
            texts[i]->setPlainText(value.toString());
            texts[i]->setPlaceholderText(value.isValid() ? QObject::tr("Empty file") : QObject::tr("No text preview"));
        }
        previews->setVisible(show);
    });
    int conflicts = 0;
    int changed = 0;
    auto append = [&](Decision decision, const QStringList &values, QString action) {
        auto row = new QTreeWidgetItem(report.table, QStringList{action} + values);
        for (int i = 0; i < values.size(); ++i)
            row->setToolTip(i + 1, values[i]);
        if (decision == Decision::Conflict || decision == Decision::Review) {
            row->setData(0, Report::PriorityRole, decision == Decision::Conflict ? 2 : 1);
            ++conflicts;
            row->setIcon(0, report.style()->standardIcon(QStyle::SP_MessageBoxWarning));
        }
        if (decision != Decision::Unchanged)
            ++changed;
        return row;
    };
    for (const auto &component : componentIds().keys()) {
        auto base = data.base.components.value(component);
        auto local = data.local.components.value(component);
        auto incoming = data.incoming.components.value(component);
        auto decision = decide(base, local, incoming);
        if (decision == Decision::Unchanged)
            continue;
        auto label = [&](const QString &value) { return value.isEmpty() ? QObject::tr("Absent") : component + " " + value; };
        append(decision, {label(base), label(local), label(incoming)}, recommendation(decision, incoming.isEmpty(), base.isEmpty()));
    }
    for (const auto &change : data.changes) {
        if (change.decision == Decision::Unchanged)
            continue;
        auto action = recommendation(change.decision, change.incoming.path.isEmpty(), change.base.path.isEmpty());
        if (change.local.unreadable)
            action = QObject::tr("Check file");
        if (change.preserveToggle && change.decision == Decision::TakeIncoming)
            action += change.local.disabled ? QObject::tr("\nKeep disabled") : QObject::tr("\nKeep enabled");
        auto row = append(change.decision, {describe(change.base), describe(change.local), describe(change.incoming)}, action);
        int column = 1;
        for (const auto &file : {change.base, change.local, change.incoming}) {
            if (!file.text.isNull())
                row->setData(column, Qt::UserRole, file.text);
            row->setToolTip(column++, file.diskPath() + "\n" + file.sha512);
        }
    }
    report.summary->setText(QObject::tr("%1 %2 → %3 %4\n%5 changes, %6 needing review. Preview only. No files will be changed.")
        .arg(data.base.name, data.base.version, data.incoming.name, data.incoming.version).arg(changed).arg(conflicts));
    report.table->setSortingEnabled(true);
    report.table->sortByColumn(0, Qt::AscendingOrder);
    report.filterRows({});
    report.exec();
}

void compare(QWidget *parent, MinecraftInstance *instance)
{
    const QDir root(instance->instanceRoot());
    const QDir game(instance->gameRoot());
    const auto filter = QObject::tr("Modrinth packs (*.mrpack *.zip)");
    QString original;
    if (!QFileInfo::exists(PackManifest::snapshotPath(root))) {
        original = QFileDialog::getOpenFileName(parent, QObject::tr("No snapshot — choose the original pack first"), {}, filter);
        if (original.isEmpty() || instance->currentStatus() == BaseInstance::Status::Gone)
            return;
    }
    auto update = QFileDialog::getOpenFileName(parent, QObject::tr("Choose the incoming pack release"), {}, filter);
    if (update.isEmpty() || instance->isRunning() || instance->currentStatus() == BaseInstance::Status::Gone)
        return;
    QMap<QString, QString> versions;
    for (auto it = componentIds().cbegin(); it != componentIds().cend(); ++it) {
        auto component = instance->getPackProfile()->getComponent(it.value());
        if (component && component->isEnabled())
            versions.insert(it.key(), component->getVersion().isEmpty() ? component->m_version : component->getVersion());
    }

    auto comparison = std::make_shared<Comparison>();
    const auto error = ModCatalog::runFileOperation<QString>(parent, instance, QObject::tr("Comparing files…"),
        [root, game, versions, original, update, comparison](const std::atomic_bool &stopped) -> QString {
            QTemporaryDir extracted;
            if (!extracted.isValid())
                return QObject::tr("Cannot create temporary folder.");
            try {
                *comparison = comparePacks(root, game, versions, original, update, QDir(extracted.path()), &stopped);
            } catch (const Exception &error) {
                return error.cause();
            }
            return {};
        }, true);
    if (!error || instance->currentStatus() == BaseInstance::Status::Gone || instance->isRunning())
        return;
    if (!error->isEmpty()) {
        QMessageBox::warning(parent, QObject::tr("Compare Pack"), *error);
        return;
    }
    showComparison(parent, *comparison);
}

}
