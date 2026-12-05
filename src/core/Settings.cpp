#include "core/Settings.h"

#include "support/JsonStore.h"
#include "support/Paths.h"

#include <QJsonValue>
#include <QSettings>

namespace {

[[maybe_unused]] constexpr const char *kUiGroup = "ui";
constexpr const char *kKeyMapOpacity = "ui/mapOpacity";
constexpr const char *kKeyUiOpacity = "ui/uiOpacity";
constexpr const char *kKeyWallpaper = "ui/wallpaperPath";

int toPercent(double ratio)
{
    const double clamped = qBound(0.0, ratio, 1.0);
    return static_cast<int>(clamped * 100.0 + 0.5);
}

double fromPercent(int percent)
{
    return qBound(0, percent, 100) / 100.0;
}

QSettings makeUiSettings()
{
    return QSettings(QStringLiteral("Xraya"), QStringLiteral("Xraya"));
}

} // namespace

Settings::Settings() = default;

Settings &Settings::instance()
{
    static Settings s_instance;
    static bool s_loaded = false;
    if (!s_loaded) {
        s_loaded = true;
        s_instance.load();
        s_instance.loadFromQSettings();
    }
    return s_instance;
}

bool Settings::isValidPort(int port)
{
    return port >= 1 && port <= 65535;
}

int Settings::clampPort(int port)
{
    return qBound(1, port, 65535);
}

QString Settings::geoModeToKey(GeoMode mode)
{
    switch (mode) {
    case GeoMode::Heuristic:
        return QStringLiteral("heuristic");
    case GeoMode::Offline:
        return QStringLiteral("offline");
    case GeoMode::Online:
        return QStringLiteral("online");
    }
    return QStringLiteral("offline");
}

Settings::GeoMode Settings::geoModeFromKey(const QString &key)
{
    const QString k = key.trimmed().toLower();
    if (k == QLatin1String("heuristic")) {
        return GeoMode::Heuristic;
    }
    if (k == QLatin1String("online")) {
        return GeoMode::Online;
    }
    if (k == QLatin1String("offline")) {
        return GeoMode::Offline;
    }
    return GeoMode::Heuristic;
}

void Settings::resetToDefaults()
{
    m_corePath.clear();
    m_coreVersion.clear();
    m_socksPort = kDefaultSocksPort;
    m_httpPort = kDefaultHttpPort;
    m_apiPort = kDefaultApiPort;
    m_geoMode = GeoMode::Offline;
    m_geoQueryConsented = false;
    m_geoipCsvPath.clear();
    m_mapOpacity = 1.0;
    m_uiOpacity = 1.0;
    m_wallpaperPath.clear();
    m_statsEnabled = true;
    m_lastProfileId.clear();
    m_onboardingDone = false;

    m_routingMode = 0;
    m_allowLan = false;
    m_dnsEnabled = false;
    m_dnsRemote = QStringLiteral("https://1.1.1.1/dns-query");
    m_dnsDirect = QStringLiteral("223.5.5.5");
    m_muxEnabled = false;
    m_allowInsecure = false;
    m_systemProxyAuto = false;
    m_systemProxyBypass =
        QStringLiteral("localhost,127.0.0.0/8,10.0.0.0/8,172.16.0.0/12,192.168.0.0/16,::1");
    m_closeToTray = false;
    m_autoConnectLast = false;
    m_autostartEnabled = false;
    m_startMinimized = false;
    m_exitIpLookup = true;
    m_subscriptionFetchMode = 2;
    m_dnsStrategy = 1;
    m_adBlockEnabled = false;
    m_realDelayUrl = QStringLiteral("https://www.gstatic.com/generate_204");
    m_realDelayTimeoutMs = 8000;
    m_realDelayConcurrency = 8;
}

bool Settings::load()
{
    resetToDefaults();

    const QString path = Paths::settingsFile();
    auto result = JsonStore::readObject(path);
    if (!result) {
        return false;
    }

    fromJson(*result);
    return true;
}

bool Settings::save()
{
    auto result = JsonStore::writeObject(Paths::settingsFile(), toJson());
    return static_cast<bool>(result);
}

QJsonObject Settings::toJson() const
{
    QJsonObject o;

    o.insert(QStringLiteral("schemaVersion"), 1);

    o.insert(QStringLiteral("corePath"), m_corePath);
    o.insert(QStringLiteral("coreVersion"), m_coreVersion);

    o.insert(QStringLiteral("socksPort"), m_socksPort);
    o.insert(QStringLiteral("httpPort"), m_httpPort);
    o.insert(QStringLiteral("apiPort"), m_apiPort);

    o.insert(QStringLiteral("geoMode"), geoModeToKey(m_geoMode));
    o.insert(QStringLiteral("geoQueryConsented"), m_geoQueryConsented);
    o.insert(QStringLiteral("geoipCsvPath"), m_geoipCsvPath);

    o.insert(QStringLiteral("statsEnabled"), m_statsEnabled);
    o.insert(QStringLiteral("lastProfileId"), m_lastProfileId);
    o.insert(QStringLiteral("onboardingDone"), m_onboardingDone);

    o.insert(QStringLiteral("routingMode"), m_routingMode);
    o.insert(QStringLiteral("allowLan"), m_allowLan);
    o.insert(QStringLiteral("dnsEnabled"), m_dnsEnabled);
    o.insert(QStringLiteral("dnsRemote"), m_dnsRemote);
    o.insert(QStringLiteral("dnsDirect"), m_dnsDirect);
    o.insert(QStringLiteral("muxEnabled"), m_muxEnabled);
    o.insert(QStringLiteral("allowInsecure"), m_allowInsecure);
    o.insert(QStringLiteral("systemProxyAuto"), m_systemProxyAuto);
    o.insert(QStringLiteral("systemProxyBypass"), m_systemProxyBypass);
    o.insert(QStringLiteral("closeToTray"), m_closeToTray);
    o.insert(QStringLiteral("autoConnectLast"), m_autoConnectLast);
    o.insert(QStringLiteral("autostartEnabled"), m_autostartEnabled);
    o.insert(QStringLiteral("startMinimized"), m_startMinimized);
    o.insert(QStringLiteral("exitIpLookup"), m_exitIpLookup);
    o.insert(QStringLiteral("subscriptionFetchMode"), m_subscriptionFetchMode);
    o.insert(QStringLiteral("dnsStrategy"), m_dnsStrategy);
    o.insert(QStringLiteral("adBlockEnabled"), m_adBlockEnabled);
    o.insert(QStringLiteral("realDelayUrl"), m_realDelayUrl);
    o.insert(QStringLiteral("realDelayTimeoutMs"), m_realDelayTimeoutMs);
    o.insert(QStringLiteral("realDelayConcurrency"), m_realDelayConcurrency);

    o.insert(QStringLiteral("mapOpacity"), m_mapOpacity);
    o.insert(QStringLiteral("uiOpacity"), m_uiOpacity);
    o.insert(QStringLiteral("wallpaperPath"), m_wallpaperPath);

    return o;
}

void Settings::fromJson(const QJsonObject &o)
{
    if (o.contains(QStringLiteral("corePath")) && o.value(QStringLiteral("corePath")).isString()) {
        m_corePath = o.value(QStringLiteral("corePath")).toString();
    }
    if (o.contains(QStringLiteral("coreVersion"))
        && o.value(QStringLiteral("coreVersion")).isString()) {
        m_coreVersion = o.value(QStringLiteral("coreVersion")).toString();
    }

    if (o.value(QStringLiteral("socksPort")).isDouble()) {
        m_socksPort = clampPort(o.value(QStringLiteral("socksPort")).toInt(kDefaultSocksPort));
    }
    if (o.value(QStringLiteral("httpPort")).isDouble()) {
        m_httpPort = clampPort(o.value(QStringLiteral("httpPort")).toInt(kDefaultHttpPort));
    }
    if (o.value(QStringLiteral("apiPort")).isDouble()) {
        m_apiPort = clampPort(o.value(QStringLiteral("apiPort")).toInt(kDefaultApiPort));
    }

    if (o.contains(QStringLiteral("geoMode")) && o.value(QStringLiteral("geoMode")).isString()) {
        m_geoMode = geoModeFromKey(o.value(QStringLiteral("geoMode")).toString());
    }
    if (o.value(QStringLiteral("geoQueryConsented")).isBool()) {
        m_geoQueryConsented = o.value(QStringLiteral("geoQueryConsented")).toBool();
    }
    if (o.contains(QStringLiteral("geoipCsvPath"))
        && o.value(QStringLiteral("geoipCsvPath")).isString()) {
        m_geoipCsvPath = o.value(QStringLiteral("geoipCsvPath")).toString();
    }

    if (o.value(QStringLiteral("statsEnabled")).isBool()) {
        m_statsEnabled = o.value(QStringLiteral("statsEnabled")).toBool();
    }
    if (o.contains(QStringLiteral("lastProfileId"))
        && o.value(QStringLiteral("lastProfileId")).isString()) {
        m_lastProfileId = o.value(QStringLiteral("lastProfileId")).toString();
    }
    if (o.value(QStringLiteral("onboardingDone")).isBool()) {
        m_onboardingDone = o.value(QStringLiteral("onboardingDone")).toBool();
    }

    if (o.value(QStringLiteral("routingMode")).isDouble()) {
        m_routingMode = qBound(0, o.value(QStringLiteral("routingMode")).toInt(), 3);
    }
    auto readBool = [&o](const char *key, bool *target) {
        const QJsonValue value = o.value(QString::fromLatin1(key));
        if (value.isBool())
            *target = value.toBool();
    };
    readBool("allowLan", &m_allowLan);
    readBool("dnsEnabled", &m_dnsEnabled);
    readBool("muxEnabled", &m_muxEnabled);
    readBool("allowInsecure", &m_allowInsecure);
    readBool("systemProxyAuto", &m_systemProxyAuto);
    readBool("closeToTray", &m_closeToTray);
    readBool("autoConnectLast", &m_autoConnectLast);
    readBool("autostartEnabled", &m_autostartEnabled);
    readBool("startMinimized", &m_startMinimized);
    readBool("exitIpLookup", &m_exitIpLookup);
    readBool("adBlockEnabled", &m_adBlockEnabled);
    auto readString = [&o](const char *key, QString *target) {
        const QJsonValue value = o.value(QString::fromLatin1(key));
        if (value.isString())
            *target = value.toString();
    };
    readString("dnsRemote", &m_dnsRemote);
    readString("dnsDirect", &m_dnsDirect);
    readString("systemProxyBypass", &m_systemProxyBypass);
    readString("realDelayUrl", &m_realDelayUrl);
    if (o.value(QStringLiteral("subscriptionFetchMode")).isDouble()) {
        m_subscriptionFetchMode =
            qBound(0, o.value(QStringLiteral("subscriptionFetchMode")).toInt(), 2);
    }
    if (o.value(QStringLiteral("realDelayTimeoutMs")).isDouble()) {
        m_realDelayTimeoutMs =
            qBound(1000, o.value(QStringLiteral("realDelayTimeoutMs")).toInt(), 60000);
    }
    if (o.value(QStringLiteral("realDelayConcurrency")).isDouble()) {
        m_realDelayConcurrency =
            qBound(1, o.value(QStringLiteral("realDelayConcurrency")).toInt(), 32);
    }
    if (o.value(QStringLiteral("dnsStrategy")).isDouble()) {
        m_dnsStrategy = qBound(0, o.value(QStringLiteral("dnsStrategy")).toInt(), 2);
    }

    if (o.value(QStringLiteral("mapOpacity")).isDouble()) {
        m_mapOpacity = qBound(0.0, o.value(QStringLiteral("mapOpacity")).toDouble(), 1.0);
    }
    if (o.value(QStringLiteral("uiOpacity")).isDouble()) {
        m_uiOpacity = qBound(0.0, o.value(QStringLiteral("uiOpacity")).toDouble(), 1.0);
    }
    if (o.contains(QStringLiteral("wallpaperPath"))
        && o.value(QStringLiteral("wallpaperPath")).isString()) {
        m_wallpaperPath = o.value(QStringLiteral("wallpaperPath")).toString();
    }
}

void Settings::loadFromQSettings()
{
    QSettings ui = makeUiSettings();

    if (ui.contains(QString::fromLatin1(kKeyMapOpacity))) {
        m_mapOpacity = fromPercent(ui.value(QString::fromLatin1(kKeyMapOpacity), 100).toInt());
    }
    if (ui.contains(QString::fromLatin1(kKeyUiOpacity))) {
        m_uiOpacity = fromPercent(ui.value(QString::fromLatin1(kKeyUiOpacity), 100).toInt());
    }
    if (ui.contains(QString::fromLatin1(kKeyWallpaper))) {
        m_wallpaperPath = ui.value(QString::fromLatin1(kKeyWallpaper)).toString();
    }
}

void Settings::saveToQSettings() const
{
    QSettings ui = makeUiSettings();
    ui.setValue(QString::fromLatin1(kKeyMapOpacity), toPercent(m_mapOpacity));
    ui.setValue(QString::fromLatin1(kKeyUiOpacity), toPercent(m_uiOpacity));
    ui.setValue(QString::fromLatin1(kKeyWallpaper), m_wallpaperPath);
    ui.sync();
}

// getter / setter

QString Settings::corePath() const
{
    return m_corePath;
}

void Settings::setCorePath(const QString &path)
{
    m_corePath = path;
}

QString Settings::coreVersion() const
{
    return m_coreVersion;
}

void Settings::setCoreVersion(const QString &version)
{
    m_coreVersion = version;
}

int Settings::socksPort() const
{
    return m_socksPort;
}

void Settings::setSocksPort(int port)
{
    m_socksPort = clampPort(port);
}

int Settings::httpPort() const
{
    return m_httpPort;
}

void Settings::setHttpPort(int port)
{
    m_httpPort = clampPort(port);
}

int Settings::apiPort() const
{
    return m_apiPort;
}

void Settings::setApiPort(int port)
{
    m_apiPort = clampPort(port);
}

Settings::GeoMode Settings::geoMode() const
{
    return m_geoMode;
}

void Settings::setGeoMode(GeoMode mode)
{
    m_geoMode = mode;
}

bool Settings::allowNetworkGeo() const
{
    return m_geoQueryConsented;
}

void Settings::setAllowNetworkGeo(bool allowed)
{
    m_geoQueryConsented = allowed;
}

bool Settings::geoQueryConsented() const
{
    return m_geoQueryConsented;
}

void Settings::setGeoQueryConsented(bool consented)
{
    m_geoQueryConsented = consented;
}

QString Settings::geoipCsvPath() const
{
    return m_geoipCsvPath;
}

void Settings::setGeoipCsvPath(const QString &path)
{
    m_geoipCsvPath = path;
}

double Settings::mapOpacity() const
{
    return m_mapOpacity;
}

void Settings::setMapOpacity(double value)
{
    m_mapOpacity = qBound(0.0, value, 1.0);
}

double Settings::uiOpacity() const
{
    return m_uiOpacity;
}

void Settings::setUiOpacity(double value)
{
    m_uiOpacity = qBound(0.0, value, 1.0);
}

QString Settings::wallpaperPath() const
{
    return m_wallpaperPath;
}

void Settings::setWallpaperPath(const QString &path)
{
    m_wallpaperPath = path;
}

bool Settings::statsEnabled() const
{
    return m_statsEnabled;
}

void Settings::setStatsEnabled(bool enabled)
{
    m_statsEnabled = enabled;
}

QString Settings::lastProfileId() const
{
    return m_lastProfileId;
}

void Settings::setLastProfileId(const QString &id)
{
    m_lastProfileId = id;
}

bool Settings::onboardingDone() const
{
    return m_onboardingDone;
}

void Settings::setOnboardingDone(bool done)
{
    m_onboardingDone = done;
}

int Settings::routingMode() const { return m_routingMode; }
void Settings::setRoutingMode(int mode) { m_routingMode = qBound(0, mode, 3); }
bool Settings::allowLan() const { return m_allowLan; }
void Settings::setAllowLan(bool enabled) { m_allowLan = enabled; }
bool Settings::dnsEnabled() const { return m_dnsEnabled; }
void Settings::setDnsEnabled(bool enabled) { m_dnsEnabled = enabled; }
QString Settings::dnsRemote() const { return m_dnsRemote; }
void Settings::setDnsRemote(const QString &server) { m_dnsRemote = server.trimmed(); }
QString Settings::dnsDirect() const { return m_dnsDirect; }
void Settings::setDnsDirect(const QString &server) { m_dnsDirect = server.trimmed(); }
bool Settings::muxEnabled() const { return m_muxEnabled; }
void Settings::setMuxEnabled(bool enabled) { m_muxEnabled = enabled; }
bool Settings::allowInsecure() const { return m_allowInsecure; }
void Settings::setAllowInsecure(bool enabled) { m_allowInsecure = enabled; }

bool Settings::systemProxyAuto() const { return m_systemProxyAuto; }
void Settings::setSystemProxyAuto(bool enabled) { m_systemProxyAuto = enabled; }
QString Settings::systemProxyBypass() const { return m_systemProxyBypass; }
void Settings::setSystemProxyBypass(const QString &bypass) { m_systemProxyBypass = bypass; }
bool Settings::closeToTray() const { return m_closeToTray; }
void Settings::setCloseToTray(bool enabled) { m_closeToTray = enabled; }
bool Settings::autoConnectLast() const { return m_autoConnectLast; }
void Settings::setAutoConnectLast(bool enabled) { m_autoConnectLast = enabled; }
bool Settings::autostartEnabled() const { return m_autostartEnabled; }
void Settings::setAutostartEnabled(bool enabled) { m_autostartEnabled = enabled; }
bool Settings::startMinimized() const { return m_startMinimized; }
void Settings::setStartMinimized(bool enabled) { m_startMinimized = enabled; }
bool Settings::exitIpLookup() const { return m_exitIpLookup; }
void Settings::setExitIpLookup(bool enabled) { m_exitIpLookup = enabled; }
int Settings::dnsStrategy() const { return m_dnsStrategy; }
void Settings::setDnsStrategy(int strategy) { m_dnsStrategy = qBound(0, strategy, 2); }
bool Settings::adBlockEnabled() const { return m_adBlockEnabled; }
void Settings::setAdBlockEnabled(bool enabled) { m_adBlockEnabled = enabled; }
int Settings::subscriptionFetchMode() const { return m_subscriptionFetchMode; }
void Settings::setSubscriptionFetchMode(int mode) { m_subscriptionFetchMode = qBound(0, mode, 2); }
QString Settings::realDelayUrl() const { return m_realDelayUrl; }
void Settings::setRealDelayUrl(const QString &url) { m_realDelayUrl = url.trimmed(); }
int Settings::realDelayTimeoutMs() const { return m_realDelayTimeoutMs; }
void Settings::setRealDelayTimeoutMs(int ms) { m_realDelayTimeoutMs = qBound(1000, ms, 60000); }
int Settings::realDelayConcurrency() const { return m_realDelayConcurrency; }
void Settings::setRealDelayConcurrency(int concurrency)
{
    m_realDelayConcurrency = qBound(1, concurrency, 32);
}
