#include "ConfigBuilder.h"

#include <QByteArray>
#include <QHash>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonValue>
#include <QTcpServer>
#include <QUrl>

#include <algorithm>
#include <initializer_list>
#include <limits>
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
constexpr char kTagDnsOut[] = "dns-out";
constexpr char kOutboundTag[] = "proxy";
constexpr char kListenAddr[] = "127.0.0.1";
constexpr char kWildcardAddr[] = "0.0.0.0";
constexpr char kProtocolBlackhole[] = "blackhole";

constexpr const char *kXhttpModes[] = {"auto", "packet-up", "stream-up", "stream-one"};

constexpr const char *kFlows[] = {"xtls-rprx-vision", "xtls-rprx-vision-udp443"};

// TUN device-name whitelist kept in sync with CaptureMode::tunDeviceNameValid
// (docs §2.6): at most 15 characters, only [A-Za-z0-9_.-].
constexpr int kMaxTunDeviceNameLength = 15;

bool isPortInRange(int port)
{
    return port >= 1 && port <= ConfigBuilder::kMaxLocalPort;
}

bool vlessFlowApplicable(const Profile &p)
{
    return p.transport == Transport::Tcp && p.security != Security::None;
}

bool interfaceNameCharsValid(const QString &name)
{
    if (name.isEmpty() || name.size() > kMaxTunDeviceNameLength) {
        return false;
    }
    for (const QChar c : name) {
        const bool ok = (c >= QLatin1Char('A') && c <= QLatin1Char('Z'))
                        || (c >= QLatin1Char('a') && c <= QLatin1Char('z'))
                        || (c >= QLatin1Char('0') && c <= QLatin1Char('9'))
                        || c == QLatin1Char('_') || c == QLatin1Char('.')
                        || c == QLatin1Char('-');
        if (!ok) {
            return false;
        }
    }
    return true;
}

bool tunDeviceNameValid(const QString &name)
{
    return name != QLatin1String(".") && name != QLatin1String("..")
           && interfaceNameCharsValid(name);
}

bool ipv4LiteralValid(const QString &text)
{
    if (text.isEmpty() || text.size() > 15) {
        return false;
    }
    const QStringList octets = text.split(QLatin1Char('.'));
    if (octets.size() != 4) {
        return false;
    }
    for (const QString &octet : octets) {
        if (octet.isEmpty() || octet.size() > 3) {
            return false;
        }
        for (const QChar c : octet) {
            if (c < QLatin1Char('0') || c > QLatin1Char('9')) {
                return false;
            }
        }
        bool ok = false;
        const int value = octet.toInt(&ok);
        if (!ok || value < 0 || value > 255) {
            return false;
        }
    }
    return true;
}

bool ipv6LiteralValid(const QString &text)
{
    if (text.isEmpty() || text.size() > 45 || !text.contains(QLatin1Char(':'))) {
        return false;
    }
    for (const QChar c : text) {
        const bool hex = (c >= QLatin1Char('0') && c <= QLatin1Char('9'))
                         || (c >= QLatin1Char('a') && c <= QLatin1Char('f'))
                         || (c >= QLatin1Char('A') && c <= QLatin1Char('F'));
        if (!hex && c != QLatin1Char(':') && c != QLatin1Char('.')) {
            return false;
        }
    }
    QHostAddress address;
    return address.setAddress(text)
           && address.protocol() == QAbstractSocket::IPv6Protocol;
}

bool ipLiteralValid(const QString &text)
{
    if (text.isEmpty() || text.size() > 45) {
        return false;
    }
    if (text.contains(QLatin1Char(':'))) {
        return ipv6LiteralValid(text);
    }
    return ipv4LiteralValid(text);
}

// TUN gateway / autoSystemRoutingTable entries must be valid IPv4/IPv6 CIDR
// strings or address literals. Plain addresses are allowed; whitespace, scope
// IDs and shell metacharacters are rejected.
bool tunGatewayValid(const QString &gateway)
{
    if (gateway.isEmpty() || gateway.size() > 64) {
        return false;
    }
    const int slash = gateway.indexOf(QLatin1Char('/'));
    if (slash < 0) {
        return ipLiteralValid(gateway);
    }
    if (gateway.indexOf(QLatin1Char('/'), slash + 1) >= 0) {
        return false;
    }
    const QString addressPart = gateway.left(slash);
    const QString prefixPart = gateway.mid(slash + 1);
    if (!ipLiteralValid(addressPart) || prefixPart.isEmpty() || prefixPart.size() > 3) {
        return false;
    }
    for (const QChar c : prefixPart) {
        if (c < QLatin1Char('0') || c > QLatin1Char('9')) {
            return false;
        }
    }
    bool ok = false;
    const int prefix = prefixPart.toInt(&ok);
    if (!ok) {
        return false;
    }
    const int maxPrefix = addressPart.contains(QLatin1Char(':')) ? 128 : 32;
    return prefix >= 0 && prefix <= maxPrefix;
}

bool tunOutboundsInterfaceValid(const QString &name)
{
    return name == QLatin1String("auto") || interfaceNameCharsValid(name);
}

bool usableTunDnsAddress(const QString &value)
{
    QHostAddress address;
    if (!address.setAddress(value.trimmed()) || address.isNull() || address.isLoopback()) {
        return false;
    }
    return address != QHostAddress(QHostAddress::AnyIPv4)
        && address != QHostAddress(QHostAddress::AnyIPv6);
}

bool independentDnsServer(const QString &value)
{
    const QString candidate = value.trimmed();
    if (candidate.isEmpty()) {
        return false;
    }
    if (QHostAddress address; address.setAddress(candidate)) {
        return !address.isNull() && !address.isLoopback()
            && address != QHostAddress(QHostAddress::AnyIPv4)
            && address != QHostAddress(QHostAddress::AnyIPv6);
    }

    const QUrl url(candidate);
    if (url.isValid() && !url.scheme().isEmpty()) {
        const QString host = url.host().trimmed().toLower();
        if (host.isEmpty() || host == QLatin1String("localhost")
            || host.endsWith(QLatin1String(".localhost"))) {
            return false;
        }
        if (QHostAddress address; address.setAddress(host)) {
            return !address.isLoopback() && !address.isNull();
        }
        return true;
    }

    const QString host = candidate.toLower();
    return host != QLatin1String("localhost")
        && !host.endsWith(QLatin1String(".localhost"));
}

// TUN dns accepts IP literals only. BuildOptions::dnsDirect may be a non-IP
// value such as a DoH URL; fall back to 1.1.1.1 used by official Xray
// examples (docs §3.2 item 4).
QString tunDnsServer(const BuildOptions &opt)
{
    const QString candidate = opt.dnsDirect.trimmed();
    if (usableTunDnsAddress(candidate)) {
        return candidate;
    }
    return QStringLiteral("1.1.1.1");
}

bool isIpLiteralText(const QString &value)
{
    QHostAddress address;
    return address.setAddress(value.trimmed()) && !address.isNull();
}

QString dnsDirectIpv4(const BuildOptions &opt)
{
    QHostAddress address;
    if (address.setAddress(opt.dnsDirect.trimmed())
        && address.protocol() == QAbstractSocket::IPv4Protocol) {
        return address.toString();
    }
    return QStringLiteral("223.5.5.5");
}

// Recursively scan the whole JSON for `settings.tproxy` (docs §3.3/§3.6
// forbidden item 1). xray -test silently ignores this field, so the builder
// must reject it itself.
bool scanSettingsTproxy(const QJsonValue &value, bool parentIsSettings)
{
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            if (parentIsSettings && it.key() == QLatin1String("tproxy")) {
                return true;
            }
            if (scanSettingsTproxy(it.value(),
                                   it.key() == QLatin1String("settings"))) {
                return true;
            }
        }
        return false;
    }
    if (value.isArray()) {
        for (const QJsonValue &element : value.toArray()) {
            if (scanSettingsTproxy(element, parentIsSettings)) {
                return true;
            }
        }
    }
    return false;
}

bool containsSettingsTproxy(const QJsonValue &value)
{
    return scanSettingsTproxy(value, false);
}

// Recursively collect every socket mark (streamSettings.sockopt and
// tlsSettings.echSockopt) used to assert a uniform mark in transparent modes
// and no mark in TUN/local modes.
bool collectSockoptMarks(const QJsonValue &value, QList<int> *marks)
{
    bool ok = true;
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            if ((it.key() == QLatin1String("sockopt")
                 || it.key() == QLatin1String("echSockopt"))
                && it.value().isObject()
                && it.value().toObject().contains(QStringLiteral("mark"))) {
                const QJsonValue mark =
                    it.value().toObject().value(QStringLiteral("mark"));
                if (!mark.isDouble()) {
                    ok = false;
                } else {
                    marks->append(mark.toInt(-1));
                }
            }
            if (!collectSockoptMarks(it.value(), marks)) {
                ok = false;
            }
        }
        return ok;
    }
    if (value.isArray()) {
        for (const QJsonValue &element : value.toArray()) {
            if (!collectSockoptMarks(element, marks)) {
                ok = false;
            }
        }
    }
    return ok;
}

bool findInboundByTag(const QJsonArray &inbounds, const QString &tag, QJsonObject *out)
{
    for (const QJsonValue &value : inbounds) {
        const QJsonObject inbound = value.toObject();
        if (inbound.value(QStringLiteral("tag")).toString() == tag) {
            if (out != nullptr) {
                *out = inbound;
            }
            return true;
        }
    }
    return false;
}

bool isStringArray(const QJsonValue &value, bool requireNonEmpty)
{
    if (!value.isArray()) {
        return false;
    }
    const QJsonArray array = value.toArray();
    if (requireNonEmpty && array.isEmpty()) {
        return false;
    }
    for (const QJsonValue &element : array) {
        if (!element.isString()) {
            return false;
        }
    }
    return true;
}

// Inject sockopt.mark into every outbound that actually dials out
// (docs §4.2/§7.4 item 2). This must happen once after build() assembles all
// outbounds; never scatter it across buildXxx(). blackhole does not dial out
// and is skipped; shadowsocks / hysteria2 may have no streamSettings, so
// create it instead of assuming it exists.
void injectOutboundMark(QJsonArray *outbounds, int mark)
{
    for (int i = 0; i < outbounds->size(); ++i) {
        QJsonObject out = outbounds->at(i).toObject();
        if (out.value(QStringLiteral("protocol")).toString()
            == QLatin1String(kProtocolBlackhole)) {
            continue;
        }
        QJsonObject stream = out.value(QStringLiteral("streamSettings")).toObject();
        QJsonObject sockopt = stream.value(QStringLiteral("sockopt")).toObject();
        sockopt.insert(QStringLiteral("mark"), mark);
        stream.insert(QStringLiteral("sockopt"), sockopt);
        out.insert(QStringLiteral("streamSettings"), stream);
        outbounds->replace(i, out);
    }
}

BuildResult fail(const char *code, const QString &detail)
{
    BuildResult r;
    r.ok = false;
    r.errorCode = QString::fromLatin1(code);
    r.errorDetail = detail;
    return r;
}

std::optional<BuildResult> validateGeneratedConfig(const BuildOptions &opt, int capturePort,
                                                   const QJsonObject &config)
{
    if (containsSettingsTproxy(QJsonValue(config))) {
        return fail(ConfigBuilder::kCodeCapture026,
                    QStringLiteral("生成的配置里出现了 settings.tproxy —— 这是被禁止的写法："
                                   "tproxy 只能放在 streamSettings.sockopt，写在 settings 里会"
                                   "被 xray 静默忽略（docs §3.3/§3.6）"));
    }

    const QJsonArray inbounds = config.value(QStringLiteral("inbounds")).toArray();
    const bool transparent = ConfigBuilder::isTransparentCaptureMode(opt.captureMode);

    if (transparent || opt.captureMode == ConfigBuilder::kCaptureModeTun) {
        if (!findInboundByTag(inbounds, QStringLiteral("socks"), nullptr)
            || !findInboundByTag(inbounds, QStringLiteral("http"), nullptr)) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("接管模式生成结果缺少 socks/http 回退入站"
                                       "（docs §1.1 硬规则）"));
        }
    }

    if (transparent) {
        const bool tproxy = opt.captureMode == ConfigBuilder::kCaptureModeTproxy;
        const QString inboundTag = QString::fromLatin1(
            tproxy ? ConfigBuilder::kTagTproxyIn : ConfigBuilder::kTagRedirectIn);
        QJsonObject inbound;
        if (!findInboundByTag(inbounds, inboundTag, &inbound)) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("生成的配置缺少透明入站：%1").arg(inboundTag));
        }
        if (inbound.value(QStringLiteral("protocol")).toString()
                != QLatin1String("dokodemo-door")
            || inbound.value(QStringLiteral("listen")).toString()
                != QLatin1String("0.0.0.0")
            || !inbound.value(QStringLiteral("port")).isDouble()
            || inbound.value(QStringLiteral("port")).toInt(-1) != capturePort) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("透明入站 %1 的协议/listen/port 与契约不一致")
                            .arg(inboundTag));
        }

        const QJsonObject settings = inbound.value(QStringLiteral("settings")).toObject();
        const QString expectedNetwork =
            tproxy ? QStringLiteral("tcp,udp") : QStringLiteral("tcp");
        const QString expectedTproxy =
            tproxy ? QStringLiteral("tproxy") : QStringLiteral("redirect");
        if (settings.size() != 2 || settings.contains(QStringLiteral("tproxy"))
            || settings.value(QStringLiteral("network")).toString() != expectedNetwork
            || !settings.value(QStringLiteral("followRedirect")).isBool()
            || !settings.value(QStringLiteral("followRedirect")).toBool()) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("透明入站 settings 必须精确为 "
                                       "{\"network\":\"%1\",\"followRedirect\":true}")
                            .arg(expectedNetwork));
        }
        if (!tproxy && expectedNetwork.contains(QStringLiteral("udp"))) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("REDIRECT 入站不得声明 UDP"));
        }

        const QJsonObject sockopt = inbound.value(QStringLiteral("streamSettings"))
                                        .toObject()
                                        .value(QStringLiteral("sockopt"))
                                        .toObject();
        const QJsonValue inboundMark = sockopt.value(QStringLiteral("mark"));
        if (sockopt.value(QStringLiteral("tproxy")).toString() != expectedTproxy
            || !inboundMark.isDouble() || inboundMark.toInt(-1) != opt.mark) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("透明入站 streamSettings.sockopt 必须包含 "
                                       "tproxy=\"%1\" 且 mark=%2")
                            .arg(expectedTproxy)
                            .arg(opt.mark));
        }

        for (const QJsonValue &value : config.value(QStringLiteral("outbounds")).toArray()) {
            const QJsonObject out = value.toObject();
            const QJsonObject outSockopt = out.value(QStringLiteral("streamSettings"))
                                               .toObject()
                                               .value(QStringLiteral("sockopt"))
                                               .toObject();
            const bool hasMark = outSockopt.contains(QStringLiteral("mark"));
            const QJsonValue markValue = outSockopt.value(QStringLiteral("mark"));
            if (out.value(QStringLiteral("protocol")).toString()
                == QLatin1String(kProtocolBlackhole)) {
                if (hasMark) {
                    return fail(ConfigBuilder::kCodeCapture026,
                                QStringLiteral("blackhole outbound 不得注入 sockopt.mark"));
                }
                continue;
            }
            if (!hasMark || !markValue.isDouble() || markValue.toInt(-1) != opt.mark) {
                return fail(ConfigBuilder::kCodeCapture026,
                            QStringLiteral("outbound \"%1\" 的 sockopt.mark 缺失或不一致"
                                           "（期望 %2）")
                                .arg(out.value(QStringLiteral("tag")).toString())
                                .arg(opt.mark));
            }
        }

        QList<int> marks;
        if (!collectSockoptMarks(QJsonValue(config), &marks) || marks.isEmpty()) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("透明模式的 sockopt.mark 缺失或类型非法"));
        }
        for (const int mark : marks) {
            if (mark != opt.mark) {
                return fail(ConfigBuilder::kCodeCapture026,
                            QStringLiteral("配置里的 sockopt.mark=%1 与请求的 mark=%2 不一致")
                                .arg(mark)
                                .arg(opt.mark));
            }
        }
        return std::nullopt;
    }

    if (opt.captureMode == ConfigBuilder::kCaptureModeTun) {
        QJsonObject tunIn;
        if (!findInboundByTag(inbounds, QString::fromLatin1(ConfigBuilder::kTagTunIn),
                              &tunIn)
            || tunIn.value(QStringLiteral("protocol")).toString() != QLatin1String("tun")) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("TUN 生成结果缺少 protocol=tun 的 tun-in 入站"));
        }
        const QJsonObject settings = tunIn.value(QStringLiteral("settings")).toObject();
        const QJsonValue gateway = settings.value(QStringLiteral("gateway"));
        const QJsonValue table = settings.value(QStringLiteral("autoSystemRoutingTable"));
        const QJsonValue dns = settings.value(QStringLiteral("dns"));
        if (!isStringArray(gateway, true) || !isStringArray(table, true)
            || !isStringArray(dns, true)
            || !settings.value(QStringLiteral("autoOutboundsInterface")).isString()
            || !settings.value(QStringLiteral("autoRoute")).isBool()
            || !settings.value(QStringLiteral("autoRoute")).toBool()
            || !settings.value(QStringLiteral("autoSystemDnsToGateway")).isBool()
            || !settings.value(QStringLiteral("strictRoute")).isBool()
            || !settings.value(QStringLiteral("name")).isString()
            || !settings.value(QStringLiteral("MTU")).isDouble()) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("TUN settings 字段类型不符合契约（docs §3.5）"));
        }
        for (const QJsonValue &entry : gateway.toArray()) {
            if (!tunGatewayValid(entry.toString())) {
                return fail(ConfigBuilder::kCodeCapture026,
                            QStringLiteral("TUN gateway 生成结果非法：%1")
                                .arg(entry.toString()));
            }
        }
        for (const QJsonValue &entry : table.toArray()) {
            if (!tunGatewayValid(entry.toString())) {
                return fail(ConfigBuilder::kCodeCapture026,
                            QStringLiteral("TUN autoSystemRoutingTable 生成结果非法：%1")
                                .arg(entry.toString()));
            }
        }
        for (const QJsonValue &entry : dns.toArray()) {
            if (!ipLiteralValid(entry.toString())) {
                return fail(ConfigBuilder::kCodeCapture026,
                            QStringLiteral("TUN dns 必须是 IP 字面量：%1")
                                .arg(entry.toString()));
            }
        }
        if (!tunOutboundsInterfaceValid(
                settings.value(QStringLiteral("autoOutboundsInterface")).toString())) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("TUN autoOutboundsInterface 生成结果非法"));
        }
        if (settings.value(QStringLiteral("name")).toString() != opt.tunDevice
            || settings.value(QStringLiteral("MTU")).toInt(-1) != opt.tunMtu
            || settings.value(QStringLiteral("autoSystemDnsToGateway")).toBool()
                   != opt.tunSystemDnsToGateway) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("TUN settings 与 BuildOptions 不一致"));
        }
        if (opt.tunSystemDnsToGateway) {
            const QJsonObject dnsConfig = config.value(QStringLiteral("dns")).toObject();
            const QJsonArray servers = dnsConfig.value(QStringLiteral("servers")).toArray();
            bool hasIndependent = false;
            for (const QJsonValue &server : servers) {
                if (server.isString() && independentDnsServer(server.toString())) {
                    hasIndependent = true;
                    break;
                }
            }
            if (!hasIndependent) {
                return fail(ConfigBuilder::kCodeCapture026,
                            QStringLiteral("TUN autoSystemDnsToGateway requires at least one "
                                           "independent DNS upstream"));
            }
            bool hasDnsOutbound = false;
            for (const QJsonValue &outbound :
                 config.value(QStringLiteral("outbounds")).toArray()) {
                const QJsonObject object = outbound.toObject();
                if (object.value(QStringLiteral("tag")).toString()
                        == QLatin1String(kTagDnsOut)
                    && object.value(QStringLiteral("protocol")).toString()
                        == QLatin1String("dns")) {
                    hasDnsOutbound = true;
                    break;
                }
            }
            if (!hasDnsOutbound) {
                return fail(ConfigBuilder::kCodeCapture026,
                            QStringLiteral("TUN autoSystemDnsToGateway requires a dns outbound"));
            }
            bool hasDnsRoute = false;
            for (const QJsonValue &rule :
                 config.value(QStringLiteral("routing")).toObject()
                     .value(QStringLiteral("rules")).toArray()) {
                const QJsonObject object = rule.toObject();
                const QJsonArray inboundTags =
                    object.value(QStringLiteral("inboundTag")).toArray();
                if (inboundTags.contains(QString::fromLatin1(ConfigBuilder::kTagTunIn))
                    && object.value(QStringLiteral("port")).toString() == QLatin1String("53")
                    && object.value(QStringLiteral("outboundTag")).toString()
                        == QLatin1String(kTagDnsOut)) {
                    hasDnsRoute = true;
                    break;
                }
            }
            if (!hasDnsRoute) {
                return fail(ConfigBuilder::kCodeCapture026,
                            QStringLiteral("TUN autoSystemDnsToGateway requires a port 53 "
                                           "routing rule to dns-out"));
            }
        }
    }

    QList<int> marks;
    if (!collectSockoptMarks(QJsonValue(config), &marks) || !marks.isEmpty()) {
        return fail(ConfigBuilder::kCodeCapture026,
                    QStringLiteral("captureMode=%1 下不得出现 streamSettings.sockopt.mark"
                                   "（TUN 靠 autoOutboundsInterface 防回环，docs §3.2）")
                        .arg(opt.captureMode));
    }
    return std::nullopt;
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
    const QString sni = p.sni.trimmed();
    if (!sni.isEmpty()) {
        return sni;
    }
    const QString transportHost = p.effectiveHost().trimmed();
    if (!transportHost.isEmpty()) {
        return transportHost;
    }
    const QString wsHost = p.wsHost.trimmed();
    if (!wsHost.isEmpty()) {
        return wsHost;
    }
    return p.server.trimmed();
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

QJsonArray buildInbounds(const BuildOptions &opt, int effectiveCapturePort)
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

    if (opt.probePort != 0) {
        const QJsonObject account{{QStringLiteral("user"), QStringLiteral("health")},
                                  {QStringLiteral("pass"), opt.probeToken}};
        const QJsonObject auth{{QStringLiteral("auth"), QStringLiteral("password")},
                               {QStringLiteral("accounts"), QJsonArray{account}},
                               {QStringLiteral("udp"), false}};
        inbounds.append(QJsonObject{
            {QStringLiteral("tag"), QString::fromLatin1(ConfigBuilder::kTagProbeIn)},
            {QStringLiteral("protocol"), QStringLiteral("socks")},
            {QStringLiteral("listen"), QString::fromLatin1(kListenAddr)},
            {QStringLiteral("port"), opt.probePort},
            {QStringLiteral("settings"), auth}});
    }

    // Append transparent/TUN inbounds according to the capture mode
    // (docs §3.2/§3.3/§3.4). All three modes keep socks/http as fallback
    // entrypoints so the user still has a working local proxy if rule
    // installation or privilege escalation fails (docs §1.3, §3.6 item 6).
    switch (opt.captureMode) {
    case ConfigBuilder::kCaptureModeTun: {
        // TUN scope (docs §3.2): routing and DNS are handled inside xray.
        // Never emit nft/iptables/ip route content here, and never inject
        // sockopt.mark (loop prevention uses autoOutboundsInterface; a mark
        // without policy routing is an invalid configuration). Field types
        // are hard constraints (docs §3.5): gateway / autoSystemRoutingTable
        // must be string arrays, autoOutboundsInterface is a string, and
        // autoSystemDnsToGateway / autoRoute must be JSON booleans.
        QJsonObject tun;
        tun.insert(QStringLiteral("tag"), QString::fromLatin1(ConfigBuilder::kTagTunIn));
        tun.insert(QStringLiteral("protocol"), QStringLiteral("tun"));
        QJsonObject tunSettings;
        tunSettings.insert(QStringLiteral("name"), opt.tunDevice);
        tunSettings.insert(QStringLiteral("MTU"), opt.tunMtu);
        tunSettings.insert(QStringLiteral("gateway"),
                           QJsonArray{opt.tunGateway});
        tunSettings.insert(QStringLiteral("dns"), QJsonArray{tunDnsServer(opt)});
        tunSettings.insert(QStringLiteral("autoRoute"), true);
        tunSettings.insert(QStringLiteral("autoSystemRoutingTable"),
                           QJsonArray::fromStringList(opt.tunAutoSystemRoutingTable));
        tunSettings.insert(QStringLiteral("autoOutboundsInterface"),
                           opt.tunOutboundsInterface);
        tunSettings.insert(QStringLiteral("autoSystemDnsToGateway"),
                           opt.tunSystemDnsToGateway);
        tunSettings.insert(QStringLiteral("strictRoute"), false);
        tunSettings.insert(QStringLiteral("stack"), QStringLiteral("gvisor"));
        tun.insert(QStringLiteral("settings"), tunSettings);
        inbounds.append(tun);
        break;
    }
    case ConfigBuilder::kCaptureModeTproxy: {
        // Transparent-proxy entrypoint (docs §3.3). listen must be the
        // wildcard address so the transparent socket accepts any original
        // destination.
        QJsonObject inbound;
        inbound.insert(QStringLiteral("tag"),
                       QString::fromLatin1(ConfigBuilder::kTagTproxyIn));
        inbound.insert(QStringLiteral("protocol"), QStringLiteral("dokodemo-door"));
        inbound.insert(QStringLiteral("listen"), QString::fromLatin1(kWildcardAddr));
        inbound.insert(QStringLiteral("port"), effectiveCapturePort);
        QJsonObject settings;
        settings.insert(QStringLiteral("network"), QStringLiteral("tcp,udp"));
        settings.insert(QStringLiteral("followRedirect"), true);
        // Never emit settings.tproxy (docs §3.6 item 1): xray -test silently
        // ignores it, so only this structure and the §7.4 self-check catch
        // it. tproxy belongs only in sockopt.
        inbound.insert(QStringLiteral("settings"), settings);
        QJsonObject sockopt;
        sockopt.insert(QStringLiteral("tproxy"), QStringLiteral("tproxy"));
        sockopt.insert(QStringLiteral("mark"), opt.mark);
        QJsonObject stream;
        stream.insert(QStringLiteral("sockopt"), sockopt);
        inbound.insert(QStringLiteral("streamSettings"), stream);
        inbound.insert(QStringLiteral("sniffing"), buildSniffing());
        inbounds.append(inbound);
        break;
    }
    case ConfigBuilder::kCaptureModeRedirect: {
        // REDIRECT is TCP-only (docs §3.4): network must not include udp.
        // The firewall reject chain handles UDP (docs §4.5); xray does not
        // forward UDP in this mode.
        QJsonObject inbound;
        inbound.insert(QStringLiteral("tag"),
                       QString::fromLatin1(ConfigBuilder::kTagRedirectIn));
        inbound.insert(QStringLiteral("protocol"), QStringLiteral("dokodemo-door"));
        inbound.insert(QStringLiteral("listen"), QString::fromLatin1(kWildcardAddr));
        inbound.insert(QStringLiteral("port"), effectiveCapturePort);
        QJsonObject settings;
        settings.insert(QStringLiteral("network"), QStringLiteral("tcp"));
        settings.insert(QStringLiteral("followRedirect"), true);
        inbound.insert(QStringLiteral("settings"), settings);
        QJsonObject sockopt;
        sockopt.insert(QStringLiteral("tproxy"), QStringLiteral("redirect"));
        sockopt.insert(QStringLiteral("mark"), opt.mark);
        QJsonObject stream;
        stream.insert(QStringLiteral("sockopt"), sockopt);
        inbound.insert(QStringLiteral("streamSettings"), stream);
        inbound.insert(QStringLiteral("sniffing"), buildSniffing());
        inbounds.append(inbound);
        break;
    }
    default:
        // Modes 0/1 generate identical configs (docs §1.1).
        break;
    }

    return inbounds;
}

QJsonObject buildProxyOutbound(const Profile &p, const QString &protocol)
{
    QJsonObject settings{{QStringLiteral("address"), p.server}, {QStringLiteral("port"), p.port}};
    if (!p.credentialId.trimmed().isEmpty() || !p.credentialPw.isEmpty()) {
        settings.insert(QStringLiteral("user"), p.credentialId);
        settings.insert(QStringLiteral("pass"), p.credentialPw);
    }
    return {{QStringLiteral("tag"), QString::fromLatin1(kOutboundTag)},
            {QStringLiteral("protocol"), protocol},
            {QStringLiteral("settings"), settings}};
}


// Xray's ECH runtime lookup accepts either a base64 ECHConfigList or
// "<server-name>+<resolver-url>". URL forms trigger a DNS HTTPS (type 65)
// query before every cold TLS handshake. A DoH URL costs a full TLS/HTTP2
// round trip and resolves the resolver hostname through the system resolver,
// which can prefer unreachable IPv6 addresses and stall the tunnel for
// seconds. Rewrite well-known DoH endpoints to their UDP DNS equivalent so
// the ECH lookup costs a single UDP round trip. Unknown DoH endpoints stay
// untouched and are covered by the echSockopt hints added in build().
QString normalizeEchResolver(const QString &raw)
{
    const QString value = raw.trimmed();
    const qsizetype plus = value.indexOf(QLatin1Char('+'));
    if (plus <= 0 || plus + 1 >= value.size()) {
        return raw;   // base64 ECHConfigList: consumed directly, no runtime query
    }
    const QString server = value.mid(plus + 1).trimmed();
    if (!server.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
        return raw;
    }
    const QUrl url(server);
    if (!url.isValid() || url.scheme().compare(QStringLiteral("https"),
                                               Qt::CaseInsensitive) != 0) {
        return raw;
    }
    // An explicit non-default port cannot be translated to plain DNS.
    if (url.port() != -1 && url.port() != 443) {
        return raw;
    }
    if (url.hasQuery() || url.hasFragment()) {
        return raw;
    }
    const QString path = url.path();
    if (!path.isEmpty() && path != QLatin1String("/")
        && path != QLatin1String("/dns-query")) {
        return raw;
    }
    const QString host = url.host().trimmed().toLower();
    if (host.isEmpty()) {
        return raw;
    }

    static const QHash<QString, QString> kKnownResolvers = {
        {QStringLiteral("dns.alidns.com"), QStringLiteral("223.5.5.5")},
        {QStringLiteral("doh.pub"), QStringLiteral("1.12.12.12")},
        {QStringLiteral("dns.google"), QStringLiteral("8.8.8.8")},
        {QStringLiteral("cloudflare-dns.com"), QStringLiteral("1.1.1.1")},
        {QStringLiteral("mozilla.cloudflare-dns.com"), QStringLiteral("1.1.1.1")},
        {QStringLiteral("dns.quad9.net"), QStringLiteral("9.9.9.9")},
    };
    static const QStringList kKnownResolverIps = {
        QStringLiteral("1.1.1.1"),     QStringLiteral("1.0.0.1"),
        QStringLiteral("8.8.8.8"),     QStringLiteral("8.8.4.4"),
        QStringLiteral("223.5.5.5"),   QStringLiteral("223.6.6.6"),
        QStringLiteral("1.12.12.12"),  QStringLiteral("120.53.53.53"),
        QStringLiteral("9.9.9.9"),     QStringLiteral("149.112.112.112"),
    };

    QString resolver = kKnownResolvers.value(host);
    if (resolver.isEmpty()) {
        if (!kKnownResolverIps.contains(host)) {
            return raw;
        }
        resolver = host;
    }
    const QHostAddress address(resolver);
    if (address.protocol() == QAbstractSocket::IPv6Protocol) {
        resolver = QStringLiteral("[%1]").arg(address.toString());
    }
    return value.left(plus + 1) + QStringLiteral("udp://") + resolver;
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
        tls.insert(QStringLiteral("echConfigList"),
                   normalizeEchResolver(p.echConfigList));
    }
    return tls;
}

// The ECH resolver is dialed by the TLS layer through internet.DialSystem,
// outside Xray's routing graph. In transparent modes it must carry the same
// bypass mark as every outbound; otherwise nftables/iptables captures the
// resolver connection and feeds it back into the transparent inbound. For the
// remaining DoH forms, UseIPv4 resolves the resolver hostname through Xray's
// configured DNS instead of the host resolver's slow IPv6 fallback.
void applyEchSocketOptions(QJsonObject *stream, const BuildOptions &opt,
                           bool hasDnsSection)
{
    if (stream == nullptr) {
        return;
    }
    const QJsonObject tls = stream->value(QStringLiteral("tlsSettings")).toObject();
    const QString ech = tls.value(QStringLiteral("echConfigList")).toString();
    if (ech.isEmpty() || !ech.contains(QLatin1String("://"))) {
        return;
    }
    QJsonObject echSockopt;
    if (hasDnsSection) {
        echSockopt.insert(QStringLiteral("domainStrategy"), QStringLiteral("UseIPv4"));
    }
    if (ConfigBuilder::isTransparentCaptureMode(opt.captureMode)) {
        echSockopt.insert(QStringLiteral("mark"), opt.mark);
    }
    if (echSockopt.isEmpty()) {
        return;
    }
    QJsonObject updatedTls = tls;
    updatedTls.insert(QStringLiteral("echSockopt"), echSockopt);
    QJsonObject updatedStream = *stream;
    updatedStream.insert(QStringLiteral("tlsSettings"), updatedTls);
    *stream = updatedStream;
}

QJsonObject buildRealitySettings(const Profile &p)
{
    QJsonObject reality;
    const QString sni = effectiveSni(p);
    if (!sni.isEmpty()) {
        reality.insert(QStringLiteral("serverName"), sni);
    }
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

// Flat client settings are accepted by Xray 26.11 and required by 26.12.
// In particular, VMess no longer declares an alterId JSON field.
QJsonObject buildVmess(const Profile &p)
{
    const QJsonObject settings{
        {QStringLiteral("address"), p.server}, {QStringLiteral("port"), p.port},
        {QStringLiteral("id"), p.credentialId},
        {QStringLiteral("security"), p.encryption.isEmpty() ? QStringLiteral("auto") : p.encryption}};
    return {{QStringLiteral("tag"), QString::fromLatin1(kOutboundTag)},
            {QStringLiteral("protocol"), QStringLiteral("vmess")},
            {QStringLiteral("settings"), settings}};
}

QJsonObject buildVless(const Profile &p)
{
    QJsonObject settings{
        {QStringLiteral("address"), p.server}, {QStringLiteral("port"), p.port},
        {QStringLiteral("id"), p.credentialId}, {QStringLiteral("encryption"), QStringLiteral("none")}};
    if (!p.flow.isEmpty() && vlessFlowApplicable(p))
        settings.insert(QStringLiteral("flow"), p.flow);
    return {{QStringLiteral("tag"), QString::fromLatin1(kOutboundTag)},
            {QStringLiteral("protocol"), QStringLiteral("vless")},
            {QStringLiteral("settings"), settings}};
}

QJsonObject buildTrojan(const Profile &p)
{
    const QJsonObject settings{
        {QStringLiteral("address"), p.server}, {QStringLiteral("port"), p.port},
        {QStringLiteral("password"), p.credentialPw}};
    return {{QStringLiteral("tag"), QString::fromLatin1(kOutboundTag)},
            {QStringLiteral("protocol"), QStringLiteral("trojan")},
            {QStringLiteral("settings"), settings}};
}

QJsonObject buildShadowsocks(const Profile &p)
{
    const QJsonObject settings{
        {QStringLiteral("address"), p.server}, {QStringLiteral("port"), p.port},
        {QStringLiteral("method"), p.ssMethod}, {QStringLiteral("password"), p.credentialPw}};
    return {{QStringLiteral("tag"), QString::fromLatin1(kOutboundTag)},
            {QStringLiteral("protocol"), QStringLiteral("shadowsocks")},
            {QStringLiteral("settings"), settings}};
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
    if (!p.supported || !p.unsupportedReason.trimmed().isEmpty()) {
        const QString reason = p.unsupportedReason.trimmed();
        return fail(kCodeProto010,
                    reason.isEmpty()
                        ? QStringLiteral("当前节点被标记为不支持，无法生成配置")
                        : QStringLiteral("当前节点不被支持：%1").arg(reason));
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
                  int *socksPort, int *httpPort, QString *errorCode,
                  int apiPort, int capturePort)
{
    const auto failWith = [errorCode]() {
        if (errorCode != nullptr) {
            *errorCode = QString::fromLatin1(kCodePort024);
        }
        return false;
    };
    if (socksPort == nullptr || httpPort == nullptr || !isPortInRange(socksBase)
        || !isPortInRange(httpBase) || (apiPort != 0 && !isPortInRange(apiPort))
        || (capturePort != 0 && !isPortInRange(capturePort))) {
        return failWith();
    }

    const auto portFree = [](int port) {
        QTcpServer probe;
        if (probe.listen(QHostAddress::LocalHost, static_cast<quint16>(port))) {
            probe.close();
            return true;
        }
        return false;
    };

    int socks = -1;
    for (int i = 0; i < kMaxPortTries; ++i) {
        const int candidate = socksBase + i;
        if (candidate > kMaxLocalPort) {
            break;
        }
        if (candidate == apiPort || candidate == capturePort || !portFree(candidate)) {
            continue;
        }
        socks = candidate;
        break;
    }
    if (socks < 0) {
        return failWith();
    }

    int http = -1;
    for (int i = 0; i < kMaxPortTries; ++i) {
        const int candidate = httpBase + i;
        if (candidate > kMaxLocalPort) {
            break;
        }
        if (candidate == socks || candidate == apiPort || candidate == capturePort) {
            continue;
        }
        if (portFree(candidate)) {
            http = candidate;
            break;
        }
    }

    if (http < 0) {
        return failWith();
    }

    *socksPort = socks;
    *httpPort = http;
    if (errorCode != nullptr) {
        errorCode->clear();
    }
    return true;
}

std::expected<std::pair<int, int>, QString> pickPortPair(int socksBase, int httpBase,
                                                         int apiPort)
{
    int socks = 0;
    int http = 0;
    QString code;
    if (!pickPortPair(socksBase, httpBase, &socks, &http, &code, apiPort)) {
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
    if (opt.statsEnabled && (opt.apiPort == opt.socksPort || opt.apiPort == opt.httpPort))
        return fail(kCodePort024, QStringLiteral("The statistics API requires a distinct local port"));
    if (opt.socksPort == opt.httpPort) {
        return fail(kCodePort024, QStringLiteral("本地 socks 与 http 端口不能相同：%1")
                                      .arg(opt.socksPort));
    }

    if (opt.probePort != 0 || !opt.probeToken.isEmpty()) {
        if (opt.routingMode == 2 || !isPortInRange(opt.probePort)
            || opt.probePort == opt.httpPort || opt.probePort == opt.socksPort
            || (opt.statsEnabled && opt.probePort == opt.apiPort)
            || (isTransparentCaptureMode(opt.captureMode) && opt.probePort == effectiveCapturePort(opt))
            || opt.probeToken.isEmpty() || opt.probeToken.toUtf8().size() > 255)
            return fail(kCodePort024, QStringLiteral("Invalid private health listener configuration"));
    }

    // Capture mode / capturePort / mark / TUN parameter validation
    // (docs §3.7, §7.3).
    if (opt.captureMode < ConfigBuilder::kCaptureModeLocalOnly
        || opt.captureMode > ConfigBuilder::kCaptureModeRedirect) {
        return fail(ConfigBuilder::kCodeCapture026,
                    QStringLiteral("captureMode 取值非法：%1（只允许 0=仅本地端口 / "
                                   "1=系统代理 / 2=TUN / 3=TPROXY / 4=REDIRECT）")
                        .arg(opt.captureMode));
    }

    // capturePort is meaningful only in TPROXY/REDIRECT; modes 0/1/2 ignore
    // it (docs §1.3 step 2: TUN validation ignores capturePort).
    int capturePort = 0;
    if (ConfigBuilder::isTransparentCaptureMode(opt.captureMode)) {
        if (opt.capturePort != 0 && !isPortInRange(opt.capturePort)) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("capturePort 越界：%1（必须 1..65535，0 表示自动选择）")
                            .arg(opt.capturePort));
        }
        capturePort = ConfigBuilder::effectiveCapturePort(opt);
        if (!isPortInRange(capturePort)) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("capturePort 自动选择失败：httpPort=%1 之后没有可用端口"
                                       "（必须 1..65535，且不能与本地端口冲突）")
                            .arg(opt.httpPort));
        }
        if (capturePort == opt.socksPort || capturePort == opt.httpPort
            || capturePort == opt.apiPort) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("capturePort 与本地端口冲突：%1（不能与 socksPort=%2 / "
                                       "httpPort=%3 / apiPort=%4 相同）")
                            .arg(capturePort)
                            .arg(opt.socksPort)
                            .arg(opt.httpPort)
                            .arg(opt.apiPort));
        }

        // mark is the only anti-loop defense (docs §4.1): it must be
        // positive, fit in int32 (sockopt.mark is int32), and differ from
        // tproxyMark. Compare against the canonical constant rather than
        // introducing a second literal.
        if (opt.mark < 1 || opt.mark > std::numeric_limits<qint32>::max()) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("mark 非法：%1（必须是 1..2^31-1 的正整数）")
                            .arg(opt.mark));
        }
        if (opt.mark == CaptureMode::kDefaultTproxyMark) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("mark 不能等于 tproxyMark（%1）：同值会让 xray 自己的"
                                       "出站被策略路由抓回 local 表，形成无限回环"
                                       "（docs §4.1）")
                            .arg(opt.mark));
        }
    }

    if (opt.captureMode == ConfigBuilder::kCaptureModeTun) {
        if (!tunDeviceNameValid(opt.tunDevice)) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("TUN 设备名非法：\"%1\"（只允许 1..%2 个 "
                                       "[A-Za-z0-9_.-] 字符，且不得为 \".\" / \"..\"）")
                            .arg(opt.tunDevice)
                            .arg(kMaxTunDeviceNameLength));
        }
        if (opt.tunMtu < 576 || opt.tunMtu > 9000) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("TUN MTU 非法：%1（必须在 576..9000 之间）")
                            .arg(opt.tunMtu));
        }
        if (!tunGatewayValid(opt.tunGateway)) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("TUN gateway 非法：\"%1\"（必须是合法 IPv4/IPv6 CIDR 或"
                                       "地址字面量，例如 "
                                       "198.18.0.1/15；该字段在 JSON 里是字符串数组）")
                            .arg(opt.tunGateway));
        }
        if (opt.tunAutoSystemRoutingTable.isEmpty()) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("TUN autoSystemRoutingTable 不能为空（必须是字符串数组，"
                                       "例如 [\"0.0.0.0/0\",\"::/0\"]）"));
        }
        for (const QString &cidr : std::as_const(opt.tunAutoSystemRoutingTable)) {
            if (!tunGatewayValid(cidr)) {
                return fail(ConfigBuilder::kCodeCapture026,
                            QStringLiteral("TUN autoSystemRoutingTable 元素非法：\"%1\""
                                           "（必须是合法 IPv4/IPv6 CIDR 或地址字面量，"
                                           "且该字段在 JSON 里是字符串数组）")
                                .arg(cidr));
            }
        }
        if (!tunOutboundsInterfaceValid(opt.tunOutboundsInterface)) {
            return fail(ConfigBuilder::kCodeCapture026,
                        QStringLiteral("TUN autoOutboundsInterface 非法：\"%1\""
                                       "（必须是 \"auto\" 或 1..15 个 [A-Za-z0-9_.-] 字符）")
                            .arg(opt.tunOutboundsInterface));
        }
    }

    if (auto bad = validateProfileForBuild(p)) {
        return *bad;
    }

    BuildResult result;
    result.ok = true;

    if (p.protocol == Protocol::Vless && !p.flow.isEmpty()
        && !vlessFlowApplicable(p)) {
        result.warnings << QStringLiteral(
            "[dropped] VLESS flow \"%1\" was omitted because it requires TCP "
            "transport with TLS or REALITY (transport=%2, security=%3).")
                               .arg(p.flow, transportName(p.transport),
                                    securityName(p.security));
    }
    if (opt.allowInsecure) {
        result.warnings << QStringLiteral(
            "[not supported] The current Xray core removed allowInsecure; this "
            "switch has no effect. Use a valid certificate, or use "
            "pinnedPeerCertSha256 / verifyPeerCertByName instead.");
    }
    if (p.protocol == Protocol::Vmess && p.alterId > 0) {
        result.warnings << QStringLiteral(
            "[downgraded] Legacy vmess node with alterId>0 was generated as "
            "AEAD (alterId=0)");
    }
    if ((p.security == Security::Tls || p.security == Security::Reality)
        && p.sni.trimmed().isEmpty()) {
        result.warnings << QStringLiteral(
                               "[fallback] Node did not provide SNI; using %1 as serverName")
                               .arg(effectiveSni(p));
    }
    if (p.protocol == Protocol::Hysteria2 && p.transport != Transport::Hysteria) {
        result.warnings << QStringLiteral(
            "[fixed] hysteria2 transport was forced to hysteria");
    }
    if ((p.protocol == Protocol::Vless || p.protocol == Protocol::Trojan)
        && p.security == Security::None && !isAddressAllowedWithoutTls(p.server)) {
        result.warnings
            << QStringLiteral("[limited] Xray core refuses %1 connections to "
                              "public addresses without TLS (%2); `-test` exits "
                              "with code 23. Confirm whether this node should "
                              "use tls/reality.")
                   .arg(protocolDisplayName(p.protocol), p.server);
    }

    QString logLevel = opt.logLevel.trimmed().toLower();
    if (logLevel != QLatin1String("info") && logLevel != QLatin1String("warning")) {
        result.warnings << QStringLiteral(
            "[config] Invalid logLevel \"%1\"; expected \"info\" or "
            "\"warning\"; falling back to \"info\".").arg(opt.logLevel);
        logLevel = QStringLiteral("info");
    }
    QJsonObject log;
    log.insert(QStringLiteral("loglevel"), logLevel);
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

    result.config.insert(QStringLiteral("inbounds"),
                         buildInbounds(opt, capturePort));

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
        outbound = buildProxyOutbound(p, QStringLiteral("socks"));
        break;
    case Protocol::Http:
        outbound = buildProxyOutbound(p, QStringLiteral("http"));
        break;
    case Protocol::Tuic:
    case Protocol::Unsupported:
        return fail(kCodeProto010, QStringLiteral("不支持的协议：%1")
                                       .arg(protocolDisplayName(p.protocol)));
    }

    const bool defaultShadowsocks =
        p.protocol == Protocol::Shadowsocks
        && p.transport == Transport::Tcp
        && p.security == Security::None;
    if (p.protocol != Protocol::Hysteria2 && !defaultShadowsocks) {
        auto stream = buildStreamSettings(p);
        if (!stream) {
            return stream.error();
        }
        outbound.insert(QStringLiteral("streamSettings"), *stream);
    }
    if (outbound.contains(QStringLiteral("streamSettings"))) {
        QJsonObject stream = outbound.value(QStringLiteral("streamSettings")).toObject();
        const bool hasDnsSection =
            opt.dnsEnabled || opt.captureMode == ConfigBuilder::kCaptureModeTun
            || ConfigBuilder::isTransparentCaptureMode(opt.captureMode);
        applyEchSocketOptions(&stream, opt, hasDnsSection);
        outbound.insert(QStringLiteral("streamSettings"), stream);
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
    if (opt.captureMode == ConfigBuilder::kCaptureModeTun && opt.tunSystemDnsToGateway) {
        QJsonObject dnsOut;
        dnsOut.insert(QStringLiteral("tag"), QString::fromLatin1(kTagDnsOut));
        dnsOut.insert(QStringLiteral("protocol"), QStringLiteral("dns"));
        dnsOut.insert(QStringLiteral("settings"), QJsonObject());
        outbounds.append(dnsOut);
    }

    // Anti-loop mark (docs §4.2, §7.4 item 2). Inject once after outbounds
    // are assembled: proxy and direct/freedom both dial out, and missing one
    // would let our own rules capture it and create a loop. blackhole does
    // not dial out and is skipped. TUN and modes 0/1 never get a mark
    // (§3.2 item 3, §4.1).
    if (ConfigBuilder::isTransparentCaptureMode(opt.captureMode)) {
        injectOutboundMark(&outbounds, opt.mark);
    }
    result.config.insert(QStringLiteral("outbounds"), outbounds);

    // Routing / DNS.
    QJsonArray rules;
    if (opt.probePort != 0) {
        // Keep custom rules (including direct, block and DNS) on normal traffic only.
        rules.append(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("field")},
            {QStringLiteral("inboundTag"), QJsonArray{QString::fromLatin1(ConfigBuilder::kTagProbeIn)}},
            {QStringLiteral("outboundTag"), QString::fromLatin1(kOutboundTag)}});
    }
    if (opt.captureMode == ConfigBuilder::kCaptureModeTun && opt.tunSystemDnsToGateway) {
        QJsonObject dnsRule;
        dnsRule.insert(QStringLiteral("type"), QStringLiteral("field"));
        dnsRule.insert(QStringLiteral("inboundTag"),
                       QJsonArray{QString::fromLatin1(ConfigBuilder::kTagTunIn)});
        dnsRule.insert(QStringLiteral("port"), QStringLiteral("53"));
        dnsRule.insert(QStringLiteral("outboundTag"), QString::fromLatin1(kTagDnsOut));
        rules.append(dnsRule);
    }
    const bool captureActive =
        opt.captureMode == ConfigBuilder::kCaptureModeTun
        || ConfigBuilder::isTransparentCaptureMode(opt.captureMode);
    // TUN without an explicit dns section used to forward every lookup to the
    // local ISP DNS (223.5.5.5), which is subject to on-path DNS poisoning
    // (for example aistudio.google.com / google.com resolved to unrelated
    // networks). Keep a direct resolver only for the proxy server hostname so
    // dialing the node never recurses into the proxy, and resolve everything
    // else through the proxy.
    const bool tunImplicitDns =
        opt.captureMode == ConfigBuilder::kCaptureModeTun && !opt.dnsEnabled;
    const bool tunRemoteDnsViaProxy = tunImplicitDns && opt.routingMode != 2;
    if (opt.dnsEnabled || captureActive) {
        // Xray's own DNS client sends upstream lookups through the routing
        // dispatcher. Without this rule the default proxy outbound is used and
        // resolving the proxy server's own domain recurses into DNS until it
        // times out (TUN) or the local resolver's upstream query is captured by
        // TPROXY/REDIRECT and loops back into the transparent inbound.
        if (tunRemoteDnsViaProxy) {
            QJsonObject nodeDnsRule;
            nodeDnsRule.insert(QStringLiteral("type"), QStringLiteral("field"));
            nodeDnsRule.insert(QStringLiteral("port"), QStringLiteral("53"));
            nodeDnsRule.insert(QStringLiteral("ip"),
                               QJsonArray{QStringLiteral("%1/32").arg(dnsDirectIpv4(opt))});
            nodeDnsRule.insert(QStringLiteral("outboundTag"),
                               QString::fromLatin1(kTagDirect));
            rules.append(nodeDnsRule);

            QJsonObject remoteDnsRule;
            remoteDnsRule.insert(QStringLiteral("type"), QStringLiteral("field"));
            remoteDnsRule.insert(QStringLiteral("port"), QStringLiteral("53"));
            remoteDnsRule.insert(QStringLiteral("ip"),
                                 QJsonArray{QStringLiteral("8.8.8.8/32"),
                                            QStringLiteral("8.8.4.4/32")});
            remoteDnsRule.insert(QStringLiteral("outboundTag"),
                                 QString::fromLatin1(kOutboundTag));
            rules.append(remoteDnsRule);
        } else {
            QJsonObject upstreamDnsRule;
            upstreamDnsRule.insert(QStringLiteral("type"), QStringLiteral("field"));
            upstreamDnsRule.insert(QStringLiteral("port"), QStringLiteral("53"));
            upstreamDnsRule.insert(QStringLiteral("outboundTag"),
                                   QString::fromLatin1(kTagDirect));
            rules.append(upstreamDnsRule);
        }
    }
    if (opt.statsEnabled) {
        QJsonObject apiRule;
        apiRule.insert(QStringLiteral("type"), QStringLiteral("field"));
        apiRule.insert(QStringLiteral("inboundTag"),
                       QJsonArray{QString::fromLatin1(kTagApiIn)});
        apiRule.insert(QStringLiteral("outboundTag"), QString::fromLatin1(kTagApi));
        rules.append(apiRule);
    }
    if (opt.adBlockEnabled && (opt.routingMode == 0 || opt.routingMode == 3)) {
        if (opt.geoAssetsAvailable) {
            QJsonObject adsRule;
            adsRule.insert(QStringLiteral("type"), QStringLiteral("field"));
            adsRule.insert(QStringLiteral("domain"),
                           QJsonArray{QStringLiteral("geosite:category-ads-all")});
            adsRule.insert(QStringLiteral("outboundTag"), QString::fromLatin1(kTagBlock));
            rules.append(adsRule);
        } else {
            result.warnings << QStringLiteral(
                "[skipped] Ad-block rule (geosite:category-ads-all) was skipped "
                "because geo assets are unavailable.");
        }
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

    QJsonArray dnsServers;
    if (tunImplicitDns) {
        const QString directDns = dnsDirectIpv4(opt);
        QString nodeHost = p.server.trimmed().toLower();
        while (nodeHost.endsWith(QLatin1Char('.')))
            nodeHost.chop(1);
        if (!nodeHost.isEmpty() && !isIpLiteralText(nodeHost)) {
            QJsonObject nodeServer;
            nodeServer.insert(QStringLiteral("address"), directDns);
            nodeServer.insert(QStringLiteral("domains"),
                              QJsonArray{QStringLiteral("full:%1").arg(nodeHost)});
            nodeServer.insert(QStringLiteral("skipFallback"), true);
            dnsServers.append(nodeServer);
        }
        if (tunRemoteDnsViaProxy) {
            // TCP DNS avoids both on-path UDP/53 poisoning and the upstream
            // node's UDP limitations; the routing rule below sends it through
            // the proxy outbound.
            dnsServers.append(QStringLiteral("tcp://8.8.8.8"));
            dnsServers.append(QStringLiteral("tcp://8.8.4.4"));
        } else {
            dnsServers.append(directDns);
        }
    } else {
        if (opt.dnsEnabled) {
            if (!opt.dnsRemote.trimmed().isEmpty()) {
                dnsServers.append(opt.dnsRemote.trimmed());
            }
            if (!opt.dnsDirect.trimmed().isEmpty()) {
                dnsServers.append(opt.dnsDirect.trimmed());
            }
        }
        if (captureActive) {
            QJsonArray independentServers;
            for (const QJsonValue &server : dnsServers) {
                if (independentDnsServer(server.toString())) {
                    independentServers.append(server);
                }
            }
            if (independentServers.isEmpty()) {
                independentServers.append(tunDnsServer(opt));
            }
            dnsServers = independentServers;
        }
    }
    if (opt.dnsEnabled || captureActive) {
        QJsonObject dns;
        dns.insert(QStringLiteral("servers"), dnsServers);
        dns.insert(QStringLiteral("queryStrategy"), QStringLiteral("UseIP"));
        result.config.insert(QStringLiteral("dns"), dns);
    }

    const QJsonArray inbounds = result.config.value(QStringLiteral("inbounds")).toArray();
    for (const QJsonValue &v : inbounds) {
        const QJsonObject in = v.toObject();
        // The TUN inbound has no port field (the TUN stack owns all traffic),
        // so skip port validation for it.
        if (in.value(QStringLiteral("protocol")).toString() == QStringLiteral("tun")) {
            continue;
        }
        const QJsonValue portValue = in.value(QStringLiteral("port"));
        const int port = portValue.toInt();
        if (!portValue.isDouble() || !isPortInRange(port)) {
            return fail(kCodePort024,
                        QStringLiteral("生成的 inbound 端口越界：%1（必须 1..65535）").arg(port));
        }
    }

    // Post-generation self-check (docs §4.6 items 3/5/6, §7.4 item 1).
    // xray -test silently accepts invalid values for settings.tproxy and
    // sockopt.tproxy, so these assertions must live here and cannot rely on
    // the core to reject them.
    if (auto bad = validateGeneratedConfig(opt, capturePort, result.config)) {
        return *bad;
    }
    if (ConfigBuilder::isTransparentCaptureMode(opt.captureMode)) {
        result.capturePort = capturePort;
    }

    result.ok = true;
    return result;
}

int effectiveCapturePort(const BuildOptions &opt)
{
    // Match the docs §3.7 pseudocode exactly (the helper must use the same
    // algorithm, otherwise the firewall's --on-port would differ from the
    // configured port):
    //   1..65535 is used directly; otherwise start at httpPort+1 for up to
    //   64 tries, wrap to 1024 when out of range, skip socks/http/api, and
    //   fall back to 10810.
    if (opt.capturePort >= 1 && opt.capturePort <= kMaxLocalPort) {
        return opt.capturePort;
    }
    qint64 port = static_cast<qint64>(opt.httpPort) + 1;
    for (int tries = 0; tries < 64; ++tries) {
        if (port < 1 || port > kMaxLocalPort) {
            port = 1024;
        }
        if (port != opt.socksPort && port != opt.httpPort && port != opt.apiPort) {
            return static_cast<int>(port);
        }
        ++port;
    }
    return 10810;
}

} // namespace ConfigBuilder
