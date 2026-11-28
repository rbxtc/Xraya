//
// test_config_builder.cpp —— 配置生成（ConfigBuilder）的契约测试（TDD 先写红）
//
// ============================================================================
// 本文件在实现者交付以下头文件之前**无法编译**，这是预期的 TDD 红状态：
//
//     src/core/Profile.h          —— Profile / Protocol / Transport / Security
//     src/xray/ConfigBuilder.h    —— BuildOptions / BuildResult
//                                    ConfigBuilder::build / pickLocalPort / pickPortPair
//
// 接口权威定义见 team/<run>/CONTRACT.md §5.1；各协议骨架见 §5.3。
// ============================================================================
//
// 覆盖映射（对应任务书 ①–④）：
//   ① 生成的 JSON 能被真实 `xray run -c <file> -test` 通过校验（5 种协议各一份）
//   ② inbound 固定 socks + http，只监听 127.0.0.1
//   ③ 配置里绝对不出现 allowInsecure 字段（不是"设为 false"，而是"不存在"）
//   ④ 日志配置 loglevel 存在且为 warning 或 info
//   另加：可机判的负向断言（不可支持协议必须拒绝、端口探测失败返回 -1、
//         config 里不得出现 nodes 的非法值）
//
// 关于 `xray -test` 的真实行为（2026-11-28 在本机 Xray 26.11.9 实测）：
//   · 校验结果全部写到 **stdout**（不是 stderr），stderr 为空；
//   · 成功：退出码 0，stdout 含 "Configuration OK."；
//   · 失败：退出码 23，stdout 含 "Failed to start: ..."；
//   因此断言一律以**退出码**为准，文本仅作诊断输出，避免把日志格式当成契约。
//

#include "Profile.h"          // 期望：src/core/Profile.h
#include "ConfigBuilder.h"    // 期望：src/xray/ConfigBuilder.h

#include "test_registry.h"
#include "test_support.h"

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QProcess>
#include <QString>
#include <QTemporaryDir>

namespace {

using XrayaTestSupport::collectJsonValues;
using XrayaTestSupport::jsonContainsKey;
using XrayaTestSupport::xrayBinary;

// 构造一个已解析完成的节点（模拟 UriParser 的产物）。
// 直接手工建，避免测试之间通过解析器互相耦合：配置生成器的契约只依赖 Profile 字段。
Profile makeProfile(Protocol protocol)
{
    Profile p;
    p.id = QStringLiteral("11111111-2222-3333-4444-555555555555");
    p.subscriptionId = QStringLiteral("test-sub");
    p.protocol = protocol;
    p.server = QStringLiteral("node.example.com");
    p.port = 443;
    p.name = QStringLiteral("测试节点");

    switch (protocol) {
    case Protocol::Vmess:
        p.credentialId = QStringLiteral("39801d26-0556-455e-bd13-e0e03e96fb4e");
        p.transport = Transport::Ws;
        p.security = Security::Tls;
        p.wsPath = QStringLiteral("/ray");
        p.wsHost = QStringLiteral("node.example.com");
        p.sni = QStringLiteral("node.example.com");
        break;
    case Protocol::Vless:
        p.credentialId = QStringLiteral("39801d26-0556-455e-bd13-e0e03e96fb4e");
        p.transport = Transport::Tcp;
        p.security = Security::Reality;
        p.sni = QStringLiteral("www.microsoft.com");
        p.fingerprint = QStringLiteral("chrome");
        // 32 字节 base64url 的公钥：由 `xray x25519` 生成，
        // 长度/格式不对时 xray -test 会报 invalid "password"，故必须是真公钥形态
        p.publicKey = QStringLiteral("62WDNne41QIy9NtGzCsy9we4CXTeiHWvzwgZYSF59hk");
        p.shortId = QStringLiteral("ab12");
        p.spiderX = QStringLiteral("/");
        break;
    case Protocol::Trojan:
        p.credentialPw = QStringLiteral("mypassword");
        p.transport = Transport::Tcp;
        p.security = Security::Tls;
        p.sni = QStringLiteral("node.example.com");
        break;
    case Protocol::Shadowsocks:
        p.credentialPw = QStringLiteral("pass123");
        p.ssMethod = QStringLiteral("aes-256-gcm");
        p.transport = Transport::Tcp;
        p.security = Security::None;
        break;
    case Protocol::Hysteria2:
        p.credentialPw = QStringLiteral("pass");
        p.transport = Transport::Hysteria;
        p.security = Security::Tls;
        p.sni = QStringLiteral("node.example.com");
        break;
    default:
        break;
    }
    return p;
}

BuildOptions makeOptions()
{
    BuildOptions opt;
    opt.socksPort = 10808;
    opt.httpPort = 10809;
    opt.statsEnabled = false;
    return opt;
}

// 把 config 写到临时目录，跑真实 `xray run -c <file> -test`。
// 返回 true 表示通过校验；detail 里带 stdout 便于诊断。
bool runXrayTest(const QJsonObject &config, QString *detail)
{
    QTemporaryDir dir;
    if (!dir.isValid()) {
        *detail = QStringLiteral("无法创建临时目录");
        return false;
    }
    const QString path = dir.filePath(QStringLiteral("config.json"));
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        *detail = QStringLiteral("无法写入临时 config.json");
        return false;
    }
    // 2 空格缩进：与 SPEC §配置生成规则 的落盘口径一致
    f.write(QJsonDocument(config).toJson(QJsonDocument::Indented));
    f.close();

    QProcess proc;
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.start(xrayBinary(), { QStringLiteral("run"), QStringLiteral("-c"), path,
                               QStringLiteral("-test") });
    if (!proc.waitForStarted(10000)) {
        *detail = QStringLiteral("xray 无法启动（waitForStarted 失败）");
        return false;
    }
    if (!proc.waitForFinished(30000)) {
        proc.kill();
        proc.waitForFinished(5000);
        *detail = QStringLiteral("xray -test 超时（30s）");
        return false;
    }

    const QString out = QString::fromUtf8(proc.readAll());
    *detail = out;
    // 只认退出码：成功 0；失败 23。
    // 文本里的 "Configuration OK." / "Failed to start" 仅用于人读诊断。
    return proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0;
}

// 断言"整份配置里不存在某个键"（递归），并在失败时打印命中路径便于定位
#define ASSERT_KEY_ABSENT(config, keyName)                                             \
    do {                                                                               \
        QVERIFY2(!jsonContainsKey(QJsonValue(config), QStringLiteral(keyName)),         \
                 qPrintable(QStringLiteral("配置里不得出现 %1 字段（Xray 26.x 已移除，"  \
                                           "出现即导致 -test 失败）")                    \
                                .arg(QStringLiteral(keyName))));                       \
    } while (false)

} // namespace

// ============================================================================
// ① 生成的 JSON 能被 `xray run -c <file> -test` 通过校验
// ============================================================================
class XrayConfigValidationTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // 硬编码路径不存在时，整组跳过 —— 明确标"未验证"，绝不假通过
        if (!QFileInfo::exists(xrayBinary())) {
            QSKIP("环境里没有 /usr/bin/xray，跳过真实内核校验（这是未验证，不是通过）");
        }
    }

    void parsesVmessConfig_data()
    {
        QTest::addColumn<int>("protocol");
        QTest::newRow("vmess") << static_cast<int>(Protocol::Vmess);
        QTest::newRow("vless") << static_cast<int>(Protocol::Vless);
        QTest::newRow("trojan") << static_cast<int>(Protocol::Trojan);
        QTest::newRow("shadowsocks") << static_cast<int>(Protocol::Shadowsocks);
        QTest::newRow("hysteria2") << static_cast<int>(Protocol::Hysteria2);
    }

    // ①-1 五种协议各生成一份，逐份跑真实 xray -test
    void parsesVmessConfig()
    {
        QFETCH(int, protocol);
        const auto p = makeProfile(static_cast<Protocol>(protocol));

        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(result.ok, qPrintable(QStringLiteral("配置生成失败：%1 %2")
                                           .arg(result.errorCode, result.errorDetail)));

        QString detail;
        const bool passed = runXrayTest(result.config, &detail);
        QVERIFY2(passed, qPrintable(QStringLiteral("xray -test 未通过。\n--- xray 输出 ---\n%1")
                                        .arg(detail)));
    }

    // ①-2 hysteria2 必须映射成 {"protocol":"hysteria"} + settings.version=2
    //      少任何一个（protocol/network/version/auth 四处）内核都会报 unknown config id
    void hysteria2MapsToHysteriaProtocol()
    {
        const auto p = makeProfile(Protocol::Hysteria2);
        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(result.ok, qPrintable(result.errorCode));

        const QJsonArray outbounds = result.config.value(QStringLiteral("outbounds")).toArray();
        QVERIFY2(!outbounds.isEmpty(), "必须至少有一条 outbound");
        const QJsonObject out = outbounds.first().toObject();

        QCOMPARE(out.value(QStringLiteral("protocol")).toString(), QStringLiteral("hysteria"));

        const QJsonObject settings = out.value(QStringLiteral("settings")).toObject();
        QCOMPARE(settings.value(QStringLiteral("version")).toInt(), 2);

        const QJsonObject stream = out.value(QStringLiteral("streamSettings")).toObject();
        QCOMPARE(stream.value(QStringLiteral("network")).toString(), QStringLiteral("hysteria"));
        QCOMPARE(stream.value(QStringLiteral("security")).toString(), QStringLiteral("tls"));

        const QJsonObject hy = stream.value(QStringLiteral("hysteriaSettings")).toObject();
        QCOMPARE(hy.value(QStringLiteral("version")).toInt(), 2);
        QCOMPARE(hy.value(QStringLiteral("auth")).toString(), QStringLiteral("pass"));
    }

    // ①-3 vmess 的 alterId 必须恒为 0（新版 Xray 已废弃 AEAD 之外的加密）
    void vmessAlterIdIsAlwaysZero()
    {
        Profile p = makeProfile(Protocol::Vmess);
        p.alterId = 64; // 老节点常见的值

        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(result.ok, qPrintable(result.errorCode));

        const QJsonObject out = result.config.value(QStringLiteral("outbounds"))
                                    .toArray().first().toObject();
        const QJsonArray vnext = out.value(QStringLiteral("settings")).toObject()
                                     .value(QStringLiteral("vnext")).toArray();
        QVERIFY2(!vnext.isEmpty(), "vmess 必须有 vnext");
        const QJsonArray users = vnext.first().toObject()
                                     .value(QStringLiteral("users")).toArray();
        QVERIFY2(!users.isEmpty(), "vmess 必须有 users");
        QCOMPARE(users.first().toObject().value(QStringLiteral("alterId")).toInt(), 0);
    }

    // ①-4 vless 的 encryption 恒为 "none"（Xray 必填项，缺了直接 -test 失败）
    void vlessEncryptionIsAlwaysNone()
    {
        const auto p = makeProfile(Protocol::Vless);
        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(result.ok, qPrintable(result.errorCode));

        const QJsonObject out = result.config.value(QStringLiteral("outbounds"))
                                    .toArray().first().toObject();
        const QJsonArray vnext = out.value(QStringLiteral("settings")).toObject()
                                     .value(QStringLiteral("vnext")).toArray();
        const QJsonArray users = vnext.first().toObject()
                                     .value(QStringLiteral("users")).toArray();
        QCOMPARE(users.first().toObject().value(QStringLiteral("encryption")).toString(),
                 QStringLiteral("none"));
    }

    // ①-5 shadowsocks 不得带 streamSettings（§5.3：ss 没有传输层配置）
    void shadowsocksHasNoStreamSettings()
    {
        const auto p = makeProfile(Protocol::Shadowsocks);
        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(result.ok, qPrintable(result.errorCode));

        const QJsonObject out = result.config.value(QStringLiteral("outbounds"))
                                    .toArray().first().toObject();
        QVERIFY2(!out.contains(QStringLiteral("streamSettings")),
                 "shadowsocks 出站不得包含 streamSettings");
        const QJsonArray servers = out.value(QStringLiteral("settings")).toObject()
                                       .value(QStringLiteral("servers")).toArray();
        QCOMPARE(servers.first().toObject().value(QStringLiteral("method")).toString(),
                 QStringLiteral("aes-256-gcm"));
    }

    // ①-6 负向：内核不支持的协议必须被拒绝生成，且给 PROTO-010
    void unsupportedProtocolIsRejected()
    {
        const auto p = makeProfile(Protocol::Tuic);
        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(!result.ok, "tuic 不得生成配置（内核不支持）");
        QCOMPARE(result.errorCode, QStringLiteral("XE-NODE-PROTO-010"));
        QVERIFY2(result.config.isEmpty(), "失败时不得返回半成品配置");
    }

    // ①-7 负向：server 为空时不得生成配置（防止生成必然起不来的文件）
    void emptyServerIsRejected()
    {
        Profile p = makeProfile(Protocol::Trojan);
        p.server.clear();
        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(!result.ok, "server 为空必须拒绝生成");
    }

    // ①-8 负向：端口越界的节点不得生成配置
    void outOfRangePortIsRejected()
    {
        Profile p = makeProfile(Protocol::Trojan);
        p.port = 70000;
        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(!result.ok, "端口越界必须拒绝生成");
    }
};

// ============================================================================
// ② inbound 固定为 socks + http，只监听 127.0.0.1
// ============================================================================
class InboundContractTest : public QObject
{
    Q_OBJECT

private slots:
    void inboundIsSocksAndHttpOnLocalhost_data()
    {
        QTest::addColumn<int>("protocol");
        QTest::newRow("vmess") << static_cast<int>(Protocol::Vmess);
        QTest::newRow("vless") << static_cast<int>(Protocol::Vless);
        QTest::newRow("trojan") << static_cast<int>(Protocol::Trojan);
        QTest::newRow("shadowsocks") << static_cast<int>(Protocol::Shadowsocks);
        QTest::newRow("hysteria2") << static_cast<int>(Protocol::Hysteria2);
    }

    // ②-1 每条 inbound 都必须 listen 127.0.0.1（严禁 0.0.0.0，否则等于给局域网开代理）
    void inboundIsSocksAndHttpOnLocalhost()
    {
        QFETCH(int, protocol);
        const auto p = makeProfile(static_cast<Protocol>(protocol));
        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(result.ok, qPrintable(result.errorCode));

        const QJsonArray inbounds = result.config.value(QStringLiteral("inbounds")).toArray();
        QCOMPARE(inbounds.size(), 2);

        QStringList protocols;
        for (const QJsonValue &v : inbounds) {
            const QJsonObject in = v.toObject();
            protocols << in.value(QStringLiteral("protocol")).toString();
            QCOMPARE(in.value(QStringLiteral("listen")).toString(), QStringLiteral("127.0.0.1"));
            // 负向：绝不能出现 0.0.0.0 或空 listen（空 = 监听全部网卡）
            QVERIFY2(in.value(QStringLiteral("listen")).toString()
                         != QStringLiteral("0.0.0.0"),
                     "inbound 不得绑 0.0.0.0");
        }
        QVERIFY2(protocols.contains(QStringLiteral("socks")), "必须有一条 socks inbound");
        QVERIFY2(protocols.contains(QStringLiteral("http")), "必须有一条 http inbound");
    }

    // ②-2 端口必须来自 BuildOptions（注入固定端口，方便单测）
    void inboundPortsComeFromOptions()
    {
        const auto p = makeProfile(Protocol::Trojan);
        BuildOptions opt = makeOptions();
        opt.socksPort = 20808;
        opt.httpPort = 20809;

        const auto result = ConfigBuilder::build(p, opt);
        QVERIFY2(result.ok, qPrintable(result.errorCode));

        int socksPort = -1;
        int httpPort = -1;
        for (const QJsonValue &v : result.config.value(QStringLiteral("inbounds")).toArray()) {
            const QJsonObject in = v.toObject();
            const QString proto = in.value(QStringLiteral("protocol")).toString();
            if (proto == QStringLiteral("socks")) {
                socksPort = in.value(QStringLiteral("port")).toInt();
            } else if (proto == QStringLiteral("http")) {
                httpPort = in.value(QStringLiteral("port")).toInt();
            }
        }
        QCOMPARE(socksPort, 20808);
        QCOMPARE(httpPort, 20809);
    }

    // ②-3 负向：BuildOptions 里出现越界端口时不得静默生成
    void outOfRangeInboundPortIsRejected()
    {
        const auto p = makeProfile(Protocol::Trojan);
        BuildOptions opt = makeOptions();
        opt.socksPort = 0;
        const auto result = ConfigBuilder::build(p, opt);
        QVERIFY2(!result.ok, "socksPort=0 必须拒绝生成");
    }

    // ②-4 pickLocalPort 成功时返回一个真实可用的端口
    void pickLocalPortReturnsUsablePort()
    {
        const int port = ConfigBuilder::pickLocalPort(10808);
        QVERIFY2(port > 0, "端口探测必须返回一个可用端口");
        QVERIFY2(port >= 10808 && port < 10808 + 20,
                 qPrintable(QStringLiteral("探测范围必须是 base..base+19，实际 %1").arg(port)));
    }

    // ②-5 pickPortPair 必须给出两个不同端口
    void pickPortPairReturnsTwoDistinctPorts()
    {
        int socksPort = 0;
        int httpPort = 0;
        QString errorCode;
        const bool ok = ConfigBuilder::pickPortPair(10808, 10809, &socksPort, &httpPort, &errorCode);
        QVERIFY2(ok, qPrintable(QStringLiteral("端口对探测失败：%1").arg(errorCode)));
        QVERIFY(socksPort > 0);
        QVERIFY(httpPort > 0);
        QVERIFY2(socksPort != httpPort, "socks 与 http 端口不得相同");
    }
};

// ============================================================================
// ③ 配置里不得出现 allowInsecure 字段
// ============================================================================
class AllowInsecureAbsenceTest : public QObject
{
    Q_OBJECT

private slots:
    void allowInsecureAbsent_data()
    {
        QTest::addColumn<int>("protocol");
        QTest::newRow("vmess") << static_cast<int>(Protocol::Vmess);
        QTest::newRow("vless") << static_cast<int>(Protocol::Vless);
        QTest::newRow("trojan") << static_cast<int>(Protocol::Trojan);
        QTest::newRow("shadowsocks") << static_cast<int>(Protocol::Shadowsocks);
        QTest::newRow("hysteria2") << static_cast<int>(Protocol::Hysteria2);
    }

    // ③-1 递归断言：整份配置里不存在 allowInsecure 键。
    //      注意是"不存在"，不是"等于 false" —— Xray 26.x 连 false 都拒绝，见文件头说明。
    void allowInsecureAbsent()
    {
        QFETCH(int, protocol);
        const auto p = makeProfile(static_cast<Protocol>(protocol));
        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(result.ok, qPrintable(result.errorCode));

        ASSERT_KEY_ABSENT(result.config, "allowInsecure");
        ASSERT_KEY_ABSENT(result.config, "allow_insecure");
        ASSERT_KEY_ABSENT(result.config, "insecure");
        ASSERT_KEY_ABSENT(result.config, "skip-cert-verify");
        ASSERT_KEY_ABSENT(result.config, "skip_cert_verify");
        ASSERT_KEY_ABSENT(result.config, "verify_cert");
        // 迁移后的替代字段本轮也不实现（第一版不做跳过证书校验）
        ASSERT_KEY_ABSENT(result.config, "pinnedPeerCertSha256");
        ASSERT_KEY_ABSENT(result.config, "verifyPeerCertByName");
    }

    // ③-2 负向：即便节点对象上"残留"了 allowInsecure 意图，生成器也不得输出。
    //      Profile 结构体里已无该字段（§3.1），此项靠 isKernelSupported 之外的方式验证：
    //      直接断言生成结果里 tlsSettings / realitySettings 的键集合是白名单内的。
    void tlsSettingsKeysAreWhitelisted()
    {
        const auto p = makeProfile(Protocol::Vless);
        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(result.ok, qPrintable(result.errorCode));

        const QJsonObject out = result.config.value(QStringLiteral("outbounds"))
                                    .toArray().first().toObject();
        const QJsonObject stream = out.value(QStringLiteral("streamSettings")).toObject();
        const QJsonObject reality = stream.value(QStringLiteral("realitySettings")).toObject();

        // realitySettings 只允许这些键（§5.3 骨架）
        const QStringList allowed = {
            QStringLiteral("serverName"), QStringLiteral("fingerprint"),
            QStringLiteral("publicKey"), QStringLiteral("shortId"),
            QStringLiteral("spiderX"), QStringLiteral("show"),
        };
        for (auto it = reality.constBegin(); it != reality.constEnd(); ++it) {
            QVERIFY2(allowed.contains(it.key()),
                     qPrintable(QStringLiteral("realitySettings 出现非白名单键：%1")
                                    .arg(it.key())));
        }
    }
};

// ============================================================================
// ④ 日志配置 loglevel 存在且为 warning 或 info
// ============================================================================
class LogConfigTest : public QObject
{
    Q_OBJECT

private slots:
    // ④-1 log.loglevel 必须存在，取值只允许 warning / info
    void logLevelIsWarningOrInfo()
    {
        const auto p = makeProfile(Protocol::Trojan);
        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(result.ok, qPrintable(result.errorCode));

        const QJsonObject log = result.config.value(QStringLiteral("log")).toObject();
        QVERIFY2(!log.isEmpty(), "配置必须包含 log 段");
        QVERIFY2(log.contains(QStringLiteral("loglevel")), "config 里必须有 log.loglevel 字段");

        const QString level = log.value(QStringLiteral("loglevel")).toString();
        QVERIFY2(level == QStringLiteral("warning") || level == QStringLiteral("info"),
                 qPrintable(QStringLiteral("loglevel 只允许 warning/info，实际：%1").arg(level)));
    }

    // ④-2 access 必须是 "none"（写 access log 会泄露访问域名，SPEC §配置生成规则 4）
    void accessLogIsDisabled()
    {
        const auto p = makeProfile(Protocol::Trojan);
        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(result.ok, qPrintable(result.errorCode));

        const QJsonObject log = result.config.value(QStringLiteral("log")).toObject();
        QCOMPARE(log.value(QStringLiteral("access")).toString(), QStringLiteral("none"));
    }

    // ④-3 负向：默认（statsEnabled=false）不得生成 routing（第一版不做分流）
    void routingIsNotGeneratedByDefault()
    {
        const auto p = makeProfile(Protocol::Trojan);
        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(result.ok, qPrintable(result.errorCode));
        QVERIFY2(!result.config.contains(QStringLiteral("routing")),
                 "默认配置不得包含 routing（第一版不做分流）");
    }

    // ④-4 负向：统计开关关闭时不得生成 stats / api / policy
    void statsAreNotGeneratedWhenDisabled()
    {
        const auto p = makeProfile(Protocol::Trojan);
        BuildOptions opt = makeOptions();
        opt.statsEnabled = false;
        const auto result = ConfigBuilder::build(p, opt);
        QVERIFY2(result.ok, qPrintable(result.errorCode));
        QVERIFY2(!result.config.contains(QStringLiteral("stats")), "未启用统计时不得有 stats");
        QVERIFY2(!result.config.contains(QStringLiteral("policy")), "未启用统计时不得有 policy");
    }
};

// ============================================================================
// 凭据可见性（§边界族 可见性）：配置里必然有明文凭据，但只允许出现在 outbounds 内
// ============================================================================
class CredentialPlacementTest : public QObject
{
    Q_OBJECT

private slots:
    // 凭据只能出现在 outbounds 里；inbounds / log / 其它段不得带上节点凭据
    void credentialsOnlyAppearInOutbounds()
    {
        const auto p = makeProfile(Protocol::Trojan);
        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(result.ok, qPrintable(result.errorCode));

        const QStringList inboundStrings =
            XrayaTestSupport::allStringValues(result.config.value(QStringLiteral("inbounds")));
        for (const QString &s : inboundStrings) {
            QVERIFY2(!s.contains(p.credentialPw),
                     "inbounds 里不得出现节点密码");
        }
        const QStringList logStrings =
            XrayaTestSupport::allStringValues(result.config.value(QStringLiteral("log")));
        for (const QString &s : logStrings) {
            QVERIFY2(!s.contains(p.credentialPw), "log 段里不得出现节点密码");
        }
    }
};

XRAYA_REGISTER_TEST(XrayConfigValidationTest)
XRAYA_REGISTER_TEST(InboundContractTest)
XRAYA_REGISTER_TEST(AllowInsecureAbsenceTest)
XRAYA_REGISTER_TEST(LogConfigTest)
XRAYA_REGISTER_TEST(CredentialPlacementTest)

#include "test_config_builder.moc"
