
#include "ConnectionController.h"

#include "AppLog.h"
#include "Paths.h"
#include "TunnelProbe.h"

#include "test_registry.h"
#include "test_support.h"

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <csignal>
#include <unistd.h>

namespace {

class ScopedDataRoot
{
public:
    ScopedDataRoot()
    {
        Paths::setOverrideRoot(m_dir.path());
        AppLog::instance().setFileLoggingEnabled(false);
        AppLog::instance().clear();
        Settings::instance().resetToDefaults();
        Settings::instance().setRealDelayUrl(
            QStringLiteral("http://probe.invalid/generate_204"));
        Settings::instance().setRealDelayTimeoutMs(3000);
    }
    ~ScopedDataRoot()
    {
        Settings::instance().resetToDefaults();
        Paths::setOverrideRoot(QString());
        AppLog::instance().setFileLoggingEnabled(true);
    }
    bool isValid() const { return m_dir.isValid(); }
    QString root() const { return m_dir.path(); }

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

Profile trojanProfile(const QString &id = QStringLiteral("11111111-2222-3333-4444-555555555555"))
{
    Profile p;
    p.id = id;
    p.subscriptionId = QStringLiteral("test-sub");
    p.name = QStringLiteral("测试节点");
    p.protocol = Protocol::Trojan;
    p.server = QStringLiteral("node.example.com");
    p.port = 443;
    p.credentialPw = QStringLiteral("mypassword");
    p.transport = Transport::Tcp;
    p.security = Security::Tls;
    p.sni = QStringLiteral("node.example.com");
    p.supported = true;
    return p;
}

Profile tuicProfile()
{
    Profile p;
    p.id = QStringLiteral("22222222-3333-4444-5555-666666666666");
    p.name = QStringLiteral("TUIC 节点");
    p.protocol = Protocol::Tuic;
    p.server = QStringLiteral("node.example.com");
    p.port = 443;
    p.credentialId = QStringLiteral("33333333-4444-5555-6666-777777777777");
    p.credentialPw = QStringLiteral("pw");
    p.unsupportedScheme = QStringLiteral("tuic");
    p.unsupportedReason = QStringLiteral("不支持的协议（Xray 内核不支持）");
    p.supported = false;
    return p;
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

bool stateHistoryContains(const QSignalSpy &spy, ConnectionController::State state)
{
    for (int index = 0; index < spy.count(); ++index) {
        if (static_cast<ConnectionController::State>(spy.at(index).at(0).toInt()) == state) {
            return true;
        }
    }
    return false;
}

} // namespace

class ConnectionControllerTest : public QObject
{
    Q_OBJECT

private slots:
    void init()
    {
        QFile::remove(Paths::corePidFile());
        QFile::remove(Paths::lockFile());
    }

    void missingCorePathIsRejected()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(QString());

        ConnectionController controller;
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);

        controller.connect(trojanProfile(), s);

        QCOMPARE(errorSpy.count(), 1);
        QCOMPARE(errorSpy.at(0).at(1).toString(), QStringLiteral("XE-CORE-NOPATH-020"));
        QCOMPARE(controller.state(), ConnectionController::State::Failed);
        QVERIFY2(!QFile::exists(Paths::configFile()),
                 "Rejected connections must not write config.json");
    }

    void unsupportedProtocolIsRejected()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_ok.sh")));

        ConnectionController controller;
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);

        controller.connect(tuicProfile(), s);

        QCOMPARE(errorSpy.count(), 1);
        QCOMPARE(errorSpy.at(0).at(1).toString(), QStringLiteral("XE-CONN-NODE-DISABLED-033"));
        QVERIFY2(!QFile::exists(Paths::configFile()),
                 "Disabled profiles must not write config.json");
    }

    void unsupportedProfileReasonIsRejected()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_ok.sh")));

        Profile p = trojanProfile();
        p.supported = true;
        p.unsupportedReason = QStringLiteral("transport quic is not supported");

        ConnectionController controller;
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);

        controller.connect(p, s);

        QCOMPARE(errorSpy.count(), 1);
        QCOMPARE(errorSpy.at(0).at(1).toString(), QStringLiteral("XE-CONN-NODE-DISABLED-033"));
        QVERIFY2(!QFile::exists(Paths::configFile()),
                 "Profiles with an unsupported marker must not write config.json");
    }

    void deletedProfileIsRejected()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_ok.sh")));

        ConnectionController controller;
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);

        controller.connect(Profile{}, s);

        QCOMPARE(errorSpy.count(), 1);
        QCOMPARE(errorSpy.at(0).at(1).toString(), QStringLiteral("XE-CONN-NODE-GONE-032"));
    }

    void successfulConnectWritesConfigAndReachesConnected()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_ok.sh")));
        s.setSocksPort(20808);
        s.setHttpPort(20809);

        ConnectionController controller;
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);
        QSignalSpy logSpy(&controller, &ConnectionController::logLine);

        controller.connect(trojanProfile(), s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 20000);
        QCOMPARE(errorSpy.count(), 0);
        QVERIFY(hasLogLine(logSpy, QStringLiteral("Tunnel probe succeeded")));

        QVERIFY2(QFile::exists(Paths::configFile()),
                 "config.json must exist after a successful connection");

        const QByteArray raw = XrayaTestSupport::readAll(Paths::configFile());
        QJsonParseError err{};
        const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
        QCOMPARE(err.error, QJsonParseError::NoError);
        const QJsonArray outbounds = doc.object().value(QStringLiteral("outbounds")).toArray();
        QCOMPARE(outbounds.size(), 3);   // proxy + direct + block
        QCOMPARE(outbounds.first().toObject().value(QStringLiteral("protocol")).toString(),
                 QStringLiteral("trojan"));
        QCOMPARE(outbounds.first().toObject().value(QStringLiteral("tag")).toString(),
                 QStringLiteral("proxy"));
        QCOMPARE(outbounds.at(1).toObject().value(QStringLiteral("protocol")).toString(),
                 QStringLiteral("freedom"));
        QCOMPARE(outbounds.at(2).toObject().value(QStringLiteral("protocol")).toString(),
                 QStringLiteral("blackhole"));

        const QFile::Permissions perms = QFileInfo(Paths::configFile()).permissions();
        QVERIFY2((perms & (QFileDevice::ReadGroup | QFileDevice::ReadOther)) == 0,
                 "config.json must not be readable by group or other users");

        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  10000);
        QVERIFY2(!QFile::exists(Paths::corePidFile()),
                 "Disconnecting must remove the core pid file");
        QVERIFY2(!QFile::exists(Paths::lockFile()),
                 "Disconnecting must release the single-instance lock");
    }

    void repeatedConnectIsBusyAndDoesNotRewriteConfig()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_ok.sh")));
        s.setSocksPort(20908);
        s.setHttpPort(20909);

        ConnectionController controller;
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);

        controller.connect(trojanProfile(), s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 20000);

        const QDateTime firstMtime = QFileInfo(Paths::configFile()).lastModified();

        controller.connect(trojanProfile(), s);

        QCOMPARE(errorSpy.count(), 1);
        QCOMPARE(errorSpy.at(0).at(1).toString(), QStringLiteral("XE-CONN-BUSY-031"));
        QCOMPARE(controller.state(), ConnectionController::State::Connected);
        QCOMPARE(QFileInfo(Paths::configFile()).lastModified(), firstMtime);

        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  10000);
    }

    void doubleDisconnectIsIdempotent()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_ok.sh")));
        s.setSocksPort(21008);
        s.setHttpPort(21009);

        ConnectionController controller;
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);
        QSignalSpy stateSpy(&controller, &ConnectionController::stateChanged);

        controller.connect(trojanProfile(), s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 20000);

        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  10000);

        const int stateCountAfterFirst = stateSpy.count();
        controller.disconnect();

        QCOMPARE(controller.state(), ConnectionController::State::Disconnected);
        QCOMPARE(errorSpy.count(), 0);
        QCOMPARE(stateSpy.count(), stateCountAfterFirst);
    }

    void secondConnectBacksUpPreviousConfig()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_ok.sh")));
        s.setSocksPort(21808);
        s.setHttpPort(21809);

        ConnectionController controller;

        controller.connect(trojanProfile(), s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 20000);
        const QByteArray firstConfig = XrayaTestSupport::readAll(Paths::configFile());
        QVERIFY2(!firstConfig.isEmpty(), "The first connection must write a config");

        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  10000);

        Profile second = trojanProfile(QStringLiteral("99999999-8888-7777-6666-555555555555"));
        second.protocol = Protocol::Vless;
        second.credentialId = QStringLiteral("39801d26-0556-455e-bd13-e0e03e96fb4e");
        controller.connect(second, s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 20000);

        QVERIFY2(QFile::exists(Paths::configBackupFile()),
                 "A second connection must back up the previous config to .bak");
        const QByteArray backup = XrayaTestSupport::readAll(Paths::configBackupFile());
        QCOMPARE(QJsonDocument::fromJson(backup),
                 QJsonDocument::fromJson(firstConfig));

        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  10000);
    }

    void coreTestFailurePropagatesToFailed()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_bad.sh")));
        s.setSocksPort(21208);
        s.setHttpPort(21209);

        ConnectionController controller;
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);

        controller.connect(trojanProfile(), s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Failed, 20000);

        QCOMPARE(errorSpy.count(), 1);
        QCOMPARE(errorSpy.at(0).at(1).toString(), QStringLiteral("XE-CORE-START-023"));
        QVERIFY2(QFile::exists(Paths::configFile()),
                 "The config must be kept for diagnosis when -test fails");
    }

    void shutdownForExitLeavesNoResidue()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_ok.sh")));
        s.setSocksPort(21108);
        s.setHttpPort(21109);

        ConnectionController controller;
        controller.connect(trojanProfile(), s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 20000);

        controller.shutdownForExit();
        QCOMPARE(controller.state(), ConnectionController::State::Disconnected);
        QVERIFY(!controller.hasDirtyCaptureState());
        QVERIFY(controller.exitCaptureWarning().isEmpty());
        controller.shutdownForExit();
        controller.connect(trojanProfile(), s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 5000);
        controller.shutdownForExit();
        QCOMPARE(controller.state(), ConnectionController::State::Disconnected);
        QVERIFY2(!QFile::exists(Paths::corePidFile()),
                 "Shutdown must not leave a pid file");
        QVERIFY2(!QFile::exists(Paths::lockFile()),
                 "Shutdown must release the single-instance lock");
    }

    void occupiedPortIsReplacedAndReported()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_ok.sh")));
        const int baseSocks = 22808;
        s.setSocksPort(baseSocks);
        s.setHttpPort(22809);

        QTcpServer blocker;
        QVERIFY2(blocker.listen(QHostAddress::LocalHost, static_cast<quint16>(baseSocks)),
                 "Test precondition: the base port must be occupiable");

        ConnectionController controller;
        QSignalSpy portsSpy(&controller, &ConnectionController::localPortsChanged);

        controller.connect(trojanProfile(), s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 20000);

        QVERIFY2(portsSpy.count() >= 1,
                 "The effective local ports must be reported to the UI");
        const int actualSocks = portsSpy.last().at(0).toInt();
        QVERIFY2(actualSocks != baseSocks,
                 qPrintable(QStringLiteral("The occupied port %1 must be replaced").arg(baseSocks)));
        QVERIFY2(actualSocks > baseSocks && actualSocks < baseSocks + 20,
                 qPrintable(QStringLiteral("Replacement must stay in base..base+19, got %1")
                                .arg(actualSocks)));

        blocker.close();
        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  10000);
    }

    void tunnelProbeFailureFailsWithoutConnected()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_bad_proxy.sh")));
        s.setSocksPort(31808);
        s.setHttpPort(31809);

        ConnectionController controller;
        QSignalSpy stateSpy(&controller, &ConnectionController::stateChanged);
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);
        QSignalSpy logSpy(&controller, &ConnectionController::logLine);

        controller.connect(trojanProfile(), s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Failed, 20000);

        QCOMPARE(controller.lastErrorCode(), QStringLiteral("XE-CONN-TUNNEL-034"));
        QCOMPARE(errorSpy.count(), 1);
        const QString detail = errorSpy.at(0).at(0).toString();
        QVERIFY2(!detail.isEmpty(),
                 "Tunnel probe failure must carry a non-empty error message");
        QVERIFY2(!stateHistoryContains(stateSpy, ConnectionController::State::Connected),
                 "A failed tunnel probe must never report Connected");

        const QString logs = joinedLogLines(logSpy);
        QVERIFY2(logs.contains(QStringLiteral("XE-CONN-TUNNEL-034")), qPrintable(logs));
        QVERIFY2(logs.contains(detail), qPrintable(logs));
        const QString appLogs = AppLog::instance().recentLines().join(QLatin1Char('\n'));
        QVERIFY2(appLogs.contains(QStringLiteral("XE-CONN-TUNNEL-034")), qPrintable(appLogs));
        QVERIFY2(appLogs.contains(detail), qPrintable(appLogs));

        QVERIFY2(!QFile::exists(Paths::corePidFile()), "Failure must clean up the pid file");
        QVERIFY2(!QFile::exists(Paths::lockFile()), "Failure must release the lock file");
        QCOMPARE(controller.processId(), 0);
    }

    void preConnectGateFailureFailsAndStopsCore()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_ok.sh")));
        s.setSocksPort(31908);
        s.setHttpPort(31909);

        ConnectionController controller;
        QSignalSpy stateSpy(&controller, &ConnectionController::stateChanged);
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);
        QSignalSpy logSpy(&controller, &ConnectionController::logLine);
        int gateCalls = 0;
        controller.setPreConnectGate([&gateCalls](QString *errorMessage) {
            ++gateCalls;
            if (errorMessage != nullptr) {
                *errorMessage = QStringLiteral("pre-connect gate rejected the connection");
            }
            return false;
        });

        controller.connect(trojanProfile(), s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Failed, 20000);

        QCOMPARE(gateCalls, 1);
        QCOMPARE(controller.lastErrorCode(), QStringLiteral("XE-CONN-SYSPROXY-035"));
        QCOMPARE(errorSpy.count(), 1);
        QCOMPARE(errorSpy.at(0).at(0).toString(),
                 QStringLiteral("pre-connect gate rejected the connection"));
        QVERIFY2(!stateHistoryContains(stateSpy, ConnectionController::State::Connected),
                 "A failed pre-connect gate must never report Connected");

        const QString logs = joinedLogLines(logSpy);
        QVERIFY2(logs.contains(QStringLiteral("XE-CONN-SYSPROXY-035")), qPrintable(logs));
        QVERIFY2(logs.contains(QStringLiteral("pre-connect gate rejected the connection")),
                 qPrintable(logs));
        const QString appLogs = AppLog::instance().recentLines().join(QLatin1Char('\n'));
        QVERIFY2(appLogs.contains(QStringLiteral("XE-CONN-SYSPROXY-035")), qPrintable(appLogs));

        QVERIFY2(!QFile::exists(Paths::corePidFile()),
                 "Gate failure must stop the core and remove the pid file");
        QVERIFY2(!QFile::exists(Paths::lockFile()),
                 "Gate failure must release the lock file");
        QCOMPARE(controller.processId(), 0);
    }

    void cancelDuringConnectingTestCleansUp()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        QTemporaryDir markerDir;
        QVERIFY(markerDir.isValid());
        const QString markerPath =
            markerDir.filePath(QStringLiteral("real-launch.marker"));
        ScopedEnvironmentVariable markerEnv("FAKE_CORE_REAL_MARKER",
                                            markerPath.toUtf8());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_slow_test.sh")));
        s.setSocksPort(32008);
        s.setHttpPort(32009);

        ConnectionController controller;
        QSignalSpy stateSpy(&controller, &ConnectionController::stateChanged);
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);
        QSignalSpy logSpy(&controller, &ConnectionController::logLine);

        controller.connect(trojanProfile(), s);
        QCOMPARE(controller.state(), ConnectionController::State::Connecting);
        QTRY_VERIFY_WITH_TIMEOUT(
            hasLogLine(logSpy, QStringLiteral("configuration test waiting")), 5000);

        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  5000);
        QTest::qWait(350);

        QCOMPARE(errorSpy.count(), 0);
        QVERIFY2(!stateHistoryContains(stateSpy, ConnectionController::State::Connected),
                 "Cancelling during -test must never report Connected");
        QVERIFY2(!QFile::exists(markerPath),
                 "Cancelling during -test must never launch the real core");
        QVERIFY(!QFile::exists(Paths::corePidFile()));
        QVERIFY(!QFile::exists(Paths::lockFile()));
        QCOMPARE(controller.processId(), 0);
    }

    void runtimeCrashAfterConnectedReportsErrorAndCleansUp()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_ok.sh")));
        s.setSocksPort(32108);
        s.setHttpPort(32109);

        ConnectionController controller;
        QSignalSpy stateSpy(&controller, &ConnectionController::stateChanged);
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);
        QSignalSpy logSpy(&controller, &ConnectionController::logLine);

        controller.connect(trojanProfile(), s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 20000);

        const int pid = controller.processId();
        QVERIFY2(pid > 0, "A connected core must have a live pid");
        QCOMPARE(::kill(static_cast<pid_t>(pid), SIGKILL), 0);

        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Failed, 5000);
        QCOMPARE(errorSpy.count(), 1);
        QVERIFY2(!errorSpy.at(0).at(0).toString().isEmpty(),
                 "A runtime crash must report a non-empty error");
        QVERIFY2(controller.state() != ConnectionController::State::Connected,
                 "A crashed core must not remain Connected");

        const QString logs = joinedLogLines(logSpy);
        QVERIFY2(logs.contains(QStringLiteral("XE-CORE-START-023")), qPrintable(logs));
        QVERIFY2(logs.contains(QRegularExpression(QStringLiteral("exit=\\d+"))),
                 qPrintable(logs));
        QCOMPARE(static_cast<int>(logs.count(QStringLiteral("XE-CORE-START-023"))), 1);
        const QString appLogs = AppLog::instance().recentLines().join(QLatin1Char('\n'));
        QVERIFY2(appLogs.contains(QStringLiteral("exit=")), qPrintable(appLogs));
        QVERIFY2(!QFile::exists(Paths::corePidFile()),
                 "A crash must clean up the pid file");
        QVERIFY2(!QFile::exists(Paths::lockFile()),
                 "A crash must release the lock file");
    }

    void outboundIssueIsDetectedAndRateLimited()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_ok.sh")));
        s.setSocksPort(32208);
        s.setHttpPort(32209);

        ConnectionController controller;
        controller.connect(trojanProfile(), s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 20000);

        QSignalSpy issueSpy(&controller, &ConnectionController::outboundIssue);
        const bool firstOk = QMetaObject::invokeMethod(
            &controller, "onCoreLog", Qt::DirectConnection,
            Q_ARG(QString,
                  QStringLiteral("2026-01-01 [Error] failed to process outbound traffic: "
                                 "connection refused")));
        QVERIFY(firstOk);
        QCOMPARE(issueSpy.count(), 1);
        QVERIFY2(issueSpy.at(0).at(0).toString().contains(QStringLiteral("outbound")),
                 qPrintable(issueSpy.at(0).at(0).toString()));

        const bool secondOk = QMetaObject::invokeMethod(
            &controller, "onCoreLog", Qt::DirectConnection,
            Q_ARG(QString,
                  QStringLiteral("2026-01-01 [Error] failed to dial example.com:443: "
                                 "i/o timeout")));
        QVERIFY(secondOk);
        QCOMPARE(issueSpy.count(), 1);

        // Normal Xray per-connection info logs and client-side shutdown
        // messages must not be mistaken for outbound failures.
        const QStringList benignLines = {
            QStringLiteral("2026-01-01 [Info] [1] proxy/tun: processing from "
                           "tcp:198.18.0.1:50000 to tcp:1.1.1.1:443"),
            QStringLiteral("2026-01-01 [Info] [1] proxy/vless/outbound: "
                           "tunneling request to tcp:example.com:443"),
            QStringLiteral("2026-01-01 [Info] [1] app/proxyman/inbound: "
                           "connection ends > proxy/http: failed to read http request > EOF"),
            QStringLiteral("2026-01-01 [Info] [1] app/proxyman/outbound: "
                           "failed to process outbound traffic > proxy/vless/outbound: "
                           "connection ends > proxy/vless/outbound: failed to transfer "
                           "request payload > proxy/tun: connection reset"),
            QStringLiteral("2026-01-01 [Info] [1] app/proxyman/inbound: "
                           "connection ends > read udp 127.0.0.1:53120: "
                           "use of closed network connection"),
            QStringLiteral("2026-01-01 [Info] [1] transport/internet/splithttp: "
                           "unexpected status 400"),
        };
        for (const QString &line : benignLines) {
            bool ok = false;
            const int before = issueSpy.count();
            ok = QMetaObject::invokeMethod(&controller, "onCoreLog", Qt::DirectConnection,
                                           Q_ARG(QString, line));
            QVERIFY(ok);
            QCOMPARE(issueSpy.count(), before);
        }

        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  10000);
    }

    void outboundIssueIsEmittedDuringConnecting()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_slow_test.sh")));
        s.setSocksPort(34308);
        s.setHttpPort(34309);

        ConnectionController controller;
        QSignalSpy issueSpy(&controller, &ConnectionController::outboundIssue);

        controller.connect(trojanProfile(), s);
        QCOMPARE(controller.state(), ConnectionController::State::Connecting);
        const bool invoked = QMetaObject::invokeMethod(
            &controller, "onCoreLog", Qt::DirectConnection,
            Q_ARG(QString,
                  QStringLiteral("2026-01-01 [Error] failed to process outbound traffic: "
                                 "connection refused")));
        QVERIFY(invoked);
        QCOMPARE(issueSpy.count(), 1);
        QVERIFY2(issueSpy.at(0).at(0).toString().contains(QStringLiteral("outbound")),
                 qPrintable(issueSpy.at(0).at(0).toString()));

        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  5000);
    }

    void tunnelProbeTimeoutIncludesUnderlyingDetail()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&server]() {
            while (server.hasPendingConnections()) {
                QTcpSocket *socket = server.nextPendingConnection();
                QObject::connect(socket, &QTcpSocket::disconnected, socket,
                                 &QObject::deleteLater);
            }
        });

        TunnelProbe probe;
        QSignalSpy failedSpy(&probe, &TunnelProbe::failed);
        probe.probe(QStringLiteral("127.0.0.1"), server.serverPort(),
                    QStringLiteral("http://probe.invalid/generate_204"), 120);
        QTRY_VERIFY_WITH_TIMEOUT(failedSpy.count() >= 1, 5000);

        const QString reason = failedSpy.at(0).at(0).toString();
        QVERIFY2(reason.contains(QStringLiteral("timed out"), Qt::CaseInsensitive),
                 qPrintable(reason));
        QVERIFY2(reason.size()
                     > QStringLiteral("Tunnel probe timed out after 120 ms").size(),
                 qPrintable(reason));
    }

    void captureLogsWriteAppLogAtGradedLevels()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        ConnectionController controller;
        QSignalSpy logSpy(&controller, &ConnectionController::logLine);

        QVERIFY(QMetaObject::invokeMethod(
            &controller, "onCaptureLog", Qt::DirectConnection,
            Q_ARG(QString, QStringLiteral("[Error] capture error marker"))));
        QVERIFY(QMetaObject::invokeMethod(
            &controller, "onCaptureLog", Qt::DirectConnection,
            Q_ARG(QString, QStringLiteral("[Warning] capture warning marker"))));
        QVERIFY(QMetaObject::invokeMethod(
            &controller, "onCaptureLog", Qt::DirectConnection,
            Q_ARG(QString, QStringLiteral("[Info] capture info marker"))));
        QVERIFY(QMetaObject::invokeMethod(
            &controller, "onCaptureLog", Qt::DirectConnection,
            Q_ARG(QString, QStringLiteral("plain capture marker"))));

        QCOMPARE(logSpy.count(), 4);
        const QString appLogs = AppLog::instance().recentLines().join(QLatin1Char('\n'));
        QVERIFY2(appLogs.contains(QStringLiteral("ERROR [Error] capture error marker")),
                 qPrintable(appLogs));
        QVERIFY2(appLogs.contains(QStringLiteral("WARN [Warning] capture warning marker")),
                 qPrintable(appLogs));
        QVERIFY2(appLogs.contains(QStringLiteral("INFO [Info] capture info marker")),
                 qPrintable(appLogs));
        QVERIFY2(appLogs.contains(QStringLiteral("INFO plain capture marker")),
                 qPrintable(appLogs));
        QCOMPARE(static_cast<int>(appLogs.count(QStringLiteral("capture error marker"))), 1);
    }
};

XRAYA_REGISTER_TEST(ConnectionControllerTest)

#include "test_connection_controller.moc"
