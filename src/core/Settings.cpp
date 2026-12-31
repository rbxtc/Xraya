#include "core/Settings.h"

#include "support/AppLog.h"
#include "support/JsonStore.h"
#include "support/Paths.h"

#include <QFileInfo>
#include <QJsonValue>
#include <QSettings>
#include <QStringList>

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
    return QSettings();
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

int Settings::captureMode() const
{
    return m_captureMode;
}

void Settings::setCaptureMode(int mode)
{
    m_captureMode = qBound(kCaptureModeLocalOnly, mode, kCaptureModeRedirect);
}

bool Settings::isCapturePortValid(int port) const
{
    if (port == kDefaultCapturePort) {
        return true;
    }
    if (!isValidPort(port)) {
        return false;
    }
    return port != m_socksPort && port != m_httpPort && port != m_apiPort;
}

QString Settings::capturePortConflict(int port) const
{
    if (port == kDefaultCapturePort) {
        return QString();
    }
    if (!isValidPort(port)) {
        return QStringLiteral("透明端口 %1 超出 1..65535 范围").arg(port);
    }
    QStringList conflicts;
    if (port == m_socksPort)
        conflicts << QStringLiteral("SOCKS");
    if (port == m_httpPort)
        conflicts << QStringLiteral("HTTP");
    if (port == m_apiPort)
        conflicts << QStringLiteral("API");
    if (!conflicts.isEmpty()) {
        return QStringLiteral("透明端口 %1 与本地端口冲突（%2）")
            .arg(port)
            .arg(conflicts.join(QStringLiteral("/")));
    }
    return QString();
}

bool Settings::setCapturePort(int port)
{
    if (!isCapturePortValid(port)) {
        return false;
    }
    m_capturePort = port;
    return true;
}

int Settings::capturePort() const
{
    return m_capturePort;
}

int Settings::effectiveCapturePort() const
{
    if (isValidPort(m_capturePort)) {
        return m_capturePort;
    }
    // Contract §3.7: must match ConfigBuilder::effectiveCapturePort and the helper's
    // autoCapturePort exactly: scan up to 64 times starting at httpPort + 1, wrap to
    // 1024 above 65535, skip socks/http/api, and fall back to 10810.
    int port = m_httpPort + 1;
    for (int tries = 0; tries < 64; ++tries) {
        if (port < 1 || port > 65535) {
            port = 1024;
        }
        if (port != m_socksPort && port != m_httpPort && port != m_apiPort) {
            return port;
        }
        ++port;
    }
    return 10810;
}

bool Settings::redirectRejectAllUdp() const
{
    return m_redirectRejectAllUdp;
}

void Settings::setRedirectRejectAllUdp(bool enabled)
{
    m_redirectRejectAllUdp = enabled;
}

bool Settings::systemProxyAuto() const
{
    return m_captureMode == kCaptureModeSystemProxy;
}

void Settings::setSystemProxyAuto(bool enabled)
{
    setCaptureMode(enabled ? kCaptureModeSystemProxy : kCaptureModeLocalOnly);
}

QString Settings::geoModeToKey(GeoMode mode)
{
    switch (mode) {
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
    if (k == QLatin1String("online")) {
        return GeoMode::Online;
    }
    return GeoMode::Offline;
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
    m_captureMode = kCaptureModeLocalOnly;
    m_capturePort = kDefaultCapturePort;
    m_redirectRejectAllUdp = false;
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
    m_lastError.clear();
}

bool Settings::load()
{
    const QString path = Paths::settingsFile();
    const bool fileExisted = QFileInfo::exists(path);
    auto result = JsonStore::readObject(path);
    if (!result) {
        m_lastError = result.error();
        AppLog::instance().warn(
            QStringLiteral("Failed to load settings.json; keeping current values: %1")
                .arg(m_lastError));
        return false;
    }

    Settings loaded;
    loaded.fromJson(*result);
    const double loadedMapOpacity = loaded.m_mapOpacity;
    const double loadedUiOpacity = loaded.m_uiOpacity;
    const QString loadedWallpaper = loaded.m_wallpaperPath;
    *this = loaded;
    m_lastError.clear();
    loadFromQSettings();
    if (m_mapOpacity != loadedMapOpacity || m_uiOpacity != loadedUiOpacity
        || m_wallpaperPath != loadedWallpaper) {
        save();
    }

    if (!fileExisted && !migrateLegacyConnectionSettings())
        return false;
    return m_lastError.isEmpty();
}

bool Settings::save()
{
    auto result = JsonStore::writeObject(Paths::settingsFile(), toJson());
    if (!result) {
        m_lastError = result.error();
        AppLog::instance().error(
            QStringLiteral("Failed to save settings.json: %1").arg(m_lastError));
        return false;
    }
    m_lastError.clear();
    return true;
}

bool Settings::migrateLegacyConnectionSettings()
{
    QSettings legacy = makeUiSettings();
    const QString migrationKey =
        QStringLiteral("migration/connectionSettingsFromJsonAuthoritative");
    if (legacy.value(migrationKey, false).toBool())
        return true;

    bool migrated = false;
    if (legacy.contains(QStringLiteral("net/socksPort"))) {
        setSocksPort(legacy.value(QStringLiteral("net/socksPort")).toInt());
        migrated = true;
    }
    if (legacy.contains(QStringLiteral("net/httpPort"))) {
        setHttpPort(legacy.value(QStringLiteral("net/httpPort")).toInt());
        migrated = true;
    }
    if (legacy.contains(QStringLiteral("geo/mode"))) {
        switch (legacy.value(QStringLiteral("geo/mode")).toInt()) {
        case 1:
            setGeoMode(GeoMode::Offline);
            break;
        case 2:
            setGeoMode(GeoMode::Online);
            break;
        default:
            setGeoMode(GeoMode::Offline);
            break;
        }
        migrated = true;
    }
    if (!migrated)
        return true;

    if (!save())
        return false;
    legacy.setValue(migrationKey, true);
    legacy.sync();
    return true;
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
    // Capture mode: captureMode is authoritative; systemProxyAuto is a compatibility mirror for older versions.
    o.insert(QStringLiteral("captureMode"), m_captureMode);
    o.insert(QStringLiteral("capturePort"), m_capturePort);
    o.insert(QStringLiteral("redirectRejectAllUdp"), m_redirectRejectAllUdp);
    o.insert(QStringLiteral("systemProxyAuto"), systemProxyAuto());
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
    readBool("closeToTray", &m_closeToTray);
    readBool("autoConnectLast", &m_autoConnectLast);
    readBool("autostartEnabled", &m_autostartEnabled);
    readBool("startMinimized", &m_startMinimized);
    readBool("exitIpLookup", &m_exitIpLookup);
    readBool("adBlockEnabled", &m_adBlockEnabled);
    readBool("redirectRejectAllUdp", &m_redirectRejectAllUdp);

    // ---- Capture modes and transparent proxy port (docs/capture-modes.md §8.3) ----
    // Prefer captureMode; when an older settings.json lacks the key, migrate smoothly from systemProxyAuto.
    // Out-of-range or invalid captureMode is treated as absent, falling back to the legacy systemProxyAuto value.
    const QJsonValue captureModeValue = o.value(QStringLiteral("captureMode"));
    bool modeResolved = false;
    if (captureModeValue.isDouble()) {
        const double rawDouble = captureModeValue.toDouble();
        const int raw = static_cast<int>(rawDouble);
        if (rawDouble == static_cast<double>(raw)
            && raw >= kCaptureModeLocalOnly && raw <= kCaptureModeRedirect) {
            m_captureMode = raw;
            modeResolved = true;
        }
    }
    if (!modeResolved) {
        const QJsonValue legacyAuto = o.value(QStringLiteral("systemProxyAuto"));
        if (legacyAuto.isBool() && legacyAuto.toBool()) {
            m_captureMode = kCaptureModeSystemProxy;
        } else {
            m_captureMode = kCaptureModeLocalOnly;
        }
    }

    m_capturePort = kDefaultCapturePort;
    const QJsonValue capturePortValue = o.value(QStringLiteral("capturePort"));
    if (capturePortValue.isDouble()) {
        const double rawDouble = capturePortValue.toDouble();
        const int raw = static_cast<int>(rawDouble);
        // Out-of-range or conflicting persisted values fall back to automatic; never keep an invalid value.
        if (rawDouble == static_cast<double>(raw) && isCapturePortValid(raw)) {
            m_capturePort = raw;
        }
    }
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
    // Changing local ports may make a fixed transparent port conflict; fall back to automatic, never keep an invalid value.
    if (m_capturePort != kDefaultCapturePort && !isCapturePortValid(m_capturePort)) {
        m_capturePort = kDefaultCapturePort;
    }
}

int Settings::httpPort() const
{
    return m_httpPort;
}

void Settings::setHttpPort(int port)
{
    m_httpPort = clampPort(port);
    if (m_capturePort != kDefaultCapturePort && !isCapturePortValid(m_capturePort)) {
        m_capturePort = kDefaultCapturePort;
    }
}

int Settings::apiPort() const
{
    return m_apiPort;
}

void Settings::setApiPort(int port)
{
    m_apiPort = clampPort(port);
    if (m_capturePort != kDefaultCapturePort && !isCapturePortValid(m_capturePort)) {
        m_capturePort = kDefaultCapturePort;
    }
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
