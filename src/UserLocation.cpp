#include "UserLocation.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

#include <cmath>

namespace {

constexpr const char *kIpWhoBase = "https://ipwho.is/";
// 单族域名：这是"在 Qt 里强制走某一地址族"的唯一可行办法。
// 实测 ipv4.icanhazip.com 只有 A 记录，所以它必然走 v4。
constexpr const char *kIpv4Echo = "https://ipv4.icanhazip.com";
// 回退服务：ipinfo.io 没有真实 AAAA，不会在"v6 优先"下卡住。
constexpr const char *kIpInfoUrl = "https://ipinfo.io/json";

// 解析 ipinfo 的 loc 字段（"lat,lon"）。
// 只接受两个合法数字；(0,0) 是"没查到"的伪装，范围内才有效。
bool parseLoc(const QString &loc, double *lat, double *lon)
{
    const int comma = loc.indexOf(QLatin1Char(','));
    if (comma <= 0)
        return false;

    bool okLat = false;
    bool okLon = false;
    const double la = loc.left(comma).trimmed().toDouble(&okLat);
    const double lo = loc.mid(comma + 1).trimmed().toDouble(&okLon);
    if (!okLat || !okLon)
        return false;
    if (!std::isfinite(la) || !std::isfinite(lo))
        return false;
    if (la == 0.0 && lo == 0.0)
        return false;
    if (la < -90.0 || la > 90.0 || lo < -180.0 || lo > 180.0)
        return false;

    *lat = la;
    *lon = lo;
    return true;
}

// 从 ipwho.is 的响应里抠出我们要的字段。
// 只认 success==true 且带经纬度的响应 —— 它的失败响应长这样：
//   {"ip":"...","success":false,"message":"invalid IP address"}
// 不判 success 就会把 message 当城市名用。
bool parseIpWho(const QByteArray &body, UserLocation::Sample *out, QString *ipOut)
{
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (!doc.isObject())
        return false;
    const QJsonObject o = doc.object();
    if (!o.value(QStringLiteral("success")).toBool(false))
        return false;

    // 经纬度必须是数字且在合法范围 —— 有些服务在查不到时给 0/0（几内亚湾），
    // 那是"没查到"的伪装，不能当成坐标用。
    if (!o.value(QStringLiteral("latitude")).isDouble()
        || !o.value(QStringLiteral("longitude")).isDouble()) {
        return false;
    }
    const double lat = o.value(QStringLiteral("latitude")).toDouble();
    const double lon = o.value(QStringLiteral("longitude")).toDouble();
    if (lat == 0.0 && lon == 0.0)
        return false;   // 0,0 = 没查到
    if (lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0)
        return false;

    const QString ip = o.value(QStringLiteral("ip")).toString().trimmed();
    out->ok = true;
    out->ip = ip;
    out->lat = lat;
    out->lon = lon;
    out->city = o.value(QStringLiteral("city")).toString();
    out->country = o.value(QStringLiteral("country_code")).toString();
    if (ipOut != nullptr)
        *ipOut = ip;
    return true;
}

} // namespace

bool UserLocation::parseIpInfo(const QByteArray &body, Sample *out, QString *ipOut)
{
    if (out == nullptr)
        return false;

    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (!doc.isObject())
        return false;
    const QJsonObject o = doc.object();

    const QString ip = o.value(QStringLiteral("ip")).toString().trimmed();
    if (ip.isEmpty())
        return false;

    double lat = 0.0;
    double lon = 0.0;
    if (!parseLoc(o.value(QStringLiteral("loc")).toString(), &lat, &lon))
        return false;

    out->ok = true;
    out->ip = ip;
    out->city = o.value(QStringLiteral("city")).toString();
    out->region = o.value(QStringLiteral("region")).toString();
    // ipinfo 的 country 是 ISO 代码（如 "US"），与 ipwho 的 country_code 同口径。
    out->country = o.value(QStringLiteral("country")).toString();
    out->org = o.value(QStringLiteral("org")).toString();
    out->lat = lat;
    out->lon = lon;
    if (ipOut != nullptr)
        *ipOut = ip;
    return true;
}

UserLocation::UserLocation(QObject *parent)
    : QObject(parent)
{
    // 独立 NAM：不复用 MainWindow 的 m_net（那个跑订阅拉取），
    // 免得一次定位和一次订阅刷新互相 abort。
    m_net = new QNetworkAccessManager(this);
}

UserLocation::~UserLocation()
{
    cancel();
}

UserLocation::Precision UserLocation::classify(const Sample &v4, const Sample &v6)
{
    // 两族都成功：先看是否冲突。
    // 冲突的判据是**国家**而不是距离 —— 39km 同城（本机实测）照常画，
    // 而距离阈值会误伤"深圳/香港"这种 30km 但跨境的正常情况。
    if (v4.ok && v6.ok) {
        const bool bothHaveCountry = !v4.country.isEmpty() && !v6.country.isEmpty();
        if (bothHaveCountry && v4.country != v6.country)
            return Precision::Conflict;
    }

    // 至少一个成功：有城市就能画实线，没城市只能画"约"。
    const Sample *winning = v4.ok ? &v4 : (v6.ok ? &v6 : nullptr);
    if (winning == nullptr)
        return Precision::Failed;
    return winning->city.isEmpty() ? Precision::Coarse : Precision::Precise;
}

void UserLocation::query()
{
    cancel();

    m_v4 = Sample{};
    m_v6 = Sample{};
    m_v4Ip.clear();
    m_publicIp.clear();
    m_precision = Precision::Unknown;
    m_fallbackTried = false;
    ++m_generation;

    if (m_budget == nullptr) {
        m_budget = new QTimer(this);
        m_budget->setSingleShot(true);
        connect(m_budget, &QTimer::timeout, this, [this] {
            // 到点收敛。若已经拿到过什么，就按已有数据降级；否则算全失败。
            // 绝不因为"还有一步没跑完"就一直挂着 —— 界面要能收敛。
            if (!isBusy())
                return;
            if (m_v4.ok || m_v6.ok) {
                finishWith(classify(m_v4, m_v6));
            } else {
                failAll(QStringLiteral("定位超时"));
            }
        });
    }
    m_budget->start(kTotalBudgetMs);

    stepFetchV4Ip();
}

void UserLocation::stepFetchV4Ip()
{
    // ① 先用**只有 A 记录**的域名拿到本机公网 v4。
    //    这是唯一能在 Qt 里强制走 v4 的办法（QNetworkRequest 没有地址族开关）。
    ++m_inFlight;
    const int gen = m_generation;
    QNetworkRequest req{QUrl(QString::fromLatin1(kIpv4Echo))};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    m_reply = m_net->get(req);

    connect(m_reply, &QNetworkReply::finished, this, [this, gen] {
        if (gen != m_generation)
            return;   // 过期回调，丢弃
        --m_inFlight;
        QNetworkReply *r = m_reply;
        m_reply = nullptr;
        const QByteArray body = r->readAll();
        r->deleteLater();

        m_v4Ip = QString::fromUtf8(body).trimmed();
        // 拿不到 v4 并不致命：v6 仍然可以单独出结果（Precise/Coarse）。
        // 只是无法判断"两族是否冲突"—— 那退化成单族，仍然是可用信息。
        stepGeolocateV4();
    });
}

void UserLocation::stepGeolocateV4()
{
    if (m_v4Ip.isEmpty()) {
        // 没有 v4 地址就跳过这一步，直接查 v6。
        stepGeolocateV6();
        return;
    }

    // ② 用拿到的 v4 查归属地。**URL 里带 IP** 是关键：
    //    不带参数的话服务会返回"请求者自己的位置"，而请求者此刻可能走 v6 ——
    //    这一步就会静默变成"又查了一遍 v6"，两族数据一字不差（@后端实测）。
    ++m_inFlight;
    const int gen = m_generation;
    const QUrl url(QString::fromLatin1(kIpWhoBase) + m_v4Ip);
    QNetworkRequest req{url};
    m_reply = m_net->get(req);

    connect(m_reply, &QNetworkReply::finished, this, [this, gen] {
        if (gen != m_generation)
            return;
        --m_inFlight;
        QNetworkReply *r = m_reply;
        m_reply = nullptr;
        const QByteArray body = r->readAll();
        r->deleteLater();

        QString returnedIp;
        if (parseIpWho(body, &m_v4, &returnedIp)) {
            // ③ 约束①：返回的 IP 必须是我问的那个。
            //    不一致说明参数丢了 / 服务改了行为 —— 这份数据不能用，
            //    否则会画出一条"看起来很对"的错线。
            if (returnedIp != m_v4Ip) {
                m_v4 = Sample{};
            }
        }
        stepGeolocateV6();
    });
}

void UserLocation::stepGeolocateV6()
{
    // ④ 无参查询：系统按 RFC 6724 优先 v6，所以这一步拿到的通常是 v6 的位置。
    //    若本机没有 v6 出口，它会退化成 v4 —— 那也没关系：
    //    classify() 只看"两族是否冲突"，同族两次不算冲突。
    ++m_inFlight;
    const int gen = m_generation;
    QNetworkRequest req{QUrl(QString::fromLatin1(kIpWhoBase))};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    m_reply = m_net->get(req);

    connect(m_reply, &QNetworkReply::finished, this, [this, gen] {
        if (gen != m_generation)
            return;
        --m_inFlight;
        QNetworkReply *r = m_reply;
        m_reply = nullptr;
        const QByteArray body = r->readAll();
        r->deleteLater();

        QString returnedIp;
        if (parseIpWho(body, &m_v6, &returnedIp)) {
            // 约束①同样适用：无参查询的"query"就是请求者地址，
            // 服务返回的 ip 应当与它自己一致。这里只能验"非空"，
            // 因为无参时我们事先不知道会是哪个地址。
            if (returnedIp.isEmpty())
                m_v6 = Sample{};
        }
        finishWith(classify(m_v4, m_v6));
    });
}

void UserLocation::startIpinfoFallback()
{
    // finishWith(Failed) 可能从多条路径到达，这里只做一次。
    m_fallbackTried = true;

    // 丢掉可能仍在途的旧请求（例如预算到点但 v6 请求还没回）。
    if (m_reply != nullptr) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    m_inFlight = 0;

    // 给回退单独一份预算，避免被上一轮快用完的计时器提前打断。
    if (m_budget != nullptr)
        m_budget->start(kTotalBudgetMs);

    ++m_inFlight;
    const int gen = m_generation;
    QNetworkRequest req{QUrl(QString::fromLatin1(kIpInfoUrl))};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    m_reply = m_net->get(req);

    connect(m_reply, &QNetworkReply::finished, this, [this, gen] {
        if (gen != m_generation)
            return;
        --m_inFlight;
        QNetworkReply *r = m_reply;
        m_reply = nullptr;
        const QByteArray body = r->readAll();
        const QNetworkReply::NetworkError err = r->error();
        r->deleteLater();

        Sample sample;
        QString ip;
        if (err == QNetworkReply::NoError && parseIpInfo(body, &sample, &ip)) {
            m_v4 = sample;
            m_publicIp = ip;
            m_family = ip.contains(QLatin1Char(':')) ? QStringLiteral("v6")
                                                     : QStringLiteral("v4");
            finishWith(classify(m_v4, m_v6));
        } else {
            // 回退也失败：按 Failed 收敛，不伪造坐标。
            finishWith(Precision::Failed);
        }
    });
}

void UserLocation::finishWith(Precision p)
{
    // 原有链路拿不到任何结果时才回退，且只回退一次。
    if (p == Precision::Failed && !m_fallbackTried) {
        startIpinfoFallback();
        return;
    }

    // 已收敛：把可能残留的请求停掉，避免迟到的回调二次 emit。
    if (m_reply != nullptr) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    if (m_budget != nullptr)
        m_budget->stop();
    m_inFlight = 0;
    m_precision = p;

    // 取哪一族作为展示结果：优先 v6（用户要求），但它得真的成功。
    const bool useV6 = m_v6.ok;
    const Sample &win = useV6 ? m_v6 : m_v4;
    if (win.ok && p != Precision::Conflict) {
        m_coord = QPointF(win.lon, win.lat);   // 注意顺序：(经度, 纬度)
        m_city = win.city;
        m_country = win.country;
        // 地址族以实际返回的 IP 为准；回退样本放在 v4 槽位，
        // 但 ipinfo 返回 IPv6 时也能正确标注。
        if (!win.ip.isEmpty()) {
            m_family = win.ip.contains(QLatin1Char(':')) ? QStringLiteral("v6")
                                                         : QStringLiteral("v4");
        } else {
            m_family = useV6 ? QStringLiteral("v6") : QStringLiteral("v4");
        }
        // 展示用公网 IP：v4 结果直接取样本 IP（回退时即 ipinfo 的 ip），
        // v6 结果仍沿用原逻辑取 m_v4Ip，没有 v4 时退回样本 IP。
        QString pub = useV6 ? m_v4Ip : win.ip;
        if (pub.isEmpty())
            pub = win.ip;
        m_publicIp = pub;
    } else {
        // Conflict / Failed：坐标必须无效，绝不能留上一次的值
        // （否则界面会画一条指向旧位置的线）。
        m_coord = QPointF();
        m_city.clear();
        m_country.clear();
        m_family.clear();
        m_publicIp.clear();
    }

    emit resolved(p);
}

void UserLocation::failAll(const QString &reason)
{
    Q_UNUSED(reason);
    finishWith(Precision::Failed);
}

void UserLocation::cancel()
{
    if (m_budget != nullptr)
        m_budget->stop();
    if (m_reply != nullptr) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    m_inFlight = 0;
    ++m_generation;   // 让所有在途回调失效
}
