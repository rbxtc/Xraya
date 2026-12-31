
#include "Base64.h"
#include "UriParser.h"
#include "parse_internal.h"

#include <QUrl>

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

bool isSupportedMethod(const QString &method)
{
    return UriParser::detail::isSupportedSsMethod(method);
}

bool is2022Method(const QString &method)
{
    return method.trimmed().toLower().startsWith(QLatin1String("2022-"));
}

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

bool decodeBase64PercentTolerant(const QString &raw, QByteArray *decoded)
{
    if (Base64::decode(raw, decoded)) {
        return true;
    }
    if (!raw.contains(QLatin1Char('%'))) {
        return false;
    }
    const QString decodedPercent = QUrl::fromPercentEncoding(raw.toUtf8());
    return decodedPercent != raw && Base64::decode(decodedPercent, decoded);
}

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

    QString fragmentRaw;
    const qsizetype hashPos = rest.indexOf(QLatin1Char('#'));
    if (hashPos >= 0) {
        fragmentRaw = rest.mid(hashPos + 1);
        rest.truncate(hashPos);
    }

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

    if (queryHas(queryRaw, QStringLiteral("plugin"))) {
        return failure(codes::kNodeProto, QStringLiteral("transport"),
                       QStringLiteral("shadowsocks 插件（obfs/v2ray-plugin）暂不支持"));
    }

    QString method;
    QString password;
    QString host;
    QString portText;

    if (rest.contains(QLatin1Char('@'))) {
        const qsizetype atPos = rest.lastIndexOf(QLatin1Char('@'));
        const QString userinfo = rest.left(atPos);
        const QString hostPort = stripPathSuffix(rest.mid(atPos + 1));

        QString credential;
        QByteArray decoded;
        if (decodeBase64PercentTolerant(userinfo, &decoded)
            && QString::fromUtf8(decoded).contains(QLatin1Char(':'))) {
            credential = QString::fromUtf8(decoded);
        } else {
            QString plain = userinfo;
            if (!plain.contains(QLatin1Char(':')) && plain.contains(QLatin1Char('%'))) {
                plain = QUrl::fromPercentEncoding(plain.toUtf8());
            }
            credential = plain.contains(QLatin1Char(':')) ? plain : userinfo;
        }

        const qsizetype colon = credential.indexOf(QLatin1Char(':'));
        if (colon <= 0) {
            return failure(codes::kNodeField, QStringLiteral("method"),
                           QStringLiteral("ss 节点的加密方式与密码无法识别"));
        }
        method = credential.left(colon).trimmed().toLower();
        password = credential.mid(colon + 1);

        splitHostPort(hostPort, nullptr, nullptr, &host, &portText);
    } else {
        QByteArray decoded;
        if (!decodeBase64PercentTolerant(rest, &decoded)) {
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

    if (!isSupportedMethod(method)) {
        return failure(codes::kNodeValue, QStringLiteral("method"),
                       QStringLiteral("该加密方式不被内核支持"));
    }
    if (password.isEmpty()) {
        return failure(codes::kNodeField, QStringLiteral("password"),
                       QStringLiteral("ss 节点缺少密码"));
    }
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
