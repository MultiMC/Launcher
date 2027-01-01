#include "DownloadModsDialog.h"

#include "Application.h"
#include "BuildConfig.h"
#include "ModFileOperation.h"
#include "modplatform/ModDependencyTask.h"
#include "ProgressDialog.h"
#include "minecraft/mod/ModFolderModel.h"
#include "net/NetJob.h"
#include "ui/widgets/DetailRowDelegate.h"
#include "ui/widgets/ElidedLabel.h"
#include "ui/GuiUtil.h"

#include <QBuffer>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QImageReader>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmapCache>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

using namespace ModCatalog;

class GalleryPreview : public QWidget
{
public:
    void setImage(const QPixmap &image, bool icon = false)
    {
        m_image = image;
        m_icon = icon;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        if (m_image.isNull())
            return;
        QPainter painter(this);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const auto bounds = m_icon ? size().boundedTo(QSize(160, 160)) : size();
        const auto fit = m_image.size().scaled(bounds, Qt::KeepAspectRatio);
        painter.drawPixmap(QStyle::alignedRect(layoutDirection(), Qt::AlignCenter, fit, rect()), m_image);
    }

private:
    QPixmap m_image;
    bool m_icon = false;
};

DownloadModsDialog::DownloadModsDialog(BaseInstance *instance, ModFolderModel &mods,
                                       const QString &minecraft, const QString &loader, QWidget *parent)
    : QDialog(parent), m_instance(instance), m_mods(mods), m_catalog{minecraft, loader}
{
    setWindowTitle(tr("Download Mods"));
    GuiUtil::resizeToScreen(this, QSize(900, 640));
    auto layout = new QVBoxLayout(this);
    auto searchBar = new QHBoxLayout;
    m_search = new QLineEdit;
    m_search->setPlaceholderText(tr("Search Modrinth mods"));
    m_search->setClearButtonEnabled(true);
    auto find = new QPushButton(tr("Search"));
    find->setDefault(true);
    searchBar->addWidget(m_search, 1);
    searchBar->addWidget(find);
    auto loaderName = loader == "neoforge" ? QString("NeoForge") : loader.left(1).toUpper() + loader.mid(1);
    auto target = new QLabel(tr("Minecraft %1 · %2").arg(minecraft, loaderName));
    target->setTextFormat(Qt::PlainText);
    searchBar->addSpacing(8);
    searchBar->addWidget(target);
    layout->addLayout(searchBar);

    auto content = new QHBoxLayout;
    auto left = new QVBoxLayout;
    m_results = new QListWidget;
    m_results->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_results->setUniformItemSizes(true);
    m_results->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_results->setItemDelegate(new DetailRowDelegate(QSize(48, 48), Qt::UserRole,
        [](QPainter &painter, const QRectF &rect, const QModelIndex &index) {
            auto icon = index.data(Qt::DecorationRole).value<QIcon>();
            icon.paint(&painter, rect.toRect());
        }, m_results));
    left->addWidget(m_results);
    auto pages = new QHBoxLayout;
    m_previous = new QPushButton(tr("Previous"));
    m_next = new QPushButton(tr("Next"));
    pages->addWidget(m_previous);
    m_page = new QLabel;
    pages->addWidget(m_page, 1, Qt::AlignCenter);
    pages->addWidget(m_next);
    left->addLayout(pages);
    content->addLayout(left, 1);

    auto details = new QVBoxLayout;
    content->setSpacing(18);
    details->setSpacing(10);
    auto heading = new QHBoxLayout;
    m_icon = new QLabel;
    m_icon->setFixedSize(64, 64);
    m_icon->setAlignment(Qt::AlignCenter);
    heading->addWidget(m_icon);
    auto names = new QVBoxLayout;
    m_title = new ElidedLabel;
    auto font = m_title->font();
    font.setBold(true);
    font.setPointSizeF(font.pointSizeF() * 1.25);
    m_title->setFont(font);
    m_author = new ElidedLabel;
    names->addWidget(m_title);
    names->addWidget(m_author);
    names->setSpacing(2);
    heading->addLayout(names, 1);
    details->addLayout(heading);
    m_description = new QLabel;
    m_file = new ElidedLabel;
    m_status = new ElidedLabel;
    for (auto label : {m_title, m_author, m_description, m_file, m_status}) {
        label->setTextFormat(Qt::PlainText);
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }
    m_description->setWordWrap(true);
    m_description->setTextInteractionFlags(Qt::TextSelectableByMouse);
    details->addWidget(m_description);
    m_preview = new GalleryPreview;
    details->addWidget(m_preview, 1);
    m_galleryControls = new QWidget;
    auto gallery = new QHBoxLayout(m_galleryControls);
    gallery->setContentsMargins(0, 0, 0, 0);
    auto back = new QToolButton;
    auto forward = new QToolButton;
    back->setArrowType(Qt::LeftArrow);
    back->setToolTip(tr("Previous image"));
    forward->setArrowType(Qt::RightArrow);
    forward->setToolTip(tr("Next image"));
    m_position = new QLabel;
    gallery->addStretch();
    gallery->addWidget(back);
    gallery->addWidget(m_position);
    gallery->addWidget(forward);
    gallery->addStretch();
    details->addWidget(m_galleryControls);
    connect(back, &QToolButton::clicked, this, [this] { showPreview(m_slide - 1); });
    connect(forward, &QToolButton::clicked, this, [this] { showPreview(m_slide + 1); });
    details->addWidget(new QLabel(tr("Version")));
    m_versions = new QComboBox;
    m_versions->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    details->addWidget(m_versions);
    details->addWidget(m_file);
    m_versionLink = new QLabel;
    m_versionLink->setOpenExternalLinks(true);
    details->addWidget(m_versionLink);
    content->addLayout(details, 1);
    m_status->setMinimumHeight(fontMetrics().height());
    layout->addLayout(content, 1);
    layout->addWidget(m_status);

    auto buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    auto packs = buttons->addButton(tr("From installed pack"), QDialogButtonBox::ActionRole);
    auto menu = new QMenu(packs);
    packs->setMenu(menu);
    connect(menu, &QMenu::aboutToShow, this, [this, menu] { populatePacks(menu); });
    m_install = buttons->addButton(tr("Install"), QDialogButtonBox::ActionRole);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(find, &QPushButton::clicked, this, [this] { search(0); });
    connect(m_previous, &QPushButton::clicked, this, [this] { search(m_offset - 25); });
    connect(m_next, &QPushButton::clicked, this, [this] { search(m_offset + 25); });
    connect(m_results, &QListWidget::currentRowChanged, this, &DownloadModsDialog::selectProject);
    connect(m_versions, static_cast<void (QComboBox::*)(int)>(&QComboBox::currentIndexChanged),
            this, &DownloadModsDialog::selectRelease);
    connect(m_install, &QPushButton::clicked, this, &DownloadModsDialog::install);
    connect(instance, &BaseInstance::runningStatusChanged, this, [this](bool running) {
        if (running)
            reject();
    });
    search(0);
}

DownloadModsDialog::~DownloadModsDialog()
{
    cancelRequest();
    clearArtwork();
}

void DownloadModsDialog::cancelRequest()
{
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
}

void DownloadModsDialog::request(const QUrl &url, std::function<void(const QJsonDocument &)> done)
{
    cancelRequest();
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, BuildConfig.USER_AGENT);
    m_reply = APPLICATION->network()->get(request);
    QTimer::singleShot(30000, m_reply, &QNetworkReply::abort);
    connect(m_reply, &QNetworkReply::finished, this, [this, done] {
        auto reply = m_reply;
        m_reply = nullptr;
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            m_status->setText(tr("Request failed. %1").arg(reply->errorString()));
            return;
        }
        auto document = QJsonDocument::fromJson(reply->readAll());
        if (document.isNull()) {
            m_status->setText(tr("The provider returned invalid data."));
            return;
        }
        done(document);
    });
}

QNetworkReply *DownloadModsDialog::loadImage(const QUrl &url, std::function<void(const QPixmap &)> display)
{
    if (url.isEmpty())
        return nullptr;
    const auto key = url.toString();
    QPixmap cached;
    if (QPixmapCache::find(key, &cached)) {
        display(cached);
        return nullptr;
    }

    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, BuildConfig.USER_AGENT);
    request.setPriority(QNetworkRequest::LowPriority);
    auto reply = APPLICATION->network()->get(request);
    QTimer::singleShot(15000, reply, &QNetworkReply::abort);
    connect(reply, &QNetworkReply::readyRead, reply, [reply] {
        if (reply->bytesAvailable() > 4 * 1024 * 1024)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply, key, display] {
        m_icons.remove(reply);
        if (m_previewReply == reply)
            m_previewReply = nullptr;
        if (reply->error() != QNetworkReply::NoError)
            return;
        QBuffer data;
        data.setData(reply->readAll());
        data.open(QIODevice::ReadOnly);
        QImageReader reader(&data);
        const auto format = reader.format();
        if (format != "png" && format != "jpeg" && format != "webp" && format != "gif")
            return;
        const auto size = reader.size();
        if (size.isEmpty() || qint64(size.width()) * size.height() > 16000000)
            return;
        if (size.width() > 800 || size.height() > 800)
            reader.setScaledSize(size.scaled(800, 800, Qt::KeepAspectRatio));
        auto image = QPixmap::fromImage(reader.read());
        if (image.isNull())
            return;
        QPixmapCache::insert(key, image);
        display(image);
    });
    return reply;
}

void DownloadModsDialog::clearArtwork()
{
    cancelPreview();
    for (auto reply : m_icons) {
        reply->disconnect(this);
        reply->abort();
    }
    m_icons.clear();
}

void DownloadModsDialog::cancelPreview()
{
    if (m_previewReply) {
        m_previewReply->disconnect(this);
        m_previewReply->abort();
        m_previewReply = nullptr;
    }
}

void DownloadModsDialog::updateProjectIcon()
{
    const auto row = m_results->currentRow();
    const auto icon = m_results->item(row)->icon();
    const auto hasGallery = !m_projects.at(row).gallery.isEmpty();
    m_icon->setVisible(hasGallery);
    if (hasGallery)
        m_icon->setPixmap(icon.pixmap(64));
    else
        m_preview->setImage(icon.pixmap(256), true);
}

void DownloadModsDialog::addProject(const Project &project)
{
    auto item = new QListWidgetItem(APPLICATION->getThemedIcon("modrinth"), project.name, m_results);
    const auto subtitle = project.author + tr(" · %1 downloads").arg(QLocale().toString(project.downloads));
    item->setData(Qt::UserRole, subtitle);
    auto reply = loadImage(project.icon, [this, item](const QPixmap &image) {
        item->setIcon(QIcon(image));
        if (m_results->currentItem() == item)
            updateProjectIcon();
    });
    if (reply)
        m_icons.insert(reply);
}

void DownloadModsDialog::showPreview(int index)
{
    cancelPreview();
    m_preview->setImage({});
    const int row = m_results->currentRow();
    const auto gallery = row < 0 ? QList<QUrl>() : m_projects.at(row).gallery;
    m_galleryControls->setVisible(gallery.size() > 1);
    if (gallery.isEmpty())
        return;
    m_slide = (index + gallery.size()) % gallery.size();
    m_position->setText(tr("%1 of %2").arg(m_slide + 1).arg(gallery.size()));
    m_previewReply = loadImage(gallery.at(m_slide), [this](const QPixmap &image) {
        m_preview->setImage(image);
    });
}

void DownloadModsDialog::search(int offset)
{
    auto query = m_search->text().trimmed();
    m_offset = query == m_query ? offset : 0;
    m_query = query;
    clearArtwork();
    m_results->clear();
    m_page->clear();
    selectProject(-1);
    m_next->setEnabled(false);
    m_previous->setEnabled(m_offset > 0);
    m_status->setText(tr("Searching…"));
    request(m_catalog.searchUrl(m_query, m_offset), [this](const QJsonDocument &document) {
        m_projects = m_catalog.projects(document);
        for (const auto &project : m_projects)
            addProject(project);
        const int total = document.object().value("total_hits").toInt(m_projects.size());
        m_next->setEnabled(total > m_offset + 25);
        m_next->setVisible(total > 25);
        m_previous->setVisible(total > 25);
        m_page->setText(total > 25 ? tr("Page %1 of %2").arg(m_offset / 25 + 1).arg((total + 24) / 25)
                                   : (total == 1 ? tr("1 mod") : tr("%1 mods").arg(total)));
        if (m_projects.isEmpty())
            m_status->setText(tr("No mods found for this loader and search."));
        else
            m_results->setCurrentRow(0);
    });
}

void DownloadModsDialog::selectProject(int row)
{
    cancelRequest();
    m_versions->clear();
    m_releases.clear();
    m_icon->clear();
    m_title->clear();
    m_author->clear();
    m_description->clear();
    showPreview(0);
    m_file->clear();
    m_versionLink->clear();
    m_versionLink->hide();
    m_install->setEnabled(false);
    if (row < 0)
        return;
    auto project = m_projects.at(row);
    auto item = m_results->item(row);
    updateProjectIcon();
    m_title->setText(project.name);
    m_author->setText(item->data(Qt::UserRole).toString());
    m_description->setVisible(!project.description.isEmpty());
    m_description->setText(project.description);
    m_status->setText(tr("Loading versions…"));
    request(m_catalog.versionsUrl(project.id), [this, project](const QJsonDocument &document) {
        m_releases = m_catalog.releases(document, project.id);
        if (m_releases.isEmpty()) {
            m_status->setText(tr("No matching versions for this Minecraft version and loader."));
            return;
        }
        for (const auto &release : m_releases)
            m_versions->addItem(release.label());
    });
}

void DownloadModsDialog::selectRelease(int index)
{
    m_install->setEnabled(false);
    if (index < 0)
        return;
    const auto &release = m_releases.at(index);
    m_file->setText(release.filename);
    m_versionLink->setVisible(!release.versionId.isEmpty());
    if (!release.versionId.isEmpty()) {
        const auto project = m_projects.at(m_results->currentRow()).id;
        auto url = "https://modrinth.com/mod/" + project + "/version/" + QUrl::toPercentEncoding(release.versionId);
        m_versionLink->setText(QString("<a href='%1'>%2</a>").arg(url, tr("Version details and dependencies").toHtmlEscaped()));
    }
    const auto dir = m_mods.dir();
    const QFileInfo target(dir.filePath(release.filename));
    if (!available(dir, release.filename) && (!target.isFile() || target.isSymLink() || dir.exists(release.filename + ".disabled"))) {
        m_status->setText(tr("The destination is occupied or disabled."));
        return;
    }
    if (!release.dependencies.isEmpty())
        m_status->setText(tr("Required dependencies will be installed if needed."));
    else
        m_status->clear();
    m_install->setEnabled(true);
}

void DownloadModsDialog::install()
{
    const int index = m_versions->currentIndex();
    if (index < 0 || m_instance->isRunning() || m_instance->currentStatus() == BaseInstance::Status::Gone)
        return;
    const auto release = m_releases.at(index);
    const auto dir = m_mods.dir();
    DependencyTask dependencies(dir, m_catalog, {release});
    if (!release.dependencies.isEmpty()) {
        ProgressDialog progress(this);
        progress.setWindowTitle(tr("Checking required dependencies"));
        progress.setSkipButton(true, tr("Cancel"));
        if (progress.execWithTask(&dependencies) != QDialog::Accepted) {
            if (!dependencies.wasAborted())
                m_status->setText(dependencies.failReason());
            return;
        }
    }
    if (m_instance->isRunning() || m_instance->currentStatus() == BaseInstance::Status::Gone)
        return;
    const auto releases = QList<Release>{release} + dependencies.plan.downloads;
    QTemporaryDir staging(QDir::cleanPath(dir.absoluteFilePath("../.mod-install-XXXXXX")));
    if (!staging.isValid()) {
        m_status->setText(tr("Could not create a temporary folder."));
        return;
    }
    const QDir staged(staging.path());
    const auto path = stagedModPath(staged, 0);
    if (!downloadModFiles(this, staged, releases, tr("Downloading mods"))) {
        m_status->setText(tr("Download unsuccessful. No changes made."));
        return;
    }
    const auto plan = runFileOperation<InstallPlan>(this, m_instance, tr("Checking installed mods…"),
        [dir, path, release](const std::atomic_bool &) { return planInstall(dir, path, release); });
    if (!plan || m_instance->isRunning() || m_instance->currentStatus() == BaseInstance::Status::Gone)
        return;
    if (!plan->error.isEmpty()) {
        m_status->setText(plan->error);
        m_install->setEnabled(false);
        return;
    }
    const auto copies = plan->originals;
    if (!copies.isEmpty()) {
        QMessageBox question(QMessageBox::Question, tr("Replace installed mod?"),
            tr("Another version of this mod is installed:\n%1\n\nReplace it with %2?").arg(QStringList(copies.keys()).join('\n'), release.filename),
            QMessageBox::Cancel, this);
        question.setTextFormat(Qt::PlainText);
        auto replace = question.addButton(tr("Replace"), QMessageBox::AcceptRole);
        question.exec();
        if (question.clickedButton() != replace) {
            m_status->setText(tr("No changes made."));
            return;
        }
    }
    QList<FileChange> changes{{copies, path, release, false}};
    for (int i = 1; i < releases.size(); ++i)
        changes.append({{}, stagedModPath(staged, i), releases.at(i), true});
    const auto requiredInstalled = dependencies.plan.installed;
    const auto error = runFileOperation<QString>(this, m_instance, tr("Installing mods…"),
        [dir, changes, requiredInstalled](const std::atomic_bool &stopped) {
            return replaceMods(dir, changes, requiredInstalled, stopped);
        });
    if (!error)
        return;
    if (!error->isEmpty()) {
        m_status->setText(tr("Could not install %1. %2").arg(release.filename, *error));
        return;
    }
    rememberModFiles(releases);
    m_mods.update();
    m_install->setEnabled(false);
    m_status->setText(releases.size() == 1 ? tr("Installed %1").arg(release.filename)
        : tr("Installed %1 and %n required dependency(s).", nullptr, releases.size() - 1).arg(release.filename));
}

void DownloadModsDialog::populatePacks(QMenu *menu)
{
    menu->clear();
    auto addPack = [this, menu](const QString &title, const QString &path) {
        auto folder = QDir(path).filePath("mods");
        if (QDir(folder).exists())
            menu->addAction(title, this, [this, folder] { importMods(folder); });
    };

    auto scan = [&addPack](const QString &provider, const QDir &root) {
        for (const auto &pack : root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks))
            addPack(provider + " · " + pack.fileName(), pack.absoluteFilePath());
    };
#ifdef Q_OS_WIN
    const auto base = QDir(QString::fromLocal8Bit(qgetenv("APPDATA")));
    scan("Technic", base.filePath(".technic/modpacks"));
    scan("ATLauncher", base.filePath("ATLauncher/instances"));
#elif defined(Q_OS_MAC)
    const auto base = QDir(QDir::homePath() + "/Library/Application Support");
    scan("Technic", base.filePath("technic/modpacks"));
    scan("ATLauncher", base.filePath("ATLauncher/instances"));
#else
    scan("Technic", QDir::home().filePath(".technic/modpacks"));
    scan("ATLauncher", QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/ATLauncher/instances");
#endif
    if (!menu->isEmpty())
        menu->addSeparator();
    menu->addAction(tr("Browse for a pack folder…"), this, [this] {
        auto path = QFileDialog::getExistingDirectory(this, tr("Select an installed pack or its mods folder"));
        if (!path.isEmpty() && !m_instance->isRunning() && m_instance->currentStatus() != BaseInstance::Status::Gone)
            importMods(QDir(path).exists("mods") ? QDir(path).filePath("mods") : path);
    });
}

void DownloadModsDialog::importMods(const QString &folder)
{
    auto files = QFileDialog::getOpenFileNames(this, tr("Select mods compatible with Minecraft %1 and %2")
        .arg(m_catalog.minecraft, m_catalog.loader), folder, tr("Mods (*.jar)"));
    if (files.isEmpty())
        return;
    const auto dir = m_mods.dir();
    const auto copied = runFileOperation<int>(this, m_instance, tr("Copying mods…"), [dir, files](const std::atomic_bool &stopped) {
        QTemporaryDir staging(QDir::cleanPath(dir.absoluteFilePath("../.mod-copy-XXXXXX")));
        if (!staging.isValid())
            return 0;
        int count = 0;
        auto installed = enabledMods(dir);
        for (const auto &file : files) {
            if (stopped)
                break;
            const auto name = QFileInfo(file).fileName();
            const auto staged = QDir(staging.path()).filePath(name);
            if (!available(dir, name) || !QFile::copy(file, staged))
                continue;
            const auto id = modId(QFileInfo(staged));
            if (stopped || (!id.isEmpty() && installed.contains(id)) || !available(dir, name)
                || !QFile::rename(staged, dir.filePath(name)))
                continue;
            ++count;
            if (!id.isEmpty())
                installed.insert(id, name);
        }
        return count;
    });
    if (!copied)
        return;
    m_mods.update();
    selectRelease(m_versions->currentIndex());
    m_status->setText(tr("Copied %1 of %2 mods. Mods you already have are kept.").arg(*copied).arg(files.size()));
}
