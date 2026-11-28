//
// SingBoxSubset.cpp —— sing-box 配置 JSON 的 outbounds → Profile
//
// 关键取舍：
//   ① 只处理**不是节点**的 outbound 直接略过，且不计入 skipped。
//      sing-box 配置里 selector / urltest / direct / block / dns 是路由骨架，
//      把它们算成"跳过 M 行"会让用户以为节点丢了 —— 这是纯粹的文案陷阱。
//
//   ② `transport.type` 与 `tls.enabled` 是安全/传输的唯一真相，
//      映射到 Transport/Security 仍走 UriParser::detail 的同一套函数。
//
//   ③ reality：`tls.reality.public_key` 缺了 → supported=false + 人话原因
//      （不是 skipped：节点本身是有效的，只是这份配置不完整）。
//
//   ④ hysteria2：sing-box 的 `type: hysteria2`，端口/密码在 server/server_port、
//      password 字段。security 恒 tls、transport 恒 hysteria。
//
//   ⑤ ss 的 `method` 一样要过白名单（与 parse_ss.cpp / ClashSubset 同一张表）。
//

#include "SingBoxSubset.h"

#include "parse_internal.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>

namespace SingBoxSubset {
namespace {

using UriParser::LineResult;
using UriParser::ParseError;
using UriParser::ParseOutcome;
namespace codes = UriParser::codes;
namespace detail = UriParser::detail;

ParseOutcome failure(const QString &code, const QString &field, const QString &text)
{
    ParseOutcome outcome;
    outcome.ok = false;
    outcome.error = ParseError{code, field, text};
    return outcome;
}

QString jsonString(const QJsonObject &object, const char *key)
{
    const QJsonValue value = object.value(QString::fromLatin1(key));
    if (value.isString()) {
        return value.toString().trimmed();
    }
    if (value.isDouble()) {
        // 端口写成数字是常态
        return QString::number(value.toInt());
    }
    return QString();
}

int jsonInt(const QJsonObject &object, const char *key, int fallback)
{
    const QJsonValue value = object.value(QString::fromLatin1(key));
    if (value.isDouble()) {
        return value.toInt();
    }
    if (value.isString()) {
        bool ok = false;
        const int parsed = value.toString().trimmed().toInt(&ok);
        if (ok) {
            return parsed;
        }
    }
    return fallback;
}

bool jsonBool(const QJsonObject &object, const char *key, bool fallback)
{
    const QJsonValue value = object.value(QString::fromLatin1(key));
    if (value.isBool()) {
        return value.toBool();
    }
    return fallback;
}

QStringList jsonStringList(const QJsonObject &object, const char *key)
{
    QStringList out;
    const QJsonValue value = object.value(QString::fromLatin1(key));
    if (value.isArray()) {
        for (const QJsonValue &item : value.toArray()) {
            const QString text = item.toString().trimmed();
            if (!text.isEmpty()) {
                out << text;
            }
        }
    } else if (value.isString()) {
        out = UriParser::detail::splitCommaList(value.toString());
    }
    return out;
}

// ss 加密方式白名单：与 parse_ss.cpp / ClashSubset.cpp 共用一份（见 parse_internal.h）。
bool isSupportedSsCipher(const QString &cipher)
{
    return UriParser::detail::isSupportedSsMethod(cipher);
}

// sing-box 的 transport.type → Transport（经 mapTransport，不另写映射）
void applyTransport(const QJsonObject &outbound, Profile *profile, QStringList *warnings)
{
    const QJsonObject transport = outbound.value(QStringLiteral("transport")).toObject();
    QString type = jsonString(transport, "type").toLower();

    bool h2Migrated = false;
    bool unsupported = false;
    QString detailText;
    Transport mapped = Transport::Tcp;
    detail::mapTransport(type, &mapped, &h2Migrated, &unsupported, &detailText);
    profile->transport = mapped;
    profile->h2Migrated = h2Migrated;
    if (unsupported) {
        profile->supported = false;
        profile->unsupportedReason = detailText.isEmpty()
                                         ? QStringLiteral("不支持的传输方式")
                                         : detailText;
    }
    if (h2Migrated && warnings != nullptr) {
        warnings->append(QStringLiteral(
            "[迁移] 该节点使用已被 Xray 移除的 HTTP 传输，已按 XHTTP 兼容模式生成"));
    }

    const QString path = jsonString(transport, "path");
    const QString effectivePath = path.isEmpty() ? QStringLiteral("/") : path;

    // host：ws 是 transport.headers.Host；http/httpupgrade 也可写 transport.host
    QString host = jsonString(transport, "host");
    if (host.isEmpty()) {
        const QJsonObject headers = transport.value(QStringLiteral("headers")).toObject();
        host = jsonString(headers, "Host");
        if (host.isEmpty()) {
            host = jsonString(headers, "host");
        }
    }

    profile->wsPath = effectivePath;
    profile->wsHost = host;

    switch (mapped) {
    case Transport::Xhttp:
        profile->xhttpPath = effectivePath;
        profile->xhttpHost = host;
        profile->xhttpMode = QStringLiteral("auto");
        break;
    case Transport::HttpUpgrade:
        profile->httpupgradePath = effectivePath;
        profile->httpupgradeHost = host;
        break;
    case Transport::Grpc: {
        const QString serviceName = jsonString(transport, "service_name");
        profile->grpcServiceName = serviceName;
        // sing-box 的 grpc 没有 multiMode 概念
        break;
    }
    default:
        break;
    }
}

// tls / reality
void applyTls(const QJsonObject &outbound, Profile *profile, QStringList *warnings)
{
    const QJsonObject tls = outbound.value(QStringLiteral("tls")).toObject();
    const bool enabled = jsonBool(tls, "enabled", false);
    const QJsonObject reality = tls.value(QStringLiteral("reality")).toObject();
    const bool hasReality = jsonBool(reality, "enabled", false);

    if (hasReality) {
        profile->security = Security::Reality;
        const QString publicKey = jsonString(reality, "public_key");
        if (publicKey.isEmpty()) {
            profile->supported = false;
            profile->unsupportedReason = QStringLiteral("REALITY 节点缺少公钥（public_key）");
        } else {
            profile->publicKey = publicKey;
        }
        const QString shortId = jsonString(reality, "short_id").toLower();
        if (!shortId.isEmpty()) {
            bool hexOk = shortId.size() % 2 == 0;
            for (const QChar c : shortId) {
                const bool hex = (c >= QLatin1Char('0') && c <= QLatin1Char('9'))
                              || (c >= QLatin1Char('a') && c <= QLatin1Char('f'));
                if (!hex) {
                    hexOk = false;
                    break;
                }
            }
            if (hexOk) {
                profile->shortId = shortId;
            }
        }
    } else if (enabled) {
        profile->security = Security::Tls;
    } else {
        profile->security = Security::None;
    }

    // 指纹：tls.utls.fingerprint
    QString fingerprint;
    const QJsonObject utls = tls.value(QStringLiteral("utls")).toObject();
    if (jsonBool(utls, "enabled", false)) {
        fingerprint = jsonString(utls, "fingerprint");
    }
    profile->fingerprint = detail::normalizeFingerprint(fingerprint, warnings);
    if (profile->fingerprint.isEmpty() && profile->security == Security::Reality) {
        profile->fingerprint = QStringLiteral("chrome");
    }

    // SNI：tls.server_name；reality 缺省时回落 reality.handshake.server
    QString sni = jsonString(tls, "server_name");
    if (sni.isEmpty() && hasReality) {
        const QJsonObject handshake = reality.value(QStringLiteral("handshake")).toObject();
        sni = jsonString(handshake, "server");
    }
    if (sni.isEmpty()) {
        sni = profile->wsHost;
    }
    if (sni.isEmpty()) {
        sni = profile->server;
    }
    profile->sni = sni;

    profile->alpn = jsonStringList(tls, "alpn");

    // insecure 是 allowInsecure 家族
    if (jsonBool(tls, "insecure", false)) {
        if (warnings != nullptr) {
            warnings->append(detail::kAllowInsecureWarning);
        }
    }

    QString comboReason;
    if (!detail::validateCombination(profile->transport, profile->security, &comboReason)) {
        profile->supported = false;
        profile->unsupportedReason = comboReason;
    }
}

bool isNonNodeType(const QString &type)
{
    static const QStringList kNonNodes = {
        QStringLiteral("direct"),   QStringLiteral("block"),
        QStringLiteral("selector"), QStringLiteral("urltest"),
        QStringLiteral("dns"),      QStringLiteral("socks"),
        QStringLiteral("http"),
    };
    return kNonNodes.contains(type);
}

} // namespace

bool looksLikeSingBox(const QString &text)
{
    const QString trimmed = text.trimmed();
    if (!trimmed.startsWith(QLatin1Char('{'))) {
        return false;
    }
    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(trimmed.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) {
        return false;
    }
    const QJsonObject root = doc.object();
    const QJsonValue outbounds = root.value(QStringLiteral("outbounds"));
    if (!outbounds.isArray() || outbounds.toArray().isEmpty()) {
        return false;
    }

    // 【2026-11-28 修：判据曾经过严，把合法的最小配置挡在门外】
    //
    // 早期版本除 `outbounds` 外还要求有 log/dns/inbounds/route 之一，理由是
    // "只有 outbounds 可能是巧合"。实测反例（QA 报，我复核）：
    //     {"outbounds":[{type:vless,...}]}                → 0 节点 + FMT-004
    //     同一份 + 一个无关的 "log" 键                     → 立刻解析出 1 节点
    // 机场只吐 outbounds 是完全合法的 sing-box 配置，用户看到的就是"导不进来"。
    //
    // 那"防巧合"还需要吗？需要，但**判据不该是别的骨架键**，而是 outbounds 里
    // 的**元素本身**：至少有一个对象带 `type` 字符串。这才是"这是一份配置"
    // 的证据 —— 巧合撞上一份 `{"outbounds": [...]}` 且元素带 type 的概率，
    // 比撞上一个 log 键低得多。
    for (const QJsonValue &item : outbounds.toArray()) {
        if (item.isObject() && item.toObject().value(QStringLiteral("type")).isString()) {
            return true;
        }
    }
    return false;
}

Result parse(const QString &jsonText)
{
    Result result;

    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(jsonText.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError) {
        result.errorDetail = QStringLiteral("JSON 解析失败：%1（第 %2 字节）")
                                 .arg(error.errorString())
                                 .arg(error.offset);
        return result;
    }
    if (!doc.isObject()) {
        result.errorDetail = QStringLiteral("sing-box 配置的顶层不是 JSON 对象");
        return result;
    }

    const QJsonObject root = doc.object();
    const QJsonValue outboundsValue = root.value(QStringLiteral("outbounds"));
    if (!outboundsValue.isArray()) {
        result.errorDetail = QStringLiteral("sing-box 配置里没有 outbounds 数组");
        return result;
    }

    int index = 0;
    for (const QJsonValue &item : outboundsValue.toArray()) {
        ++index;
        if (!item.isObject()) {
            continue;
        }
        const QJsonObject outbound = item.toObject();
        const QString type = jsonString(outbound, "type").toLower();

        // 路由骨架不是节点：略过且**不计入 skipped**
        if (isNonNodeType(type)) {
            ++result.nonNodeOutbounds;
            continue;
        }

        LineResult lineResult;
        lineResult.lineNo = index;

        const QString server = jsonString(outbound, "server");
        const int port = jsonInt(outbound, "server_port", jsonInt(outbound, "port", 0));
        const QString name = jsonString(outbound, "tag");

        if (server.isEmpty()) {
            lineResult.outcome = failure(codes::kNodeField, QStringLiteral("server"),
                                         QStringLiteral("该出站缺少服务器地址"));
            lineResult.maskedHead = QStringLiteral("#") + QString::number(index);
            result.skipped.append(lineResult);
            continue;
        }
        if (port < 1 || port > 65535) {
            lineResult.outcome = failure(codes::kNodeValue, QStringLiteral("port"),
                                         QStringLiteral("端口必须是 1 到 65535 之间的整数"));
            lineResult.maskedHead = QStringLiteral("#") + QString::number(index);
            result.skipped.append(lineResult);
            continue;
        }
        if (detail::isSelfLoop(server, port)) {
            lineResult.outcome = failure(codes::kNodeValue, QStringLiteral("server"),
                                         QStringLiteral("该节点指向本机代理端口，会造成流量自环"));
            lineResult.maskedHead = QStringLiteral("#") + QString::number(index);
            result.skipped.append(lineResult);
            continue;
        }

        ParseOutcome outcome;
        outcome.ok = true;
        Profile &profile = outcome.profile;
        profile.server = server;
        profile.port = port;

        if (type == QLatin1String("vless") || type == QLatin1String("vmess")) {
            profile.protocol = (type == QLatin1String("vless")) ? Protocol::Vless
                                                                : Protocol::Vmess;
            QString uuid;
            if (!detail::normalizeUuid(jsonString(outbound, "uuid"), &uuid)) {
                lineResult.outcome = failure(codes::kNodeField, QStringLiteral("uuid"),
                                             QStringLiteral("该节点缺少合法的 UUID"));
                lineResult.maskedHead = QStringLiteral("#") + QString::number(index);
                result.skipped.append(lineResult);
                continue;
            }
            profile.credentialId = uuid;
            if (profile.protocol == Protocol::Vless) {
                profile.encryption = QStringLiteral("none");
                const QString flow = jsonString(outbound, "flow");
                if (flow == QLatin1String("xtls-rprx-vision")
                    || flow == QLatin1String("xtls-rprx-vision-udp443")) {
                    profile.flow = flow;
                } else if (!flow.isEmpty()) {
                    outcome.warnings.append(QStringLiteral("[降级] 未知 flow 取值已清空"));
                }
            } else {
                QString cipher = jsonString(outbound, "security").toLower();
                static const QStringList kAllowed = {
                    QStringLiteral("auto"), QStringLiteral("aes-128-gcm"),
                    QStringLiteral("chacha20-poly1305"), QStringLiteral("none"),
                    QStringLiteral("zero"),
                };
                if (!kAllowed.contains(cipher)) {
                    if (!cipher.isEmpty()) {
                        outcome.warnings.append(
                            QStringLiteral("[降级] 未知 vmess 加密方式已按 auto 处理"));
                    }
                    cipher = QStringLiteral("auto");
                }
                profile.encryption = cipher;
                profile.alterId = 0;
            }
        } else if (type == QLatin1String("trojan")) {
            profile.protocol = Protocol::Trojan;
            const QString password = jsonString(outbound, "password");
            if (password.isEmpty()) {
                lineResult.outcome = failure(codes::kNodeField, QStringLiteral("password"),
                                             QStringLiteral("trojan 节点缺少密码"));
                lineResult.maskedHead = QStringLiteral("#") + QString::number(index);
                result.skipped.append(lineResult);
                continue;
            }
            profile.credentialPw = password;
        } else if (type == QLatin1String("shadowsocks")) {
            profile.protocol = Protocol::Shadowsocks;
            const QString method = jsonString(outbound, "method").toLower();
            const QString password = jsonString(outbound, "password");
            if (password.isEmpty() || method.isEmpty()) {
                lineResult.outcome = failure(codes::kNodeField, QStringLiteral("password"),
                                             QStringLiteral("shadowsocks 节点缺少密码或加密方式"));
                lineResult.maskedHead = QStringLiteral("#") + QString::number(index);
                result.skipped.append(lineResult);
                continue;
            }
            if (!isSupportedSsCipher(method)) {
                lineResult.outcome = failure(codes::kNodeValue, QStringLiteral("method"),
                                             QStringLiteral("shadowsocks 加密方式不在内核支持范围内"));
                lineResult.maskedHead = QStringLiteral("#") + QString::number(index);
                result.skipped.append(lineResult);
                continue;
            }
            profile.ssMethod = method;
            profile.credentialPw = password;
            profile.transport = Transport::Tcp;
            profile.security = Security::None;
        } else if (type == QLatin1String("hysteria2")) {
            profile.protocol = Protocol::Hysteria2;
            profile.credentialPw = jsonString(outbound, "password");
            if (profile.credentialPw.isEmpty()) {
                outcome.warnings.append(QStringLiteral("[注意] 该 hysteria2 节点无认证密码"));
            }
            profile.transport = Transport::Hysteria;
            profile.security = Security::Tls;
        } else if (type == QLatin1String("tuic")) {
            // 内核不支持，但必须**可见地**落库（与分享链接 / Clash 两条路径同口径）。
            // 早期版本让 tuic 落进下面的 else 分支，结果是 protocol=Unsupported
            // 而 unsupportedScheme="tuic" —— UI 上看起来一样灰显，但数据模型里
            // 少了 Tuic 这个协议身份，将来内核支持时无法按协议批量启用。
            profile.protocol = Protocol::Tuic;
            profile.unsupportedScheme = QStringLiteral("tuic");
            profile.unsupportedReason = QStringLiteral("不支持的协议（Xray 内核不支持）");
            profile.supported = false;
            profile.credentialId = jsonString(outbound, "uuid");
            profile.credentialPw = jsonString(outbound, "password");
            profile.security = Security::Tls;
            profile.transport = Transport::Tcp;
            outcome.warnings.append(
                QStringLiteral("[不支持] 该协议无法连接，仅作展示，可删除"));
            profile.name = detail::finalizeName(
                name, QStringLiteral("tuic-%1:%2").arg(server).arg(port));
            lineResult.outcome = outcome;
            result.nodes.append(lineResult);
            continue;
        } else {
            // 认不出的类型：可见地不支持（与 Clash / 分享链接同口径）
            profile.protocol = Protocol::Unsupported;
            profile.unsupportedScheme = type.isEmpty() ? QStringLiteral("unknown") : type;
            profile.unsupportedReason = QStringLiteral("不支持的协议（Xray 内核不支持）");
            profile.supported = false;
            profile.name = detail::finalizeName(
                name, QStringLiteral("%1-%2:%3")
                          .arg(profile.unsupportedScheme)
                          .arg(server)
                          .arg(port));
            outcome.warnings.append(
                QStringLiteral("[不支持] 该协议无法连接，仅作展示，可删除"));
            lineResult.outcome = outcome;
            result.nodes.append(lineResult);
            continue;
        }

        // 传输 / 安全：ss 与 hysteria2 已硬绑，跳过通用组装
        if (profile.protocol != Protocol::Shadowsocks
            && profile.protocol != Protocol::Hysteria2) {
            applyTransport(outbound, &profile, &outcome.warnings);
            applyTls(outbound, &profile, &outcome.warnings);
        }
        if (profile.protocol == Protocol::Trojan && profile.security != Security::Reality) {
            profile.security = Security::Tls;
        }

        profile.name = detail::finalizeName(
            name, QStringLiteral("%1-%2:%3").arg(type).arg(server).arg(port));
        lineResult.outcome = outcome;
        result.nodes.append(lineResult);
    }

    result.ok = true;
    return result;
}

} // namespace SingBoxSubset
