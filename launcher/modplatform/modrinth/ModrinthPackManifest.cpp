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

#include "ModrinthPackManifest.h"

#include "FileSystem.h"
#include "Json.h"
#include "MMCZip.h"
#include "modplatform/ModCatalog.h"

#include <QDirIterator>
#include <QRegularExpression>
#include <QSet>
#include <quazip.h>

namespace Modrinth {

const QMap<QString, QString> &componentIds()
{
    static const QMap<QString, QString> ids = {
        {"minecraft", "net.minecraft"}, {"fabric-loader", "net.fabricmc.fabric-loader"},
        {"quilt-loader", "org.quiltmc.quilt-loader"}, {"forge", "net.minecraftforge"}, {"neoforge", "net.neoforged"}
    };
    return ids;
}

QString checkedPath(QString path)
{
    path.replace('\\', '/');
    if (path.isEmpty() || path.startsWith('/') || path.contains(':') || path.contains(QChar::Null)
        || path.split('/').contains("..") || path.endsWith('/') || QDir::cleanPath(path) == ".")
        throw Exception(QObject::tr("Invalid pack path: %1").arg(path));
    return QDir::cleanPath(path);
}

QString sha512(const QString &path)
{
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha512);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file))
        throw Exception(QObject::tr("Cannot read %1").arg(path));
    return QString::fromLatin1(hash.result().toHex());
}

QString File::diskPath() const
{
    return disabled ? path + ".disabled" : path;
}

bool File::isMod() const
{
    return path.startsWith("mods/") && path.endsWith(".jar", Qt::CaseInsensitive);
}

bool File::canToggle() const
{
    return isMod() || path.startsWith("resourcepacks/") || path.startsWith("shaderpacks/") || path.startsWith("texturepacks/");
}

void File::readConfigText(const QString &filename, qint64 &budget)
{
    if (!path.startsWith("config/") && !path.startsWith("defaultconfigs/") && path != "options.txt")
        return;
    QFile input(filename);
    if (input.size() > qMin<qint64>(budget, 128 * 1024) || !input.open(QIODevice::ReadOnly))
        return;
    const auto bytes = input.read(128 * 1024 + 1);
    if (!input.atEnd() || bytes.contains('\0') || bytes.size() > budget)
        return;
    const auto decoded = QString::fromUtf8(bytes);
    if (decoded.toUtf8() == bytes) {
        text = decoded;
        budget -= bytes.size();
    }
}

static File fileAt(const QString &path)
{
    File file;
    file.path = checkedPath(path);
    if (file.path.endsWith(".disabled")) {
        auto enabled = file;
        enabled.path.chop(9);
        if (enabled.canToggle()) {
            enabled.disabled = true;
            return enabled;
        }
    }
    return file;
}

static QMap<QString, QString> readComponents(const QJsonObject &object)
{
    QMap<QString, QString> versions;
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (!componentIds().contains(it.key()) || it.value().toString().isEmpty())
            throw Exception(QObject::tr("Invalid pack dependency: %1").arg(it.key()));
        versions.insert(it.key(), it.value().toString());
    }
    if (!versions.contains("minecraft"))
        throw Exception(QObject::tr("The pack has no Minecraft version."));
    return versions;
}

static File indexedFile(const QJsonObject &entry)
{
    auto file = fileAt(Json::requireString(entry, "path"));
    file.source = "index";
    const auto client = entry.value("env").toObject().value("client").toString("required");
    if (client == "unsupported")
        return {};
    if (client != "required" && client != "optional")
        throw Exception(QObject::tr("Unknown client environment for %1").arg(file.path));
    file.optional = client == "optional";
    file.disabled = file.disabled || file.optional;
    const auto hashes = Json::requireObject(entry, "hashes");
    file.sha512 = hashes.value("sha512").toString().toLower();
    if (!file.sha512.isEmpty()) {
        file.hash = ModCatalog::parseSha512(file.sha512.toLatin1());
    } else {
        const bool sha256 = hashes.contains("sha256");
        file.hashAlgorithm = sha256 ? QCryptographicHash::Sha256 : QCryptographicHash::Sha1;
        const auto hex = hashes.value(sha256 ? "sha256" : "sha1").toString().toLatin1().toLower();
        file.hash = QByteArray::fromHex(hex);
        if (file.hash.toHex() != hex || file.hash.size() != (sha256 ? 32 : 20))
            file.hash.clear();
    }
    if (file.hash.isEmpty())
        throw Exception(QObject::tr("Invalid checksum for %1").arg(file.path));
    if (entry.contains("fileSize"))
        file.size = Json::requireBoundedInteger(entry, "fileSize", 0, Json::MaxExactInteger);
    const auto downloads = Json::requireArray(entry, "downloads");
    if (downloads.isEmpty())
        throw Exception(QObject::tr("Missing download URL for %1").arg(file.path));
    file.download = QUrl(downloads.first().toString());
    if (!file.download.isValid() || file.download.host().isEmpty()
        || (file.download.scheme() != "https" && file.download.scheme() != "http"))
        throw Exception(QObject::tr("Invalid download URL for %1").arg(file.path));
    static const QRegularExpression project("^/data/([A-Za-z0-9]+)/versions/");
    if (file.download.host() == "cdn.modrinth.com")
        file.project = project.match(file.download.path()).captured(1);
    return file;
}

static void insertFile(PackManifest &pack, const File &file)
{
    const auto diskPath = file.diskPath();
    const auto existing = pack.files.constFind(diskPath);
    if (existing != pack.files.cend() && existing->source == file.source
        && (existing->sha512 != file.sha512 || existing->hash != file.hash))
        throw Exception(QObject::tr("Conflicting files in pack: %1").arg(file.path));
    pack.files.insert(diskPath, file);
}

// Inspect existing names, without writing a probe file into the instance.
bool caseInsensitivePaths(const QDir &directory)
{
    QDir dir(directory);
    do {
        const auto names = dir.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
        for (const auto &name : names) {
            const auto variant = name == name.toUpper() ? name.toLower() : name.toUpper();
            if (variant != name && !names.contains(variant) && dir.exists(name))
                return dir.exists(variant);
        }
    } while (dir.cdUp());
    return false;
}

void PackManifest::mergeCaseVariants()
{
    const QStringList layers = {"index", "overrides", "client-overrides"};
    QMap<QString, QString> destinations;
    for (const auto &path : files.keys()) {
        const auto key = files[path].diskPath().normalized(QString::NormalizationForm_C).toCaseFolded();
        const auto other = destinations.value(key);
        if (other.isEmpty()) {
            destinations.insert(key, path);
        } else if (layers.indexOf(files[path].source) > layers.indexOf(files[other].source)) {
            files.remove(other);
            destinations.insert(key, path);
        } else {
            files.remove(path);
        }
    }
}

PackManifest PackManifest::readArchive(const QString &path, const QDir &extracted, bool caseInsensitive)
{
    QuaZip zip(path);
    if (!zip.open(QuaZip::mdUnzip))
        throw Exception(QObject::tr("Cannot open %1").arg(path));
    const auto root = MMCZip::findFolderOfFileInZip(&zip, "modrinth.index.json");
    if (root.isNull())
        throw Exception(QObject::tr("The pack has no modrinth.index.json."));
    const auto entries = MMCZip::extractSubDirLimited(&zip, root, extracted.absolutePath(), 4LL * 1024 * 1024 * 1024);
    if (!entries)
        throw Exception(QObject::tr("Cannot extract the Modrinth pack."));
    zip.close();
    // A temporary directory may live on a different volume from the game.
    // Never report one override as two distinct files with identical contents.
    if (!caseInsensitive && caseInsensitivePaths(extracted)) {
        QSet<QString> names;
        for (const auto &name : *entries) {
            const auto key = name.normalized(QString::NormalizationForm_C).toCaseFolded();
            if (names.contains(key))
                throw Exception(QObject::tr("The temporary folder cannot keep both spellings of %1.").arg(extracted.relativeFilePath(name)));
            names.insert(key);
        }
    }
    auto index = Json::requireObject(Json::requireDocument(extracted.filePath("modrinth.index.json")));
    if (Json::requireInteger(index, "formatVersion") != 1 || Json::requireString(index, "game") != "minecraft")
        throw Exception(QObject::tr("Unsupported Modrinth pack format."));

    PackManifest pack;
    pack.archiveHash = sha512(path);
    pack.name = index.value("name").toString(QFileInfo(path).completeBaseName());
    pack.version = index.value("versionId").toString();
    pack.components = readComponents(Json::requireObject(index, "dependencies"));
    for (const auto &entry : Json::requireIsArrayOf<QJsonObject>(index, "files")) {
        const auto file = indexedFile(entry);
        if (!file.path.isEmpty())
            insertFile(pack, file);
    }
    for (const QString &layer : {QString("overrides"), QString("client-overrides")}) {
        QDir dir(extracted.filePath(layer));
        QDirIterator it(dir.absolutePath(), QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            it.next();
            if (!it.fileInfo().isFile())
                continue;
            auto file = fileAt(dir.relativeFilePath(it.filePath()));
            file.source = layer;
            file.sha512 = sha512(it.filePath());
            insertFile(pack, file);
        }
    }
    if (caseInsensitive)
        pack.mergeCaseVariants();
    auto budget = textBudget;
    for (auto &file : pack.files) {
        if (file.source != "index")
            file.readConfigText(extracted.filePath(file.source + "/" + file.diskPath()), budget);
    }
    return pack;
}

void PackManifest::verifyInstallation(const QDir &game, const std::atomic_bool *stopped)
{
    for (auto &file : files) {
        if (stopped && *stopped)
            return;
        const QFileInfo info(game.filePath(file.diskPath()));
        if (!info.isFile() || info.isSymLink() || (file.size >= 0 && info.size() != file.size))
            throw Exception(QObject::tr("Missing or incomplete pack file: %1").arg(file.diskPath()));
        // The download validator already checked the supplied digest.
        if (file.sha512.isEmpty())
            file.sha512 = sha512(info.filePath());
    }
}

void PackManifest::installOverrides(const QDir &extracted, const QDir &game) const
{
    if (!game.mkpath("."))
        throw Exception(QObject::tr("Cannot create the Minecraft directory."));
    for (const auto &file : files) {
        if (file.source == "index")
            continue;
        auto target = game.filePath(file.diskPath());
        if (!game.mkpath(QFileInfo(target).absolutePath())
            || !QFile::rename(extracted.filePath(file.source + "/" + file.diskPath()), target))
            throw Exception(QObject::tr("Cannot install override %1").arg(file.diskPath()));
    }
}

QString PackManifest::snapshotPath(const QDir &instance)
{
    return instance.filePath("modrinth-pack.json");
}

void PackManifest::save(const QDir &instance) const
{
    QJsonObject deps;
    for (auto it = components.cbegin(); it != components.cend(); ++it)
        deps.insert(it.key(), it.value());
    QJsonArray entries;
    for (const auto &file : files) {
        if (ModCatalog::parseSha512(file.sha512.toLatin1()).isEmpty())
            throw Exception(QObject::tr("Missing SHA-512 for %1").arg(file.path));
        QJsonObject entry{{"path", file.path}, {"sha512", file.sha512}, {"source", file.source},
                          {"optional", file.optional}, {"disabled", file.disabled}, {"projectId", file.project}};
        if (!file.text.isNull())
            entry.insert("text", file.text);
        entries.append(entry);
    }
    Json::write(QJsonObject{{"schema", 1}, {"name", name}, {"version", version}, {"archiveSha512", archiveHash},
                            {"projectId", projectId}, {"versionId", versionId}, {"dependencies", deps}, {"files", entries}},
                snapshotPath(instance));
}

PackManifest PackManifest::load(const QDir &instance)
{
    const auto object = Json::requireObject(Json::requireDocument(snapshotPath(instance)));
    if (Json::requireInteger(object, "schema") != 1)
        throw Exception(QObject::tr("Unsupported pack snapshot version."));
    PackManifest pack;
    pack.name = Json::requireString(object, "name");
    pack.version = Json::requireString(object, "version");
    pack.archiveHash = Json::requireString(object, "archiveSha512");
    if (ModCatalog::parseSha512(pack.archiveHash.toLatin1()).isEmpty())
        throw Exception(QObject::tr("Invalid archive hash in pack snapshot."));
    pack.projectId = object.value("projectId").toString();
    pack.versionId = object.value("versionId").toString();
    pack.components = readComponents(Json::requireObject(object, "dependencies"));
    for (const auto &entry : Json::requireIsArrayOf<QJsonObject>(object, "files")) {
        // Older snapshots stored a coexisting disabled copy with its full
        // filename and disabled=false. Normalize that spelling on read.
        auto file = fileAt(Json::requireString(entry, "path"));
        file.source = Json::requireString(entry, "source");
        file.text = entry.value("text").toString();
        file.sha512 = Json::requireString(entry, "sha512");
        file.optional = Json::requireBoolean(entry, "optional");
        file.disabled = Json::requireBoolean(entry, "disabled") || file.disabled;
        file.project = entry.value("projectId").toString();
        if (pack.files.contains(file.diskPath()) || ModCatalog::parseSha512(file.sha512.toLatin1()).isEmpty())
            throw Exception(QObject::tr("Invalid snapshot entry: %1").arg(file.path));
        pack.files.insert(file.diskPath(), file);
    }
    return pack;
}

}
