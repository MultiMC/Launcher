
#include <JlCompress.h>
#include <QTest>
#include <QTemporaryDir>
#include "TestUtil.h"

#include "FileSystem.h"
#include "minecraft/mod/ModFolderModel.h"

class ModFolderModelTest : public QObject
{
    Q_OBJECT

private
slots:
    void bundledIcon_data()
    {
        QTest::addColumn<QString>("metadataFile");
        QTest::addColumn<QByteArray>("metadata");
        QTest::addColumn<bool>("disabled");

        QTest::newRow("fabric") << QString("fabric.mod.json")
            << QByteArray(R"({"schemaVersion":1,"id":"example","version":"1","icon":"assets/icon.png"})") << false;
        QTest::newRow("fabric-disabled-multiple-sizes") << QString("fabric.mod.json")
            << QByteArray(R"({"schemaVersion":1,"id":"example","version":"1","icon":{"16":"small.png","128":"assets/icon.png","256":"missing.png"}})") << true;
        QTest::newRow("quilt") << QString("quilt.mod.json")
            << QByteArray(R"({"schema_version":1,"quilt_loader":{"id":"example","version":"1","metadata":{"icon":{"128":"assets/icon.png","4096":"huge.png"}}}})") << false;
        QTest::newRow("forge") << QString("META-INF/mods.toml")
            << QByteArray("logoFile=\"/assets/icon.png\"\n[[mods]]\nmodId=\"example\"\nversion=\"1\"\n") << false;
        QTest::newRow("neoforge") << QString("META-INF/neoforge.mods.toml")
            << QByteArray("[[mods]]\nmodId=\"example\"\nversion=\"1\"\nlogoFile=\"assets/icon.png\"\n") << false;
        QTest::newRow("legacy-forge") << QString("mcmod.info")
            << QByteArray(R"([{"modid":"example","version":"1","logoFile":"assets/icon.png"}])") << false;
    }

    void bundledIcon()
    {
        QFETCH(QString, metadataFile);
        QFETCH(QByteArray, metadata);
        QFETCH(bool, disabled);

        QTemporaryDir files;
        QTemporaryDir mods;
        QVERIFY(files.isValid());
        QVERIFY(mods.isValid());
        QDir source(files.path());
        FS::write(source.filePath(metadataFile), metadata);
        QVERIFY(source.mkpath("assets"));
        QImage image(128, 64, QImage::Format_ARGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(source.filePath("assets/icon.png")));
        QImage small(16, 16, QImage::Format_ARGB32);
        small.fill(Qt::blue);
        QVERIFY(small.save(source.filePath("small.png")));

        const QFileInfo archive(QDir(mods.path()).filePath(disabled ? "example.jar.disabled" : "example.jar"));
        QVERIFY(JlCompress::compressDir(archive.filePath(), source.path()));
        const Mod mod(archive);
        QCOMPARE(mod.enabled(), !disabled);

        LocalModParseTask task(0, mod.type(), archive, true);
        task.run();
        QVERIFY(task.result()->details);
        QCOMPARE(task.result()->details->mod_id, QString("example"));
        QCOMPARE(task.result()->details->version, QString("1"));
        QCOMPARE(task.result()->icon.size(), QSize(64, 32));
        QCOMPARE(task.result()->icon.pixelColor(0, 0), QColor(Qt::red));

        LocalModParseTask metadataOnly(0, mod.type(), archive);
        metadataOnly.run();
        QVERIFY(metadataOnly.result()->details);
        QVERIFY(metadataOnly.result()->icon.isNull());
    }

    void unusableBundledIcon_data()
    {
        QTest::addColumn<QString>("iconPath");
        QTest::addColumn<QByteArray>("iconBytes");

        QTest::newRow("missing") << QString("missing.png") << QByteArray("not an image");
        QTest::newRow("invalid") << QString("icon.png") << QByteArray("not an image");
        QTest::newRow("too-many-bytes") << QString("icon.png") << QByteArray(2 * 1024 * 1024 + 1, 'x');
        QTest::newRow("oversized-image") << QString("icon.png") << QByteArray();
    }

    void unusableBundledIcon()
    {
        QFETCH(QString, iconPath);
        QFETCH(QByteArray, iconBytes);

        QTemporaryDir files;
        QTemporaryDir mods;
        QVERIFY(files.isValid());
        QVERIFY(mods.isValid());
        QDir source(files.path());
        FS::write(source.filePath("fabric.mod.json"),
                  R"({"id":"example","name":"Example","icon":")" + iconPath.toUtf8() + R"("})");
        const auto imagePath = source.filePath("icon.png");
        if (iconBytes.isEmpty()) {
            QImage image(1025, 64, QImage::Format_ARGB32);
            image.fill(Qt::red);
            QVERIFY(image.save(imagePath));
        } else {
            FS::write(imagePath, iconBytes);
        }

        const QFileInfo archive(QDir(mods.path()).filePath("example.jar"));
        QVERIFY(JlCompress::compressDir(archive.filePath(), source.path()));
        LocalModParseTask task(0, Mod::MOD_ZIPFILE, archive, true);
        task.run();
        QVERIFY(task.result()->details);
        QCOMPARE(task.result()->details->name, QString("Example"));
        QVERIFY(task.result()->icon.isNull());
    }

    // test for GH-1178 - install a folder with files to a mod list
    void test_1178()
    {
        // source
        QString source = QFINDTESTDATA("data/test_folder");

        // sanity check
        QVERIFY(!source.endsWith('/'));

        auto verify = [](QString path)
        {
            QDir target_dir(FS::PathCombine(path, "test_folder"));
            QVERIFY(target_dir.entryList().contains("pack.mcmeta"));
            QVERIFY(target_dir.entryList().contains("assets"));
        };

        // 1. test with no trailing /
        {
            QString folder = source;
            QTemporaryDir tempDir;
            ModFolderModel m(tempDir.path());
            m.installMod(folder);
            verify(tempDir.path());
        }

        // 2. test with trailing /
        {
            QString folder = source + '/';
            QTemporaryDir tempDir;
            ModFolderModel m(tempDir.path());
            m.installMod(folder);
            verify(tempDir.path());
        }
    }
};

QTEST_GUILESS_MAIN(ModFolderModelTest)

#include "ModFolderModel_test.moc"
