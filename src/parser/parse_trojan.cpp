//
// parse_trojan.cpp —— trojan:// 解析（CONTRACT.md §4.5）
//
// URI：trojan://<password>@<host>:<port>?<query>#<name>
//
// 与 vless 的区别只在**协议层**：
//   · 凭据是 password（percent-decode）而非 uuid；
//   · security 缺省是 **tls**（vless 是 none）；
//   · 显式写 security=none → **强制补正为 tls** + "[修正]" warning。
//     理由：trojan 协议本身依赖 TLS 混淆，真跑 none 必然连不上（SPEC 矩阵"强制补正"）。
// 传输层与 vless 完全同构 → 复用 parse_internal.h 的 applyStreamQuery()。
//
// 注意：**trojan + reality 是合法的**（qa 72 格矩阵实测 vmess/vless/trojan/ss
// × reality × tcp 全 exit 0）。不要在这里按旧认知禁掉 reality。
//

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
    // —— ① 通用切分 ——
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

    // 密码必须 percent-decode（机场会把特殊字符编码成 %40 之类）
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

    // —— ③ 传输层（含 trojan 的 security 缺省 tls / 强制补正逻辑）——
    ParseError streamError;
    if (!applyStreamQuery(parts.queryRaw, Protocol::Trojan, &profile, &outcome.warnings,
                          &streamError)) {
        return failure(streamError.code, streamError.field, streamError.detail);
    }

    // —— ④ 名称 ——
    const QString fallback = QStringLiteral("trojan-%1:%2").arg(profile.server).arg(profile.port);
    profile.name = finalizeName(QUrl::fromPercentEncoding(parts.fragmentRaw.toUtf8()), fallback);

    return outcome;
}

XRAYA_REGISTER_SCHEME("trojan", parseTrojan);

} // namespace UriParser::detail
