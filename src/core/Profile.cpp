#include "core/Profile.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>

#include <expected>

namespace {

QJsonValue variantToJson(const QVariant &v)
{
    if (!v.isValid() || v.isNull()) {
        return QJsonValue(QJsonValue::Null);
    }
    return QJsonValue::fromVariant(v);
}

QVariant jsonToVariant(const QJsonObject &object, const QString &key)
{
    if (!object.contains(key)) {
        return QVariant();
    }
    const QJsonValue value = object.value(key);
    if (value.isNull() || value.isUndefined()) {
        return QVariant();
    }
    return value.toVariant();
}

QString dateToJson(const QDateTime &dt)
{
    return dt.isValid() ? dt.toString(Qt::ISODateWithMs) : QString();
}

QDateTime dateFromJson(const QJsonValue &value)
{
    if (!value.isString()) {
        return QDateTime();
    }
    const QString text = value.toString().trimmed();
    if (text.isEmpty()) {
        return QDateTime();
    }
    QDateTime dt = QDateTime::fromString(text, Qt::ISODateWithMs);
    if (!dt.isValid()) {
        dt = QDateTime::fromString(text, Qt::ISODate);
    }
    return dt;
}

QString stringOr(const QJsonObject &o, const QString &key)
{
    const QJsonValue v = o.value(key);
    return v.isString() ? v.toString() : QString();
}

int intOr(const QJsonObject &o, const QString &key, int fallback)
{
    const QJsonValue v = o.value(key);
    return v.isDouble() ? v.toInt(fallback) : fallback;
}

bool boolOr(const QJsonObject &o, const QString &key, bool fallback)
{
    const QJsonValue v = o.value(key);
    return v.isBool() ? v.toBool() : fallback;
}

QStringList stringListFrom(const QJsonValue &value)
{
    QStringList out;
    if (value.isArray()) {
        const QJsonArray arr = value.toArray();
        for (const QJsonValue &item : arr) {
            if (item.isString()) {
                out << item.toString();
            }
        }
    }
    return out;
}

QJsonArray stringListTo(const QStringList &list)
{
    QJsonArray arr;
    for (const QString &item : list) {
        arr.append(item);
    }
    return arr;
}

QString withAlias(const QJsonObject &o, const QString &primary, const QString &alias)
{
    if (o.contains(primary)) {
        return stringOr(o, primary);
    }
    return stringOr(o, alias);
}

} // namespace

QString protocolKey(Protocol p)
{
    switch (p) {
    case Protocol::Vmess:       return QStringLiteral("vmess");
    case Protocol::Vless:       return QStringLiteral("vless");
    case Protocol::Trojan:      return QStringLiteral("trojan");
    case Protocol::Shadowsocks: return QStringLiteral("shadowsocks");
    case Protocol::Hysteria2:   return QStringLiteral("hysteria2");
    case Protocol::Socks:       return QStringLiteral("socks");
    case Protocol::Http:        return QStringLiteral("http");
    case Protocol::Tuic:        return QStringLiteral("tuic");
    case Protocol::Unsupported: return QStringLiteral("unsupported");
    }
    return QStringLiteral("unsupported");
}

Protocol protocolFromKey(const QString &key, bool *ok = nullptr)
{
    const QString k = key.trimmed().toLower();
    if (ok != nullptr) {
        *ok = true;
    }
    if (k == QLatin1String("vmess")) {
        return Protocol::Vmess;
    }
    if (k == QLatin1String("vless")) {
        return Protocol::Vless;
    }
    if (k == QLatin1String("trojan")) {
        return Protocol::Trojan;
    }
    if (k == QLatin1String("shadowsocks") || k == QLatin1String("ss")) {
        return Protocol::Shadowsocks;
    }
    if (k == QLatin1String("hysteria2") || k == QLatin1String("hy2")
        || k == QLatin1String("hysteria")) {
        return Protocol::Hysteria2;
    }
    if (k == QLatin1String("socks") || k == QLatin1String("socks5")) {
        return Protocol::Socks;
    }
    if (k == QLatin1String("http")) {
        return Protocol::Http;
    }
    if (k == QLatin1String("tuic")) {
        return Protocol::Tuic;
    }
    if (k != QLatin1String("unsupported")) {
        if (ok != nullptr) {
            *ok = false;
        }
    }
    return Protocol::Unsupported;
}

Transport transportFromKey(const QString &key, bool *ok = nullptr)
{
    const QString k = key.trimmed().toLower();
    if (ok != nullptr) {
        *ok = true;
    }
    if (k == QLatin1String("tcp") || k == QLatin1String("raw")) {
        return Transport::Tcp;
    }
    if (k == QLatin1String("ws") || k == QLatin1String("websocket")) {
        return Transport::Ws;
    }
    if (k == QLatin1String("grpc") || k == QLatin1String("gun")) {
        return Transport::Grpc;
    }
    if (k == QLatin1String("xhttp") || k == QLatin1String("splithttp")) {
        return Transport::Xhttp;
    }
    if (k == QLatin1String("httpupgrade")) {
        return Transport::HttpUpgrade;
    }
    if (k == QLatin1String("hysteria")) {
        return Transport::Hysteria;
    }
    if (ok != nullptr) {
        *ok = false;
    }
    return Transport::Tcp;
}

Security securityFromKey(const QString &key, bool *ok = nullptr)
{
    const QString k = key.trimmed().toLower();
    if (ok != nullptr) {
        *ok = true;
    }
    if (k.isEmpty() || k == QLatin1String("none")) {
        return Security::None;
    }
    if (k == QLatin1String("tls") || k == QLatin1String("xtls")) {
        return Security::Tls;
    }
    if (k == QLatin1String("reality")) {
        return Security::Reality;
    }
    if (ok != nullptr) {
        *ok = false;
    }
    return Security::None;
}

bool isValidRealityTransport(Transport t)
{
    return t == Transport::Tcp || t == Transport::Grpc || t == Transport::Xhttp;
}

QString Profile::effectivePath() const
{
    if (transport == Transport::Xhttp && !xhttpPath.isEmpty()) {
        return xhttpPath;
    }
    if (transport == Transport::HttpUpgrade && !httpupgradePath.isEmpty()) {
        return httpupgradePath;
    }
    return wsPath;
}

QString Profile::effectiveHost() const
{
    if (transport == Transport::Xhttp && !xhttpHost.isEmpty()) {
        return xhttpHost;
    }
    if (transport == Transport::HttpUpgrade && !httpupgradeHost.isEmpty()) {
        return httpupgradeHost;
    }
    return wsHost;
}

QJsonObject Profile::toJson() const
{
    QJsonObject o;

    o.insert(QStringLiteral("id"), id);
    o.insert(QStringLiteral("subscriptionId"), subscriptionId);

    o.insert(QStringLiteral("name"), name);

    o.insert(QStringLiteral("protocol"), protocolKey(protocol));
    o.insert(QStringLiteral("unsupportedScheme"), unsupportedScheme);
    o.insert(QStringLiteral("unsupportedReason"), unsupportedReason);
    o.insert(QStringLiteral("server"), server);
    o.insert(QStringLiteral("port"), port);
    o.insert(QStringLiteral("credentialId"), credentialId);
    o.insert(QStringLiteral("credentialPw"), credentialPw);
    o.insert(QStringLiteral("ssMethod"), ssMethod);
    o.insert(QStringLiteral("alterId"), alterId);
    if (!encryption.isEmpty()) {
        o.insert(QStringLiteral("encryption"), encryption);
    }
    o.insert(QStringLiteral("flow"), flow);

    o.insert(QStringLiteral("transport"), transportName(transport));
    o.insert(QStringLiteral("security"), securityName(security));
    if (!sni.isEmpty()) {
        o.insert(QStringLiteral("sni"), sni);
    }
    if (!alpn.isEmpty()) {
        o.insert(QStringLiteral("alpn"), stringListTo(alpn));
    }
    if (!fingerprint.isEmpty()) {
        o.insert(QStringLiteral("fingerprint"), fingerprint);
    }

    if (!publicKey.isEmpty()) {
        o.insert(QStringLiteral("publicKey"), publicKey);
    }
    if (!shortId.isEmpty()) {
        o.insert(QStringLiteral("shortId"), shortId);
    }
    if (!spiderX.isEmpty()) {
        o.insert(QStringLiteral("spiderX"), spiderX);
    }

    o.insert(QStringLiteral("wsPath"), wsPath);
    o.insert(QStringLiteral("wsHost"), wsHost);
    o.insert(QStringLiteral("grpcServiceName"), grpcServiceName);
    o.insert(QStringLiteral("grpcMultiMode"), grpcMultiMode);
    if (!xhttpMode.isEmpty()) {
        o.insert(QStringLiteral("xhttpMode"), xhttpMode);
    }
    if (!xhttpPath.isEmpty()) {
        o.insert(QStringLiteral("xhttpPath"), xhttpPath);
    }
    if (!xhttpHost.isEmpty()) {
        o.insert(QStringLiteral("xhttpHost"), xhttpHost);
    }
    if (!httpupgradePath.isEmpty()) {
        o.insert(QStringLiteral("httpupgradePath"), httpupgradePath);
    }
    if (!httpupgradeHost.isEmpty()) {
        o.insert(QStringLiteral("httpupgradeHost"), httpupgradeHost);
    }
    if (!xhttpExtra.isEmpty()) {
        o.insert(QStringLiteral("xhttpExtra"), xhttpExtra);
    }
    if (!echConfigList.isEmpty()) {
        o.insert(QStringLiteral("echConfigList"), echConfigList);
    }

    o.insert(QStringLiteral("rawUri"), rawUri);
    o.insert(QStringLiteral("h2Migrated"), h2Migrated);

    o.insert(QStringLiteral("region"), region);
    o.insert(QStringLiteral("lat"), variantToJson(lat));
    o.insert(QStringLiteral("lon"), variantToJson(lon));
    o.insert(QStringLiteral("latencyMs"), variantToJson(latencyMs));
    o.insert(QStringLiteral("geoSource"), geoSource);

    o.insert(QStringLiteral("createdAt"), dateToJson(createdAt));
    o.insert(QStringLiteral("updatedAt"), dateToJson(updatedAt));

    return o;
}

Profile Profile::fromJson(const QJsonObject &object)
{
    Profile p;

    p.id = stringOr(object, QStringLiteral("id"));
    p.subscriptionId = stringOr(object, QStringLiteral("subscriptionId"));

    p.name = stringOr(object, QStringLiteral("name"));

    if (object.contains(QStringLiteral("protocol"))) {
        p.protocol = protocolFromKey(stringOr(object, QStringLiteral("protocol")));
    }
    p.unsupportedScheme = stringOr(object, QStringLiteral("unsupportedScheme"));
    p.unsupportedReason = stringOr(object, QStringLiteral("unsupportedReason"));
    p.server = stringOr(object, QStringLiteral("server"));
    p.port = intOr(object, QStringLiteral("port"), 0);

    p.credentialId = withAlias(object, QStringLiteral("credentialId"), QStringLiteral("uuid"));
    p.credentialPw =
        withAlias(object, QStringLiteral("credentialPw"), QStringLiteral("password"));
    p.ssMethod = withAlias(object, QStringLiteral("ssMethod"), QStringLiteral("method"));
    p.alterId = intOr(object, QStringLiteral("alterId"), 0);
    p.encryption = stringOr(object, QStringLiteral("encryption"));
    p.flow = stringOr(object, QStringLiteral("flow"));

    QString transportRaw;
    if (object.contains(QStringLiteral("transport"))) {
        transportRaw = stringOr(object, QStringLiteral("transport"));
    } else if (object.contains(QStringLiteral("network"))) {
        transportRaw = stringOr(object, QStringLiteral("network"));
    }
    if (!transportRaw.isEmpty()) {
        bool ok = true;
        p.transport = transportFromKey(transportRaw, &ok);
        if (!ok) {
            p.transport = Transport::Tcp;
            p.protocol = Protocol::Unsupported;
            p.supported = false;
            if (p.unsupportedReason.isEmpty()) {
                p.unsupportedReason =
                    QStringLiteral("不支持的传输方式（Xray 内核已不再支持 h2/http）");
            }
            if (p.unsupportedScheme.isEmpty()) {
                p.unsupportedScheme = transportRaw;
            }
        }
    }

    if (object.contains(QStringLiteral("security"))) {
        p.security = securityFromKey(stringOr(object, QStringLiteral("security")));
    }

    p.sni = withAlias(object, QStringLiteral("sni"), QStringLiteral("tlsServerName"));
    p.alpn = stringListFrom(object.value(QStringLiteral("alpn")));
    p.fingerprint = stringOr(object, QStringLiteral("fingerprint"));

    // —— REALITY ——
    p.publicKey =
        withAlias(object, QStringLiteral("publicKey"), QStringLiteral("realityPublicKey"));
    p.shortId = withAlias(object, QStringLiteral("shortId"), QStringLiteral("realityShortId"));
    p.spiderX = withAlias(object, QStringLiteral("spiderX"), QStringLiteral("realitySpiderX"));

    p.grpcServiceName =
        withAlias(object, QStringLiteral("grpcServiceName"), QStringLiteral("serviceName"));
    p.grpcMultiMode = boolOr(object, QStringLiteral("grpcMultiMode"), false);
    p.wsPath = stringOr(object, QStringLiteral("wsPath"));
    p.wsHost = stringOr(object, QStringLiteral("wsHost"));
    p.xhttpMode = stringOr(object, QStringLiteral("xhttpMode"));
    p.xhttpPath = stringOr(object, QStringLiteral("xhttpPath"));
    p.xhttpHost = stringOr(object, QStringLiteral("xhttpHost"));
    p.httpupgradePath = stringOr(object, QStringLiteral("httpupgradePath"));
    p.httpupgradeHost = stringOr(object, QStringLiteral("httpupgradeHost"));
    p.xhttpExtra = object.value(QStringLiteral("xhttpExtra")).toObject();
    p.echConfigList = stringOr(object, QStringLiteral("echConfigList"));

    p.rawUri = stringOr(object, QStringLiteral("rawUri"));
    p.h2Migrated = boolOr(object, QStringLiteral("h2Migrated"), false);

    p.region = stringOr(object, QStringLiteral("region"));
    p.lat = jsonToVariant(object, QStringLiteral("lat"));
    p.lon = jsonToVariant(object, QStringLiteral("lon"));
    p.latencyMs = jsonToVariant(object, QStringLiteral("latencyMs"));
    p.geoSource = stringOr(object, QStringLiteral("geoSource"));

    p.createdAt = dateFromJson(object.value(QStringLiteral("createdAt")));
    p.updatedAt = dateFromJson(object.value(QStringLiteral("updatedAt")));

    p.supported = isKernelSupported(p.protocol);

    return p;
}

std::expected<void, QString> Profile::validate() const
{
    if (!id.isEmpty() && id.size() != 36) {
        return std::unexpected(
            QStringLiteral("节点 id 必须是 36 位 UUID，实际 %1 位").arg(id.size()));
    }

    if (name.trimmed().isEmpty()) {
        return std::unexpected(QStringLiteral("节点名称不能为空"));
    }
    constexpr int kMaxNameLength = 64;
    if (name.size() > kMaxNameLength) {
        return std::unexpected(QStringLiteral("节点名称超过 %1 字符").arg(kMaxNameLength));
    }

    if (server.trimmed().isEmpty()) {
        return std::unexpected(QStringLiteral("缺少服务器地址"));
    }
    if (port < 1 || port > 65535) {
        return std::unexpected(QStringLiteral("端口 %1 越界（必须 1..65535）").arg(port));
    }

    if (!isKernelSupported(protocol)) {
        return {};
    }

    switch (protocol) {
    case Protocol::Vmess:
    case Protocol::Vless:
        if (credentialId.isEmpty()) {
            return std::unexpected(QStringLiteral("缺少 uuid"));
        }
        break;
    case Protocol::Trojan:
    case Protocol::Hysteria2:
        if (credentialPw.isEmpty()) {
            return std::unexpected(QStringLiteral("缺少密码"));
        }
        break;
    case Protocol::Shadowsocks:
        if (credentialPw.isEmpty()) {
            return std::unexpected(QStringLiteral("缺少密码"));
        }
        if (ssMethod.isEmpty()) {
            return std::unexpected(QStringLiteral("缺少加密方式"));
        }
        break;
    case Protocol::Socks:
    case Protocol::Http:
    case Protocol::Tuic:
    case Protocol::Unsupported:
        break;
    }

    if (protocol == Protocol::Vless && !encryption.isEmpty()
        && encryption != QLatin1String("none")) {
        return std::unexpected(
            QStringLiteral("vless 的 encryption 只能是 \"none\"，实际 \"%1\"").arg(encryption));
    }

    if (security == Security::Reality) {
        if (publicKey.isEmpty()) {
            return std::unexpected(QStringLiteral("REALITY 缺少公钥（pbk）"));
        }
        if (!isValidRealityTransport(transport)) {
            return std::unexpected(
                QStringLiteral("REALITY 仅支持 tcp/grpc/xhttp 传输，实际 %1")
                    .arg(transportName(transport)));
        }
    }

    if (protocol == Protocol::Hysteria2 && transport != Transport::Hysteria) {
        return std::unexpected(QStringLiteral("hysteria2 的传输只能是 hysteria"));
    }
    if (transport == Transport::Hysteria && protocol != Protocol::Hysteria2) {
        return std::unexpected(QStringLiteral("hysteria 传输只对 hysteria2 协议有效"));
    }

    if ((security == Security::Tls || security == Security::Reality)
        && sni.trimmed().isEmpty()) {
        return std::unexpected(QStringLiteral("TLS/REALITY 缺少 SNI"));
    }

    if (alterId < 0 || alterId > 65535) {
        return std::unexpected(QStringLiteral("alterId %1 越界").arg(alterId));
    }

    return {};
}
