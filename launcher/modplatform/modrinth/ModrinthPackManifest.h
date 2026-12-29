/* Copyright 2022 kb1000
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#pragma once

#include <QCryptographicHash>
#include <QDir>
#include <QJsonObject>
#include <QMap>
#include <QUrl>
#include <atomic>

namespace Modrinth {

struct File
{
    QString path;
    QString source;
    QString project;
    QString sha512;
    QString text;
    bool optional = false;
    bool disabled = false;
    bool unreadable = false;

    QCryptographicHash::Algorithm hashAlgorithm = QCryptographicHash::Sha512;
    QByteArray hash;
    qint64 size = -1;
    QUrl download;

    QString diskPath() const;
    bool isMod() const;
    bool canToggle() const;
    void readConfigText(const QString &filename, qint64 &budget);
};

struct PackManifest
{
    static constexpr qint64 textBudget = 2 * 1024 * 1024;
    QString name;
    QString version;
    QString archiveHash;
    QString projectId;
    QString versionId;
    QMap<QString, QString> components;
    QMap<QString, File> files; // keyed by diskPath(), including .disabled

    static PackManifest readArchive(const QString &path, const QDir &extracted, bool caseInsensitive);
    static PackManifest load(const QDir &instance);
    static QString snapshotPath(const QDir &instance);
    void save(const QDir &instance) const;
    void mergeCaseVariants();
    void installOverrides(const QDir &extracted, const QDir &game) const;
    void verifyInstallation(const QDir &game, const std::atomic_bool *stopped = nullptr);
};

const QMap<QString, QString> &componentIds();
QString sha512(const QString &path);
QString checkedPath(QString path);
bool caseInsensitivePaths(const QDir &directory);
}
