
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

bool sameText(const QString &a, const QString &b)
{
    return a.trimmed().compare(b, Qt::CaseInsensitive) == 0;
}

} // namespace

namespace UriParser::detail {

ParseOutcome parseVless(const QString &uri)
{
    UriParts parts;
    ParseError splitError;
    if (!splitUri(uri, &parts, &splitError)) {
        return failure(splitError.code, splitError.field, splitError.detail);
    }

    QString userinfo;
    bool hasUserInfo = false;
    QString host;
    QString portText;
    splitHostPort(parts.authorityAndPath, &userinfo, &hasUserInfo, &host, &portText);
    Q_UNUSED(hasUserInfo);

    QString uuid;
    if (!normalizeUuid(QUrl::fromPercentEncoding(userinfo.toUtf8()), &uuid)) {
        return failure(codes::kNodeField, QStringLiteral("id"),
                       QStringLiteral("vless 节点缺少合法的 UUID"));
    }

    if (host.isEmpty()) {
        return failure(codes::kNodeField, QStringLiteral("add"),
                       QStringLiteral("vless 节点缺少服务器地址"));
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
    profile.protocol = Protocol::Vless;
    profile.server = host;
    profile.port = port;
    profile.credentialId = uuid;

    const QString encryption = queryValue(parts.queryRaw, QStringLiteral("encryption"));
    if (!encryption.isEmpty() && !sameText(encryption, QStringLiteral("none"))) {
        return failure(codes::kNodeValue, QStringLiteral("encryption"),
                       QStringLiteral("vless 的 encryption 必须是 none"));
    }
    profile.encryption = QStringLiteral("none");

    const QString flow = queryValue(parts.queryRaw, QStringLiteral("flow")).trimmed();
    if (!flow.isEmpty()) {
        const bool known = sameText(flow, QStringLiteral("xtls-rprx-vision"))
                        || sameText(flow, QStringLiteral("xtls-rprx-vision-udp443"));
        if (known) {
            profile.flow = flow;
        } else {
            profile.flow = QString();
            outcome.warnings.append(QStringLiteral("[降级] 未知 flow 取值已清空"));
        }
    }

    ParseError streamError;
    if (!applyStreamQuery(parts.queryRaw, Protocol::Vless, &profile, &outcome.warnings,
                          &streamError)) {
        return failure(streamError.code, streamError.field, streamError.detail);
    }

    const QString fallback = QStringLiteral("vless-%1:%2").arg(profile.server).arg(profile.port);
    profile.name = finalizeName(QUrl::fromPercentEncoding(parts.fragmentRaw.toUtf8()), fallback);

    return outcome;
}

XRAYA_REGISTER_SCHEME("vless", parseVless);

} // namespace UriParser::detail
