#include "ModrinthHashLookupRequest.h"
#include "PackComparison.h"
#include "FileSystem.h"
#include "Json.h"
#include <JlCompress.h>
#include <QTemporaryDir>
#include <QTest>

using namespace Modrinth;

class ModrinthPackTest : public QObject
{
    Q_OBJECT

    static File add(PackManifest &pack, const QString &path, QChar hash, QString project = {})
    {
        File file;
        file.path = path;
        file.sha512 = QString(128, hash);
        file.project = project;
        pack.files.insert(path, file);
        return file;
    }

private slots:
    void exactMatch()
    {
        const QString hash(128, 'a');
        const QString unknown(128, 'b');
        QJsonObject primary{{"hashes", QJsonObject{{"sha512", unknown}}}};
        QJsonObject other{{"hashes", QJsonObject{{"sha512", hash}}}};
        QJsonObject version{{"id", "v2"}, {"project_id", "test"}, {"version_number", "2.0"},
                            {"files", QJsonArray{primary, other}}};
        auto result = HashLookupRequest::parse({{QFileInfo("a.jar"), hash}, {QFileInfo("b.jar.disabled"), hash},
                                                {QFileInfo("other.jar"), unknown}}, {{hash, version}});
        QCOMPARE(result.size(), 3);
        QVERIFY(result.first().found && result[1].found);
        QCOMPARE(result.first().fileJson, other);
        QCOMPARE(result[1].fileInfo.fileName(), QString("b.jar.disabled"));
        QCOMPARE(result[1].versionNumber, QString("2.0"));
        QVERIFY(!result.last().found);
        version["files"] = QJsonArray{primary};
        QVERIFY(!HashLookupRequest::parse({{QFileInfo("a.jar"), hash}}, {{hash, version}}).first().found);
    }

    void threeWay()
    {
        QVERIFY(decide("a", "a", "a") == Decision::Unchanged);
        QVERIFY(decide("a", "b", "b") == Decision::AlreadyMatches);
        QVERIFY(decide("a", "a", "b") == Decision::TakeIncoming);
        QVERIFY(decide("a", "b", "a") == Decision::KeepLocal);
        QVERIFY(decide("a", "b", "c") == Decision::Conflict);
        QVERIFY(decide("a", {}, "a") == Decision::KeepLocal);
        QVERIFY(decide("a", {}, "b") == Decision::Conflict);
        QVERIFY(decide("a", "b", {}) == Decision::Conflict);
        QVERIFY(decide("a", "a", {}) == Decision::TakeIncoming);
        QVERIFY(decide({}, {}, "a") == Decision::TakeIncoming);
        QVERIFY(decide({}, "b", "a") == Decision::Conflict);
        QVERIFY(decide({}, "a", {}) == Decision::KeepLocal);
    }

    void renamedVersions()
    {
        PackManifest base, local, incoming;
        add(base, "mods/v1.jar", 'a', "example");
        add(local, "mods/v1.jar", 'a');
        local.files.first().disabled = true;
        add(incoming, "mods/v2.jar", 'b', "example");
        auto changes = compareFiles(base, local, incoming);
        QCOMPARE(changes.size(), 1);
        QVERIFY(changes.first().decision == Decision::TakeIncoming);
        QVERIFY(changes.first().preserveToggle);
        local.files.clear();
        add(local, "mods/renamed.jar", 'a');
        changes = compareFiles(base, local, incoming);
        QCOMPARE(changes.size(), 1);
        QVERIFY(changes.first().decision == Decision::Conflict);
        local.files.clear();
        changes = compareFiles(base, local, incoming);
        QCOMPARE(changes.size(), 1);
        QVERIFY(changes.first().decision == Decision::Conflict);
        incoming.files.first().project.clear();
        changes = compareFiles(base, local, incoming);
        QCOMPARE(changes.size(), 2);
        QVERIFY(changes.last().decision == Decision::Review);
    }

    void ambiguousProjects()
    {
        PackManifest base, incoming;
        add(base, "mods/a.jar", 'a', "shared");
        add(base, "mods/b.jar", 'b', "shared");
        add(incoming, "mods/c.jar", 'c', "shared");
        auto changes = compareFiles(base, base, incoming);
        QCOMPARE(changes.size(), 3);
        QVERIFY(changes.last().decision == Decision::Review);
    }

    void importAndCompare()
    {
        QTemporaryDir workspace;
        QVERIFY(workspace.isValid());
        QDir root(workspace.path());
        auto path = [&](const QString &relative) { return root.filePath(relative); };
        QJsonObject entry{{"path", "mods/optional.jar"}, {"hashes", QJsonObject{{"sha512", QString(128, 'a')}}},
                          {"env", QJsonObject{{"client", "optional"}}},
                          {"downloads", QJsonArray{"https://cdn.modrinth.com/data/Test/versions/v1/mod.jar"}}};
        QJsonObject server{{"path", "mods/server.jar"}, {"env", QJsonObject{{"client", "unsupported"}}}};
        QJsonObject index{{"name", "Pack"}, {"versionId", "1"}, {"formatVersion", 1}, {"game", "minecraft"},
                          {"files", QJsonArray{entry, server}}, {"dependencies", QJsonObject{{"minecraft", "1.21.1"}}}};
        Json::write(index, path("src/modrinth.index.json"));
        FS::write(path("src/overrides/config/game.ini"), "common");
        FS::write(path("src/client-overrides/config/game.ini"), "client");
        FS::write(path("src/server-overrides/server.ini"), "server");
        QVERIFY(JlCompress::compressDir(path("base.mrpack"), path("src")));
        auto pack = PackManifest::readArchive(path("base.mrpack"), QDir(path("original")));
        QCOMPARE(pack.files.size(), 2);
        QCOMPARE(pack.files["mods/optional.jar"].diskPath(), QString("mods/optional.jar.disabled"));
        QCOMPARE(pack.files["mods/optional.jar"].project, QString("Test"));
        QVERIFY(pack.files["mods/optional.jar"].optional);
        QCOMPARE(pack.files["config/game.ini"].source, QString("client-overrides"));
        QDir instance(path("instance")), game(path("instance/.minecraft"));
        pack.installOverrides(QDir(path("original")), game);
        QCOMPARE(FS::read(game.filePath("config/game.ini")), QByteArray("client"));
        pack.save(instance);
        auto saved = PackManifest::load(instance);
        QCOMPARE(saved.archiveHash, sha512(path("base.mrpack")));
        QCOMPARE(saved.files["config/game.ini"].sha512, sha512(game.filePath("config/game.ini")));
        QVERIFY(saved.files["mods/optional.jar"].disabled);
        FS::write(game.filePath("config/game.ini"), "player");
        FS::write(game.filePath("mods/local.jar"), "new");
        FS::write(game.filePath("saves/world/level.dat"), "untouched");
        FS::write(path("src/client-overrides/config/game.ini"), "incoming");
        QVERIFY(JlCompress::compressDir(path("next.mrpack"), path("src")));
        auto diff = comparePacks(instance, game, pack.components, {}, path("next.mrpack"), QDir(path("next")));
        QCOMPARE(diff.changes.size(), 3);
        QVERIFY(diff.changes[0].decision == Decision::Conflict);
        QCOMPARE(diff.changes[0].base.text, QString("client"));
        QCOMPARE(diff.changes[0].local.text, QString("player"));
        QCOMPARE(diff.changes[0].incoming.text, QString("incoming"));
        QVERIFY(diff.changes[1].decision == Decision::KeepLocal);
        QVERIFY(diff.changes[2].decision == Decision::KeepLocal);
        QCOMPARE(PackManifest::load(instance).archiveHash, saved.archiveHash);
        QCOMPARE(FS::read(game.filePath("config/game.ini")), QByteArray("player"));
        QCOMPARE(FS::read(game.filePath("saves/world/level.dat")), QByteArray("untouched"));
        auto older = comparePacks(instance, game, pack.components, path("base.mrpack"), path("next.mrpack"), QDir(path("other")));
        QCOMPARE(older.base.archiveHash, saved.archiveHash);
        QVERIFY(older.changes.first().decision == Decision::Conflict);
    }

    void rejectInvalidPaths()
    {
        QCOMPARE(checkedPath("mods\\example.jar"), QString("mods/example.jar"));
        QVERIFY_EXCEPTION_THROWN(checkedPath("/mods/mod.jar"), Exception);
        QVERIFY_EXCEPTION_THROWN(checkedPath("mods/../../file"), Exception);
        QVERIFY_EXCEPTION_THROWN(checkedPath("..\\outside"), Exception);
        QVERIFY_EXCEPTION_THROWN(checkedPath("C:/test"), Exception);
        QVERIFY_EXCEPTION_THROWN(checkedPath(""), Exception);
    }
};

QTEST_GUILESS_MAIN(ModrinthPackTest)
#include "ModrinthPack_test.moc"
