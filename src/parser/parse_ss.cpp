//
// parse_ss.cpp —— ss:// 解析（CONTRACT.md §4.6）
//
// 三种写法都要吃（现实里三种都还在流通）：
//   ① SIP002（userinfo 是 base64url(method:password)）
//      ss://<base64url(method:password)>@<host>:<port>[/?plugin=…]#<name>
//   ② legacy（整段是 base64(method:password@host:port)）
//      ss://<base64(method:password@host:port)>#<name>
//   ③ 2022 明文
//      ss://2022-blake3-aes-128-gcm:<b64psk>@<host>:<port>#<name>
//      （走 ① 的"明文再试一次"分支）
//
// 两个 must（改动前务必读）：
//   · **password 不再 percent-decode**：base64 里的 '+' '/' '=' 会被 percent 解码破坏，
//     解出来就是另一个密码，表现为"节点能解析、就是连不上"。
//   · 本文件不能用 detail::splitUri 切 authority：标准 base64 字母表含 '/'，
//     splitUri 会在第一个 '/' 处把 userinfo 拦腰截断。所以这里自己切。
//

#include "Base64.h"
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

// Xray 内核支持的 ss 加密方式白名单（SPEC §分享链接字段映射）。
// 白名单外（rc4-md5、aes-256-cfb 这类老加密）内核直接拒绝，必须在解析层挡掉。
bool isSupportedMethod(const QString &method)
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

bool is2022Method(const QString &method)
{
    return method.trimmed().toLower().startsWith(QLatin1String("2022-"));
}

// 2022 系密码必须是对应长度的 base64（128 位 → 16 字节；256 位 → 32 字节）。
// 注意：这里**不能**用 Base64::decode —— 它要求解出的内容是可读 UTF-8 文本，
// 而 PSK 是随机二进制，必然被判成"不是 base64"。所以只算解码后的字节数。
bool passwordHasExpectedPskLength(const QString &password, int expectedBytes)
{
    QString normalized = password.trimmed();
    normalized.replace(QLatin1Char('-'), QLatin1Char('+'));
    normalized.replace(QLatin1Char('_'), QLatin1Char('/'));
    while (normalized.endsWith(QLatin1Char('='))) {
        normalized.chop(1);
    }
    const int remainder = static_cast<int>(normalized.size() % 4);
    if (remainder == 1) {
        return false;
    }
    normalized.append(QStringLiteral("=").repeated(remainder == 0 ? 0 : (4 - remainder)));
    const QByteArray decoded = QByteArray::fromBase64(normalized.toLatin1(),
                                                     QByteArray::Base64Encoding);
    return decoded.size() == expectedBytes;
}

// 从 authority 段里剥掉可能的路径后缀（SIP002 允许 "<host>:<port>/?plugin=…"）
QString stripPathSuffix(const QString &hostPort)
{
    const qsizetype slash = hostPort.indexOf(QLatin1Char('/'));
    if (slash < 0) {
        return hostPort;
    }
    return hostPort.left(slash);
}

} // namespace

namespace UriParser::detail {

ParseOutcome parseSs(const QString &uri)
{
    const QString text = uri.trimmed();
    const qsizetype schemeEnd = text.indexOf(QStringLiteral("://"));
    if (schemeEnd <= 0) {
        return failure(codes::kSubFormat, {}, QStringLiteral("不是 xxx:// 形式的分享链接"));
    }
    QString rest = text.mid(schemeEnd + 3);

    // ① fragment（第一个 '#' 之后）
    QString fragmentRaw;
    const qsizetype hashPos = rest.indexOf(QLatin1Char('#'));
    if (hashPos >= 0) {
        fragmentRaw = rest.mid(hashPos + 1);
        rest.truncate(hashPos);
    }

    // ② query（第一个 '?' 之后）。legacy 形态的 base64 里没有 '?'，安全。
    QString queryRaw;
    const qsizetype questionPos = rest.indexOf(QLatin1Char('?'));
    if (questionPos >= 0) {
        queryRaw = rest.mid(questionPos + 1);
        rest.truncate(questionPos);
    }

    rest = rest.trimmed();
    while (rest.endsWith(QLatin1Char('/'))) {
        rest.chop(1);
    }
    if (rest.isEmpty()) {
        return failure(codes::kNodeProto, {}, QStringLiteral("ss 链接内容为空"));
    }

    // —— 插件：Xray 侧需要额外插件，第一版不支持 → 跳过 ——
    if (queryHas(queryRaw, QStringLiteral("plugin"))) {
        return failure(codes::kNodeProto, QStringLiteral("transport"),
                       QStringLiteral("shadowsocks 插件（obfs/v2ray-plugin）暂不支持"));
    }

    QString method;
    QString password;
    QString host;
    QString portText;

    if (rest.contains(QLatin1Char('@'))) {
        // ③ SIP002 / 2022 明文：userinfo@host:port
        //    用**最后一个** '@'：密码里允许出现 '@'（未编码的旧客户端确实这么干）
        const qsizetype atPos = rest.lastIndexOf(QLatin1Char('@'));
        const QString userinfo = rest.left(atPos);
        const QString hostPort = stripPathSuffix(rest.mid(atPos + 1));

        QString credential;
        QByteArray decoded;
        // 先按 base64url 解；解不出或解出不含 ':' → 按明文 method:password 再试一次
        if (Base64::decode(userinfo, &decoded)
            && QString::fromUtf8(decoded).contains(QLatin1Char(':'))) {
            credential = QString::fromUtf8(decoded);
        } else {
            credential = userinfo;
        }

        const qsizetype colon = credential.indexOf(QLatin1Char(':'));
        if (colon <= 0) {
            return failure(codes::kNodeField, QStringLiteral("method"),
                           QStringLiteral("ss 节点的加密方式与密码无法识别"));
        }
        method = credential.left(colon).trimmed().toLower();
        // password **原样保留**，不做 percent-decode（见文件头说明）
        password = credential.mid(colon + 1);

        splitHostPort(hostPort, nullptr, nullptr, &host, &portText);
    } else {
        // ④ legacy：整段 base64(method:password@host:port)
        QByteArray decoded;
        if (!Base64::decode(rest, &decoded)) {
            return failure(codes::kNodeProto, {},
                           QStringLiteral("ss 链接内容无法识别（不是合法的 base64）"));
        }
        const QString content = QString::fromUtf8(decoded).trimmed();
        const qsizetype atPos = content.lastIndexOf(QLatin1Char('@'));
        if (atPos < 0) {
            return failure(codes::kNodeProto, {},
                           QStringLiteral("ss 链接内容无法识别（缺少服务器地址）"));
        }
        const QString credential = content.left(atPos);
        const QString hostPort = content.mid(atPos + 1);

        const qsizetype colon = credential.indexOf(QLatin1Char(':'));
        if (colon <= 0) {
            return failure(codes::kNodeField, QStringLiteral("method"),
                           QStringLiteral("ss 节点的加密方式与密码无法识别"));
        }
        method = credential.left(colon).trimmed().toLower();
        password = credential.mid(colon + 1);

        splitHostPort(hostPort, nullptr, nullptr, &host, &portText);
    }

    // —— method 白名单 ——
    if (!isSupportedMethod(method)) {
        return failure(codes::kNodeValue, QStringLiteral("method"),
                       QStringLiteral("该加密方式不被内核支持"));
    }
    if (password.isEmpty()) {
        return failure(codes::kNodeField, QStringLiteral("password"),
                       QStringLiteral("ss 节点缺少密码"));
    }
    // —— 2022 系额外校验：PSK 长度必须与加密方式匹配 ——
    if (is2022Method(method)) {
        const int expected = method.contains(QLatin1String("256")) ? 32 : 16;
        if (!passwordHasExpectedPskLength(password, expected)) {
            return failure(codes::kNodeValue, QStringLiteral("password"),
                           QStringLiteral("2022 系加密的预共享密钥长度不正确"));
        }
    }

    if (host.isEmpty()) {
        return failure(codes::kNodeField, QStringLiteral("add"),
                       QStringLiteral("ss 节点缺少服务器地址"));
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
    profile.protocol = Protocol::Shadowsocks;
    profile.server = host;
    profile.port = port;
    profile.ssMethod = method;
    profile.credentialPw = password;

    // —— 传输/安全层 ——
    // §4.6 原文写"transport=Tcp、security=None 恒定"，但 §4.5-C 的 lead 修正说
    // "shadowsocks + 任何 type≠tcp 按通用传输规则处理"（实测 ss+ws+tls 全部 exit 0）。
    // 两者只在"链接里显式带 type/security"时才有差异：缺省仍是 Tcp/None，
    // 显式带参数则按通用规则处理 —— 这样老样本与实测矩阵都不违背。
    ParseError streamError;
    if (!applyStreamQuery(queryRaw, Protocol::Shadowsocks, &profile, &outcome.warnings,
                          &streamError)) {
        return failure(streamError.code, streamError.field, streamError.detail);
    }

    const QString fallback = QStringLiteral("ss-%1:%2").arg(profile.server).arg(profile.port);
    profile.name = finalizeName(QUrl::fromPercentEncoding(fragmentRaw.toUtf8()), fallback);

    return outcome;
}

XRAYA_REGISTER_SCHEME("ss", parseSs);

} // namespace UriParser::detail
