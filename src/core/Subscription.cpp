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
    // JSON 数字在 Qt 里是 double：流量字段最大到 1e15 量级仍能精确表示，
    // 这里显式转 qint64 并挡住负值（Schema 有 minimum: 0）。
    const qint64 value = static_cast<qint64>(v.toDouble(0));
    return value < 0 ? 0 : value;
}

// 字节数 → 人类可读（1.0 GB / 512 MB）。UI 展示与测试都用它，保证口径一致。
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
    // total==0 表示不限量：只显示已用部分（CONTRACT §4.9）。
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

    // userInfo 可缺省（没有 #subscription-userinfo 行时整块不写，
    // 这样 jq 一眼睛就能看出"这个订阅没给流量信息"）。
    if (userInfo.hasUserInfo || !userInfo.title.isEmpty()
        || userInfo.updateIntervalHours > 0) {
        QJsonObject info;
        info.insert(QStringLiteral("upload"), userInfo.upload);
        info.insert(QStringLiteral("download"), userInfo.download);
        info.insert(QStringLiteral("total"), userInfo.total);
        if (userInfo.expire.isValid()) {
            info.insert(QStringLiteral("expire"), dateToJson(userInfo.expire));
        } else {
            info.insert(QStringLiteral("expire"), QJsonValue(QJsonValue::Null));
        }
        if (!userInfo.title.isEmpty()) {
            info.insert(QStringLiteral("title"), userInfo.title);
        }
        if (userInfo.updateIntervalHours > 0) {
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
        s.userInfo.updateIntervalHours =
            static_cast<int>(int64Or(info, QStringLiteral("updateIntervalHours")));
    }

    return s;
}

std::expected<void, QString> Subscription::validate() const
{
    if (id.isEmpty()) {
        return std::unexpected(QStringLiteral("订阅缺少 id"));
    }

    // url 必须是 http(s)：订阅可能是纯正文粘贴（那种情况由 ImportReport 处理，
    // 不进 subscriptions.json），落库的订阅源只能是可再次拉取的 URL。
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

    // 流量字段：负数一律视为非法（Schema 有 minimum: 0）
    if (userInfo.upload < 0 || userInfo.download < 0 || userInfo.total < 0) {
        return std::unexpected(QStringLiteral("流量字段不能为负"));
    }

    return {};
}
