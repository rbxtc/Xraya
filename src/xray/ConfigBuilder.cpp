#include "ConfigBuilder.h"

#include <QByteArray>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonValue>
#include <QTcpServer>

#include <algorithm>
#include <initializer_list>
#include <optional>

// ============================================================================
// 文件内部实现（不导出）
// ============================================================================

namespace {

// —— 错误码（SPEC §错误码表，禁止新增码；这里只做集中定义，防止拼写漂移）——
constexpr char kCodeProto010[] = "XE-NODE-PROTO-010";  // 内核不支持的协议
constexpr char kCodeField011[] = "XE-NODE-FIELD-011";  // 必填字段缺失
constexpr char kCodeValue012[] = "XE-NODE-VALUE-012";  // 字段取值非法
constexpr char kCodePort024[] = "XE-CORE-PORT-024";    // 本地端口不可用

// —— inbound tag（CONTRACT §5.2 逐字：socks / http）——
// 这两个字符串**不是随便取的**：T17 的流量统计按
// `inbound>>>socks>>>traffic>>>uplink|downlink` 取数（§5.6），
// 改这里会让统计面板永远显示 0。
constexpr char kTagSocks[] = "socks";
constexpr char kTagHttp[] = "http";
constexpr char kTagApiIn[] = "api-in";
constexpr char kTagApi[] = "api";
constexpr char kOutboundTag[] = "proxy";
constexpr char kListenAddr[] = "127.0.0.1";

// xhttp 的 mode 白名单（【实测】区分大小写，AUTO 报 unsupported mode）。
constexpr const char *kXhttpModes[] = {"auto", "packet-up", "stream-up", "stream-one"};

// vless 的 flow 白名单（【实测】只有两个值合法，且区分大小写）。
constexpr const char *kFlows[] = {"xtls-rprx-vision", "xtls-rprx-vision-udp443"};

bool isPortInRange(int port)
{
    return port >= 1 && port <= ConfigBuilder::kMaxLocalPort;
}

// 统一构造失败结果：config 必须留空（半成品配置比没有配置更危险）。
BuildResult fail(const char *code, const QString &detail)
{
    BuildResult r;
    r.ok = false;
    r.errorCode = QString::fromLatin1(code);
    r.errorDetail = detail;
    return r;
}

// reality 的约束维度是**传输**不是协议（§5.4 唯一收敛点）。
// 与 Profile.cpp 的同名判断保持同一语义（那边是匿名 namespace 内的，
// 这里不引用它，避免跨 TU 依赖）。
bool realityTransportAllowed(Transport t)
{
    return t == Transport::Tcp || t == Transport::Grpc || t == Transport::Xhttp;
}

// ----------------------------------------------------------------------------
// 【本轮新实测 2026-11-28，CONTRACT 未记录的一条内核约束】
//
//   vless / trojan 在 security=none（无 TLS、无其它加密）时，
//   内核拒绝连接**公网地址**，`-test` 直接 exit 23：
//     vless without TLS or other encryption is prohibited unless the
//     server address is a private IP or domain
//     trojan without TLS is prohibited unless the server address is a
//     private IP or domain
//
//   判定"私有地址"的口径（逐值探测得出，见 temp/evidence 归档）：
//     私有 / 环回 / 链路本地 / ULA 的 IPv4·IPv6  → 放行
//       10.x  172.16-31.x  192.168.x  127.x  169.254.x  ::1  fe80::  fc00::/7
//     后缀属于"特殊用途域名"                     → 放行
//       localhost  local  lan  test  invalid  localhost  internal  example
//     其余（公网 IP、普通域名，含 example.com/example.org/foo.bar）
//                                                → 拒绝
//   反例：100.64.0.1（CGNAT）、2001:db8::1（文档网段）、0.0.0.0、组播 都不放行。
//
//   **为什么这里只记 warning、不拒绝生成**：
//     · CONTRACT §12 把 XE-NODE-VALUE-012 定位为**解析期跳过码**，
//       连接期不允许新增/复用该码去拒绝连接；
//     · CONTRACT §5.7 的设计路径就是"让 -test 闸门把配置错误报成
//       XE-CORE-START-023 + 原文"，这类节点正好落在那条路径上；
//     · 更重要的是：vmess / shadowsocks 同条件下完全合法（实测 exit 0），
//       只有 vless / trojan 受限，提前拒绝会误导用户"这条节点坏了"。
//   所以我们生成配置 + 给一条明确中文 warning，让用户在日志里看到根因，
//   而不是等到连接失败后对着一句英文猜。
// ----------------------------------------------------------------------------

// 判断是否为"内核认为可以无 TLS 直连"的地址（仅 service=none 的 vless/trojan 用）。
bool isAddressAllowedWithoutTls(const QString &address)
{
    const QString addr = address.trimmed().toLower();
    if (addr.isEmpty()) {
        return false;
    }

    // ① 域名形态：看最后一段是不是特殊用途后缀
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
        // 落到这里的域名一律视为公网（example.com / foo.bar 都属此类）
        return false;
    }

    // ② 无点：localhost / local / lan 这类裸主机名放行，其余不放行
    if (addr == QLatin1String("localhost") || addr == QLatin1String("local")
        || addr == QLatin1String("lan")) {
        return true;
    }

    // ③ IP 形态：用 QHostAddress 判类别
    QHostAddress ip;
    if (!ip.setAddress(addr)) {
        // 既不是已知特殊域名也不是 IP（如 "myhost"）：按公网处理，保守。
        return false;
    }
    if (ip.isLoopback() || ip.isLinkLocal() || ip.isSiteLocal()) {
        return true;
    }
    // IPv6 ULA（fc00::/7）—— Qt 没有对应谓词，自己判首字节
    if (ip.protocol() == QAbstractSocket::IPv6Protocol) {
        const Q_IPV6ADDR v6 = ip.toIPv6Address();
        if ((v6[0] & 0xfe) == 0xfc) {
            return true;
        }
    }
    return false;  // 其余（公网 IP、文档网段、CGNAT、0.0.0.0、组播）一律视为公网
}

// SNI 回落链：sni → wsHost → server（CONTRACT §3.1「sni 空则回落 host → server」）。
// 返回空串表示真的没有任何可用名字（此时 server 本身也空，早该被前置校验拦下）。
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

// 传输层的 path：为空回落 "/"。真实订阅里大量节点不写 path，
// 写空串会让内核按"空路径"匹配，几乎必然握手失败。
QString effectivePathOrRoot(const Profile &p)
{
    const QString path = p.effectivePath();
    return path.isEmpty() ? QStringLiteral("/") : path;
}

// ----------------------------------------------------------------------------
// §5.2 inbounds：固定 socks + http，只绑 127.0.0.1
// ----------------------------------------------------------------------------
QJsonArray buildInbounds(const BuildOptions &opt)
{
    QJsonArray inbounds;

    QJsonObject socks;
    socks.insert(QStringLiteral("tag"), QString::fromLatin1(kTagSocks));
    socks.insert(QStringLiteral("protocol"), QStringLiteral("socks"));
    socks.insert(QStringLiteral("listen"), QString::fromLatin1(kListenAddr));
    socks.insert(QStringLiteral("port"), opt.socksPort);
    QJsonObject socksSettings;
    socksSettings.insert(QStringLiteral("udp"), true);  // DNS 走 UDP 需要它
    socks.insert(QStringLiteral("settings"), socksSettings);
    inbounds.append(socks);

    // http inbound 不需要 settings（内核 default 即可）
    QJsonObject http;
    http.insert(QStringLiteral("tag"), QString::fromLatin1(kTagHttp));
    http.insert(QStringLiteral("protocol"), QStringLiteral("http"));
    http.insert(QStringLiteral("listen"), QString::fromLatin1(kListenAddr));
    http.insert(QStringLiteral("port"), opt.httpPort);
    inbounds.append(http);

    if (opt.statsEnabled) {
        // dokodemo-door：把本机发往 apiPort 的请求"接"进来，再路由给 api 服务。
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

// ----------------------------------------------------------------------------
// §5.4 tlsSettings / realitySettings
//
// ⚠️ 这两个函数里**永远不写** allowInsecure / insecure / skip-cert-verify /
//    pinnedPeerCertSha256 / verifyPeerCertByName（§4.5-D、§5.4、单测 ③-1 递归断言）。
// ----------------------------------------------------------------------------
QJsonObject buildTlsSettings(const Profile &p)
{
    QJsonObject tls;
    const QString sni = effectiveSni(p);
    if (!sni.isEmpty()) {
        tls.insert(QStringLiteral("serverName"), sni);
    }
    // alpn 属于「可写但无法用反证证明字段名唯一性」的项：
    // 写错名字 `-test` 也不报警，只会在真实握手时丢 ALPN（§2.5）。
    // 所以这里只在非空时才写，且单测必须断言字面存在（而不是靠 -test）。
    if (!p.alpn.isEmpty()) {
        tls.insert(QStringLiteral("alpn"), QJsonArray::fromStringList(p.alpn));
    }
    if (!p.fingerprint.isEmpty()) {
        tls.insert(QStringLiteral("fingerprint"), p.fingerprint);
    }
    // ECH（T11）：来自分享链接的 `ech=`，落到 **echConfigList**。
    //
    // 【实测 2026-11-28】键名不是 `ech`：
    //   · "ech": "任意字符串" / 数字 / 对象 → 三种都能过 -test
    //     ⇒ 没有结构体接住它 = 被当未知键忽略 = 写了等于没写；
    //   · "echConfigList": 非字符串（数字/对象）→ 反序列化失败 ⇒ 它才是真键；
    //   · "echConfigList": "域名+https://DoH" → OK，且运行期日志确实去查了：
    //       Trying to query ECH config for domain: cloudflare-ech.com
    //       with ECH server: https://dns.alidns.com/dns-query
    //       Get ECH config: AEX+DQBB…
    // 所以映射方向是 ech → echConfigList（不是原样写 ech）。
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
    // 【实测】字段名只能是 publicKey：写 pbk / public_key 内核报 empty "password"（§2.3）
    reality.insert(QString::fromLatin1(ConfigBuilder::kRealityPubKeyField), p.publicKey);
    if (!p.shortId.isEmpty()) {
        reality.insert(QStringLiteral("shortId"), p.shortId);
    }
    // spiderX 缺省 "/"（§3.1）；显式写出来，避免"空串 = 不抓取"的歧义。
    reality.insert(QStringLiteral("spiderX"),
                   p.spiderX.isEmpty() ? QStringLiteral("/") : p.spiderX);
    return reality;
}

// ----------------------------------------------------------------------------
// §5.4 传输层组装（vmess / vless / trojan / shadowsocks 共用）
//
// ⚠️ hysteria2 **不进这个函数**：它的 network 硬绑 "hysteria"，
//    写 tcp/ws/grpc 一律 "not hysteria transport"（§5.3 唯一例外）。
// ----------------------------------------------------------------------------
std::expected<QJsonObject, BuildResult> buildStreamSettings(const Profile &p)
{
    QJsonObject stream;

    // —— network：本项目只输出这五种之一，绝不输出 raw/h2/http/quic/splithttp ——
    switch (p.transport) {
    case Transport::Tcp:
        stream.insert(QStringLiteral("network"), QString::fromLatin1(ConfigBuilder::kNetworkTcp));
        break;
    case Transport::Ws: {
        stream.insert(QStringLiteral("network"), QStringLiteral("ws"));
        QJsonObject ws;
        ws.insert(QStringLiteral("path"), effectivePathOrRoot(p));
        if (!p.wsHost.isEmpty()) {
            // headers 是 map[string]string；键名 Host 无法用反证法验证（§2.2），
            // 但这是上游文档与 fixtures 一致的写法。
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
        // mode 白名单校验（【实测】区分大小写，bogus/AUTO 都报 unsupported mode）。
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
        // xhttp 混淆/复用参数（T11）：来自分享链接的 `extra=`。
        //
        // 【实测 2026-11-28】这是"能连上"的必要项，不是可选美化：
        //   真实订阅首行（xhttp stream-one + TLS）不带 extra 时 4 轮全失败，
        //   带上 extra 后 4 轮全成功。
        // 且必须写成 **JSON 对象**：写成字符串时内核直接拒绝
        //   Failed to unmarshal "extra". > json: cannot unmarshal string into
        //   Go value of type conf.SplitHTTPConfig
        // （这就是为什么 Profile.xhttpExtra 的类型是 QJsonObject，而不是
        //   原样保存的 QString —— 存字符串等于给未来埋一个必炸的配置。）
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
        // 走到这里说明调用方漏了 hysteria2 分支（该协议单独生成）。
        // 保守拒绝，绝不把 hysteria 传输塞进通用矩阵。
        return std::unexpected(fail(
            kCodeValue012,
            QStringLiteral("hysteria 传输只能用于 hysteria2 协议，不能用于 %1")
                .arg(protocolDisplayName(p.protocol))));
    }

    // —— security ——
    switch (p.security) {
    case Security::None:
        // 不写 security 键：缺省即 none（§5.4）。写 "none" 也能过，
        // 但少写一个键就少一个将来被改错的地方。
        break;
    case Security::Tls:
        stream.insert(QStringLiteral("security"), QStringLiteral("tls"));
        stream.insert(QStringLiteral("tlsSettings"), buildTlsSettings(p));
        break;
    case Security::Reality:
        // reality × {ws, httpupgrade} 在主流程里已拦；这里再兜一次，
        // 保证「任何路径都不产出必失败配置」。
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

// ----------------------------------------------------------------------------
// §5.3 五种 outbound 骨架
// ----------------------------------------------------------------------------

// vmess：settings.vnext[0].users[0].alterId **恒 0**
QJsonObject buildVmess(const Profile &p)
{
    QJsonObject user;
    user.insert(QStringLiteral("id"), p.credentialId);
    user.insert(QStringLiteral("alterId"), 0);  // 本项目自选约定，内核不校验（§5.3）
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

// vless：users[0].encryption **无条件 "none"**（小写），flow 原样透传
QJsonObject buildVless(const Profile &p)
{
    QJsonObject user;
    user.insert(QStringLiteral("id"), p.credentialId);
    user.insert(QStringLiteral("encryption"), QStringLiteral("none"));  // 缺了 exit 23
    if (!p.flow.isEmpty()) {
        // 空串与省略等价（§2.7），所以为空时**不写该键**，更干净。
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

// trojan：settings.servers[0]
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

// shadowsocks：settings.servers[0]，**不带 streamSettings**（§5.3、单测 ①-5）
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

// hysteria2：**四处硬绑定**，不走通用传输矩阵（§5.3、§1.4）
QJsonObject buildHysteria2(const Profile &p)
{
    QJsonObject settings;
    settings.insert(QStringLiteral("version"), 2);  // 必填①：缺失/1/3 → version != 2
    settings.insert(QStringLiteral("address"), p.server);
    settings.insert(QStringLiteral("port"), p.port);

    QJsonObject hysteria;
    hysteria.insert(QStringLiteral("version"), 2);  // 必填②
    hysteria.insert(QStringLiteral("auth"), p.credentialPw);

    QJsonObject stream;
    // 必填③：network 只能是 "hysteria"；写 tcp/raw/ws/grpc/xhttp 一律
    //        "proxy/hysteria: not hysteria transport"
    stream.insert(QStringLiteral("network"), transportName(Transport::Hysteria));
    stream.insert(QStringLiteral("hysteriaSettings"), hysteria);
    // 必填④：本项目恒输出 tls（真实 hy2 服务端必为 TLS；none 只是静态校验放过）
    stream.insert(QStringLiteral("security"), QStringLiteral("tls"));
    stream.insert(QStringLiteral("tlsSettings"), buildTlsSettings(p));

    QJsonObject out;
    out.insert(QStringLiteral("tag"), QString::fromLatin1(kOutboundTag));
    out.insert(QStringLiteral("protocol"), QStringLiteral("hysteria"));  // 不是 "hysteria2"
    out.insert(QStringLiteral("settings"), settings);
    out.insert(QStringLiteral("streamSettings"), stream);
    return out;
}

// ----------------------------------------------------------------------------
// 前置字段校验（生成前，一次性把"生成出来必然失败"的情况挡掉）
// ----------------------------------------------------------------------------
std::optional<BuildResult> validateProfileForBuild(const Profile &p)
{
    // ① 内核不支持的协议：tuic / unsupported / 以及 P2 未实现的 socks·http
    if (!isKernelSupported(p.protocol)) {
        const QString scheme = p.unsupportedScheme.isEmpty()
                                   ? protocolDisplayName(p.protocol)
                                   : p.unsupportedScheme;
        return fail(kCodeProto010,
                    QStringLiteral("不支持的协议：%1（Xray 内核不支持，无法生成配置）").arg(scheme));
    }
    if (p.protocol == Protocol::Socks || p.protocol == Protocol::Http) {
        // 内核支持，但生成器本轮不做（T18 / P2）。宁可明确拒绝，
        // 也不生成一份"看起来能跑"的配置。
        return fail(kCodeProto010, QStringLiteral("该协议尚未实现生成（P2）：%1")
                                       .arg(protocolDisplayName(p.protocol)));
    }

    // ② 服务器与端口
    if (p.server.trimmed().isEmpty()) {
        return fail(kCodeField011, QStringLiteral("缺少服务器地址（server 为空）"));
    }
    if (!isPortInRange(p.port)) {
        return fail(kCodeValue012,
                    QStringLiteral("服务器端口越界：%1（必须 1..65535）").arg(p.port));
    }

    // ③ 凭据必填性（缺了生成出来必然连不上，属于"不该生成"而不是"降级"）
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

    // ④ vless 的 flow 白名单（【实测】只有两个值，且区分大小写）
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

    // ⑤ REALITY：公钥必填 + 传输白名单（**只受传输约束，与协议无关**）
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

// ============================================================================
// ConfigBuilder 公共实现
// ============================================================================

namespace ConfigBuilder {

int pickLocalPort(int preferred, int maxTries)
{
    // 出口断言（§5.2.1 第二道）：base + i 一旦越界立刻返回 -1。
    // **绝不回绕、绝不取模** —— 回绕会挑出一个用户完全没预期的端口，
    // 而"监听在别的端口"比"起不来"难查一个数量级。
    if (preferred < 1 || preferred > kMaxLocalPort) {
        return -1;
    }
    if (maxTries < 1) {
        return -1;
    }

    for (int i = 0; i < maxTries; ++i) {
        const int port = preferred + i;
        if (port > kMaxLocalPort) {
            return -1;  // 到顶了，不回绕
        }
        QTcpServer probe;
        // 只探测 IPv4 环回：内核 inbound 就绑这个地址，探测别的等于没测。
        // listen 成功即说明"此刻没人占用"；析构时自动 close。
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

    // http 端口从它自己的 base 起找，并**跳过 socks 已选中的那个** ——
    // 两个 inbound 撞同一端口会让内核启动失败（同一进程内不共享 SO_REUSEPORT）。
    int http = -1;
    int startOffset = 0;
    if (httpBase <= socks && socks < httpBase + kMaxPortTries) {
        // socks 落在 http 的探测窗口内：从 socks+1 开始找，避免撞上。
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
    // ------------------------------------------------------------------
    // 断言①（§5.2.1 第一道）：inbound 端口必须自己校验。
    // 入站越界时 `-test` **放行**，真跑起来静默监听在 70000 mod 65536 = 4464 ——
    // 用户看到"连上了、日志没报错、就是不走代理"。这条不能指望内核兜。
    // ------------------------------------------------------------------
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
        // 同一进程内两个 inbound 绑同一端口必然启动失败，提前说清楚。
        return fail(kCodePort024, QStringLiteral("本地 socks 与 http 端口不能相同：%1")
                                      .arg(opt.socksPort));
    }

    // ------------------------------------------------------------------
    // 断言②：节点字段
    // ------------------------------------------------------------------
    if (auto bad = validateProfileForBuild(p)) {
        return *bad;
    }

    BuildResult result;
    result.ok = true;

    // —— 降级提示（不影响 ok）——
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
        // 内核硬绑：写别的传输一律 "not hysteria transport"。这里纠正并告知。
        result.warnings << QStringLiteral("[修正] hysteria2 的传输已强制为 hysteria");
    }
    // vless / trojan 在无 TLS 时不允许连公网地址（本轮新实测，见文件上方注释）。
    // 生成照做，但必须让用户/日志能看到根因，而不是等连接失败后猜。
    if ((p.protocol == Protocol::Vless || p.protocol == Protocol::Trojan)
        && p.security == Security::None && !isAddressAllowedWithoutTls(p.server)) {
        result.warnings
            << QStringLiteral("[受限] Xray 内核不允许 %1 在无 TLS 时连接公网地址（%2），"
                              "`-test` 会以退出码 23 拒绝。请确认该节点是否本来就该是 "
                              "tls/reality。")
                   .arg(protocolDisplayName(p.protocol), p.server);
    }

    // —— log（§5.5）——
    // loglevel=warning：既能拿到实时日志（`[Warning] core: Xray ... started` 仍走
    // stdout，就绪判定靠它），又不会把每一条访问记录刷到 UI。
    // access=none：不写访问日志，否则会把用户访问的域名落盘（SPEC §配置生成规则 4）。
    // **不写 error 键**：写了文件路径，错误日志就到文件里去了，UI 收不到。
    QJsonObject log;
    log.insert(QStringLiteral("loglevel"), QStringLiteral("warning"));
    log.insert(QStringLiteral("access"), QStringLiteral("none"));
    result.config.insert(QStringLiteral("log"), log);

    // —— stats / api / policy / routing（§5.6，默认不生成）——
    if (opt.statsEnabled) {
        QJsonObject api;
        api.insert(QStringLiteral("tag"), QString::fromLatin1(kTagApi));
        api.insert(QStringLiteral("services"),
                   QJsonArray{QStringLiteral("HandlerService"), QStringLiteral("StatsService")});
        result.config.insert(QStringLiteral("api"), api);

        // stats 是空对象 —— 它就是"开启统计"的开关（§5.6）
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

    // —— inbounds（§5.2）——
    result.config.insert(QStringLiteral("inbounds"), buildInbounds(opt));

    // —— outbounds（§5.3）——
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
    case Protocol::Http:
    case Protocol::Tuic:
    case Protocol::Unsupported:
        // 前面已经拦过；补全 switch 让编译器能查"新增枚举忘了处理"。
        return fail(kCodeProto010, QStringLiteral("不支持的协议：%1")
                                       .arg(protocolDisplayName(p.protocol)));
    }

    // streamSettings 单独生成：shadowsocks 明确**不带**它（§5.3、单测 ①-5）
    if (p.protocol != Protocol::Shadowsocks) {
        if (p.protocol == Protocol::Hysteria2) {
            // hysteria2 的 streamSettings 已在 buildHysteria2 内硬绑好了
        } else {
            auto stream = buildStreamSettings(p);
            if (!stream) {
                return stream.error();  // 传输层校验失败：不留半成品配置
            }
            outbound.insert(QStringLiteral("streamSettings"), *stream);
        }
    }
    result.config.insert(QStringLiteral("outbounds"), QJsonArray{outbound});

    // —— routing（只有 stats 打开时才需要把 api-in 送到 api 服务）——
    if (opt.statsEnabled) {
        QJsonObject rule;
        rule.insert(QStringLiteral("type"), QStringLiteral("field"));
        rule.insert(QStringLiteral("inboundTag"),
                    QJsonArray{QString::fromLatin1(kTagApiIn)});
        rule.insert(QStringLiteral("outboundTag"), QString::fromLatin1(kTagApi));
        QJsonObject routing;
        routing.insert(QStringLiteral("rules"), QJsonArray{rule});
        result.config.insert(QStringLiteral("routing"), routing);
    }

    // ------------------------------------------------------------------
    // 断言③（§5.2.1 第三道，防御性复核）：遍历生成结果的 inbound 端口。
    // 前面两道都写对了的话这里永远不会命中；但如果将来有人从别的路径
    // 往 config 里塞 inbound，这一道是最后的安全网。
    // ------------------------------------------------------------------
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

    // 失败路径不会走到这里；此处显式 ok=true 让读代码的人一眼看到契约。
    result.ok = true;
    return result;
}

} // namespace ConfigBuilder
