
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

namespace detail {

namespace {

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
    registry().insert_or_assign(scheme.toLower(), fn);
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

QString finalizeName(const QString &rawName, const QString &fallback)
{
    QString name = rawName.trimmed();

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

    const qsizetype hashPos = rest.indexOf(QLatin1Char('#'));
    if (hashPos >= 0) {
        out->hasFragment = true;
        out->fragmentRaw = rest.mid(hashPos + 1);
        rest.truncate(hashPos);
    }

    const qsizetype questionPos = rest.indexOf(QLatin1Char('?'));
    if (questionPos >= 0) {
        out->hasQuery = true;
        out->queryRaw = rest.mid(questionPos + 1);
        rest.truncate(questionPos);
    }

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

    QString port;
    QString hostPart;
    if (body.startsWith(QLatin1Char('['))) {
        const qsizetype closeBracket = body.indexOf(QLatin1Char(']'));
        if (closeBracket > 0) {
            hostPart = body.left(closeBracket + 1);
            const qsizetype colon = body.indexOf(QLatin1Char(':'), closeBracket);
            if (colon >= 0) {
                port = body.mid(colon + 1);
            }
        } else {
            hostPart = body;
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

namespace {

QStringList queryEntriesRaw(const QString &queryRaw)
{
    return queryRaw.split(QLatin1Char('&'), Qt::SkipEmptyParts);
}

QString percentDecode(const QString &value)
{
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
    if (t == QLatin1String("h2") || t == QLatin1String("http")) {
        if (out != nullptr) {
            *out = Transport::Xhttp;
        }
        if (h2Migrated != nullptr) {
            *h2Migrated = true;
        }
        return true;
    }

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

bool applyStreamQuery(const QString &queryRaw, Protocol protocol, Profile *profile,
                      QStringList *warnings, ParseError *err)
{
    if (profile == nullptr) {
        return false;
    }

    if (hasAllowInsecureKey(queryRaw) && warnings != nullptr) {
        warnings->append(kAllowInsecureWarning);
    }

    const QString typeValue = queryValue(queryRaw, QStringLiteral("type"));
    bool h2Migrated = false;
    bool transportUnsupported = false;
    QString transportDetail;
    Transport transport = Transport::Tcp;
    const bool transportMapped =
        mapTransport(typeValue, &transport, &h2Migrated, &transportUnsupported, &transportDetail);
    profile->transport = transport;
    profile->h2Migrated = h2Migrated;
    if (!transportMapped || transportUnsupported) {
        if (err != nullptr) {
            *err = ParseError{codes::kNodeValue, QStringLiteral("transport"),
                              transportDetail.isEmpty()
                                  ? QStringLiteral("不支持的传输方式")
                                  : transportDetail};
        }
        return false;
    }

    const QString securityValue = queryValue(queryRaw, QStringLiteral("security")).trimmed().toLower();
    const bool isTrojan = (protocol == Protocol::Trojan);
    Security security = isTrojan ? Security::Tls : Security::None;
    if (!securityValue.isEmpty()) {
        if (securityValue == QLatin1String("tls")) {
            security = Security::Tls;
        } else if (securityValue == QLatin1String("reality")) {
            security = Security::Reality;
        } else if (securityValue == QLatin1String("none")) {
            if (isTrojan) {
                security = Security::Tls;
                if (warnings != nullptr) {
                    warnings->append(QStringLiteral("[修正] trojan 必须走 TLS，已按 tls 生成"));
                }
            } else {
                security = Security::None;
            }
        } else {
            if (warnings != nullptr) {
                warnings->append(QStringLiteral("[降级] 未知 security 取值已按 %1 处理")
                                     .arg(securityName(security)));
            }
        }
    }
    profile->security = security;

    const QString headerType = queryValue(queryRaw, QStringLiteral("headerType")).trimmed().toLower();
    if (headerType == QLatin1String("http")) {
        if (err != nullptr) {
            *err = ParseError{codes::kNodeProto, QStringLiteral("transport"),
                              QStringLiteral("tcp 伪装头 http 暂不支持")};
        }
        return false;
    }

    bool hostHadExtra = false;
    const QString hostValue = firstOfCommaList(queryValue(queryRaw, QStringLiteral("host")),
                                              &hostHadExtra);
    if (hostHadExtra && warnings != nullptr) {
        warnings->append(QStringLiteral("[降级] host 有多个取值，已取第一个"));
    }
    QString pathValue = queryValue(queryRaw, QStringLiteral("path")).trimmed();
    if (pathValue.isEmpty()) {
        pathValue = QStringLiteral("/");
    }

    profile->wsHost = hostValue;
    profile->wsPath = pathValue;
    if (transport == Transport::Xhttp) {
        profile->xhttpHost = hostValue;
        profile->xhttpPath = pathValue;
        QString mode = queryValue(queryRaw, QStringLiteral("mode")).trimmed().toLower();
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
        profile->grpcServiceName = queryValue(queryRaw, QStringLiteral("serviceName")).trimmed();
        const QString grpcMode = queryValue(queryRaw, QStringLiteral("mode")).trimmed().toLower();
        profile->grpcMultiMode = (grpcMode == QLatin1String("multi"));
    }

    QString sni = queryValue(queryRaw, QStringLiteral("sni")).trimmed();
    if (sni.isEmpty()) {
        sni = hostValue.trimmed();
    }
    if (sni.isEmpty()) {
        sni = profile->server;
    }
    profile->sni = sni;

    // —— alpn ——
    profile->alpn = splitCommaList(queryValue(queryRaw, QStringLiteral("alpn")));

    profile->fingerprint = normalizeFingerprint(queryValue(queryRaw, QStringLiteral("fp")), warnings);
    if (profile->fingerprint.isEmpty() && security == Security::Reality) {
        profile->fingerprint = QStringLiteral("chrome");
    }

    if (security != Security::None) {
        const EchSetting ech = parseEch(queryRaw, warnings);
        if (ech.supported) {
            profile->echConfigList = ech.configList;
        }
    }

    if (security == Security::Reality) {
        const QString pbk = queryValue(queryRaw, QStringLiteral("pbk")).trimmed();
        if (pbk.isEmpty()) {
            if (err != nullptr) {
                *err = ParseError{codes::kNodeField, QStringLiteral("pbk"),
                                  QStringLiteral("REALITY 节点缺少公钥")};
            }
            return false;
        }
        profile->publicKey = pbk;

        const QString sid = queryValue(queryRaw, QStringLiteral("sid")).trimmed();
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
                if (err != nullptr) {
                    *err = ParseError{codes::kNodeValue, QStringLiteral("sid"),
                                      QStringLiteral("REALITY shortId 必须是偶数长度的十六进制串")};
                }
                return false;
            }
            profile->shortId = sid.toLower();
        }

        QString spx = queryValue(queryRaw, QStringLiteral("spx")).trimmed();
        if (spx.isEmpty()) {
            spx = QStringLiteral("/");
        }
        profile->spiderX = spx;
    }

    QString comboReason;
    if (!validateCombination(profile->transport, profile->security, &comboReason)) {
        profile->supported = false;
        profile->unsupportedReason = comboReason;
    }

    return true;
}

namespace {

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

bool parseMetaLine(const QString &line, SubscriptionMeta *meta)
{
    if (meta == nullptr) {
        return true;
    }

    QString body = line.trimmed();
    if (body.startsWith(QStringLiteral("//"))) {
        body = body.mid(2);
    } else if (body.startsWith(QLatin1Char('#'))) {
        body = body.mid(1);
    }
    body = body.trimmed();

    const qsizetype colon = body.indexOf(QLatin1Char(':'));
    if (colon < 0) {
        return true;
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
        return true;
    }

    return true;
}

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

bool isSupportedScheme(const QString &scheme)
{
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
        return QString();
    }
    return QStringLiteral("未知协议（无法识别该分享链接）");
}

ParseOutcome parse(const QString &uri)
{
    ParseOutcome outcome;

    detail::UriParts parts;
    ParseError err;
    if (!detail::splitUri(uri, &parts, &err)) {
        outcome.ok = false;
        outcome.error = err;
        return outcome;
    }

    const auto fn = detail::lookup(parts.scheme);
    if (fn == nullptr) {
        outcome.ok = false;
        outcome.error = ParseError{
            codes::kNodeProto, {},
            QStringLiteral("无法识别的协议（%1）").arg(parts.scheme.toUpper())};
        return outcome;
    }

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

    if (YamlLite::looksLikeClashYaml(text)) {
        ClashSubset::Result parsed = ClashSubset::parse(text);
        if (parsed.ok) {
            result.nodes = parsed.nodes;
            result.skipped = parsed.skipped;
            result.meta = detail::scanMetaLines(text);
            if (result.meta.title.isEmpty() && !parsed.title.isEmpty()) {
                result.meta.title = parsed.title;
            }
            result.sourceFormat = ParsedSubscription::SourceFormat::ClashYaml;
            return result;
        }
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

    const SubscriptionDecoder::Decoded decoded = SubscriptionDecoder::decode(text);
    if (!decoded.ok) {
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

        const QString line = lines.at(i).trimmed();
        if (line.isEmpty()) {
            continue;
        }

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
