#include "core/Settings.h"

#include "support/JsonStore.h"
#include "support/Paths.h"

#include <QJsonValue>
#include <QSettings>

namespace {

// 外观三项在界面层 QSettings 里的键。**与 src/SettingsDialog.cpp 逐字一致** ——
// 那边是已实现且禁止改动的代码，这里只能对齐它，不能反过来要求它改。
// （SettingsDialog 的常量在匿名命名空间里，无法直接 include，故此处重复一遍；
//  一旦两边不一致，改动会在首次 loadFromQSettings 的测试里立刻暴露。）
[[maybe_unused]] constexpr const char *kUiGroup = "ui";
constexpr const char *kKeyMapOpacity = "ui/mapOpacity";
constexpr const char *kKeyUiOpacity = "ui/uiOpacity";
constexpr const char *kKeyWallpaper = "ui/wallpaperPath";

// 界面层用百分比整数存（0..100），本类内部用 0.0..1.0 的 double。
int toPercent(double ratio)
{
    const double clamped = qBound(0.0, ratio, 1.0);
    return static_cast<int>(clamped * 100.0 + 0.5);  // 四舍五入
}

double fromPercent(int percent)
{
    return qBound(0, percent, 100) / 100.0;
}

// QSettings 的构造参数与 SettingsDialog 完全一致：显式传 ("Xraya","Xraya")，
// 路径固定 ~/.config/Xraya/Xraya.conf，与 QCoreApplication 的初始化顺序无关。
QSettings makeUiSettings()
{
    return QSettings(QStringLiteral("Xraya"), QStringLiteral("Xraya"));
}

} // namespace

Settings::Settings() = default;

Settings &Settings::instance()
{
    // 函数内静态：线程安全的首次初始化，且规避静态初始化顺序问题。
    static Settings s_instance;
    static bool s_loaded = false;
    if (!s_loaded) {
        s_loaded = true;
        // 首次访问自动读盘。读失败就用默认值继续 —— 绝不因为配置文件坏了而崩。
        s_instance.load();
        // 再把界面层已有的外观设置拉进来（老用户升级后不会突然变回全不透明）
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
    // 未知值 → Heuristic：三档里最保守的一档（不联网、不依赖数据库文件）。
    return GeoMode::Heuristic;
}

// ============================================================================
// 读写
// ============================================================================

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
    m_statsEnabled = false;
    m_lastProfileId.clear();
    m_onboardingDone = false;
}

bool Settings::load()
{
    // 先回到默认值：否则重复 load 时，文件里被删掉的键会保留上一次的值。
    resetToDefaults();

    const QString path = Paths::settingsFile();
    auto result = JsonStore::readObject(path);
    if (!result) {
        // 文件损坏（JsonStore 已改名 .corrupt-<ts> 留证）→ 默认值继续。
        // 首启时文件不存在走的是"空对象"分支，不会进这里。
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
    // 键名逐字对齐 CONTRACT §3.5（该 Schema 是 additionalProperties:false，
    // 多写一个键就是违约，所以这里只写 Schema 里有的键 + 本轮任务书新增的三项）。
    QJsonObject o;

    o.insert(QStringLiteral("schemaVersion"), 1);

    o.insert(QStringLiteral("corePath"), m_corePath);
    o.insert(QStringLiteral("coreVersion"), m_coreVersion);

    o.insert(QStringLiteral("socksPort"), m_socksPort);
    o.insert(QStringLiteral("httpPort"), m_httpPort);
    o.insert(QStringLiteral("apiPort"), m_apiPort);

    // geoMode：契约 Schema 只列 offline|online，本轮任务书要求三档（含 heuristic），
    // 故实际写出的值可能是 "heuristic"。这里是**已知的、有意的**契约扩展，
    // 已在交付说明里标出，需要 architect 追认。
    o.insert(QStringLiteral("geoMode"), geoModeToKey(m_geoMode));
    o.insert(QStringLiteral("geoQueryConsented"), m_geoQueryConsented);
    o.insert(QStringLiteral("geoipCsvPath"), m_geoipCsvPath);

    o.insert(QStringLiteral("statsEnabled"), m_statsEnabled);
    o.insert(QStringLiteral("lastProfileId"), m_lastProfileId);
    o.insert(QStringLiteral("onboardingDone"), m_onboardingDone);

    // —— 外观三项（本轮任务书要求落 JSON，成为唯一权威）——
    o.insert(QStringLiteral("mapOpacity"), m_mapOpacity);
    o.insert(QStringLiteral("uiOpacity"), m_uiOpacity);
    o.insert(QStringLiteral("wallpaperPath"), m_wallpaperPath);

    return o;
}

void Settings::fromJson(const QJsonObject &o)
{
    // 每个字段都单独判类型：一个坏字段不该让整份设置回默认。
    if (o.contains(QStringLiteral("corePath")) && o.value(QStringLiteral("corePath")).isString()) {
        m_corePath = o.value(QStringLiteral("corePath")).toString();
    }
    if (o.contains(QStringLiteral("coreVersion"))
        && o.value(QStringLiteral("coreVersion")).isString()) {
        m_coreVersion = o.value(QStringLiteral("coreVersion")).toString();
    }

    // 端口：越界就夹回合法区间（不是直接用 0/70000）。
    // 内核对 inbound 越界端口会静默截断，绝不能把坏值原样传下去。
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

    // 外观：透明度必须夹到 0..1，否则 UI 可能整个不可见（不可恢复状态）。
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

// ============================================================================
// 与界面层 QSettings 的桥接
// ============================================================================

void Settings::loadFromQSettings()
{
    QSettings ui = makeUiSettings();

    // 读不到时**保持当前值**（不覆盖 JSON 里的值）：
    // 两种存储同时存在时，"有值的那个"才算数，避免任一方把另一方冲掉。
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

// ============================================================================
// getter / setter
// ============================================================================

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
