#include "Subscription.h"

#include "support/Redact.h"

#include <QJsonValue>
#include <QLocale>
#include <QUrl>

namespace {

QString dateToJson(const QDateTime &dt)
{
    return dt.isValid() ? dt.toString(Qt::ISODateWithMs) : QString();
}

QDateTime dateFromJson(const QJsonValue &value)
{
    if (!value.isString()) {
        return QDateTime();
    }
    const QString text = value.toString().trimmed();
    if (text.isEmpty()) {
        return QDateTime();
    }
    QDateTime dt = QDateTime::fromString(text, Qt::ISODateWithMs);
    if (!dt.isValid()) {
        dt = QDateTime::fromString(text, Qt::ISODate);
    }
    return dt;
}

QString stringOr(const QJsonObject &o, const QString &key)
{
    const QJsonValue v = o.value(key);
    return v.isString() ? v.toString() : QString();
}

qint64 int64Or(const QJsonObject &o, const QString &key)
{
    const QJsonValue v = o.value(key);
    if (!v.isDouble()) {
        return 0;
    }
    const qint64 value = static_cast<qint64>(v.toDouble(0));
    return value < 0 ? 0 : value;
}

QString formatBytes(qint64 bytes)
{
    constexpr double kKiB = 1024.0;
    constexpr double kMiB = kKiB * 1024.0;
    constexpr double kGiB = kMiB * 1024.0;
    constexpr double kTiB = kGiB * 1024.0;

    const double value = static_cast<double>(bytes);
    if (value >= kTiB) {
        return QStringLiteral("%1 TB").arg(QLocale().toString(value / kTiB, 'f', 2));
    }
    if (value >= kGiB) {
        return QStringLiteral("%1 GB").arg(QLocale().toString(value / kGiB, 'f', 2));
    }
    if (value >= kMiB) {
        return QStringLiteral("%1 MB").arg(QLocale().toString(value / kMiB, 'f', 1));
    }
    if (value >= kKiB) {
        return QStringLiteral("%1 KB").arg(QLocale().toString(value / kKiB, 'f', 1));
    }
    return QStringLiteral("%1 B").arg(bytes);
}

} // namespace

QString SubscriptionMeta::summaryText() const
{
    QString text = QStringLiteral("已用 %1").arg(formatBytes(usedBytes()));
    if (total > 0) {
        text += QStringLiteral(" / %1").arg(formatBytes(total));
    }
    if (expire.isValid()) {
        text += QStringLiteral(" · 到期 %1").arg(expire.toLocalTime().toString(
            QStringLiteral("yyyy-MM-dd")));
    }
    return text;
}

QString Subscription::displayUrl() const
{
    return Redact::subscriptionUrl(url);
}

QJsonObject Subscription::toJson() const
{
    QJsonObject o;

    o.insert(QStringLiteral("id"), id);
    o.insert(QStringLiteral("url"), url);
    o.insert(QStringLiteral("name"), name);
    o.insert(QStringLiteral("lastRefreshAt"), dateToJson(lastRefreshAt));
    o.insert(QStringLiteral("lastRefreshError"), lastRefreshError);
    o.insert(QStringLiteral("nodeCount"), nodeCount);
    if (!enabled)
        o.insert(QStringLiteral("enabled"), false);
    if (!userAgent.trimmed().isEmpty())
        o.insert(QStringLiteral("userAgent"), userAgent.trimmed());

    if (userInfo.hasUserInfo || !userInfo.title.isEmpty()
        || userInfo.updateIntervalHours != 0) {
        QJsonObject info;
        if (userInfo.hasUserInfo) {
            info.insert(QStringLiteral("upload"), userInfo.upload);
            info.insert(QStringLiteral("download"), userInfo.download);
            info.insert(QStringLiteral("total"), userInfo.total);
            if (userInfo.expire.isValid()) {
                info.insert(QStringLiteral("expire"), dateToJson(userInfo.expire));
            } else {
                info.insert(QStringLiteral("expire"), QJsonValue(QJsonValue::Null));
            }
        }
        if (!userInfo.title.isEmpty()) {
            info.insert(QStringLiteral("title"), userInfo.title);
        }
        if (userInfo.updateIntervalHours != 0) {
            info.insert(QStringLiteral("updateIntervalHours"), userInfo.updateIntervalHours);
        }
        o.insert(QStringLiteral("userInfo"), info);
    }

    return o;
}

Subscription Subscription::fromJson(const QJsonObject &o)
{
    Subscription s;

    s.id = stringOr(o, QStringLiteral("id"));
    s.url = stringOr(o, QStringLiteral("url"));
    s.name = stringOr(o, QStringLiteral("name"));
    s.lastRefreshAt = dateFromJson(o.value(QStringLiteral("lastRefreshAt")));
    s.lastRefreshError = stringOr(o, QStringLiteral("lastRefreshError"));
    s.nodeCount = static_cast<int>(int64Or(o, QStringLiteral("nodeCount")));
    s.enabled = o.contains(QStringLiteral("enabled"))
                    ? o.value(QStringLiteral("enabled")).toBool(true)
                    : true;
    s.userAgent = stringOr(o, QStringLiteral("userAgent"));

    const QJsonValue infoValue = o.value(QStringLiteral("userInfo"));
    if (infoValue.isObject()) {
        const QJsonObject info = infoValue.toObject();
        s.userInfo.hasUserInfo = info.contains(QStringLiteral("upload"))
            || info.contains(QStringLiteral("download"))
            || info.contains(QStringLiteral("total"));
        s.userInfo.upload = int64Or(info, QStringLiteral("upload"));
        s.userInfo.download = int64Or(info, QStringLiteral("download"));
        s.userInfo.total = int64Or(info, QStringLiteral("total"));
        s.userInfo.expire = dateFromJson(info.value(QStringLiteral("expire")));
        s.userInfo.title = stringOr(info, QStringLiteral("title"));
        const QJsonValue interval = info.value(QStringLiteral("updateIntervalHours"));
        if (interval.isDouble())
            s.userInfo.updateIntervalHours = interval.toInt(0);
    }

    return s;
}

std::expected<void, QString> Subscription::validate() const
{
    if (id.isEmpty()) {
        return std::unexpected(QStringLiteral("订阅缺少 id"));
    }

    const QString trimmed = url.trimmed();
    if (!trimmed.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)
        && !trimmed.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)) {
        return std::unexpected(QStringLiteral("订阅 URL 必须以 http:// 或 https:// 开头"));
    }

    if (name.trimmed().isEmpty()) {
        return std::unexpected(QStringLiteral("订阅名称不能为空"));
    }
    if (name.size() > kMaxSubscriptionNameLength) {
        return std::unexpected(
            QStringLiteral("订阅名称超过 %1 字符").arg(kMaxSubscriptionNameLength));
    }

    if (nodeCount < 0) {
        return std::unexpected(QStringLiteral("节点数不能为负"));
    }

    if (userInfo.upload < 0 || userInfo.download < 0 || userInfo.total < 0) {
        return std::unexpected(QStringLiteral("流量字段不能为负"));
    }

    return {};
}
