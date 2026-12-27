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

    static QString writePack(const QDir &root, const QString &name, const QJsonArray &files, const QMap<QString, QByteArray> &overrides)
    {
        const auto source = root.filePath("src-" + name);
        Json::write(QJsonObject{{"formatVersion", 1}, {"game", "minecraft"}, {"files", files},
                                {"dependencies", QJsonObject{{"minecraft", "1.21.1"}}}}, source + "/modrinth.index.json");
        for (auto it = overrides.begin(); it != overrides.end(); ++it)
            FS::write(source + "/overrides/" + it.key(), it.value());
        const auto path = root.filePath(name + ".mrpack");
        JlCompress::compressDir(path, source);
        return path;
    }

private slots:
    void enabledAndDisabledCopies()
    {
        QTemporaryDir folder;
        const QDir root(folder.path());
        const QJsonObject optional{{"path", "mods/b.jar"}, {"hashes", QJsonObject{{"sha512", QString(128, 'a')}}},
                                   {"env", QJsonObject{{"client", "optional"}}}, {"downloads", QJsonArray{"https://example.org/b.jar"}}};
        const auto archive = writePack(root, "pack", {optional}, {{"mods/a.jar", "new"}, {"mods/a.jar.disabled", "old"}, {"mods/b.jar", "b"}});
        const QDir extracted(root.filePath("extracted"));
        const auto pack = PackManifest::readArchive(archive, extracted);
        QCOMPARE(pack.files.keys(), QStringList({"mods/a.jar", "mods/a.jar.disabled", "mods/b.jar", "mods/b.jar.disabled"}));
        QCOMPARE(pack.files["mods/b.jar.disabled"].source, QString("index"));
        const QDir instance(root.filePath("instance")), game(root.filePath("instance/.minecraft"));
        pack.installOverrides(extracted, game);
        QCOMPARE(FS::read(game.filePath("mods/a.jar")), QByteArray("new"));
        QCOMPARE(FS::read(game.filePath("mods/a.jar.disabled")), QByteArray("old"));
        pack.save(instance);
        QCOMPARE(PackManifest::load(instance).files.keys(), pack.files.keys());
        const auto diff = comparePacks(instance, game, {}, {}, archive, QDir(root.filePath("next")));
        QVERIFY(diff.changes[0].decision == Decision::Unchanged);
        QVERIFY(diff.changes[1].decision == Decision::Unchanged);
    }

    void caseVariants()
    {
        PackManifest pack;
        add(pack, "config/A.txt", 'a');
        add(pack, "config/a.txt", 'b');
        pack.files["config/A.txt"].source = "client-overrides";
        pack.files["config/a.txt"].source = "overrides";
        pack.mergeCaseVariants();
        QCOMPARE(pack.files.keys(), QStringList({"config/A.txt"}));
    }

    void localFileStates()
    {
        QTemporaryDir folder;
        const QDir root(folder.path());
        const auto base = writePack(root, "base", {}, {{"resourcepacks/r.zip", "v1"}, {"options.txt", "o"}, {"config/a.txt", "a"}});
        const auto next = writePack(root, "next", {}, {{"resourcepacks/r.zip", "v2"}, {"options.txt", "o"}, {"config/a.txt", "a"}});
        const QDir game(root.filePath("game"));
        FS::write(game.filePath("resourcepacks/r.zip.disabled"), "v1");
        FS::write(game.filePath("mods/both.jar"), "new");
        FS::write(game.filePath("mods/both.jar.disabled"), "old");
        QVERIFY(QDir(game).mkpath("config/a.txt"));
        FS::write(root.filePath("shared.txt"), "o");
#ifndef Q_OS_WIN
        QVERIFY(QFile::link(root.filePath("shared.txt"), game.filePath("options.txt")));
#else
        FS::write(game.filePath("options.txt"), "o");
#endif
        QMap<QString, Change> changes;
        for (const auto &change : comparePacks(root, game, {}, base, next, QDir(root.filePath("out"))).changes)
            changes.insert(change.base.path.isEmpty() ? change.local.path : change.base.path, change);
        QVERIFY(changes["options.txt"].decision == Decision::Unchanged);
        QVERIFY(changes["config/a.txt"].decision == Decision::Review);
        QVERIFY(changes["resourcepacks/r.zip"].decision == Decision::TakeIncoming);
        QVERIFY(changes["resourcepacks/r.zip"].preserveToggle);
        QVERIFY(changes["mods/both.jar"].decision == Decision::KeepLocal);
        QVERIFY(changes["mods/both.jar.disabled"].decision == Decision::KeepLocal);
    }

    void playerMods()
    {
        PackManifest base, local, incoming;
        add(local, "mods/minimap-1.0.jar", 'a');
        add(incoming, "mods/library-2.0.jar", 'b', "library");
        QVERIFY(compareFiles(base, local, incoming).last().decision == Decision::TakeIncoming);
        incoming.files.clear();
        add(incoming, "mods/minimap-fabric-2.0.jar", 'b', "minimap");
        QVERIFY(compareFiles(base, local, incoming).last().decision == Decision::Review);
    }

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
