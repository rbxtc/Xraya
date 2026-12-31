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
constexpr const char *kIpv4Echo = "https://ipv4.icanhazip.com";
constexpr const char *kIpInfoUrl = "https://ipinfo.io/json";
constexpr qint64 kMaxResponseBytes = 256 * 1024;

QNetworkReply *getBounded(QNetworkAccessManager *network, const QNetworkRequest &request)
{
    QNetworkReply *reply = network->get(request);
    QObject::connect(reply, &QNetworkReply::downloadProgress, reply,
                     [reply](qint64 received, qint64) {
                         if (received > kMaxResponseBytes
                             && !reply->property("tooLarge").toBool()) {
                             reply->setProperty("tooLarge", true);
                             reply->abort();
                         }
                     });
    return reply;
}

QByteArray boundedBody(QNetworkReply *reply)
{
    const QByteArray body = reply->readAll();
    if (reply->property("tooLarge").toBool() || body.size() > kMaxResponseBytes)
        return QByteArray();
    return body;
}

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

bool parseIpWho(const QByteArray &body, UserLocation::Sample *out, QString *ipOut)
{
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (!doc.isObject())
        return false;
    const QJsonObject o = doc.object();
    if (!o.value(QStringLiteral("success")).toBool(false))
        return false;

    if (!o.value(QStringLiteral("latitude")).isDouble()
        || !o.value(QStringLiteral("longitude")).isDouble()) {
        return false;
    }
    const double lat = o.value(QStringLiteral("latitude")).toDouble();
    const double lon = o.value(QStringLiteral("longitude")).toDouble();
    if (lat == 0.0 && lon == 0.0)
        return false;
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
    m_net = new QNetworkAccessManager(this);
}

UserLocation::~UserLocation()
{
    cancel();
}

UserLocation::Precision UserLocation::classify(const Sample &v4, const Sample &v6)
{
    if (v4.ok && v6.ok) {
        const bool bothHaveCountry = !v4.country.isEmpty() && !v6.country.isEmpty();
        if (bothHaveCountry && v4.country != v6.country)
            return Precision::Conflict;
    }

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
    ++m_inFlight;
    const int gen = m_generation;
    QNetworkRequest req{QUrl(QString::fromLatin1(kIpv4Echo))};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    m_reply = getBounded(m_net, req);

    connect(m_reply, &QNetworkReply::finished, this, [this, gen] {
        if (gen != m_generation)
            return;
        --m_inFlight;
        QNetworkReply *r = m_reply;
        m_reply = nullptr;
        const QByteArray body = boundedBody(r);
        r->deleteLater();

        m_v4Ip = QString::fromUtf8(body).trimmed();
        stepGeolocateV4();
    });
}

void UserLocation::stepGeolocateV4()
{
    if (m_v4Ip.isEmpty()) {
        stepGeolocateV6();
        return;
    }

    ++m_inFlight;
    const int gen = m_generation;
    const QUrl url(QString::fromLatin1(kIpWhoBase) + m_v4Ip);
    QNetworkRequest req{url};
    m_reply = getBounded(m_net, req);

    connect(m_reply, &QNetworkReply::finished, this, [this, gen] {
        if (gen != m_generation)
            return;
        --m_inFlight;
        QNetworkReply *r = m_reply;
        m_reply = nullptr;
        const QByteArray body = boundedBody(r);
        r->deleteLater();

        QString returnedIp;
        if (parseIpWho(body, &m_v4, &returnedIp)) {
            if (returnedIp != m_v4Ip) {
                m_v4 = Sample{};
            }
        }
        stepGeolocateV6();
    });
}

void UserLocation::stepGeolocateV6()
{
    ++m_inFlight;
    const int gen = m_generation;
    QNetworkRequest req{QUrl(QString::fromLatin1(kIpWhoBase))};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    m_reply = getBounded(m_net, req);

    connect(m_reply, &QNetworkReply::finished, this, [this, gen] {
        if (gen != m_generation)
            return;
        --m_inFlight;
        QNetworkReply *r = m_reply;
        m_reply = nullptr;
        const QByteArray body = boundedBody(r);
        r->deleteLater();

        QString returnedIp;
        if (parseIpWho(body, &m_v6, &returnedIp)) {
            if (returnedIp.isEmpty())
                m_v6 = Sample{};
        }
        finishWith(classify(m_v4, m_v6));
    });
}

void UserLocation::startIpinfoFallback()
{
    m_fallbackTried = true;

    if (m_reply != nullptr) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    m_inFlight = 0;

    if (m_budget != nullptr)
        m_budget->start(kTotalBudgetMs);

    ++m_inFlight;
    const int gen = m_generation;
    QNetworkRequest req{QUrl(QString::fromLatin1(kIpInfoUrl))};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    m_reply = getBounded(m_net, req);

    connect(m_reply, &QNetworkReply::finished, this, [this, gen] {
        if (gen != m_generation)
            return;
        --m_inFlight;
        QNetworkReply *r = m_reply;
        m_reply = nullptr;
        const QByteArray body = boundedBody(r);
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
            finishWith(Precision::Failed);
        }
    });
}

void UserLocation::finishWith(Precision p)
{
    if (p == Precision::Failed && !m_fallbackTried) {
        startIpinfoFallback();
        return;
    }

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

    const bool useV6 = m_v6.ok;
    const Sample &win = useV6 ? m_v6 : m_v4;
    if (win.ok && p != Precision::Conflict) {
        m_coord = QPointF(win.lon, win.lat);
        m_city = win.city;
        m_country = win.country;
        if (!win.ip.isEmpty()) {
            m_family = win.ip.contains(QLatin1Char(':')) ? QStringLiteral("v6")
                                                         : QStringLiteral("v4");
        } else {
            m_family = useV6 ? QStringLiteral("v6") : QStringLiteral("v4");
        }
        QString pub = useV6 ? m_v4Ip : win.ip;
        if (pub.isEmpty())
            pub = win.ip;
        m_publicIp = pub;
    } else {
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
    ++m_generation;
}
