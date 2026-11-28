#include "core/Profile.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>

#include <expected>

namespace {

// —— QVariant ↔ JSON ——
// lat / lon / latencyMs 允许为 null（"还没定位/还没测速"），
// 与"值是 0"是两种语义，必须能区分，所以不能简单用 toVariant/toDouble。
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

// 日期统一写 ISO-8601（含毫秒与时区）。读的时候两种都容忍 ——
// 用户手改文件时常写成纯日期。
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

// 读一个字段：主键优先，缺失时回落到别名。
// 别名只为兼容早期文件/任务书口径，主键永远优先，且**不产生第二份真相**。
QString withAlias(const QJsonObject &o, const QString &primary, const QString &alias)
{
    if (o.contains(primary)) {
        return stringOr(o, primary);
    }
    return stringOr(o, alias);
}

} // namespace

// ============================================================================
// 枚举 ↔ 落库字符串（JSON 键值口径，逐字对齐 CONTRACT §3.3 的 enum 列表）
// ============================================================================

QString protocolKey(Protocol p)
{
    switch (p) {
    case Protocol::Vmess:       return QStringLiteral("vmess");
    case Protocol::Vless:       return QStringLiteral("vless");
    case Protocol::Trojan:      return QStringLiteral("trojan");
    case Protocol::Shadowsocks: return QStringLiteral("shadowsocks");
    // 落库名是 hysteria2，**不是** hysteria。
    // "hysteria" 只出现在 config.json 的 outbound protocol 里（CONTRACT §5.3）。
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
    // 大小写不敏感：用户手改文件时大小写混杂，内核本身也不敏感。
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
    // hy2 / hysteria 也接受（落库统一 hysteria2，但读要容忍手改）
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
    // raw 是 tcp 的别名（内核都认，本项目统一写 tcp 以兼容旧版内核）
    if (k == QLatin1String("tcp") || k == QLatin1String("raw")) {
        return Transport::Tcp;
    }
    if (k == QLatin1String("ws") || k == QLatin1String("websocket")) {
        return Transport::Ws;
    }
    // gun 是 grpc 的旧别名，部分机场仍在用
    if (k == QLatin1String("grpc") || k == QLatin1String("gun")) {
        return Transport::Grpc;
    }
    // splithttp 是 xhttp 的旧名，配置层等价（CONTRACT §16-24）
    if (k == QLatin1String("xhttp") || k == QLatin1String("splithttp")) {
        return Transport::Xhttp;
    }
    if (k == QLatin1String("httpupgrade")) {
        return Transport::HttpUpgrade;
    }
    if (k == QLatin1String("hysteria")) {
        return Transport::Hysteria;
    }
    // h2 / http / quic / kcp / 未知 → 非法。
    // 调用方据此"跳过该节点"，绝不能悄悄落到 Tcp 上把必然连不上的节点当可用。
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
    // qa 72 格矩阵：reality × {tcp, grpc, xhttp} 全过；
    // reality × {ws, httpupgrade} 一律 exit 23
    // （"REALITY only supports RAW, XHTTP and gRPC for now."）。
    // 约束维度是**传输**，不是协议 —— 四个协议共用这一条，禁止分协议判断。
    return t == Transport::Tcp || t == Transport::Grpc || t == Transport::Xhttp;
}

// ============================================================================
// Profile —— 传输参数取值
// ============================================================================

QString Profile::effectivePath() const
{
    // xhttp / httpupgrade 有独立字段（任务书要求留存），但为空的回落 wsPath ——
    // 真实订阅里三种传输往往共用同一个 path，全填一遍很啰嗦。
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

// ============================================================================
// Profile —— JSON 互转（键名 = C++ 成员名，逐字对齐 CONTRACT §3.3）
// ============================================================================

QJsonObject Profile::toJson() const
{
    QJsonObject o;

    // —— 身份 ——
    o.insert(QStringLiteral("id"), id);
    o.insert(QStringLiteral("subscriptionId"), subscriptionId);

    // —— 显示 ——
    o.insert(QStringLiteral("name"), name);

    // —— 协议层 ——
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

    // —— 传输层 ——
    o.insert(QStringLiteral("transport"), transportName(transport));
    o.insert(QStringLiteral("security"), securityName(security));
    // 空串不写：让文件更短更可读，也避免"看起来有 sni 其实是空的"误导。
    if (!sni.isEmpty()) {
        o.insert(QStringLiteral("sni"), sni);
    }
    if (!alpn.isEmpty()) {
        o.insert(QStringLiteral("alpn"), stringListTo(alpn));
    }
    if (!fingerprint.isEmpty()) {
        o.insert(QStringLiteral("fingerprint"), fingerprint);
    }

    // —— REALITY（仅相关时写，避免给非 reality 节点塞无意义键）——
    if (!publicKey.isEmpty()) {
        o.insert(QStringLiteral("publicKey"), publicKey);
    }
    if (!shortId.isEmpty()) {
        o.insert(QStringLiteral("shortId"), shortId);
    }
    if (!spiderX.isEmpty()) {
        o.insert(QStringLiteral("spiderX"), spiderX);
    }

    // —— 传输专有 ——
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
    // xhttp 高级参数（T11）：空则不写键 —— 既有节点的 profiles.json 一个字节不变。
    if (!xhttpExtra.isEmpty()) {
        o.insert(QStringLiteral("xhttpExtra"), xhttpExtra);
    }
    if (!echConfigList.isEmpty()) {
        o.insert(QStringLiteral("echConfigList"), echConfigList);
    }

    // —— 溯源 ——
    // rawUri 必须是**已脱敏**的（Redact::uri 处理过）。
    // 注意：不写 `supported` —— 它是派生属性，由 protocol 反推（§3.1），
    // 落盘会制造第二处真相。
    o.insert(QStringLiteral("rawUri"), rawUri);
    o.insert(QStringLiteral("h2Migrated"), h2Migrated);

    // —— 展示与统计（null 语义必须保留）——
    o.insert(QStringLiteral("region"), region);
    o.insert(QStringLiteral("lat"), variantToJson(lat));
    o.insert(QStringLiteral("lon"), variantToJson(lon));
    o.insert(QStringLiteral("latencyMs"), variantToJson(latencyMs));
    o.insert(QStringLiteral("geoSource"), geoSource);

    // —— 时间 ——
    o.insert(QStringLiteral("createdAt"), dateToJson(createdAt));
    o.insert(QStringLiteral("updatedAt"), dateToJson(updatedAt));

    return o;
}

Profile Profile::fromJson(const QJsonObject &object)
{
    Profile p;

    // —— 身份 ——
    p.id = stringOr(object, QStringLiteral("id"));
    p.subscriptionId = stringOr(object, QStringLiteral("subscriptionId"));

    // —— 显示 ——
    p.name = stringOr(object, QStringLiteral("name"));

    // —— 协议层 ——
    if (object.contains(QStringLiteral("protocol"))) {
        p.protocol = protocolFromKey(stringOr(object, QStringLiteral("protocol")));
    }
    p.unsupportedScheme = stringOr(object, QStringLiteral("unsupportedScheme"));
    p.unsupportedReason = stringOr(object, QStringLiteral("unsupportedReason"));
    p.server = stringOr(object, QStringLiteral("server"));
    p.port = intOr(object, QStringLiteral("port"), 0);

    // 别名兼容：任务书口径叫 uuid / password / method
    p.credentialId = withAlias(object, QStringLiteral("credentialId"), QStringLiteral("uuid"));
    p.credentialPw =
        withAlias(object, QStringLiteral("credentialPw"), QStringLiteral("password"));
    p.ssMethod = withAlias(object, QStringLiteral("ssMethod"), QStringLiteral("method"));
    p.alterId = intOr(object, QStringLiteral("alterId"), 0);
    p.encryption = stringOr(object, QStringLiteral("encryption"));
    p.flow = stringOr(object, QStringLiteral("flow"));

    // —— 传输层 ——
    QString transportRaw;
    if (object.contains(QStringLiteral("transport"))) {
        transportRaw = stringOr(object, QStringLiteral("transport"));
    } else if (object.contains(QStringLiteral("network"))) {
        transportRaw = stringOr(object, QStringLiteral("network"));  // 别名兼容
    }
    if (!transportRaw.isEmpty()) {
        bool ok = true;
        p.transport = transportFromKey(transportRaw, &ok);
        if (!ok) {
            // 落库里出现 h2/http 这类已移除的枚举：不能当成可连节点，
            // 但也不能让整份文件读不出来 —— 标成不支持并留下原因。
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

    // —— 传输专有 ——
    // grpcServiceName 也有 serviceName 的写法（URI query 就是 serviceName）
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
    // xhttp 高级参数（T11）：缺字段 = 空（旧存档天然兼容）。
    p.xhttpExtra = object.value(QStringLiteral("xhttpExtra")).toObject();
    p.echConfigList = stringOr(object, QStringLiteral("echConfigList"));

    // —— 溯源 ——
    p.rawUri = stringOr(object, QStringLiteral("rawUri"));
    p.h2Migrated = boolOr(object, QStringLiteral("h2Migrated"), false);

    // —— 展示与统计 ——
    p.region = stringOr(object, QStringLiteral("region"));
    p.lat = jsonToVariant(object, QStringLiteral("lat"));
    p.lon = jsonToVariant(object, QStringLiteral("lon"));
    p.latencyMs = jsonToVariant(object, QStringLiteral("latencyMs"));
    p.geoSource = stringOr(object, QStringLiteral("geoSource"));

    // —— 时间 ——
    p.createdAt = dateFromJson(object.value(QStringLiteral("createdAt")));
    p.updatedAt = dateFromJson(object.value(QStringLiteral("updatedAt")));

    // —— 派生属性反推 ——
    // supported 落盘时**不写**（派生属性），读回来一律由 protocol 反推，
    // 这样即便有人手改 protocol 也不会出现"protocol=tuic 但 supported=true"。
    p.supported = isKernelSupported(p.protocol);

    return p;
}

// ============================================================================
// Profile —— 自检
// ============================================================================

std::expected<void, QString> Profile::validate() const
{
    // ① id：空 = 还是 draft（解析器产物），允许；有值就必须是 36 位，
    //    否则 ProfileStore 的索引会错位。
    if (!id.isEmpty() && id.size() != 36) {
        return std::unexpected(
            QStringLiteral("节点 id 必须是 36 位 UUID，实际 %1 位").arg(id.size()));
    }

    // ② 名称：空拒绝，超长拒绝（截断由解析器在解析期做，见 §3.1"截断不拒绝"）
    if (name.trimmed().isEmpty()) {
        return std::unexpected(QStringLiteral("节点名称不能为空"));
    }
    constexpr int kMaxNameLength = 64;
    if (name.size() > kMaxNameLength) {
        return std::unexpected(QStringLiteral("节点名称超过 %1 字符").arg(kMaxNameLength));
    }

    // ③ 服务器与端口
    if (server.trimmed().isEmpty()) {
        return std::unexpected(QStringLiteral("缺少服务器地址"));
    }
    if (port < 1 || port > 65535) {
        return std::unexpected(QStringLiteral("端口 %1 越界（必须 1..65535）").arg(port));
    }

    // ④ 内核不支持的协议：结构上允许入库（用户要求"能显示"），直接放行 ——
    //    灰显与禁止连接由 isKernelSupported() 决定，不是校验失败。
    if (!isKernelSupported(protocol)) {
        return {};
    }

    // ⑤ 凭据必填性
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

    // ⑥ vless 的 encryption 只能是 "none"（区分大小写，CONTRACT §5.3）：
    //    写成 "None"/"NONE" 内核会报 unsupported "encryption": None。
    if (protocol == Protocol::Vless && !encryption.isEmpty()
        && encryption != QLatin1String("none")) {
        return std::unexpected(
            QStringLiteral("vless 的 encryption 只能是 \"none\"，实际 \"%1\"").arg(encryption));
    }

    // ⑦ REALITY：公钥必填（唯一硬必填项，缺了内核报 empty "password"）
    //    且传输必须落在 {tcp, grpc, xhttp}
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

    // ⑧ hysteria 的传输与协议互相绑定（内核报 "not hysteria transport"）
    if (protocol == Protocol::Hysteria2 && transport != Transport::Hysteria) {
        return std::unexpected(QStringLiteral("hysteria2 的传输只能是 hysteria"));
    }
    if (transport == Transport::Hysteria && protocol != Protocol::Hysteria2) {
        return std::unexpected(QStringLiteral("hysteria 传输只对 hysteria2 协议有效"));
    }

    // ⑨ TLS/REALITY 必须有 SNI：-test 能过，但真实握手大概率失败，
    //    属于"配置合法 ≠ 能用"的典型（CONTRACT §5.4 要求这里也拦住）。
    if ((security == Security::Tls || security == Security::Reality)
        && sni.trimmed().isEmpty()) {
        return std::unexpected(QStringLiteral("TLS/REALITY 缺少 SNI"));
    }

    // ⑩ alterId 只记录、写配置恒 0，这里只做上界检查
    if (alterId < 0 || alterId > 65535) {
        return std::unexpected(QStringLiteral("alterId %1 越界").arg(alterId));
    }

    return {};
}
