
#include "ClashSubset.h"

#include "parse_internal.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QUrl>

#include <algorithm>

namespace ClashSubset {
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

QString str(const YamlLite::Value &map, const char *key)
{
    const YamlLite::Value *value = map.find(QString::fromLatin1(key));
    return value == nullptr ? QString() : value->asString().trimmed();
}

const YamlLite::Value *child(const YamlLite::Value &map, const char *key)
{
    return map.find(QString::fromLatin1(key));
}

bool boolOf(const YamlLite::Value &map, const char *key, bool fallback)
{
    const YamlLite::Value *value = child(map, key);
    if (value == nullptr) {
        return fallback;
    }
    bool out = fallback;
    if (!value->asBool(&out)) {
        return fallback;
    }
    return out;
}

QStringList alpnOf(const YamlLite::Value &map)
{
    const YamlLite::Value *value = child(map, "alpn");
    if (value == nullptr || value->isEmptyLike()) {
        return {};
    }
    if (value->isSeq()) {
        QStringList out;
        for (const auto &item : value->items()) {
            const QString text = item.asString().trimmed();
            if (!text.isEmpty()) {
                out << text;
            }
        }
        return out;
    }
    return UriParser::detail::splitCommaList(value->asString());
}

bool isSupportedSsCipher(const QString &cipher)
{
    return detail::isSupportedSsMethod(cipher);
}

QJsonValue yamlToJson(const YamlLite::Value &value)
{
    switch (value.kind()) {
    case YamlLite::Value::Kind::Null:
        return QJsonValue(QJsonValue::Null);
    case YamlLite::Value::Kind::Bool:
        return QJsonValue(value.boolean());
    case YamlLite::Value::Kind::Number:
        return QJsonValue(value.number());
    case YamlLite::Value::Kind::String:
        return QJsonValue(value.string());
    case YamlLite::Value::Kind::Seq: {
        QJsonArray array;
        for (const auto &item : value.items()) {
            array.append(yamlToJson(item));
        }
        return array;
    }
    case YamlLite::Value::Kind::Map: {
        QJsonObject object;
        for (const auto &entry : value.entries()) {
            object.insert(entry.first, yamlToJson(entry.second));
        }
        return object;
    }
    }
    return QJsonValue();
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

bool extraFromYaml(const YamlLite::Value &value, QJsonObject *out)
{
    if (value.isMap()) {
        if (out != nullptr) {
            *out = yamlToJson(value).toObject();
        }
        return true;
    }
    if (value.isString()) {
        return jsonObjectFromText(value.asString(), out);
    }
    return false;
}

QString allowInsecureWarning()
{
    return QStringLiteral("allowInsecure was removed from Xray and was ignored; "
                          "use pinnedPeerCertSha256 instead");
}

QString vmessCipherOf(const YamlLite::Value &map, QStringList *warnings)
{
    QString cipher = str(map, "cipher").toLower();
    if (cipher.isEmpty()) {
        return QStringLiteral("auto");
    }
    static const QStringList kAllowed = {
        QStringLiteral("auto"),          QStringLiteral("aes-128-gcm"),
        QStringLiteral("chacha20-poly1305"), QStringLiteral("none"),
        QStringLiteral("zero"),
    };
    if (!kAllowed.contains(cipher)) {
        if (warnings != nullptr) {
            warnings->append(QStringLiteral(
                "[fallback] Unknown vmess cipher was treated as auto"));
        }
        return QStringLiteral("auto");
    }
    return cipher;
}

void applyTransport(const YamlLite::Value &entry, Profile *profile, QStringList *warnings)
{
    const QString network = str(entry, "network").toLower();

    bool h2Migrated = false;
    bool unsupported = false;
    QString detail;
    Transport transport = Transport::Tcp;
    detail::mapTransport(network, &transport, &h2Migrated, &unsupported, &detail);
    profile->transport = transport;
    profile->h2Migrated = h2Migrated;

    if (unsupported) {
        profile->supported = false;
        profile->unsupportedReason = detail.isEmpty()
                                         ? QStringLiteral("不支持的传输方式")
                                         : detail;
    }
    if (h2Migrated && warnings != nullptr) {
        warnings->append(QStringLiteral(
            "[migrated] Node used the removed HTTP transport; generated as XHTTP "
            "compatibility mode"));
    }

    const char *optsKey = "ws-opts";
    if (transport == Transport::Xhttp) {
        optsKey = child(entry, "xhttp-opts") != nullptr ? "xhttp-opts"
                        : (child(entry, "h2-opts") != nullptr ? "h2-opts" : "ws-opts");
    } else if (transport == Transport::HttpUpgrade) {
        optsKey = child(entry, "http-upgrade-opts") != nullptr ? "http-upgrade-opts"
                                                               : "ws-opts";
    }

    QString path = QStringLiteral("/");
    QString host;
    QString xhttpMode;
    QJsonObject xhttpExtra;
    const YamlLite::Value *opts = child(entry, optsKey);
    if (opts != nullptr && opts->isMap()) {
        const QString rawPath = str(*opts, "path");
        if (!rawPath.isEmpty()) {
            path = rawPath;
        }
        if (const YamlLite::Value *headers = child(*opts, "headers");
            headers != nullptr && headers->isMap()) {
            host = str(*headers, "Host");
            if (host.isEmpty()) {
                host = str(*headers, "host");
            }
        }
        if (host.isEmpty()) {
            if (const YamlLite::Value *hosts = child(*opts, "host");
                hosts != nullptr && hosts->isSeq() && !hosts->items().isEmpty()) {
                host = hosts->items().first().asString().trimmed();
                if (hosts->items().size() > 1 && warnings != nullptr) {
                    warnings->append(QStringLiteral(
                        "[fallback] host has multiple values; using the first"));
                }
            } else if (hosts != nullptr && hosts->isString()) {
                host = hosts->asString().trimmed();
            }
        }
        if (transport == Transport::Xhttp) {
            xhttpMode = str(*opts, "mode").toLower();
            if (const YamlLite::Value *extra = child(*opts, "extra");
                extra != nullptr && !extra->isNull()) {
                if (!extraFromYaml(*extra, &xhttpExtra) && warnings != nullptr) {
                    warnings->append(QStringLiteral(
                        "[fallback] xhttp extra is not a valid JSON object and was ignored"));
                }
            }
        }
    }

    profile->wsPath = path;
    profile->wsHost = host;
    if (transport == Transport::Xhttp) {
        profile->xhttpPath = path;
        profile->xhttpHost = host;
        QString mode = xhttpMode;
        if (mode.isEmpty()) {
            mode = str(entry, "xhttp-mode").toLower();
        }
        static const QStringList kModes = {
            QStringLiteral("auto"), QStringLiteral("packet-up"),
            QStringLiteral("stream-up"), QStringLiteral("stream-one"),
        };
        if (!kModes.contains(mode)) {
            mode = QStringLiteral("auto");
        }
        profile->xhttpMode = mode;
        profile->xhttpExtra = xhttpExtra;
    }
    if (transport == Transport::HttpUpgrade) {
        profile->httpupgradePath = path;
        profile->httpupgradeHost = host;
    }
    if (transport == Transport::Grpc) {
        if (const YamlLite::Value *grpc = child(entry, "grpc-opts");
            grpc != nullptr && grpc->isMap()) {
            profile->grpcServiceName = str(*grpc, "grpc-service-name");
            const QString mode = str(*grpc, "grpc-mode").toLower();
            profile->grpcMultiMode = (mode == QLatin1String("multi"));
        }
    }
}

void applySecurity(const YamlLite::Value &entry, Profile *profile, QStringList *warnings)
{
    const bool tls = boolOf(entry, "tls", false);

    const YamlLite::Value *reality = child(entry, "reality-opts");
    const bool hasReality = reality != nullptr && reality->isMap();

    if (hasReality) {
        profile->security = Security::Reality;
        const QString publicKey = str(*reality, "public-key");
        if (publicKey.isEmpty()) {
            profile->supported = false;
            profile->unsupportedReason = QStringLiteral("REALITY 节点缺少公钥（public-key）");
        } else {
            profile->publicKey = publicKey;
        }
        const QString shortId = str(*reality, "short-id").toLower();
        if (!shortId.isEmpty()) {
            bool hexOk = !shortId.isEmpty() && shortId.size() % 2 == 0;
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
            } else if (warnings != nullptr) {
                warnings->append(QStringLiteral(
                    "[fallback] reality short-id is not even-length hex and was ignored"));
            }
        }
        profile->spiderX = QStringLiteral("/");
    } else if (tls) {
        profile->security = Security::Tls;
    } else {
        profile->security = Security::None;
    }

    QString fingerprint = str(entry, "client-fingerprint");
    if (fingerprint.isEmpty()) {
        fingerprint = str(entry, "fingerprint");
    }
    profile->fingerprint = detail::normalizeFingerprint(fingerprint, warnings);
    if (profile->fingerprint.isEmpty() && profile->security == Security::Reality) {
        profile->fingerprint = QStringLiteral("chrome");
    }

    QString sni = str(entry, "servername");
    if (sni.isEmpty()) {
        sni = str(entry, "sni");
    }
    if (sni.isEmpty()) {
        sni = profile->wsHost;
    }
    if (sni.isEmpty()) {
        sni = profile->server;
    }
    profile->sni = sni;

    profile->alpn = alpnOf(entry);

    const YamlLite::Value *skipVerify = child(entry, "skip-cert-verify");
    if (skipVerify != nullptr && !skipVerify->isEmptyLike()) {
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

ParseOutcome unsupportedType(const QString &type, const QString &server, int port,
                             const QString &name)
{
    ParseOutcome outcome;
    outcome.ok = true;
    Profile &profile = outcome.profile;
    profile.protocol = Protocol::Unsupported;
    profile.unsupportedScheme = type;
    profile.unsupportedReason = QStringLiteral("不支持的协议（Xray 内核不支持）");
    profile.supported = false;
    profile.server = server;
    profile.port = port;
    profile.name = detail::finalizeName(name,
                                        QStringLiteral("%1-%2:%3").arg(type).arg(server).arg(port));
    outcome.warnings.append(QStringLiteral(
        "[unsupported] This protocol cannot connect and is display-only; it may be removed"));
    return outcome;
}

} // namespace

LineResult convertOne(const YamlLite::Value &entry, int sequenceNo)
{
    LineResult result;
    result.lineNo = sequenceNo;

    if (!entry.isMap()) {
        result.outcome = failure(codes::kNodeField, QStringLiteral("type"),
                                 QStringLiteral("该节点不是键值映射"));
        result.maskedHead = QStringLiteral("#") + QString::number(sequenceNo);
        return result;
    }

    const QString type = str(entry, "type").toLower();
    const QString name = str(entry, "name");
    const QString server = str(entry, "server");

    if (server.isEmpty()) {
        result.outcome = failure(codes::kNodeField, QStringLiteral("server"),
                                 QStringLiteral("该节点缺少服务器地址"));
        result.maskedHead = QStringLiteral("#") + QString::number(sequenceNo);
        return result;
    }

    int port = 0;
    const YamlLite::Value *portValue = child(entry, "port");
    if (portValue == nullptr || !portValue->asInt(&port)) {
        result.outcome = failure(codes::kNodeField, QStringLiteral("port"),
                                 QStringLiteral("该节点缺少端口"));
        result.maskedHead = QStringLiteral("#") + QString::number(sequenceNo);
        return result;
    }
    if (port < 1 || port > 65535) {
        result.outcome = failure(codes::kNodeValue, QStringLiteral("port"),
                                 QStringLiteral("端口必须是 1 到 65535 之间的整数"));
        result.maskedHead = QStringLiteral("#") + QString::number(sequenceNo);
        return result;
    }
    if (detail::isSelfLoop(server, port)) {
        result.outcome = failure(codes::kNodeValue, QStringLiteral("server"),
                                 QStringLiteral("该节点指向本机代理端口，会造成流量自环"));
        result.maskedHead = QStringLiteral("#") + QString::number(sequenceNo);
        return result;
    }

    ParseOutcome outcome;
    outcome.ok = true;
    Profile &profile = outcome.profile;
    profile.server = server;
    profile.port = port;

    if (type == QLatin1String("vless")) {
        profile.protocol = Protocol::Vless;
        QString uuid;
        if (!detail::normalizeUuid(str(entry, "uuid"), &uuid)) {
            result.outcome = failure(codes::kNodeField, QStringLiteral("uuid"),
                                     QStringLiteral("vless 节点缺少合法的 UUID"));
            result.maskedHead = QStringLiteral("#") + QString::number(sequenceNo);
            return result;
        }
        profile.credentialId = uuid;
        profile.encryption = QStringLiteral("none");

        const QString flow = str(entry, "flow");
        if (!flow.isEmpty()) {
            if (flow == QLatin1String("xtls-rprx-vision")
                || flow == QLatin1String("xtls-rprx-vision-udp443")) {
                profile.flow = flow;
            } else {
                outcome.warnings.append(QStringLiteral(
                    "[fallback] Unknown flow value was cleared"));
            }
        }
    } else if (type == QLatin1String("vmess")) {
        profile.protocol = Protocol::Vmess;
        QString uuid;
        if (!detail::normalizeUuid(str(entry, "uuid"), &uuid)) {
            result.outcome = failure(codes::kNodeField, QStringLiteral("uuid"),
                                     QStringLiteral("vmess 节点缺少合法的 UUID"));
            result.maskedHead = QStringLiteral("#") + QString::number(sequenceNo);
            return result;
        }
        profile.credentialId = uuid;
        profile.encryption = vmessCipherOf(entry, &outcome.warnings);

        int alterId = 0;
        if (const YamlLite::Value *alter = child(entry, "alterId");
            alter != nullptr && alter->asInt(&alterId) && alterId > 0) {
            outcome.warnings.append(
                QStringLiteral("[downgraded] Legacy vmess node with alterId>0 was "
                               "generated as AEAD (alterId=0)"));
        }
        profile.alterId = 0;
    } else if (type == QLatin1String("trojan")) {
        profile.protocol = Protocol::Trojan;
        const QString password = str(entry, "password");
        if (password.isEmpty()) {
            result.outcome = failure(codes::kNodeField, QStringLiteral("password"),
                                     QStringLiteral("trojan 节点缺少密码"));
            result.maskedHead = QStringLiteral("#") + QString::number(sequenceNo);
            return result;
        }
        profile.credentialPw = password;
        profile.transport = Transport::Tcp;
        profile.security = Security::Tls;
    } else if (type == QLatin1String("ss") || type == QLatin1String("shadowsocks")) {
        profile.protocol = Protocol::Shadowsocks;
        const QString cipher = str(entry, "cipher").toLower();
        const QString password = str(entry, "password");

        const QString plugin = str(entry, "plugin");
        if (!plugin.isEmpty()) {
            profile.protocol = Protocol::Unsupported;
            profile.unsupportedScheme = QStringLiteral("ss+plugin");
            profile.unsupportedReason =
                QStringLiteral("带插件的 Shadowsocks（Xray 内核不支持）");
            profile.supported = false;
            profile.credentialPw = password;
            profile.ssMethod = cipher;
            profile.transport = Transport::Tcp;
            profile.security = Security::None;
            profile.name = detail::finalizeName(
                name, QStringLiteral("ss-%1:%2").arg(server).arg(port));
            outcome.warnings.append(
                QStringLiteral("[unsupported] Shadowsocks node with plugin cannot "
                               "connect and is display-only"));
            result.outcome = outcome;
            return result;
        }

        if (password.isEmpty() || cipher.isEmpty()) {
            result.outcome = failure(codes::kNodeField, QStringLiteral("password"),
                                     QStringLiteral("shadowsocks 节点缺少密码或加密方式"));
            result.maskedHead = QStringLiteral("#") + QString::number(sequenceNo);
            return result;
        }
        if (!isSupportedSsCipher(cipher)) {
            result.outcome = failure(codes::kNodeValue, QStringLiteral("cipher"),
                                     QStringLiteral("shadowsocks 加密方式不在内核支持范围内"));
            result.maskedHead = QStringLiteral("#") + QString::number(sequenceNo);
            return result;
        }
        profile.ssMethod = cipher;
        profile.credentialPw = password;
        profile.transport = Transport::Tcp;
        profile.security = Security::None;
    } else if (type == QLatin1String("hysteria2") || type == QLatin1String("hy2")) {
        profile.protocol = Protocol::Hysteria2;
        QString password = str(entry, "password");
        if (password.isEmpty()) {
            password = str(entry, "auth");
        }
        profile.credentialPw = password;
        if (password.isEmpty()) {
            outcome.warnings.append(QStringLiteral(
                "[notice] This hysteria2 node has no authentication password"));
        }
        profile.transport = Transport::Hysteria;
        profile.security = Security::Tls;
        const QString obfs = str(entry, "obfs");
        if (!obfs.isEmpty() && obfs.compare(QLatin1String("none"), Qt::CaseInsensitive) != 0) {
            outcome.warnings.append(QStringLiteral("[ignored] hy2 obfs parameter"));
        }
    } else if (type == QLatin1String("tuic")) {
        profile.protocol = Protocol::Tuic;
        profile.unsupportedScheme = QStringLiteral("tuic");
        profile.unsupportedReason = QStringLiteral("不支持的协议（Xray 内核不支持）");
        profile.supported = false;
        profile.credentialId = str(entry, "uuid");
        const QString password = str(entry, "password");
        profile.credentialPw = password;
        profile.security = Security::Tls;
        profile.transport = Transport::Tcp;
        outcome.warnings.append(
            QStringLiteral("[unsupported] This protocol cannot connect and is "
                           "display-only; it may be removed"));
        profile.name = detail::finalizeName(
            name, QStringLiteral("tuic-%1:%2").arg(server).arg(port));
        result.outcome = outcome;
        return result;
    } else {
        result.outcome = unsupportedType(type.isEmpty() ? QStringLiteral("unknown") : type,
                                         server, port, name);
        return result;
    }

    if (profile.protocol != Protocol::Shadowsocks && profile.protocol != Protocol::Hysteria2) {
        applyTransport(entry, &profile, &outcome.warnings);
        applySecurity(entry, &profile, &outcome.warnings);
    }
    if (profile.protocol == Protocol::Trojan && profile.security != Security::Reality) {
        profile.security = Security::Tls;
    }

    profile.name = detail::finalizeName(
        name, QStringLiteral("%1-%2:%3").arg(type).arg(server).arg(port));
    result.outcome = outcome;
    return result;
}

Result parse(const QString &yamlText)
{
    Result result;

    if (yamlText.trimmed().isEmpty()) {
        result.errorDetail = QStringLiteral("订阅正文为空");
        return result;
    }

    const YamlLite::Document doc = YamlLite::parse(yamlText);
    if (!doc.ok) {
        result.errorDetail = doc.errorDetail;
        result.errorLine = doc.errorLine;
        return result;
    }
    if (!doc.root.isMap()) {
        result.errorDetail = QStringLiteral("Clash 配置的顶层不是键值映射");
        return result;
    }

    if (const YamlLite::Value *providers = doc.root.find(QStringLiteral("proxy-providers"));
        providers != nullptr && providers->isMap() && !providers->entries().isEmpty()) {
        result.warnings.append(QStringLiteral(
            "This config contains proxy-providers (subscriptions that require "
            "extra fetching); this version imports only static nodes from proxies"));
    }

    const YamlLite::Value *proxies = doc.root.find(QStringLiteral("proxies"));
    if (proxies == nullptr) {
        result.errorDetail = QStringLiteral("Clash 配置里没有 proxies 节点列表");
        return result;
    }
    if (proxies->isNull()) {
        result.ok = true;
        return result;
    }
    if (!proxies->isSeq()) {
        result.errorDetail = QStringLiteral("Clash 的 proxies 不是节点列表");
        return result;
    }
    if (proxies->items().isEmpty()) {
        result.ok = true;
        return result;
    }

    int index = 0;
    for (const YamlLite::Value &item : proxies->items()) {
        ++index;
        LineResult converted = convertOne(item, index);
        if (converted.outcome.ok) {
            result.nodes.append(converted);
        } else {
            result.skipped.append(converted);
        }
    }

    result.ok = true;
    return result;
}

} // namespace ClashSubset
