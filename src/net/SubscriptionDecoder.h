#pragma once

#include <QByteArray>
#include <QString>

namespace SubscriptionDecoder {

struct Decoded {
    bool    ok = false;
    QString text;
    bool    wasBase64 = false;
    QString errorCode;
    QString errorDetail;
};

Decoded decode(const QByteArray &raw);

Decoded decode(const QString &raw);

} // namespace SubscriptionDecoder
