#pragma once

#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMultiMap>
#include <QUrl>
#include <nonstd/optional>
#include <atomic>

namespace ModCatalog {

struct Project {
    QString id;
    QString name;
    QString description;
    QString author;
    qint64 downloads;
    QUrl icon;
    QList<QUrl> gallery;
};

struct Dependency {
    QString projectId;
    QString versionId;
    QString filename;
};

struct Release {
    QString version;
    QString filename;
    QUrl url;
    QByteArray sha512;
    QString versionId;
    QList<Dependency> dependencies;
    QString channel;
    QString projectId;

    QString label() const;
};

struct Catalog {
    QString minecraft;
    QString loader;

    QUrl searchUrl(const QString &query, int offset) const;
    QList<Project> projects(const QJsonDocument &document) const;
    QUrl versionsUrl(const QString &id) const;
    nonstd::optional<Release> release(const QJsonObject &version, const QString &id) const;
    QList<Release> releases(const QJsonDocument &document, const QString &id) const;
};

QJsonObject primaryFile(const QJsonObject &version);
QByteArray parseSha512(const QByteArray &text);
QString installedFile(const QDir &mods, qint64 size, const QByteArray &sha512);
bool available(const QDir &mods, const QString &name);
QString modId(const QFileInfo &jar);
QMultiMap<QString, QString> enabledMods(const QDir &mods);
using Originals = QMap<QString, QString>; // file name -> expected SHA-512 (hex)
struct InstallPlan {
    Originals originals;
    QString error;
};
InstallPlan planInstall(const QDir &mods, const QString &staged, const Release &release);
struct FileChange {
    Originals originals;
    QString staged;
    Release release;
    bool dependency;
};
QString replaceMods(const QDir &mods, const QList<FileChange> &changes, const Originals &requiredInstalled,
                    const std::atomic_bool &cancelled);
QString replaceMods(const QDir &mods, const Originals &old, const QString &staged, const Release &release,
                    const std::atomic_bool &cancelled);
}
