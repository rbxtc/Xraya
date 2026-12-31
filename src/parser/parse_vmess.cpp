
#include "Base64.h"
#include "UriParser.h"
#include "parse_internal.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QStringList>
#include <QUrl>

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

QString decodePercentIfNeeded(const QString &value)
{
    if (!value.contains(QLatin1Char('%'))) {
        return value;
    }
    return QUrl::fromPercentEncoding(value.toUtf8());
}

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

QJsonObject xhttpOptsOf(const QJsonObject &object)
{
    const QJsonValue value = object.value(QStringLiteral("xhttp-opts"));
    if (value.isObject()) {
        return value.toObject();
    }
    if (value.isString()) {
        QJsonObject parsed;
        if (jsonObjectFromText(value.toString(), &parsed)) {
            return parsed;
        }
    }
    return {};
}

QString allowInsecureWarning()
{
    return QStringLiteral("allowInsecure was removed from Xray and was ignored; "
                          "use pinnedPeerCertSha256 instead");
}

bool jsonHasAllowInsecure(const QJsonObject &object)
{
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (UriParser::detail::isAllowInsecureKey(it.key())) {
            return true;
        }
    }
    return false;
}

bool decodeVmessJson(const QString &encoded, QJsonObject *out)
{
    QByteArray decoded;
    if (!Base64::decode(encoded.trimmed(), &decoded)) {
        return false;
    }
    QString text = QString::fromUtf8(decoded).trimmed();

    if (text.startsWith(QLatin1String("vmess://"), Qt::CaseInsensitive)) {
        QByteArray twice;
        if (!Base64::decode(text.mid(8), &twice)) {
            return false;
        }
        text = QString::fromUtf8(twice).trimmed();
        if (text.startsWith(QLatin1String("vmess://"), Qt::CaseInsensitive)) {
            return false;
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

QString withLegacyStreamAliases(const QString &queryRaw)
{
    QStringList additions;
    const QString type = UriParser::detail::queryValue(queryRaw, QStringLiteral("type")).trimmed();
    if (type.isEmpty()) {
        const QString obfs =
            UriParser::detail::queryValue(queryRaw, QStringLiteral("obfs")).trimmed();
        if (!obfs.isEmpty()) {
            additions << QStringLiteral("type=%1")
                             .arg(QString::fromLatin1(QUrl::toPercentEncoding(obfs)));
        }
    }

    const QString security =
        UriParser::detail::queryValue(queryRaw, QStringLiteral("security")).trimmed();
    if (security.isEmpty()) {
        const QString tls =
            UriParser::detail::queryValue(queryRaw, QStringLiteral("tls")).trimmed().toLower();
        if (tls == QLatin1String("1") || tls == QLatin1String("true")
            || tls == QLatin1String("tls") || tls == QLatin1String("reality")) {
            additions << QStringLiteral("security=%1")
                             .arg(tls == QLatin1String("reality") ? QStringLiteral("reality")
                                                                  : QStringLiteral("tls"));
        }
    }

    if (UriParser::detail::queryValue(queryRaw, QStringLiteral("sni")).trimmed().isEmpty()) {
        const QString peer =
            UriParser::detail::queryValue(queryRaw, QStringLiteral("peer")).trimmed();
        if (!peer.isEmpty()) {
            additions << QStringLiteral("sni=%1")
                             .arg(QString::fromLatin1(QUrl::toPercentEncoding(peer)));
        }
    }

    if (UriParser::detail::queryValue(queryRaw, QStringLiteral("host")).trimmed().isEmpty()) {
        const QString obfsParam =
            UriParser::detail::queryValue(queryRaw, QStringLiteral("obfsParam")).trimmed();
        if (!obfsParam.isEmpty()) {
            additions << QStringLiteral("host=%1")
                             .arg(QString::fromLatin1(QUrl::toPercentEncoding(obfsParam)));
        }
    }

    if (additions.isEmpty()) {
        return queryRaw;
    }
    if (queryRaw.isEmpty()) {
        return additions.join(QLatin1Char('&'));
    }
    return queryRaw + QLatin1Char('&') + additions.join(QLatin1Char('&'));
}

ParseOutcome parseVmessJson(const QJsonObject &object)
{
    ParseOutcome outcome;
    outcome.ok = true;
    Profile &profile = outcome.profile;
    profile.protocol = Protocol::Vmess;

    const QString server = jsonString(object, QStringLiteral("add")).trimmed();
    if (server.isEmpty()) {
        return failure(codes::kNodeField, QStringLiteral("add"),
                       QStringLiteral("vmess 节点缺少服务器地址"));
    }
    profile.server = server;

    const QString portText = jsonString(object, QStringLiteral("port")).trimmed();
    ParseError portError;
    int port = 0;
    if (!UriParser::detail::parsePortText(portText, &port, &portError)) {
        return failure(portError.code, portError.field, portError.detail);
    }
    profile.port = port;

    const QString rawId = jsonString(object, QStringLiteral("id"));
    QString uuid;
    if (!UriParser::detail::normalizeUuid(rawId, &uuid)) {
        return failure(codes::kNodeField, QStringLiteral("id"),
                       QStringLiteral("vmess 节点缺少合法的 UUID"));
    }
    profile.credentialId = uuid;

    const QString aidText = jsonString(object, QStringLiteral("aid")).trimmed();
    const int aid = aidText.isEmpty() ? 0 : aidText.toInt();
    profile.alterId = 0;
    if (aid > 0) {
        outcome.warnings.append(
            QStringLiteral("[downgraded] Legacy vmess node with alterId>0 was "
                           "generated as AEAD (alterId=0)"));
    }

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
        outcome.warnings.append(QStringLiteral(
            "[fallback] Unknown vmess cipher was treated as auto"));
    }
    profile.encryption = encryption;

    if (jsonHasAllowInsecure(object)) {
        outcome.warnings.append(allowInsecureWarning());
    }

    const QString net = jsonString(object, QStringLiteral("net")).trimmed().toLower();
    bool h2Migrated = false;
    bool transportUnsupported = false;
    QString transportDetail;
    Transport transport = Transport::Tcp;
    const bool transportMapped = UriParser::detail::mapTransport(
        net, &transport, &h2Migrated, &transportUnsupported, &transportDetail);
    profile.transport = transport;
    profile.h2Migrated = h2Migrated;
    if (!transportMapped || transportUnsupported) {
        return failure(codes::kNodeValue, QStringLiteral("transport"),
                       transportDetail.isEmpty()
                           ? QStringLiteral("不支持的传输方式")
                           : transportDetail);
    }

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
        security = Security::Reality;
    } else if (tls == QLatin1String("tls") || tls == QLatin1String("reality")
               || tls == QLatin1String("1") || tls == QLatin1String("true")) {
        security = Security::Tls;
    }
    profile.security = security;

    // —— host / path ——
    bool hostHadExtra = false;
    profile.wsHost = UriParser::detail::firstOfCommaList(
        jsonString(object, QStringLiteral("host")), &hostHadExtra);
    if (hostHadExtra) {
        outcome.warnings.append(QStringLiteral(
            "[fallback] host has multiple values; using the first"));
    }
    QString path = decodePercentIfNeeded(jsonString(object, QStringLiteral("path"))).trimmed();
    if (path.isEmpty()) {
        path = QStringLiteral("/");
    }
    profile.wsPath = path;
    if (transport == Transport::Xhttp) {
        profile.xhttpPath = path;
        profile.xhttpHost = profile.wsHost;

        const QJsonObject xhttpOpts = xhttpOptsOf(object);
        QString mode = jsonString(xhttpOpts, QStringLiteral("mode")).trimmed().toLower();
        if (mode.isEmpty()) {
            mode = jsonString(object, QStringLiteral("mode")).trimmed().toLower();
        }
        static const QStringList kXhttpModes = {
            QStringLiteral("auto"), QStringLiteral("packet-up"),
            QStringLiteral("stream-up"), QStringLiteral("stream-one"),
        };
        if (mode.isEmpty()) {
            mode = QStringLiteral("auto");
        } else if (!kXhttpModes.contains(mode)) {
            outcome.warnings.append(QStringLiteral(
                "[fallback] Unknown xhttp mode \"%1\"; using auto").arg(mode));
            mode = QStringLiteral("auto");
        }
        profile.xhttpMode = mode;

        QJsonValue extraValue = xhttpOpts.value(QStringLiteral("extra"));
        if (extraValue.isUndefined() || extraValue.isNull()) {
            extraValue = object.value(QStringLiteral("extra"));
        }
        if (extraValue.isObject()) {
            profile.xhttpExtra = extraValue.toObject();
        } else if (extraValue.isString()) {
            QJsonObject extra;
            if (jsonObjectFromText(extraValue.toString(), &extra)) {
                profile.xhttpExtra = extra;
            } else {
                outcome.warnings.append(QStringLiteral(
                    "[fallback] xhttp extra is not a valid JSON object and was ignored"));
            }
        } else if (!extraValue.isUndefined() && !extraValue.isNull()) {
            outcome.warnings.append(QStringLiteral(
                "[fallback] xhttp extra is not a JSON object and was ignored"));
        }
    }
    if (transport == Transport::HttpUpgrade) {
        profile.httpupgradePath = path;
        profile.httpupgradeHost = profile.wsHost;
    }
    if (transport == Transport::Grpc) {
        profile.grpcServiceName = jsonString(object, QStringLiteral("path")).trimmed();
        const QString grpcMode =
            jsonString(object, QStringLiteral("mode")).trimmed().toLower();
        profile.grpcMultiMode =
            object.value(QStringLiteral("grpcMultiMode")).toBool(false)
            || grpcMode == QLatin1String("multi")
            || headerType == QLatin1String("multi");
    }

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

    const QString rawName = decodePercentIfNeeded(jsonString(object, QStringLiteral("ps")));
    profile.name = UriParser::detail::finalizeName(
        rawName, QStringLiteral("vmess-%1:%2").arg(profile.server).arg(profile.port));

    QString comboReason;
    if (!UriParser::detail::validateCombination(profile.transport, profile.security, &comboReason)) {
        profile.supported = false;
        profile.unsupportedReason = comboReason;
    }
    return outcome;
}

ParseOutcome parseVmessLegacy(const QString &payload, const QString &queryRaw,
                              const QString &fragmentRaw)
{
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

    profile.alterId = 0;

    ParseError streamError;
    if (!UriParser::detail::applyStreamQuery(withLegacyStreamAliases(queryRaw),
                                             Protocol::Vmess, &profile,
                                             &outcome.warnings, &streamError)) {
        return failure(streamError.code, streamError.field, streamError.detail);
    }

    const QString name = UriParser::detail::finalizeName(
        QUrl::fromPercentEncoding(fragmentRaw.toUtf8()),
        QStringLiteral("vmess-%1:%2").arg(profile.server).arg(profile.port));
    profile.name = name;
    return outcome;
}

ParseOutcome parseVmess(const QString &uri)
{
    const QString text = uri.trimmed();
    const qsizetype schemeEnd = text.indexOf(QStringLiteral("://"));
    if (schemeEnd <= 0) {
        return failure(codes::kSubFormat, {}, QStringLiteral("不是 xxx:// 形式的分享链接"));
    }
    QString rest = text.mid(schemeEnd + 3);

    QString fragmentRaw;
    const qsizetype hashPos = rest.indexOf(QLatin1Char('#'));
    if (hashPos >= 0) {
        fragmentRaw = rest.mid(hashPos + 1);
        rest.truncate(hashPos);
    }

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

    if (rest.contains(QLatin1Char('@'))) {
        return parseVmessLegacy(rest, queryRaw, fragmentRaw);
    }

    QJsonObject object;
    if (!decodeVmessJson(rest, &object)) {
        return failure(codes::kNodeProto, {},
                       QStringLiteral("vmess 链接内容无法识别（不是合法的 base64 或 JSON）"));
    }
    return parseVmessJson(object);
}

} // namespace

XRAYA_REGISTER_SCHEME("vmess", parseVmess);
