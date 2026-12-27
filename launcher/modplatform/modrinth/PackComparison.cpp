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
            index.insert(value, index.contains(value) ? QString() : file.path);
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
        if (!paired.contains(file.path) && unmatched.contains(file.path))
            paired.insert(file.path, unmatched.take(file.path));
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
    if (keepToggle && action == Decision::Conflict && contents(local) == contents(base))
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
        if (word.contains(digit))
            break;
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
    const auto overlaps = pairFiles(extra, added);
    QList<Change> changes;
    QSet<QString> unmatchedProjects;
    QList<File> unmatchedLocal;
    for (const auto &file : base.files) {
        const auto current = onDisk.value(file.path);
        const auto candidate = next.value(file.path);
        if (file.isMod() && candidate.path.isEmpty())
            unmatchedProjects.insert(file.project);
        changes.append(compare(file, current, candidate));
    }
    for (const auto &file : extra) {
        const auto candidate = overlaps.value(file.path);
        if (file.isMod() && candidate.path.isEmpty())
            unmatchedLocal.append(file);
        changes.append(compare({}, file, candidate));
    }
    for (const auto &file : added) {
        auto change = compare({}, {}, file);
        const bool replacesPackMod = !unmatchedProjects.isEmpty()
            && (file.project.isEmpty() || unmatchedProjects.contains(QString()) || unmatchedProjects.contains(file.project));
        const bool replacesLocalMod = std::any_of(unmatchedLocal.cbegin(), unmatchedLocal.cend(),
                                                  [&file](const File &local) { return mayReplace(local, file); });
        if (file.isMod() && (replacesPackMod || replacesLocalMod))
            change.decision = Decision::Review;
        changes.append(change);
    }
    return changes;
}

static bool addLocal(PackManifest &local, const QDir &game, const QString &path, bool disabled)
{
    File file;
    file.path = path;
    file.disabled = disabled;
    const QFileInfo info(game.filePath(file.diskPath()));
    if (!info.exists() && !info.isSymLink())
        return false;
    try {
        if (!info.isFile())
            throw Exception(QObject::tr("Not a file: %1").arg(file.diskPath()));
        file.sha512 = sha512(info.filePath());
    } catch (const Exception &) {
        file.unreadable = true;
    }
    local.files.insert(file.path, file);
    return true;
}

Comparison comparePacks(const QDir &instance, const QDir &game, const QMap<QString, QString> &components,
                        const QString &original, const QString &update, const QDir &extracted)
{
    Comparison result;
    if (original.isEmpty()) {
        result.base = PackManifest::load(instance);
    } else {
        QTemporaryDir temp;
        if (!temp.isValid())
            throw Exception(QObject::tr("Cannot create temporary folder."));
        result.base = PackManifest::readArchive(original, QDir(temp.path()));
    }
    result.incoming = PackManifest::readArchive(update, extracted);
    result.local.components = components;
    const auto identities = cachedIdentities();
    QSet<QString> paths;
    QSet<QString> toggleable;
    for (auto pack : {&result.base, &result.incoming}) {
        for (auto &file : pack->files) {
            if (file.sha512.isEmpty())
                throw Exception(QObject::tr("Offline comparison requires a SHA-512 hash for %1.").arg(file.path));
            if (identities.contains(file.sha512))
                file.project = identities.value(file.sha512).projectId;
            paths.insert(file.path);
            if (file.canToggle() || file.disabled)
                toggleable.insert(file.path);
        }
    }
    QDirIterator it(game.absoluteFilePath("mods"), {"*.jar", "*.jar.disabled"}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        auto path = game.relativeFilePath(it.next());
        if (path.endsWith(".disabled"))
            path.chop(9);
        paths.insert(path);
        toggleable.insert(path);
    }
    for (const auto &path : paths) {
        const bool enabled = addLocal(result.local, game, path, false);
        const auto disabledPath = path + ".disabled";
        if (!toggleable.contains(path) || paths.contains(disabledPath))
            continue;
        if (enabled)
            addLocal(result.local, game, disabledPath, false);
        else
            addLocal(result.local, game, path, true);
    }
    auto budget = PackManifest::textBudget;
    for (auto &file : result.local.files) {
        if (file.unreadable)
            continue;
        file.project = identities.value(file.sha512).projectId;
        file.readConfigText(game.filePath(file.diskPath()), budget);
    }
    result.changes = compareFiles(result.base, result.local, result.incoming);
    return result;
}

}
