//
// test_core_locator.cpp —— CoreLocator（Xray 核心自动定位）的契约测试
//
// 为什么要有它：内核路径原先在三处各自回落 "/usr/bin/xray"，这正是
// "实际连的"与"设置页显示的"容易分裂的根源。本文件钉住三件事：
//   ① 候选顺序严格是 explicit → legacy → appDir/bin → appDir → 系统路径；
//   ② 不可执行文件绝不算命中（否则错误会推迟到内核启动阶段才暴露）；
//   ③ 候选列表去空、去重，且不扫描 PATH。
//
// 全部用例只操作 QTemporaryDir 里的假文件，不依赖开发机是否装了 xray。
// 唯一的环境差异是：本机若存在 /usr/bin/xray，"全部候选缺失"的用例
// 会命中系统路径 —— 那是**正确的**定位结果，因此按分支断言（见
// allMissingYieldsNoPath）。
//

#include "CoreLocator.h"

#include "test_registry.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest>

namespace {

// 在 path 写一个假 xray 文件；executable 控制是否加执行位。
// 显式设置权限而不是依赖 umask，保证"可执行 / 不可执行"两种状态确定。
bool makeFakeCore(const QString &path, bool executable)
{
    QDir().mkpath(QFileInfo(path).absolutePath());

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    file.write("#!/bin/sh\nexit 0\n");
    file.close();

    QFileDevice::Permissions perms = QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                   | QFileDevice::ReadGroup | QFileDevice::ReadOther;
    if (executable) {
        perms |= QFileDevice::ExeOwner | QFileDevice::ExeGroup | QFileDevice::ExeOther;
    }
    return QFile::setPermissions(path, perms);
}

} // namespace

// 注意：带 Q_OBJECT 的测试类不能放进匿名命名空间（会造成 moc 符号不匹配），
// 与仓库里其它单测保持一致。
class CoreLocatorTest : public QObject
{
    Q_OBJECT

private slots:
    void defaultExecutableNameMatchesPlatform();
    void candidateOrderIsStrict();
    void locateFollowsCandidatePriority();
    void nonExecutableFileIsSkipped();
    void candidatesAreDeduplicated();
    void windowsExecutableNameProducesMatchingPaths();
    void allMissingYieldsNoPath();
};

void CoreLocatorTest::defaultExecutableNameMatchesPlatform()
{
#ifdef Q_OS_WIN
    QCOMPARE(CoreLocator::defaultExecutableName(), QStringLiteral("xray.exe"));
#else
    QCOMPARE(CoreLocator::defaultExecutableName(), QStringLiteral("xray"));
#endif
}

void CoreLocatorTest::candidateOrderIsStrict()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString appDir = tmp.path();

    const QString explicitPath = QDir(appDir).filePath(QStringLiteral("explicit-xray"));
    const QString legacyPath = QDir(appDir).filePath(QStringLiteral("legacy-xray"));

    const QStringList candidates =
        CoreLocator::candidatePaths(explicitPath, legacyPath, appDir, QStringLiteral("xray"));

    // 前四档的顺序是契约的一部分：改顺序等于改变用户"显式选择"的优先级。
    QVERIFY(candidates.size() >= 4);
    QCOMPARE(candidates.at(0), explicitPath);
    QCOMPARE(candidates.at(1), legacyPath);
    QCOMPARE(candidates.at(2), QDir(appDir).filePath(QStringLiteral("bin/xray")));
    QCOMPARE(candidates.at(3), QDir(appDir).filePath(QStringLiteral("xray")));

#ifndef Q_OS_WIN
    // Unix 传统位置永远是最后一档。
    QCOMPARE(candidates.last(), QStringLiteral("/usr/bin/xray"));
#endif
}

void CoreLocatorTest::locateFollowsCandidatePriority()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString appDir = tmp.path();

    const QString explicitPath = QDir(appDir).filePath(QStringLiteral("explicit-xray"));
    const QString legacyPath = QDir(appDir).filePath(QStringLiteral("legacy-xray"));
    const QString binPath = QDir(appDir).filePath(QStringLiteral("bin/xray"));
    const QString dirPath = QDir(appDir).filePath(QStringLiteral("xray"));

    QVERIFY(makeFakeCore(explicitPath, true));
    QVERIFY(makeFakeCore(legacyPath, true));
    QVERIFY(makeFakeCore(binPath, true));
    QVERIFY(makeFakeCore(dirPath, true));

    // 四档都在时，explicit（Settings）必须赢。
    CoreLocator::Result result = CoreLocator::locate(explicitPath, legacyPath, appDir,
                                                     QStringLiteral("xray"));
    QVERIFY(result.found);
    QCOMPARE(result.path, explicitPath);
    QCOMPARE(result.source, QStringLiteral("settings"));

    // 去掉 explicit → legacy 接棒。
    QVERIFY(QFile::remove(explicitPath));
    result = CoreLocator::locate(explicitPath, legacyPath, appDir, QStringLiteral("xray"));
    QCOMPARE(result.path, legacyPath);
    QCOMPARE(result.source, QStringLiteral("qsettings"));

    // 再去掉 legacy → appDir/bin。
    QVERIFY(QFile::remove(legacyPath));
    result = CoreLocator::locate(explicitPath, legacyPath, appDir, QStringLiteral("xray"));
    QCOMPARE(result.path, binPath);
    QCOMPARE(result.source, QStringLiteral("app-bin"));

    // 再去掉 bin → appDir 根目录。
    QVERIFY(QFile::remove(binPath));
    result = CoreLocator::locate(explicitPath, legacyPath, appDir, QStringLiteral("xray"));
    QCOMPARE(result.path, dirPath);
    QCOMPARE(result.source, QStringLiteral("app-dir"));
}

void CoreLocatorTest::nonExecutableFileIsSkipped()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString appDir = tmp.path();

    const QString explicitPath = QDir(appDir).filePath(QStringLiteral("explicit-xray"));
    const QString binPath = QDir(appDir).filePath(QStringLiteral("bin/xray"));

    // explicit 存在但没有执行位：不能把它当作可用内核。
    QVERIFY(makeFakeCore(explicitPath, false));
    QVERIFY(makeFakeCore(binPath, true));

    const CoreLocator::Result result =
        CoreLocator::locate(explicitPath, QString(), appDir, QStringLiteral("xray"));

    QVERIFY(result.found);
    QCOMPARE(result.path, binPath);
    QCOMPARE(result.source, QStringLiteral("app-bin"));
    // 不可执行的那条仍然出现在候选里（用户能看出程序确实尝试过它）。
    QVERIFY(result.candidates.contains(explicitPath));
}

void CoreLocatorTest::candidatesAreDeduplicated()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString appDir = tmp.path();

    // explicit 与 legacy 指向同一路径，且正好等于应用目录里的 xray。
    const QString shared = QDir(appDir).filePath(QStringLiteral("xray"));
    const QStringList candidates =
        CoreLocator::candidatePaths(shared, shared, appDir, QStringLiteral("xray"));

    QCOMPARE(candidates.count(shared), 1);

    QSet<QString> unique;
    for (const QString &path : candidates)
        unique.insert(path);
    QCOMPARE(unique.size(), candidates.size());

    // 空串 / 纯空白不进入候选列表。
    const QStringList withBlanks =
        CoreLocator::candidatePaths(QString(), QStringLiteral("   "), appDir,
                                    QStringLiteral("xray"));
    QVERIFY(!withBlanks.contains(QString()));
    QVERIFY(!withBlanks.contains(QStringLiteral("   ")));
    QCOMPARE(withBlanks.at(0), QDir(appDir).filePath(QStringLiteral("bin/xray")));
}

void CoreLocatorTest::windowsExecutableNameProducesMatchingPaths()
{
    // 不需要真的在 Windows 上运行：只验证 exeName 参数被原样用于拼路径，
    // 不会硬编码成 "xray" 而漏掉扩展名。
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString appDir = tmp.path();

    const QStringList candidates = CoreLocator::candidatePaths(
        QStringLiteral("C:/tools/xray.exe"), QString(), appDir, QStringLiteral("xray.exe"));

    QVERIFY(candidates.contains(QDir(appDir).filePath(QStringLiteral("bin/xray.exe"))));
    QVERIFY(candidates.contains(QDir(appDir).filePath(QStringLiteral("xray.exe"))));
    // 不能混入无扩展名的版本。
    QVERIFY(!candidates.contains(QDir(appDir).filePath(QStringLiteral("bin/xray"))));
    QVERIFY(!candidates.contains(QDir(appDir).filePath(QStringLiteral("xray"))));
}

void CoreLocatorTest::allMissingYieldsNoPath()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString appDir = tmp.path();

    const CoreLocator::Result result = CoreLocator::locate(QString(), QString(), appDir);

    // 无论环境如何，候选列表都必须非空 —— 空列表意味着"没尝试就宣布失败"。
    QVERIFY(!result.candidates.isEmpty());
    QVERIFY(result.candidates.contains(QDir(appDir).filePath(QStringLiteral("bin/xray"))));
    QVERIFY(result.candidates.contains(QDir(appDir).filePath(QStringLiteral("xray"))));

    if (QFileInfo::exists(QStringLiteral("/usr/bin/xray"))) {
        // 开发机上装了系统内核：这不是"全部缺失"，定位应恰好收敛到系统路径。
        QVERIFY(result.found);
        QCOMPARE(result.path, QStringLiteral("/usr/bin/xray"));
        QCOMPARE(result.source, QStringLiteral("system"));
    } else {
        QVERIFY(!result.found);
        QVERIFY(result.path.isEmpty());
        QVERIFY(result.source.isEmpty());
    }
}

XRAYA_REGISTER_TEST(CoreLocatorTest)

#include "test_core_locator.moc"
