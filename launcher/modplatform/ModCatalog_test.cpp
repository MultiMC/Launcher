#include "ModUpdateTask.h"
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
    void findUpdates()
    {
        const Catalog catalog{Source::Modrinth, "1.21.1", "fabric"};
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
        const Catalog catalog{Source::Modrinth, "1.21.1", "fabric"};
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
        QVERIFY(!replaceMods(mods, {"old.jar"}, staged, "other.jar").isEmpty());
        QVERIFY(!replaceMods(mods, {"old.jar"}, staged, "../new.jar").isEmpty());
        QVERIFY(!replaceMods(mods, {"old.jar"}, root.filePath("missing.jar"), "new.jar").isEmpty());
        QVERIFY(!replaceMods(mods, {"old.jar", "missing.jar"}, staged, "new.jar").isEmpty());
        QCOMPARE(FS::read(mods.filePath("old.jar")), QByteArray("old"));
        QCOMPARE(mods.entryList(QDir::Files).size(), 2);
        QCOMPARE(replaceMods(mods, {"old.jar"}, staged, "new.jar.disabled"), QString());
        QCOMPARE(mods.entryList(QDir::Files), QStringList({"new.jar.disabled", "other.jar"}));
        FS::write(staged, "newer");
        QCOMPARE(replaceMods(mods, {"new.jar.disabled"}, staged, "new.jar.disabled"), QString());
        QCOMPARE(FS::read(mods.filePath("new.jar.disabled")), QByteArray("newer"));
        QCOMPARE(root.entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot), QStringList({"mods"}));
    }

    void modrinthQuery()
    {
        Catalog catalog{Source::Modrinth, "1.21.1", "fabric"};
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
        Catalog catalog{Source::Modrinth, "1.21.1", "fabric"};
        QJsonObject project{{"project_id", "Test"}, {"project_type", "mod"}, {"author", "Example"},
                            {"downloads", 1500}, {"icon_url", "https://cdn.modrinth.com/data/Test/icon.webp"},
                            {"featured_gallery", "https://cdn.modrinth.com/data/Test/images/featured.png"},
                            {"gallery", QJsonArray{"https://cdn.modrinth.com/data/Test/images/second.png",
                                                   "https://cdn.modrinth.com/data/Test/images/featured.png", "file:///image.png"}}};
        QJsonObject other{{"project_id", "Other"}, {"project_type", "mod"}, {"icon_url", "https://example.org/icon.jpg"}};
        QJsonDocument data(QJsonObject{{"hits", QJsonArray{project, other}}});
        auto projects = catalog.projects(data, {});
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
        Catalog catalog{Source::Modrinth, "1.21.1", "fabric"};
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

    void ftb()
    {
        Catalog catalog{Source::FTB, "1.21.1", "neoforge"};
        auto index = QJsonDocument::fromJson(R"({"files":[
            {"name":"ftb-library-fabric","type":"DIRECTORY"},
            {"name":"ftb-library-neoforge","type":"DIRECTORY"},
            {"name":"ftb-teams-neoforge","type":"DIRECTORY"}]})");
        auto projects = catalog.projects(index, "library");
        QCOMPARE(projects.size(), 1);
        QCOMPARE(projects.first().name, QString("FTB Library"));
        QCOMPARE(projects.first().icon.host(), QString("media.forgecdn.net"));
        auto versions = QJsonDocument::fromJson(R"({"files":[
            {"name":"2100.1.1","type":"DIRECTORY"},
            {"name":"2101.1.41","type":"DIRECTORY"},
            {"name":"26.1.2.13","type":"DIRECTORY"}]})");
        auto releases = [&] { return catalog.releases(versions, projects.first().id); };
        QCOMPARE(releases().size(), 1);
        QCOMPARE(releases().first().url.toString(), QString("https://maven.ftb.dev/releases/dev/ftb/mods/"
            "ftb-library-neoforge/2101.1.41/ftb-library-neoforge-2101.1.41.jar"));
        catalog.minecraft = "1.21";
        QCOMPARE(releases().first().version, QString("2100.1.1"));
        catalog.minecraft = "26.1.2";
        QCOMPARE(releases().first().version, QString("26.1.2.13"));
        catalog.minecraft = "snapshot";
        QVERIFY(releases().isEmpty());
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
