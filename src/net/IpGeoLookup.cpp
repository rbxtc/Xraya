#include "IpGeoLookup.h"

#include <QAbstractSocket>
#include <QHostAddress>
#include <QHostInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>
#include <QVariant>

#include <cmath>

namespace {

// 读数字字段：ipwho.is 正常返回 JSON number；这里也接受数字字符串，
// 但 NaN / Inf 一律视为无效。
bool readNumber(const QJsonObject &o, const char *key, double *out)
{
    const QJsonValue v = o.value(QLatin1String(key));
    double d = 0.0;
    if (v.isDouble()) {
        d = v.toDouble();
    } else if (v.isString()) {
        bool ok = false;
        d = v.toString().toDouble(&ok);
        if (!ok)
            return false;
    } else {
        return false;
    }
    if (!std::isfinite(d))
        return false;
    *out = d;
    return true;
}

} // namespace

IpGeoLookup::IpGeoLookup(QObject *parent)
    : QObject(parent)
{
    // 本类的结果要通过信号（可能跨线程）投递，先登记元类型。
    qRegisterMetaType<IpGeoLookup::GeoInfo>("IpGeoLookup::GeoInfo");

    // 独立 NAM：不与主窗口的订阅拉取互相 abort。
    m_net = new QNetworkAccessManager(this);

    m_timeout = new QTimer(this);
    m_timeout->setSingleShot(true);
    connect(m_timeout, &QTimer::timeout, this, [this] {
        if (!m_busy)
            return;
        abortReply();
        failWith(QStringLiteral("地理查询超时（%1 ms）").arg(kTimeoutMs));
    });
}

IpGeoLookup::~IpGeoLookup()
{
    cancel();
}

QString IpGeoLookup::toolSource() const
{
    return QStringLiteral("ipwho.is");
}

IpGeoLookup::GeoInfo IpGeoLookup::parseIpWho(const QByteArray &body, const QString &requestedIp)
{
    GeoInfo info;

    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (!doc.isObject()) {
        info.error = QStringLiteral("地理查询返回格式异常");
        return info;
    }
    const QJsonObject o = doc.object();

    // 失败响应形如 {"success":false,"message":"invalid IP address"}，
    // 不判 success 就会把 message 当城市名用。
    if (!o.value(QStringLiteral("success")).toBool(false)) {
        const QString message = o.value(QStringLiteral("message")).toString().trimmed();
        info.error = message.isEmpty()
                         ? QStringLiteral("地理位置查询失败")
                         : QStringLiteral("地理位置查询失败：%1").arg(message);
        return info;
    }

    info.ip = o.value(QStringLiteral("ip")).toString().trimmed();
    if (info.ip.isEmpty()) {
        info.error = QStringLiteral("响应缺少 IP 地址");
        return info;
    }
    // 问谁就验谁：参数丢了会返回请求者自己的位置，数据看着特别可信。
    if (!requestedIp.isEmpty() && info.ip != requestedIp) {
        info.error = QStringLiteral("返回的 IP 与查询目标不一致");
        return info;
    }

    double lat = 0.0;
    double lon = 0.0;
    if (!readNumber(o, "latitude", &lat) || !readNumber(o, "longitude", &lon)) {
        info.error = QStringLiteral("响应缺少有效的经纬度");
        return info;
    }
    // (0,0) 在几内亚湾，是"没查到"的常见伪装，不是坐标。
    if (lat == 0.0 && lon == 0.0) {
        info.error = QStringLiteral("未获取到有效坐标");
        return info;
    }
    if (lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0) {
        info.error = QStringLiteral("经纬度超出有效范围");
        return info;
    }

    info.ok = true;
    info.countryCode = o.value(QStringLiteral("country_code")).toString();
    info.country = o.value(QStringLiteral("country")).toString();
    info.region = o.value(QStringLiteral("region")).toString();
    info.city = o.value(QStringLiteral("city")).toString();
    info.lat = lat;
    info.lon = lon;

    const QJsonObject conn = o.value(QStringLiteral("connection")).toObject();
    info.isp = conn.value(QStringLiteral("isp")).toString();
    info.org = conn.value(QStringLiteral("org")).toString();
    // asn 在 ipwho.is 里可能是数字，也可能是字符串 —— 统一转成字符串。
    info.asn = conn.value(QStringLiteral("asn")).toVariant().toString();
    return info;
}

void IpGeoLookup::setResponseForTest(const QByteArray &body)
{
    m_testResponse = body;
    m_hasTestResponse = true;
}

void IpGeoLookup::clearResponseForTest()
{
    m_testResponse.clear();
    m_hasTestResponse = false;
}

QUrl IpGeoLookup::serviceUrl(const QString &serviceIpv4, const QString &targetIp)
{
    // 服务地址用 IPv4 字面量；目标 IP 原样放进路径（IPv6 的冒号在 path 里合法）。
    return QUrl(QStringLiteral("https://%1/%2").arg(serviceIpv4, targetIp));
}

void IpGeoLookup::lookup(const QString &ipOrHost)
{
    cancel();

    const QString target = ipOrHost.trimmed();
    if (target.isEmpty()) {
        GeoInfo info;
        info.error = QStringLiteral("请输入 IP 或域名");
        emit finished(info);
        return;
    }

    m_busy = true;
    const int gen = ++m_generation;

    QHostAddress literal;
    if (literal.setAddress(target) && !literal.isNull()) {
        // IP 字面量：规范化后再查（IPv6 会被压成标准写法，顺带统一缓存键）。
        requestGeo(literal.toString(), gen);
        return;
    }

    // 域名：异步解析。同步 QHostInfo::fromName 既会卡界面，也有首次调用
    // 偶发 HostNotFound 的线程池竞态（LatencyProbe 已实测，这里沿用异步）。
    m_timeout->start(kTimeoutMs);
    QHostInfo::lookupHost(target, this, [this, gen](const QHostInfo &info) {
        onHostResolved(gen, info);
    });
}

void IpGeoLookup::onHostResolved(int gen, const QHostInfo &info)
{
    if (!m_busy || gen != m_generation)
        return;

    if (info.error() != QHostInfo::NoError || info.addresses().isEmpty()) {
        failWith(QStringLiteral("无法解析域名"));
        return;
    }

    // IPv6 优先、IPv4 回退，取第一个可用地址（与 LatencyProbe 同口径）。
    QHostAddress v4;
    QHostAddress chosen;
    for (const QHostAddress &a : info.addresses()) {
        if (a.isNull())
            continue;
        if (a.protocol() == QAbstractSocket::IPv6Protocol) {
            chosen = a;
            break;
        }
        if (a.protocol() == QAbstractSocket::IPv4Protocol && v4.isNull())
            v4 = a;
    }
    if (chosen.isNull())
        chosen = v4;

    if (chosen.isNull()) {
        failWith(QStringLiteral("域名没有可用地址"));
        return;
    }

    requestGeo(chosen.toString(), gen);
}

void IpGeoLookup::onServiceResolved(int gen, const QHostInfo &info)
{
    if (!m_busy || gen != m_generation)
        return;

    // 只选 IPv4：本机有 IPv6 DNS 却没有 IPv6 出口，选 AAAA 会一路卡到超时。
    QHostAddress v4;
    if (info.error() == QHostInfo::NoError) {
        for (const QHostAddress &a : info.addresses()) {
            if (!a.isNull() && a.protocol() == QAbstractSocket::IPv4Protocol) {
                v4 = a;
                break;
            }
        }
    }
    if (v4.isNull()) {
        failWith(QStringLiteral("无法解析地理服务地址（ipwho.is 没有可用 IPv4）"));
        return;
    }

    m_serviceIpv4 = v4.toString();
    startGeoRequest(m_pendingIp, gen);
}

void IpGeoLookup::requestGeo(const QString &ip, int gen)
{
    if (!m_busy || gen != m_generation)
        return;

    m_pendingIp = ip;

    // 命中缓存：排队异步返回。行为与真实请求一致（不在 lookup() 内同步
    // 重入回调），同时证明不会重复发网络请求。
    const auto it = m_cache.constFind(ip);
    if (it != m_cache.constEnd()) {
        const GeoInfo cached = it.value();
        QTimer::singleShot(0, this, [this, gen, cached] {
            if (!m_busy || gen != m_generation)
                return;
            deliver(cached);
        });
        return;
    }

    m_timeout->start(kTimeoutMs);

    // 测试缝：直接喂响应体，跳过网络（只作用于下一次请求）。
    // 必须先于服务地址解析判断，否则单测会真实联网解析 ipwho.is。
    if (m_hasTestResponse) {
        const QByteArray body = m_testResponse;
        m_hasTestResponse = false;
        QTimer::singleShot(0, this, [this, gen, body] {
            if (!m_busy || gen != m_generation)
                return;
            onBodyReceived(body, gen);
        });
        return;
    }

    if (!m_serviceIpv4.isEmpty()) {
        startGeoRequest(ip, gen);
        return;
    }

    // 服务地址只异步解析一次并缓存：同步 fromName 会卡界面，且首次偶发失败。
    QHostInfo::lookupHost(QStringLiteral("ipwho.is"), this,
                          [this, gen](const QHostInfo &info) {
                              onServiceResolved(gen, info);
                          });
}

void IpGeoLookup::startGeoRequest(const QString &ip, int gen)
{
    if (!m_busy || gen != m_generation)
        return;

    QNetworkRequest req{serviceUrl(m_serviceIpv4, ip)};
    // 证书按域名校验、Host 头保持域名：Cloudflare 只认域名，IP 会 403。
    req.setPeerVerifyName(QStringLiteral("ipwho.is"));
    req.setRawHeader(QByteArrayLiteral("Host"), QByteArrayLiteral("ipwho.is"));
    // HTTP/2 的 :authority 用的是 URL 里的 IP，会绕过 Host 头导致 403；
    // 实测 HTTP/1.1 + Host 头返回 200。
    req.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    m_reply = m_net->get(req);
    connect(m_reply, &QNetworkReply::finished, this, [this, gen] {
        onReplyFinished(gen);
    });
}

void IpGeoLookup::onReplyFinished(int gen)
{
    if (!m_busy || gen != m_generation || m_reply == nullptr)
        return;

    QNetworkReply *reply = m_reply;
    m_reply = nullptr;
    const QByteArray body = reply->readAll();
    const QNetworkReply::NetworkError err = reply->error();
    const QString errText = reply->errorString();
    const QVariant httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
    reply->deleteLater();

    if (err != QNetworkReply::NoError) {
        failWith(QStringLiteral("地理查询失败：%1").arg(errText));
        return;
    }
    if (httpStatus.isValid() && httpStatus.toInt() != 200) {
        failWith(QStringLiteral("地理查询失败（HTTP %1）").arg(httpStatus.toInt()));
        return;
    }

    onBodyReceived(body, gen);
}

void IpGeoLookup::onBodyReceived(const QByteArray &body, int gen)
{
    if (!m_busy || gen != m_generation)
        return;

    const GeoInfo info = parseIpWho(body, m_pendingIp);
    if (!info.ok) {
        failWith(info.error);
        return;
    }

    // 只缓存成功结果：失败可能是限流 / 临时网络问题，缓存住会让重试永无意义。
    m_cache.insert(info.ip, info);
    deliver(info);
}

void IpGeoLookup::deliver(const GeoInfo &info)
{
    if (m_timeout != nullptr)
        m_timeout->stop();
    m_busy = false;
    m_pendingIp.clear();
    emit finished(info);
}

void IpGeoLookup::failWith(const QString &reason)
{
    if (!m_busy)
        return;
    GeoInfo info;
    info.ok = false;
    info.error = reason.isEmpty() ? QStringLiteral("地理查询失败") : reason;
    deliver(info);
}

void IpGeoLookup::cancel()
{
    if (m_timeout != nullptr)
        m_timeout->stop();
    abortReply();
    m_busy = false;
    m_pendingIp.clear();
    // 让在途的 DNS / 网络 / 排队回调全部失效。
    ++m_generation;
}

void IpGeoLookup::abortReply()
{
    if (m_reply == nullptr)
        return;
    // 先断信号再 abort：abort 期间可能再发一次 finished，
    // 那会让已经收敛的查询被二次处理（一次查询弹两条结果）。
    m_reply->disconnect(this);
    m_reply->abort();
    m_reply->deleteLater();
    m_reply = nullptr;
}
