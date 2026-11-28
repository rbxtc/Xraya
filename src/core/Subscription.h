#pragma once
//
// Subscription —— 一个订阅源的元信息（CONTRACT §3.2、§3.4、§4.9）
//
// 设计要点：
//   · **节点数不在这里缓存"真相"**：nodeCount 是 `ProfileStore` 实时重算后回填的
//     展示值。缓存它会出现"删了节点但分组标题还是 12 个"这种持久性错位。
//   · **url 里有 token**，等同于账号密码。所以：
//       - 落盘 0600（JsonStore 负责）；
//       - 日志/UI 只许显示 Redact::subscriptionUrl() 的 `https://host/…`；
//       - 这里提供 displayUrl() 作为唯一读取口径，防止有人直接拿 url() 去 log。
//   · userInfo 来自订阅正文的 `#subscription-userinfo:` 行（流量/到期），
//     这是订阅党最想看的信息，P0。
//

#include <QDateTime>
#include <QJsonObject>
#include <QString>

#include <expected>

// 订阅正文里的元信息行解析结果（CONTRACT §4.9）。
// 单独成 struct 的原因：它既可以来自订阅正文，也可能来自本地缓存，
// 与 Subscription 本身的"身份+刷新状态"是两件事。
struct SubscriptionMeta
{
    bool   hasUserInfo = false;
    qint64 upload = 0;      // 字节
    qint64 download = 0;    // 字节
    qint64 total = 0;       // 字节；0 = 不限量
    QDateTime expire;       // 无效 = 不过期（expire=0 或解析失败）
    QString title;          // #profile-title
    int updateIntervalHours = 0;  // #profile-update-interval

    // 已用流量（上传 + 下载）
    qint64 usedBytes() const { return upload + download; }

    // "已用 12.3 GB / 100 GB · 到期 2026-12-01" 这类文案的统一出处。
    // total==0 时只显示已用部分（CONTRACT §4.9 的 UI 口径）。
    QString summaryText() const;

    bool operator==(const SubscriptionMeta &) const = default;
};

struct Subscription
{
    // —— 身份 ——
    QString id;      // uuid v4
    QString url;     // 原文（含 token）—— 不要直接展示/记录，用 displayUrl()
    QString name;    // ≤40 chars；取 URL fragment > #profile-title > host

    // —— 刷新状态 ——
    QDateTime lastRefreshAt;
    QString lastRefreshError;  // 空 = 上次成功；否则是拒绝码（XE-SUB-*）

    // —— 展示 ——
    int nodeCount = 0;         // 由 ProfileStore 实时重算后回填，不缓存真相

    // —— 流量/到期 ——
    SubscriptionMeta userInfo;

    // —— 互转 ——

    // 落盘（键名逐字对齐 CONTRACT §3.4 的 subscriptions[] 项）
    QJsonObject toJson() const;
    static Subscription fromJson(const QJsonObject &object);

    // 自检：url 必须以 http(s):// 开头、name 不超 40 字符。
    std::expected<void, QString> validate() const;

    // 脱敏后的展示 URL：https://host/…（路径与 query 全隐去）。
    // 唯一允许出现在日志/UI 里的形态。
    QString displayUrl() const;
};

// 名称上限（CONTRACT §3.2 的 ≤40）
constexpr int kMaxSubscriptionNameLength = 40;
// 订阅数量上限（§3.4 maxItems: 50）
constexpr int kMaxSubscriptionCount = 50;
