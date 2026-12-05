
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

ParseOutcome parseTrojan(const QString &uri)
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
    Q_UNUSED(hasUserInfo);

    const QString password = QUrl::fromPercentEncoding(userinfo.toUtf8());
    if (password.isEmpty()) {
        return failure(codes::kNodeField, QStringLiteral("password"),
                       QStringLiteral("trojan 节点缺少密码"));
    }

    if (host.isEmpty()) {
        return failure(codes::kNodeField, QStringLiteral("add"),
                       QStringLiteral("trojan 节点缺少服务器地址"));
    }

    int port = 0;
    ParseError portError;
    if (!parsePortText(portText, &port, &portError)) {
        return failure(portError.code, portError.field, portError.detail);
    }

    if (isSelfLoop(host, port)) {
        return failure(codes::kNodeValue, QStringLiteral("server"),
                       QStringLiteral("该节点指向本机代理端口，会造成流量自环"));
    }

    ParseOutcome outcome;
    outcome.ok = true;
    Profile &profile = outcome.profile;
    profile.protocol = Protocol::Trojan;
    profile.server = host;
    profile.port = port;
    profile.credentialPw = password;

    ParseError streamError;
    if (!applyStreamQuery(parts.queryRaw, Protocol::Trojan, &profile, &outcome.warnings,
                          &streamError)) {
        return failure(streamError.code, streamError.field, streamError.detail);
    }

    const QString fallback = QStringLiteral("trojan-%1:%2").arg(profile.server).arg(profile.port);
    profile.name = finalizeName(QUrl::fromPercentEncoding(parts.fragmentRaw.toUtf8()), fallback);

    return outcome;
}

XRAYA_REGISTER_SCHEME("trojan", parseTrojan);

} // namespace UriParser::detail
