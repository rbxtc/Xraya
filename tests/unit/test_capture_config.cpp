
#include "ConfigBuilder.h"
#include "Profile.h"
#include "support/CaptureMode.h"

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
#include <QJsonValue>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include <functional>

namespace {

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
    p.supported = true;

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
    opt.apiPort = 10085;
    opt.statsEnabled = false;
    return opt;
}

QJsonObject inboundByTag(const QJsonObject &config, const QString &tag)
{
    for (const QJsonValue &value : config.value(QStringLiteral("inbounds")).toArray()) {
        const QJsonObject inbound = value.toObject();
        if (inbound.value(QStringLiteral("tag")).toString() == tag)
            return inbound;
    }
    return {};
}

bool hasSockoptMarkRecursive(const QJsonValue &value)
{
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            if (it.key() == QLatin1String("sockopt") && it.value().isObject()
                && it.value().toObject().contains(QStringLiteral("mark"))) {
                return true;
            }
            if (hasSockoptMarkRecursive(it.value()))
                return true;
        }
        return false;
    }
    if (value.isArray()) {
        for (const QJsonValue &item : value.toArray()) {
            if (hasSockoptMarkRecursive(item))
                return true;
        }
    }
    return false;
}

bool hasSettingsTproxyRecursive(const QJsonValue &value, bool parentIsSettings = false)
{
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            if (parentIsSettings && it.key() == QLatin1String("tproxy"))
                return true;
            if (hasSettingsTproxyRecursive(it.value(),
                                           it.key() == QLatin1String("settings"))) {
                return true;
            }
        }
        return false;
    }
    if (value.isArray()) {
        for (const QJsonValue &item : value.toArray()) {
            if (hasSettingsTproxyRecursive(item, parentIsSettings))
                return true;
        }
    }
    return false;
}

bool hasDirectDnsUpstreamRule(const QJsonObject &config)
{
    for (const QJsonValue &value : config.value(QStringLiteral("routing")).toObject()
                                       .value(QStringLiteral("rules")).toArray()) {
        const QJsonObject rule = value.toObject();
        if (rule.value(QStringLiteral("port")).toString() == QLatin1String("53")
            && rule.value(QStringLiteral("outboundTag")).toString()
                == QLatin1String("direct")
            && !rule.contains(QStringLiteral("inboundTag"))) {
            return true;
        }
    }
    return false;
}

bool isStringArray(const QJsonValue &value)
{
    if (!value.isArray())
        return false;
    const QJsonArray array = value.toArray();
    if (array.isEmpty())
        return false;
    for (const QJsonValue &item : array) {
        if (!item.isString())
            return false;
    }
    return true;
}

bool isIpLiteral(const QString &text)
{
    QHostAddress address;
    return address.setAddress(text);
}

void verifySocksAndHttpPreserved(const QJsonObject &config)
{
    const QJsonObject socks = inboundByTag(config, QStringLiteral("socks"));
    const QJsonObject http = inboundByTag(config, QStringLiteral("http"));
    QVERIFY2(!socks.isEmpty(), "socks 入站必须保留");
    QVERIFY2(!http.isEmpty(), "http 入站必须保留");
    QCOMPARE(socks.value(QStringLiteral("protocol")).toString(), QStringLiteral("socks"));
    QCOMPARE(http.value(QStringLiteral("protocol")).toString(), QStringLiteral("http"));
    QCOMPARE(socks.value(QStringLiteral("port")).toInt(), 10808);
    QCOMPARE(http.value(QStringLiteral("port")).toInt(), 10809);
}

void verifyTransparentOutboundMarks(const QJsonObject &config, int expectedMark)
{
    const QJsonArray outbounds = config.value(QStringLiteral("outbounds")).toArray();
    QVERIFY2(outbounds.size() >= 3, "透明模式至少应有 proxy + direct + block 三条 outbound");

    int marked = 0;
    int blackholes = 0;
    bool sawFreedom = false;
    for (const QJsonValue &value : outbounds) {
        const QJsonObject outbound = value.toObject();
        const QString protocol = outbound.value(QStringLiteral("protocol")).toString();
        const QJsonObject sockopt = outbound.value(QStringLiteral("streamSettings"))
                                        .toObject()
                                        .value(QStringLiteral("sockopt"))
                                        .toObject();
        if (protocol == QLatin1String("blackhole")) {
            ++blackholes;
            QVERIFY2(!sockopt.contains(QStringLiteral("mark")),
                     "blackhole 不建连，不得注入 streamSettings.sockopt.mark");
            QVERIFY2(!hasSockoptMarkRecursive(value),
                     "blackhole outbound 子树内不得出现任何 sockopt.mark");
            continue;
        }
        if (protocol == QLatin1String("freedom"))
            sawFreedom = true;
        QVERIFY2(sockopt.contains(QStringLiteral("mark")),
                 qPrintable(QStringLiteral("outbound %1 缺少 sockopt.mark")
                                .arg(outbound.value(QStringLiteral("tag")).toString())));
        QVERIFY2(sockopt.value(QStringLiteral("mark")).isDouble(),
                 "sockopt.mark 必须是 JSON 数字");
        QCOMPARE(sockopt.value(QStringLiteral("mark")).toInt(), expectedMark);
        ++marked;
    }
    QCOMPARE(blackholes, 1);
    QVERIFY2(sawFreedom, "direct/freedom 出站必须存在且带 mark");
    QCOMPARE(marked, outbounds.size() - 1);
}

bool runXrayTest(const QJsonObject &config, QString *detail)
{
    QTemporaryDir dir;
    if (!dir.isValid()) {
        *detail = QStringLiteral("Failed to create temporary directory");
        return false;
    }
    const QString path = dir.filePath(QStringLiteral("capture-config.json"));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        *detail = QStringLiteral("Failed to write temporary config");
        return false;
    }
    file.write(QJsonDocument(config).toJson(QJsonDocument::Indented));
    file.close();

    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(xrayBinary(), { QStringLiteral("-test"), QStringLiteral("-c"), path });
    if (!process.waitForStarted(10000)) {
        *detail = QStringLiteral("xray failed to start (waitForStarted failed)");
        return false;
    }
    if (!process.waitForFinished(30000)) {
        process.kill();
        process.waitForFinished(5000);
        *detail = QStringLiteral("xray -test timed out after 30s");
        return false;
    }
    *detail = QString::fromUtf8(process.readAll());
    return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
}

} // namespace

class CaptureConfigStructureTest : public QObject
{
    Q_OBJECT

private slots:
    void tunConfigHasLockedJsonShape()
    {
        BuildOptions opt = makeOptions();
        opt.captureMode = ConfigBuilder::kCaptureModeTun;
        // TUN must ignore capturePort and mark (no transparent-port validation
        // and no mark injection).
        opt.capturePort = 70000;
        opt.mark = CaptureMode::kDefaultTproxyMark;
        opt.tunDevice = QStringLiteral("xraya-tun");
        opt.tunMtu = 1400;
        opt.tunGateway = QStringLiteral("198.18.0.1/15");
        opt.tunAutoSystemRoutingTable = { QStringLiteral("0.0.0.0/0"),
                                          QStringLiteral("::/0") };
        opt.tunOutboundsInterface = QStringLiteral("auto");
        opt.tunSystemDnsToGateway = true;

        const BuildResult result = ConfigBuilder::build(makeProfile(Protocol::Trojan), opt);
        QVERIFY2(result.ok, qPrintable(result.errorCode + QStringLiteral(": ")
                                           + result.errorDetail));
        QCOMPARE(result.capturePort, 0);

        const QJsonObject config = result.config;
        const QJsonObject tun = inboundByTag(config, QStringLiteral("tun-in"));
        QVERIFY2(!tun.isEmpty(), "TUN 模式必须生成 tag=tun-in 的入站");
        QCOMPARE(tun.value(QStringLiteral("protocol")).toString(), QStringLiteral("tun"));

        const QJsonObject settings = tun.value(QStringLiteral("settings")).toObject();
        QVERIFY2(isStringArray(settings.value(QStringLiteral("gateway"))),
                 "tun.settings.gateway 必须是非空字符串数组");
        QVERIFY2(isStringArray(settings.value(QStringLiteral("autoSystemRoutingTable"))),
                 "tun.settings.autoSystemRoutingTable 必须是非空字符串数组");
        QVERIFY2(settings.value(QStringLiteral("autoOutboundsInterface")).isString(),
                 "autoOutboundsInterface 必须是字符串");
        QCOMPARE(settings.value(QStringLiteral("autoOutboundsInterface")).toString(),
                 QStringLiteral("auto"));
        QVERIFY2(settings.value(QStringLiteral("autoRoute")).isBool(),
                 "autoRoute 必须是 JSON 布尔");
        QCOMPARE(settings.value(QStringLiteral("autoRoute")).toBool(), true);
        QVERIFY2(settings.value(QStringLiteral("autoSystemDnsToGateway")).isBool(),
                 "autoSystemDnsToGateway 必须是 JSON 布尔");
        QCOMPARE(settings.value(QStringLiteral("autoSystemDnsToGateway")).toBool(), true);
        QCOMPARE(settings.value(QStringLiteral("name")).toString(), QStringLiteral("xraya-tun"));
        QCOMPARE(settings.value(QStringLiteral("MTU")).toInt(), 1400);

        const QJsonValue dns = settings.value(QStringLiteral("dns"));
        QVERIFY2(isStringArray(dns), "tun.settings.dns 必须是非空字符串数组");
        for (const QJsonValue &entry : dns.toArray()) {
            QVERIFY2(isIpLiteral(entry.toString()),
                     qPrintable(QStringLiteral("TUN dns 只能是 IP 字面量：%1")
                                    .arg(entry.toString())));
        }
        bool sawDnsOutbound = false;
        for (const QJsonValue &value : config.value(QStringLiteral("outbounds")).toArray()) {
            const QJsonObject out = value.toObject();
            if (out.value(QStringLiteral("tag")).toString() == QLatin1String("dns-out")
                && out.value(QStringLiteral("protocol")).toString() == QLatin1String("dns")) {
                sawDnsOutbound = true;
            }
        }
        QVERIFY2(sawDnsOutbound,
                 "TUN autoSystemDnsToGateway must add a dns protocol outbound");
        bool sawDnsRule = false;
        for (const QJsonValue &value :
             config.value(QStringLiteral("routing")).toObject()
                 .value(QStringLiteral("rules")).toArray()) {
            const QJsonObject rule = value.toObject();
            if (rule.value(QStringLiteral("port")).toString() == QLatin1String("53")
                && rule.value(QStringLiteral("outboundTag")).toString()
                    == QLatin1String("dns-out")
                && rule.value(QStringLiteral("inboundTag")).toArray().contains(
                    QStringLiteral("tun-in"))) {
                sawDnsRule = true;
            }
        }
        QVERIFY2(sawDnsRule,
                 "TUN autoSystemDnsToGateway must route tun-in port 53 to dns-out");
        QVERIFY2(hasDirectDnsUpstreamRule(config),
                 "TUN DNS upstream lookups must be routed directly to avoid a proxy DNS loop");
        const QJsonObject topDns = config.value(QStringLiteral("dns")).toObject();
        const QJsonArray upstreams = topDns.value(QStringLiteral("servers")).toArray();
        QVERIFY2(!upstreams.isEmpty(),
                 "TUN autoSystemDnsToGateway must configure an independent DNS upstream");
        for (const QJsonValue &server : upstreams) {
            QVERIFY2(!server.toString().contains(QStringLiteral("127.0.0.1"))
                         && !server.toString().contains(QStringLiteral("localhost")),
                     "TUN DNS upstream must not point back to the system resolver");
        }

        verifySocksAndHttpPreserved(config);
        QVERIFY2(!hasSettingsTproxyRecursive(QJsonValue(config)),
                 "任何模式都不得出现 settings.tproxy");
        QVERIFY2(!hasSockoptMarkRecursive(QJsonValue(config)),
                 "TUN 模式不得出现任何 streamSettings.sockopt.mark");
    }

    void tunDnsTakeoverDropsLoopbackUpstreams()
    {
        BuildOptions opt = makeOptions();
        opt.captureMode = ConfigBuilder::kCaptureModeTun;
        opt.tunSystemDnsToGateway = true;
        opt.dnsEnabled = true;
        opt.dnsRemote = QStringLiteral("https://localhost/dns-query");
        opt.dnsDirect = QStringLiteral("127.0.0.53");

        const BuildResult result = ConfigBuilder::build(makeProfile(Protocol::Trojan), opt);
        QVERIFY2(result.ok, qPrintable(result.errorCode + QStringLiteral(": ")
                                           + result.errorDetail));
        const QJsonArray servers =
            result.config.value(QStringLiteral("dns")).toObject()
                .value(QStringLiteral("servers")).toArray();
        QVERIFY2(!servers.isEmpty(), "TUN DNS takeover must have a usable fallback upstream");
        for (const QJsonValue &server : servers) {
            const QString text = server.toString();
            QVERIFY2(!text.contains(QStringLiteral("127.0.0.53"))
                         && !text.contains(QStringLiteral("localhost")),
                     qPrintable(QStringLiteral("Loopback DNS upstream leaked into TUN config: %1")
                                    .arg(text)));
        }
    }

    void tunImplicitDnsRoutesForeignLookupsThroughProxy()
    {
        BuildOptions opt = makeOptions();
        opt.captureMode = ConfigBuilder::kCaptureModeTun;
        opt.routingMode = 1;
        opt.dnsEnabled = false;
        opt.dnsDirect = QStringLiteral("223.5.5.5");

        Profile profile = makeProfile(Protocol::Vless);
        profile.server = QStringLiteral("www.visa.co.jp");
        const BuildResult result = ConfigBuilder::build(profile, opt);
        QVERIFY2(result.ok, qPrintable(result.errorCode + QStringLiteral(": ")
                                           + result.errorDetail));

        const QJsonArray servers = result.config.value(QStringLiteral("dns")).toObject()
                                       .value(QStringLiteral("servers")).toArray();
        QVERIFY2(servers.size() >= 3,
                 "TUN implicit DNS must contain a node-host resolver and proxied resolvers");
        const QJsonObject nodeServer = servers.at(0).toObject();
        QCOMPARE(nodeServer.value(QStringLiteral("address")).toString(),
                 QStringLiteral("223.5.5.5"));
        QVERIFY2(nodeServer.value(QStringLiteral("domains")).toArray().contains(
                     QStringLiteral("full:www.visa.co.jp")),
                 "The proxy server hostname must resolve through the direct resolver");
        QCOMPARE(nodeServer.value(QStringLiteral("skipFallback")).toBool(), true);

        bool sawTcp808 = false;
        bool sawTcp804 = false;
        for (const QJsonValue &server : servers) {
            const QString text = server.toString();
            if (text == QLatin1String("tcp://8.8.8.8"))
                sawTcp808 = true;
            if (text == QLatin1String("tcp://8.8.4.4"))
                sawTcp804 = true;
        }
        QVERIFY2(sawTcp808 && sawTcp804,
                 "General TUN lookups must use TCP DNS through the proxy, not local ISP DNS");

        bool directNodeDns = false;
        bool proxyRemoteDns = false;
        const QJsonArray rules = result.config.value(QStringLiteral("routing")).toObject()
                                     .value(QStringLiteral("rules")).toArray();
        for (const QJsonValue &value : rules) {
            const QJsonObject rule = value.toObject();
            if (rule.value(QStringLiteral("port")).toString() != QLatin1String("53"))
                continue;
            const QString outbound = rule.value(QStringLiteral("outboundTag")).toString();
            const QJsonArray ips = rule.value(QStringLiteral("ip")).toArray();
            if (outbound == QLatin1String("direct")
                && ips.contains(QStringLiteral("223.5.5.5/32"))) {
                directNodeDns = true;
            }
            if (outbound == QLatin1String("proxy")
                && ips.contains(QStringLiteral("8.8.8.8/32"))) {
                proxyRemoteDns = true;
            }
        }
        QVERIFY2(directNodeDns,
                 "Node hostname DNS must stay direct to avoid a proxy resolution loop");
        QVERIFY2(proxyRemoteDns,
                 "Remote TCP DNS must be routed through the proxy");
    }

    void tproxyConfigHasLockedJsonShape_data()
    {
        QTest::addColumn<int>("protocol");
        QTest::newRow("trojan") << static_cast<int>(Protocol::Trojan);
        QTest::newRow("shadowsocks") << static_cast<int>(Protocol::Shadowsocks);
        QTest::newRow("hysteria2") << static_cast<int>(Protocol::Hysteria2);
    }

    void tproxyConfigHasLockedJsonShape()
    {
        QFETCH(int, protocol);
        BuildOptions opt = makeOptions();
        opt.captureMode = ConfigBuilder::kCaptureModeTproxy;
        opt.capturePort = 0;

        const BuildResult result =
            ConfigBuilder::build(makeProfile(static_cast<Protocol>(protocol)), opt);
        QVERIFY2(result.ok, qPrintable(result.errorCode + QStringLiteral(": ")
                                           + result.errorDetail));
        QCOMPARE(result.capturePort, 10810);

        const QJsonObject config = result.config;
        const QJsonObject inbound = inboundByTag(config, QStringLiteral("tproxy-in"));
        QVERIFY2(!inbound.isEmpty(), "TPROXY 模式必须生成 tag=tproxy-in 的入站");
        QCOMPARE(inbound.value(QStringLiteral("protocol")).toString(),
                 QStringLiteral("dokodemo-door"));
        QCOMPARE(inbound.value(QStringLiteral("listen")).toString(), QStringLiteral("0.0.0.0"));
        QCOMPARE(inbound.value(QStringLiteral("port")).toInt(), 10810);

        const QJsonObject settings = inbound.value(QStringLiteral("settings")).toObject();
        QCOMPARE(settings.size(), 2);
        QCOMPARE(settings.value(QStringLiteral("network")).toString(),
                 QStringLiteral("tcp,udp"));
        QVERIFY2(settings.value(QStringLiteral("followRedirect")).isBool(),
                 "followRedirect 必须是布尔");
        QCOMPARE(settings.value(QStringLiteral("followRedirect")).toBool(), true);
        QVERIFY2(!settings.contains(QStringLiteral("tproxy")),
                 "TPROXY 入站 settings 严禁包含 tproxy");

        const QJsonObject sockopt = inbound.value(QStringLiteral("streamSettings"))
                                        .toObject()
                                        .value(QStringLiteral("sockopt"))
                                        .toObject();
        QCOMPARE(sockopt.value(QStringLiteral("tproxy")).toString(),
                 QStringLiteral("tproxy"));
        QCOMPARE(sockopt.value(QStringLiteral("mark")).toInt(), CaptureMode::kDefaultMark);

        verifySocksAndHttpPreserved(config);
        verifyTransparentOutboundMarks(config, CaptureMode::kDefaultMark);
        QVERIFY2(hasDirectDnsUpstreamRule(config),
                 "TPROXY must route Xray DNS upstream lookups directly");
        QVERIFY2(!config.value(QStringLiteral("dns")).toObject()
                      .value(QStringLiteral("servers")).toArray().isEmpty(),
                 "TPROXY must configure an independent DNS upstream");
        QVERIFY2(!hasSettingsTproxyRecursive(QJsonValue(config)),
                 "TPROXY 配置不得出现 settings.tproxy");
    }

    void redirectConfigHasLockedJsonShape_data()
    {
        QTest::addColumn<int>("protocol");
        QTest::newRow("trojan") << static_cast<int>(Protocol::Trojan);
        QTest::newRow("shadowsocks") << static_cast<int>(Protocol::Shadowsocks);
        QTest::newRow("hysteria2") << static_cast<int>(Protocol::Hysteria2);
    }

    void redirectConfigHasLockedJsonShape()
    {
        QFETCH(int, protocol);
        BuildOptions opt = makeOptions();
        opt.captureMode = ConfigBuilder::kCaptureModeRedirect;
        opt.capturePort = 0;

        const BuildResult result =
            ConfigBuilder::build(makeProfile(static_cast<Protocol>(protocol)), opt);
        QVERIFY2(result.ok, qPrintable(result.errorCode + QStringLiteral(": ")
                                           + result.errorDetail));
        QCOMPARE(result.capturePort, 10810);

        const QJsonObject config = result.config;
        const QJsonObject inbound = inboundByTag(config, QStringLiteral("redirect-in"));
        QVERIFY2(!inbound.isEmpty(), "REDIRECT 模式必须生成 tag=redirect-in 的入站");
        QCOMPARE(inbound.value(QStringLiteral("protocol")).toString(),
                 QStringLiteral("dokodemo-door"));
        QCOMPARE(inbound.value(QStringLiteral("listen")).toString(), QStringLiteral("0.0.0.0"));
        QCOMPARE(inbound.value(QStringLiteral("port")).toInt(), 10810);

        const QJsonObject settings = inbound.value(QStringLiteral("settings")).toObject();
        QCOMPARE(settings.size(), 2);
        const QString network = settings.value(QStringLiteral("network")).toString();
        QCOMPARE(network, QStringLiteral("tcp"));
        QVERIFY2(!network.contains(QStringLiteral("udp")),
                 "REDIRECT settings.network 绝不能包含 udp");
        QVERIFY2(settings.value(QStringLiteral("followRedirect")).isBool(),
                 "followRedirect 必须是布尔");
        QCOMPARE(settings.value(QStringLiteral("followRedirect")).toBool(), true);
        QVERIFY2(!settings.contains(QStringLiteral("tproxy")),
                 "REDIRECT 入站 settings 严禁包含 tproxy");

        const QJsonObject sockopt = inbound.value(QStringLiteral("streamSettings"))
                                        .toObject()
                                        .value(QStringLiteral("sockopt"))
                                        .toObject();
        QCOMPARE(sockopt.value(QStringLiteral("tproxy")).toString(),
                 QStringLiteral("redirect"));

        verifySocksAndHttpPreserved(config);
        verifyTransparentOutboundMarks(config, CaptureMode::kDefaultMark);
        QVERIFY2(hasDirectDnsUpstreamRule(config),
                 "REDIRECT must route Xray DNS upstream lookups directly");
        QVERIFY2(!config.value(QStringLiteral("dns")).toObject()
                      .value(QStringLiteral("servers")).toArray().isEmpty(),
                 "REDIRECT must configure an independent DNS upstream");
        QVERIFY2(!hasSettingsTproxyRecursive(QJsonValue(config)),
                 "REDIRECT 配置不得出现 settings.tproxy");
    }

    void localAndSystemProxyConfigsAreIdenticalAndMarkFree()
    {
        BuildOptions local = makeOptions();
        local.captureMode = ConfigBuilder::kCaptureModeLocalOnly;
        BuildOptions system = makeOptions();
        system.captureMode = ConfigBuilder::kCaptureModeSystemProxy;

        const BuildResult a = ConfigBuilder::build(makeProfile(Protocol::Trojan), local);
        const BuildResult b = ConfigBuilder::build(makeProfile(Protocol::Trojan), system);
        QVERIFY2(a.ok, qPrintable(a.errorCode + a.errorDetail));
        QVERIFY2(b.ok, qPrintable(b.errorCode + b.errorDetail));
        QCOMPARE(a.config, b.config);
        QCOMPARE(a.capturePort, 0);
        QCOMPARE(b.capturePort, 0);
        QVERIFY2(!hasSockoptMarkRecursive(QJsonValue(a.config)),
                 "模式 0/1 不得出现 sockopt.mark");
        QVERIFY2(!hasSettingsTproxyRecursive(QJsonValue(a.config)),
                 "模式 0/1 不得出现 settings.tproxy");

        const QJsonArray inbounds = a.config.value(QStringLiteral("inbounds")).toArray();
        QCOMPARE(inbounds.size(), 2);
        verifySocksAndHttpPreserved(a.config);
    }

    void explicitDnsConfigRoutesUpstreamDirectly()
    {
        BuildOptions opt = makeOptions();
        opt.routingMode = 1;
        opt.dnsEnabled = true;
        opt.dnsRemote.clear();
        opt.dnsDirect = QStringLiteral("223.5.5.5");

        const BuildResult result = ConfigBuilder::build(makeProfile(Protocol::Vless), opt);
        QVERIFY2(result.ok, qPrintable(result.errorCode + QStringLiteral(": ")
                                           + result.errorDetail));
        QVERIFY2(!result.config.value(QStringLiteral("dns")).toObject()
                      .value(QStringLiteral("servers")).toArray().isEmpty(),
                 "explicit DNS config must emit dns.servers");
        QVERIFY2(hasDirectDnsUpstreamRule(result.config),
                 "explicit DNS upstream queries must route direct, not through the proxy");
    }
};

class CaptureConfigValidationTest : public QObject
{
    Q_OBJECT

private slots:
    void capturePortAutoAlgorithmWrapsAndSkipsLocalPorts_data()
    {
        QTest::addColumn<int>("socks");
        QTest::addColumn<int>("http");
        QTest::addColumn<int>("api");
        QTest::addColumn<int>("explicitPort");
        QTest::addColumn<int>("expected");

        QTest::newRow("default") << 10808 << 10809 << 10085 << 0 << 10810;
        QTest::newRow("wrap-65535-to-1024") << 10808 << 65535 << 10085 << 0 << 1024;
        QTest::newRow("wrap-skips-socks-and-api") << 1024 << 65535 << 1025 << 0 << 1026;
        QTest::newRow("skips-three-local-ports") << 11001 << 11000 << 11002 << 0 << 11003;
        QTest::newRow("explicit-port") << 10808 << 10809 << 10085 << 25000 << 25000;
    }

    void capturePortAutoAlgorithmWrapsAndSkipsLocalPorts()
    {
        QFETCH(int, socks);
        QFETCH(int, http);
        QFETCH(int, api);
        QFETCH(int, explicitPort);
        QFETCH(int, expected);

        BuildOptions builderOptions = makeOptions();
        builderOptions.socksPort = socks;
        builderOptions.httpPort = http;
        builderOptions.apiPort = api;
        builderOptions.capturePort = explicitPort;
        QCOMPARE(ConfigBuilder::effectiveCapturePort(builderOptions), expected);

        CaptureMode::Options modeOptions;
        modeOptions.socksPort = socks;
        modeOptions.httpPort = http;
        modeOptions.apiPort = api;
        modeOptions.capturePort = explicitPort;
        QCOMPARE(CaptureMode::effectiveCapturePort(modeOptions), expected);

        for (const int captureMode : { ConfigBuilder::kCaptureModeTproxy,
                                       ConfigBuilder::kCaptureModeRedirect }) {
            BuildOptions opt = builderOptions;
            opt.captureMode = captureMode;
            const BuildResult result = ConfigBuilder::build(makeProfile(Protocol::Trojan), opt);
            QVERIFY2(result.ok, qPrintable(result.errorCode + QStringLiteral(": ")
                                               + result.errorDetail));
            QCOMPARE(result.capturePort, expected);
            const QString tag = captureMode == ConfigBuilder::kCaptureModeTproxy
                                    ? QStringLiteral("tproxy-in")
                                    : QStringLiteral("redirect-in");
            QCOMPARE(inboundByTag(result.config, tag).value(QStringLiteral("port")).toInt(),
                     expected);
        }
    }

    void explicitBadOrConflictingCapturePortReturns026()
    {
        const QList<int> badPorts = { -1, 65536 };
        for (const int captureMode : { ConfigBuilder::kCaptureModeTproxy,
                                       ConfigBuilder::kCaptureModeRedirect }) {
            for (const int port : badPorts) {
                BuildOptions opt = makeOptions();
                opt.captureMode = captureMode;
                opt.capturePort = port;
                const BuildResult r = ConfigBuilder::build(makeProfile(Protocol::Trojan), opt);
                QVERIFY2(!r.ok, qPrintable(QStringLiteral("capturePort=%1 应失败").arg(port)));
                QCOMPARE(r.errorCode, QString::fromLatin1(ConfigBuilder::kCodeCapture026));
                QVERIFY2(r.config.isEmpty(), "失败时不得返回半成品配置");
            }
            for (const int conflict : { 10808, 10809, 10085 }) {
                BuildOptions opt = makeOptions();
                opt.captureMode = captureMode;
                opt.capturePort = conflict;
                const BuildResult r = ConfigBuilder::build(makeProfile(Protocol::Trojan), opt);
                QVERIFY2(!r.ok, qPrintable(QStringLiteral("capturePort=%1 冲突应失败")
                                               .arg(conflict)));
                QCOMPARE(r.errorCode, QString::fromLatin1(ConfigBuilder::kCodeCapture026));
            }
        }
    }

    void invalidCaptureModeAndMarkReturn026()
    {
        for (const int mode : { -1, 5 }) {
            BuildOptions opt = makeOptions();
            opt.captureMode = mode;
            const BuildResult r = ConfigBuilder::build(makeProfile(Protocol::Trojan), opt);
            QVERIFY2(!r.ok, "越界 captureMode 必须失败");
            QCOMPARE(r.errorCode, QString::fromLatin1(ConfigBuilder::kCodeCapture026));
        }
        for (const int mark : { 0, -1, CaptureMode::kDefaultTproxyMark }) {
            BuildOptions opt = makeOptions();
            opt.captureMode = ConfigBuilder::kCaptureModeTproxy;
            opt.mark = mark;
            const BuildResult r = ConfigBuilder::build(makeProfile(Protocol::Trojan), opt);
            QVERIFY2(!r.ok, qPrintable(QStringLiteral("mark=%1 必须失败").arg(mark)));
            QCOMPARE(r.errorCode, QString::fromLatin1(ConfigBuilder::kCodeCapture026));
        }
    }

    void invalidTunParametersReturn026()
    {
        auto expectFail = [](const QString &label, const std::function<void(BuildOptions &)> &mutate) {
            BuildOptions opt = makeOptions();
            opt.captureMode = ConfigBuilder::kCaptureModeTun;
            mutate(opt);
            const BuildResult r = ConfigBuilder::build(makeProfile(Protocol::Trojan), opt);
            QVERIFY2(!r.ok, qPrintable(label + QStringLiteral(" 必须被拒绝")));
            QCOMPARE(r.errorCode, QString::fromLatin1(ConfigBuilder::kCodeCapture026));
        };

        for (const QString &device : { QStringLiteral("."), QStringLiteral(".."),
                                       QStringLiteral("abcdefghijklmnop"),
                                       QStringLiteral("xraya-tun;rm -rf /"),
                                       QStringLiteral("eth 0"), QStringLiteral("tun\nin") }) {
            expectFail(QStringLiteral("tunDevice=%1").arg(device),
                       [device](BuildOptions &opt) { opt.tunDevice = device; });
        }
        for (const int mtu : { 575, 9001 }) {
            expectFail(QStringLiteral("tunMtu=%1").arg(mtu),
                       [mtu](BuildOptions &opt) { opt.tunMtu = mtu; });
        }
        expectFail(QStringLiteral("empty routing table"), [](BuildOptions &opt) {
            opt.tunAutoSystemRoutingTable.clear();
        });
        for (const QString &gateway : { QStringLiteral("not-a-cidr"),
                                        QStringLiteral("198.18.0.1/33"),
                                        QStringLiteral("198.18.0.1;rm -rf /"),
                                        QString() }) {
            expectFail(QStringLiteral("gateway=%1").arg(gateway),
                       [gateway](BuildOptions &opt) { opt.tunGateway = gateway; });
        }
        expectFail(QStringLiteral("bad routing table entry"), [](BuildOptions &opt) {
            opt.tunAutoSystemRoutingTable = { QStringLiteral("0.0.0.0/0"),
                                              QStringLiteral("bad;route") };
        });
        for (const QString &iface : { QStringLiteral("eth 0"),
                                      QStringLiteral("xraya-tun;rm -rf /"),
                                      QStringLiteral("tun\nin"),
                                      QStringLiteral("abcdefghijklmnop") }) {
            expectFail(QStringLiteral("tunOutboundsInterface=%1").arg(iface),
                       [iface](BuildOptions &opt) { opt.tunOutboundsInterface = iface; });
        }

        BuildOptions boundary = makeOptions();
        boundary.captureMode = ConfigBuilder::kCaptureModeTun;
        boundary.tunMtu = 576;
        QVERIFY2(ConfigBuilder::build(makeProfile(Protocol::Trojan), boundary).ok,
                 "MTU=576 是合法边界");
        boundary.tunMtu = 9000;
        QVERIFY2(ConfigBuilder::build(makeProfile(Protocol::Trojan), boundary).ok,
                 "MTU=9000 是合法边界");
    }
};

class CaptureConfigXrayTest : public QObject
{
    Q_OBJECT

private slots:
    void generatedCaptureConfigsPassRealXrayTest()
    {
        if (!QFileInfo::exists(xrayBinary())) {
            QSKIP("环境里没有 /usr/bin/xray，跳过真实内核校验（结构断言由其他用例覆盖）");
        }

        for (const int captureMode : { ConfigBuilder::kCaptureModeTun,
                                       ConfigBuilder::kCaptureModeTproxy,
                                       ConfigBuilder::kCaptureModeRedirect }) {
            BuildOptions opt = makeOptions();
            opt.captureMode = captureMode;
            opt.capturePort = 0;
            const BuildResult result = ConfigBuilder::build(makeProfile(Protocol::Trojan), opt);
            QVERIFY2(result.ok, qPrintable(QStringLiteral("mode %1 生成失败：%2 %3")
                                               .arg(captureMode)
                                               .arg(result.errorCode, result.errorDetail)));

            QString detail;
            QVERIFY2(runXrayTest(result.config, &detail),
                     qPrintable(QStringLiteral("mode %1 未通过 xray -test：\n%2")
                                    .arg(captureMode)
                                    .arg(detail)));
        }
    }
};

XRAYA_REGISTER_TEST(CaptureConfigStructureTest)
XRAYA_REGISTER_TEST(CaptureConfigValidationTest)
XRAYA_REGISTER_TEST(CaptureConfigXrayTest)

#include "test_capture_config.moc"
