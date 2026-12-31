
#include "XrayProcess.h"

#include "AppLog.h"
#include "Paths.h"

#include "test_registry.h"
#include "test_support.h"

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QLockFile>
#include <QProcess>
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

class ScopedEnvironmentVariable
{
public:
    ScopedEnvironmentVariable(const char *name, const QByteArray &value)
        : m_name(QByteArray(name))
        , m_hadValue(qEnvironmentVariableIsSet(name))
        , m_oldValue(qgetenv(name))
    {
        qputenv(name, value);
    }

    ~ScopedEnvironmentVariable()
    {
        if (m_hadValue) {
            qputenv(m_name.constData(), m_oldValue);
        } else {
            qunsetenv(m_name.constData());
        }
    }

private:
    QByteArray m_name;
    bool m_hadValue = false;
    QByteArray m_oldValue;
};

QString fixtureScript(const QString &name)
{
    return XrayaTestSupport::sourceDir() + QStringLiteral("/tests/fixtures/") + name;
}

QJsonObject minimalConfig(int socksPort = 28008, int httpPort = 28009)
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
    QJsonObject socksSettings;
    socksSettings.insert(QStringLiteral("udp"), true);
    socks.insert(QStringLiteral("settings"), socksSettings);
    inbounds.append(socks);

    QJsonObject http;
    http.insert(QStringLiteral("tag"), QStringLiteral("http"));
    http.insert(QStringLiteral("protocol"), QStringLiteral("http"));
    http.insert(QStringLiteral("listen"), QStringLiteral("127.0.0.1"));
    http.insert(QStringLiteral("port"), httpPort);
    inbounds.append(http);
    config.insert(QStringLiteral("inbounds"), inbounds);

    QJsonObject outbound;
    outbound.insert(QStringLiteral("tag"), QStringLiteral("proxy"));
    outbound.insert(QStringLiteral("protocol"), QStringLiteral("vless"));
    outbound.insert(QStringLiteral("settings"), QJsonObject());
    config.insert(QStringLiteral("outbounds"), QJsonArray{outbound});
    return config;
}

bool hasLogLine(const QSignalSpy &spy, const QString &needle)
{
    for (int index = 0; index < spy.count(); ++index) {
        if (spy.at(index).at(0).toString().contains(needle)) {
            return true;
        }
    }
    return false;
}

QString joinedLogLines(const QSignalSpy &spy)
{
    QStringList lines;
    for (int index = 0; index < spy.count(); ++index) {
        lines << spy.at(index).at(0).toString();
    }
    return lines.join(QLatin1Char('\n'));
}

bool stateHistoryContains(const QSignalSpy &spy, XrayProcess::State state)
{
    for (int index = 0; index < spy.count(); ++index) {
        if (static_cast<XrayProcess::State>(spy.at(index).at(0).toInt()) == state) {
            return true;
        }
    }
    return false;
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
        QVERIFY2(detail.contains(QStringLiteral("REALITY 公钥格式不正确")), qPrintable(detail));
        QVERIFY2(detail.contains(QStringLiteral("publicKey")),
                 "The detail must name the publicKey field");
    }

    void passwordErrorOnNonRealityStaysPassword()
    {
        const QString raw = QStringLiteral("infra/conf: invalid \"password\": abc");
        const QString detail = XrayProcess::translateCoreMessage(raw, /*reality=*/false, false);
        QVERIFY2(detail.contains(QStringLiteral("凭据格式不正确")), qPrintable(detail));
        QVERIFY2(!detail.contains(QStringLiteral("REALITY")),
                 "Non-REALITY profiles must not mention REALITY");
    }

    void unknownConfigIdIsExplained()
    {
        const QString raw = QStringLiteral(
            "infra/conf: failed to load outbound detour config for protocol "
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
        QVERIFY2(detail.contains(QStringLiteral("重新导入")),
                 "The detail must guide the user to re-import the profile");
    }

    void addressInUseMapsToPortCode()
    {
        const QString raw = QStringLiteral(
            "listen tcp 127.0.0.1:10808: bind: address already in use");
        const QString detail = XrayProcess::translateCoreMessage(raw, false, false);
        QVERIFY2(detail.contains(QStringLiteral("端口被占用")), qPrintable(detail));
        QVERIFY2(detail.contains(QStringLiteral("XE-CORE-PORT-024")), qPrintable(detail));
    }

    void configFailureSkipsTheVersionBanner()
    {
        const QString raw = QStringLiteral("Xray 26.12.22\nA unified platform\n"
                                           "[Info] infra/conf/serial: Reading config: file\n"
                                           "Failed to start: invalid outbound setting");
        const auto detail = XrayProcess::translateCoreMessage(raw, false, false);
        QVERIFY(detail.contains(QStringLiteral("invalid outbound setting")));
        QVERIFY(!detail.contains(QStringLiteral("Xray 26")));
    }

    void unknownOutputFallsBackToOriginalFirstLines()
    {
        const QString raw = QStringLiteral("some brand new error line one\n"
                                           "second line\n"
                                           "third line that should be trimmed");
        const QString detail = XrayProcess::translateCoreMessage(raw, false, false);
        QVERIFY2(detail.contains(QStringLiteral("some brand new error line one")),
                 qPrintable(detail));
        QVERIFY2(detail.contains(QStringLiteral("second line")),
                 "The first two lines must be included");
        QVERIFY2(!detail.contains(QStringLiteral("third line")),
                 "Only the first two lines should be included");
        QVERIFY2(detail.contains(QStringLiteral("[test] ")),
                 "Test output must use the English [test] prefix");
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
        QVERIFY2(!detail.trimmed().isEmpty(),
                 "Even an empty core output must produce a readable message");
    }

    void coreContextDetectionScansPastDirectOutbound()
    {
        QJsonObject direct;
        direct.insert(QStringLiteral("tag"), QStringLiteral("direct"));
        direct.insert(QStringLiteral("protocol"), QStringLiteral("freedom"));

        QJsonObject stream;
        stream.insert(QStringLiteral("security"), QStringLiteral("reality"));
        QJsonObject proxy;
        proxy.insert(QStringLiteral("tag"), QStringLiteral("proxy"));
        proxy.insert(QStringLiteral("protocol"), QStringLiteral("vless"));
        proxy.insert(QStringLiteral("streamSettings"), stream);

        QJsonObject config;
        config.insert(QStringLiteral("outbounds"), QJsonArray{direct, proxy});
        bool reality = false;
        bool hysteria = false;
        XrayProcess::detectCoreContext(config, &reality, &hysteria);
        QVERIFY2(reality,
                 "Global-direct configs place freedom first; REALITY must still be detected");
        QVERIFY(!hysteria);

        QJsonObject hysteriaProxy;
        hysteriaProxy.insert(QStringLiteral("tag"), QStringLiteral("proxy"));
        hysteriaProxy.insert(QStringLiteral("protocol"), QStringLiteral("hysteria"));
        QJsonObject hysteriaConfig;
        hysteriaConfig.insert(QStringLiteral("outbounds"),
                              QJsonArray{direct, hysteriaProxy});
        reality = false;
        hysteria = false;
        XrayProcess::detectCoreContext(hysteriaConfig, &reality, &hysteria);
        QVERIFY(!reality);
        QVERIFY2(hysteria,
                 "Global-direct configs place freedom first; hysteria must still be detected");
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

    void geoAssetDirectoryFindsCoreDirectory()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());
        const QByteArray envName("XRAY_LOCATION_ASSET");
        ScopedEnvironmentVariable env(envName.constData(), QByteArray());

        QTemporaryDir coreDir;
        QVERIFY(coreDir.isValid());
        QFile geoip(coreDir.filePath(QStringLiteral("geoip.dat")));
        QVERIFY(geoip.open(QIODevice::WriteOnly));
        geoip.write("geoip");
        geoip.close();
        QFile geosite(coreDir.filePath(QStringLiteral("geosite.dat")));
        QVERIFY(geosite.open(QIODevice::WriteOnly));
        geosite.write("geosite");
        geosite.close();

        const QString found =
            XrayProcess::geoAssetDirectory(coreDir.filePath(QStringLiteral("xray")));
        QCOMPARE(found, QDir(coreDir.path()).absolutePath());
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
        QSignalSpy logSpy(&proc, &XrayProcess::logLine);
        proc.start(fixtureScript(QStringLiteral("fake_core_bad.sh")), minimalConfig());

        QTRY_COMPARE_WITH_TIMEOUT(errorSpy.count(), 1, 15000);
        QCOMPARE(errorSpy.at(0).at(1).toString(), QStringLiteral("XE-CORE-START-023"));
        const QString detail = errorSpy.at(0).at(0).toString();
        QVERIFY2(detail.contains(QStringLiteral("内核不认识该配置项")), qPrintable(detail));
        const QString logs = joinedLogLines(logSpy);
        QVERIFY2(logs.contains(QStringLiteral("XE-CORE-START-023")),
                 qPrintable(logs));
        QVERIFY2(logs.contains(QStringLiteral("Configuration test failed")),
                 qPrintable(logs));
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
        QVERIFY2(!proc.isRunning(), "isRunning must be false after failure");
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
                 qPrintable(QStringLiteral("Unexpected error code: %1").arg(code)));
        QVERIFY2(detail.contains(QStringLiteral("端口")), qPrintable(detail));
    }

    void healthyCoreReachesRunning()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        XrayProcess proc;
        QSignalSpy logSpy(&proc, &XrayProcess::logLine);
        QSignalSpy readySpy(&proc, &XrayProcess::ready);
        QSignalSpy startedSpy(&proc, &XrayProcess::started);
        QSignalSpy errorSpy(&proc, &XrayProcess::errorOccurred);

        proc.start(fixtureScript(QStringLiteral("fake_core_ok.sh")),
                   minimalConfig(28108, 28109));
        QCOMPARE(proc.state(), XrayProcess::State::Starting);
        QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 20000);

        QCOMPARE(proc.state(), XrayProcess::State::Running);
        QCOMPARE(startedSpy.count(), 1);
        QVERIFY(proc.isRunning());
        QVERIFY2(proc.processId() > 0, "A running core must have a pid");
        QCOMPARE(errorSpy.count(), 0);

        const QString logs = joinedLogLines(logSpy);
        QVERIFY2(logs.contains(QStringLiteral("started")), qPrintable(logs));

        proc.stop();
        QCOMPARE(proc.state(), XrayProcess::State::Idle);
        QTRY_VERIFY(!QFile::exists(Paths::corePidFile()));
    }

    void startedLineWithoutListeningNeverBecomesReady()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        XrayProcess proc;
        proc.setReadyTimeoutMsForTesting(700);
        QSignalSpy logSpy(&proc, &XrayProcess::logLine);
        QSignalSpy readySpy(&proc, &XrayProcess::ready);
        QSignalSpy startedSpy(&proc, &XrayProcess::started);
        QSignalSpy stateSpy(&proc, &XrayProcess::stateChanged);
        QSignalSpy errorSpy(&proc, &XrayProcess::errorOccurred);

        proc.start(fixtureScript(QStringLiteral("fake_core_no_listen.sh")),
                   minimalConfig(28208, 28209));

        QTRY_COMPARE_WITH_TIMEOUT(errorSpy.count(), 1, 5000);
        QCOMPARE(errorSpy.at(0).at(1).toString(), QStringLiteral("XE-CORE-START-023"));
        QCOMPARE(proc.state(), XrayProcess::State::Failed);
        QCOMPARE(readySpy.count(), 0);
        QCOMPARE(startedSpy.count(), 0);
        QVERIFY2(!stateHistoryContains(stateSpy, XrayProcess::State::Running),
                 "The started log line must not mark the core Running");
        const QString logs = joinedLogLines(logSpy);
        QVERIFY2(logs.contains(QStringLiteral("started")), qPrintable(logs));
        QVERIFY2(logs.contains(QStringLiteral("Core readiness timeout")), qPrintable(logs));
        QVERIFY2(!QFile::exists(Paths::corePidFile()), "Failure must remove the pid file");
        QVERIFY2(!QFile::exists(Paths::lockFile()), "Failure must release the lock file");
    }

    void cancelDuringConfigTestKillsProcessAndNeverLaunchesCore()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        QTemporaryDir markerDir;
        QVERIFY(markerDir.isValid());
        const QString markerPath =
            markerDir.filePath(QStringLiteral("real-launch.marker"));
        ScopedEnvironmentVariable markerEnv("FAKE_CORE_REAL_MARKER",
                                            markerPath.toUtf8());

        XrayProcess proc;
        QSignalSpy logSpy(&proc, &XrayProcess::logLine);
        QSignalSpy readySpy(&proc, &XrayProcess::ready);
        QSignalSpy stoppedSpy(&proc, &XrayProcess::stopped);
        QSignalSpy errorSpy(&proc, &XrayProcess::errorOccurred);

        proc.start(fixtureScript(QStringLiteral("fake_core_slow_test.sh")),
                   minimalConfig(28308, 28309));
        QCOMPARE(proc.state(), XrayProcess::State::Starting);
        QTRY_VERIFY_WITH_TIMEOUT(
            hasLogLine(logSpy, QStringLiteral("configuration test waiting")), 5000);

        proc.stop();
        QCOMPARE(proc.state(), XrayProcess::State::Idle);
        QVERIFY(stoppedSpy.count() >= 1);
        QTest::qWait(350);

        QVERIFY2(!QFile::exists(markerPath),
                 "Stopping during -test must never launch the real core");
        QVERIFY2(!hasLogLine(logSpy, QStringLiteral("real launch should not happen")),
                 "The real launch phase must not be reached");
        QCOMPARE(readySpy.count(), 0);
        QCOMPARE(errorSpy.count(), 0);
        QVERIFY(!QFile::exists(Paths::corePidFile()));
        QVERIFY(!QFile::exists(Paths::lockFile()));
    }

    void trailingPartialLineIsFlushedOnFinish()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        XrayProcess proc;
        QSignalSpy logSpy(&proc, &XrayProcess::logLine);
        QSignalSpy errorSpy(&proc, &XrayProcess::errorOccurred);

        proc.start(fixtureScript(QStringLiteral("fake_core_partial.sh")),
                   minimalConfig(28408, 28409));

        QTRY_COMPARE_WITH_TIMEOUT(errorSpy.count(), 1, 5000);
        const QString logs = joinedLogLines(logSpy);
        QVERIFY2(logs.contains(QStringLiteral("[test] partial-test-tail")),
                 qPrintable(logs));
        QVERIFY2(logs.contains(QStringLiteral("partial-runtime-tail")),
                 qPrintable(logs));
    }

    void mergedStderrLogsAreCaptured()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        XrayProcess proc;
        QSignalSpy logSpy(&proc, &XrayProcess::logLine);
        QSignalSpy errorSpy(&proc, &XrayProcess::errorOccurred);

        proc.start(fixtureScript(QStringLiteral("fake_core_stderr.sh")),
                   minimalConfig(28508, 28509));

        QTRY_COMPARE_WITH_TIMEOUT(errorSpy.count(), 1, 5000);
        const QString logs = joinedLogLines(logSpy);
        QVERIFY2(logs.contains(QStringLiteral("[test] [Warning] test stderr marker")),
                 qPrintable(logs));
        QVERIFY2(logs.contains(QStringLiteral("[Error] runtime stderr marker")),
                 qPrintable(logs));

        const QString appLogs =
            AppLog::instance().recentLines().join(QLatin1Char('\n'));
        QVERIFY2(appLogs.contains(QStringLiteral("WARN [test] [Warning] test stderr marker")),
                 qPrintable(appLogs));
        QVERIFY2(appLogs.contains(QStringLiteral("ERROR [Error] runtime stderr marker")),
                 qPrintable(appLogs));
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
        QVERIFY2(external.tryLock(0), "Test precondition: lock must be acquirable");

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
        orphan.setProgram(QStringLiteral("python3"));
        orphan.setArguments({QStringLiteral("-c"),
                             QStringLiteral("import time; time.sleep(60)"),
                             QStringLiteral("xray"), QStringLiteral("config.json")});
        orphan.start();
        QVERIFY(orphan.waitForStarted(5000));

        QFile pidFile(Paths::corePidFile());
        QVERIFY(pidFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
        pidFile.write(QByteArray::number(orphan.processId()));
        pidFile.close();

        XrayProcess proc;
        QSignalSpy readySpy(&proc, &XrayProcess::ready);
        QSignalSpy errorSpy(&proc, &XrayProcess::errorOccurred);
        proc.start(fixtureScript(QStringLiteral("fake_core_ok.sh")),
                   minimalConfig(28608, 28609));

        QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(orphan.state(), QProcess::NotRunning, 10000);
        QCOMPARE(errorSpy.count(), 0);

        proc.stop();
        if (orphan.state() != QProcess::NotRunning) {
            orphan.kill();
            orphan.waitForFinished(3000);
        }
        QVERIFY(!QFile::exists(Paths::corePidFile()));
    }

    void stopActuallyTerminatesChild()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        XrayProcess proc;
        QSignalSpy readySpy(&proc, &XrayProcess::ready);
        proc.start(fixtureScript(QStringLiteral("fake_core_ok.sh")),
                   minimalConfig(28708, 28709));
        QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 20000);

        const int pid = proc.processId();
        QVERIFY(pid > 0);
        proc.stop();

        QCOMPARE(proc.state(), XrayProcess::State::Idle);
        QVERIFY2(!proc.isRunning(), "isRunning must be false after stop");
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(QStringLiteral("/proc/%1").arg(pid)), 5000);
        QVERIFY(!QFile::exists(Paths::corePidFile()));
        QVERIFY(!QFile::exists(Paths::lockFile()));
    }
};

XRAYA_REGISTER_TEST(CoreMessageTranslationTest)
XRAYA_REGISTER_TEST(CoreLifecycleTest)

#include "test_xray_process.moc"
