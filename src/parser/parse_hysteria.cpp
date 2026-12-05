
#include "UriParser.h"
#include "parse_internal.h"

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

} // namespace

namespace UriParser::detail {

ParseOutcome parseHysteria(const QString &uri)
{
    UriParts parts;
    ParseError splitError;
    if (!splitUri(uri, &parts, &splitError)) {
        return failure(splitError.code, splitError.field, splitError.detail);
    }

    // —— ② authority ——
    QString userinfo;
    bool hasUserInfo = false;
    QString host;
    QString portText;
    splitHostPort(parts.authorityAndPath, &userinfo, &hasUserInfo, &host, &portText);

    if (host.isEmpty()) {
        return failure(codes::kNodeField, QStringLiteral("add"),
                       QStringLiteral("hysteria2 节点缺少服务器地址"));
    }

    int port = 443;
    if (!portText.trimmed().isEmpty()) {
        ParseError portError;
        if (!parsePortText(portText, &port, &portError)) {
            return failure(portError.code, portError.field, portError.detail);
        }
    }

    if (isSelfLoop(host, port)) {
        return failure(codes::kNodeValue, QStringLiteral("server"),
                       QStringLiteral("该节点指向本机代理端口，会造成流量自环"));
    }

    ParseOutcome outcome;
    outcome.ok = true;
    Profile &profile = outcome.profile;
    profile.protocol = Protocol::Hysteria2;
    profile.server = host;
    profile.port = port;

    QString password = QUrl::fromPercentEncoding(userinfo.toUtf8());
    if (hasUserInfo) {
        const qsizetype colon = password.indexOf(QLatin1Char(':'));
        if (colon >= 0) {
            password = password.mid(colon + 1);
        }
    }
    if (password.isEmpty()) {
        password = queryValue(parts.queryRaw, QStringLiteral("auth"));
    }
    if (password.isEmpty()) {
        password = queryValue(parts.queryRaw, QStringLiteral("password"));
    }
    profile.credentialPw = password;
    if (password.isEmpty()) {
        outcome.warnings.append(QStringLiteral("[注意] 该 hysteria2 节点无认证密码"));
    }

    if (hasAllowInsecureKey(parts.queryRaw)) {
        outcome.warnings.append(kAllowInsecureWarning);
    }

    profile.transport = Transport::Hysteria;
    profile.security = Security::Tls;

    const QString securityValue = queryValue(parts.queryRaw, QStringLiteral("security"))
                                      .trimmed().toLower();
    if (securityValue == QLatin1String("none")) {
        outcome.warnings.append(
            QStringLiteral("[修正] hysteria2 必须走 TLS，已按 tls 生成"));
    } else if (securityValue == QLatin1String("reality")) {
        profile.supported = false;
        profile.unsupportedReason = QStringLiteral("REALITY 不支持该传输方式");
        outcome.warnings.append(
            QStringLiteral("[修正] hysteria2 不支持 REALITY，已按 tls 生成"));
    }

    for (const QString &key : {QStringLiteral("type"), QStringLiteral("net")}) {
        const QString value = queryValue(parts.queryRaw, key).trimmed().toLower();
        if (value.isEmpty() || value == QLatin1String("hysteria")) {
            continue;
        }
        return failure(codes::kNodeProto, QStringLiteral("transport"),
                       QStringLiteral("hysteria 的传输只能是 hysteria"));
    }

    if (!queryValue(parts.queryRaw, QStringLiteral("obfs")).trimmed().isEmpty()) {
        return failure(codes::kNodeProto, QStringLiteral("transport"),
                       QStringLiteral("hysteria2 obfs 暂不支持"));
    }

    QString sni = queryValue(parts.queryRaw, QStringLiteral("sni")).trimmed();
    if (sni.isEmpty()) {
        sni = queryValue(parts.queryRaw, QStringLiteral("peer")).trimmed();
    }
    if (sni.isEmpty()) {
        sni = profile.server;
    }
    profile.sni = sni;

    profile.alpn = splitCommaList(queryValue(parts.queryRaw, QStringLiteral("alpn")));

    if (!queryValue(parts.queryRaw, QStringLiteral("pinSHA256")).trimmed().isEmpty()) {
        outcome.warnings.append(
            QStringLiteral("[降级] pinSHA256 参数暂不支持，已忽略"));
    }

    if (!queryValue(parts.queryRaw, QStringLiteral("mport")).trimmed().isEmpty()) {
        outcome.warnings.append(QStringLiteral("[注意] 端口跳跃（mport）参数已忽略"));
    }

    const QString fallback = QStringLiteral("hysteria2-%1:%2").arg(profile.server).arg(profile.port);
    profile.name = finalizeName(QUrl::fromPercentEncoding(parts.fragmentRaw.toUtf8()), fallback);

    return outcome;
}

XRAYA_REGISTER_SCHEME("hysteria2", parseHysteria);
XRAYA_REGISTER_SCHEME("hy2", parseHysteria);

} // namespace UriParser::detail
