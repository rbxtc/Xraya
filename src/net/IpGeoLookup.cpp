#include "IpGeoLookup.h"

#include <QAbstractSocket>
#include <QHostAddress>
#include <QHostInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>
#include <QVariant>

#include <cmath>

namespace {

constexpr qint64 kMaxGeoResponseBytes = 256 * 1024;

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
    qRegisterMetaType<IpGeoLookup::GeoInfo>("IpGeoLookup::GeoInfo");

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
    return QUrl(QStringLiteral("https://%1/%2").arg(serviceIpv4, targetIp));
}

void IpGeoLookup::setSocksProxy(const QString &host, quint16 port)
{
    m_proxyHost = host.trimmed();
    m_proxyPort = port;
    if (m_net == nullptr)
        return;
    if (m_proxyHost.isEmpty() || m_proxyPort == 0) {
        m_net->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
        return;
    }
    QNetworkProxy proxy(QNetworkProxy::Socks5Proxy);
    proxy.setHostName(m_proxyHost);
    proxy.setPort(m_proxyPort);
    m_net->setProxy(proxy);
}

void IpGeoLookup::lookupExit()
{
    cancel();

    m_busy = true;
    const int gen = ++m_generation;
    m_pendingIp.clear();
    // The first proxied lookup may need a cold XHTTP/TLS handshake.
    m_timeout->start(kExitTimeoutMs);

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

    if (m_proxyPort != 0) {
        startGeoRequestUrl(QUrl(QStringLiteral("https://ipwho.is/")), gen);
        return;
    }

    if (!m_serviceIpv4.isEmpty()) {
        startGeoRequest(QString(), gen);
        return;
    }

    QHostInfo::lookupHost(QStringLiteral("ipwho.is"), this,
                          [this, gen](const QHostInfo &info) {
                              onServiceResolved(gen, info);
                          });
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
        requestGeo(literal.toString(), gen);
        return;
    }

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

    if (m_proxyPort != 0) {
        QUrl url(QStringLiteral("https://ipwho.is/"));
        url.setPath(QStringLiteral("/") + ip);
        startGeoRequestUrl(url, gen);
        return;
    }

    if (!m_serviceIpv4.isEmpty()) {
        startGeoRequest(ip, gen);
        return;
    }

    QHostInfo::lookupHost(QStringLiteral("ipwho.is"), this,
                          [this, gen](const QHostInfo &info) {
                              onServiceResolved(gen, info);
                          });
}

void IpGeoLookup::startGeoRequest(const QString &ip, int gen)
{
    if (!m_busy || gen != m_generation)
        return;

    QUrl url = serviceUrl(m_serviceIpv4, ip);
    if (m_proxyPort != 0) {
        url = QUrl(QStringLiteral("https://ipwho.is/"));
        if (!ip.isEmpty())
            url.setPath(QStringLiteral("/") + ip);
        startGeoRequestUrl(url, gen);
        return;
    }

    QNetworkRequest req{url};
    req.setPeerVerifyName(QStringLiteral("ipwho.is"));
    req.setRawHeader(QByteArrayLiteral("Host"), QByteArrayLiteral("ipwho.is"));
    req.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    m_reply = m_net->get(req);
    connect(m_reply, &QNetworkReply::downloadProgress, this,
            [reply = m_reply](qint64 received, qint64) {
                if (received > kMaxGeoResponseBytes
                    && !reply->property("geoTooLarge").toBool()) {
                    reply->setProperty("geoTooLarge", true);
                    reply->abort();
                }
            });
    connect(m_reply, &QNetworkReply::finished, this, [this, gen] {
        onReplyFinished(gen);
    });
}

void IpGeoLookup::startGeoRequestUrl(const QUrl &url, int gen)
{
    if (!m_busy || gen != m_generation)
        return;

    QNetworkRequest req{url};
    req.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    m_reply = m_net->get(req);
    connect(m_reply, &QNetworkReply::downloadProgress, this,
            [reply = m_reply](qint64 received, qint64) {
                if (received > kMaxGeoResponseBytes
                    && !reply->property("geoTooLarge").toBool()) {
                    reply->setProperty("geoTooLarge", true);
                    reply->abort();
                }
            });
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
    const bool tooLarge = reply->property("geoTooLarge").toBool()
                          || body.size() > kMaxGeoResponseBytes;
    const QNetworkReply::NetworkError err = reply->error();
    const QString errText = reply->errorString();
    const QVariant httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
    reply->deleteLater();

    if (tooLarge) {
        failWith(QStringLiteral("地理查询响应超过大小上限"));
        return;
    }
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
    if (body.size() > kMaxGeoResponseBytes) {
        failWith(QStringLiteral("地理查询响应超过大小上限"));
        return;
    }

    const GeoInfo info = parseIpWho(body, m_pendingIp);
    if (!info.ok) {
        failWith(info.error);
        return;
    }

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
    ++m_generation;
}

void IpGeoLookup::abortReply()
{
    if (m_reply == nullptr)
        return;
    m_reply->disconnect(this);
    m_reply->abort();
    m_reply->deleteLater();
    m_reply = nullptr;
}
