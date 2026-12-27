#include "DownloadModsDialog.h"

#include "Application.h"
#include "BuildConfig.h"
#include "ProgressDialog.h"
#include "minecraft/mod/ModFolderModel.h"
#include "net/ChecksumValidator.h"
#include "net/NetJob.h"
#include "ui/pages/modplatform/import_ftb/Model.h"
#include "ui/widgets/DetailRowDelegate.h"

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
    : QDialog(parent), m_instance(instance), m_mods(mods), m_catalog{Source::Modrinth, minecraft, loader}
{
    setWindowTitle(tr("Download Mods"));
    resize(900, 640);
    auto layout = new QVBoxLayout(this);
    auto searchBar = new QHBoxLayout;
    m_source = new QComboBox;
    m_source->addItem(APPLICATION->getThemedIcon("modrinth"), "Modrinth");
    m_source->addItem(APPLICATION->getThemedIcon("ftb_logo"), "Feed The Beast");
    m_search = new QLineEdit;
    m_search->setPlaceholderText(tr("Search mods"));
    m_search->setClearButtonEnabled(true);
    auto find = new QPushButton(tr("Search"));
    find->setDefault(true);
    searchBar->addWidget(m_source);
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
    m_title = new QLabel;
    auto font = m_title->font();
    font.setBold(true);
    font.setPointSizeF(font.pointSizeF() * 1.25);
    m_title->setFont(font);
    m_author = new QLabel;
    names->addWidget(m_title);
    names->addWidget(m_author);
    names->setSpacing(2);
    heading->addLayout(names, 1);
    details->addLayout(heading);
    m_description = new QLabel;
    m_file = new QLabel;
    m_status = new QLabel;
    for (auto label : {m_title, m_author, m_description, m_file, m_status}) {
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    }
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
    connect(m_source, &QComboBox::currentTextChanged, this, [this] { search(0); });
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
    auto item = new QListWidgetItem(m_source->itemIcon(m_source->currentIndex()), project.name, m_results);
    QString subtitle = project.author;
    if (project.downloads >= 0)
        subtitle += tr(" · %1 downloads").arg(QLocale().toString(project.downloads));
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
    m_catalog.source = m_source->currentIndex() == 0 ? Source::Modrinth : Source::FTB;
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
        m_projects = m_catalog.projects(document, m_query);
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
    if (!available(m_mods.dir(), release.filename)) {
        m_status->setText(tr("This file is already installed, possibly disabled."));
        return;
    }
    if (m_catalog.source == Source::FTB)
        m_status->setText(tr("FTB compatibility is estimated from the release number. Check dependencies before playing."));
    else if (release.requiredDependencies)
        m_status->setText(tr("Install required dependencies separately (%n).", nullptr, release.requiredDependencies));
    else
        m_status->clear();
    m_install->setEnabled(true);
}

void DownloadModsDialog::install()
{
    const int index = m_versions->currentIndex();
    if (index < 0 || m_instance->isRunning())
        return;
    auto release = m_releases.at(index);
    QTemporaryDir staging;
    if (!staging.isValid()) {
        m_status->setText(tr("Could not create a temporary folder."));
        return;
    }
    auto download = [this](Net::Download::Ptr action, const QString &message) {
        action->setStallTimeout(30000);
        NetJob job(message, APPLICATION->network());
        job.addNetAction(action);
        ProgressDialog progress(this);
        progress.setSkipButton(true, tr("Cancel"));
        progress.setWindowTitle(message);
        if (progress.execWithTask(&job) != QDialog::Accepted) {
            m_status->setText(tr("Download unsuccessful. No changes made."));
            return false;
        }
        return true;
    };
    if (m_catalog.source == Source::FTB) {
        QByteArray checksum;
        auto url = QUrl(release.url.toString() + ".sha512");
        if (!download(Net::Download::makeByteArray(url, &checksum), tr("Fetching checksum")))
            return;
        release.sha512 = parseSha512(checksum);
    }
    if (release.sha512.isEmpty()) {
        m_status->setText(tr("Missing or invalid checksum."));
        return;
    }
    auto path = QDir(staging.path()).filePath(release.filename);
    auto action = Net::Download::makeFile(release.url, path);
    action->addValidator(new Net::ChecksumValidator(QCryptographicHash::Sha512, release.sha512));
    if (!download(action, tr("Downloading %1").arg(release.filename)))
        return;
    auto existing = installedFile(m_mods.dir(), QFileInfo(path).size(), release.sha512);
    if (!existing.isEmpty()) {
        m_status->setText(tr("Already installed as %1.").arg(existing));
        m_install->setEnabled(false);
        return;
    }
    const auto id = modId(QFileInfo(path));
    const QStringList copies = id.isEmpty() ? QStringList() : enabledMods(m_mods.dir()).values(id);
    if (!copies.isEmpty()) {
        QMessageBox question(QMessageBox::Question, tr("Replace installed mod?"),
            tr("Another version of this mod is installed:\n%1\n\nReplace it with %2?").arg(copies.join('\n'), release.filename),
            QMessageBox::Cancel, this);
        auto replace = question.addButton(tr("Replace"), QMessageBox::AcceptRole);
        question.exec();
        if (question.clickedButton() != replace) {
            m_status->setText(tr("No changes made."));
            return;
        }
    }
    if (m_instance->isRunning())
        return;
    const auto error = replaceMods(m_mods.dir(), copies, path, release.filename);
    if (!error.isEmpty()) {
        m_status->setText(tr("Could not install %1. %2").arg(release.filename, error));
        return;
    }
    m_mods.update();
    m_install->setEnabled(false);
    m_status->setText(tr("Installed %1").arg(release.filename));
}

void DownloadModsDialog::populatePacks(QMenu *menu)
{
    menu->clear();
    auto addPack = [this, menu](const QString &title, const QString &path) {
        auto folder = QDir(path).filePath("mods");
        if (QDir(folder).exists())
            menu->addAction(title, this, [this, folder] { importMods(folder); });
    };

    ImportFTB::Model ftb(this);
    ftb.reload();
    for (int i = 0; i < ftb.rowCount(QModelIndex()); ++i) {
        auto pack = ftb.index(i).data(Qt::UserRole).value<ImportFTB::Modpack>();
        if (pack.mcVersion == m_catalog.minecraft)
            addPack("FTB · " + pack.name, pack.instanceDir);
    }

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
        if (!path.isEmpty())
            importMods(QDir(path).exists("mods") ? QDir(path).filePath("mods") : path);
    });
}

void DownloadModsDialog::importMods(const QString &folder)
{
    auto files = QFileDialog::getOpenFileNames(this, tr("Select mods compatible with Minecraft %1 and %2")
        .arg(m_catalog.minecraft, m_catalog.loader), folder, tr("Mods (*.jar)"));
    if (files.isEmpty() || m_instance->isRunning())
        return;
    int copied = 0;
    auto installed = enabledMods(m_mods.dir());
    for (const auto &file : files) {
        const auto name = QFileInfo(file).fileName();
        const auto id = modId(QFileInfo(file));
        if (!available(m_mods.dir(), name) || (!id.isEmpty() && installed.contains(id))
            || !QFile::copy(file, m_mods.dir().filePath(name)))
            continue;
        ++copied;
        if (!id.isEmpty())
            installed.insert(id, name);
    }
    m_mods.update();
    selectRelease(m_versions->currentIndex());
    m_status->setText(tr("Copied %1 of %2 mods. Mods you already have are kept.").arg(copied).arg(files.size()));
}
