#pragma once
//
// IP geolocation lookup with online and offline fallbacks.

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
        QString error;
    };

    static constexpr int kTimeoutMs = 4500;
    static constexpr int kExitTimeoutMs = 12000;

    explicit IpGeoLookup(QObject *parent = nullptr);
    ~IpGeoLookup() override;

    void lookup(const QString &ipOrHost);
    // Queries the service root (no target) through the configured proxy to
    // discover the current exit IP and its geolocation.
    void lookupExit();
    void setSocksProxy(const QString &host, quint16 port);
    bool hasSocksProxy() const { return m_proxyPort != 0; }
    void cancel();
    bool isBusy() const { return m_busy; }

    QString toolSource() const;

    static GeoInfo parseIpWho(const QByteArray &body, const QString &requestedIp);

    static QUrl serviceUrl(const QString &serviceIpv4, const QString &targetIp);

    void setResponseForTest(const QByteArray &body);
    void clearResponseForTest();

signals:
    void finished(const IpGeoLookup::GeoInfo &info);

private:
    void onHostResolved(int gen, const QHostInfo &info);
    void onServiceResolved(int gen, const QHostInfo &info);
    void requestGeo(const QString &ip, int gen);
    void startGeoRequest(const QString &ip, int gen);
    void startGeoRequestUrl(const QUrl &url, int gen);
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

    QString m_serviceIpv4;
    QString m_proxyHost;
    quint16 m_proxyPort = 0;

    QHash<QString, GeoInfo> m_cache;

    QByteArray m_testResponse;
    bool m_hasTestResponse = false;
};

Q_DECLARE_METATYPE(IpGeoLookup::GeoInfo)
