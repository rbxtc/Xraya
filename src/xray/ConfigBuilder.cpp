#include "ConfigBuilder.h"

#include <QByteArray>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonValue>
#include <QTcpServer>

#include <algorithm>
#include <initializer_list>
#include <optional>

namespace {

constexpr char kCodeProto010[] = "XE-NODE-PROTO-010";
constexpr char kCodeField011[] = "XE-NODE-FIELD-011";
constexpr char kCodeValue012[] = "XE-NODE-VALUE-012";
constexpr char kCodePort024[] = "XE-CORE-PORT-024";

constexpr char kTagSocks[] = "socks";
constexpr char kTagHttp[] = "http";
constexpr char kTagApiIn[] = "api-in";
constexpr char kTagApi[] = "api";
constexpr char kTagDirect[] = "direct";
constexpr char kTagBlock[] = "block";
constexpr char kOutboundTag[] = "proxy";
constexpr char kListenAddr[] = "127.0.0.1";

constexpr const char *kXhttpModes[] = {"auto", "packet-up", "stream-up", "stream-one"};

constexpr const char *kFlows[] = {"xtls-rprx-vision", "xtls-rprx-vision-udp443"};

bool isPortInRange(int port)
{
    return port >= 1 && port <= ConfigBuilder::kMaxLocalPort;
}

BuildResult fail(const char *code, const QString &detail)
{
    BuildResult r;
    r.ok = false;
    r.errorCode = QString::fromLatin1(code);
    r.errorDetail = detail;
    return r;
}

bool realityTransportAllowed(Transport t)
{
    return t == Transport::Tcp || t == Transport::Grpc || t == Transport::Xhttp;
}

bool isAddressAllowedWithoutTls(const QString &address)
{
    const QString addr = address.trimmed().toLower();
    if (addr.isEmpty()) {
        return false;
    }

    static const char *kSpecialUseTlds[] = {
        "localhost", "local", "lan", "test", "invalid", "internal", "example"
    };
    const int lastDot = addr.lastIndexOf(QLatin1Char('.'));
    if (lastDot >= 0) {
        const QString tld = addr.mid(lastDot + 1);
        for (const char *allowed : kSpecialUseTlds) {
            if (tld == QLatin1String(allowed)) {
                return true;
            }
        }
        return false;
    }

    if (addr == QLatin1String("localhost") || addr == QLatin1String("local")
        || addr == QLatin1String("lan")) {
        return true;
    }

    QHostAddress ip;
    if (!ip.setAddress(addr)) {
        return false;
    }
    if (ip.isLoopback() || ip.isLinkLocal() || ip.isSiteLocal()) {
        return true;
    }
    if (ip.protocol() == QAbstractSocket::IPv6Protocol) {
        const Q_IPV6ADDR v6 = ip.toIPv6Address();
        if ((v6[0] & 0xfe) == 0xfc) {
            return true;
        }
    }
    return false;
}

QString effectiveSni(const Profile &p)
{
    if (!p.sni.trimmed().isEmpty()) {
        return p.sni;
    }
    if (!p.wsHost.trimmed().isEmpty()) {
        return p.wsHost;
    }
    return p.server;
}

QString effectivePathOrRoot(const Profile &p)
{
    const QString path = p.effectivePath();
    return path.isEmpty() ? QStringLiteral("/") : path;
}

QJsonObject buildSniffing()
{
    QJsonObject sniffing;
    sniffing.insert(QStringLiteral("enabled"), true);
    sniffing.insert(QStringLiteral("destOverride"),
                    QJsonArray{QStringLiteral("http"), QStringLiteral("tls"),
                               QStringLiteral("quic")});
    sniffing.insert(QStringLiteral("routeOnly"), true);
    return sniffing;
}

QJsonArray buildInbounds(const BuildOptions &opt)
{
    QJsonArray inbounds;
    const QString listen = opt.allowLan ? QStringLiteral("0.0.0.0")
                                        : QString::fromLatin1(kListenAddr);

    QJsonObject socks;
    socks.insert(QStringLiteral("tag"), QString::fromLatin1(kTagSocks));
    socks.insert(QStringLiteral("protocol"), QStringLiteral("socks"));
    socks.insert(QStringLiteral("listen"), listen);
    socks.insert(QStringLiteral("port"), opt.socksPort);
    socks.insert(QStringLiteral("sniffing"), buildSniffing());
    QJsonObject socksSettings;
    socksSettings.insert(QStringLiteral("udp"), true);
    socks.insert(QStringLiteral("settings"), socksSettings);
    inbounds.append(socks);

    QJsonObject http;
    http.insert(QStringLiteral("tag"), QString::fromLatin1(kTagHttp));
    http.insert(QStringLiteral("protocol"), QStringLiteral("http"));
    http.insert(QStringLiteral("listen"), listen);
    http.insert(QStringLiteral("port"), opt.httpPort);
    http.insert(QStringLiteral("sniffing"), buildSniffing());
    inbounds.append(http);

    if (opt.statsEnabled) {
        QJsonObject api;
        api.insert(QStringLiteral("tag"), QString::fromLatin1(kTagApiIn));
        api.insert(QStringLiteral("protocol"), QStringLiteral("dokodemo-door"));
        api.insert(QStringLiteral("listen"), QString::fromLatin1(kListenAddr));
        api.insert(QStringLiteral("port"), opt.apiPort);
        QJsonObject apiSettings;
        apiSettings.insert(QStringLiteral("address"), QString::fromLatin1(kListenAddr));
        api.insert(QStringLiteral("settings"), apiSettings);
        inbounds.append(api);
    }

    return inbounds;
}

QJsonObject buildSocksOutbound(const Profile &p)
{
    QJsonObject server;
    server.insert(QStringLiteral("address"), p.server);
    server.insert(QStringLiteral("port"), p.port);
    if (!p.credentialId.trimmed().isEmpty() || !p.credentialPw.isEmpty()) {
        QJsonObject user;
        user.insert(QStringLiteral("user"), p.credentialId);
        user.insert(QStringLiteral("pass"), p.credentialPw);
        server.insert(QStringLiteral("users"), QJsonArray{user});
    }
    QJsonObject settings;
    settings.insert(QStringLiteral("servers"), QJsonArray{server});
    QJsonObject out;
    out.insert(QStringLiteral("tag"), QString::fromLatin1(kOutboundTag));
    out.insert(QStringLiteral("protocol"), QStringLiteral("socks"));
    out.insert(QStringLiteral("settings"), settings);
    return out;
}

QJsonObject buildHttpOutbound(const Profile &p)
{
    QJsonObject server;
    server.insert(QStringLiteral("address"), p.server);
    server.insert(QStringLiteral("port"), p.port);
    if (!p.credentialId.trimmed().isEmpty() || !p.credentialPw.isEmpty()) {
        QJsonObject user;
        user.insert(QStringLiteral("user"), p.credentialId);
        user.insert(QStringLiteral("pass"), p.credentialPw);
        server.insert(QStringLiteral("users"), QJsonArray{user});
    }
    QJsonObject settings;
    settings.insert(QStringLiteral("servers"), QJsonArray{server});
    QJsonObject out;
    out.insert(QStringLiteral("tag"), QString::fromLatin1(kOutboundTag));
    out.insert(QStringLiteral("protocol"), QStringLiteral("http"));
    out.insert(QStringLiteral("settings"), settings);
    return out;
}

QJsonObject buildTlsSettings(const Profile &p)
{
    QJsonObject tls;
    const QString sni = effectiveSni(p);
    if (!sni.isEmpty()) {
        tls.insert(QStringLiteral("serverName"), sni);
    }
    if (!p.alpn.isEmpty()) {
        tls.insert(QStringLiteral("alpn"), QJsonArray::fromStringList(p.alpn));
    }
    if (!p.fingerprint.isEmpty()) {
        tls.insert(QStringLiteral("fingerprint"), p.fingerprint);
    }
    if (!p.echConfigList.isEmpty()) {
        tls.insert(QStringLiteral("echConfigList"), p.echConfigList);
    }
    return tls;
}

QJsonObject buildRealitySettings(const Profile &p)
{
    QJsonObject reality;
    reality.insert(QStringLiteral("serverName"), effectiveSni(p));
    if (!p.fingerprint.isEmpty()) {
        reality.insert(QStringLiteral("fingerprint"), p.fingerprint);
    }
    reality.insert(QString::fromLatin1(ConfigBuilder::kRealityPubKeyField), p.publicKey);
    if (!p.shortId.isEmpty()) {
        reality.insert(QStringLiteral("shortId"), p.shortId);
    }
    reality.insert(QStringLiteral("spiderX"),
                   p.spiderX.isEmpty() ? QStringLiteral("/") : p.spiderX);
    return reality;
}

std::expected<QJsonObject, BuildResult> buildStreamSettings(const Profile &p)
{
    QJsonObject stream;

    switch (p.transport) {
    case Transport::Tcp:
        stream.insert(QStringLiteral("network"), QString::fromLatin1(ConfigBuilder::kNetworkTcp));
        break;
    case Transport::Ws: {
        stream.insert(QStringLiteral("network"), QStringLiteral("ws"));
        QJsonObject ws;
        ws.insert(QStringLiteral("path"), effectivePathOrRoot(p));
        if (!p.wsHost.isEmpty()) {
            QJsonObject headers;
            headers.insert(QStringLiteral("Host"), p.wsHost);
            ws.insert(QStringLiteral("headers"), headers);
        }
        stream.insert(QStringLiteral("wsSettings"), ws);
        break;
    }
    case Transport::Grpc: {
        stream.insert(QStringLiteral("network"), QStringLiteral("grpc"));
        QJsonObject grpc;
        grpc.insert(QStringLiteral("serviceName"), p.grpcServiceName);
        if (p.grpcMultiMode) {
            grpc.insert(QStringLiteral("multiMode"), true);
        }
        stream.insert(QStringLiteral("grpcSettings"), grpc);
        break;
    }
    case Transport::Xhttp: {
        stream.insert(QStringLiteral("network"), QStringLiteral("xhttp"));
        const QString mode = p.xhttpMode.isEmpty() ? QStringLiteral("auto") : p.xhttpMode;
        bool modeOk = false;
        for (const char *allowed : kXhttpModes) {
            if (mode == QLatin1String(allowed)) {
                modeOk = true;
                break;
            }
        }
        if (!modeOk) {
            return std::unexpected(fail(
                kCodeValue012,
                QStringLiteral("xhttp 的 mode 取值非法：\"%1\"（只允许 auto / packet-up / "
                               "stream-up / stream-one，且区分大小写）")
                    .arg(mode)));
        }
        QJsonObject xhttp;
        xhttp.insert(QStringLiteral("mode"), mode);
        xhttp.insert(QStringLiteral("path"), effectivePathOrRoot(p));
        if (!p.effectiveHost().isEmpty()) {
            xhttp.insert(QStringLiteral("host"), p.effectiveHost());
        }
        if (!p.xhttpExtra.isEmpty()) {
            xhttp.insert(QStringLiteral("extra"), p.xhttpExtra);
        }
        stream.insert(QStringLiteral("xhttpSettings"), xhttp);
        break;
    }
    case Transport::HttpUpgrade: {
        stream.insert(QStringLiteral("network"), QStringLiteral("httpupgrade"));
        QJsonObject hu;
        hu.insert(QStringLiteral("path"), effectivePathOrRoot(p));
        if (!p.effectiveHost().isEmpty()) {
            hu.insert(QStringLiteral("host"), p.effectiveHost());
        }
        stream.insert(QStringLiteral("httpUpgradeSettings"), hu);
        break;
    }
    case Transport::Hysteria:
        return std::unexpected(fail(
            kCodeValue012,
            QStringLiteral("hysteria 传输只能用于 hysteria2 协议，不能用于 %1")
                .arg(protocolDisplayName(p.protocol))));
    }

    // —— security ——
    switch (p.security) {
    case Security::None:
        break;
    case Security::Tls:
        stream.insert(QStringLiteral("security"), QStringLiteral("tls"));
        stream.insert(QStringLiteral("tlsSettings"), buildTlsSettings(p));
        break;
    case Security::Reality:
        if (!realityTransportAllowed(p.transport)) {
            return std::unexpected(fail(
                kCodeValue012,
                QStringLiteral("REALITY 仅支持 tcp/grpc/xhttp 传输，当前为 %1（内核报 "
                               "REALITY only supports RAW, XHTTP and gRPC）")
                    .arg(transportName(p.transport))));
        }
        stream.insert(QStringLiteral("security"), QStringLiteral("reality"));
        stream.insert(QStringLiteral("realitySettings"), buildRealitySettings(p));
        break;
    }

    return stream;
}

QJsonObject buildVmess(const Profile &p)
{
    QJsonObject user;
    user.insert(QStringLiteral("id"), p.credentialId);
    user.insert(QStringLiteral("alterId"), 0);
    user.insert(QStringLiteral("security"),
                p.encryption.isEmpty() ? QStringLiteral("auto") : p.encryption);

    QJsonObject vnext;
    vnext.insert(QStringLiteral("address"), p.server);
    vnext.insert(QStringLiteral("port"), p.port);
    vnext.insert(QStringLiteral("users"), QJsonArray{user});

    QJsonObject settings;
    settings.insert(QStringLiteral("vnext"), QJsonArray{vnext});

    QJsonObject out;
    out.insert(QStringLiteral("tag"), QString::fromLatin1(kOutboundTag));
    out.insert(QStringLiteral("protocol"), QStringLiteral("vmess"));
    out.insert(QStringLiteral("settings"), settings);
    return out;
}

QJsonObject buildVless(const Profile &p)
{
    QJsonObject user;
    user.insert(QStringLiteral("id"), p.credentialId);
    user.insert(QStringLiteral("encryption"), QStringLiteral("none"));
    if (!p.flow.isEmpty()) {
        user.insert(QStringLiteral("flow"), p.flow);
    }

    QJsonObject vnext;
    vnext.insert(QStringLiteral("address"), p.server);
    vnext.insert(QStringLiteral("port"), p.port);
    vnext.insert(QStringLiteral("users"), QJsonArray{user});

    QJsonObject settings;
    settings.insert(QStringLiteral("vnext"), QJsonArray{vnext});

    QJsonObject out;
    out.insert(QStringLiteral("tag"), QString::fromLatin1(kOutboundTag));
    out.insert(QStringLiteral("protocol"), QStringLiteral("vless"));
    out.insert(QStringLiteral("settings"), settings);
    return out;
}

QJsonObject buildTrojan(const Profile &p)
{
    QJsonObject server;
    server.insert(QStringLiteral("address"), p.server);
    server.insert(QStringLiteral("port"), p.port);
    server.insert(QStringLiteral("password"), p.credentialPw);

    QJsonObject settings;
    settings.insert(QStringLiteral("servers"), QJsonArray{server});

    QJsonObject out;
    out.insert(QStringLiteral("tag"), QString::fromLatin1(kOutboundTag));
    out.insert(QStringLiteral("protocol"), QStringLiteral("trojan"));
    out.insert(QStringLiteral("settings"), settings);
    return out;
}

QJsonObject buildShadowsocks(const Profile &p)
{
    QJsonObject server;
    server.insert(QStringLiteral("address"), p.server);
    server.insert(QStringLiteral("port"), p.port);
    server.insert(QStringLiteral("method"), p.ssMethod);
    server.insert(QStringLiteral("password"), p.credentialPw);

    QJsonObject settings;
    settings.insert(QStringLiteral("servers"), QJsonArray{server});

    QJsonObject out;
    out.insert(QStringLiteral("tag"), QString::fromLatin1(kOutboundTag));
    out.insert(QStringLiteral("protocol"), QStringLiteral("shadowsocks"));
    out.insert(QStringLiteral("settings"), settings);
    return out;
}

QJsonObject buildHysteria2(const Profile &p)
{
    QJsonObject settings;
    settings.insert(QStringLiteral("version"), 2);
    settings.insert(QStringLiteral("address"), p.server);
    settings.insert(QStringLiteral("port"), p.port);

    QJsonObject hysteria;
    hysteria.insert(QStringLiteral("version"), 2);
    hysteria.insert(QStringLiteral("auth"), p.credentialPw);

    QJsonObject stream;
    stream.insert(QStringLiteral("network"), transportName(Transport::Hysteria));
    stream.insert(QStringLiteral("hysteriaSettings"), hysteria);
    stream.insert(QStringLiteral("security"), QStringLiteral("tls"));
    stream.insert(QStringLiteral("tlsSettings"), buildTlsSettings(p));

    QJsonObject out;
    out.insert(QStringLiteral("tag"), QString::fromLatin1(kOutboundTag));
    out.insert(QStringLiteral("protocol"), QStringLiteral("hysteria"));
    out.insert(QStringLiteral("settings"), settings);
    out.insert(QStringLiteral("streamSettings"), stream);
    return out;
}

std::optional<BuildResult> validateProfileForBuild(const Profile &p)
{
    if (!isKernelSupported(p.protocol)) {
        const QString scheme = p.unsupportedScheme.isEmpty()
                                   ? protocolDisplayName(p.protocol)
                                   : p.unsupportedScheme;
        return fail(kCodeProto010,
                    QStringLiteral("不支持的协议：%1（Xray 内核不支持，无法生成配置）").arg(scheme));
    }
    if (p.server.trimmed().isEmpty()) {
        return fail(kCodeField011, QStringLiteral("缺少服务器地址（server 为空）"));
    }
    if (!isPortInRange(p.port)) {
        return fail(kCodeValue012,
                    QStringLiteral("服务器端口越界：%1（必须 1..65535）").arg(p.port));
    }

    switch (p.protocol) {
    case Protocol::Vmess:
    case Protocol::Vless:
        if (p.credentialId.trimmed().isEmpty()) {
            return fail(kCodeField011, QStringLiteral("缺少 uuid（credentialId 为空）"));
        }
        break;
    case Protocol::Trojan:
    case Protocol::Hysteria2:
        if (p.credentialPw.isEmpty()) {
            return fail(kCodeField011, QStringLiteral("缺少密码（credentialPw 为空）"));
        }
        break;
    case Protocol::Shadowsocks:
        if (p.credentialPw.isEmpty()) {
            return fail(kCodeField011, QStringLiteral("缺少密码（credentialPw 为空）"));
        }
        if (p.ssMethod.isEmpty()) {
            return fail(kCodeField011, QStringLiteral("缺少加密方式（ssMethod 为空）"));
        }
        break;
    default:
        break;
    }

    if (p.protocol == Protocol::Vless && !p.flow.isEmpty()) {
        bool flowOk = false;
        for (const char *allowed : kFlows) {
            if (p.flow == QLatin1String(allowed)) {
                flowOk = true;
                break;
            }
        }
        if (!flowOk) {
            return fail(kCodeValue012,
                        QStringLiteral("vless 的 flow 取值非法：\"%1\"（只允许 "
                                       "xtls-rprx-vision / xtls-rprx-vision-udp443）")
                            .arg(p.flow));
        }
    }

    if (p.security == Security::Reality) {
        if (p.publicKey.trimmed().isEmpty()) {
            return fail(kCodeField011,
                        QStringLiteral("REALITY 缺少公钥（publicKey 为空，URI 里是 pbk）"));
        }
        if (!realityTransportAllowed(p.transport)) {
            return fail(kCodeValue012,
                        QStringLiteral("REALITY 仅支持 tcp/grpc/xhttp 传输，当前为 %1"
                                       "（内核报 REALITY only supports RAW, XHTTP and gRPC）")
                            .arg(transportName(p.transport)));
        }
    }

    return std::nullopt;
}

} // namespace

namespace ConfigBuilder {

int pickLocalPort(int preferred, int maxTries)
{
    if (preferred < 1 || preferred > kMaxLocalPort) {
        return -1;
    }
    if (maxTries < 1) {
        return -1;
    }

    for (int i = 0; i < maxTries; ++i) {
        const int port = preferred + i;
        if (port > kMaxLocalPort) {
            return -1;
        }
        QTcpServer probe;
        if (probe.listen(QHostAddress::LocalHost, static_cast<quint16>(port))) {
            probe.close();
            return port;
        }
    }
    return -1;
}

bool pickPortPair(int socksBase, int httpBase,
                  int *socksPort, int *httpPort, QString *errorCode)
{
    if (socksPort == nullptr || httpPort == nullptr) {
        if (errorCode != nullptr) {
            *errorCode = QString::fromLatin1(kCodePort024);
        }
        return false;
    }

    const int socks = pickLocalPort(socksBase, kMaxPortTries);
    if (socks < 0) {
        if (errorCode != nullptr) {
            *errorCode = QString::fromLatin1(kCodePort024);
        }
        return false;
    }

    int http = -1;
    int startOffset = 0;
    if (httpBase <= socks && socks < httpBase + kMaxPortTries) {
        startOffset = socks - httpBase + 1;
    }
    for (int i = startOffset; i < kMaxPortTries; ++i) {
        const int candidate = httpBase + i;
        if (candidate > kMaxLocalPort) {
            break;
        }
        if (candidate == socks) {
            continue;
        }
        QTcpServer probe;
        if (probe.listen(QHostAddress::LocalHost, static_cast<quint16>(candidate))) {
            probe.close();
            http = candidate;
            break;
        }
    }

    if (http < 0) {
        if (errorCode != nullptr) {
            *errorCode = QString::fromLatin1(kCodePort024);
        }
        return false;
    }

    *socksPort = socks;
    *httpPort = http;
    if (errorCode != nullptr) {
        errorCode->clear();
    }
    return true;
}

std::expected<std::pair<int, int>, QString> pickPortPair(int socksBase, int httpBase)
{
    int socks = 0;
    int http = 0;
    QString code;
    if (!pickPortPair(socksBase, httpBase, &socks, &http, &code)) {
        return std::unexpected(code.isEmpty() ? QString::fromLatin1(kCodePort024) : code);
    }
    return std::make_pair(socks, http);
}

BuildResult build(const Profile &p, const BuildOptions &opt)
{
    if (!isPortInRange(opt.socksPort)) {
        return fail(kCodePort024,
                    QStringLiteral("本地 socks 端口越界：%1（必须 1..65535）").arg(opt.socksPort));
    }
    if (!isPortInRange(opt.httpPort)) {
        return fail(kCodePort024,
                    QStringLiteral("本地 http 端口越界：%1（必须 1..65535）").arg(opt.httpPort));
    }
    if (opt.statsEnabled && !isPortInRange(opt.apiPort)) {
        return fail(kCodePort024,
                    QStringLiteral("本地 API 端口越界：%1（必须 1..65535）").arg(opt.apiPort));
    }
    if (opt.socksPort == opt.httpPort) {
        return fail(kCodePort024, QStringLiteral("本地 socks 与 http 端口不能相同：%1")
                                      .arg(opt.socksPort));
    }

    if (auto bad = validateProfileForBuild(p)) {
        return *bad;
    }

    BuildResult result;
    result.ok = true;

    if (opt.allowInsecure) {
        result.warnings << QStringLiteral(
            "[不支持] 当前 Xray 内核已移除 allowInsecure，该开关不会生效；"
            "请改用有效证书，或使用 pinnedPeerCertSha256 / verifyPeerCertByName。");
    }
    if (p.protocol == Protocol::Vmess && p.alterId > 0) {
        result.warnings << QStringLiteral(
            "[降级] alterId>0 的老 vmess 节点已按 AEAD(alterId=0) 生成");
    }
    if ((p.security == Security::Tls || p.security == Security::Reality)
        && p.sni.trimmed().isEmpty()) {
        result.warnings << QStringLiteral("[回落] 节点未提供 SNI，已用 %1 作为 serverName")
                               .arg(effectiveSni(p));
    }
    if (p.protocol == Protocol::Hysteria2 && p.transport != Transport::Hysteria) {
        result.warnings << QStringLiteral("[修正] hysteria2 的传输已强制为 hysteria");
    }
    if ((p.protocol == Protocol::Vless || p.protocol == Protocol::Trojan)
        && p.security == Security::None && !isAddressAllowedWithoutTls(p.server)) {
        result.warnings
            << QStringLiteral("[受限] Xray 内核不允许 %1 在无 TLS 时连接公网地址（%2），"
                              "`-test` 会以退出码 23 拒绝。请确认该节点是否本来就该是 "
                              "tls/reality。")
                   .arg(protocolDisplayName(p.protocol), p.server);
    }

    QJsonObject log;
    log.insert(QStringLiteral("loglevel"), QStringLiteral("warning"));
    log.insert(QStringLiteral("access"), QStringLiteral("none"));
    result.config.insert(QStringLiteral("log"), log);

    if (opt.statsEnabled) {
        QJsonObject api;
        api.insert(QStringLiteral("tag"), QString::fromLatin1(kTagApi));
        api.insert(QStringLiteral("services"),
                   QJsonArray{QStringLiteral("HandlerService"), QStringLiteral("StatsService")});
        result.config.insert(QStringLiteral("api"), api);

        result.config.insert(QStringLiteral("stats"), QJsonObject());

        QJsonObject system;
        system.insert(QStringLiteral("statsInboundUplink"), true);
        system.insert(QStringLiteral("statsInboundDownlink"), true);
        system.insert(QStringLiteral("statsOutboundUplink"), true);
        system.insert(QStringLiteral("statsOutboundDownlink"), true);
        QJsonObject policy;
        policy.insert(QStringLiteral("system"), system);
        result.config.insert(QStringLiteral("policy"), policy);
    }

    result.config.insert(QStringLiteral("inbounds"), buildInbounds(opt));

    QJsonObject outbound;
    switch (p.protocol) {
    case Protocol::Vmess:
        outbound = buildVmess(p);
        break;
    case Protocol::Vless:
        outbound = buildVless(p);
        break;
    case Protocol::Trojan:
        outbound = buildTrojan(p);
        break;
    case Protocol::Shadowsocks:
        outbound = buildShadowsocks(p);
        break;
    case Protocol::Hysteria2:
        outbound = buildHysteria2(p);
        break;
    case Protocol::Socks:
        outbound = buildSocksOutbound(p);
        break;
    case Protocol::Http:
        outbound = buildHttpOutbound(p);
        break;
    case Protocol::Tuic:
    case Protocol::Unsupported:
        return fail(kCodeProto010, QStringLiteral("不支持的协议：%1")
                                       .arg(protocolDisplayName(p.protocol)));
    }

    if (p.protocol != Protocol::Shadowsocks) {
        if (p.protocol == Protocol::Hysteria2) {
        } else {
            auto stream = buildStreamSettings(p);
            if (!stream) {
                return stream.error();
            }
            outbound.insert(QStringLiteral("streamSettings"), *stream);
        }
    }
    if (opt.muxEnabled) {
        QJsonObject mux;
        mux.insert(QStringLiteral("enabled"), true);
        mux.insert(QStringLiteral("concurrency"), 8);
        outbound.insert(QStringLiteral("mux"), mux);
    }

    QJsonObject direct;
    direct.insert(QStringLiteral("tag"), QString::fromLatin1(kTagDirect));
    direct.insert(QStringLiteral("protocol"), QStringLiteral("freedom"));
    direct.insert(QStringLiteral("settings"), QJsonObject());

    QJsonObject block;
    block.insert(QStringLiteral("tag"), QString::fromLatin1(kTagBlock));
    block.insert(QStringLiteral("protocol"), QStringLiteral("blackhole"));
    block.insert(QStringLiteral("settings"), QJsonObject());

    QJsonArray outbounds;
    if (opt.routingMode == 2) {
        outbounds = QJsonArray{direct, outbound, block};
    } else {
        outbounds = QJsonArray{outbound, direct, block};
    }
    result.config.insert(QStringLiteral("outbounds"), outbounds);

    // —— routing / DNS ——
    QJsonArray rules;
    if (opt.statsEnabled) {
        QJsonObject apiRule;
        apiRule.insert(QStringLiteral("type"), QStringLiteral("field"));
        apiRule.insert(QStringLiteral("inboundTag"),
                       QJsonArray{QString::fromLatin1(kTagApiIn)});
        apiRule.insert(QStringLiteral("outboundTag"), QString::fromLatin1(kTagApi));
        rules.append(apiRule);
    }
    if (opt.adBlockEnabled && (opt.routingMode == 0 || opt.routingMode == 3)) {
        QJsonObject adsRule;
        adsRule.insert(QStringLiteral("type"), QStringLiteral("field"));
        adsRule.insert(QStringLiteral("domain"),
                       QJsonArray{QStringLiteral("geosite:category-ads-all")});
        adsRule.insert(QStringLiteral("outboundTag"), QString::fromLatin1(kTagBlock));
        rules.append(adsRule);
    }
    if (opt.routingMode == 0 || opt.routingMode == 3) {
        for (const RoutingRule &custom : std::as_const(opt.customRules)) {
            if (!custom.enabled || custom.value.trimmed().isEmpty())
                continue;
            QJsonObject rule;
            rule.insert(QStringLiteral("type"), QStringLiteral("field"));
            switch (custom.kind) {
            case RoutingRuleKind::DomainSuffix:
                rule.insert(QStringLiteral("domain"),
                            QJsonArray{QStringLiteral("domain:%1").arg(custom.value.trimmed())});
                break;
            case RoutingRuleKind::DomainKeyword:
                rule.insert(QStringLiteral("domain"),
                            QJsonArray{QStringLiteral("keyword:%1").arg(custom.value.trimmed())});
                break;
            case RoutingRuleKind::IpCidr:
                rule.insert(QStringLiteral("ip"),
                            QJsonArray{custom.value.trimmed()});
                break;
            case RoutingRuleKind::Port:
                rule.insert(QStringLiteral("port"), custom.value.trimmed());
                break;
            case RoutingRuleKind::GeoSite:
                rule.insert(QStringLiteral("domain"),
                            QJsonArray{QStringLiteral("geosite:%1")
                                           .arg(custom.value.trimmed())});
                break;
            case RoutingRuleKind::GeoIp:
                rule.insert(QStringLiteral("ip"),
                            QJsonArray{QStringLiteral("geoip:%1")
                                           .arg(custom.value.trimmed())});
                break;
            }
            rule.insert(QStringLiteral("outboundTag"), RoutingRule::targetKey(custom.target));
            rules.append(rule);
        }

        if (opt.routingMode == 0) {
            QJsonObject privateRule;
            privateRule.insert(QStringLiteral("type"), QStringLiteral("field"));
            privateRule.insert(QStringLiteral("ip"),
                               QJsonArray{QStringLiteral("geoip:private")});
            privateRule.insert(QStringLiteral("outboundTag"),
                               QString::fromLatin1(kTagDirect));
            rules.append(privateRule);
        }

        if (opt.geoAssetsAvailable && opt.routingMode == 0) {
            QJsonObject cnDomainRule;
            cnDomainRule.insert(QStringLiteral("type"), QStringLiteral("field"));
            cnDomainRule.insert(QStringLiteral("domain"),
                                QJsonArray{QStringLiteral("geosite:cn")});
            cnDomainRule.insert(QStringLiteral("outboundTag"),
                                QString::fromLatin1(kTagDirect));
            rules.append(cnDomainRule);

            QJsonObject cnIpRule;
            cnIpRule.insert(QStringLiteral("type"), QStringLiteral("field"));
            cnIpRule.insert(QStringLiteral("ip"), QJsonArray{QStringLiteral("geoip:cn")});
            cnIpRule.insert(QStringLiteral("outboundTag"), QString::fromLatin1(kTagDirect));
            rules.append(cnIpRule);
        }
    }
    if (!rules.isEmpty() || opt.routingMode == 0 || opt.routingMode == 3) {
        QJsonObject routing;
        routing.insert(QStringLiteral("rules"), rules);
        QString strategy = QStringLiteral("AsIs");
        if (opt.routingMode == 0 || opt.routingMode == 3) {
            switch (opt.dnsStrategy) {
            case 2: strategy = QStringLiteral("IPOnDemand"); break;
            case 1: strategy = QStringLiteral("IPIfNonMatch"); break;
            default: strategy = QStringLiteral("AsIs"); break;
            }
        }
        routing.insert(QStringLiteral("domainStrategy"), strategy);
        result.config.insert(QStringLiteral("routing"), routing);
    }

    if (opt.dnsEnabled) {
        QJsonObject dns;
        QJsonArray servers;
        if (!opt.dnsRemote.trimmed().isEmpty()) {
            servers.append(opt.dnsRemote.trimmed());
        }
        if (!opt.dnsDirect.trimmed().isEmpty()) {
            servers.append(opt.dnsDirect.trimmed());
        }
        dns.insert(QStringLiteral("servers"), servers);
        dns.insert(QStringLiteral("queryStrategy"), QStringLiteral("UseIP"));
        result.config.insert(QStringLiteral("dns"), dns);
    }

    const QJsonArray inbounds = result.config.value(QStringLiteral("inbounds")).toArray();
    for (const QJsonValue &v : inbounds) {
        const QJsonObject in = v.toObject();
        const QJsonValue portValue = in.value(QStringLiteral("port"));
        const int port = portValue.toInt();
        if (!portValue.isDouble() || !isPortInRange(port)) {
            return fail(kCodePort024,
                        QStringLiteral("生成的 inbound 端口越界：%1（必须 1..65535）").arg(port));
        }
    }

    result.ok = true;
    return result;
}

} // namespace ConfigBuilder
