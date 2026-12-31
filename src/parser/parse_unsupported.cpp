
#include "Base64.h"
#include "UriParser.h"
#include "parse_internal.h"

namespace UriParser::detail {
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

ParseOutcome parseTuic(const QString &uri)
{
    UriParser::detail::UriParts parts;
    ParseError splitError;
    if (!UriParser::detail::splitUri(uri, &parts, &splitError)) {
        return failure(splitError.code, splitError.field, splitError.detail);
    }

    QString userinfo;
    bool hasUserInfo = false;
    QString host;
    QString portText;
    UriParser::detail::splitHostPort(parts.authorityAndPath, &userinfo, &hasUserInfo, &host,
                                     &portText);

    if (host.isEmpty()) {
        return failure(codes::kNodeField, QStringLiteral("add"),
                       QStringLiteral("该节点缺少服务器地址"));
    }

    ParseOutcome outcome;
    outcome.ok = true;
    Profile &profile = outcome.profile;
    profile.protocol = Protocol::Tuic;
    profile.server = host;

    int port = 443;
    if (!portText.trimmed().isEmpty()) {
        bool ok = false;
        const int parsed = portText.trimmed().toInt(&ok);
        if (ok && parsed >= 1 && parsed <= 65535) {
            port = parsed;
        }
    }
    profile.port = port;

    const QString credential = QUrl::fromPercentEncoding(userinfo.toUtf8());
    const qsizetype colon = credential.indexOf(QLatin1Char(':'));
    if (colon < 0) {
        profile.credentialId = credential;
    } else {
        profile.credentialId = credential.left(colon);
        profile.credentialPw = credential.mid(colon + 1);
    }

    const QString sni = UriParser::detail::queryValue(parts.queryRaw, QStringLiteral("sni"))
                            .trimmed();
    profile.sni = sni.isEmpty() ? profile.server : sni;
    profile.security = Security::Tls;
    profile.transport = Transport::Tcp;

    profile.supported = false;
    profile.unsupportedScheme = QStringLiteral("tuic");
    profile.unsupportedReason = QStringLiteral("不支持的协议（Xray 内核不支持）");

    profile.name = UriParser::detail::finalizeName(
        QUrl::fromPercentEncoding(parts.fragmentRaw.toUtf8()),
        QStringLiteral("tuic-%1:%2").arg(profile.server).arg(profile.port));

    outcome.warnings.append(
        QStringLiteral("[不支持] 该协议无法连接，仅作展示，可删除"));
    return outcome;
}

ParseOutcome parseGenericUnsupported(const QString &uri, const QString &scheme)
{
    UriParser::detail::UriParts parts;
    ParseError splitError;
    if (!UriParser::detail::splitUri(uri, &parts, &splitError)) {
        return failure(splitError.code, splitError.field, splitError.detail);
    }

    ParseOutcome outcome;
    outcome.ok = true;
    Profile &profile = outcome.profile;
    profile.protocol = Protocol::Unsupported;
    profile.unsupportedScheme = scheme;
    profile.unsupportedReason = QStringLiteral("不支持的协议（Xray 内核不支持）");
    profile.supported = false;

    QString authority = parts.authorityAndPath;
    if ((authority.isEmpty() || authority == QLatin1String("-"))
        && !parts.queryRaw.isEmpty()
        && scheme == QLatin1String("ssr")) {
        authority = parts.queryRaw;
    }

    QString userinfo;
    bool hasUserInfo = false;
    QString host;
    QString portText;
    UriParser::detail::splitHostPort(authority, &userinfo, &hasUserInfo, &host, &portText);
    Q_UNUSED(userinfo);
    Q_UNUSED(hasUserInfo);

    if (host.isEmpty()) {
        QByteArray decoded;
        if (Base64::decode(parts.authorityAndPath, &decoded)) {
            const QString content = QString::fromUtf8(decoded);
            const QStringList fields = content.split(QLatin1Char(':'));
            if (fields.size() >= 2) {
                host = fields.at(0).trimmed();
                bool ok = false;
                const int parsed = fields.at(1).trimmed().toInt(&ok);
                if (ok && parsed >= 1 && parsed <= 65535) {
                    profile.port = parsed;
                }
            }
        }
    }

    if (host.isEmpty()) {
        return failure(codes::kNodeField, QStringLiteral("add"),
                       QStringLiteral("该协议的链接无法识别出服务器地址"));
    }

    profile.server = host;
    if (profile.port == 0 && !portText.trimmed().isEmpty()) {
        bool ok = false;
        const int parsed = portText.trimmed().toInt(&ok);
        if (ok && parsed >= 1 && parsed <= 65535) {
            profile.port = parsed;
        }
    }

    profile.name = UriParser::detail::finalizeName(
        QUrl::fromPercentEncoding(parts.fragmentRaw.toUtf8()),
        QStringLiteral("%1-%2:%3").arg(scheme, profile.server).arg(profile.port));

    outcome.warnings.append(
        QStringLiteral("[不支持] 该协议无法连接，仅作展示，可删除"));
    return outcome;
}

ParseOutcome parseProxyLike(const QString &uri, Protocol protocol, const QString &scheme)
{
    UriParser::detail::UriParts parts;
    ParseError splitError;
    if (!UriParser::detail::splitUri(uri, &parts, &splitError)) {
        return failure(splitError.code, splitError.field, splitError.detail);
    }

    QString userinfo;
    bool hasUserInfo = false;
    QString host;
    QString portText;
    UriParser::detail::splitHostPort(parts.authorityAndPath, &userinfo, &hasUserInfo, &host,
                                     &portText);
    if (host.isEmpty()) {
        return failure(codes::kNodeField, QStringLiteral("add"),
                       QStringLiteral("该节点缺少服务器地址"));
    }

    const int defaultPort = (protocol == Protocol::Http) ? 80 : 1080;
    int port = defaultPort;
    if (!portText.trimmed().isEmpty()) {
        ParseError portError;
        if (!UriParser::detail::parsePortText(portText, &port, &portError)) {
            return failure(portError.code, portError.field, portError.detail);
        }
    }

    if (isSelfLoop(host, port))
        return failure(codes::kNodeValue, QStringLiteral("server"),
                       QStringLiteral("Proxy points to its own local listener"));

    ParseOutcome outcome;
    outcome.ok = true;
    Profile &profile = outcome.profile;
    profile.protocol = protocol;
    profile.server = host;
    profile.port = port;

    if (hasUserInfo) {
        // Split on the literal separator before decoding escaped colons in the user name.
        const auto separator = userinfo.indexOf(QLatin1Char(':'));
        if (separator >= 0) {
            profile.credentialId = QUrl::fromPercentEncoding(userinfo.left(separator).toUtf8());
            profile.credentialPw = QUrl::fromPercentEncoding(userinfo.mid(separator + 1).toUtf8());
        } else {
            QString credential = QUrl::fromPercentEncoding(userinfo.toUtf8());
            QByteArray decoded;
            if (Base64::decode(credential, &decoded) && decoded.contains(':'))
                credential = QString::fromUtf8(decoded);
            const auto colon = credential.indexOf(QLatin1Char(':'));
            profile.credentialId = credential.left(colon);
            if (colon >= 0)
                profile.credentialPw = credential.mid(colon + 1);
        }
    }

    ParseError streamError;
    if (!applyStreamQuery(parts.queryRaw, protocol, &profile, &outcome.warnings, &streamError))
        return failure(streamError.code, streamError.field, streamError.detail);

    profile.name = UriParser::detail::finalizeName(
        QUrl::fromPercentEncoding(parts.fragmentRaw.toUtf8()),
        QStringLiteral("%1-%2:%3").arg(scheme, profile.server).arg(profile.port));
    return outcome;
}

ParseOutcome parseSsr(const QString &uri)
{
    return parseGenericUnsupported(uri, QStringLiteral("ssr"));
}
ParseOutcome parseSsh(const QString &uri)
{
    return parseGenericUnsupported(uri, QStringLiteral("ssh"));
}
ParseOutcome parseWireguard(const QString &uri)
{
    return parseGenericUnsupported(uri, QStringLiteral("wireguard"));
}
ParseOutcome parseSocks(const QString &uri)
{
    return parseProxyLike(uri, Protocol::Socks, QStringLiteral("socks"));
}
ParseOutcome parseHttp(const QString &uri)
{
    return parseProxyLike(uri, Protocol::Http, QStringLiteral("http"));
}

} // namespace

XRAYA_REGISTER_SCHEME("tuic", parseTuic);
XRAYA_REGISTER_SCHEME("ssr", parseSsr);
XRAYA_REGISTER_SCHEME("ssh", parseSsh);
XRAYA_REGISTER_SCHEME("wireguard", parseWireguard);
XRAYA_REGISTER_SCHEME("socks", parseSocks);
XRAYA_REGISTER_SCHEME("http", parseHttp);

} // namespace UriParser::detail
