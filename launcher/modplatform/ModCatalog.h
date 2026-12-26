#pragma once

#include <QDir>
#include <QJsonDocument>
#include <QUrl>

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
};

struct Catalog {
    Source source;
    QString minecraft;
    QString loader;

    QUrl searchUrl(const QString &query, int offset) const;
    QList<Project> projects(const QJsonDocument &document, const QString &query) const;
    QUrl versionsUrl(const QString &id) const;
    QList<Release> releases(const QJsonDocument &document, const QString &id) const;
};

QByteArray parseSha512(const QByteArray &text);
QString installedFile(const QDir &mods, qint64 size, const QByteArray &sha512);
bool available(const QDir &mods, const QString &name);
}
