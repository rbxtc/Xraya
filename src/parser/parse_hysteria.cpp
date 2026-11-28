//
// parse_hysteria.cpp —— hysteria2:// 与 hy2:// 解析（CONTRACT.md §4.7）
//
// 两种前缀**完全等价**，落库统一 Protocol::Hysteria2。
//
// 三个"恒定"必须照做（这是 hysteria2 与其它协议最大的不同）：
//   · transport 恒 Hysteria（配置里是 network:"hysteria"）——
//     **绝不能套用 §5.4 的通用传输组装**，写 tcp/ws/grpc 全部报
//     "not hysteria transport"；
//   · security 恒 Tls（URI 显式写 none → 强制补正 + warning；
//     真实服务端必为 TLS，none 只是静态校验放过而已）；
//   · 不支持 reality（network 不在 reality 允许集内）。
//
// 还有三个必须"跳过该节点"的：
//   · ?obfs= 非空（Xray 的 hysteria 出站没有 obfs 配置项，透传必然 -test 失败）；
//   · ?type= / ?net= 不是 hysteria 的（内核直接报 not hysteria transport）；
//   · reality 相关（同第一条）。
//
// 忽略但留 warning 的：?pinSHA256=（第一版不生成 pinnedPeerCertSha256）。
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

ParseOutcome parseHysteria(const QString &uri)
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

    if (host.isEmpty()) {
        return failure(codes::kNodeField, QStringLiteral("add"),
                       QStringLiteral("hysteria2 节点缺少服务器地址"));
    }

    // —— ③ 端口：缺省 443（hy2 惯例）——
    // 注意：缺省 443 是"惯例补全"而不是"静默猜测"，因此留一条 info 级提示；
    //       URI 里写了但越界仍然按 VALUE-012 拒绝（不做截断，端口被内核静默截断
    //       是本轮明确的高危问题，见 CONTRACT §5.2.1）。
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

    // —— ④ 凭据：userinfo（auth）优先；没有则看 ?auth= / ?password= ——
    // 空密码**不报错**（有些自建 hy2 服务端确实无认证），但留 warning。
    QString password = QUrl::fromPercentEncoding(userinfo.toUtf8());
    if (hasUserInfo) {
        // hysteria2 的 userinfo 允许写成 "user:pass"，此时只有 ':' 之后是密码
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

    // —— ⑤ allowInsecure 家族：识别 + 丢弃 + 逐字 warning ——
    if (hasAllowInsecureKey(parts.queryRaw)) {
        outcome.warnings.append(kAllowInsecureWarning);
    }

    // —— ⑥ 传输 / 安全：两个恒定值 ——
    profile.transport = Transport::Hysteria; // 硬绑，不参与通用传输映射
    profile.security = Security::Tls;

    // security 显式写 none / reality → 强制补正 + warning。
    // reality 在这里同样是"不支持"，因为 reality 允许的传输不含 hysteria。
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

    // —— ⑦ 传输参数必须与 Hysteria 一致 ——
    // URI 里若出现 type=/net= 且不是 hysteria，内核会报
    // "proxy/hysteria: not hysteria transport" → 跳过该节点。
    for (const QString &key : {QStringLiteral("type"), QStringLiteral("net")}) {
        const QString value = queryValue(parts.queryRaw, key).trimmed().toLower();
        if (value.isEmpty() || value == QLatin1String("hysteria")) {
            continue;
        }
        return failure(codes::kNodeProto, QStringLiteral("transport"),
                       QStringLiteral("hysteria 的传输只能是 hysteria"));
    }

    // —— ⑧ obfs：Xray 的 hysteria 出站无 obfs 配置项 → 跳过 ——
    if (!queryValue(parts.queryRaw, QStringLiteral("obfs")).trimmed().isEmpty()) {
        return failure(codes::kNodeProto, QStringLiteral("transport"),
                       QStringLiteral("hysteria2 obfs 暂不支持"));
    }

    // —— ⑨ sni / peer：空则回落 server（TLS 必须有 SNI）——
    QString sni = queryValue(parts.queryRaw, QStringLiteral("sni")).trimmed();
    if (sni.isEmpty()) {
        sni = queryValue(parts.queryRaw, QStringLiteral("peer")).trimmed();
    }
    if (sni.isEmpty()) {
        sni = profile.server;
    }
    profile.sni = sni;

    // —— ⑩ alpn：hy2 常见 h3；非空才写进 config ——
    profile.alpn = splitCommaList(queryValue(parts.queryRaw, QStringLiteral("alpn")));

    // —— ⑪ pinSHA256：第一版不生成 pinnedPeerCertSha256 → 忽略 + warning ——
    if (!queryValue(parts.queryRaw, QStringLiteral("pinSHA256")).trimmed().isEmpty()) {
        outcome.warnings.append(
            QStringLiteral("[降级] pinSHA256 参数暂不支持，已忽略"));
    }

    // —— ⑫ mport / up / down 等：忽略（端口跳跃与限速在客户端侧无对应字段）——
    if (!queryValue(parts.queryRaw, QStringLiteral("mport")).trimmed().isEmpty()) {
        outcome.warnings.append(QStringLiteral("[注意] 端口跳跃（mport）参数已忽略"));
    }

    // —— ⑬ 名称 ——
    const QString fallback = QStringLiteral("hysteria2-%1:%2").arg(profile.server).arg(profile.port);
    profile.name = finalizeName(QUrl::fromPercentEncoding(parts.fragmentRaw.toUtf8()), fallback);

    return outcome;
}

// 两条注册：hysteria2:// 与 hy2:// 完全等价，指向同一个实现
XRAYA_REGISTER_SCHEME("hysteria2", parseHysteria);
XRAYA_REGISTER_SCHEME("hy2", parseHysteria);

} // namespace UriParser::detail
