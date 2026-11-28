#pragma once
//
// Settings —— 全部可配置项（CONTRACT §3.5、§9；T04 数据模型）
//
// ============================================================================
// 为什么落盘用 JSON 而不是 QSettings（CONTRACT §13-D1 的决策，勿翻）：
//   QSettings 在 Linux 上是 INI，**不能原子替换**、不能带 schemaVersion、
//   损坏时的行为不可控；而 SPEC 指定文件名就是 settings.json，用 INI 内容
//   配 .json 后缀纯属陷阱。JsonStore 已经具备原子写 + 损坏改名 + 0600 全套能力。
//
// BUT —— 界面层（src/SettingsDialog.cpp）已经按 QSettings 的
//   ("Xraya","Xraya") / ui/mapOpacity、ui/uiOpacity、ui/wallpaperPath
// 读写外观三项，那部分**已完整实现且禁止改动**。所以本类额外提供
//   loadFromQSettings() / saveToQSettings()
// 两个桥接方法：把外观三项在「JSON 权威存储」与「界面层认的 QSettings 键」
// 之间同步。这样界面层继续用它的键，本类仍是唯一的数据权威，
// 也不会出现"UI 改了透明度、Settings 不知道"的两套真相。
// ============================================================================
//
// 默认值（CONTRACT §3.5 表格，逐字）：
//   socksPort=10808  httpPort=10809  apiPort=10085
//   geoMode="offline"（离线优先：不向第三方泄露节点域名）
//   geoQueryConsented=false  statsEnabled=true   onboardingDone=false
//   （statsEnabled 由 false 改为 true：2026-11-28 接上真实速率后，
//     默认关等于功能永不生效。关掉它的代价是用户永远看到 "—"。）
//

#include <QJsonObject>
#include <QString>

class Settings
{
public:
    // 定位方式三档：启发式（按节点名猜）/ 离线库 / 在线 API。
    // 契约 §3.5 的 Schema 只冻结了 offline|online 两个值，heuristic 是本轮
    // 任务书要求的第三档（默认值，不联网、不依赖数据库，最保守）。
    enum class GeoMode { Heuristic, Offline, Online };

    static constexpr int kDefaultSocksPort = 10808;
    static constexpr int kDefaultHttpPort = 10809;
    static constexpr int kDefaultApiPort = 10085;

    // 进程级单例。首次访问即 load()（读不到就走默认值，绝不抛异常）。
    static Settings &instance();

    // 读取 settings.json。文件不存在 / 损坏 → 按默认值继续，返回 false。
    bool load();
    // 原子写。失败返回 false（调用方可以提示，但不该因此崩溃）。
    bool save();

    // —— 恢复出厂值（不落盘，需再 save()）——
    void resetToDefaults();

    // —— 内核 ——
    QString corePath() const;
    void setCorePath(const QString &path);
    QString coreVersion() const;
    void setCoreVersion(const QString &version);

    // —— 本地端口（1..65535）——
    int socksPort() const;
    void setSocksPort(int port);
    int httpPort() const;
    void setHttpPort(int port);
    int apiPort() const;
    void setApiPort(int port);

    // —— 地理定位 ——
    GeoMode geoMode() const;
    void setGeoMode(GeoMode mode);
    bool allowNetworkGeo() const;   // 任务书字段名；等价于契约的 geoQueryConsented
    void setAllowNetworkGeo(bool allowed);
    bool geoQueryConsented() const; // 契约 §3.5 字段名
    void setGeoQueryConsented(bool consented);
    QString geoipCsvPath() const;
    void setGeoipCsvPath(const QString &path);

    // —— 外观 ——
    double mapOpacity() const;      // 0.0..1.0
    void setMapOpacity(double value);
    double uiOpacity() const;       // 0.0..1.0
    void setUiOpacity(double value);
    QString wallpaperPath() const;
    void setWallpaperPath(const QString &path);

    // —— 其它 ——
    bool statsEnabled() const;
    void setStatsEnabled(bool enabled);
    QString lastProfileId() const;
    void setLastProfileId(const QString &id);
    bool onboardingDone() const;
    void setOnboardingDone(bool done);

    // —— 与界面层 QSettings 的桥接 ——
    // loadFromQSettings(): 把 QSettings 里的外观三项拉进本对象（不落 JSON）。
    // saveToQSettings():   把本对象的外观三项写回 QSettings（供 SettingsDialog 读）。
    void loadFromQSettings();
    void saveToQSettings() const;

    // —— 序列化（键名逐字对齐 CONTRACT §3.5）——
    QJsonObject toJson() const;
    void fromJson(const QJsonObject &object);

    // 端口合法性：1..65535。内核对 inbound 端口越界会**静默截断**，
    // 必须自己拦（CONTRACT §14 "inbound 端口 70000 被截断成 4464 且 -test 通过"）。
    static bool isValidPort(int port);
    // 把端口夹到合法区间（越界时给最近的合法值），用于读坏文件后的兜底。
    static int clampPort(int port);

    static QString geoModeToKey(GeoMode mode);              // "heuristic"|"offline"|"online"
    static GeoMode geoModeFromKey(const QString &key);      // 未知 → Heuristic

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
};
