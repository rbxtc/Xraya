#pragma once
//
// Persistent application settings backed by the JSON store.

#include <QJsonObject>
#include <QString>

// Application-wide settings cached in memory and persisted to settings.json.
class Settings
{
public:
    // Heuristic uses node names, Offline uses the bundled GeoIP database and
    // Online performs a network lookup.
    enum class GeoMode { Heuristic, Offline, Online };

    static constexpr int kDefaultSocksPort = 10808;
    static constexpr int kDefaultHttpPort = 10809;
    static constexpr int kDefaultApiPort = 10085;

    static Settings &instance();

    bool load();
    bool save();

    void resetToDefaults();

    QString corePath() const;
    void setCorePath(const QString &path);
    QString coreVersion() const;
    void setCoreVersion(const QString &version);

    int socksPort() const;
    void setSocksPort(int port);
    int httpPort() const;
    void setHttpPort(int port);
    int apiPort() const;
    void setApiPort(int port);

    GeoMode geoMode() const;
    void setGeoMode(GeoMode mode);
    bool allowNetworkGeo() const;
    void setAllowNetworkGeo(bool allowed);
    bool geoQueryConsented() const;
    void setGeoQueryConsented(bool consented);
    QString geoipCsvPath() const;
    void setGeoipCsvPath(const QString &path);

    double mapOpacity() const;      // 0.0..1.0
    void setMapOpacity(double value);
    double uiOpacity() const;       // 0.0..1.0
    void setUiOpacity(double value);
    QString wallpaperPath() const;
    void setWallpaperPath(const QString &path);

    // 0 = rule-based, 1 = global proxy, 2 = direct.
    int routingMode() const;
    void setRoutingMode(int mode);
    bool allowLan() const;
    void setAllowLan(bool enabled);
    bool dnsEnabled() const;
    void setDnsEnabled(bool enabled);
    QString dnsRemote() const;
    void setDnsRemote(const QString &server);
    QString dnsDirect() const;
    void setDnsDirect(const QString &server);
    bool muxEnabled() const;
    void setMuxEnabled(bool enabled);
    bool allowInsecure() const;
    void setAllowInsecure(bool enabled);

    bool systemProxyAuto() const;
    void setSystemProxyAuto(bool enabled);
    int dnsStrategy() const;
    void setDnsStrategy(int strategy);
    bool adBlockEnabled() const;
    void setAdBlockEnabled(bool enabled);
    QString systemProxyBypass() const;
    void setSystemProxyBypass(const QString &bypass);
    bool closeToTray() const;
    void setCloseToTray(bool enabled);
    bool autoConnectLast() const;
    void setAutoConnectLast(bool enabled);
    bool autostartEnabled() const;
    void setAutostartEnabled(bool enabled);
    int subscriptionFetchMode() const;
    void setSubscriptionFetchMode(int mode);
    bool startMinimized() const;
    void setStartMinimized(bool enabled);
    bool exitIpLookup() const;
    void setExitIpLookup(bool enabled);

    QString realDelayUrl() const;
    void setRealDelayUrl(const QString &url);
    int realDelayTimeoutMs() const;
    void setRealDelayTimeoutMs(int ms);
    int realDelayConcurrency() const;
    void setRealDelayConcurrency(int concurrency);

    bool statsEnabled() const;
    void setStatsEnabled(bool enabled);
    QString lastProfileId() const;
    void setLastProfileId(const QString &id);
    bool onboardingDone() const;
    void setOnboardingDone(bool done);

    void loadFromQSettings();
    void saveToQSettings() const;

    QJsonObject toJson() const;
    void fromJson(const QJsonObject &object);

    static bool isValidPort(int port);
    static int clampPort(int port);

    static QString geoModeToKey(GeoMode mode);              // heuristic/offline/online
    static GeoMode geoModeFromKey(const QString &key);

private:
    Settings();

    QString m_corePath;
    QString m_coreVersion;
    int m_socksPort = kDefaultSocksPort;
    int m_httpPort = kDefaultHttpPort;
    int m_apiPort = kDefaultApiPort;
    GeoMode m_geoMode = GeoMode::Offline;
    bool m_geoQueryConsented = false;
    QString m_geoipCsvPath;
    double m_mapOpacity = 1.0;
    double m_uiOpacity = 1.0;
    QString m_wallpaperPath;
    bool m_statsEnabled = true;
    QString m_lastProfileId;
    bool m_onboardingDone = false;

    int m_routingMode = 0;
    bool m_allowLan = false;
    bool m_dnsEnabled = false;
    QString m_dnsRemote = QStringLiteral("https://1.1.1.1/dns-query");
    QString m_dnsDirect = QStringLiteral("223.5.5.5");
    bool m_muxEnabled = false;
    bool m_allowInsecure = false;

    bool m_systemProxyAuto = false;
    QString m_systemProxyBypass =
        QStringLiteral("localhost,127.0.0.0/8,10.0.0.0/8,172.16.0.0/12,192.168.0.0/16,::1");
    bool m_closeToTray = false;
    bool m_autoConnectLast = false;
    bool m_autostartEnabled = false;
    bool m_startMinimized = false;
    bool m_exitIpLookup = true;
    int m_subscriptionFetchMode = 2;

    int m_dnsStrategy = 1;
    bool m_adBlockEnabled = false;

    QString m_realDelayUrl = QStringLiteral("https://www.gstatic.com/generate_204");
    int m_realDelayTimeoutMs = 8000;
    int m_realDelayConcurrency = 8;
};
