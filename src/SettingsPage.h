#pragma once
//
// Settings page covering network, core, appearance and system integration.

#include "ui/M3.h"

#include <QVector>
#include <QWidget>

class QLabel;
class QLineEdit;
class QButtonGroup;
class QVBoxLayout;
class QProcess;
class QResizeEvent;
class QScrollArea;

class SettingsPage : public M3::Page
{
    Q_OBJECT

public:
    explicit SettingsPage(QWidget *parent = nullptr);
    ~SettingsPage() override;

    void reload();

    void setSystemProxyActive(bool active);

    void applyTheme();

    static constexpr int kMinUiOpacity = 30;

signals:
    void mapOpacityChanged(int percent);
    void uiOpacityChanged(int percent);
    void themeModeChanged(int mode);
    void accentColorChanged(const QString &hex);
    void wallpaperPicked(const QString &path);
    void wallpaperCleared();

    void corePathChanged(const QString &path);
    void socksPortChanged(int port);
    void httpPortChanged(int port);
    void routingModeChanged(int mode);
    void allowLanChanged(bool enabled);
    void muxChanged(bool enabled);
    void allowInsecureChanged(bool enabled);

    void systemProxyAutoChanged(bool enabled);
    void systemProxyBypassChanged(const QString &bypass);
    void systemProxyToggled(bool enabled);
    void systemProxyModeChanged(int mode);

    void closeToTrayChanged(bool enabled);
    void autoConnectLastChanged(bool enabled);
    void autostartChanged(bool enabled);
    void startMinimizedChanged(bool enabled);

    void geoModeChanged(int mode);
    void geoUpdateRequested();
    void dnsEnabledChanged(bool enabled);
    void dnsRemoteChanged(const QString &server);
    void dnsDirectChanged(const QString &server);
    void subscriptionFetchModeChanged(int mode);
    void realDelayUrlChanged(const QString &url);
    void realDelayTimeoutChanged(int ms);
    void realDelayConcurrencyChanged(int concurrency);
    void exitIpLookupChanged(bool enabled);

    void backupExportRequested();
    void backupImportRequested();

    void coreUpdateRequested();
    void configPreviewRequested();

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void buildAppearance(QVBoxLayout *root);
    void buildConnection(QVBoxLayout *root);
    void buildSystem(QVBoxLayout *root);
    void buildData(QVBoxLayout *root);
    void buildAbout(QVBoxLayout *root);

    void probeCoreVersion(const QString &corePath);
    void reloadAbout();

    void pickWallpaper();
    void pickCore();

    M3::SegmentedControl *m_themeSegment = nullptr;
    QVector<M3::PillButton *> m_iconButtons;
    M3::Slider *m_mapOpacity = nullptr;
    QLabel *m_mapOpacityValue = nullptr;
    M3::Slider *m_uiOpacity = nullptr;
    QLabel *m_uiOpacityValue = nullptr;
    QWidget *m_accentRow = nullptr;
    QLabel *m_wallpaperName = nullptr;

    QLineEdit *m_corePath = nullptr;
    QLabel *m_coreHint = nullptr;
    M3::NumberField *m_socksPort = nullptr;
    M3::NumberField *m_httpPort = nullptr;
    QLabel *m_portConflictHint = nullptr;

    M3::Dropdown *m_routingMode = nullptr;
    M3::Switch *m_allowLan = nullptr;
    M3::Switch *m_mux = nullptr;
    M3::Switch *m_allowInsecure = nullptr;
    QLabel *m_allowInsecureHint = nullptr;
    M3::Dropdown *m_systemProxyMode = nullptr;
    M3::Switch *m_systemProxyNow = nullptr;
    QLineEdit *m_systemProxyBypass = nullptr;

    M3::Switch *m_closeToTray = nullptr;
    M3::Switch *m_autoConnectLast = nullptr;
    M3::Switch *m_autostart = nullptr;
    M3::Switch *m_startMinimized = nullptr;

    M3::Dropdown *m_geoMode = nullptr;
    M3::Switch *m_dnsEnabled = nullptr;
    QLineEdit *m_dnsRemote = nullptr;
    QLineEdit *m_dnsDirect = nullptr;
    M3::Dropdown *m_subscriptionFetchMode = nullptr;
    QLineEdit *m_realDelayUrl = nullptr;
    M3::NumberField *m_realDelayTimeout = nullptr;
    M3::NumberField *m_realDelayConcurrency = nullptr;
    M3::Switch *m_exitIpLookup = nullptr;

    QWidget *m_column = nullptr;
    QScrollArea *m_scroll = nullptr;

    QLabel *m_appVersion = nullptr;    // XRAYA_VERSION
    QLabel *m_coreVersion = nullptr;
    QLabel *m_projectPath = nullptr;
    QLabel *m_qtVersion = nullptr;
    QProcess *m_versionProbe = nullptr;
};
