
#include "Base64.h"

#include <QStringDecoder>

namespace {

bool isBase64Alphabet(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 'A' && u <= 'Z')
        || (u >= 'a' && u <= 'z')
        || (u >= '0' && u <= '9')
        || u == '+' || u == '/';
}

bool isHumanReadable(const QByteArray &raw)
{
    if (raw.contains('\0')) {
        return false;
    }
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString decoded = decoder.decode(raw);
    return !decoder.hasError() && !decoded.isEmpty();
}

} // namespace

namespace Base64 {

bool decode(const QString &in, QByteArray *out)
{
    if (out != nullptr) {
        out->clear();
    }
    if (in.isEmpty()) {
        return false;
    }

    QString normalized;
    normalized.reserve(in.size());
    bool sawIllegalChar = false;
    for (const QChar c : in) {
        if (c.isSpace()) {
            continue;
        }
        if (c == u'=') {
            continue;
        }
        const QChar effective = (c == u'-') ? QChar(u'+')
                              : (c == u'_') ? QChar(u'/')
                                            : c;
        if (!isBase64Alphabet(effective)) {
            sawIllegalChar = true;
        }
        normalized.append(effective);
    }

    if (sawIllegalChar) {
        return false;
    }

    const int remainder = static_cast<int>(normalized.size() % 4);
    if (remainder == 1) {
        return false;
    }
    if (remainder == 2) {
        normalized.append(QStringLiteral("=="));
    } else if (remainder == 3) {
        normalized.append(QLatin1Char('='));
    }
    if (normalized.isEmpty()) {
        return false;
    }

    const QByteArray raw = QByteArray::fromBase64(normalized.toLatin1(),
                                                 QByteArray::Base64Encoding);
    if (raw.isEmpty()) {
        return false;
    }

    if (!isHumanReadable(raw)) {
        return false;
    }

    if (out != nullptr) {
        *out = raw;
    }
    return true;
}

QString encodeUrlSafe(const QByteArray &in)
{
    return QString::fromLatin1(in.toBase64(QByteArray::Base64UrlEncoding
                                          | QByteArray::OmitTrailingEquals));
}

bool looksLikeBase64(const QString &s)
{
    QByteArray ignored;
    return decode(s, &ignored);
}

} // namespace Base64
