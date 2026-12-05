#include "Redact.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStringList>
#include <QUrl>

namespace {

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

const QRegularExpression &uuidPattern()
{
    static const QRegularExpression re(
        QStringLiteral("[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-"
                       "[0-9a-fA-F]{4}-[0-9a-fA-F]{12}"));
    return re;
}

const QRegularExpression &uriPattern()
{
    static const QRegularExpression re(
        QStringLiteral("[A-Za-z][A-Za-z0-9+.\\-]*://[^\\s\"'<>\\\\]+"));
    return re;
}

const QRegularExpression &kvPattern()
{
    static const QRegularExpression re(
        QStringLiteral("(?i)\\b(password|passwd|pwd|pass|pbk|sid|psk|token|secret|"
                       "obfs-password|uuid)\\s*=\\s*[^\\s&;,\"']+"));
    return re;
}

QByteArray decodeLooseBase64(const QString &input)
{
    QString s = input;
    s.remove(QRegularExpression(QStringLiteral("\\s")));
    s.replace(QLatin1Char('-'), QLatin1Char('+'));
    s.replace(QLatin1Char('_'), QLatin1Char('/'));
    while (s.size() % 4 != 0) {
        s.append(QLatin1Char('='));
    }
    const QByteArray decoded = QByteArray::fromBase64(s.toLatin1());
    if (decoded.isEmpty()) {
        return {};
    }
    return decoded;
}

QString redactVmess(const QString &payload, int depth);

QString redactVmessJson(const QByteArray &decoded, int depth)
{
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
    if (v.size() < 8) {
        return QStringLiteral("****");
    }
    return v.left(4) + QStringLiteral("****") + v.right(4);
}

QString password(const QString &)
{
    return QStringLiteral("****");
}

QString publicKey(const QString &v)
{
    if (v.isEmpty()) {
        return QString();
    }
    if (v.size() <= 6) {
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
        return text(url);
    }

    QString out = parsed.scheme() + QStringLiteral("://") + parsed.host();
    if (parsed.port() != -1) {
        out += QLatin1Char(':') + QString::number(parsed.port());
    }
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
        return text(input);
    }

    const QString scheme = input.left(schemeEnd);
    QString rest = input.mid(schemeEnd + 3);

    if (scheme.compare(QStringLiteral("vmess"), Qt::CaseInsensitive) == 0) {
        QString payload = rest;
        QString tail;
        const int cut = rest.indexOf(QRegularExpression(QStringLiteral("[?#]")));
        if (cut >= 0) {
            payload = rest.left(cut);
            tail = rest.mid(cut);
        }
        return redactVmess(payload, 2) + tail;
    }

    QString fragment;
    const int hashPos = rest.indexOf(QLatin1Char('#'));
    if (hashPos >= 0) {
        fragment = rest.mid(hashPos);
        rest = rest.left(hashPos);
    }

    QString query;
    const int qPos = rest.indexOf(QLatin1Char('?'));
    if (qPos >= 0) {
        query = rest.mid(qPos + 1);
        rest = rest.left(qPos);
    }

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

    out.replace(kvPattern(), QStringLiteral("\\1=***"));

    return out;
}

QString logLine(const QString &line)
{
    return text(line);
}

} // namespace Redact
