//
// test_json_store.cpp —— 支撑件 JsonStore / Paths 的契约测试（T03）
//
// 断言的都是"会让用户丢数据"的行为，不是实现细节：
//   ① 原子写：写完能读回，且**不留下临时文件**
//   ② 权限 600：profiles.json / subscriptions.json 里含订阅 token 与节点密码，
//      同机其它用户能读到就是安全事故
//   ③ 损坏文件：读到坏 JSON 时必须改名 .corrupt-<ts> 留证，并按空数据继续，
//      绝不能静默当成"空数据"把用户原来的节点列表覆盖掉
//   ④ Paths：XRAYA_DATA_DIR 与 setOverrideRoot 都必须能隔离数据目录 ——
//      qa 的自动化隔离靠前者，单测互不污染靠后者
//
// 所有用例都走 setOverrideRoot(QTemporaryDir)，**绝不碰真实 ~/.local/share/Xraya**。
//

#include "JsonStore.h"
#include "Paths.h"

#include "test_registry.h"

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

namespace {

// 每个测试独立的数据根目录；析构时自动清理，并解除路径重定向。
class ScopedDataRoot
{
public:
    ScopedDataRoot()
    {
        // QTemporaryDir 默认建在 /tmp，天然隔离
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

// 列出某目录下匹配的条目名（用于断言"没有残留临时文件"/"出现了 .corrupt"）
QStringList entries(const QString &dirPath, const QString &nameFilter)
{
    return QDir(dirPath).entryList({ nameFilter }, QDir::Files | QDir::Hidden);
}

} // namespace

// ============================================================================
// ① Paths：路径拼装与隔离
// ============================================================================
class PathsTest : public QObject
{
    Q_OBJECT

private slots:
    // ①-1 setOverrideRoot 后，所有路径都必须落在该根下 —— 这是单测隔离的地基
    void overrideRootRedirectsEveryPath()
    {
        ScopedDataRoot scoped;
        QVERIFY(scoped.isValid());

        const QString data = Paths::dataDir();
        QVERIFY2(data.startsWith(scoped.root()),
                 qPrintable(QStringLiteral("dataDir 应在重定向根下，实际 %1").arg(data)));

        // 逐条检查关键路径都在根内，防止有人漏改某个函数还在读真实家目录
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

    // ①-2 XRAYA_DATA_DIR 环境变量必须被优先采纳（qa 的 A1–A10 自动化隔离靠它）
    void envVarOverridesDataDir()
    {
        // 先清掉 override root，让环境变量这条分支真正生效
        Paths::setOverrideRoot(QString());

        QTemporaryDir envDir;
        QVERIFY(envDir.isValid());

        const QByteArray previous = qgetenv("XRAYA_DATA_DIR");
        qputenv("XRAYA_DATA_DIR", envDir.path().toLocal8Bit());

        const QString data = Paths::dataDir();

        // 还原环境，避免污染后续用例
        if (previous.isEmpty()) {
            qunsetenv("XRAYA_DATA_DIR");
        } else {
            qputenv("XRAYA_DATA_DIR", previous);
        }

        QCOMPARE(QDir::cleanPath(data), QDir::cleanPath(envDir.path()));
    }

    // ①-3 数据目录必须被真正创建出来（writableLocation 不会自动 mkpath）
    void dataDirIsCreatedOnDemand()
    {
        ScopedDataRoot scoped;
        const QString data = Paths::dataDir();
        QVERIFY2(QFileInfo(data).isDir(), "dataDir() 返回的目录必须已存在");

        // 子目录同理：第一次取就应该建好，否则 JsonStore 写盘会失败
        const QString run = Paths::runtimeDir();
        QVERIFY2(QFileInfo(run).isDir(), "runtimeDir() 返回的目录必须已存在");
    }

    // ①-4 数据目录权限 0700：里面有订阅 token 与节点密码
    void dataDirPermissionsAreOwnerOnly()
    {
        ScopedDataRoot scoped;
        const QString data = Paths::dataDir();

        const QFile::Permissions perms = QFileInfo(data).permissions();
        QVERIFY2(perms.testFlag(QFile::ReadOwner), "owner 必须可读");
        QVERIFY2(perms.testFlag(QFile::WriteOwner), "owner 必须可写");
        // 关键断言：其它用户/组不得有任何权限
        QVERIFY2(!perms.testFlag(QFile::ReadGroup), "组不得可读（含订阅凭据）");
        QVERIFY2(!perms.testFlag(QFile::ReadOther), "其它用户不得可读（含订阅凭据）");
        QVERIFY2(!perms.testFlag(QFile::WriteOther), "其它用户不得可写");
    }

    // ①-5 文件名与位置必须是契约里逐字写的那几个（qa 的 jq 断言依赖它）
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

// ============================================================================
// ② JsonStore：原子写 + 权限 + 损坏处理
// ============================================================================
class JsonStoreTest : public QObject
{
    Q_OBJECT

private slots:
    // ②-1 写入后读回一致（对象）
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

        // 再走一遍 load()，确认顶层是对象
        auto doc = JsonStore::load(path);
        QVERIFY(doc.has_value());
        QVERIFY(doc->isObject());
    }

    // ②-2 写入后权限必须是 0600（不能靠 umask）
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

    // ②-3 原子写不得留下任何临时文件（QSaveFile 失败/成功后都要清理干净）
    void atomicWriteLeavesNoTemporaryFiles()
    {
        ScopedDataRoot scoped;
        const QString path = scoped.path(QStringLiteral("atomic.json"));

        for (int i = 0; i < 5; ++i) {
            QJsonObject obj;
            obj.insert(QStringLiteral("iteration"), i);
            QVERIFY(JsonStore::save(path, QJsonDocument(obj)).has_value());
        }

        // 目录里应当只剩目标文件本身
        const QStringList files = entries(scoped.path(QStringLiteral(".")), QStringLiteral("*.json"));
        QCOMPARE(files, QStringList{ QStringLiteral("atomic.json") });

        // 明确断言没有 .tmp / .XXXXXX 之类的残留
        const QStringList all = QDir(scoped.path(QStringLiteral("."))).entryList(QDir::Files | QDir::Hidden);
        for (const QString &name : all) {
            QVERIFY2(!name.contains(QStringLiteral("atomic.json.")),
                     qPrintable(QStringLiteral("残留临时文件：%1").arg(name)));
        }
    }

    // ②-4 损坏的 JSON：必须改名 .corrupt-<ts> 留证，并返回错误
    void corruptFileIsRenamedAndReported()
    {
        ScopedDataRoot scoped;
        const QString path = scoped.path(QStringLiteral("broken.json"));

        // 写入半截 JSON（模拟断电时写了一半 —— 正常原子写不会产生，
        // 但用户手改文件、或旧版本非原子写会）
        {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("{ \"schemaVersion\": 1, \"nodes\": [ {");
            f.close();
        }

        auto loaded = JsonStore::load(path);
        QVERIFY2(!loaded.has_value(), "坏 JSON 必须返回错误，不能静默当成空数据");

        // 原文件必须已被改名（不是删除），用户还能去救
        QVERIFY2(!QFileInfo::exists(path), "损坏的原文件应已被改名");
        const QStringList corrupts =
            entries(scoped.path(QStringLiteral(".")), QStringLiteral("broken.json.corrupt-*"));
        QCOMPARE(corrupts.size(), 1);
    }

    // ②-5 损坏后**按空数据继续**：readObject 返回错误，但调用方新增写盘能正常进行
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

        // 读失败（已改名留证）
        QVERIFY(!JsonStore::readObject(path).has_value());

        // 之后照常写入新数据，必须成功且可读回 —— 这就是"按空数据继续"
        QJsonObject fresh;
        fresh.insert(QStringLiteral("schemaVersion"), 1);
        QVERIFY(JsonStore::save(path, QJsonDocument(fresh)).has_value());

        auto reloaded = JsonStore::readObject(path);
        QVERIFY(reloaded.has_value());
        QCOMPARE(*reloaded, fresh);
    }

    // ②-6 文件不存在不是错误（首启的正常路径）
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

        // 且不该产生 .corrupt 文件（不存在的文件不是"损坏"）
        QVERIFY(entries(scoped.path(QStringLiteral(".")),
                        QStringLiteral("never-existed.json.corrupt-*"))
                    .isEmpty());
    }

    // ②-7 空文件算损坏（0 字节通常意味着写了一半，静默当空数据会丢用户数据）
    void emptyFileIsTreatedAsCorrupt()
    {
        ScopedDataRoot scoped;
        const QString path = scoped.path(QStringLiteral("empty.json"));

        {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.close();  // 什么都不写
        }
        QCOMPARE(QFileInfo(path).size(), Q_INT64_C(0));

        QVERIFY2(!JsonStore::load(path).has_value(), "0 字节文件必须判为损坏");
        QCOMPARE(entries(scoped.path(QStringLiteral(".")),
                         QStringLiteral("empty.json.corrupt-*"))
                     .size(),
                 1);
    }

    // ②-8 backup() 生成 .bak，且备份也是 0600（备份里同样是凭据）
    void backupCreatesOwnerOnlyCopy()
    {
        ScopedDataRoot scoped;
        const QString path = scoped.path(QStringLiteral("withbackup.json"));

        QJsonObject obj;
        obj.insert(QStringLiteral("password"), QStringLiteral("hunter2"));
        QVERIFY(JsonStore::save(path, QJsonDocument(obj)).has_value());

        JsonStore::backup(path);

        const QString bak = path + QStringLiteral(".bak");
        QVERIFY2(QFileInfo::exists(bak), "backup() 必须生成 .bak");

        // 内容一致
        auto original = JsonStore::readObject(path);
        auto copied = JsonStore::readObject(bak);
        QVERIFY(original.has_value() && copied.has_value());
        QCOMPARE(*original, *copied);

        // 权限一致（0600）
        const QFile::Permissions perms = QFileInfo(bak).permissions();
        QVERIFY2(!perms.testFlag(QFile::ReadOther), "备份不得对其它用户可读");
    }

    // ②-9 数组读写（profiles.json 的 nodes 走这里）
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

    // ②-10 顶层类型不符要报错（防止写坏了格式还得不到信号）
    void wrongRootTypeIsReported()
    {
        ScopedDataRoot scoped;
        const QString path = scoped.path(QStringLiteral("wrongroot.json"));

        QJsonArray arr;
        arr.append(1);
        QVERIFY(JsonStore::writeArray(path, arr).has_value());

        // 用 readObject 去读一个数组 → 必须失败
        QVERIFY2(!JsonStore::readObject(path).has_value(),
                 "顶层是数组时 readObject 必须报错，不能悄悄返回空对象");
    }
};

XRAYA_REGISTER_TEST(PathsTest)
XRAYA_REGISTER_TEST(JsonStoreTest)

#include "test_json_store.moc"
