#pragma once

#include "modplatform/ModCatalog.h"
#include <QDialog>
#include <functional>

class BaseInstance;
class ModFolderModel;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QMenu;
class QNetworkReply;
class QPushButton;

class DownloadModsDialog : public QDialog
{
    Q_OBJECT
public:
    DownloadModsDialog(BaseInstance *instance, ModFolderModel &mods, const QString &minecraft,
                       const QString &loader, QWidget *parent);
    ~DownloadModsDialog() override;

private:
    void cancelRequest();
    void request(const QUrl &url, std::function<void(const QJsonDocument &)> done);
    void search(int offset);
    void selectProject(int row);
    void selectRelease(int index);
    void install();
    void populatePacks(QMenu *menu);
    void importMods(const QString &folder);

    BaseInstance *m_instance;
    ModFolderModel &m_mods;
    ModCatalog::Catalog m_catalog;
    QList<ModCatalog::Project> m_projects;
    QList<ModCatalog::Release> m_releases;
    QNetworkReply *m_reply = nullptr;
    int m_offset = 0;
    QString m_query;

    QComboBox *m_source;
    QLineEdit *m_search;
    QListWidget *m_results;
    QPushButton *m_next;
    QPushButton *m_previous;
    QLabel *m_description;
    QComboBox *m_versions;
    QLabel *m_file;
    QLabel *m_versionLink;
    QLabel *m_status;
    QPushButton *m_install;
};
