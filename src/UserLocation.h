#pragma once
//
// UserLocation.h —— 查"用户自己在哪里"（供地图画"我 → 节点"的连线）
//
// ============================================================================
// 数据源选型：ipwho.is（2026-11-28，理由全部实测）
// ============================================================================
//   必须同时满足三条，只有它全过：
//     · 有 IPv6（用户明确要求"有 ipv6 就用 ipv6"）
//     · HTTPS 可用（ip-api.com 免费档只给 80，HTTPS 直接 403）
//     · 返回 city + 经纬度（有些服务只回 IP 文本，没有坐标）
//   ipinfo.io / ip-api.com 都**没有 AAAA**，在"v6 优先"下不能作为主数据源；
//   但正因如此，ipinfo.io 被用作"原有链路全失败"时的 IPv4-only 回退
//   （https://ipinfo.io/json，不会卡在 IPv6 上）。
//
// ---------------------------------------------------------------------------
// ⚠️ 怎么"分别按 v4 / v6 查"—— 这里有个 Qt 的硬限制
// ---------------------------------------------------------------------------
//   **Qt 没有"这次请求强制用 IPv4"的开关。** QNetworkRequest 只有 URL，
//   地址族由系统 getaddrinfo 按 RFC 6724 排序决定。本机实测系统优先 v6，
//   所以直接查 `https://ipwho.is/` 拿到的**永远是 v6 那个位置**。
//
//   绕法：用**只有单一地址族的域名**逼出对应族。实测：
//     `ipv4.icanhazip.com` → 只有 A      `ipv6.icanhazip.com` → 只有 AAAA
//   所以：
//     ① 查 `ipv4.icanhazip.com` 拿本机公网 v4（这是唯一能强制走 v4 的办法）
//     ② 用该 IP 查 `ipwho.is/<v4>`       → v4 的归属地
//     ③ 查 `ipwho.is/`（无参，系统走 v6）→ v6 的归属地
//     ④ 两边的返回 IP 都必须与"我拿到的那个 IP"一致 —— 见约束①
//
//   `ipwho.is/<指定IP>` 实测 v4/v6 字面量都能查，所以 ② 可行、不是设想。
//
// ============================================================================
// 三条硬约束（每条对应一个真实踩过的坑，改代码前先读）
// ============================================================================
//   ① **必须验 `returned == query`**。
//      @后端 的一次实验里 v4 查询参数丢了，两次请求都退化成"不带参数"，
//      于是服务返回**他自己的位置** —— 两行数据一字不差、类型都写 IPv6，
//      看起来特别可信。没这条断言会画出一条**完美的错线**。
//      "先确认问的是谁，再谈精度。"
//
//   ② **两族指向不同国家时不画连线**（Precision::Conflict）。
//      可能是 IPv6 隧道（HE / 6in4 / 校园网）或 VPN：v6 地址的归属地是
//      隧道出口，可能和用户本人差一个洲。这种情况画实线、虚线、标"约"
//      都在说一个我们不知道的事 —— 那就别说。
//      判据不依赖"它是不是隧道"，只看结果，同一套逻辑同时兜住隧道与 VPN。
//
//   ③ **精度分档**，因为 v6 定位确实更差：实测同机 v4=长沙(28.1987,112.9709)、
//      v6=湘潭(27.8506,112.9010)，相距约 39km。更差的服务会给"国家级兜底点"
//      （实测某服务偏 734km，1280 宽的地图上约 65px —— 看得见，且错得像真的）。
//      所以"城市缺失 / 无坐标 / 两国冲突"都必须能表达出来。
//

#include <QByteArray>
#include <QObject>
#include <QPointF>
#include <QString>

class QTimer;

class QNetworkAccessManager;
class QNetworkReply;

class UserLocation : public QObject
{
    Q_OBJECT

public:
    explicit UserLocation(QObject *parent = nullptr);
    ~UserLocation() override;

    // 定位精度档。界面据此决定"实线 / 虚线加约 / 不画连线 / 示意点"。
    enum class Precision {
        Unknown,    // 还没查
        Precise,    // 城市可识别、两族一致 → 实线
        Coarse,     // 有坐标但城市缺失（可能是国家级兜底点）→ 虚线 + "约"
        Conflict,   // v4 与 v6 指向不同国家 → **不画连线**
        Failed,     // 完全拿不到 → 示意点
    };
    Q_ENUM(Precision)

    // 单次请求超时。2 秒：这是主界面上的辅助信息，不该让用户等。
    static constexpr int kTimeoutMs = 2000;
    // 整轮查询的全局预算。四步请求串行，各自 2 秒会到 8 秒 —— 太长。
    static constexpr int kTotalBudgetMs = 4000;

    // 开始查询。幂等：会先取消上一次未完成的。
    void query();
    void cancel();
    bool isBusy() const { return m_inFlight > 0; }

    // 最近一次结果。
    // ⚠️ Precision::Conflict / Failed 时 coordinate() **无效** ——
    //    不要拿 (0,0) 当坐标，那是几内亚湾，会让连线指向荒谬的位置。
    QPointF coordinate() const { return m_coord; }
    QString cityName() const { return m_city; }
    QString countryCode() const { return m_country; }
    Precision precision() const { return m_precision; }
    // 实际生效的地址族（"v6"/"v4"，空=无）—— 供界面标注，与 LatencyProbe 一致。
    QString familyLabel() const { return m_family; }
    // 用户公网 IP（展示用；未取到时为空串，**绝不显示 0.0.0.0**）。
    QString publicIp() const { return m_publicIp; }

    // ---- 可单测的纯逻辑（不碰网络）----
    //
    // 把"精度分档"抽成静态纯函数：这是本功能**最容易做错、又最容易测**的一块，
    // 而且它完全不需要网络。QA 明确要求这条链有自动化覆盖。
    //
    // 判据（按优先级）：
    //   · 两族都成功但国家不同 → Conflict（不画）
    //   · 任一成功且有城市     → Precise
    //   · 任一成功但无城市     → Coarse
    //   · 都失败               → Failed
    struct Sample {
        bool ok = false;
        QString ip;
        QString city;
        QString region;
        QString country;
        QString org;
        double lat = 0.0;
        double lon = 0.0;
    };
    static Precision classify(const Sample &v4, const Sample &v6);

    // ---- 可单测的 ipinfo.io 纯解析（不触网）----
    //
    // 解析 ipinfo.io/json 的 ip / city / region / country / loc("lat,lon") / org。
    // 只认 IP 非空、loc 是两个合法数字且不在 (0,0)、坐标在范围内的响应；
    // 失败时返回 false，坐标保持 0 且不可用。
    static bool parseIpInfo(const QByteArray &body, Sample *out, QString *ipOut);

signals:
    // 完成（成功或失败都发一次，界面据此收敛"正在定位…"）。
    void resolved(UserLocation::Precision precision);

private:
    void stepFetchV4Ip();
    void stepGeolocateV4();
    void stepGeolocateV6();
    // 原有链路最终失败时，额外做一次 IPv4-only 的 ipinfo.io 回退。
    void startIpinfoFallback();
    void finishWith(Precision p);
    void failAll(const QString &reason);

    struct Pending {
        QNetworkReply *reply = nullptr;
    };

    QNetworkAccessManager *m_net = nullptr;
    QNetworkReply *m_reply = nullptr;
    QTimer *m_budget = nullptr;
    int m_inFlight = 0;
    // 代数：重入时旧回调直接丢弃（连点两次不会让旧结果覆盖新结果）。
    int m_generation = 0;

    Sample m_v4;
    Sample m_v6;
    QString m_v4Ip;      // 从 ipv4.icanhazip 拿到的公网 v4
    QString m_publicIp;  // 展示用（优先 v6）

    QPointF m_coord;
    QString m_city;
    QString m_country;
    QString m_family;
    Precision m_precision = Precision::Unknown;
    // 回退只允许一次：finishWith(Failed) 可能被多条路径调用，用它防止递归/重复。
    bool m_fallbackTried = false;
};
