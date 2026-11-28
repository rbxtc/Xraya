//
// UriParser.cpp —— 解析器入口、注册表、公共切分工具、订阅元信息（CONTRACT §4.1/§4.2/§4.9）
//
// 本文件里**故意**没有任何具体协议的 if/switch：
//   协议实现全在 parse_*.cpp 里通过 XRAYA_REGISTER_SCHEME 自注册，
//   找不到注册项就返回 XE-NODE-PROTO-010（不是崩溃、不是异常）。
//   这样加协议 = 新增一个 .cpp，不用回来改这里（§4.1.1 的返工预防）。
//

#include "UriParser.h"

#include "Base64.h"
#include "ClashSubset.h"
#include "SingBoxSubset.h"
#include "SubscriptionDecoder.h"
#include "XhttpExtra.h"
#include "YamlLite.h"
#include "parse_internal.h"

#include <QUrl>
#include <QUrlQuery>

#include <map>

namespace UriParser {

// ============================================================================
// 注册表（§4.1.1）
// ============================================================================

namespace detail {

namespace {

// 用函数内 static 而不是全局变量，规避"静态初始化顺序"问题：
// 各 parse_*.cpp 的静态注册器在动态初始化期调用 registerScheme，
// 如果注册表本身是另一个 TU 的全局对象，谁先构造是不确定的（经典 static init order fiasco）。
// 局部静态变量在 C++11 起保证"首次使用时构造"，因此必定已就绪。
std::map<QString, ParseOutcome (*)(const QString &)> &registry()
{
    static std::map<QString, ParseOutcome (*)(const QString &)> table;
    return table;
}

} // namespace

void registerScheme(const QString &scheme, ParseOutcome (*fn)(const QString &))
{
    if (scheme.isEmpty() || fn == nullptr) {
        return;
    }
    registry().insert_or_assign(scheme.toLower(), fn); // 后注册者覆盖（便于测试替身）
}

SchemeRegistrar::SchemeRegistrar(const char *scheme, ParseOutcome (*fn)(const QString &))
{
    if (scheme != nullptr) {
        registerScheme(QString::fromUtf8(scheme), fn);
    }
}

ParseOutcome (*lookup(const QString &scheme))(const QString &)
{
    const auto &table = registry();
    const auto it = table.find(scheme.toLower());
    return it == table.end() ? nullptr : it->second;
}

// ============================================================================
// 名称（§4.2 第 2 步 + §3.1 的 64 字符截断）
// ============================================================================

QString finalizeName(const QString &rawName, const QString &fallback)
{
    QString name = rawName.trimmed();

    // 截断：按 UTF-16 单元上限 64。注意代理对（emoji）占 2 个单元，
    // 若在代理对中间切开会产生半个字符 —— 所以切点落在高位代理上时回退一位。
    if (name.size() > kMaxNameLength) {
        name.truncate(kMaxNameLength);
        if (!name.isEmpty() && name.at(name.size() - 1).isHighSurrogate()) {
            name.chop(1);
        }
        name = name.trimmed();
    }

    if (name.isEmpty()) {
        name = fallback.trimmed();
    }
    // 兜底：连 fallback 都空（极端残行）也不留空名，否则 UI 列表出现空行。
    if (name.isEmpty()) {
        name = QStringLiteral("未命名节点");
    }
    if (name.size() > kMaxNameLength) {
        name.truncate(kMaxNameLength);
        if (!name.isEmpty() && name.at(name.size() - 1).isHighSurrogate()) {
            name.chop(1);
        }
    }
    return name;
}

// ============================================================================
// URI 切分（§4.2 的 1–4 步；**禁止** QUrl::fromUserInput 一把梭）
// ============================================================================

bool splitUri(const QString &uri, UriParts *out, ParseError *err)
{
    if (out == nullptr) {
        return false;
    }
    *out = UriParts{};

    const QString text = uri.trimmed();
    if (text.isEmpty()) {
        if (err != nullptr) {
            *err = ParseError{codes::kSubFormat, {}, QStringLiteral("空行不是分享链接")};
        }
        return false;
    }

    // ① 取 scheme：第一个 "://" 之前，小写化。没有 "://" → XE-SUB-FMT-004
    const qsizetype schemeEnd = text.indexOf(QStringLiteral("://"));
    if (schemeEnd <= 0) {
        if (err != nullptr) {
            *err = ParseError{codes::kSubFormat, {}, QStringLiteral("不是 xxx:// 形式的分享链接")};
        }
        return false;
    }
    out->scheme = text.left(schemeEnd).trimmed().toLower();
    if (out->scheme.isEmpty()) {
        if (err != nullptr) {
            *err = ParseError{codes::kSubFormat, {}, QStringLiteral("分享链接缺少协议名")};
        }
        return false;
    }

    QString rest = text.mid(schemeEnd + 3);

    // ② 切 fragment：全文里**第一个 '#'** 之后的部分 → name（原文，解码在 finalizeName 之外做）
    const qsizetype hashPos = rest.indexOf(QLatin1Char('#'));
    if (hashPos >= 0) {
        out->hasFragment = true;
        out->fragmentRaw = rest.mid(hashPos + 1);
        rest.truncate(hashPos);
    }

    // ③ 去掉 fragment 后再切 query：**第一个 '?'** 之后的部分
    const qsizetype questionPos = rest.indexOf(QLatin1Char('?'));
    if (questionPos >= 0) {
        out->hasQuery = true;
        out->queryRaw = rest.mid(questionPos + 1);
        rest.truncate(questionPos);
    }

    // ④ 剩余 = authority（可能带 '/' 路径，如 ss 的 "/?plugin="）
    const qsizetype slashPos = rest.indexOf(QLatin1Char('/'));
    if (slashPos >= 0) {
        out->pathRaw = rest.mid(slashPos);
        out->authorityAndPath = rest.left(slashPos);
    } else {
        out->authorityAndPath = rest;
    }
    return true;
}

bool splitHostPort(const QString &authority, QString *userinfo, bool *hasUserInfo,
                   QString *host, QString *portText)
{
    QString body = authority;

    // userinfo：'@' **最后一个**之前的部分（密码里允许出现 '@'）
    bool hasAt = false;
    const qsizetype atPos = body.lastIndexOf(QLatin1Char('@'));
    if (atPos >= 0) {
        hasAt = true;
        if (userinfo != nullptr) {
            *userinfo = body.left(atPos);
        }
        body = body.mid(atPos + 1);
    } else if (userinfo != nullptr) {
        userinfo->clear();
    }
    if (hasUserInfo != nullptr) {
        *hasUserInfo = hasAt;
    }

    // IPv6 字面量：[::1]:443 —— ']' 之后的 ':' 才是端口分隔符
    QString port;
    QString hostPart;
    if (body.startsWith(QLatin1Char('['))) {
        const qsizetype closeBracket = body.indexOf(QLatin1Char(']'));
        if (closeBracket > 0) {
            hostPart = body.left(closeBracket + 1); // 保留方括号
            const qsizetype colon = body.indexOf(QLatin1Char(':'), closeBracket);
            if (colon >= 0) {
                port = body.mid(colon + 1);
            }
        } else {
            hostPart = body; // 残缺的 IPv6，原样交给后续校验去拒
        }
    } else {
        const qsizetype colon = body.lastIndexOf(QLatin1Char(':'));
        if (colon >= 0) {
            hostPart = body.left(colon);
            port = body.mid(colon + 1);
        } else {
            hostPart = body;
        }
    }

    if (host != nullptr) {
        *host = stripBrackets(hostPart);
    }
    if (portText != nullptr) {
        *portText = port;
    }
    return true;
}

QString stripBrackets(const QString &host)
{
    // 落库与展示统一去掉方括号（IPv6 地址本体）；生成配置时由 ConfigBuilder 决定是否加回。
    if (host.size() >= 2 && host.startsWith(QLatin1Char('[')) && host.endsWith(QLatin1Char(']'))) {
        return host.mid(1, host.size() - 2);
    }
    return host;
}

bool parsePortText(const QString &text, int *port, ParseError *err)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        if (err != nullptr) {
            *err = ParseError{codes::kNodeField, QStringLiteral("port"),
                              QStringLiteral("缺少端口")};
        }
        return false;
    }
    bool ok = false;
    const int value = trimmed.toInt(&ok);
    // 端口必须是纯十进制数字（"443abc" 的 toInt 会成功，这里要挡掉）
    if (!ok || value < 1 || value > 65535) {
        if (err != nullptr) {
            *err = ParseError{codes::kNodeValue, QStringLiteral("port"),
                              QStringLiteral("端口必须是 1 到 65535 之间的整数")};
        }
        return false;
    }
    for (const QChar c : trimmed) {
        if (!c.isDigit()) {
            if (err != nullptr) {
                *err = ParseError{codes::kNodeValue, QStringLiteral("port"),
                                  QStringLiteral("端口必须是纯数字")};
            }
            return false;
        }
    }
    if (port != nullptr) {
        *port = value;
    }
    return true;
}

bool isSelfLoop(const QString &host, int port)
{
    // 自环节点会把流量打回本机 inbound，表现为"连上就断"，必须跳过（SPEC 自反族）
    static const QStringList kLocalHosts = {
        QStringLiteral("127.0.0.1"),
        QStringLiteral("localhost"),
        QStringLiteral("::1"),
        QStringLiteral("0.0.0.0"),
    };
    if (!kLocalHosts.contains(host, Qt::CaseInsensitive)) {
        return false;
    }
    return port == kDefaultSocksPort || port == kDefaultHttpPort;
}

// ============================================================================
// query 取值
// ============================================================================

namespace {

// 手写 query 解析而不是 QUrlQuery：QUrlQuery 会按 RFC 处理 '+' 与重复键，
// 而订阅里的值（如 ss 的 base64、路径里的 ?ed=2048）必须**逐字**保留。
// 规则（§4.5）：同名键取**第一个**；值做一次 percent-decode。
QStringList queryEntriesRaw(const QString &queryRaw)
{
    return queryRaw.split(QLatin1Char('&'), Qt::SkipEmptyParts);
}

QString percentDecode(const QString &value)
{
    // QUrl::fromPercentEncoding 走 UTF-8，emoji/中文能正确还原。
    return QUrl::fromPercentEncoding(value.toUtf8());
}

bool keyEquals(const QString &a, const QString &b)
{
    return a.compare(b, Qt::CaseInsensitive) == 0;
}

} // namespace

QString queryValue(const QString &queryRaw, const QString &key)
{
    const QStringList entries = queryEntriesRaw(queryRaw);
    for (const QString &entry : entries) {
        const qsizetype eq = entry.indexOf(QLatin1Char('='));
        const QString entryKey = (eq >= 0) ? entry.left(eq) : entry;
        if (!keyEquals(entryKey, key)) {
            continue;
        }
        const QString rawValue = (eq >= 0) ? entry.mid(eq + 1) : QString();
        return percentDecode(rawValue);
    }
    return QString();
}

bool queryHas(const QString &queryRaw, const QString &key)
{
    const QStringList entries = queryEntriesRaw(queryRaw);
    for (const QString &entry : entries) {
        const qsizetype eq = entry.indexOf(QLatin1Char('='));
        const QString entryKey = (eq >= 0) ? entry.left(eq) : entry;
        if (keyEquals(entryKey, key)) {
            return true;
        }
    }
    return false;
}

bool isAllowInsecureKey(const QString &key)
{
    // §4.5-D 的完整清单：值一律丢弃，字段不进 Profile（Profile 里压根没有该字段）
    static const QStringList kKeys = {
        QStringLiteral("allowinsecure"),
        QStringLiteral("allow_insecure"),
        QStringLiteral("insecure"),
        QStringLiteral("skip-cert-verify"),
        QStringLiteral("skip_cert_verify"),
        QStringLiteral("verify_cert"),
        QStringLiteral("verifycert"),
    };
    for (const QString &candidate : kKeys) {
        if (keyEquals(key, candidate)) {
            return true;
        }
    }
    return false;
}

bool hasAllowInsecureKey(const QString &queryRaw)
{
    const QStringList entries = queryEntriesRaw(queryRaw);
    for (const QString &entry : entries) {
        const qsizetype eq = entry.indexOf(QLatin1Char('='));
        const QString entryKey = (eq >= 0) ? entry.left(eq) : entry;
        if (isAllowInsecureKey(entryKey)) {
            return true;
        }
    }
    return false;
}

QStringList splitCommaList(const QString &value)
{
    QStringList out;
    const QStringList parts = percentDecode(value).split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        const QString trimmed = part.trimmed();
        if (!trimmed.isEmpty()) {
            out << trimmed;
        }
    }
    return out;
}

QString firstOfCommaList(const QString &value, bool *hadExtra)
{
    const QStringList parts = splitCommaList(value);
    if (hadExtra != nullptr) {
        *hadExtra = parts.size() > 1;
    }
    return parts.isEmpty() ? QString() : parts.first();
}

// ============================================================================
// 传输层映射与组合校验（§4.4 / §4.5-B / §4.5-C / §4.5-E）
// ============================================================================

bool mapTransport(const QString &type, Transport *out, bool *h2Migrated, bool *unsupported,
                  QString *detail)
{
    const QString t = percentDecode(type).trimmed().toLower();

    if (h2Migrated != nullptr) {
        *h2Migrated = false;
    }
    if (unsupported != nullptr) {
        *unsupported = false;
    }

    // 缺省 = tcp（vless/trojan 的缺省；vmess 由调用方先填空串）
    if (t.isEmpty() || t == QLatin1String("tcp") || t == QLatin1String("raw")) {
        if (out != nullptr) {
            *out = Transport::Tcp;
        }
        return true;
    }
    if (t == QLatin1String("ws") || t == QLatin1String("websocket")) {
        if (out != nullptr) {
            *out = Transport::Ws;
        }
        return true;
    }
    if (t == QLatin1String("grpc")) {
        if (out != nullptr) {
            *out = Transport::Grpc;
        }
        return true;
    }
    if (t == QLatin1String("httpupgrade")) {
        if (out != nullptr) {
            *out = Transport::HttpUpgrade;
        }
        return true;
    }
    if (t == QLatin1String("xhttp") || t == QLatin1String("splithttp")) {
        if (out != nullptr) {
            *out = Transport::Xhttp;
        }
        return true;
    }
    // h2 / http → XHTTP 迁移（SPEC B23：**绝不生成 network:"h2"/"http"**）
    // 但**不得静默迁移**：h2Migrated=true 让 UI 打 "h2→xhttp" 标记并记
    // XE-NODE-HTTP-MIGRATED-014 说明，否则用户会以为"连接失败是软件坏了"。
    if (t == QLatin1String("h2") || t == QLatin1String("http")) {
        if (out != nullptr) {
            *out = Transport::Xhttp;
        }
        if (h2Migrated != nullptr) {
            *h2Migrated = true;
        }
        return true;
    }

    // quic / kcp / gun / meek / http2 / 其余未知 → 内核不支持该传输
    if (unsupported != nullptr) {
        *unsupported = true;
    }
    if (detail != nullptr) {
        *detail = QStringLiteral("传输方式 %1 不被当前内核支持").arg(t);
    }
    return false;
}

bool validateCombination(Transport transport, Security security, QString *reason)
{
    // 约束维度是**传输**，不是协议（§4.5-E）：
    //   reality × {tcp, grpc, xhttp} 合法（vmess/vless/trojan/ss 一律如此）
    //   reality × {ws, httpupgrade} 非法 —— 内核逐字报
    //   "REALITY only supports RAW, XHTTP and gRPC for now."
    if (security != Security::Reality) {
        return true;
    }
    switch (transport) {
    case Transport::Tcp:
    case Transport::Grpc:
    case Transport::Xhttp:
        return true;
    case Transport::Ws:
    case Transport::HttpUpgrade:
    case Transport::Hysteria:
        if (reason != nullptr) {
            *reason = QStringLiteral("REALITY 不支持该传输方式");
        }
        return false;
    }
    return true;
}

QString normalizeFingerprint(const QString &fp, QStringList *warnings)
{
    const QString value = percentDecode(fp).trimmed().toLower();
    if (value.isEmpty()) {
        return QString();
    }
    static const QStringList kDirect = {
        QStringLiteral("chrome"),
        QStringLiteral("firefox"),
        QStringLiteral("safari"),
        QStringLiteral("random"),
    };
    if (kDirect.contains(value)) {
        return value;
    }
    // ios / android / edge 在 uTLS 里有对应实现，但本项目统一归一到 chrome（§4.5-B）
    static const QStringList kNormalized = {
        QStringLiteral("ios"),
        QStringLiteral("android"),
        QStringLiteral("edge"),
    };
    if (warnings != nullptr) {
        if (kNormalized.contains(value)) {
            warnings->append(QStringLiteral("[归一] 指纹 %1 已统一按 chrome 生成").arg(value));
        } else {
            warnings->append(QStringLiteral("[归一] 未知指纹已按 chrome 生成"));
        }
    }
    return QStringLiteral("chrome");
}

bool isSupportedSsMethod(const QString &method)
{
    // 【实测口径】Xray 26.11.9 只认这五种（表见 SPEC §分享链接字段映射）。
    // 老加密（rc4-md5 / aes-256-cfb / ...）内核直接拒绝，必须在解析层挡掉，
    // 否则用户看到的是"节点在列表里、点连接就失败"。
    static const QStringList kMethods = {
        QStringLiteral("aes-128-gcm"),
        QStringLiteral("aes-256-gcm"),
        QStringLiteral("chacha20-ietf-poly1305"),
        QStringLiteral("2022-blake3-aes-128-gcm"),
        QStringLiteral("2022-blake3-aes-256-gcm"),
    };
    return kMethods.contains(method.trimmed().toLower());
}

bool normalizeUuid(const QString &in, QString *out)
{
    QString uuid = in.trimmed().toLower();
    // 允许 "uuid" 带花括号的写法（部分客户端会加）
    if (uuid.startsWith(QLatin1Char('{')) && uuid.endsWith(QLatin1Char('}'))) {
        uuid = uuid.mid(1, uuid.size() - 2);
    }
    if (uuid.size() != 36) {
        return false;
    }
    for (qsizetype i = 0; i < uuid.size(); ++i) {
        const QChar c = uuid.at(i);
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != QLatin1Char('-')) {
                return false;
            }
        } else if (!((c >= QLatin1Char('0') && c <= QLatin1Char('9'))
                     || (c >= QLatin1Char('a') && c <= QLatin1Char('f')))) {
            return false;
        }
    }
    if (out != nullptr) {
        *out = uuid;
    }
    return true;
}

// ============================================================================
// 共享层：query → Profile（vless / trojan 共用，键集合完全相同）
// ============================================================================

bool applyStreamQuery(const QString &queryRaw, Protocol protocol, Profile *profile,
                      QStringList *warnings, ParseError *err)
{
    if (profile == nullptr) {
        return false;
    }

    // —— allowInsecure 家族：识别 + 丢弃 + 逐字 warning（§4.5-D）——
    // 放在最前面：即使后续因为别的字段失败，这条 warning 也已经记录，
    // 便于 UI 汇总"N 个节点含已废弃的 allowInsecure 参数"。
    if (hasAllowInsecureKey(queryRaw) && warnings != nullptr) {
        warnings->append(kAllowInsecureWarning);
    }

    // —— 传输（type）——
    const QString typeValue = queryValue(queryRaw, QStringLiteral("type"));
    bool h2Migrated = false;
    bool transportUnsupported = false;
    QString transportDetail;
    Transport transport = Transport::Tcp;
    mapTransport(typeValue, &transport, &h2Migrated, &transportUnsupported, &transportDetail);
    profile->transport = transport;
    profile->h2Migrated = h2Migrated;

    // —— 安全层（security）——
    const QString securityValue = queryValue(queryRaw, QStringLiteral("security")).trimmed().toLower();
    const bool isTrojan = (protocol == Protocol::Trojan);
    // trojan 缺省 tls；vless 缺省 none（§4.5-B）
    Security security = isTrojan ? Security::Tls : Security::None;
    if (!securityValue.isEmpty()) {
        if (securityValue == QLatin1String("tls")) {
            security = Security::Tls;
        } else if (securityValue == QLatin1String("reality")) {
            security = Security::Reality;
        } else if (securityValue == QLatin1String("none")) {
            if (isTrojan) {
                // trojan 显式写 none → 强制补正（SPEC 矩阵"强制补正"）
                security = Security::Tls;
                if (warnings != nullptr) {
                    warnings->append(QStringLiteral("[修正] trojan 必须走 TLS，已按 tls 生成"));
                }
            } else {
                security = Security::None;
            }
        } else {
            // 未知 security：按缺省处理并留痕，不把节点丢掉（机场常塞垃圾值）
            if (warnings != nullptr) {
                warnings->append(QStringLiteral("[降级] 未知 security 取值已按 %1 处理")
                                     .arg(securityName(security)));
            }
        }
    }
    profile->security = security;

    // —— headerType：只支持 none/缺省；http → 跳过（第一版不做 tcp 伪装头）——
    const QString headerType = queryValue(queryRaw, QStringLiteral("headerType")).trimmed().toLower();
    if (headerType == QLatin1String("http")) {
        if (err != nullptr) {
            *err = ParseError{codes::kNodeProto, QStringLiteral("transport"),
                              QStringLiteral("tcp 伪装头 http 暂不支持")};
        }
        return false;
    }

    // —— host / path（ws、xhttp、httpupgrade 共用；按传输各存一份）——
    bool hostHadExtra = false;
    const QString hostValue = firstOfCommaList(queryValue(queryRaw, QStringLiteral("host")),
                                              &hostHadExtra);
    if (hostHadExtra && warnings != nullptr) {
        warnings->append(QStringLiteral("[降级] host 有多个取值，已取第一个"));
    }
    // path 允许带 "?ed=2048" 早数据后缀，**原样保留**（不要在这里拆）
    QString pathValue = percentDecode(queryValue(queryRaw, QStringLiteral("path"))).trimmed();
    if (pathValue.isEmpty()) {
        pathValue = QStringLiteral("/");
    }

    profile->wsHost = hostValue;
    profile->wsPath = pathValue;
    if (transport == Transport::Xhttp) {
        profile->xhttpHost = hostValue;
        profile->xhttpPath = pathValue;
        QString mode = percentDecode(queryValue(queryRaw, QStringLiteral("mode"))).trimmed().toLower();
        static const QStringList kModes = {
            QStringLiteral("auto"), QStringLiteral("packet-up"),
            QStringLiteral("stream-up"), QStringLiteral("stream-one"),
        };
        if (mode.isEmpty()) {
            mode = QStringLiteral("auto");
        } else if (!kModes.contains(mode)) {
            mode = QStringLiteral("auto");
            if (warnings != nullptr) {
                warnings->append(QStringLiteral("[降级] 未知 xhttp mode 已按 auto 处理"));
            }
        }
        profile->xhttpMode = mode;

        // —— xhttp 高级参数：extra=（实测为连通必需，见 XhttpExtra.cpp 头注释）——
        // 只在 xhttp 传输下落地：别的传输里内核不看这个键，写进去只是噪声。
        const XhttpExtra extra = parseXhttpExtra(queryRaw, warnings);
        if (extra.usable) {
            profile->xhttpExtra = extra.json;
        }
    }
    if (transport == Transport::HttpUpgrade) {
        profile->httpupgradeHost = hostValue;
        profile->httpupgradePath = pathValue;
    }
    if (transport == Transport::Grpc) {
        profile->grpcServiceName = percentDecode(queryValue(queryRaw, QStringLiteral("serviceName"))).trimmed();
        const QString grpcMode = queryValue(queryRaw, QStringLiteral("mode")).trimmed().toLower();
        profile->grpcMultiMode = (grpcMode == QLatin1String("multi"));
    }

    // —— sni：空则回落 host，再空回落 server（TLS 必须有 SNI，否则握手失败）——
    QString sni = percentDecode(queryValue(queryRaw, QStringLiteral("sni"))).trimmed();
    if (sni.isEmpty()) {
        sni = hostValue.trimmed();
    }
    if (sni.isEmpty()) {
        sni = profile->server;
    }
    profile->sni = sni;

    // —— alpn ——
    profile->alpn = splitCommaList(queryValue(queryRaw, QStringLiteral("alpn")));

    // —— 指纹 ——
    profile->fingerprint = normalizeFingerprint(queryValue(queryRaw, QStringLiteral("fp")), warnings);
    if (profile->fingerprint.isEmpty() && security == Security::Reality) {
        // reality 必填 fp，缺省 chrome（§4.5-B）
        profile->fingerprint = QStringLiteral("chrome");
    }

    // —— ECH：`ech=` → tlsSettings.echConfigList（实测映射，见 XhttpExtra.cpp）——
    // 仅在 TLS/REALITY 下有意义：none 传输没有 ClientHello 可加密。
    if (security != Security::None) {
        const EchSetting ech = parseEch(queryRaw, warnings);
        if (ech.supported) {
            profile->echConfigList = ech.configList;
        }
    }

    // —— REALITY 三件套 ——
    if (security == Security::Reality) {
        const QString pbk = percentDecode(queryValue(queryRaw, QStringLiteral("pbk"))).trimmed();
        if (pbk.isEmpty()) {
            if (err != nullptr) {
                *err = ParseError{codes::kNodeField, QStringLiteral("pbk"),
                                  QStringLiteral("REALITY 节点缺少公钥")};
            }
            return false;
        }
        profile->publicKey = pbk;

        const QString sid = percentDecode(queryValue(queryRaw, QStringLiteral("sid"))).trimmed();
        if (!sid.isEmpty()) {
            // 十六进制偶数字节；奇数长度 → 跳过该节点
            // （xray 会补 0，但奇数长度本身非法，放进去只会在连接期炸）
            bool hexOk = true;
            for (const QChar c : sid) {
                if (!((c >= QLatin1Char('0') && c <= QLatin1Char('9'))
                      || (c >= QLatin1Char('a') && c <= QLatin1Char('f'))
                      || (c >= QLatin1Char('A') && c <= QLatin1Char('F')))) {
                    hexOk = false;
                    break;
                }
            }
            if (!hexOk || (sid.size() % 2) != 0) {
                if (err != nullptr) {
                    *err = ParseError{codes::kNodeValue, QStringLiteral("sid"),
                                      QStringLiteral("REALITY shortId 必须是偶数长度的十六进制串")};
                }
                return false;
            }
            profile->shortId = sid.toLower();
        }

        QString spx = percentDecode(queryValue(queryRaw, QStringLiteral("spx"))).trimmed();
        if (spx.isEmpty()) {
            spx = QStringLiteral("/");
        }
        profile->spiderX = spx;
    }

    // —— 组合合法性：reality × {ws, httpupgrade} 非法（与协议无关）——
    // 注意：这里返回的**不是** ok=false。契约 §3.1 要求"识别出但不支持"的节点
    // 仍然 ok=true，让用户在列表里看得见并看到灰显原因（否则节点凭空消失）。
    QString comboReason;
    if (!validateCombination(profile->transport, profile->security, &comboReason)) {
        profile->supported = false;
        profile->unsupportedReason = comboReason;
    }

    // —— 传输本身不被内核支持（h2 已迁移故不算；quic/kcp/gun 算）——
    if (transportUnsupported) {
        profile->supported = false;
        profile->unsupportedReason = transportDetail;
    }

    return true;
}

// ============================================================================
// 订阅元信息行（§4.9）
// ============================================================================

namespace {

// 键名大小写不敏感地取 "key=value; key=value" 里的某一项
QString userInfoValue(const QString &body, const QString &key)
{
    const QStringList parts = body.split(QLatin1Char(';'));
    for (const QString &part : parts) {
        const qsizetype eq = part.indexOf(QLatin1Char('='));
        if (eq < 0) {
            continue;
        }
        const QString entryKey = part.left(eq).trimmed();
        if (entryKey.compare(key, Qt::CaseInsensitive) == 0) {
            return part.mid(eq + 1).trimmed();
        }
    }
    return QString();
}

// 数字非法 → 该项按 0，不失败（真实机场会写坏）
qint64 toInt64OrZero(const QString &text)
{
    if (text.isEmpty()) {
        return 0;
    }
    bool ok = false;
    const qint64 value = text.toLongLong(&ok);
    return ok ? value : 0;
}

} // namespace

namespace {

// 解析一行以 '#' 或 '//' 开头的元信息/注释行。
// 返回 true 表示这一行"已被消化"（不可能是节点）；在所有情况下都返回 true。
bool parseMetaLine(const QString &line, SubscriptionMeta *meta)
{
    if (meta == nullptr) {
        return true;
    }

    // 去掉 '#' 或 '//' 前缀，再取 "键: 值"
    QString body = line.trimmed();
    if (body.startsWith(QStringLiteral("//"))) {
        body = body.mid(2);
    } else if (body.startsWith(QLatin1Char('#'))) {
        body = body.mid(1);
    }
    body = body.trimmed();

    const qsizetype colon = body.indexOf(QLatin1Char(':'));
    if (colon < 0) {
        return true; // 纯注释，忽略
    }
    const QString key = body.left(colon).trimmed().toLower();
    const QString value = body.mid(colon + 1).trimmed();

    if (key == QLatin1String("subscription-userinfo")) {
        meta->hasUserInfo = true;
        meta->upload = toInt64OrZero(userInfoValue(value, QStringLiteral("upload")));
        meta->download = toInt64OrZero(userInfoValue(value, QStringLiteral("download")));
        meta->total = toInt64OrZero(userInfoValue(value, QStringLiteral("total")));

        const QString expireText = userInfoValue(value, QStringLiteral("expire"));
        if (!expireText.isEmpty()) {
            bool ok = false;
            const qint64 seconds = expireText.toLongLong(&ok);
            // expire==0 视为"不过期" → 置无效（否则 UI 会显示 1970-01-01）
            if (ok && seconds > 0) {
                meta->expire = QDateTime::fromSecsSinceEpoch(seconds);
            } else {
                meta->expire = QDateTime();
            }
        }
        return true;
    }

    if (key == QLatin1String("profile-title")) {
        QString title;
        // 值可带 "base64:" 前缀 → 先 Base64::decode；否则 percent-decode
        if (value.startsWith(QLatin1String("base64:"), Qt::CaseInsensitive)) {
            QByteArray decoded;
            if (Base64::decode(value.mid(7), &decoded)) {
                title = QString::fromUtf8(decoded);
            }
        } else {
            title = QUrl::fromPercentEncoding(value.toUtf8());
        }
        meta->title = title.trimmed();
        return true;
    }

    if (key == QLatin1String("profile-update-interval")) {
        bool ok = false;
        const int hours = value.toInt(&ok);
        if (ok && hours > 0) {
            meta->updateIntervalHours = hours;
        }
        return true; // 非法则忽略
    }

    return true; // 其它 '#' / '//' 行一律忽略
}

// 扫一遍正文里的 `#` / `//` 元信息行。
//
// 为什么 Clash / sing-box 两条路径也要调它：
//   · Clash 配置里的 `# subscription-userinfo: ...` 是**同期机场生态的惯例**
//     （很多机场给三种格式的订阅都在头部带同一行），漏扫的后果是节点页流量条
//     在这条路径上永远是空的 —— 用户会以为"这个订阅没有流量信息"。
//   · sing-box 的 JSON 里不会有注释，但调用它的成本是零（没有 '#' 行就什么都不做）。
//
// 注意：只认 `#` / `//` 开头的行，且必须含 ':' —— 这样 YAML 正文里的
//      `# 这是注释` 不会污染 meta（parseMetaLine 对无冒号的行直接返回）。
SubscriptionMeta scanMetaLines(const QString &text)
{
    SubscriptionMeta meta;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.startsWith(QLatin1Char('#')) || line.startsWith(QStringLiteral("//"))) {
            parseMetaLine(line, &meta);
        }
    }
    return meta;
}

} // namespace

} // namespace detail

// ============================================================================
// 公开接口
// ============================================================================

bool isSupportedScheme(const QString &scheme)
{
    // "我认不认得这个 scheme" —— **不代表能连**。
    // 能否连接一律看 isKernelSupported(profile.protocol)。
    static const QStringList kKnown = {
        QStringLiteral("vmess"),    QStringLiteral("vless"),
        QStringLiteral("trojan"),   QStringLiteral("ss"),
        QStringLiteral("hysteria2"), QStringLiteral("hy2"),
        QStringLiteral("socks"),    QStringLiteral("http"),
        QStringLiteral("tuic"),     QStringLiteral("ssr"),
        QStringLiteral("ssh"),      QStringLiteral("wireguard"),
    };
    return kKnown.contains(scheme.trimmed().toLower());
}

QString unsupportedReason(const QString &scheme)
{
    const QString s = scheme.trimmed().toLower();
    if (s == QLatin1String("tuic")) {
        return QStringLiteral("不支持的协议（Xray 内核不支持）");
    }
    if (s == QLatin1String("ssr") || s == QLatin1String("ssh")
        || s == QLatin1String("wireguard")) {
        return QStringLiteral("不支持的协议（Xray 内核不支持）");
    }
    if (isSupportedScheme(s)) {
        return QString(); // 认得的协议，没有"不支持"的原因可说
    }
    return QStringLiteral("未知协议（无法识别该分享链接）");
}

ParseOutcome parse(const QString &uri)
{
    ParseOutcome outcome;

    // ① 切分（scheme/fragment/query）——失败即 XE-SUB-FMT-004
    detail::UriParts parts;
    ParseError err;
    if (!detail::splitUri(uri, &parts, &err)) {
        outcome.ok = false;
        outcome.error = err;
        return outcome;
    }

    // ② 查注册表。找不到 → XE-NODE-PROTO-010（不是崩溃、不是异常，§4.1.1）
    const auto fn = detail::lookup(parts.scheme);
    if (fn == nullptr) {
        outcome.ok = false;
        outcome.error = ParseError{
            codes::kNodeProto, {},
            QStringLiteral("无法识别的协议（%1）").arg(parts.scheme.toUpper())};
        return outcome;
    }

    // ③ 交给协议实现。异常在这里兜住 —— 契约要求 forever no-throw：
    //    即便某个协议实现里意外 throw，也不能让它穿到 UI（§4.10）。
    try {
        outcome = fn(uri);
    } catch (const std::exception &) {
        outcome = ParseOutcome{};
        outcome.ok = false;
        outcome.error = ParseError{codes::kNodeProto, {},
                                   QStringLiteral("解析该链接时发生内部错误")};
    } catch (...) {
        outcome = ParseOutcome{};
        outcome.ok = false;
        outcome.error = ParseError{codes::kNodeProto, {},
                                   QStringLiteral("解析该链接时发生未知错误")};
    }
    return outcome;
}

ParsedSubscription parseLines(const QString &text, QString *decodeErrorCode,
                              QString *decodeErrorDetail)
{
    ParsedSubscription result;
    if (decodeErrorCode != nullptr) {
        decodeErrorCode->clear();
    }
    if (decodeErrorDetail != nullptr) {
        decodeErrorDetail->clear();
    }

    // —— 入口 ①：**先判订阅形态**（分享链接列表 / Clash YAML / sing-box JSON）——
    //
    // 为什么嗅探放在 base64 解码之前：Clash YAML 与 sing-box JSON 都不是
    // "xxx:// 行列表"，若先走解码再逐行 parse()，它们会被判成
    // "整份无法识别（XE-SUB-FMT-004）" —— 用户看到的就是"我的订阅导不进来"。
    // 而这两个形态的正文**自身带足够强的语法锚点**（顶格 `proxies:` /
    // 顶层 `outbounds`），先认出来最省事，也避免把一份 YAML 当 base64 去试解。
    //
    // 顺序：Clash → sing-box → 分享链接。前两者都要求强锚点，
    // 所以一份普通的 `vless://...` 列表永远不会被误判成配置。
    if (YamlLite::looksLikeClashYaml(text)) {
        ClashSubset::Result parsed = ClashSubset::parse(text);
        if (parsed.ok) {
            result.nodes = parsed.nodes;
            result.skipped = parsed.skipped;
            // Clash 配置里没有 `#subscription-userinfo`，但可能带同样的注释行；
            // 扫一遍让"流量条"在这条路径上也能工作（不扫就永远是空的）。
            result.meta = detail::scanMetaLines(text);
            if (result.meta.title.isEmpty() && !parsed.title.isEmpty()) {
                result.meta.title = parsed.title;
            }
            result.sourceFormat = ParsedSubscription::SourceFormat::ClashYaml;
            return result;
        }
        // 锚点像 Clash 但解析失败：**不要**退回逐行解析（只会得到"跳过 N 行"），
        // 直接把格式原因报上去，用户才知道是 YAML 写坏了还是订阅坏了。
        if (decodeErrorCode != nullptr) {
            *decodeErrorCode = codes::kSubFormat;
        }
        if (decodeErrorDetail != nullptr) {
            *decodeErrorDetail = parsed.errorLine > 0
                                     ? QStringLiteral("Clash 配置第 %1 行：%2")
                                           .arg(parsed.errorLine)
                                           .arg(parsed.errorDetail)
                                     : parsed.errorDetail;
        }
        return result;
    }

    if (SingBoxSubset::looksLikeSingBox(text)) {
        SingBoxSubset::Result parsed = SingBoxSubset::parse(text);
        if (parsed.ok) {
            result.nodes = parsed.nodes;
            result.skipped = parsed.skipped;
            result.meta = detail::scanMetaLines(text);
            result.sourceFormat = ParsedSubscription::SourceFormat::SingBoxJson;
            return result;
        }
        if (decodeErrorCode != nullptr) {
            *decodeErrorCode = codes::kSubFormat;
        }
        if (decodeErrorDetail != nullptr) {
            *decodeErrorDetail = parsed.errorDetail;
        }
        return result;
    }

    // —— 入口 ②：分享链接列表（原路径，含整份 base64 解码，SPEC R3 方案 A）——
    //
    // 这一步是本函数**最重要的一行**：真实机场订阅常常是整份 base64
    // （实测 2026-11-28：114 KB 的正文解出 120 行 vless://）。
    // 少了它，下面会把 11 万个 base64 字符当成"一行"去 parse()，
    // 结果是"0 个节点 + 跳过 1 行"—— 用户看到的就是"订阅导不进来"。
    //
    // 解码器是纯函数（无网络、无状态），所以放在 parser 里不产生分层倒挂。
    const SubscriptionDecoder::Decoded decoded = SubscriptionDecoder::decode(text);
    if (!decoded.ok) {
        // "整份看不懂"与"某几行有问题"是两种失败，绝不能混：
        // 前者 cause 在订阅源（要换链接 / 找机场），后者在个别节点。
        // 所以这里 nodes / skipped 都保持为空，把原因码原样交回调用方。
        if (decodeErrorCode != nullptr) {
            *decodeErrorCode = decoded.errorCode;
        }
        if (decodeErrorDetail != nullptr) {
            *decodeErrorDetail = decoded.errorDetail;
        }
        return result;
    }
    result.decodedFromBase64 = decoded.wasBase64;
    result.sourceFormat = ParsedSubscription::SourceFormat::ShareLinks;

    // base64 解出来之后，**还有一次机会**是 Clash / sing-box：
    // 真实机场确实有把 YAML 整份 base64 之后再吐出来的（少见，但出现过）。
    // 不在这里补这一刀，那类订阅会一路走到"逐行 parse()"，然后 0 个节点。
    if (decoded.wasBase64) {
        if (YamlLite::looksLikeClashYaml(decoded.text)) {
            ClashSubset::Result parsed = ClashSubset::parse(decoded.text);
            if (parsed.ok) {
                result.nodes = parsed.nodes;
                result.skipped = parsed.skipped;
                result.meta = detail::scanMetaLines(decoded.text);
                result.sourceFormat = ParsedSubscription::SourceFormat::ClashYaml;
                return result;
            }
        } else if (SingBoxSubset::looksLikeSingBox(decoded.text)) {
            SingBoxSubset::Result parsed = SingBoxSubset::parse(decoded.text);
            if (parsed.ok) {
                result.nodes = parsed.nodes;
                result.skipped = parsed.skipped;
                result.meta = detail::scanMetaLines(decoded.text);
                result.sourceFormat = ParsedSubscription::SourceFormat::SingBoxJson;
                return result;
            }
        }
    }

    const QStringList lines = decoded.text.split(QLatin1Char('\n'));
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const int lineNo = static_cast<int>(i) + 1;

        // trim 会一并吃掉行尾的 '\r'（Windows 换行 / 机场订阅常见）
        const QString line = lines.at(i).trimmed();
        if (line.isEmpty()) {
            continue;
        }

        // '#' 或 '//' 开头 → 元信息/注释行：**不是节点、也不算"跳过"**（§4.2 行级预处理）
        if (line.startsWith(QLatin1Char('#')) || line.startsWith(QStringLiteral("//"))) {
            detail::parseMetaLine(line, &result.meta);
            continue;
        }

        LineResult lineResult;
        lineResult.lineNo = lineNo;
        lineResult.outcome = parse(line);

        if (lineResult.outcome.ok) {
            result.nodes.append(lineResult);
        } else {
            // 脱敏：前 12 字符 + "…"，≤16 字符（B-10 断言）。
            // 绝不能把完整链接塞进提示里 —— 里面有 uuid / 密码。
            const QString head = line.left(12);
            lineResult.maskedHead = head + QStringLiteral("…");
            if (lineResult.maskedHead.size() > 16) {
                lineResult.maskedHead.truncate(16);
            }
            result.skipped.append(lineResult);
        }
    }

    return result;
}

ParsedSubscription parseLines(const QString &text)
{
    return parseLines(text, nullptr, nullptr);
}

} // namespace UriParser
