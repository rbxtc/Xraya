#pragma once

#include <QByteArray>
#include <QString>

namespace Base64 {

bool decode(const QString &in, QByteArray *out);

QString encodeUrlSafe(const QByteArray &in);

bool looksLikeBase64(const QString &s);

} // namespace Base64
