
#include "JsonStore.h"
#include "Paths.h"

#include "test_registry.h"

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

namespace {

class ScopedDataRoot
{
public:
    ScopedDataRoot()
    {
        Paths::setOverrideRoot(m_dir.path());
    }
    ~ScopedDataRoot() { Paths::setOverrideRoot(QString()); }

    ScopedDataRoot(const ScopedDataRoot &) = delete;
    ScopedDataRoot &operator=(const ScopedDataRoot &) = delete;

    QString root() const { return m_dir.path(); }
    QString path(const QString &relative) const { return m_dir.filePath(relative); }
    bool isValid() const { return m_dir.isValid(); }

private:
    QTemporaryDir m_dir;
};

QStringList entries(const QString &dirPath, const QString &nameFilter)
{
    return QDir(dirPath).entryList({ nameFilter }, QDir::Files | QDir::Hidden);
}

} // namespace

class PathsTest : public QObject
{
    Q_OBJECT

private slots:
    void overrideRootRedirectsEveryPath()
    {
        ScopedDataRoot scoped;
        QVERIFY(scoped.isValid());

        const QString data = Paths::dataDir();
        QVERIFY2(data.startsWith(scoped.root()),
                 qPrintable(QStringLiteral("dataDir 应在重定向根下，实际 %1").arg(data)));

        const QStringList paths = {
            Paths::profilesFile(),   Paths::subsFile(),        Paths::settingsFile(),
            Paths::geoCacheFile(),   Paths::geoDbDir(),        Paths::runtimeDir(),
            Paths::lockFile(),       Paths::corePidFile(),     Paths::logDir(),
        };
        for (const QString &p : paths) {
            QVERIFY2(p.startsWith(scoped.root()),
                     qPrintable(QStringLiteral("路径 %1 逃出了重定向根").arg(p)));
        }
    }

    void envVarOverridesDataDir()
    {
        Paths::setOverrideRoot(QString());

        QTemporaryDir envDir;
        QVERIFY(envDir.isValid());

        const QByteArray previous = qgetenv("XRAYA_DATA_DIR");
        qputenv("XRAYA_DATA_DIR", envDir.path().toLocal8Bit());

        const QString data = Paths::dataDir();

        if (previous.isEmpty()) {
            qunsetenv("XRAYA_DATA_DIR");
        } else {
            qputenv("XRAYA_DATA_DIR", previous);
        }

        QCOMPARE(QDir::cleanPath(data), QDir::cleanPath(envDir.path()));
    }

    void dataDirIsCreatedOnDemand()
    {
        ScopedDataRoot scoped;
        const QString data = Paths::dataDir();
        QVERIFY2(QFileInfo(data).isDir(), "dataDir() 返回的目录必须已存在");

        const QString run = Paths::runtimeDir();
        QVERIFY2(QFileInfo(run).isDir(), "runtimeDir() 返回的目录必须已存在");
    }

    void dataDirPermissionsAreOwnerOnly()
    {
        ScopedDataRoot scoped;
        const QString data = Paths::dataDir();

        const QFile::Permissions perms = QFileInfo(data).permissions();
        QVERIFY2(perms.testFlag(QFile::ReadOwner), "owner 必须可读");
        QVERIFY2(perms.testFlag(QFile::WriteOwner), "owner 必须可写");
        QVERIFY2(!perms.testFlag(QFile::ReadGroup), "组不得可读（含订阅凭据）");
        QVERIFY2(!perms.testFlag(QFile::ReadOther), "其它用户不得可读（含订阅凭据）");
        QVERIFY2(!perms.testFlag(QFile::WriteOther), "其它用户不得可写");
    }

    void fileNamesMatchContract()
    {
        ScopedDataRoot scoped;
        QVERIFY(Paths::profilesFile().endsWith(QStringLiteral("/data/profiles.json")));
        QVERIFY(Paths::subsFile().endsWith(QStringLiteral("/data/subscriptions.json")));
        QVERIFY(Paths::settingsFile().endsWith(QStringLiteral("/config/settings.json")));
        QVERIFY(Paths::lockFile().endsWith(QStringLiteral("/runtime/xraya.lock")));
        QVERIFY(Paths::corePidFile().endsWith(QStringLiteral("/runtime/xray.pid")));
    }
};

class JsonStoreTest : public QObject
{
    Q_OBJECT

private slots:
    void writeThenReadRoundTrips()
    {
        ScopedDataRoot scoped;
        const QString path = scoped.path(QStringLiteral("roundtrip.json"));

        QJsonObject obj;
        obj.insert(QStringLiteral("schemaVersion"), 1);
        obj.insert(QStringLiteral("name"), QStringLiteral("测试节点 🇯🇵"));
        obj.insert(QStringLiteral("port"), 443);
        obj.insert(QStringLiteral("nested"), QJsonObject{ { QStringLiteral("k"), 1 } });

        QVERIFY2(JsonStore::save(path, QJsonDocument(obj)).has_value(),
                 "save 必须成功");

        auto loaded = JsonStore::readObject(path);
        QVERIFY2(loaded.has_value(), "readObject 必须成功");
        QCOMPARE(*loaded, obj);

        auto doc = JsonStore::load(path);
        QVERIFY(doc.has_value());
        QVERIFY(doc->isObject());
    }

    void savedFileIsOwnerReadWriteOnly()
    {
        ScopedDataRoot scoped;
        const QString path = scoped.path(QStringLiteral("secret.json"));

        QJsonObject obj;
        obj.insert(QStringLiteral("url"), QStringLiteral("https://example.com/sub/TOKEN"));
        QVERIFY(JsonStore::save(path, QJsonDocument(obj)).has_value());

        const QFile::Permissions perms = QFileInfo(path).permissions();
        QVERIFY2(perms.testFlag(QFile::ReadOwner), "owner 必须可读");
        QVERIFY2(perms.testFlag(QFile::WriteOwner), "owner 必须可写");
        QVERIFY2(!perms.testFlag(QFile::ReadGroup), "组不得可读（内含订阅 token）");
        QVERIFY2(!perms.testFlag(QFile::ReadOther), "其它用户不得可读（内含订阅 token）");
        QVERIFY2(!perms.testFlag(QFile::WriteGroup), "组不得可写");
        QVERIFY2(!perms.testFlag(QFile::WriteOther), "其它用户不得可写");
        QVERIFY2(!perms.testFlag(QFile::ExeOwner), "数据文件不需要可执行位");
    }

    void atomicWriteLeavesNoTemporaryFiles()
    {
        ScopedDataRoot scoped;
        const QString path = scoped.path(QStringLiteral("atomic.json"));

        for (int i = 0; i < 5; ++i) {
            QJsonObject obj;
            obj.insert(QStringLiteral("iteration"), i);
            QVERIFY(JsonStore::save(path, QJsonDocument(obj)).has_value());
        }

        const QStringList files = entries(scoped.path(QStringLiteral(".")), QStringLiteral("*.json"));
        QCOMPARE(files, QStringList{ QStringLiteral("atomic.json") });

        const QStringList all = QDir(scoped.path(QStringLiteral("."))).entryList(QDir::Files | QDir::Hidden);
        for (const QString &name : all) {
            QVERIFY2(!name.contains(QStringLiteral("atomic.json.")),
                     qPrintable(QStringLiteral("残留临时文件：%1").arg(name)));
        }
    }

    void corruptFileIsRenamedAndReported()
    {
        ScopedDataRoot scoped;
        const QString path = scoped.path(QStringLiteral("broken.json"));

        {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("{ \"schemaVersion\": 1, \"nodes\": [ {");
            f.close();
        }

        auto loaded = JsonStore::load(path);
        QVERIFY2(!loaded.has_value(), "坏 JSON 必须返回错误，不能静默当成空数据");

        QVERIFY2(!QFileInfo::exists(path), "损坏的原文件应已被改名");
        const QStringList corrupts =
            entries(scoped.path(QStringLiteral(".")), QStringLiteral("broken.json.corrupt-*"));
        QCOMPARE(corrupts.size(), 1);
    }

    void corruptFileThenWriteContinues()
    {
        ScopedDataRoot scoped;
        const QString path = scoped.path(QStringLiteral("recover.json"));

        {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("not json at all");
            f.close();
        }

        QVERIFY(!JsonStore::readObject(path).has_value());

        QJsonObject fresh;
        fresh.insert(QStringLiteral("schemaVersion"), 1);
        QVERIFY(JsonStore::save(path, QJsonDocument(fresh)).has_value());

        auto reloaded = JsonStore::readObject(path);
        QVERIFY(reloaded.has_value());
        QCOMPARE(*reloaded, fresh);
    }

    void missingFileIsNotAnError()
    {
        ScopedDataRoot scoped;
        const QString path = scoped.path(QStringLiteral("never-existed.json"));

        auto doc = JsonStore::load(path);
        QVERIFY2(doc.has_value(), "文件不存在必须是成功 + null 文档");
        QVERIFY2(doc->isNull(), "文件不存在时应返回 null 文档");

        auto obj = JsonStore::readObject(path);
        QVERIFY(obj.has_value());
        QVERIFY2(obj->isEmpty(), "不存在的文件读成空对象");

        QVERIFY(entries(scoped.path(QStringLiteral(".")),
                        QStringLiteral("never-existed.json.corrupt-*"))
                    .isEmpty());
    }

    void emptyFileIsTreatedAsCorrupt()
    {
        ScopedDataRoot scoped;
        const QString path = scoped.path(QStringLiteral("empty.json"));

        {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.close();
        }
        QCOMPARE(QFileInfo(path).size(), Q_INT64_C(0));

        QVERIFY2(!JsonStore::load(path).has_value(), "0 字节文件必须判为损坏");
        QCOMPARE(entries(scoped.path(QStringLiteral(".")),
                         QStringLiteral("empty.json.corrupt-*"))
                     .size(),
                 1);
    }

    void backupFailurePreservesPreviousCopy()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());
        const QString path = root.path(QStringLiteral("previous.json"));
        const QString backup = path + QStringLiteral(".bak");
        const QJsonObject first{{QStringLiteral("revision"), 1}};
        QVERIFY(JsonStore::writeObject(path, first));
        QVERIFY(JsonStore::backup(path));
        for (const QByteArray &invalid : {QByteArray(), QByteArray("{broken")}) {
            QFile damaged(path);
            QVERIFY(damaged.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(damaged.write(invalid), invalid.size());
            damaged.close();
            QVERIFY(!JsonStore::backup(path));
        }
        QVERIFY(QFile::remove(path));
        QVERIFY(QDir().mkdir(path));
        QVERIFY(!JsonStore::backup(path));
        const auto recovered = JsonStore::readObject(backup);
        QVERIFY(recovered.has_value());
        QCOMPARE(*recovered, first);
    }

    void backupRejectsLinksAndLeavesPrimaryIntact()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());
        const QString path = root.path(QStringLiteral("store.json"));
        const QString other = root.path(QStringLiteral("other.json"));
        const QString backup = path + QStringLiteral(".bak");
        const QJsonObject first{{QStringLiteral("revision"), 1}};
        const QJsonObject second{{QStringLiteral("revision"), 2}};
        QVERIFY(JsonStore::writeObject(path, first));
        QVERIFY(JsonStore::writeObject(other, second));
        QVERIFY(QFile::link(other, backup));
        QVERIFY(!JsonStore::saveWithBackup(path, QJsonDocument(second)));
        QVERIFY(QFileInfo(backup).isSymLink());
        QVERIFY(!JsonStore::backup(backup));
        const auto original = JsonStore::readObject(path);
        const auto target = JsonStore::readObject(other);
        QVERIFY(original && target);
        QCOMPARE(*original, first);
        QCOMPARE(*target, second);
    }

    void backupCreatesOwnerOnlyCopy()
    {
        ScopedDataRoot scoped;
        const QString path = scoped.path(QStringLiteral("withbackup.json"));

        QJsonObject obj;
        obj.insert(QStringLiteral("password"), QStringLiteral("hunter2"));
        QVERIFY(JsonStore::save(path, QJsonDocument(obj)).has_value());

        QVERIFY(JsonStore::backup(path));

        const QString bak = path + QStringLiteral(".bak");
        QVERIFY2(QFileInfo::exists(bak), "backup() 必须生成 .bak");

        auto original = JsonStore::readObject(path);
        auto copied = JsonStore::readObject(bak);
        QVERIFY(original.has_value() && copied.has_value());
        QCOMPARE(*original, *copied);

        const QFile::Permissions perms = QFileInfo(bak).permissions();
        QVERIFY2(!perms.testFlag(QFile::ReadOther), "备份不得对其它用户可读");
    }

    void arrayRoundTrips()
    {
        ScopedDataRoot scoped;
        const QString path = scoped.path(QStringLiteral("arr.json"));

        QJsonArray arr;
        for (int i = 0; i < 3; ++i) {
            QJsonObject item;
            item.insert(QStringLiteral("i"), i);
            arr.append(item);
        }
        QVERIFY(JsonStore::writeArray(path, arr).has_value());

        auto loaded = JsonStore::readArray(path);
        QVERIFY(loaded.has_value());
        QCOMPARE(*loaded, arr);
    }

    void wrongRootTypeIsReported()
    {
        ScopedDataRoot scoped;
        const QString path = scoped.path(QStringLiteral("wrongroot.json"));

        QJsonArray arr;
        arr.append(1);
        QVERIFY(JsonStore::writeArray(path, arr).has_value());

        QVERIFY2(!JsonStore::readObject(path).has_value(),
                 "顶层是数组时 readObject 必须报错，不能悄悄返回空对象");
    }
};

XRAYA_REGISTER_TEST(PathsTest)
XRAYA_REGISTER_TEST(JsonStoreTest)

#include "test_json_store.moc"
