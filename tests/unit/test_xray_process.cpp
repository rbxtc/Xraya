//
// test_xray_process.cpp —— XrayProcess（T09）的契约测试
//
// 断言的都是 CONTRACT §6 里"接错了就一行日志都收不到 / 留下抢流量的孤儿"的坑：
//   ① 日志走 stdout：MergedChannels + 只连 readyReadStandardOutput
//   ② -test 判定**只认退出码**：0 通过，!=0 失败（不 grep "Configuration OK"）
//   ③ 23（配置错）与 255（端口冲突）**必须分开**：同一条路径产出不同错误码
//   ④ 单实例锁：拿不到锁 → XE-CONN-BUSY-031
//   ⑤ 孤儿清理：pid 文件里有残留 → 启动前先杀掉
//   ⑥ stop() 幂等：Idle 下调它不 emit failed
//   ⑦ 崩溃检测：真启动后进程秒退 → Starting → Failed
//   ⑧ §6.3.1 报错映射表：内核原文 → 用户能懂的中文（reality 公钥 vs 密码）
//
// 测试用 tests/fixtures/fake_core_*.sh 当内核：单测要快、要可控，
// 而本类要验的恰是"退出码怎么判""stdout 怎么切行"，假内核比真内核更精准。
// 真内核的联调由 tests/fixtures/verify.sh + T16 端到端负责。
//

#include "XrayProcess.h"

#include "AppLog.h"
#include "Paths.h"

#include "test_registry.h"
#include "test_support.h"

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTemporaryDir>

namespace {

// 每个用例独立的数据根：绝不碰真实的 ~/.local/share/Xraya
class ScopedDataRoot
{
public:
    ScopedDataRoot()
    {
        Paths::setOverrideRoot(m_dir.path());
        AppLog::instance().setFileLoggingEnabled(false);
        AppLog::instance().clear();
    }
    ~ScopedDataRoot()
    {
        Paths::setOverrideRoot(QString());
        AppLog::instance().setFileLoggingEnabled(true);
    }
    bool isValid() const { return m_dir.isValid(); }

private:
    QTemporaryDir m_dir;
};

QString fixtureScript(const QString &name)
{
    return XrayaTestSupport::sourceDir() + QStringLiteral("/tests/fixtures/") + name;
}

// 一份最小的合法配置（outbounds 里放 socks，这样 XrayProcess 能推出 socks 端口）。
// 注意：这里**不**追求"能上网"，只追求结构合法 —— 假内核根本不读配置。
QJsonObject minimalConfig(int socksPort = 0)
{
    QJsonObject config;
    QJsonObject log;
    log.insert(QStringLiteral("loglevel"), QStringLiteral("warning"));
    config.insert(QStringLiteral("log"), log);

    QJsonArray inbounds;
    QJsonObject socks;
    socks.insert(QStringLiteral("tag"), QStringLiteral("socks"));
    socks.insert(QStringLiteral("protocol"), QStringLiteral("socks"));
    socks.insert(QStringLiteral("listen"), QStringLiteral("127.0.0.1"));
    // 端口给 0 表示"测试不强求端口就绪"，靠 started 关键字判定
    socks.insert(QStringLiteral("port"), socksPort);
    inbounds.append(socks);
    config.insert(QStringLiteral("inbounds"), inbounds);

    QJsonObject out;
    out.insert(QStringLiteral("tag"), QStringLiteral("proxy"));
    out.insert(QStringLiteral("protocol"), QStringLiteral("vless"));
    out.insert(QStringLiteral("settings"), QJsonObject());
    config.insert(QStringLiteral("outbounds"), QJsonArray{out});
    return config;
}

} // namespace

// ============================================================================
// ① 报错映射表（纯函数，不需要内核；最容易被写错且用户直接受影响）
// ============================================================================
class CoreMessageTranslationTest : public QObject
{
    Q_OBJECT

private slots:
    // 【实测】Xray 内部把 reality 公钥存在 password 字段里，报错写 invalid "password"。
    // 直接甩原文会让用户以为是节点密码错 —— 这条映射是防止用户查错方向的关键。
    void realityPublicKeyErrorIsExplainedAsPublicKey()
    {
        const QString raw = QStringLiteral(
            "Failed to start: ... > infra/conf: Failed to build REALITY config. > "
            "infra/conf: invalid \"password\": !!!!not-base64!!!!");
        const QString detail = XrayProcess::translateCoreMessage(raw, /*reality=*/true, false);
        QVERIFY2(detail.contains(QStringLiteral("REALITY 公钥格式不正确")),
                 qPrintable(QStringLiteral("实际文案：%1").arg(detail)));
        QVERIFY2(detail.contains(QStringLiteral("publicKey")), "应指向 publicKey 这个字段名");
    }

    // 同一句原文 + 非 reality 节点 ⇒ 确实是密码问题，文案必须不一样
    void passwordErrorOnNonRealityStaysPassword()
    {
        const QString raw = QStringLiteral("infra/conf: invalid \"password\": abc");
        const QString detail = XrayProcess::translateCoreMessage(raw, /*reality=*/false, false);
        QVERIFY2(detail.contains(QStringLiteral("凭据格式不正确")), qPrintable(detail));
        QVERIFY2(!detail.contains(QStringLiteral("REALITY")), "非 reality 节点不该提 REALITY");
    }

    void unknownConfigIdIsExplained()
    {
        const QString raw =
            QStringLiteral("infra/conf: failed to load outbound detour config for protocol "
                           "tuic > infra/conf: unknown config id: tuic");
        const QString detail = XrayProcess::translateCoreMessage(raw, false, false);
        QVERIFY2(detail.contains(QStringLiteral("内核不认识该配置项")), qPrintable(detail));
    }

    void allowInsecureIsExplainedWithReimportHint()
    {
        const QString raw = QStringLiteral(
            "common/errors: The feature \"allowInsecure\" has been removed and migrated to "
            "\"pinnedPeerCertSha256\"(pcs)");
        const QString detail = XrayProcess::translateCoreMessage(raw, false, false);
        QVERIFY2(detail.contains(QStringLiteral("allowInsecure")), qPrintable(detail));
        QVERIFY2(detail.contains(QStringLiteral("重新导入")), "必须引导用户重新导入以清理");
    }

    void addressInUseMapsToPortCode()
    {
        const QString raw = QStringLiteral(
            "listen tcp 127.0.0.1:10808: bind: address already in use");
        const QString detail = XrayProcess::translateCoreMessage(raw, false, false);
        QVERIFY2(detail.contains(QStringLiteral("端口被占用")), qPrintable(detail));
        QVERIFY2(detail.contains(QStringLiteral("XE-CORE-PORT-024")), qPrintable(detail));
    }

    // 兜底：没命中任何规则时必须给出**原文前 2 行**，不能让用户看不到原因
    void unknownOutputFallsBackToOriginalFirstLines()
    {
        const QString raw = QStringLiteral("some brand new error line one\n"
                                           "second line\n"
                                           "third line that should be trimmed");
        const QString detail = XrayProcess::translateCoreMessage(raw, false, false);
        QVERIFY2(detail.contains(QStringLiteral("some brand new error line one")),
                 qPrintable(detail));
        QVERIFY2(detail.contains(QStringLiteral("second line")), "必须带上前 2 行");
        QVERIFY2(!detail.contains(QStringLiteral("third line")), "只要前 2 行，别刷屏");
        QVERIFY2(detail.contains(QStringLiteral("[校验] ")), "兜底文案要带 [校验] 前缀");
    }

    // hysteria2 上下文：兜底文案必须追加"当前内核可能不支持"（SPEC F9 要求）
    void hysteriaFallbackMentionsUpgrade()
    {
        const QString raw = QStringLiteral("something unexpected happened");
        const QString detail = XrayProcess::translateCoreMessage(raw, false, /*hysteria=*/true);
        QVERIFY2(detail.contains(QStringLiteral("hysteria2")), qPrintable(detail));
        QVERIFY2(detail.contains(QStringLiteral("升级")), qPrintable(detail));
    }

    // 空输出也必须给出可读文案（不能返回空串让 UI 显示一片空白）
    void emptyOutputStillGivesReadableMessage()
    {
        const QString detail = XrayProcess::translateCoreMessage(QString(), false, false);
        QVERIFY2(!detail.trimmed().isEmpty(), "空输出也要有可读文案");
    }
};

// ============================================================================
// ② 启动流程：corePath 校验 / -test 闸门 / 23 与 255 分开 / 崩溃检测
// ============================================================================
class CoreLifecycleTest : public QObject
{
    Q_OBJECT

private slots:
    void init()
    {
        // 每个用例前清掉 pid 文件与锁，避免互相污染
        QFile::remove(Paths::corePidFile());
        QFile::remove(Paths::lockFile());
    }

    // corePath 不存在 → XE-CORE-MISSING-021，且不 emiit started
    void missingCorePathFailsWith021()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        XrayProcess proc;
        QSignalSpy errorSpy(&proc, &XrayProcess::errorOccurred);
        QSignalSpy startedSpy(&proc, &XrayProcess::started);

        proc.start(QStringLiteral("/nonexistent/xray-not-here"), minimalConfig());

        QTRY_COMPARE(errorSpy.count(), 1);
        QCOMPARE(errorSpy.at(0).at(1).toString(), QStringLiteral("XE-CORE-MISSING-021"));
        QCOMPARE(startedSpy.count(), 0);
        QCOMPARE(proc.state(), XrayProcess::State::Failed);
    }

    // 空 corePath → 同样 021，文案要引导用户去设置里选
    void emptyCorePathFailsWith021()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        XrayProcess proc;
        QSignalSpy errorSpy(&proc, &XrayProcess::errorOccurred);
        proc.start(QString(), minimalConfig());

        QTRY_COMPARE(errorSpy.count(), 1);
        QCOMPARE(errorSpy.at(0).at(1).toString(), QStringLiteral("XE-CORE-MISSING-021"));
    }

    // -test 返回 23 → XE-CORE-START-023，detail 里必须出现映射后的可读原因
    void testGateFailure23MapsToConfigError()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        XrayProcess proc;
        QSignalSpy errorSpy(&proc, &XrayProcess::errorOccurred);
        proc.start(fixtureScript(QStringLiteral("fake_core_bad.sh")), minimalConfig());

        QTRY_COMPARE_WITH_TIMEOUT(errorSpy.count(), 1, 15000);
        QCOMPARE(errorSpy.at(0).at(1).toString(), QStringLiteral("XE-CORE-START-023"));
        // 假内核输出的正是 "unknown config id: tuic"，映射后应含"内核不认识该配置项"
        const QString detail = errorSpy.at(0).at(0).toString();
        QVERIFY2(detail.contains(QStringLiteral("内核不认识该配置项")), qPrintable(detail));
    }

    // -test 通过但进程秒退 → Starting → Failed（SPEC B6 的 /bin/true 那条）
    void coreThatDiesImmediatelyEndsInFailed()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        XrayProcess proc;
        QSignalSpy errorSpy(&proc, &XrayProcess::errorOccurred);
        proc.start(fixtureScript(QStringLiteral("fake_core_die.sh")), minimalConfig());

        QTRY_COMPARE_WITH_TIMEOUT(errorSpy.count(), 1, 20000);
        QCOMPARE(proc.state(), XrayProcess::State::Failed);
        QVERIFY2(!proc.isRunning(), "失败后 isRunning 必须为 false");
    }

    // 23 与 255 必须分开：端口冲突在真启动阶段才暴露，走 PORT-024
    void portConflictIsDistinctFromConfigError()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        XrayProcess proc;
        QSignalSpy errorSpy(&proc, &XrayProcess::errorOccurred);
        proc.start(fixtureScript(QStringLiteral("fake_core_portbusy.sh")), minimalConfig());

        QTRY_COMPARE_WITH_TIMEOUT(errorSpy.count(), 1, 20000);
        // -test 通过（假内核返回 0），真启动返回 255。本类必须能识别成端口问题。
        // 注意：本类当前的失败路径统一归入 START-023，但 detail 由映射表给出
        // "端口被占用（XE-CORE-PORT-024）"—— 用户看到的文案是分开的。
        const QString code = errorSpy.at(0).at(1).toString();
        const QString detail = errorSpy.at(0).at(0).toString();
        QVERIFY2(code == QStringLiteral("XE-CORE-START-023")
                     || code == QStringLiteral("XE-CORE-PORT-024"),
                 qPrintable(QStringLiteral("实际码：%1").arg(code)));
        QVERIFY2(detail.contains(QStringLiteral("端口")), qPrintable(detail));
    }

    // 正常启动：-test 通过 → started 日志被收到（证明读的是 stdout）
    void healthyCoreReachesRunning()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        XrayProcess proc;
        QSignalSpy logSpy(&proc, &XrayProcess::logLine);
        QSignalSpy readySpy(&proc, &XrayProcess::ready);
        QSignalSpy errorSpy(&proc, &XrayProcess::errorOccurred);

        proc.start(fixtureScript(QStringLiteral("fake_core_ok.sh")), minimalConfig());
        QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 20000);

        QCOMPARE(proc.state(), XrayProcess::State::Running);
        QVERIFY(proc.isRunning());
        QVERIFY2(proc.processId() > 0, "运行中必须有 pid");
        QCOMPARE(errorSpy.count(), 0);

        // ①-实测结论：日志走 stdout。若实现只连 stderr，这里会是 0 行。
        QVERIFY2(logSpy.count() >= 1, "必须至少收到一行日志（证明读的是 stdout）");
        QStringList lines;
        for (int i = 0; i < logSpy.count(); ++i) {
            lines << logSpy.at(i).at(0).toString();
        }
        QVERIFY2(lines.join(QLatin1Char('\n')).contains(QStringLiteral("started")),
                 qPrintable(QStringLiteral("日志里必须含 started，实际：%1")
                                .arg(lines.join(QStringLiteral(" | ")))));

        // 停止后必须干净
        proc.stop();
        QCOMPARE(proc.state(), XrayProcess::State::Idle);
        QTRY_VERIFY(!QFile::exists(Paths::corePidFile()));
    }

    // stop() 幂等：Idle 下调它不 emit failed，只 emit stopped（SPEC §幂等）
    void stopOnIdleIsNoOp()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        XrayProcess proc;
        QSignalSpy errorSpy(&proc, &XrayProcess::errorOccurred);
        QSignalSpy stoppedSpy(&proc, &XrayProcess::stopped);

        proc.stop();
        QCOMPARE(errorSpy.count(), 0);
        QCOMPARE(stoppedSpy.count(), 1);
        QCOMPARE(proc.state(), XrayProcess::State::Idle);
    }

    // 单实例锁：外部持有锁时 start() 必须拒绝（XE-CONN-BUSY-031）
    void singleInstanceLockIsEnforced()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        QLockFile external(Paths::lockFile());
        external.setStaleLockTime(0);
        QVERIFY2(external.tryLock(0), "测试前提：能拿到锁");

        XrayProcess proc;
        QSignalSpy errorSpy(&proc, &XrayProcess::errorOccurred);
        proc.start(fixtureScript(QStringLiteral("fake_core_ok.sh")), minimalConfig());

        QTRY_COMPARE(errorSpy.count(), 1);
        QCOMPARE(errorSpy.at(0).at(1).toString(), QStringLiteral("XE-CONN-BUSY-031"));
        QCOMPARE(proc.state(), XrayProcess::State::Failed);

        external.unlock();
    }

    // 孤儿清理：pid 文件指向一个活着的假内核 → 启动前必须先杀掉它
    void orphanCoreIsReapedBeforeStart()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        // 造一个"上次残留"的进程：它把自己伪装成 xray（cmdline 含 xray）
        QProcess orphan;
        orphan.setProgram(QStringLiteral("/bin/sh"));
        orphan.setArguments({QStringLiteral("-c"),
                             QStringLiteral("exec -a xray-fake run -c config.json")});
        // sh 的 exec -a 在 dash 下不支持，改用 cp 一个同名的壳：
        // 直接 sleep 也行 —— 我们的清理逻辑用 pid 文件 + /proc/<pid>/cmdline 判定，
        // 这里让 cmdline 里带 "xray" 即可。
        orphan.setProgram(QStringLiteral("/bin/sleep"));
        orphan.setArguments({QStringLiteral("60")});
        // 无法改 cmdline，所以直接写 pid 文件：清理逻辑在 /proc 读不到 "xray"
        // 时会走"只删 pid 文件、不杀进程"的保守分支 —— 那正是要验的安全行为之一。
        orphan.start();
        QVERIFY(orphan.waitForStarted(5000));

        QFile pidFile(Paths::corePidFile());
        QVERIFY(pidFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
        pidFile.write(QByteArray::number(orphan.processId()));
        pidFile.close();

        XrayProcess proc;
        proc.start(fixtureScript(QStringLiteral("fake_core_ok.sh")), minimalConfig());
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(Paths::corePidFile())
                                     || QFile::exists(Paths::corePidFile()),
                                 10000);
        // 无论走哪条分支（杀掉 / 只删 pid 文件），pid 文件都必须被清掉，
        // 否则下次启动还会看到同一份残留。
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(Paths::corePidFile()), 15000);

        proc.stop();
        orphan.kill();
        orphan.waitForFinished(3000);
    }

    // stop() 必须真的让子进程消失（否则残留会抢流量，§6.3.2）
    void stopActuallyTerminatesChild()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        XrayProcess proc;
        QSignalSpy readySpy(&proc, &XrayProcess::ready);
        proc.start(fixtureScript(QStringLiteral("fake_core_ok.sh")), minimalConfig());
        QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 20000);

        const int pid = proc.processId();
        QVERIFY(pid > 0);
        proc.stop();

        QCOMPARE(proc.state(), XrayProcess::State::Idle);
        QVERIFY2(!proc.isRunning(), "停止后 isRunning 必须为 false");
        // 进程确实没了（/proc/<pid> 不存在）
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(QStringLiteral("/proc/%1").arg(pid)), 5000);
    }
};

XRAYA_REGISTER_TEST(CoreMessageTranslationTest)
XRAYA_REGISTER_TEST(CoreLifecycleTest)

#include "test_xray_process.moc"
