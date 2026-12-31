
#include "SingBoxSubset.h"

#include "parse_internal.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QUrl>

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

bool isSupportedSsCipher(const QString &cipher)
{
    return UriParser::detail::isSupportedSsMethod(cipher);
}

bool jsonObjectFromText(const QString &text, QJsonObject *out)
{
    QString candidate = text.trimmed();
    if (candidate.startsWith(QLatin1String("%7B"), Qt::CaseInsensitive)) {
        candidate = QUrl::fromPercentEncoding(candidate.toUtf8());
    }
    if (candidate.isEmpty()) {
        return false;
    }
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(candidate.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return false;
    }
    if (out != nullptr) {
        *out = document.object();
    }
    return true;
}

QString allowInsecureWarning()
{
    return QStringLiteral("allowInsecure was removed from Xray and was ignored; "
                          "use pinnedPeerCertSha256 instead");
}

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
            "[migrated] Node used the removed HTTP transport; generated as XHTTP "
            "compatibility mode"));
    }

    const QString path = jsonString(transport, "path");
    const QString effectivePath = path.isEmpty() ? QStringLiteral("/") : path;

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
    case Transport::Xhttp: {
        profile->xhttpPath = effectivePath;
        profile->xhttpHost = host;
        QString mode = jsonString(transport, "mode").toLower();
        static const QStringList kModes = {
            QStringLiteral("auto"), QStringLiteral("packet-up"),
            QStringLiteral("stream-up"), QStringLiteral("stream-one"),
        };
        if (mode.isEmpty()) {
            mode = QStringLiteral("auto");
        } else if (!kModes.contains(mode)) {
            if (warnings != nullptr) {
                warnings->append(QStringLiteral(
                    "[fallback] Unknown xhttp mode \"%1\"; using auto").arg(mode));
            }
            mode = QStringLiteral("auto");
        }
        profile->xhttpMode = mode;

        const QJsonValue extraValue = transport.value(QStringLiteral("extra"));
        if (extraValue.isObject()) {
            profile->xhttpExtra = extraValue.toObject();
        } else if (extraValue.isString()) {
            QJsonObject extra;
            if (jsonObjectFromText(extraValue.toString(), &extra)) {
                profile->xhttpExtra = extra;
            } else if (warnings != nullptr) {
                warnings->append(QStringLiteral(
                    "[fallback] xhttp extra is not a valid JSON object and was ignored"));
            }
        } else if (!extraValue.isUndefined() && !extraValue.isNull() && warnings != nullptr) {
            warnings->append(QStringLiteral(
                "[fallback] xhttp extra is not a JSON object and was ignored"));
        }
        break;
    }
    case Transport::HttpUpgrade:
        profile->httpupgradePath = effectivePath;
        profile->httpupgradeHost = host;
        break;
    case Transport::Grpc: {
        const QString serviceName = jsonString(transport, "service_name");
        profile->grpcServiceName = serviceName;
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

    QString fingerprint;
    const QJsonObject utls = tls.value(QStringLiteral("utls")).toObject();
    if (jsonBool(utls, "enabled", false)) {
        fingerprint = jsonString(utls, "fingerprint");
    }
    profile->fingerprint = detail::normalizeFingerprint(fingerprint, warnings);
    if (profile->fingerprint.isEmpty() && profile->security == Security::Reality) {
        profile->fingerprint = QStringLiteral("chrome");
    }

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

    if (jsonBool(tls, "insecure", false)) {
        if (warnings != nullptr) {
            warnings->append(allowInsecureWarning());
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
        QStringLiteral("dns"),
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
                    outcome.warnings.append(QStringLiteral(
                        "[fallback] Unknown flow value was cleared"));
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
                            QStringLiteral("[fallback] Unknown vmess cipher was "
                                           "treated as auto"));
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
        } else if (type == QLatin1String("socks") || type == QLatin1String("http")) {
            const bool socks = type == QLatin1String("socks");
            if (socks && outbound.contains(QStringLiteral("version"))
                && jsonString(outbound, "version") != QLatin1String("5")) {
                lineResult.outcome = failure(codes::kNodeValue, QStringLiteral("version"),
                                             QStringLiteral("Only SOCKS version 5 is supported"));
                lineResult.maskedHead = QStringLiteral("#") + QString::number(index);
                result.skipped.append(lineResult);
                continue;
            }
            profile.protocol = socks ? Protocol::Socks : Protocol::Http;
            profile.credentialId = outbound.value(QStringLiteral("username")).toString();
            profile.credentialPw = outbound.value(QStringLiteral("password")).toString();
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
                outcome.warnings.append(QStringLiteral(
                    "[notice] This hysteria2 node has no authentication password"));
            }
            profile.transport = Transport::Hysteria;
            profile.security = Security::Tls;
        } else if (type == QLatin1String("tuic")) {
            profile.protocol = Protocol::Tuic;
            profile.unsupportedScheme = QStringLiteral("tuic");
            profile.unsupportedReason = QStringLiteral("不支持的协议（Xray 内核不支持）");
            profile.supported = false;
            profile.credentialId = jsonString(outbound, "uuid");
            profile.credentialPw = jsonString(outbound, "password");
            profile.security = Security::Tls;
            profile.transport = Transport::Tcp;
            outcome.warnings.append(
                QStringLiteral("[unsupported] This protocol cannot connect and is "
                               "display-only; it may be removed"));
            profile.name = detail::finalizeName(
                name, QStringLiteral("tuic-%1:%2").arg(server).arg(port));
            lineResult.outcome = outcome;
            result.nodes.append(lineResult);
            continue;
        } else {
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
                QStringLiteral("[unsupported] This protocol cannot connect and is "
                               "display-only; it may be removed"));
            lineResult.outcome = outcome;
            result.nodes.append(lineResult);
            continue;
        }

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
