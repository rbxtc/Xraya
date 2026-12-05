
#include "Profile.h"
#include "ConfigBuilder.h"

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
    return proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0;
}

#define ASSERT_KEY_ABSENT(config, keyName)                                             \
    do {                                                                               \
        QVERIFY2(!jsonContainsKey(QJsonValue(config), QStringLiteral(keyName)),         \
                 qPrintable(QStringLiteral("配置里不得出现 %1 字段（Xray 26.x 已移除，"  \
                                           "出现即导致 -test 失败）")                    \
                                .arg(QStringLiteral(keyName))));                       \
    } while (false)

} // namespace

class XrayConfigValidationTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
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

    void vmessAlterIdIsAlwaysZero()
    {
        Profile p = makeProfile(Protocol::Vmess);
        p.alterId = 64;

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

    void unsupportedProtocolIsRejected()
    {
        const auto p = makeProfile(Protocol::Tuic);
        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(!result.ok, "tuic 不得生成配置（内核不支持）");
        QCOMPARE(result.errorCode, QStringLiteral("XE-NODE-PROTO-010"));
        QVERIFY2(result.config.isEmpty(), "失败时不得返回半成品配置");
    }

    void emptyServerIsRejected()
    {
        Profile p = makeProfile(Protocol::Trojan);
        p.server.clear();
        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(!result.ok, "server 为空必须拒绝生成");
    }

    void outOfRangePortIsRejected()
    {
        Profile p = makeProfile(Protocol::Trojan);
        p.port = 70000;
        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(!result.ok, "端口越界必须拒绝生成");
    }
};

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
            QVERIFY2(in.value(QStringLiteral("listen")).toString()
                         != QStringLiteral("0.0.0.0"),
                     "inbound 不得绑 0.0.0.0");
        }
        QVERIFY2(protocols.contains(QStringLiteral("socks")), "必须有一条 socks inbound");
        QVERIFY2(protocols.contains(QStringLiteral("http")), "必须有一条 http inbound");
    }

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

    void outOfRangeInboundPortIsRejected()
    {
        const auto p = makeProfile(Protocol::Trojan);
        BuildOptions opt = makeOptions();
        opt.socksPort = 0;
        const auto result = ConfigBuilder::build(p, opt);
        QVERIFY2(!result.ok, "socksPort=0 必须拒绝生成");
    }

    void pickLocalPortReturnsUsablePort()
    {
        const int port = ConfigBuilder::pickLocalPort(10808);
        QVERIFY2(port > 0, "端口探测必须返回一个可用端口");
        QVERIFY2(port >= 10808 && port < 10808 + 20,
                 qPrintable(QStringLiteral("探测范围必须是 base..base+19，实际 %1").arg(port)));
    }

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
        ASSERT_KEY_ABSENT(result.config, "pinnedPeerCertSha256");
        ASSERT_KEY_ABSENT(result.config, "verifyPeerCertByName");
    }

    void tlsSettingsKeysAreWhitelisted()
    {
        const auto p = makeProfile(Protocol::Vless);
        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(result.ok, qPrintable(result.errorCode));

        const QJsonObject out = result.config.value(QStringLiteral("outbounds"))
                                    .toArray().first().toObject();
        const QJsonObject stream = out.value(QStringLiteral("streamSettings")).toObject();
        const QJsonObject reality = stream.value(QStringLiteral("realitySettings")).toObject();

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

class LogConfigTest : public QObject
{
    Q_OBJECT

private slots:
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

    void accessLogIsDisabled()
    {
        const auto p = makeProfile(Protocol::Trojan);
        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(result.ok, qPrintable(result.errorCode));

        const QJsonObject log = result.config.value(QStringLiteral("log")).toObject();
        QCOMPARE(log.value(QStringLiteral("access")).toString(), QStringLiteral("none"));
    }

    void routingIsGeneratedForRulesMode()
    {
        const auto p = makeProfile(Protocol::Trojan);
        const auto result = ConfigBuilder::build(p, makeOptions());
        QVERIFY2(result.ok, qPrintable(result.errorCode));
        const QJsonObject routing =
            result.config.value(QStringLiteral("routing")).toObject();
        QVERIFY2(!routing.isEmpty(), "规则分流模式必须生成 routing");
        const QJsonArray rules = routing.value(QStringLiteral("rules")).toArray();
        QVERIFY(!rules.isEmpty());
        bool hasPrivate = false;
        for (const QJsonValue &value : rules) {
            const QJsonArray ips = value.toObject().value(QStringLiteral("ip")).toArray();
            for (const QJsonValue &ip : ips) {
                if (ip.toString() == QStringLiteral("geoip:private"))
                    hasPrivate = true;
            }
        }
        QVERIFY2(hasPrivate, "规则分流必须包含 geoip:private → direct");
        const QJsonArray outbounds =
            result.config.value(QStringLiteral("outbounds")).toArray();
        QCOMPARE(outbounds.first().toObject().value(QStringLiteral("tag")).toString(),
                 QStringLiteral("proxy"));
    }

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

class CredentialPlacementTest : public QObject
{
    Q_OBJECT

private slots:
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

class ProxyRoutingContractTest : public QObject
{
    Q_OBJECT

private slots:
    void socksAndHttpOutbounds()
    {
        for (Protocol protocol : {Protocol::Socks, Protocol::Http}) {
            Profile p = makeProfile(Protocol::Trojan);
            p.protocol = protocol;
            p.credentialId = QStringLiteral("user");
            p.credentialPw = QStringLiteral("pass");
            const auto result = ConfigBuilder::build(p, makeOptions());
            QVERIFY2(result.ok, qPrintable(result.errorCode + result.errorDetail));
            const QJsonObject out = result.config.value(QStringLiteral("outbounds"))
                                        .toArray()
                                        .first()
                                        .toObject();
            QCOMPARE(out.value(QStringLiteral("tag")).toString(), QStringLiteral("proxy"));
            QCOMPARE(out.value(QStringLiteral("protocol")).toString(),
                     protocol == Protocol::Socks ? QStringLiteral("socks")
                                                 : QStringLiteral("http"));
            const QJsonObject server = out.value(QStringLiteral("settings"))
                                           .toObject()
                                           .value(QStringLiteral("servers"))
                                           .toArray()
                                           .first()
                                           .toObject();
            QCOMPARE(server.value(QStringLiteral("address")).toString(), p.server);
            QCOMPARE(server.value(QStringLiteral("port")).toInt(), p.port);
            QString detail;
            QVERIFY2(runXrayTest(result.config, &detail),
                     qPrintable(QStringLiteral("xray -test 未通过：%1").arg(detail)));
        }
    }

    void sniffingAndAllowLan()
    {
        const auto p = makeProfile(Protocol::Trojan);
        BuildOptions lan = makeOptions();
        lan.allowLan = true;
        const auto result = ConfigBuilder::build(p, lan);
        QVERIFY2(result.ok, qPrintable(result.errorCode));
        const QJsonArray inbounds =
            result.config.value(QStringLiteral("inbounds")).toArray();
        QVERIFY(inbounds.size() >= 2);
        for (const QJsonValue &value : inbounds) {
            const QJsonObject in = value.toObject();
            QCOMPARE(in.value(QStringLiteral("listen")).toString(), QStringLiteral("0.0.0.0"));
            const QJsonObject sniff = in.value(QStringLiteral("sniffing")).toObject();
            QVERIFY2(sniff.value(QStringLiteral("enabled")).toBool(),
                     "socks/http inbound 必须开启 sniffing");
            QCOMPARE(sniff.value(QStringLiteral("routeOnly")).toBool(), true);
        }
    }

    void routingModesAndGeo()
    {
        const auto p = makeProfile(Protocol::Trojan);
        BuildOptions geo = makeOptions();
        geo.geoAssetsAvailable = true;
        const auto rulesGeo = ConfigBuilder::build(p, geo);
        QVERIFY2(rulesGeo.ok, qPrintable(rulesGeo.errorCode));
        const QJsonArray rules = rulesGeo.config.value(QStringLiteral("routing"))
                                     .toObject()
                                     .value(QStringLiteral("rules"))
                                     .toArray();
        bool hasGeoSite = false;
        for (const QJsonValue &value : rules) {
            const QJsonArray domains =
                value.toObject().value(QStringLiteral("domain")).toArray();
            for (const QJsonValue &domain : domains) {
                if (domain.toString() == QStringLiteral("geosite:cn"))
                    hasGeoSite = true;
            }
        }
        QVERIFY2(hasGeoSite, "Geo 资源就绪时规则分流应包含 geosite:cn");

        BuildOptions direct = makeOptions();
        direct.routingMode = 2;
        const auto directResult = ConfigBuilder::build(p, direct);
        QVERIFY2(directResult.ok, qPrintable(directResult.errorCode));
        QCOMPARE(directResult.config.value(QStringLiteral("outbounds"))
                     .toArray()
                     .first()
                     .toObject()
                     .value(QStringLiteral("tag"))
                     .toString(),
                 QStringLiteral("direct"));
    }

    void customRoutingRules()
    {
        const auto p = makeProfile(Protocol::Trojan);
        BuildOptions opt = makeOptions();
        RoutingRule domain;
        domain.kind = RoutingRuleKind::DomainSuffix;
        domain.value = QStringLiteral("example.com");
        domain.target = RoutingRuleTarget::Block;
        RoutingRule cidr;
        cidr.kind = RoutingRuleKind::IpCidr;
        cidr.value = QStringLiteral("10.0.0.0/8");
        cidr.target = RoutingRuleTarget::Direct;
        RoutingRule disabled;
        disabled.kind = RoutingRuleKind::Port;
        disabled.value = QStringLiteral("443");
        disabled.enabled = false;
        opt.customRules = {domain, cidr, disabled};

        const auto result = ConfigBuilder::build(p, opt);
        QVERIFY2(result.ok, qPrintable(result.errorCode + result.errorDetail));
        const QJsonArray rules = result.config.value(QStringLiteral("routing"))
                                     .toObject()
                                     .value(QStringLiteral("rules"))
                                     .toArray();
        QVERIFY(rules.size() >= 3);
        const QJsonObject first = rules.at(0).toObject();
        QCOMPARE(first.value(QStringLiteral("outboundTag")).toString(),
                 QStringLiteral("block"));
        QCOMPARE(first.value(QStringLiteral("domain")).toArray().first().toString(),
                 QStringLiteral("domain:example.com"));
        const QJsonObject second = rules.at(1).toObject();
        QCOMPARE(second.value(QStringLiteral("outboundTag")).toString(),
                 QStringLiteral("direct"));
        QCOMPARE(second.value(QStringLiteral("ip")).toArray().first().toString(),
                 QStringLiteral("10.0.0.0/8"));
        for (const QJsonValue &value : rules) {
            const QJsonObject rule = value.toObject();
            QVERIFY(rule.value(QStringLiteral("port")).toString() != QStringLiteral("443"));
        }
        QCOMPARE(rules.at(2).toObject().value(QStringLiteral("ip")).toArray().first().toString(),
                 QStringLiteral("geoip:private"));
        QString detail;
        QVERIFY2(runXrayTest(result.config, &detail),
                 qPrintable(QStringLiteral("自定义路由规则未通过 -test：%1").arg(detail)));

        BuildOptions proxyMode = opt;
        proxyMode.routingMode = 1;
        const auto proxyResult = ConfigBuilder::build(p, proxyMode);
        QVERIFY(proxyResult.ok);
        const QJsonArray proxyRules = proxyResult.config.value(QStringLiteral("routing"))
                                          .toObject()
                                          .value(QStringLiteral("rules"))
                                          .toArray();
        for (const QJsonValue &value : proxyRules) {
            QVERIFY(value.toObject().value(QStringLiteral("domain")).toArray().isEmpty());
        }
    }

    void allowInsecureOptIn()
    {
        const auto p = makeProfile(Protocol::Trojan);
        BuildOptions opt = makeOptions();
        opt.allowInsecure = true;
        const auto result = ConfigBuilder::build(p, opt);
        QVERIFY2(result.ok, qPrintable(result.errorCode + result.errorDetail));
        const QJsonObject out = result.config.value(QStringLiteral("outbounds"))
                                    .toArray()
                                    .first()
                                    .toObject();
        const QJsonObject tls = out.value(QStringLiteral("streamSettings"))
                                    .toObject()
                                    .value(QStringLiteral("tlsSettings"))
                                    .toObject();
        QVERIFY(!tls.contains(QStringLiteral("allowInsecure")));
        bool warned = false;
        for (const QString &warning : result.warnings) {
            if (warning.contains(QStringLiteral("allowInsecure"))
                && warning.contains(QStringLiteral("已移除"))) {
                warned = true;
            }
        }
        QVERIFY2(warned, "allowInsecure 不生效时必须给出明确 warning");
        QString detail;
        QVERIFY2(runXrayTest(result.config, &detail),
                 qPrintable(QStringLiteral("配置未通过 -test：%1").arg(detail)));
    }

    void dnsAndMux()
    {
        const auto p = makeProfile(Protocol::Trojan);
        BuildOptions opt = makeOptions();
        opt.dnsEnabled = true;
        opt.muxEnabled = true;
        const auto result = ConfigBuilder::build(p, opt);
        QVERIFY2(result.ok, qPrintable(result.errorCode));
        const QJsonObject dns = result.config.value(QStringLiteral("dns")).toObject();
        QVERIFY2(!dns.value(QStringLiteral("servers")).toArray().isEmpty(),
                 "启用安全 DNS 时必须生成 dns.servers");
        const QJsonObject out = result.config.value(QStringLiteral("outbounds"))
                                    .toArray()
                                    .first()
                                    .toObject();
        QVERIFY2(out.value(QStringLiteral("mux")).toObject()
                     .value(QStringLiteral("enabled"))
                     .toBool(),
                 "启用 Mux 时出站必须带 mux.enabled=true");
    }
};

class RoutingPageRuleContractTest : public QObject
{
    Q_OBJECT

private slots:
    void adBlockRuleIsInjectedFirst()
    {
        const auto p = makeProfile(Protocol::Trojan);
        BuildOptions opt = makeOptions();
        RoutingRule custom;
        custom.kind = RoutingRuleKind::DomainSuffix;
        custom.value = QStringLiteral("openai.com");
        custom.target = RoutingRuleTarget::Proxy;
        opt.customRules = {custom};
        opt.adBlockEnabled = true;

        const auto result = ConfigBuilder::build(p, opt);
        QVERIFY2(result.ok, qPrintable(result.errorCode + result.errorDetail));
        const QJsonArray rules = result.config.value(QStringLiteral("routing"))
                                     .toObject()
                                     .value(QStringLiteral("rules"))
                                     .toArray();
        QVERIFY(rules.size() >= 3);
        const QJsonObject first = rules.at(0).toObject();
        QCOMPARE(first.value(QStringLiteral("outboundTag")).toString(), QStringLiteral("block"));
        QCOMPARE(first.value(QStringLiteral("domain")).toArray().first().toString(),
                 QStringLiteral("geosite:category-ads-all"));
        QCOMPARE(rules.at(1).toObject().value(QStringLiteral("domain")).toArray().first().toString(),
                 QStringLiteral("domain:openai.com"));
    }

    void customOnlyModeSkipsBuiltInBypass()
    {
        const auto p = makeProfile(Protocol::Trojan);
        BuildOptions opt = makeOptions();
        opt.routingMode = 3;
        RoutingRule custom;
        custom.kind = RoutingRuleKind::DomainKeyword;
        custom.value = QStringLiteral("example");
        custom.target = RoutingRuleTarget::Direct;
        opt.customRules = {custom};

        const auto result = ConfigBuilder::build(p, opt);
        QVERIFY2(result.ok, qPrintable(result.errorCode + result.errorDetail));
        const QJsonArray rules = result.config.value(QStringLiteral("routing"))
                                     .toObject()
                                     .value(QStringLiteral("rules"))
                                     .toArray();
        QCOMPARE(rules.size(), 1);
        QCOMPARE(rules.at(0).toObject().value(QStringLiteral("domain")).toArray().first().toString(),
                 QStringLiteral("keyword:example"));
    }

    void dnsStrategyMapsToDomainStrategy()
    {
        const auto p = makeProfile(Protocol::Trojan);
        const struct { int value; const char *expected; } cases[] = {
            {0, "AsIs"}, {1, "IPIfNonMatch"}, {2, "IPOnDemand"},
        };
        for (const auto &entry : cases) {
            BuildOptions opt = makeOptions();
            opt.dnsStrategy = entry.value;
            const auto result = ConfigBuilder::build(p, opt);
            QVERIFY2(result.ok, qPrintable(result.errorCode + result.errorDetail));
            QCOMPARE(result.config.value(QStringLiteral("routing"))
                         .toObject()
                         .value(QStringLiteral("domainStrategy"))
                         .toString(),
                     QString::fromLatin1(entry.expected));
        }
    }
};

XRAYA_REGISTER_TEST(RoutingPageRuleContractTest)
XRAYA_REGISTER_TEST(XrayConfigValidationTest)
XRAYA_REGISTER_TEST(InboundContractTest)
XRAYA_REGISTER_TEST(AllowInsecureAbsenceTest)
XRAYA_REGISTER_TEST(LogConfigTest)
XRAYA_REGISTER_TEST(CredentialPlacementTest)
XRAYA_REGISTER_TEST(ProxyRoutingContractTest)

#include "test_config_builder.moc"
