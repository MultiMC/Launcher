#include "ModCatalog.h"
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
private slots:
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
