#pragma once

#include <QString>

namespace Redact {

QString uri(const QString &uri);

QString text(const QString &raw);

QString uuid(const QString &v);
QString password(const QString &);
QString publicKey(const QString &v);
QString subscriptionUrl(const QString &url);
QString logLine(const QString &line);

} // namespace Redact
