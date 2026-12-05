
#include "ConnectionController.h"

#include "AppLog.h"
#include "Paths.h"

#include "test_registry.h"
#include "test_support.h"

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTcpServer>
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
        Settings::instance().resetToDefaults();
    }
    ~ScopedDataRoot()
    {
        Paths::setOverrideRoot(QString());
        AppLog::instance().setFileLoggingEnabled(true);
    }
    bool isValid() const { return m_dir.isValid(); }
    QString root() const { return m_dir.path(); }

private:
    QTemporaryDir m_dir;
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
        s.resetToDefaults();
        s.setCorePath(QString());

        ConnectionController controller;
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);

        controller.connect(trojanProfile(), s);

        QCOMPARE(errorSpy.count(), 1);
        QCOMPARE(errorSpy.at(0).at(1).toString(), QStringLiteral("XE-CORE-NOPATH-020"));
        QCOMPARE(controller.state(), ConnectionController::State::Failed);
        QVERIFY2(!QFile::exists(Paths::configFile()), "被拒绝时不得写 config.json");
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
                 "tuic 节点不得写 config（灰显禁用的兜底）");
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

        controller.connect(trojanProfile(), s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 20000);
        QCOMPARE(errorSpy.count(), 0);

        QVERIFY2(QFile::exists(Paths::configFile()), "连接成功后 config.json 必须存在");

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
                 "config.json 不应对同组/其它用户可读（含凭据）");

        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  10000);
        QVERIFY2(!QFile::exists(Paths::corePidFile()), "断开后不得残留 pid 文件");
    }

    void repeatedConnectIsBusyAndDoesNotRewriteConfig()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_ok.sh")));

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
        QVERIFY2(!firstConfig.isEmpty(), "第一次必须写出配置");

        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  10000);

        Profile second = trojanProfile(QStringLiteral("99999999-8888-7777-6666-555555555555"));
        second.protocol = Protocol::Vless;
        second.credentialId = QStringLiteral("39801d26-0556-455e-bd13-e0e03e96fb4e");
        controller.connect(second, s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 20000);

        QVERIFY2(QFile::exists(Paths::configBackupFile()),
                 "第二次连接前必须把旧 config.json 备份成 .bak");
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

        ConnectionController controller;
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);

        controller.connect(trojanProfile(), s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Failed, 20000);

        QCOMPARE(errorSpy.count(), 1);
        QCOMPARE(errorSpy.at(0).at(1).toString(), QStringLiteral("XE-CORE-START-023"));
        QVERIFY2(QFile::exists(Paths::configFile()), "校验失败时保留 config 供排查");
    }

    void shutdownForExitLeavesNoResidue()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_ok.sh")));

        ConnectionController controller;
        controller.connect(trojanProfile(), s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 20000);

        controller.shutdownForExit();
        QCOMPARE(controller.state(), ConnectionController::State::Disconnected);
        QVERIFY2(!QFile::exists(Paths::corePidFile()), "退出后不得残留 pid 文件");
        QVERIFY2(!QFile::exists(Paths::lockFile()), "退出后必须释放单实例锁");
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
                 "测试前提：能占住起始端口");

        ConnectionController controller;
        QSignalSpy portsSpy(&controller, &ConnectionController::localPortsChanged);

        controller.connect(trojanProfile(), s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 20000);

        QVERIFY2(portsSpy.count() >= 1, "必须通知 UI 实际生效的端口");
        const int actualSocks = portsSpy.last().at(0).toInt();
        QVERIFY2(actualSocks != baseSocks,
                 qPrintable(QStringLiteral("占用 %1 后应换端口，实际还是 %1").arg(baseSocks)));
        QVERIFY2(actualSocks > baseSocks && actualSocks < baseSocks + 20,
                 qPrintable(QStringLiteral("换端口范围必须是 base..base+19，实际 %1")
                                .arg(actualSocks)));

        blocker.close();
        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  10000);
    }
};

XRAYA_REGISTER_TEST(ConnectionControllerTest)

#include "test_connection_controller.moc"
