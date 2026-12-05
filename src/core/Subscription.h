#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QString>

#include <expected>

struct SubscriptionMeta
{
    bool   hasUserInfo = false;
    qint64 upload = 0;
    qint64 download = 0;
    qint64 total = 0;
    QDateTime expire;
    QString title;          // #profile-title
    int updateIntervalHours = 0;  // #profile-update-interval

    qint64 usedBytes() const { return upload + download; }

    QString summaryText() const;

    bool operator==(const SubscriptionMeta &) const = default;
};

struct Subscription
{
    QString id;      // uuid v4
    QString url;
    QString name;

    QDateTime lastRefreshAt;
    QString lastRefreshError;

    int nodeCount = 0;

    bool enabled = true;
    QString userAgent;

    SubscriptionMeta userInfo;

    QJsonObject toJson() const;
    static Subscription fromJson(const QJsonObject &object);

    std::expected<void, QString> validate() const;

    QString displayUrl() const;
};

constexpr int kMaxSubscriptionNameLength = 40;
constexpr int kMaxSubscriptionCount = 50;
