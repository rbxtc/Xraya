//
// parse_vmess.cpp —— vmess:// 解析（CONTRACT.md §4.4）
//
// 两种形态都要吃：
//   主形态：  vmess://base64(JSON)                 ← v2rayN / 机场 99%
//   兼容形态：vmess://base64@host:port?...#name    ← 老式 v2rayNG
//
// 本文件**不能**用 detail::splitUri 做切分：标准 base64 字母表里含 '/' 与 '+'，
// splitUri 会在第一个 '/' 处把 base64 拦腰截断。所以这里自己做切分。
//
// vmess 的一个反直觉点（§4.5-E）：**vmess 也能用 reality**。
// 旧认知"只有 vless 支持 reality"是错的；约束维度是传输，不是协议。
//

#include "Base64.h"
#include "UriParser.h"
#include "parse_internal.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>

namespace {

using UriParser::ParseError;
using UriParser::ParseOutcome;
namespace codes = UriParser::codes;

ParseOutcome failure(const QString &code, const QString &field, const QString &detail)
{
    ParseOutcome outcome;
    outcome.ok = false;
    outcome.error = ParseError{code, field, detail};
    return outcome;
}

// 只有出现 '%' 时才做 percent-decode：
// JSON 里的 ps 通常是裸 UTF-8（emoji 直接用），但个别机场会写成 %20 形式。
// 无条件解码会把名字里字面的 '%' 吃掉，所以先判再解。
QString decodePercentIfNeeded(const QString &value)
{
    if (!value.contains(QLatin1Char('%'))) {
        return value;
    }
    return QUrl::fromPercentEncoding(value.toUtf8());
}

// 同名键可能是字符串也可能是数字（"port": "443" 与 "port": 443 都真实存在）
QString jsonString(const QJsonObject &object, const QString &key)
{
    const QJsonValue value = object.value(key);
    if (value.isString()) {
        return value.toString();
    }
    if (value.isDouble()) {
        return QString::number(value.toDouble(), 'g', 15);
    }
    if (value.isBool()) {
        return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    }
    return QString();
}

bool jsonPresent(const QJsonObject &object, const QString &key)
{
    return object.contains(key) && !object.value(key).isNull() && !object.value(key).isUndefined()
        && !jsonString(object, key).trimmed().isEmpty();
}

// JSON 对象里是否含 allowInsecure 家族键（大小写不敏感，§4.5-D）
bool jsonHasAllowInsecure(const QJsonObject &object)
{
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (UriParser::detail::isAllowInsecureKey(it.key())) {
            return true;
        }
    }
    return false;
}

// base64 → JSON 对象；深度上限 2（防递归炸弹，§4.4 的兼容形态例外）
bool decodeVmessJson(const QString &encoded, QJsonObject *out)
{
    QByteArray decoded;
    if (!Base64::decode(encoded.trimmed(), &decoded)) {
        return false;
    }
    QString text = QString::fromUtf8(decoded).trimmed();

    // 兼容形态：解出的内容以 "vmess://" 开头 → 剥前缀再解一次（**只有这一次**）
    if (text.startsWith(QLatin1String("vmess://"), Qt::CaseInsensitive)) {
        QByteArray twice;
        if (!Base64::decode(text.mid(8), &twice)) {
            return false;
        }
        text = QString::fromUtf8(twice).trimmed();
        if (text.startsWith(QLatin1String("vmess://"), Qt::CaseInsensitive)) {
            return false; // 第 3 层不再解：防递归炸弹
        }
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(text.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return false;
    }
    if (out != nullptr) {
        *out = document.object();
    }
    return true;
}

// ----------------------------------------------------------------------------
// 主形态：base64(JSON)
// ----------------------------------------------------------------------------
ParseOutcome parseVmessJson(const QJsonObject &object)
{
    ParseOutcome outcome;
    outcome.ok = true;
    Profile &profile = outcome.profile;
    profile.protocol = Protocol::Vmess;

    // —— add（server）：必填 ——
    const QString server = jsonString(object, QStringLiteral("add")).trimmed();
    if (server.isEmpty()) {
        return failure(codes::kNodeField, QStringLiteral("add"),
                       QStringLiteral("vmess 节点缺少服务器地址"));
    }
    profile.server = server;

    // —— port：字符串或数字都接受；非 1..65535 → VALUE-012 ——
    const QString portText = jsonString(object, QStringLiteral("port")).trimmed();
    ParseError portError;
    int port = 0;
    if (!UriParser::detail::parsePortText(portText, &port, &portError)) {
        return failure(portError.code, portError.field, portError.detail);
    }
    profile.port = port;

    // —— id（uuid）：必填，规范 36 位，输出小写 ——
    const QString rawId = jsonString(object, QStringLiteral("id"));
    QString uuid;
    if (!UriParser::detail::normalizeUuid(rawId, &uuid)) {
        return failure(codes::kNodeField, QStringLiteral("id"),
                       QStringLiteral("vmess 节点缺少合法的 UUID"));
    }
    profile.credentialId = uuid;

    // —— aid：一律写 0（AEAD），aid>0 的老节点留 warning ——
    // 说明：CONTRACT §4.4 原措辞是"记录"，但用户本轮明确要求"alterId 一律写 0"，
    // 且写 config 时本来就恒 0（§5.3），存原值只会让 Profile 与真实配置不一致。
    // 因此这里恒 0，并保留 warning 让用户知道这条老节点被降级了。
    const QString aidText = jsonString(object, QStringLiteral("aid")).trimmed();
    const int aid = aidText.isEmpty() ? 0 : aidText.toInt();
    profile.alterId = 0;
    if (aid > 0) {
        outcome.warnings.append(
            QStringLiteral("[降级] alterId>0 的老 vmess 节点已按 AEAD(alterId=0) 生成"));
    }

    // —— scy / security：加密方式（config 用）——
    QString encryption = jsonString(object, QStringLiteral("scy")).trimmed().toLower();
    if (encryption.isEmpty()) {
        encryption = jsonString(object, QStringLiteral("security")).trimmed().toLower();
    }
    static const QStringList kEncryptions = {
        QStringLiteral("auto"), QStringLiteral("aes-128-gcm"),
        QStringLiteral("chacha20-poly1305"), QStringLiteral("none"),
        QStringLiteral("zero"),
    };
    if (encryption.isEmpty()) {
        encryption = QStringLiteral("auto");
    } else if (!kEncryptions.contains(encryption)) {
        encryption = QStringLiteral("auto");
        outcome.warnings.append(QStringLiteral("[降级] 未知加密方式已按 auto 处理"));
    }
    profile.encryption = encryption;

    // —— allowInsecure 家族：识别 + 丢弃 + 逐字 warning ——
    if (jsonHasAllowInsecure(object)) {
        outcome.warnings.append(UriParser::detail::kAllowInsecureWarning);
    }

    // —— net → 传输 ——
    const QString net = jsonString(object, QStringLiteral("net")).trimmed().toLower();
    bool h2Migrated = false;
    bool transportUnsupported = false;
    QString transportDetail;
    Transport transport = Transport::Tcp;
    UriParser::detail::mapTransport(net, &transport, &h2Migrated, &transportUnsupported,
                                    &transportDetail);
    profile.transport = transport;
    profile.h2Migrated = h2Migrated;

    // —— type：vmess 里这是"伪装头类型"，不是传输 ——
    // 只支持 none / 缺省；http 需要 tcp 伪装头（第一版不做）→ 跳过该节点。
    const QString headerType = jsonString(object, QStringLiteral("type")).trimmed().toLower();
    if (headerType == QLatin1String("http")) {
        return failure(codes::kNodeProto, QStringLiteral("transport"),
                       QStringLiteral("tcp 伪装头 http 暂不支持"));
    }

    // —— tls / reality ——
    const QString tls = jsonString(object, QStringLiteral("tls")).trimmed().toLower();
    const bool hasPbk = jsonPresent(object, QStringLiteral("pbk"));
    Security security = Security::None;
    if (hasPbk) {
        // 出现 pbk → 按 reality 解析（vmess 也支持 reality，§4.5-E）
        security = Security::Reality;
    } else if (tls == QLatin1String("tls") || tls == QLatin1String("reality")) {
        security = Security::Tls;
    }
    profile.security = security;

    // —— host / path ——
    bool hostHadExtra = false;
    profile.wsHost = UriParser::detail::firstOfCommaList(
        jsonString(object, QStringLiteral("host")), &hostHadExtra);
    if (hostHadExtra) {
        outcome.warnings.append(QStringLiteral("[降级] host 有多个取值，已取第一个"));
    }
    QString path = decodePercentIfNeeded(jsonString(object, QStringLiteral("path"))).trimmed();
    if (path.isEmpty()) {
        path = QStringLiteral("/");
    }
    profile.wsPath = path;
    if (transport == Transport::Xhttp) {
        profile.xhttpPath = path;
        profile.xhttpHost = profile.wsHost;
        profile.xhttpMode = QStringLiteral("auto");
    }
    if (transport == Transport::HttpUpgrade) {
        profile.httpupgradePath = path;
        profile.httpupgradeHost = profile.wsHost;
    }
    if (transport == Transport::Grpc) {
        profile.grpcServiceName = jsonString(object, QStringLiteral("path")).trimmed();
    }

    // —— sni：空则回落 host → server ——
    QString sni = jsonString(object, QStringLiteral("sni")).trimmed();
    if (sni.isEmpty()) {
        sni = profile.wsHost.trimmed();
    }
    if (sni.isEmpty()) {
        sni = profile.server;
    }
    profile.sni = sni;

    // —— alpn ——
    profile.alpn = UriParser::detail::splitCommaList(jsonString(object, QStringLiteral("alpn")));

    // —— fp ——
    profile.fingerprint =
        UriParser::detail::normalizeFingerprint(jsonString(object, QStringLiteral("fp")),
                                               &outcome.warnings);

    // —— REALITY 三件套 ——
    if (security == Security::Reality) {
        profile.publicKey = jsonString(object, QStringLiteral("pbk")).trimmed();
        if (profile.publicKey.isEmpty()) {
            return failure(codes::kNodeField, QStringLiteral("pbk"),
                           QStringLiteral("REALITY 节点缺少公钥"));
        }
        const QString sid = jsonString(object, QStringLiteral("sid")).trimmed();
        if (!sid.isEmpty()) {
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
                return failure(codes::kNodeValue, QStringLiteral("sid"),
                               QStringLiteral("REALITY shortId 必须是偶数长度的十六进制串"));
            }
            profile.shortId = sid.toLower();
        }
       profile.spiderX = jsonString(object, QStringLiteral("spx")).trimmed();
        if (profile.spiderX.isEmpty()) {
            profile.spiderX = QStringLiteral("/");
        }
        if (profile.fingerprint.isEmpty()) {
            profile.fingerprint = QStringLiteral("chrome");
        }
    }

    // —— 名称：ps → name，空则 vmess-<server>:<port> ——
    const QString rawName = decodePercentIfNeeded(jsonString(object, QStringLiteral("ps")));
    profile.name = UriParser::detail::finalizeName(
        rawName, QStringLiteral("vmess-%1:%2").arg(profile.server).arg(profile.port));

    // —— 组合合法性 + 传输支持（不 ok=false，只标记 supported=false，见 §3.1）——
    QString comboReason;
    if (!UriParser::detail::validateCombination(profile.transport, profile.security, &comboReason)) {
        profile.supported = false;
        profile.unsupportedReason = comboReason;
    }
    if (transportUnsupported) {
        profile.supported = false;
        profile.unsupportedReason = transportDetail;
    }

    return outcome;
}

// ----------------------------------------------------------------------------
// 兼容形态：vmess://base64(scy:uuid)@host:port?query#name
// ----------------------------------------------------------------------------
ParseOutcome parseVmessLegacy(const QString &payload, const QString &queryRaw,
                              const QString &fragmentRaw)
{
    // payload 形如 "YXV0bzo0MTM2...@host:port"
    const qsizetype atPos = payload.lastIndexOf(QLatin1Char('@'));
    if (atPos < 0) {
        return failure(codes::kNodeProto, {},
                       QStringLiteral("vmess 链接内容无法识别（不是合法的 base64 或 JSON）"));
    }
    const QString encoded = payload.left(atPos);
    const QString hostPart = payload.mid(atPos + 1);

    QByteArray decoded;
    if (!Base64::decode(encoded, &decoded)) {
        return failure(codes::kNodeProto, {},
                       QStringLiteral("vmess 链接内容无法识别（不是合法的 base64 或 JSON）"));
    }
    // 解出 "scy:uuid"
    const QString credential = QString::fromUtf8(decoded).trimmed();
    const qsizetype colon = credential.indexOf(QLatin1Char(':'));
    if (colon <= 0 || colon >= credential.size() - 1) {
        return failure(codes::kNodeField, QStringLiteral("id"),
                       QStringLiteral("vmess 节点缺少合法的 UUID"));
    }

    ParseOutcome outcome;
    outcome.ok = true;
    Profile &profile = outcome.profile;
    profile.protocol = Protocol::Vmess;

    QString uuid;
    if (!UriParser::detail::normalizeUuid(credential.mid(colon + 1), &uuid)) {
        return failure(codes::kNodeField, QStringLiteral("id"),
                       QStringLiteral("vmess 节点缺少合法的 UUID"));
    }
    profile.credentialId = uuid;

    const QString encryption = credential.left(colon).trimmed().toLower();
    profile.encryption = encryption.isEmpty() ? QStringLiteral("auto") : encryption;
    if (profile.encryption == QLatin1String("zero")) {
        // 老式 none/zero：Xray 侧仍按 auto 处理更安全
        profile.encryption = QStringLiteral("auto");
    }

    QString userinfo;
    bool hasUserInfo = false;
    QString host;
    QString portText;
    UriParser::detail::splitHostPort(hostPart, &userinfo, &hasUserInfo, &host, &portText);
    if (host.isEmpty()) {
        return failure(codes::kNodeField, QStringLiteral("add"),
                       QStringLiteral("vmess 节点缺少服务器地址"));
    }
    profile.server = host;

    ParseError portError;
    int port = 0;
    if (!UriParser::detail::parsePortText(portText, &port, &portError)) {
        return failure(portError.code, portError.field, portError.detail);
    }
    profile.port = port;

    // 老式形态一律 TCP + 无 TLS（那一代协议没有别的选项）
    profile.transport = Transport::Tcp;
    profile.security = Security::None;
    profile.alterId = 0;

    if (UriParser::detail::hasAllowInsecureKey(queryRaw)) {
        outcome.warnings.append(UriParser::detail::kAllowInsecureWarning);
    }

    const QString name = UriParser::detail::finalizeName(
        QUrl::fromPercentEncoding(fragmentRaw.toUtf8()),
        QStringLiteral("vmess-%1:%2").arg(profile.server).arg(profile.port));
    profile.name = name;
    return outcome;
}

// ----------------------------------------------------------------------------
// 入口
// ----------------------------------------------------------------------------
ParseOutcome parseVmess(const QString &uri)
{
    const QString text = uri.trimmed();
    const qsizetype schemeEnd = text.indexOf(QStringLiteral("://"));
    if (schemeEnd <= 0) {
        return failure(codes::kSubFormat, {}, QStringLiteral("不是 xxx:// 形式的分享链接"));
    }
    QString rest = text.mid(schemeEnd + 3);

    // ① fragment：第一个 '#' 之后 → name（base64 字母表里没有 '#'，安全）
    QString fragmentRaw;
    const qsizetype hashPos = rest.indexOf(QLatin1Char('#'));
    if (hashPos >= 0) {
        fragmentRaw = rest.mid(hashPos + 1);
        rest.truncate(hashPos);
    }

    // ② 主形态的 base64 里没有 '?'，但兼容形态有 query → 先切出来备用
    QString queryRaw;
    const qsizetype questionPos = rest.indexOf(QLatin1Char('?'));
    if (questionPos >= 0) {
        queryRaw = rest.mid(questionPos + 1);
        rest.truncate(questionPos);
    }

    rest = rest.trimmed();
    if (rest.isEmpty()) {
        return failure(codes::kNodeProto, {},
                       QStringLiteral("vmess 链接内容为空"));
    }

    // ③ 形态判别：base64 字母表里没有 '@'，所以出现 '@' 一定是老式兼容形态
    if (rest.contains(QLatin1Char('@'))) {
        return parseVmessLegacy(rest, queryRaw, fragmentRaw);
    }

    // ④ 主形态：base64(JSON)
    QJsonObject object;
    if (!decodeVmessJson(rest, &object)) {
        return failure(codes::kNodeProto, {},
                       QStringLiteral("vmess 链接内容无法识别（不是合法的 base64 或 JSON）"));
    }
    return parseVmessJson(object);
}

} // namespace

XRAYA_REGISTER_SCHEME("vmess", parseVmess);
