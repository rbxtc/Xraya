#pragma once
//
// Approximate user location detection for the local end of the map route.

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

    enum class Precision {
        Unknown,
        Precise,
        Coarse,
        Conflict,
        Failed,
    };
    Q_ENUM(Precision)

    static constexpr int kTimeoutMs = 2000;
    static constexpr int kTotalBudgetMs = 4000;

    void query();
    void cancel();
    bool isBusy() const { return m_inFlight > 0; }

    QPointF coordinate() const { return m_coord; }
    QString cityName() const { return m_city; }
    QString countryCode() const { return m_country; }
    Precision precision() const { return m_precision; }
    QString familyLabel() const { return m_family; }
    QString publicIp() const { return m_publicIp; }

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

    static bool parseIpInfo(const QByteArray &body, Sample *out, QString *ipOut);

signals:
    void resolved(UserLocation::Precision precision);

private:
    void stepFetchV4Ip();
    void stepGeolocateV4();
    void stepGeolocateV6();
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
    int m_generation = 0;

    Sample m_v4;
    Sample m_v6;
    QString m_v4Ip;
    QString m_publicIp;

    QPointF m_coord;
    QString m_city;
    QString m_country;
    QString m_family;
    Precision m_precision = Precision::Unknown;
    bool m_fallbackTried = false;
};
