#include "PackComparison.h"
#include "ModIdentification.h"
#include "Exception.h"

#include <QDirIterator>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <algorithm>

namespace Modrinth {

Decision decide(const QString &base, const QString &local, const QString &incoming)
{
    if (local == incoming)
        return local == base ? Decision::Unchanged : Decision::AlreadyMatches;
    if (local == base)
        return Decision::TakeIncoming;
    if (incoming == base)
        return Decision::KeepLocal;
    return Decision::Conflict;
}

using Files = QMap<QString, File>;

// Empty values denote ambiguous matches, which cannot establish a rename.
static QMap<QString, QString> uniqueMods(const Files &files, QString File::*key)
{
    QMap<QString, QString> index;
    for (const auto &file : files) {
        const auto &value = file.*key;
        if (file.isMod() && !value.isEmpty())
            index.insert(value, index.contains(value) ? QString() : file.diskPath());
    }
    return index;
}

static Files pairFiles(const Files &base, Files &unmatched)
{
    Files paired;
    auto byMod = [&](QString File::*key) {
        const auto before = uniqueMods(base, key);
        const auto after = uniqueMods(unmatched, key);
        for (auto it = before.begin(); it != before.end(); ++it) {
            auto path = after.value(it.key());
            if (!it.value().isEmpty() && !path.isEmpty() && !paired.contains(it.value()))
                paired.insert(it.value(), unmatched.take(path));
        }
    };
    byMod(&File::sha512);
    for (const auto &file : base) {
        const auto path = file.diskPath();
        if (!paired.contains(path) && unmatched.contains(path))
            paired.insert(path, unmatched.take(path));
    }
    // Prefer an exact destination before considering a change of enabled
    // state. Either side can contain both copies.
    for (const auto &file : base) {
        const auto other = file.disabled ? file.path : file.path + ".disabled";
        if (!paired.contains(file.diskPath()) && unmatched.contains(other) && unmatched.value(other).path == file.path)
            paired.insert(file.diskPath(), unmatched.take(other));
    }
    byMod(&File::project);
    return paired;
}

static QString contents(const File &file)
{
    return file.path.isEmpty() ? QString() : file.sha512 + "/" + file.path;
}

static Change compare(const File &base, const File &local, const File &incoming)
{
    const bool keepToggle = !base.path.isEmpty() && !local.path.isEmpty() && !incoming.path.isEmpty()
        && local.disabled != base.disabled && incoming.disabled == base.disabled;
    auto state = [](const File &file) { return file.sha512 + file.diskPath(); };
    auto action = decide(state(base), state(local), state(incoming));
    if (action == Decision::Conflict && !incoming.path.isEmpty() && contents(local) == contents(base))
        action = Decision::TakeIncoming;
    if (keepToggle && contents(local) == contents(incoming))
        action = Decision::KeepLocal;
    if (local.unreadable)
        action = Decision::Review;
    return {base, local, incoming, action, keepToggle};
}

static QString nameWithoutVersion(const File &file)
{
    static const QRegularExpression separator("[^a-z0-9]+");
    static const QRegularExpression digit("[0-9]");
    static const QStringList loaders = {"fabric", "forge", "neoforge", "quilt"};
    QStringList name;
    for (const auto &word : QFileInfo(file.path).completeBaseName().toLower().split(separator, QString::SkipEmptyParts)) {
        const int pos = word.indexOf(digit);
        if (pos >= 0) {
            if (name.isEmpty() && pos > 0)
                name.append(word.left(pos));
            break;
        }
        name.append(word);
    }
    while (name.size() > 1 && loaders.contains(name.last()))
        name.removeLast();
    return name.join(' ');
}

static bool mayReplace(const File &local, const File &added)
{
    if (!local.project.isEmpty() && !added.project.isEmpty())
        return local.project == added.project;
    const auto name = nameWithoutVersion(local);
    return !name.isEmpty() && name == nameWithoutVersion(added);
}

QList<Change> compareFiles(const PackManifest &base, const PackManifest &local, const PackManifest &incoming)
{
    auto extra = local.files;
    auto added = incoming.files;
    const auto onDisk = pairFiles(base.files, extra);
    const auto next = pairFiles(base.files, added);
    // The local mod may already be the new release, even when it has
    // never been identified. Match those files before handling additions.
    Files missing;
    for (auto it = next.cbegin(); it != next.cend(); ++it) {
        if (!onDisk.contains(it.key()))
            missing.insert(it->diskPath(), it.value());
    }
    const auto replacements = pairFiles(missing, extra);
    const auto overlaps = pairFiles(extra, added);
    QList<Change> changes;
    QList<File> unmatched;
    for (const auto &file : base.files) {
        const auto candidate = next.value(file.diskPath());
        const auto current = onDisk.value(file.diskPath(), replacements.value(candidate.diskPath()));
        if (file.isMod() && candidate.path.isEmpty())
            unmatched.append(file);
        changes.append(compare(file, current, candidate));
    }
    for (const auto &file : extra) {
        const auto candidate = overlaps.value(file.diskPath());
        if (file.isMod() && candidate.path.isEmpty())
            unmatched.append(file);
        changes.append(compare({}, file, candidate));
    }
    for (const auto &file : added) {
        auto change = compare({}, {}, file);
        if (file.isMod() && std::any_of(unmatched.cbegin(), unmatched.cend(),
                                       [&file](const File &old) { return mayReplace(old, file); }))
            change.decision = Decision::Review;
        changes.append(change);
    }

    // Preserving toggles can put two incoming files at the same destination.
    // Check the planned names against local files and each other.
    QMap<QString, int> occupied;
    for (int i = 0; i < changes.size(); ++i) {
        if (!changes.at(i).local.path.isEmpty())
            occupied.insert(changes.at(i).local.diskPath(), i);
    }
    for (int i = 0; i < changes.size(); ++i) {
        auto &change = changes[i];
        if (change.decision != Decision::TakeIncoming || change.incoming.path.isEmpty())
            continue;
        auto dest = change.incoming;
        if (change.preserveToggle)
            dest.disabled = change.local.disabled;
        const auto other = occupied.value(dest.diskPath(), i);
        if (other == i) {
            occupied.insert(dest.diskPath(), i);
        } else {
            change.decision = Decision::Conflict;
            if (!changes[other].local.unreadable)
                changes[other].decision = Decision::Conflict;
        }
    }
    return changes;
}

static void addLocal(PackManifest &local, const QDir &game, const QString &path, bool disabled)
{
    File file;
    file.path = path;
    file.disabled = disabled;
    const QFileInfo info(game.filePath(file.diskPath()));
    if (!info.exists() && !info.isSymLink())
        return;
    try {
        if (!info.isFile())
            throw Exception(QObject::tr("Not a file: %1").arg(file.diskPath()));
        file.sha512 = sha512(info.filePath());
    } catch (const Exception &) {
        file.unreadable = true;
    }
    local.files.insert(file.diskPath(), file);
}

Comparison comparePacks(const QDir &instance, const QDir &game, const QMap<QString, QString> &components,
                        const QString &original, const QString &update, const QDir &extracted,
                        const std::atomic_bool *stopped)
{
    Comparison result;
    const bool insensitive = caseInsensitivePaths(game);
    if (original.isEmpty()) {
        result.base = PackManifest::load(instance);
        if (insensitive)
            result.base.mergeCaseVariants();
    } else {
        QTemporaryDir temp;
        if (!temp.isValid())
            throw Exception(QObject::tr("Cannot create temporary folder."));
        result.base = PackManifest::readArchive(original, QDir(temp.path()), insensitive);
    }
    if (stopped && *stopped)
        return {};
    result.incoming = PackManifest::readArchive(update, extracted, insensitive);
    if (stopped && *stopped)
        return {};
    result.local.components = components;
    const auto identities = cachedIdentities();
    QMap<QString, QString> paths;
    auto localPath = [&](const QString &path) {
        const auto key = insensitive ? path.normalized(QString::NormalizationForm_C).toCaseFolded() : path;
        if (!paths.contains(key))
            paths.insert(key, path);
        return paths.value(key);
    };
    QSet<QString> toggleable;
    for (auto pack : {&result.base, &result.incoming}) {
        Files destinations;
        for (auto file : pack->files) {
            if (file.sha512.isEmpty())
                throw Exception(QObject::tr("Offline comparison requires a SHA-512 hash for %1.").arg(file.path));
            if (identities.contains(file.sha512))
                file.project = identities.value(file.sha512).projectId;
            file.path = localPath(file.path);
            destinations.insert(file.diskPath(), file);
            if (file.canToggle() || file.disabled)
                toggleable.insert(file.path);
        }
        pack->files = destinations;
    }
    QDirIterator it(game.absoluteFilePath("mods"), {"*.jar", "*.jar.disabled"}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        if (stopped && *stopped)
            return {};
        auto path = game.relativeFilePath(it.next());
        if (path.endsWith(".disabled"))
            path.chop(9);
        toggleable.insert(localPath(path));
    }
    for (const auto &path : paths) {
        if (stopped && *stopped)
            return {};
        addLocal(result.local, game, path, false);
        if (toggleable.contains(path))
            addLocal(result.local, game, path, true);
    }
    auto budget = PackManifest::textBudget;
    for (auto &file : result.local.files) {
        if (stopped && *stopped)
            return {};
        if (file.unreadable)
            continue;
        file.project = identities.value(file.sha512).projectId;
        file.readConfigText(game.filePath(file.diskPath()), budget);
    }
    result.changes = compareFiles(result.base, result.local, result.incoming);
    return result;
}

}
