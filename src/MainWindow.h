#pragma once
//
// Application shell: navigation, pages, tray integration and connection orchestration.

#include <QDateTime>
#include <QHash>
#include <QMainWindow>
#include <QPointF>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

#include "IpGeoLookup.h"
#include "Profile.h"
#include "ProbeFailure.h"

class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QWidget;
class QGraphicsOpacityEffect;
class QVariantAnimation;
class QNetworkAccessManager;
class QSystemTrayIcon;
class QMenu;
class QAction;
class QActionGroup;
class QCloseEvent;
class QUrl;
class SystemProxy;
class CaptureMode;
class OfflineGeoDb;
class MapView;
class BottomSheet;
class MapPane;
class WallpaperHost;
class ConnectionController;
class StatsPoller;
class LatencyProbe;
class RealDelayProbe;
class IpGeoLookup;
class RouteProbe;
class UserLocation;
class SpeedSparkline;
class SettingsPage;
class RoutingPage;
namespace M3 {
class Page;
class Sidebar;
class PillButton;
class StatusDot;
class StatusPill;
class Snackbar;
class Chip;
class Dialog;
class LinearProgress;
class SegmentedControl;
} // namespace M3
class ProfilesPage;
class ProfileStore;
struct Profile;
struct SubscriptionMeta;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    void setMapOpacity(int percent);
    void setUiOpacity(int percent);
    void setThemeMode(int mode);
    int themeMode() const { return m_themeMode; }
    void setWallpaper(const QString &path);

    int mapOpacity() const { return m_mapOpacity; }
    void setAccentColor(const QString &hex);
    QString accentColor() const { return m_accentColor; }
    int uiOpacity() const { return m_uiOpacity; }

signals:
    void geoUpdateProgress(int percent);
    void geoUpdateFinished(bool ok, const QString &message);

private slots:
    void onNavChanged(int index);
    void onPickCoreClicked();
    void onStartClicked();
    void onStopClicked();
    void onImportSubscriptionClicked();
    void onOpenSettings();
    void startSubscriptionFetch(const QString &url);
    void onSubscriptionFetched();
    void onConnectionStateChanged(int state);
    void onConnectionLog(const QString &line);
    void onConnectionError(const QString &message, const QString &code);
    void onAppLogLine(const QString &line);

private:
    void buildUi();
    QWidget *buildSidebar();

    void setupTray();
    void updateTrayIcon();
    void rebuildTrayMenus();
    // The capture mode submenu is an independent model (works without a tray); the tray only mounts it.
    void buildCaptureModeMenu();
    void toggleWindowVisibility();
    void quitApplication();
    void enableSystemProxy();
    bool disableSystemProxy(bool quiet = false);
    void refreshSystemProxyUi();
    // ---- Five capture modes (docs/capture-modes.md §1.7 / §8.2) ----
    void rebuildTrayCaptureMenu();
    void selectCaptureMode(int mode);
    void requestConnection(const QString &profileId, bool modeChanged = false);
    void startProfile(const QString &profileId);
    void refreshProfileSummary();
    void syncRoutingMode();
    void refreshCaptureStatusUi();
    void updateDockCaptureUi();
    void popupDockCaptureMenu();
    bool shutdownCaptureAndCore();
    void resetSessionStats();
    void updateSessionLabels();
    void startSessionTimer();

    void startGeoUpdate();
    void fetchGeoAsset(int index);
    void onGeoAssetFinished();
    void finishGeoUpdate(bool ok, const QString &message);

    void exportBackup();
    void importBackup();

    void showConfigPreview();
    void checkCoreUpdate();
    void downloadCoreUpdate(const QUrl &url, const QString &tag);
    void finishCoreUpdate();

    void syncSidebarGeometry();

    QStringList logFilterTerms() const;
    bool logLineMatches(const QString &line) const;
    void appendLogToView(const QString &line);
    void rebuildLogView();
    void refreshLogLevelChips();
    void updateLogLevelChipTexts();
    void updateLogEmptyState();

protected:
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void buildDockControls();
    QWidget *buildQuickSwitchPage();
    void rebuildQuickSwitchList();
    void syncQuickSwitchSelection();
    void showQuickSwitch();
    QWidget *buildProfilesPage();
    QWidget *buildLogPage();
    QWidget *wrapFullPage(QWidget *content);

    void showPage(int pageIndex);
    void fadeInPage(QWidget *page);


    void syncConnectionSettingsFromQSettings();
    void applyUiOpacity();
    void updateSnackbarInsets();
    void loadStoredAppearance();
    void refreshNavIcons();
    void applyTheme();
    void setRunningState(bool running);
    void setConnectButtonBusy(const QString &text);
    const Profile *connectionProfile() const;

    void updateSheetDetail(const Profile *profile);

    void updateSheetRuntime();
    void reprobeExitIp();
    void applyRoutingMode(int mode);
    static QString routingModeName(int mode);
    QString geoModeName() const;

    void startConnectionInsight(const Profile *profile);
    void clearConnectionInsight();
    void refreshIpPresentation();
    void updateMapInsight();
    void requestLocalOrigin();
    void resetCardSpeed();

    struct HopDisplay {
        int ttl = 0;
        QString address;
        QString location;
        QString rttText;
        bool hasReply = false;
        bool geoOk = false;
        double lon = 0.0;
        double lat = 0.0;
    };

    void startRouteTest();
    void resolveNextHopGeo();
    void finishHopGeolocation();
    bool applyHopRouteToMap();

    enum class DotPhase { Idle, Pending, Connected, Failed };
    void setStatusDotPhase(DotPhase phase);
    void setStatusPulse(bool enabled);
    DotPhase m_dotPhase = DotPhase::Idle;
    void appendLog(const QString &text);
    void showSnack(const QString &text, int timeoutMs = 4000,
                   const QString &actionText = QString(),
                   const std::function<void()> &action = {});

    const Profile *currentProfile() const;

    void onProfileSelected(const QString &profileId);

    void onStoreChanged();

    void refreshSubscriptionById(const QString &subscriptionId);
    void refreshSubscriptionByIdInternal(const QString &subscriptionId, bool batchRefresh);
    void startSubscriptionFetchForTarget(const QString &url,
                                         const QString &targetSubscriptionId,
                                         bool batchRefresh = false);
    void fetchSubscription(const QString &url, bool useProxy, int fetchMode,
                           const QString &targetSubscriptionId = QString(),
                           bool batchRefresh = false);
    void refreshAllSubscriptions();
    void startNextQueuedSubscriptionRefresh();
    void finishQueuedSubscriptionRefresh(bool batchRefresh, bool ok,
                                         const QString &error = QString());
    void recordSubscriptionRefreshFailure(const QString &subscriptionId,
                                          const QString &reason);
    void checkSubscriptionAutoRefresh(bool startup);
    // The reply object is the generation token for each normalized feed URL.
    QHash<QString, QPointer<QNetworkReply>> m_latestSubscriptionRequests;
    QStringList m_subscriptionRefreshQueue;
    bool m_subscriptionRefreshActive = false;
    int m_subscriptionRefreshSuccess = 0;
    int m_subscriptionRefreshFailed = 0;
    QString m_subscriptionRefreshLastError;
    QTimer *m_subscriptionRefreshTimer = nullptr;

    QString applyImportedProfiles(const QVector<Profile> &profiles, const QString &subscriptionName,
                                  const QString &subscriptionUrl,
                                  const SubscriptionMeta *userInfo = nullptr,
                                  const QString &forcedSubscriptionId = QString());

    static constexpr int kSidebarWidth = 80;
    static constexpr int kSidebarMarginLeft = 0;
    static constexpr int kSidebarMarginVertical = 0;
    static constexpr int kSidebarGap = 0;
    static constexpr int kPageMarginTop = 20;
    static constexpr int kPageMarginRight = 32;
    static constexpr int kPageMarginBottom = 24;
    static constexpr int kPageMarginLeft = 24;

    WallpaperHost *m_host = nullptr;
    MapPane *m_pane = nullptr;
    MapView *m_map = nullptr;
    BottomSheet *m_sheet = nullptr;

    SettingsPage *m_settingsPage = nullptr;
    RoutingPage *m_routingPage = nullptr;
    static constexpr int kSettingsPageIndex = 4;
    static constexpr int kRoutingPageIndex = 2;
    static constexpr int kLogPageIndex = 3;
    static constexpr int kOverviewPageIndex = 0;
    M3::Sidebar *m_nav = nullptr;
    QStackedWidget *m_pageStack = nullptr;
    QVector<QWidget *> m_pageSurfaces;
    QWidget *m_sidebar = nullptr;
    QPlainTextEdit *m_logView = nullptr;
    M3::Snackbar *m_snackbar = nullptr;
    M3::StatusDot *m_statusDot = nullptr;
    QLabel *m_statusText = nullptr;
    M3::StatusPill *m_statusPill = nullptr;

    QPointer<QGraphicsOpacityEffect> m_pageFadeEffect;
    QPointer<QWidget> m_pageFadeWidget;
    QVariantAnimation *m_pageFadeAnim = nullptr;
    QGraphicsOpacityEffect *m_statusDotEffect = nullptr;
    QVariantAnimation *m_statusPulseAnim = nullptr;
    QLineEdit *m_quickSwitchSearch = nullptr;
    QListWidget *m_quickSwitchList = nullptr;
    QLabel *m_quickSwitchEmpty = nullptr;
    QLabel *m_quickSwitchCount = nullptr;
    bool m_helperDirtyNotified = false;
    qint64 m_peakDownBps = 0;
    ProfilesPage *m_profilesPage = nullptr;
    QStringList m_logLines;
    QStringList m_logFilter;
    int m_logLevelFilter = -1;
    QVector<M3::Chip *> m_logLevelChips;
    int m_logLevelCounts[3] = {0, 0, 0};
    int m_logTotalCount = 0;
    int m_logVisibleCount = 0;
    bool m_logAutoScroll = true;
    M3::PillButton *m_logAutoScrollButton = nullptr;
    QLabel *m_logCountLabel = nullptr;
    QStackedWidget *m_logStage = nullptr;
    QLabel *m_logEmptyTitle = nullptr;
    QLabel *m_logEmptyHint = nullptr;
    QLabel *m_logEmptyIcon = nullptr;
    M3::Page *m_logPage = nullptr;
    static constexpr int kMaxLogLines = 20000;
    int m_logMaxLines = 5000;
    M3::PillButton *m_startButton = nullptr;

    QString m_corePath;
    bool m_connected = false;
    QString m_accentColor = QStringLiteral("#4C8DF6");
    int m_themeMode = 0;
    int m_mapOpacity = 100;
    int m_uiOpacity = 100;
    bool m_syncingAppearance = false;
    bool m_sidebarBackdropSynced = false;

    QString m_selectedProfileId;

    ProfileStore *m_store = nullptr;
    ConnectionController *m_conn = nullptr;
    StatsPoller *m_stats = nullptr;
    QString m_statsLastError;

    LatencyProbe *m_latency = nullptr;

    enum class LatencyMode { Tcp, Proxy };
    struct LatencyBatch {
        QList<Profile> queue;
        QList<QPointer<QObject>> active;
        QString core;
        quint64 run = 0;
        int total = 0;
        bool dirty = false;
        bool advancePending = false;
    };
    LatencyBatch m_tcpBatch;
    LatencyBatch m_proxyBatch;
    quint64 m_latencySequence = 0;
    QHash<QString, quint64> m_latestLatency;
    LatencyBatch &latencyBatch(LatencyMode mode);
    void enqueueLatency(LatencyMode mode, const QStringList &ids);
    void stopLatency(LatencyMode mode);
    void advanceLatency(LatencyMode mode);
    void continueLatency(LatencyMode mode, quint64 run);
    void updateLatencyProgress(LatencyMode mode, int done, int total);

    IpGeoLookup *m_geo = nullptr;
    UserLocation *m_userLocation = nullptr;
    int m_insightGeneration = 0;
    int m_insightRequestGeneration = 0;
    bool m_insightConnected = false;
    QString m_insightProfileId;
    QString m_insightIp;
    QString m_insightRegion;
    QString m_insightLocation;
    QString m_insightIsp;
    QString m_insightLatency;
    IpGeoLookup::GeoInfo m_nodeGeo;
    bool m_hasOrigin = false;
    QPointF m_originLonLat;
    QString m_originLabel;

    RouteProbe *m_routeProbe = nullptr;
    IpGeoLookup *m_hopGeo = nullptr;
    QVector<HopDisplay> m_hopDisplays;
    int m_hopGeoIndex = 0;
    bool m_routeTestBusy = false;
    QString m_hopCountText = QStringLiteral("—");
    int m_routeGeneration = 0;
    int m_routeProbeGeneration = 0;
    int m_hopGeoGeneration = 0;
    bool m_routeTruncated = false;
    QString m_subName;

    SystemProxy *m_systemProxy = nullptr;
    OfflineGeoDb *m_offlineGeo = nullptr;

    QSystemTrayIcon *m_tray = nullptr;
    QMenu *m_trayMenu = nullptr;
    QMenu *m_trayQuickMenu = nullptr;
    QMenu *m_trayRoutingMenu = nullptr;
    QMenu *m_trayCaptureMenu = nullptr;
    QMenu *m_dockCaptureMenu = nullptr;
    QAction *m_trayStatusAction = nullptr;
    QAction *m_trayToggleAction = nullptr;
    QActionGroup *m_trayProxyModeGroup = nullptr;
    QActionGroup *m_dockCaptureGroup = nullptr;
    QActionGroup *m_trayRoutingGroup = nullptr;
    QAction *m_trayShowAction = nullptr;
    bool m_quitting = false;

    // Only explicit actions replace the pending request. Browsing does not.
    quint64 m_connectionRequest = 0;
    QString m_pendingSwitchProfileId;
    bool m_modeSwitchPending = false;

    M3::PillButton *m_captureModeButton = nullptr;

    QLabel *m_sessionDurationLabel = nullptr;
    QLabel *m_sessionTrafficLabel = nullptr;
    QTimer *m_sessionTimer = nullptr;
    QDateTime m_sessionStartedAt;
    qint64 m_sessionDownBytes = 0;
    qint64 m_sessionUpBytes = 0;
    bool m_sessionTrafficKnown = false;

    int m_geoAssetIndex = 0;
    QNetworkAccessManager *m_geoNet = nullptr;
    QNetworkReply *m_geoReply = nullptr;
    M3::Dialog *m_geoDialog = nullptr;
    M3::LinearProgress *m_geoProgress = nullptr;
    QLabel *m_geoDialogLabel = nullptr;
    QString m_geoUpdateError;

    QNetworkAccessManager *m_coreNet = nullptr;
    QNetworkReply *m_coreReply = nullptr;
    M3::Dialog *m_coreDialog = nullptr;
    M3::LinearProgress *m_coreProgress = nullptr;
    QLabel *m_coreDialogLabel = nullptr;
    QString m_coreTag;
    QString m_coreDownloadPath;
    QString m_coreDownloadError;
};
