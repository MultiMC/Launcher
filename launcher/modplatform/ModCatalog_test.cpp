#include "ModDependencyTask.h"
#include "ModUpdateTask.h"
#include "modplatform/modrinth/ModrinthPackManifest.h"
#include "FileSystem.h"
#include <JlCompress.h>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>
#include <QUrlQuery>

using namespace ModCatalog;

class ModCatalogTest : public QObject
{
    Q_OBJECT

    static QString hash(char c)
    {
        return QString(128, c);
    }

    static QJsonObject version(char c, const QString &number, const QString &date, const QString &type = "release",
                               const QString &project = "example")
    {
        QJsonObject file{{"filename", "mod-" + number + ".jar"}, {"primary", true},
                         {"url", "https://cdn.modrinth.com/data/example/mod.jar"}, {"hashes", QJsonObject{{"sha512", hash(c)}}}};
        return {{"project_id", project}, {"id", number}, {"version_number", number}, {"version_type", type},
                {"date_published", date + "T10:00:00.123456Z"}, {"game_versions", QJsonArray{"1.21.1"}},
                {"loaders", QJsonArray{"fabric"}}, {"files", QJsonArray{file}}};
    }

    static bool writeMod(const QDir &folder, const QString &name, const QString &metadata, const QByteArray &contents)
    {
        QTemporaryDir source;
        FS::write(QDir(source.path()).filePath(metadata), contents);
        return JlCompress::compressDir(folder.filePath(name), source.path());
    }

private slots:
    void resolveRequiredDependencies()
    {
        const Catalog catalog{"1.21.1", "fabric"};
        auto root = version('a', "root1", "2026-01-01", "release", "root");
        root["dependencies"] = QJsonArray{
            QJsonObject{{"project_id", "library"}, {"dependency_type", "required"}},
            QJsonObject{{"project_id", "bridge"}, {"dependency_type", "required"}},
            QJsonObject{{"project_id", "extra"}, {"dependency_type", "optional"}}
        };
        auto bridge = version('b', "bridge1", "2026-01-01", "release", "bridge");
        bridge["dependencies"] = QJsonArray{QJsonObject{{"version_id", "library1"}, {"dependency_type", "required"}}};
        auto library = version('c', "library1", "2026-01-01", "release", "library");
        library["dependencies"] = QJsonArray{QJsonObject{{"project_id", "root"}, {"dependency_type", "required"}}};
        auto other = version('d', "library2", "2026-02-01", "release", "library");
        other["dependencies"] = QJsonArray{QJsonObject{{"project_id", "unavailable"}, {"dependency_type", "required"}}};
        const auto release = catalog.release(root, "root");
        QVERIFY(release);
        QCOMPARE(release->dependencies.size(), 2);
        QCOMPARE(resolveDependencies(catalog, {*release}, {}, {}).request, catalog.versionsUrl("library"));
        const auto pinned = QUrl("https://api.modrinth.com/v2/version/library1");
        const QMap<QUrl, QJsonDocument> responses{
            {catalog.versionsUrl("library"), QJsonDocument(QJsonArray{other, library})},
            {catalog.versionsUrl("bridge"), QJsonDocument(QJsonArray{bridge})},
            {catalog.versionsUrl("unavailable"), QJsonDocument(QJsonArray{})},
            {pinned, QJsonDocument(library)}
        };
        auto result = resolveDependencies(catalog, {*release}, {}, responses);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QVERIFY(result.request.isEmpty());
        QCOMPARE(result.downloads.size(), 2);
        QCOMPARE(result.downloads.at(0).versionId, QString("library1"));
        QCOMPARE(result.downloads.at(1).versionId, QString("bridge1"));
        result = resolveDependencies(catalog, {*release}, {{QFileInfo("renamed.jar"), hash('c')}}, responses);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QCOMPARE(result.downloads.size(), 1);
        QCOMPARE(result.installed.value("renamed.jar"), hash('c'));
        result = resolveDependencies(catalog, {*release}, {{QFileInfo("renamed.jar.disabled"), hash('c')}}, responses);
        QVERIFY(result.error.contains("renamed.jar.disabled"));
    }

    void unresolvedRequiredDependency()
    {
        const Catalog catalog{"1.21.1", "fabric"};
        Release root{};
        root.projectId = "root";
        root.versionId = "root1";
        root.dependencies = {{"library", "library1", {}}};
        auto library = version('a', "library1", "2026-01-01", "release", "library");
        library["loaders"] = QJsonArray{"forge"};
        const QUrl url("https://api.modrinth.com/v2/version/library1");
        QVERIFY(!resolveDependencies(catalog, {root}, {}, {{url, QJsonDocument(library)}}).error.isEmpty());
        root.dependencies = {{{}, {}, "external.jar"}};
        QVERIFY(resolveDependencies(catalog, {root}, {}, {}).error.contains("external.jar"));
    }

    void resolveTentativePinConflict()
    {
        const Catalog catalog{"1.21.1", "fabric"};
        auto required = [](const QString &project, const QString &pin = QString()) {
            return QJsonObject{{"project_id", project}, {"version_id", pin}, {"dependency_type", "required"}};
        };
        auto root = version('a', "root1", "2026-01-01", "release", "root");
        root["dependencies"] = QJsonArray{required("library"), required("guard"), required("bridge")};
        auto newer = version('b', "library2", "2026-02-01", "release", "library");
        newer["dependencies"] = QJsonArray{required("shared", "shared2")};
        const auto older = version('c', "library1", "2026-01-01", "release", "library");
        auto guard = version('d', "guard1", "2026-01-01", "release", "guard");
        guard["dependencies"] = QJsonArray{required("shared", "shared1")};
        auto bridge = version('e', "bridge1", "2026-01-01", "release", "bridge");
        bridge["dependencies"] = QJsonArray{required("library", "library1")};
        const QMap<QUrl, QJsonDocument> responses{
            {catalog.versionsUrl("library"), QJsonDocument(QJsonArray{newer, older})},
            {catalog.versionsUrl("guard"), QJsonDocument(QJsonArray{guard})},
            {catalog.versionsUrl("bridge"), QJsonDocument(QJsonArray{bridge})},
            {QUrl("https://api.modrinth.com/v2/version/library1"), QJsonDocument(older)},
            {QUrl("https://api.modrinth.com/v2/version/shared1"), QJsonDocument(version('f', "shared1", "2026-01-01", "release", "shared"))},
            {QUrl("https://api.modrinth.com/v2/version/shared2"), QJsonDocument(version('1', "shared2", "2026-02-01", "release", "shared"))}
        };
        const auto release = catalog.release(root, "root");
        QVERIFY(release);
        const auto result = resolveDependencies(catalog, {*release}, {}, responses);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QVERIFY(result.request.isEmpty());
        QStringList versions;
        for (const auto &item : result.downloads)
            versions.append(item.versionId);
        QCOMPARE(versions, QStringList({"library1", "guard1", "bridge1", "shared1"}));

        root["dependencies"] = QJsonArray{required("library"), required("guard")};
        const auto conflicting = catalog.release(root, "root");
        QVERIFY(conflicting);
        QVERIFY(resolveDependencies(catalog, {*conflicting}, {}, responses).error.contains("shared"));
    }

    void installDependencyBatch()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        QDir root(folder.path());
        QDir mods(root.filePath("mods"));
        FS::write(mods.filePath("old.jar"), "old");
        FS::write(mods.filePath("library.jar"), "occupied");
        const auto stagedMod = root.filePath("staged-mod.jar");
        const auto stagedLibrary = root.filePath("staged-library.jar");
        FS::write(stagedMod, "new");
        FS::write(stagedLibrary, "library");
        Release mod{}, library{};
        mod.filename = "new.jar";
        mod.sha512 = QCryptographicHash::hash("new", QCryptographicHash::Sha512);
        library.filename = "library.jar";
        library.sha512 = QCryptographicHash::hash("library", QCryptographicHash::Sha512);
        const QList<FileChange> changes{
            {{{"old.jar", Modrinth::sha512(mods.filePath("old.jar"))}}, stagedMod, mod, false},
            {{}, stagedLibrary, library, true}
        };
        std::atomic_bool stopped(false);
        QVERIFY(!replaceMods(mods, changes, {}, stopped).isEmpty());
        QCOMPARE(FS::read(mods.filePath("old.jar")), QByteArray("old"));
        QCOMPARE(FS::read(mods.filePath("library.jar")), QByteArray("occupied"));
        QVERIFY(!mods.exists("new.jar"));
        QVERIFY(QFile::remove(mods.filePath("library.jar")));
        FS::write(stagedMod, "new");
        FS::write(stagedLibrary, "library");
        QCOMPARE(replaceMods(mods, changes, {}, stopped), QString());
        QCOMPARE(mods.entryList(QDir::Files), QStringList({"library.jar", "new.jar"}));
    }

    void selectedLookups()
    {
        const QList<Modrinth::HashLookupData> files = {
            {QFileInfo("a.jar"), hash('a')}, {QFileInfo("b.jar.disabled"), hash('b')},
            {QFileInfo("copy.jar"), hash('a')}, {QFileInfo("unreadable.jar"), {}}
        };
        const auto selected = selectedMods(files, {"a.jar", "copy.jar", "unreadable.jar"});
        QCOMPARE(selected.size(), 1);
        QCOMPARE(selected.first().hash, hash('a'));
        QCOMPARE(selectedMods(files, {"b.jar.disabled"}).first().hash, hash('b'));
        QVERIFY(selectedMods(files, {"missing.jar"}).isEmpty());
    }

    void findUpdates()
    {
        const Catalog catalog{"1.21.1", "fabric"};
        const QList<Modrinth::HashLookupData> files = {{QFileInfo("old.jar.disabled"), hash('c')}, {QFileInfo("mod.jar"), hash('a')}};
        const QStringList all = {"old.jar.disabled", "mod.jar"};
        QJsonObject installed{{hash('a'), version('a', "1.1", "2026-02-01")}, {hash('c'), version('c', "1.0", "2026-01-01")}};
        auto next = version('b', "1.2", "2026-03-01");
        next["dependencies"] = QJsonArray{QJsonObject{{"project_id", "library"}, {"dependency_type", "required"}},
                                          QJsonObject{{"project_id", "extra"}, {"dependency_type", "optional"}}};
        QJsonObject latest{{hash('a'), next}, {hash('c'), next}};

        auto updates = modrinthUpdates(files, all, installed, latest, catalog);
        QCOMPARE(updates.size(), 1);
        QCOMPARE(updates.first().file.fileName(), QString("mod.jar"));
        QCOMPARE(updates.first().installed, QString("1.1"));
        QCOMPARE(updates.first().release.filename, QString("mod-1.2.jar"));
        QCOMPARE(updates.first().newDependencies, 1);

        updates = modrinthUpdates(files, {"old.jar.disabled"}, installed, latest, catalog);
        QCOMPARE(updates.size(), 1);
        QCOMPARE(updates.first().file.fileName(), QString("old.jar.disabled"));

        latest = {{hash('a'), version('a', "1.1", "2026-02-01")}, {hash('c'), version('a', "1.1", "2026-02-01")}};
        QVERIFY(modrinthUpdates(files, all, installed, latest, catalog).isEmpty());
    }

    void noDowngrades()
    {
        const Catalog catalog{"1.21.1", "fabric"};
        const QList<Modrinth::HashLookupData> files = {{QFileInfo("mod.jar"), hash('a')}};
        auto current = version('a', "2.0", "2026-02-01");
        const QJsonObject latest{{hash('a'), version('b', "1.0", "2026-01-01")}};
        auto count = [&] { return modrinthUpdates(files, {"mod.jar"}, {{hash('a'), current}}, latest, catalog).size(); };
        QCOMPARE(count(), 0);
        current["game_versions"] = QJsonArray{"1.21.4"};
        QCOMPARE(count(), 1);
        auto other = version('d', "2.0", "2026-02-01")["files"].toArray();
        other.append(QJsonObject{{"hashes", QJsonObject{{"sha512", hash('a')}}}});
        current["files"] = other;
        QCOMPARE(count(), 0);
    }

    void disabledFilesDoNotSatisfyUpdates()
    {
        const Catalog catalog{"1.21.1", "fabric"};
        QList<Modrinth::HashLookupData> files = {{QFileInfo("a.jar"), hash('a')}, {QFileInfo("lib.jar.disabled"), hash('c')}};
        QJsonObject installed{{hash('a'), version('a', "1", "2026-01-01")},
                              {hash('c'), version('c', "1", "2026-01-01", "release", "library")}};
        auto next = version('b', "2", "2026-02-01");
        next["dependencies"] = QJsonArray{QJsonObject{{"project_id", "library"}, {"dependency_type", "required"}}};
        QJsonObject latest{{hash('a'), next}};
        auto updates = modrinthUpdates(files, {"a.jar"}, installed, latest, catalog);
        QCOMPARE(updates.size(), 1);
        QCOMPARE(updates.first().newDependencies, 1);
        files[1].fileInfo = QFileInfo("lib.jar");
        updates = modrinthUpdates(files, {"a.jar"}, installed, latest, catalog);
        QCOMPARE(updates.size(), 1);
        QCOMPARE(updates.first().newDependencies, 0);
        files.append({QFileInfo("new.jar.disabled"), hash('b')});
        QStringList blocked;
        QVERIFY(modrinthUpdates(files, {"a.jar"}, installed, latest, catalog, &blocked).isEmpty());
        QCOMPARE(blocked.size(), 1);
        QVERIFY(blocked.first().contains("new.jar.disabled"));
        files.removeLast();
        latest[hash('a')] = version('b', "2", "2026-02-01", "alpha");
        QVERIFY(modrinthUpdates(files, {"a.jar"}, installed, latest, catalog).isEmpty());
    }

    void updateChannels()
    {
        auto channels = [](const QString &type) { return updateGroup({{"version_type", type}}, "fabric").channels; };
        QCOMPARE(channels("release"), QStringList({"release"}));
        QCOMPARE(channels("beta"), QStringList({"release", "beta"}));
        QCOMPARE(channels("alpha"), QStringList({"release", "beta", "alpha"}));
        QCOMPARE(updateGroup({{"loaders", QJsonArray{"fabric"}}}, "quilt").loader, QString("fabric"));
        QCOMPARE(updateGroup({{"loaders", QJsonArray{"fabric", "quilt"}}}, "quilt").loader, QString("quilt"));
        QCOMPARE(updateGroup({{"loaders", QJsonArray{"fabric"}}}, "forge").loader, QString("forge"));
    }

    void otherVersionInstalled()
    {
        QTemporaryDir folder;
        QDir mods(folder.path());
        QVERIFY(writeMod(mods, "old.jar", "fabric.mod.json", R"({"schemaVersion":1,"id":"example","version":"1"})"));
        QVERIFY(writeMod(mods, "older.jar.disabled", "fabric.mod.json", R"({"schemaVersion":1,"id":"example","version":"0"})"));
        QVERIFY(writeMod(mods, "neo.jar", "META-INF/neoforge.mods.toml", "[[mods]]\nmodId=\"neo\"\nversion=\"1\"\n"));
        const auto installed = enabledMods(mods);
        QCOMPARE(installed.values("example"), QList<QString>({"old.jar"}));
        QCOMPARE(installed.values("neo"), QList<QString>({"neo.jar"}));
    }

    void replaceFiles()
    {
        QTemporaryDir folder;
        QDir root(folder.path());
        QDir mods(root.filePath("mods"));
        const auto staged = root.filePath("staged.jar");
        FS::write(mods.filePath("old.jar"), "old");
        FS::write(mods.filePath("other.jar"), "other");
        FS::write(staged, "new");
        const Originals old{{"old.jar", Modrinth::sha512(mods.filePath("old.jar"))}};
        std::atomic_bool stopped(false);
        Release release{};
        release.sha512 = QCryptographicHash::hash("new", QCryptographicHash::Sha512);
        release.filename = "other.jar";
        QVERIFY(!replaceMods(mods, old, staged, release, stopped).isEmpty());
        release.filename = "../new.jar";
        QVERIFY(!replaceMods(mods, old, staged, release, stopped).isEmpty());
        release.filename = "new.jar";
        QVERIFY(!replaceMods(mods, old, root.filePath("missing.jar"), release, stopped).isEmpty());
        auto changed = old;
        changed.insert("other.jar", hash('a'));
        QVERIFY(!replaceMods(mods, changed, staged, release, stopped).isEmpty());
        QCOMPARE(FS::read(mods.filePath("other.jar")), QByteArray("other"));
        QCOMPARE(FS::read(mods.filePath("old.jar")), QByteArray("old"));
        QCOMPARE(mods.entryList(QDir::Files).size(), 2);
        QCOMPARE(replaceMods(mods, old, staged, release, stopped), QString());
        QCOMPARE(mods.entryList(QDir::Files), QStringList({"new.jar", "other.jar"}));
        QVERIFY(mods.rename("new.jar", "new.jar.disabled"));
        FS::write(staged, "newer");
        const Originals disabled{{"new.jar.disabled", Modrinth::sha512(mods.filePath("new.jar.disabled"))}};
        QVERIFY(!replaceMods(mods, disabled, staged, release, stopped).isEmpty());
        QCOMPARE(FS::read(mods.filePath("new.jar.disabled")), QByteArray("new"));
        release.sha512 = QCryptographicHash::hash("newer", QCryptographicHash::Sha512);
        QCOMPARE(replaceMods(mods, disabled, staged, release, stopped), QString());
        QCOMPARE(FS::read(mods.filePath("new.jar.disabled")), QByteArray("newer"));
        QCOMPARE(root.entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot), QStringList({"mods"}));
    }

    void sameFilenameAndStaleConfirmation()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        QDir root(folder.path());
        QDir mods(root.filePath("mods"));
        QVERIFY(QDir().mkpath(mods.path()));
        const auto installed = mods.filePath("example.jar");
        const auto staged = root.filePath("example.jar");
        QVERIFY(writeMod(mods, "example.jar", "fabric.mod.json", R"({"id":"example","version":"1"})"));
        QVERIFY(writeMod(root, "example.jar", "fabric.mod.json", R"({"id":"example","version":"2"})"));
        Release release{};
        release.filename = "example.jar";
        release.sha512 = QByteArray::fromHex(Modrinth::sha512(staged).toLatin1());
        const auto plan = planInstall(mods, staged, release);
        QVERIFY(plan.error.isEmpty());
        QCOMPARE(plan.originals.value("example.jar"), Modrinth::sha512(installed));
        std::atomic_bool stopped(true);
        QVERIFY(!replaceMods(mods, plan.originals, staged, release, stopped).isEmpty());
        QCOMPARE(Modrinth::sha512(installed), plan.originals.first());
        stopped = false;
        const auto original = FS::read(installed);
        FS::write(installed, "unrelated edit");
        QVERIFY(!replaceMods(mods, plan.originals, staged, release, stopped).isEmpty());
        QCOMPARE(FS::read(installed), QByteArray("unrelated edit"));
        QVERIFY(!planInstall(mods, staged, release).error.isEmpty());
        QVERIFY(QFile::remove(installed));
        FS::write(installed + "/document", "keep");
        QVERIFY(!replaceMods(mods, plan.originals, staged, release, stopped).isEmpty());
        QCOMPARE(FS::read(installed + "/document"), QByteArray("keep"));
        QVERIFY(QDir(installed).removeRecursively());
#ifndef Q_OS_WIN
        FS::write(root.filePath("linked"), original);
        QVERIFY(QFile::link(root.filePath("linked"), installed));
        QVERIFY(!replaceMods(mods, plan.originals, staged, release, stopped).isEmpty());
        QVERIFY(QFileInfo(installed).isSymLink());
        QVERIFY(QFile::remove(installed));
#endif
        FS::write(installed, original);
        QCOMPARE(replaceMods(mods, plan.originals, staged, release, stopped), QString());
        QCOMPARE(Modrinth::sha512(installed), QString::fromLatin1(release.sha512.toHex()));
    }

    void modrinthQuery()
    {
        Catalog catalog{"1.21.1", "fabric"};
        const QString term = "One + two & 100% #3";
        QUrlQuery query(catalog.searchUrl(term, 25));
        QCOMPARE(query.queryItemValue("query", QUrl::FullyDecoded), term);
        QCOMPARE(query.queryItemValue("offset"), QString("25"));
        auto facets = QJsonDocument::fromJson(query.queryItemValue("facets", QUrl::FullyDecoded).toUtf8()).array();
        QVERIFY(facets.contains(QJsonArray{"categories:fabric"}));
        QVERIFY(facets.contains(QJsonArray{"versions:1.21.1"}));
        QVERIFY(facets.contains(QJsonArray{"project_type:mod"}));
    }

    void projectArtwork()
    {
        Catalog catalog{"1.21.1", "fabric"};
        QJsonObject project{{"project_id", "Test"}, {"project_type", "mod"}, {"author", "Example"},
                            {"downloads", 1500}, {"icon_url", "https://cdn.modrinth.com/data/Test/icon.webp"},
                            {"featured_gallery", "https://cdn.modrinth.com/data/Test/images/featured.png"},
                            {"gallery", QJsonArray{"https://cdn.modrinth.com/data/Test/images/second.png",
                                                   "https://cdn.modrinth.com/data/Test/images/featured.png", "file:///image.png"}}};
        QJsonObject other{{"project_id", "Other"}, {"project_type", "mod"}, {"icon_url", "https://example.org/icon.jpg"}};
        QJsonDocument data(QJsonObject{{"hits", QJsonArray{project, other}}});
        auto projects = catalog.projects(data);
        QCOMPARE(projects.size(), 2);
        QCOMPARE(projects.first().author, QString("Example"));
        QCOMPARE(projects.first().downloads, qint64(1500));
        QCOMPARE(projects.first().icon.fileName(), QString("icon.webp"));
        QCOMPARE(projects.first().gallery.size(), 2);
        QCOMPARE(projects.first().gallery.first().fileName(), QString("featured.png"));
        QVERIFY(projects.last().icon.isEmpty());
        QVERIFY(projects.last().gallery.isEmpty());
    }

    void modrinthReleases()
    {
        Catalog catalog{"1.21.1", "fabric"};
        QJsonObject primary{{"filename", "mod.jar"}, {"primary", true},
                            {"url", "https://cdn.modrinth.com/data/example/mod.jar"},
                            {"hashes", QJsonObject{{"sha512", QString(128, 'a')}}}};
        QJsonObject version{{"project_id", "example"}, {"game_versions", QJsonArray{"1.21.1"}},
                            {"loaders", QJsonArray{"fabric"}}, {"files", QJsonArray{QJsonObject{}, primary}}};
        auto results = catalog.releases(QJsonDocument(QJsonArray{version}), "example");
        QCOMPARE(results.size(), 1);
        QCOMPARE(results.first().filename, QString("mod.jar"));
        QCOMPARE(results.first().sha512, QByteArray::fromHex(QByteArray(128, 'a')));
        auto skipped = [&] { return catalog.releases(QJsonDocument(QJsonArray{version}), "example").isEmpty(); };
        catalog.loader = "forge";
        QVERIFY(skipped());
        catalog.loader = "fabric";
        catalog.minecraft = "1.21";
        QVERIFY(skipped());
        catalog.minecraft = "1.21.1";
        primary["url"] = "http://cdn.modrinth.com/mod.jar";
        version["files"] = QJsonArray{primary};
        QVERIFY(skipped());
        primary["url"] = "https://cdn.modrinth.com/mod.jar";
        primary["hashes"] = QJsonObject{};
        version["files"] = QJsonArray{primary};
        QVERIFY(skipped());
    }

    void invalidChecksums()
    {
        QVERIFY(parseSha512(QByteArray(127, 'a')).isEmpty());
        QVERIFY(parseSha512(QByteArray(128, 'g')).isEmpty());
        QVERIFY(parseSha512(QByteArray(128, 'a') + 'x').isEmpty());
        QCOMPARE(parseSha512(QByteArray(128, 'A') + '\n').size(), 64);
    }

    void renamedMod()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        QDir mods(folder.path());
        QFile file(mods.filePath("renamed.jar.disabled"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QByteArray contents("same bytes");
        QCOMPARE(file.write(contents), qint64(contents.size()));
        file.close();
        auto hash = QCryptographicHash::hash(contents, QCryptographicHash::Sha512);
        QCOMPARE(installedFile(mods, contents.size(), hash), QString("renamed.jar.disabled"));
        QVERIFY(installedFile(mods, contents.size(), QByteArray(64, 'x')).isEmpty());
        QVERIFY(installedFile(mods, contents.size() + 1, hash).isEmpty());
    }

    void safeDestination()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        QDir mods(folder.path());
        QVERIFY(!available(mods, "../outside.jar"));
        QVERIFY(!available(mods, "..\\outside.jar"));
        QVERIFY(!available(mods, "drive:mod.jar"));
        QVERIFY(!available(mods, "mod.jar.disabled"));
        QVERIFY(available(mods, "mod.jar"));
        QFile file(mods.filePath("mod.jar"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        QVERIFY(!available(mods, "mod.jar"));
        QVERIFY(file.rename(mods.filePath("mod.jar.disabled")));
        QVERIFY(!available(mods, "mod.jar"));
    }
};

QTEST_GUILESS_MAIN(ModCatalogTest)
#include "ModCatalog_test.moc"
