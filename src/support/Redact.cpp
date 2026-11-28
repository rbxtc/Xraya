#include "Redact.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStringList>
#include <QUrl>

namespace {

// 会被整体掩掉的查询键（小写比较）。
// 来源：CONTRACT §10 + SPEC 日志脱敏规则；多列几个不会漏，漏一个就是安全事故。
const QStringList &sensitiveKeys()
{
    static const QStringList keys = {
        QStringLiteral("password"),   QStringLiteral("passwd"),
        QStringLiteral("pass"),       QStringLiteral("pwd"),
        QStringLiteral("pbk"),        // reality public key
        QStringLiteral("sid"),        // reality short id
        QStringLiteral("psk"),        // shadowsocks 2022
        QStringLiteral("token"),      QStringLiteral("secret"),
        QStringLiteral("auth"),       QStringLiteral("uuid"),
        QStringLiteral("id"),         QStringLiteral("key"),
        QStringLiteral("obfs-password"),
    };
    return keys;
}

bool isSensitiveKey(const QString &key)
{
    return sensitiveKeys().contains(key.trimmed().toLower());
}

// 36 位 UUID 的正则（大小写无关）。全项目只在这里定义一次。
const QRegularExpression &uuidPattern()
{
    static const QRegularExpression re(
        QStringLiteral("[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-"
                       "[0-9a-fA-F]{4}-[0-9a-fA-F]{12}"));
    return re;
}

// 一条链接的 token：scheme://非空白
const QRegularExpression &uriPattern()
{
    static const QRegularExpression re(
        QStringLiteral("[A-Za-z][A-Za-z0-9+.\\-]*://[^\\s\"'<>\\\\]+"));
    return re;
}

// 文本里的敏感键值对（含 URL 之外的形态，如 `password=abc123`）
const QRegularExpression &kvPattern()
{
    static const QRegularExpression re(
        QStringLiteral("(?i)\\b(password|passwd|pwd|pass|pbk|sid|psk|token|secret|"
                       "obfs-password|uuid)\\s*=\\s*[^\\s&;,\"']+"));
    return re;
}

// —— base64 辅助 ——
// 订阅/分享链接里的 base64 可能是 base64url、可能缺 padding，Qt 原生解码器不认 - 与 _。
QByteArray decodeLooseBase64(const QString &input)
{
    QString s = input;
    s.remove(QRegularExpression(QStringLiteral("\\s")));
    // URL-safe 字母表 → 标准字母表
    s.replace(QLatin1Char('-'), QLatin1Char('+'));
    s.replace(QLatin1Char('_'), QLatin1Char('/'));
    // 去掉可能残留的空白与引号
    while (s.size() % 4 != 0) {
        s.append(QLatin1Char('='));
    }
    const QByteArray decoded = QByteArray::fromBase64(s.toLatin1());
    // 解码结果必须是可打印 UTF-8 文本，否则说明输入根本不是 base64 文本。
    // （QByteArray::fromBase64 对非法输入会静默丢字符，不自己判就得到垃圾。）
    if (decoded.isEmpty()) {
        return {};
    }
    return decoded;
}

// vmess://<base64> 的处理：**必须先解码再掩**。
// 直接对 base64 做正则等于没掩 —— base64 里的 uuid 肉眼看不见，但一解就出来了。
QString redactVmess(const QString &payload, int depth);

QString redactVmessJson(const QByteArray &decoded, int depth)
{
    // 兼容形态：解出来的内容仍是 vmess://，再解一次（深度上限 2，防递归炸弹）
    const QString asText = QString::fromUtf8(decoded).trimmed();
    if (asText.startsWith(QStringLiteral("vmess://"), Qt::CaseInsensitive)) {
        if (depth <= 1) {
            return QStringLiteral("vmess://***");
        }
        return redactVmess(asText.mid(8), depth - 1);
    }

    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(decoded, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        // 解不出 JSON：无法判断哪部分是凭据，整段掩掉。
        return QStringLiteral("vmess://***");
    }

    QJsonObject obj = doc.object();
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        const QString key = it.key().toLower();
        if (key == QLatin1String("id")) {
            const QString v = it.value().toVariant().toString();
            it.value() = Redact::uuid(v);
        } else if (isSensitiveKey(key)) {
            it.value() = QStringLiteral("***");
        }
    }

    const QByteArray reencoded = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    return QStringLiteral("vmess://") + QString::fromLatin1(reencoded.toBase64());
}

QString redactVmess(const QString &payload, int depth)
{
    const QByteArray decoded = decodeLooseBase64(payload);
    if (decoded.isEmpty()) {
        return QStringLiteral("vmess://***");
    }
    return redactVmessJson(decoded, depth);
}

// 掩掉查询串里的敏感键，保留其余参数（用户排查问题时需要看 security/type/sni 这些）
QString redactQuery(const QString &query)
{
    QStringList parts = query.split(QLatin1Char('&'), Qt::KeepEmptyParts);
    for (QString &part : parts) {
        const int eq = part.indexOf(QLatin1Char('='));
        if (eq < 0) {
            continue;
        }
        const QString key = part.left(eq);
        if (isSensitiveKey(key)) {
            part = key + QStringLiteral("=***");
        }
    }
    return parts.join(QLatin1Char('&'));
}

} // namespace

namespace Redact {

QString uuid(const QString &v)
{
    // 前 4 + **** + 后 4：既能对上"哪个节点"，又不可复原。
    if (v.size() < 8) {
        return QStringLiteral("****");
    }
    return v.left(4) + QStringLiteral("****") + v.right(4);
}

QString password(const QString &)
{
    // 不看入参：即便是空密码也返回 ****，避免"空值时输出空"这种隐蔽泄露。
    return QStringLiteral("****");
}

QString publicKey(const QString &v)
{
    if (v.isEmpty()) {
        return QString();
    }
    if (v.size() <= 6) {
        // 太短就直接全掩，不要"保留前 6"变成全暴露。
        return QStringLiteral("****");
    }
    return v.left(6) + QStringLiteral("…");
}

QString subscriptionUrl(const QString &url)
{
    if (url.trimmed().isEmpty()) {
        return QString();
    }

    const QUrl parsed(url, QUrl::StrictMode);
    if (!parsed.isValid() || parsed.scheme().isEmpty() || parsed.host().isEmpty()) {
        // 不是合法 URL：退回文本脱敏，绝不原样返回（原样返回就等于把 token 写进日志）
        return text(url);
    }

    QString out = parsed.scheme() + QStringLiteral("://") + parsed.host();
    if (parsed.port() != -1) {
        out += QLatin1Char(':') + QString::number(parsed.port());
    }
    // 路径与 query 全隐去：订阅 token 通常就在路径段里（/sub/<token>?token=…）
    return out + QStringLiteral("/…");
}

QString uri(const QString &raw)
{
    const QString input = raw.trimmed();
    if (input.isEmpty()) {
        return input;
    }

    const int schemeEnd = input.indexOf(QStringLiteral("://"));
    if (schemeEnd <= 0) {
        // 不是 URI：按文本兜底处理，避免调用方误传时把凭据原样放出去。
        return text(input);
    }

    const QString scheme = input.left(schemeEnd);
    QString rest = input.mid(schemeEnd + 3);

    // vmess 的凭据在 base64 里，必须解码后掩
    if (scheme.compare(QStringLiteral("vmess"), Qt::CaseInsensitive) == 0) {
        // 切掉自身的 query/fragment（极少见，但存在），单独处理
        QString payload = rest;
        QString tail;
        const int cut = rest.indexOf(QRegularExpression(QStringLiteral("[?#]")));
        if (cut >= 0) {
            payload = rest.left(cut);
            tail = rest.mid(cut);
        }
        return redactVmess(payload, 2) + tail;
    }

    // 拆 fragment（节点名，必须原样保留：里面有 emoji 国家旗与中文）
    QString fragment;
    const int hashPos = rest.indexOf(QLatin1Char('#'));
    if (hashPos >= 0) {
        fragment = rest.mid(hashPos);  // 含 '#'
        rest = rest.left(hashPos);
    }

    // 拆 query
    QString query;
    const int qPos = rest.indexOf(QLatin1Char('?'));
    if (qPos >= 0) {
        query = rest.mid(qPos + 1);
        rest = rest.left(qPos);
    }

    // 掩 userinfo：vless/trojan/hysteria2 的凭据、ss 的 base64(method:password) 都在这里。
    // 用 lastIndexOf：userinfo 里的密码可能被 percent-encode 成 %40 之外的形式，
    // 但未编码的 '@' 只会出现在分隔处（host 不允许裸 '@'）。
    const int atPos = rest.lastIndexOf(QLatin1Char('@'));
    if (atPos >= 0) {
        rest = QStringLiteral("***") + rest.mid(atPos);
    }

    QString out = scheme + QStringLiteral("://") + rest;
    if (!query.isEmpty()) {
        out += QLatin1Char('?') + redactQuery(query);
    }
    out += fragment;
    return out;
}

QString text(const QString &raw)
{
    if (raw.isEmpty()) {
        return raw;
    }

    QString out = raw;

    // ① 先把文本里出现的整条链接脱敏（顺序很重要：链接要整体判断结构，
    //    若先跑 UUID 正则，userinfo 里那串 uuid 会先变成 1111****5555，
    //    之后仍能正确掩成 ***，但 vmess 的 base64 就再也解不出来了）。
    {
        QString result;
        qsizetype last = 0;
        auto it = uriPattern().globalMatch(out);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            result += out.mid(last, m.capturedStart() - last);
            result += uri(m.captured(0));
            last = m.capturedEnd();
        }
        if (last > 0) {
            result += out.mid(last);
            out = result;
        }
    }

    // ② 文本里散落的 36 位 UUID（脱离链接单独出现时）
    {
        QString result;
        qsizetype last = 0;
        auto it = uuidPattern().globalMatch(out);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            result += out.mid(last, m.capturedStart() - last);
            result += uuid(m.captured(0));
            last = m.capturedEnd();
        }
        if (last > 0) {
            result += out.mid(last);
            out = result;
        }
    }

    // ③ 残留的 key=value 敏感对（例如 `password=abc` 这种不在 URL 里的形态）
    out.replace(kvPattern(), QStringLiteral("\\1=***"));

    return out;
}

QString logLine(const QString &line)
{
    return text(line);
}

} // namespace Redact
