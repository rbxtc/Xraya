//
// parse_unsupported.cpp —— 内核不支持的协议族（CONTRACT.md §4.8）
//
// 核心口径（用户要求"被识别的节点必须能显示"）：
//   这些链接一律返回 **ok=true**，让条目落库、在列表里看得见、可删除；
//   由 isKernelSupported(profile.protocol) 决定灰显与禁止连接。
//   只有连 server/port 都缺的残行才 ok=false（进 skipped[]）。
//
// 为什么不能"直接丢掉"：节点凭空消失，用户会以为软件漏解析/有 bug，
//   而且删不掉那些垃圾行。能显示 + 灰显 + 可删，才是可用的行为。
//
// 落库的 protocol 取值：
//   tuic       → Protocol::Tuic        （枚举里已有，独立一类）
//   wireguard  → Protocol::Unsupported + unsupportedScheme
//   ssr / ssh  → 同上
//   socks/http → Protocol::Socks / Http（内核支持，P2 才实现生成）
//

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

// ----------------------------------------------------------------------------
// tuic://<uuid>:<password>@host:port?...#name
// 字段缺失也**不报错**（这类行本来就不该被当可连接对象），
// 但 server/port 都缺的残行仍然 ok=false。
// ----------------------------------------------------------------------------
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

    // tuic 的端口在真实订阅里几乎总是有；缺失时按 443 惯例补，不报错
    int port = 443;
    if (!portText.trimmed().isEmpty()) {
        // 越界不在这里拒绝（反正不可连接），只把能解析的填进去
        bool ok = false;
        const int parsed = portText.trimmed().toInt(&ok);
        if (ok && parsed >= 1 && parsed <= 65535) {
            port = parsed;
        }
    }
    profile.port = port;

    // userinfo = uuid:password（两者都可缺）
    const QString credential = QUrl::fromPercentEncoding(userinfo.toUtf8());
    const qsizetype colon = credential.indexOf(QLatin1Char(':'));
    if (colon < 0) {
        profile.credentialId = credential;
    } else {
        profile.credentialId = credential.left(colon);
        profile.credentialPw = credential.mid(colon + 1);
    }

    // 显示所需的元信息：传输/安全能认出多少填多少（只用于展示，不生成配置）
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

// ----------------------------------------------------------------------------
// ssr:// / ssh:// / wireguard:// → Protocol::Unsupported + unsupportedScheme
// 只尽力抽 server/port/name；抽不到就用占位名，但**不能**返回 ok=false 以外
// 更严重的后果 —— 这里统一：有 host 就 ok=true（可显示可删），没 host 就 skipped。
// ----------------------------------------------------------------------------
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

    // ssr 的正文是整段 base64，里面才是 host:port:...；不做完整解析（没必要），
    // 但仍尽量从 base64 里捞出 "host:port" 以便列表显示与地图定位。
    QString authority = parts.authorityAndPath;
    if ((authority.isEmpty() || authority == QLatin1String("-"))
        && !parts.queryRaw.isEmpty()
        && scheme == QLatin1String("ssr")) {
        authority = parts.queryRaw; // ssr 所有参数在 "?remarks=…" 里，host 在 base64 中
    }

    QString userinfo;
    bool hasUserInfo = false;
    QString host;
    QString portText;
    UriParser::detail::splitHostPort(authority, &userinfo, &hasUserInfo, &host, &portText);
    Q_UNUSED(userinfo);
    Q_UNUSED(hasUserInfo);

    // ssr 常见形态：ssr://base64(host:port:protocol:method:obfs:base64pass/?params)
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
        // 连地址都抽不出来 → 这种行没有展示价值，进 skipped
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

// ----------------------------------------------------------------------------
// socks://host:port 与 http://host:port
// 内核支持（P2 才实现出站生成），所以 supported=true。
// 注意：这两个 scheme 出现在订阅里通常是"链式代理"的入口，凭据可有可无。
// ----------------------------------------------------------------------------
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

    ParseOutcome outcome;
    outcome.ok = true;
    Profile &profile = outcome.profile;
    profile.protocol = protocol;
    profile.server = host;
    profile.port = port;
    profile.transport = Transport::Tcp;
    profile.security = Security::None;

    if (hasUserInfo) {
        // socks5 的 userinfo 可能是 base64(user:pass) 也可能是明文
        const QString raw = QUrl::fromPercentEncoding(userinfo.toUtf8());
        QString credential = raw;
        QByteArray decoded;
        if (Base64::decode(raw, &decoded) && QString::fromUtf8(decoded).contains(QLatin1Char(':'))) {
            credential = QString::fromUtf8(decoded);
        }
        const qsizetype colon = credential.indexOf(QLatin1Char(':'));
        if (colon >= 0) {
            profile.credentialId = credential.left(colon);
            profile.credentialPw = credential.mid(colon + 1);
        } else {
            profile.credentialId = credential;
        }
    }
    // socks5 的「账号」在这类 URI 里也常直接当作用户名；两者都存了，
    // 生成出站（P2）时按需取用。

    profile.name = UriParser::detail::finalizeName(
        QUrl::fromPercentEncoding(parts.fragmentRaw.toUtf8()),
        QStringLiteral("%1-%2:%3").arg(scheme, profile.server).arg(profile.port));
    return outcome;
}

// 下面这些函数各自绑定一个 scheme（注册宏要求 fn 是**裸标识符**，不能带 ::）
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

// 每条注册都必须落在 UriParser::detail 命名空间**内部**（SchemeRegistrar 在那里）。
// 上面这些函数在 detail::{anonymous} 里，从 detail 内层作用域可见；
// 注册器是 static（内部链接），因此不会跨 TU 冲突。
XRAYA_REGISTER_SCHEME("tuic", parseTuic);
XRAYA_REGISTER_SCHEME("ssr", parseSsr);
XRAYA_REGISTER_SCHEME("ssh", parseSsh);
XRAYA_REGISTER_SCHEME("wireguard", parseWireguard);
XRAYA_REGISTER_SCHEME("socks", parseSocks);
XRAYA_REGISTER_SCHEME("http", parseHttp);

} // namespace UriParser::detail
