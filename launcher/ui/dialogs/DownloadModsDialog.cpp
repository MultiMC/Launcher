#include "DownloadModsDialog.h"

#include "Application.h"
#include "BuildConfig.h"
#include "ProgressDialog.h"
#include "minecraft/mod/ModFolderModel.h"
#include "net/ChecksumValidator.h"
#include "net/NetJob.h"
#include "ui/pages/modplatform/import_ftb/Model.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>

using namespace ModCatalog;

DownloadModsDialog::DownloadModsDialog(BaseInstance *instance, ModFolderModel &mods,
                                       const QString &minecraft, const QString &loader, QWidget *parent)
    : QDialog(parent), m_instance(instance), m_mods(mods), m_catalog{Source::Modrinth, minecraft, loader}
{
    setWindowTitle(tr("Download Mods"));
    resize(740, 460);
    auto layout = new QVBoxLayout(this);
    auto searchBar = new QHBoxLayout;
    m_source = new QComboBox;
    m_source->addItem("Modrinth");
    m_source->addItem("Feed The Beast");
    m_search = new QLineEdit;
    m_search->setPlaceholderText(tr("Search mods"));
    m_search->setClearButtonEnabled(true);
    auto find = new QPushButton(tr("Search"));
    find->setDefault(true);
    searchBar->addWidget(m_source);
    searchBar->addWidget(m_search, 1);
    searchBar->addWidget(find);
    layout->addLayout(searchBar);

    auto content = new QHBoxLayout;
    auto left = new QVBoxLayout;
    m_results = new QListWidget;
    left->addWidget(m_results);
    auto pages = new QHBoxLayout;
    m_previous = new QPushButton(tr("Previous"));
    m_next = new QPushButton(tr("Next"));
    pages->addWidget(m_previous);
    pages->addWidget(m_next);
    left->addLayout(pages);
    content->addLayout(left, 1);

    auto details = new QVBoxLayout;
    auto target = new QLabel(tr("Minecraft %1 · %2").arg(minecraft, loader));
    target->setTextFormat(Qt::PlainText);
    QFont font = target->font();
    font.setBold(true);
    target->setFont(font);
    details->addWidget(target);
    m_description = new QLabel;
    m_file = new QLabel;
    m_status = new QLabel;
    for (auto label : {m_description, m_file, m_status}) {
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    }
    details->addWidget(m_description);
    details->addStretch();
    details->addWidget(new QLabel(tr("Version")));
    m_versions = new QComboBox;
    m_versions->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    details->addWidget(m_versions);
    details->addWidget(m_file);
    m_versionLink = new QLabel;
    m_versionLink->setOpenExternalLinks(true);
    details->addWidget(m_versionLink);
    content->addLayout(details, 1);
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

void DownloadModsDialog::search(int offset)
{
    m_catalog.source = m_source->currentIndex() == 0 ? Source::Modrinth : Source::FTB;
    auto query = m_search->text().trimmed();
    m_offset = query == m_query ? offset : 0;
    m_query = query;
    m_results->clear();
    selectProject(-1);
    m_next->setEnabled(false);
    m_previous->setEnabled(m_offset > 0);
    m_status->setText(tr("Searching…"));
    request(m_catalog.searchUrl(m_query, m_offset), [this](const QJsonDocument &document) {
        m_projects = m_catalog.projects(document, m_query);
        for (const auto &project : m_projects)
            m_results->addItem(project.name);
        m_next->setEnabled(document.object().value("total_hits").toInt() > m_offset + 25);
        m_status->setText(m_projects.isEmpty() ? tr("No mods found for this loader and search.") : tr("Select a mod to see versions."));
    });
}

void DownloadModsDialog::selectProject(int row)
{
    cancelRequest();
    m_versions->clear();
    m_releases.clear();
    m_description->clear();
    m_file->clear();
    m_versionLink->clear();
    m_install->setEnabled(false);
    if (row < 0)
        return;
    auto project = m_projects.at(row);
    m_description->setText(project.description);
    m_status->setText(tr("Loading versions…"));
    request(m_catalog.versionsUrl(project.id), [this, project](const QJsonDocument &document) {
        m_releases = m_catalog.releases(document, project.id);
        if (m_releases.isEmpty()) {
            m_status->setText(tr("No matching versions for this Minecraft version and loader."));
            return;
        }
        for (const auto &release : m_releases)
            m_versions->addItem(release.version);
    });
}

void DownloadModsDialog::selectRelease(int index)
{
    m_install->setEnabled(false);
    if (index < 0)
        return;
    const auto &release = m_releases.at(index);
    m_file->setText(release.filename);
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
    if (m_instance->isRunning() || !available(m_mods.dir(), release.filename)
        || !QFile::rename(path, m_mods.dir().filePath(release.filename))) {
        m_status->setText(tr("Could not install %1. Check for an existing file.").arg(release.filename));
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
    for (const auto &file : files) {
        auto name = QFileInfo(file).fileName();
        if (available(m_mods.dir(), name) && QFile::copy(file, m_mods.dir().filePath(name)))
            ++copied;
    }
    m_mods.update();
    selectRelease(m_versions->currentIndex());
    m_status->setText(tr("Copied %1 of %2 mods. Existing files are kept.").arg(copied).arg(files.size()));
}
