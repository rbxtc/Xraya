//
// parse_vless.cpp —— vless:// 解析（CONTRACT.md §4.5）
//
// URI：vless://<uuid>@<host>:<port>?<query>#<name>
//
// vless 特有的三件事：
//   ① ?encryption= 必须是 none（缺省即 none）；非 none → VALUE-012
//   ② ?flow= 只认 xtls-rprx-vision / xtls-rprx-vision-udp443，其它值置空 + warning
//   ③ UUID 必填且必须规范 36 位（**不许自动生成** —— 自动生成等于造一个连不上的节点）
//
// 传输/安全层（type/security/sni/pbk/sid/fp/path/host/alpn/mode/serviceName）
// 与 trojan 完全同构，统一在 parse_internal.h 的 applyStreamQuery() 里实现，
// 本文件只负责协议层那几列（CONTRACT 表格就是按"协议层 / 传输层"分两列的）。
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

bool sameText(const QString &a, const QString &b)
{
    return a.trimmed().compare(b, Qt::CaseInsensitive) == 0;
}

} // namespace

namespace UriParser::detail {

ParseOutcome parseVless(const QString &uri)
{
    // —— ① 通用切分（§4.2 顺序：scheme → fragment → query → authority）——
    UriParts parts;
    ParseError splitError;
    if (!splitUri(uri, &parts, &splitError)) {
        return failure(splitError.code, splitError.field, splitError.detail);
    }

    // —— ② authority：userinfo@host:port ——
    QString userinfo;
    bool hasUserInfo = false;
    QString host;
    QString portText;
    splitHostPort(parts.authorityAndPath, &userinfo, &hasUserInfo, &host, &portText);
    Q_UNUSED(hasUserInfo);

    // 缺 uuid → FIELD-011(field="id")，**不自动生成**
    // （自动生成的节点看着正常、实际连不上，比报错更糟）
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

    // 自环：指向本机 inbound 端口会把流量打回自己（SPEC 自反族）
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

    // —— ③ 协议层：encryption（vless 必填，恒 none）——
    // 注意：profile.encryption 在 vless 这里语义是"协议层加密"，恒 "none"。
    const QString encryption = queryValue(parts.queryRaw, QStringLiteral("encryption"));
    if (!encryption.isEmpty() && !sameText(encryption, QStringLiteral("none"))) {
        return failure(codes::kNodeValue, QStringLiteral("encryption"),
                       QStringLiteral("vless 的 encryption 必须是 none"));
    }
    profile.encryption = QStringLiteral("none");

    // —— ③ 协议层：flow（透传，写进 config 的 users[].flow）——
    const QString flow = queryValue(parts.queryRaw, QStringLiteral("flow")).trimmed();
    if (!flow.isEmpty()) {
        const bool known = sameText(flow, QStringLiteral("xtls-rprx-vision"))
                        || sameText(flow, QStringLiteral("xtls-rprx-vision-udp443"));
        if (known) {
            profile.flow = flow;
        } else {
            // 旧 flow（xtls-rprx-direct 等）Xray 26.x 已不支持，置空 + warning
            profile.flow = QString();
            outcome.warnings.append(QStringLiteral("[降级] 未知 flow 取值已清空"));
        }
    }

    // —— ④ 传输层（与 trojan 共用同一实现）——
    ParseError streamError;
    if (!applyStreamQuery(parts.queryRaw, Protocol::Vless, &profile, &outcome.warnings,
                          &streamError)) {
        return failure(streamError.code, streamError.field, streamError.detail);
    }

    // —— ⑤ 名称 ——
    const QString fallback = QStringLiteral("vless-%1:%2").arg(profile.server).arg(profile.port);
    profile.name = finalizeName(QUrl::fromPercentEncoding(parts.fragmentRaw.toUtf8()), fallback);

    return outcome;
}

// 注册必须在 detail 命名空间**内部**、且函数名用**不带 :: 的裸标识符**：
// 宏用 fn 做 token 拼接（s_reg_##fn##_##scheme），传限定名会拼出非法标识符。
XRAYA_REGISTER_SCHEME("vless", parseVless);

} // namespace UriParser::detail
