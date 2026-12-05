
#include "SubscriptionDecoder.h"

#include "Base64.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QStringDecoder>
#include <QStringList>

namespace {

const QString kSubFormat = QStringLiteral("XE-SUB-FMT-004");
const QString kSubEmpty  = QStringLiteral("XE-SUB-EMPTY-005");

const QString kSchemeMarker = QStringLiteral("://");

QString normalizeNewlines(const QString &in)
{
    QString out;
    out.reserve(in.size());
    for (qsizetype i = 0; i < in.size(); ++i) {
        const QChar c = in.at(i);
        if (c == QLatin1Char('\r')) {
            if (i + 1 < in.size() && in.at(i + 1) == QLatin1Char('\n')) {
                ++i;
            }
            out.append(QLatin1Char('\n'));
        } else {
            out.append(c);
        }
    }
    return out.trimmed();
}

QString toText(const QByteArray &raw)
{
    QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::ConvertInvalidToNull);
    QString text = decoder.decode(raw);
    text.remove(QChar(u'\0'));
    return text;
}

bool onlyCommentLines(const QString &text)
{
    const QStringList lines = text.split(QLatin1Char('\n'));
    bool sawAny = false;
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty()) {
            continue;
        }
        sawAny = true;
        if (!line.startsWith(QLatin1Char('#')) && !line.startsWith(QStringLiteral("//"))) {
            return false;
        }
    }
    return sawAny;
}

bool looksLikeSubscriptionBody(const QString &text)
{
    if (text.contains(kSchemeMarker)) {
        return true;
    }
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.startsWith(QLatin1String("proxies:"))) {
            return true;
        }
    }
    const QString trimmed = text.trimmed();
    if (trimmed.startsWith(QLatin1Char('{')) && trimmed.endsWith(QLatin1Char('}'))) {
        QJsonParseError error{};
        const QJsonDocument doc = QJsonDocument::fromJson(trimmed.toUtf8(), &error);
        if (error.error == QJsonParseError::NoError && doc.isObject()) {
            const QJsonValue outbounds = doc.object().value(QStringLiteral("outbounds"));
            if (outbounds.isArray()) {
                for (const QJsonValue &item : outbounds.toArray()) {
                    if (item.isObject()
                        && item.toObject().value(QStringLiteral("type")).isString()) {
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

} // namespace

namespace SubscriptionDecoder {

Decoded decode(const QString &raw)
{
    Decoded result;

    const QString trimmed = normalizeNewlines(raw);

    if (trimmed.isEmpty()) {
        result.ok = false;
        result.errorCode = kSubEmpty;
        result.errorDetail = QStringLiteral("订阅内容为空（服务器返回 0 字节或只有空白）");
        return result;
    }

    QByteArray decodedBytes;
    if (Base64::decode(trimmed, &decodedBytes)) {
        const QString decodedText = normalizeNewlines(toText(decodedBytes));
        if (looksLikeSubscriptionBody(decodedText)) {
            result.ok = true;
            result.text = decodedText;
            result.wasBase64 = true;
            return result;
        }
    }

    if (looksLikeSubscriptionBody(trimmed)) {
        result.ok = true;
        result.text = trimmed;
        result.wasBase64 = false;
        return result;
    }

    if (onlyCommentLines(trimmed)) {
        result.ok = true;
        result.text = trimmed;
        result.wasBase64 = false;
        return result;
    }

    result.ok = false;
    result.errorCode = kSubFormat;
    result.errorDetail = QStringLiteral("无法识别订阅内容：既不是 base64 也不是分享链接列表");
    return result;
}

Decoded decode(const QByteArray &raw)
{
    return decode(toText(raw));
}

} // namespace SubscriptionDecoder
