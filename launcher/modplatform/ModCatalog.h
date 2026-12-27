#pragma once

#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMultiMap>
#include <QUrl>
#include <nonstd/optional>

namespace ModCatalog {

enum class Source { Modrinth, FTB };

struct Project {
    QString id;
    QString name;
    QString description;
    QString author;
    qint64 downloads;
    QUrl icon;
    QList<QUrl> gallery;
};

struct Release {
    QString version;
    QString filename;
    QUrl url;
    QByteArray sha512;
    QString versionId;
    int requiredDependencies;
    QString channel;

    QString label() const;
};

struct Catalog {
    Source source;
    QString minecraft;
    QString loader;

    QUrl searchUrl(const QString &query, int offset) const;
    QList<Project> projects(const QJsonDocument &document, const QString &query) const;
    QUrl versionsUrl(const QString &id) const;
    nonstd::optional<Release> release(const QJsonObject &version, const QString &id) const;
    QList<Release> releases(const QJsonDocument &document, const QString &id) const;
};

QJsonObject primaryFile(const QJsonObject &version);
QUrl ftbReleaseUrl(const QString &id, const QString &version);
QByteArray parseSha512(const QByteArray &text);
QString installedFile(const QDir &mods, qint64 size, const QByteArray &sha512);
bool available(const QDir &mods, const QString &name);
QString modId(const QFileInfo &jar);
QMultiMap<QString, QString> enabledMods(const QDir &mods);
QString replaceMods(const QDir &mods, const QStringList &old, const QString &staged, const QString &name);
}
