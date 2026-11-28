//
// test_connection_controller.cpp —— ConnectionController（T12）的契约测试
//
// 断言的都是 SPEC 明确点名的"用户能感知到"的行为：
//   ① 幂等：连接中重复点连接 → XE-CONN-BUSY-031，且**不起第二个进程、不重写配置**
//   ② 无内核路径 → XE-CORE-NOPATH-020，且**没有拉起任何进程**
//   ③ 不支持协议的节点 → XE-CONN-NODE-DISABLED-033，且**不写配置**
//   ④ 配置备份：第二次连接后 config.json.bak 存在且内容 == 第一次的 config
//   ⑤ 断开两次 → 最终 Disconnected，**不产生第二条 Failed**
//   ⑥ 全流程：Connecting → Connected → Disconnecting → Disconnected（用假内核）
//
// 用 tests/fixtures/fake_core_*.sh 当内核：单测要快（真内核每条要 ~50ms 起停），
// 且本类要验的是"编排顺序对不对""错误码分得对不对"，不是内核本身的能力。
//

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

// 每个用例独立的数据根：绝不碰真实的 ~/.local/share/Xraya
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

// 一个合法的 trojan 节点（tls + tcp），生成的配置必然能过真内核 -test。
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

// 内核不支持的协议（tuic）：必须落库、可见，但禁止连接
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

    // ① 无内核路径 → XE-CORE-NOPATH-020，且不拉起进程
    void missingCorePathIsRejected()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.resetToDefaults();
        s.setCorePath(QString());  // 明确置空

        ConnectionController controller;
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);

        controller.connect(trojanProfile(), s);

        QCOMPARE(errorSpy.count(), 1);
        QCOMPARE(errorSpy.at(0).at(1).toString(), QStringLiteral("XE-CORE-NOPATH-020"));
        QCOMPARE(controller.state(), ConnectionController::State::Failed);
        QVERIFY2(!QFile::exists(Paths::configFile()), "被拒绝时不得写 config.json");
    }

    // ② 内核不支持的协议 → XE-CONN-NODE-DISABLED-033，且不写配置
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

    // ③ 空 Profile（节点已被删除）→ XE-CONN-NODE-GONE-032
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

    // ④ 完整流程：Connecting → Connected，配置落盘，断开回到 Disconnected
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

        // 配置必须落盘
        QVERIFY2(QFile::exists(Paths::configFile()), "连接成功后 config.json 必须存在");

        // 配置内容是合法的 JSON，且 outbounds[0] 是 trojan
        const QByteArray raw = XrayaTestSupport::readAll(Paths::configFile());
        QJsonParseError err{};
        const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
        QCOMPARE(err.error, QJsonParseError::NoError);
        const QJsonArray outbounds = doc.object().value(QStringLiteral("outbounds")).toArray();
        QCOMPARE(outbounds.size(), 1);
        QCOMPARE(outbounds.first().toObject().value(QStringLiteral("protocol")).toString(),
                 QStringLiteral("trojan"));

        // 权限必须是 0600（配置里有节点密码）
        const QFile::Permissions perms = QFileInfo(Paths::configFile()).permissions();
        QVERIFY2((perms & (QFileDevice::ReadGroup | QFileDevice::ReadOther)) == 0,
                 "config.json 不应对同组/其它用户可读（含凭据）");

        // 断开 → Disconnected
        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  10000);
        QVERIFY2(!QFile::exists(Paths::corePidFile()), "断开后不得残留 pid 文件");
    }

    // ⑤ 连接中重复 connect → XE-CONN-BUSY-031，且配置只被写一次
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

        // 已连接状态下再点一次连接
        controller.connect(trojanProfile(), s);

        QCOMPARE(errorSpy.count(), 1);
        QCOMPARE(errorSpy.at(0).at(1).toString(), QStringLiteral("XE-CONN-BUSY-031"));
        QCOMPARE(controller.state(), ConnectionController::State::Connected);  // 状态不受影响
        QCOMPARE(QFileInfo(Paths::configFile()).lastModified(), firstMtime);

        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  10000);
    }

    // ⑥ 断开两次：最终 Disconnected，且**不产生第二条 Failed**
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
        controller.disconnect();  // 第二次

        QCOMPARE(controller.state(), ConnectionController::State::Disconnected);
        QCOMPARE(errorSpy.count(), 0);
        QCOMPARE(stateSpy.count(), stateCountAfterFirst);  // 状态不再变化
    }

    // ⑦ 配置备份：第二次连接后 .bak 存在，且内容 == 第一次的配置（SPEC B8）
    void secondConnectBacksUpPreviousConfig()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_ok.sh")));
        s.setSocksPort(21808);
        s.setHttpPort(21809);

        ConnectionController controller;

        // 第一次：trojan 节点
        controller.connect(trojanProfile(), s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 20000);
        const QByteArray firstConfig = XrayaTestSupport::readAll(Paths::configFile());
        QVERIFY2(!firstConfig.isEmpty(), "第一次必须写出配置");

        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  10000);

        // 第二次：另一个节点（vless），走同一配置路径
        Profile second = trojanProfile(QStringLiteral("99999999-8888-7777-6666-555555555555"));
        second.protocol = Protocol::Vless;
        second.credentialId = QStringLiteral("39801d26-0556-455e-bd13-e0e03e96fb4e");
        controller.connect(second, s);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 20000);

        // .bak 存在且内容 == 第一次的配置
        QVERIFY2(QFile::exists(Paths::configBackupFile()),
                 "第二次连接前必须把旧 config.json 备份成 .bak（SPEC B8）");
        const QByteArray backup = XrayaTestSupport::readAll(Paths::configBackupFile());
        QCOMPARE(QJsonDocument::fromJson(backup),
                 QJsonDocument::fromJson(firstConfig));

        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  10000);
    }

    // ⑧ 内核 -test 失败 → Failed + 码来自 XrayProcess（不是被吞掉）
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
        // 配置已经写好了（写盘在 -test 之前），失败后保留供用户排查（§5.7 第 4 条）
        QVERIFY2(QFile::exists(Paths::configFile()), "校验失败时保留 config 供排查");
    }

    // ⑨ shutdownForExit：无论处于什么状态，返回后都不得残留 pid 文件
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

    // ⑩ 本地端口被占用 → 自动换端口，并通知 UI 实际端口（SPEC §配置生成规则 1）
    void occupiedPortIsReplacedAndReported()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &s = Settings::instance();
        s.setCorePath(fixtureScript(QStringLiteral("fake_core_ok.sh")));
        const int baseSocks = 22808;
        s.setSocksPort(baseSocks);
        s.setHttpPort(22809);

        // 占住 baseSocks，逼它换成 baseSocks+1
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
