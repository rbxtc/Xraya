#pragma once
//
// IpGeoLookup.h —— 对任意 IP / 域名查询地理归属（数据源 ipwho.is）
//
// 与 UserLocation 的分工：
//   · UserLocation 只查"本机公网 IP 在哪里"，还要处理 v4/v6 冲突；
//   · 本类查"某个节点 IP 或域名"的归属地 / 运营商，供主界面 IP 栏与地图端点。
//   字段口径沿用 ipwho.is，但不改动 UserLocation 的任何行为。
//
// 三条约束（与 UserLocation / LatencyProbe 同口径）：
//   · 目标域名先异步解析，IPv6 优先、IPv4 回退，取第一个可用地址；
//   · 地理服务自身也异步解析、**只取 IPv4**（本机有 IPv6 DNS 却没有 IPv6
//     出口，直接用域名会卡到超时）；解析结果一次缓存，请求 URL 用 IPv4 字面量；
//   · 单次请求 4.5s 超时，新 lookup 取消旧的，代次号丢弃过期回调；
//   · 只有校验通过的坐标才有效，(0,0) 一律视为"没查到"，绝不当作结果。
//

#include <QByteArray>
#include <QHash>
#include <QMetaType>
#include <QObject>
#include <QString>
#include <QUrl>

class QHostInfo;
class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

class IpGeoLookup : public QObject
{
    Q_OBJECT

public:
    struct GeoInfo {
        bool ok = false;
        QString ip;
        QString countryCode;
        QString country;
        QString region;
        QString city;
        QString isp;
        QString org;
        QString asn;
        double lat = 0.0;
        double lon = 0.0;
        QString error;   // ok=false 时是面向用户的中文原因
    };

    // 单次请求超时。4.5s 要容纳"服务地址 DNS + TLS + HTTP"的一次完整往返；
    // 这不是为了等 IPv6 —— 服务地址只走 IPv4，异步解析，不卡 UI。
    static constexpr int kTimeoutMs = 4500;

    explicit IpGeoLookup(QObject *parent = nullptr);
    ~IpGeoLookup() override;

    // 发起查询。输入既可以是 IP 字面量，也可以是域名。
    // 重复调用会先取消上一次在途请求（"最后一次意图为准"）。
    void lookup(const QString &ipOrHost);
    void cancel();
    bool isBusy() const { return m_busy; }

    // 数据源名（供界面标注），固定 "ipwho.is"。
    QString toolSource() const;

    // ---- 可单测的纯解析（不触网）----
    //
    // 只认 success==true、IP 非空、经纬度是合法数字且不在 (0,0) 的响应。
    // 失败时 ok=false、error 非空，坐标保持 0 且不可用。
    // requestedIp 非空时会校验响应里的 ip 是否与之一致 —— 参数丢了会静默
    // 返回"请求者自己的位置"，那是看起来最可信的错误数据。
    static GeoInfo parseIpWho(const QByteArray &body, const QString &requestedIp);

    // ---- 可单测的纯 URL 构造（不触网）----
    //
    // 查询地址固定用服务 IPv4 字面量，目标 IP 原样放进路径（v4 / v6 都行），
    // 从而绕开"域名优先解析到 IPv6 却没有出口"的问题。
    static QUrl serviceUrl(const QString &serviceIpv4, const QString &targetIp);

    // ---- 测试缝（仅测试用，产品路径不依赖）----
    //
    // 让下一次地理请求直接使用这份响应体，跳过真实网络。
    // 只生效一次，避免污染后续查询。
    void setResponseForTest(const QByteArray &body);
    void clearResponseForTest();

signals:
    void finished(const IpGeoLookup::GeoInfo &info);

private:
    void onHostResolved(int gen, const QHostInfo &info);
    void onServiceResolved(int gen, const QHostInfo &info);
    void requestGeo(const QString &ip, int gen);
    void startGeoRequest(const QString &ip, int gen);
    void onReplyFinished(int gen);
    void onBodyReceived(const QByteArray &body, int gen);
    void deliver(const GeoInfo &info);
    void failWith(const QString &reason);
    void abortReply();

    QNetworkAccessManager *m_net = nullptr;
    QNetworkReply *m_reply = nullptr;
    QTimer *m_timeout = nullptr;

    int m_generation = 0;
    bool m_busy = false;
    QString m_pendingIp;

    // ipwho.is 的 IPv4 字面量，解析成功后缓存；空表示尚未解析 / 上次失败。
    QString m_serviceIpv4;

    // 成功结果按 IP 缓存：同一节点反复展示时不重复发请求。
    QHash<QString, GeoInfo> m_cache;

    QByteArray m_testResponse;
    bool m_hasTestResponse = false;
};

Q_DECLARE_METATYPE(IpGeoLookup::GeoInfo)
