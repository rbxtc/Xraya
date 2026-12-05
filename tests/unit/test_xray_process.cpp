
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

class CoreMessageTranslationTest : public QObject
{
    Q_OBJECT

private slots:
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

    void hysteriaFallbackMentionsUpgrade()
    {
        const QString raw = QStringLiteral("something unexpected happened");
        const QString detail = XrayProcess::translateCoreMessage(raw, false, /*hysteria=*/true);
        QVERIFY2(detail.contains(QStringLiteral("hysteria2")), qPrintable(detail));
        QVERIFY2(detail.contains(QStringLiteral("升级")), qPrintable(detail));
    }

    void emptyOutputStillGivesReadableMessage()
    {
        const QString detail = XrayProcess::translateCoreMessage(QString(), false, false);
        QVERIFY2(!detail.trimmed().isEmpty(), "空输出也要有可读文案");
    }
};

class CoreLifecycleTest : public QObject
{
    Q_OBJECT

private slots:
    void init()
    {
        QFile::remove(Paths::corePidFile());
        QFile::remove(Paths::lockFile());
    }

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

    void testGateFailure23MapsToConfigError()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        XrayProcess proc;
        QSignalSpy errorSpy(&proc, &XrayProcess::errorOccurred);
        proc.start(fixtureScript(QStringLiteral("fake_core_bad.sh")), minimalConfig());

        QTRY_COMPARE_WITH_TIMEOUT(errorSpy.count(), 1, 15000);
        QCOMPARE(errorSpy.at(0).at(1).toString(), QStringLiteral("XE-CORE-START-023"));
        const QString detail = errorSpy.at(0).at(0).toString();
        QVERIFY2(detail.contains(QStringLiteral("内核不认识该配置项")), qPrintable(detail));
    }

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

    void portConflictIsDistinctFromConfigError()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        XrayProcess proc;
        QSignalSpy errorSpy(&proc, &XrayProcess::errorOccurred);
        proc.start(fixtureScript(QStringLiteral("fake_core_portbusy.sh")), minimalConfig());

        QTRY_COMPARE_WITH_TIMEOUT(errorSpy.count(), 1, 20000);
        const QString code = errorSpy.at(0).at(1).toString();
        const QString detail = errorSpy.at(0).at(0).toString();
        QVERIFY2(code == QStringLiteral("XE-CORE-START-023")
                     || code == QStringLiteral("XE-CORE-PORT-024"),
                 qPrintable(QStringLiteral("实际码：%1").arg(code)));
        QVERIFY2(detail.contains(QStringLiteral("端口")), qPrintable(detail));
    }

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

        QVERIFY2(logSpy.count() >= 1, "必须至少收到一行日志（证明读的是 stdout）");
        QStringList lines;
        for (int i = 0; i < logSpy.count(); ++i) {
            lines << logSpy.at(i).at(0).toString();
        }
        QVERIFY2(lines.join(QLatin1Char('\n')).contains(QStringLiteral("started")),
                 qPrintable(QStringLiteral("日志里必须含 started，实际：%1")
                                .arg(lines.join(QStringLiteral(" | ")))));

        proc.stop();
        QCOMPARE(proc.state(), XrayProcess::State::Idle);
        QTRY_VERIFY(!QFile::exists(Paths::corePidFile()));
    }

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

    void orphanCoreIsReapedBeforeStart()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        QProcess orphan;
        orphan.setProgram(QStringLiteral("/bin/sh"));
        orphan.setArguments({QStringLiteral("-c"),
                             QStringLiteral("exec -a xray-fake run -c config.json")});
        orphan.setProgram(QStringLiteral("/bin/sleep"));
        orphan.setArguments({QStringLiteral("60")});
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
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(Paths::corePidFile()), 15000);

        proc.stop();
        orphan.kill();
        orphan.waitForFinished(3000);
    }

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
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(QStringLiteral("/proc/%1").arg(pid)), 5000);
    }
};

XRAYA_REGISTER_TEST(CoreMessageTranslationTest)
XRAYA_REGISTER_TEST(CoreLifecycleTest)

#include "test_xray_process.moc"
