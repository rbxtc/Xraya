#pragma once

#include <QColor>
#include <QPoint>
#include <QRect>
#include <QRegion>
#include <QString>
#include <QVector>
#include <QWidget>

class NodeBadge;
class QLabel;
class QListWidget;
class QStackedWidget;
class QVariantAnimation;
class SpeedSparkline;

namespace M3 {
class PillButton;
class Switch;
class Badge;
class SegmentedControl;
} // namespace M3

// Transparent map-page overlay that hosts two floating surfaces:
//   * a compact single-row control dock anchored above the map bottom edge;
//   * a right-side inspector drawer that slides out above the dock.
//
// The widget spans the whole MapPane rect, but a dynamic mask covers only the
// visible dock/inspector regions so pointer and wheel input outside them passes
// through to the map.
class BottomSheet : public QWidget
{
    Q_OBJECT

public:
    enum class Snap { Collapsed, Half, Expanded };
    Q_ENUM(Snap)

    explicit BottomSheet(QWidget *parent = nullptr);

    int heightForSnap(Snap snap) const;

    Snap snap() const { return m_snap; }
    void setSnap(Snap snap, bool animate = true);

    void setOverlayLeftInset(int pixels);
    int overlayLeftInset() const { return m_overlayLeftInset; }
    int bottomInset() const;
    bool inspectorVisible() const { return m_snap != Snap::Collapsed; }
    QRect inspectorGeometry() const;
    QRect visibleInspectorGeometry() const;
    QRect dockGeometry() const;
    QWidget *dockWidget() const { return m_dockWidget; }
    QWidget *inspectorWidget() const { return m_inspectorWidget; }

    // Adds a content page. MainWindow supplies the overview page, quick-switch
    // page and the IP detail page.
    void setContentWidget(QWidget *widget);
    QStackedWidget *contentStack() const { return m_stack; }
    void setContentIndex(int index);
    int contentCount() const;
    QWidget *createOverviewPage();

    // ---- Dock summary ----
    void setSummaryText(const QString &text);
    void setSummaryDetail(const QString &text);
    void setProtocolText(const QString &protocol);
    void setSummaryRegion(const QString &regionCode);
    void setSummaryExitInfo(const QString &ipOrEndpoint, const QString &routingMode,
                            bool connected);

    // ---- Connection info ----
    void setConnectionInfo(const QString &ip, const QString &regionCode);
    void clearConnectionInfo();
    void setLatencyText(const QString &text);
    void setIpBarData(const QString &regionCode, const QString &ip,
                      const QString &location, const QString &latency);
    void setOverviewNode(const QString &name, const QString &protocol);
    void setOverviewTransport(const QString &transport);
    void setOverviewSecurity(const QString &security);
    void setConnectionPhase(int phase);

    // ---- Inspector card data ----
    void setLinkDetails(const QString &server, const QString &port, const QString &flow,
                        const QString &fingerprint, const QString &sni, const QString &path,
                        const QString &host, bool mux, bool allowInsecure);
    void setExitInfo(const QString &ip, const QString &location, const QString &method);
    void setRoutingMode(int mode);
    void setInboundInfo(int socksPort, int httpPort, bool allowLan);
    void setCoreRuntime(const QString &corePath, const QString &version, int pid,
                        const QString &uptime, bool proxyActive);
    void setTerminalProxyCommand(const QString &command);
    void setSpeedMetrics(const QString &down, const QString &up, const QString &peak,
                         const QString &total);

    // ---- IP detail page ----
    QWidget *detailPage() const { return m_detailPage; }
    void ensureDetailPageInstalled();
    void showIpDetail();
    void showMainExpanded();
    void setIpDetailData(const QString &ip, const QString &location, const QString &isp,
                         const QString &latency, const QString &hopCount);
    void clearIpDetail();

    void setRouteTestBusy(bool busy);
    void setShowHopRoute(bool enabled);
    bool showHopRoute() const;
    void setRouteStatus(const QString &text, bool error = false);

    struct RouteHopView
    {
        int ttl = 0;
        QString address;
        QString location;
        QString rttText;
        bool hasReply = false;
    };
    void setRouteHops(const QVector<RouteHopView> &hops);
    void clearRouteHops();

    // ---- Speed ----
    void setSpeedText(const QString &text);
    void setSparklineAccent(const QColor &color);
    void setSparklineRunning(bool running);
    void pushSpeedSample(double bytesPerSecond);
    void pushSpeedSamples(double downBytesPerSecond, double upBytesPerSecond);
    void clearSpeedSamples();
    QWidget *sparkline() const;

    // ---- Hosts for MainWindow-owned controls ----
    M3::PillButton *captureModeButton() const { return m_captureModeButton; }
    M3::SegmentedControl *routingControl() const { return m_routingControl; }
    QWidget *statusHost() const { return m_statusHost; }
    QWidget *runtimeHost() const { return m_runtimeHost; }
    QWidget *actionHost() const { return m_actionHost; }

    void applyPanelAlpha(int alpha);
    void applyTheme();
    void syncGeometry();

signals:
    void snapChanged(BottomSheet::Snap snap);
    void dragStarted();
    void dragFinished();
    void heightChanged(int height);
    void summaryNodeClicked();
    void summaryIpBlockClicked();
    void ipBarClicked();
    void ipBarLatencyTestRequested();
    void switchNodeRequested();
    void routeTestRequested();
    void showHopRouteChanged(bool enabled);
    void routingModeChangeRequested(int mode);
    void exitIpRefreshRequested();
    void configPreviewRequested();
    void copied(const QString &label);
    void captureModeMenuRequested();
    void overlayGeometryChanged();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    void setupUi();
    void buildDetailPage();
    void ensureActionOrder();
    void relayout();
    void updateInspectorGeometryAndMask();
    void animateInspectorTo(qreal target);
    void updateInspectorIcons();
    QRect computedDockGeometry() const;
    QRect computedInspectorGeometry() const;
    QRect visualInspectorGeometry(qreal progress) const;
    bool clickHitsButton(QWidget *root, const QPoint &pos) const;
    void copyServerAddress();

    static constexpr int kDockHeight = 72;
    static constexpr int kDockBottomMargin = 12;
    static constexpr int kInspectorWidth = 372;
    static constexpr int kInspectorMargin = 16;
    static constexpr int kInspectorTop = 12;
    static constexpr int kInspectorDockGap = 10;
    static constexpr int kBottomInset = kDockHeight + kDockBottomMargin + 12;

    QWidget *m_dockWidget = nullptr;
    QWidget *m_inspectorWidget = nullptr;
    QWidget *m_header = nullptr;
    QWidget *m_ipBar = nullptr;
    QWidget *m_nodeBlock = nullptr;
    QWidget *m_dockControls = nullptr;
    QWidget *m_speedBlock = nullptr;
    QWidget *m_actionHost = nullptr;
    QWidget *m_statusHost = nullptr;
    QWidget *m_runtimeHost = nullptr;
    QWidget *m_overviewPage = nullptr;

    M3::PillButton *m_captureModeButton = nullptr;
    M3::SegmentedControl *m_routingControl = nullptr;
    M3::PillButton *m_expandButton = nullptr;
    M3::PillButton *m_collapseButton = nullptr;

    QLabel *m_summaryFlag = nullptr;
    QLabel *m_summary = nullptr;
    QLabel *m_summaryMeta = nullptr;
    QLabel *m_protocol = nullptr;
    QLabel *m_summaryStatus = nullptr;
    QLabel *m_summaryRouting = nullptr;
    QLabel *m_connectionIp = nullptr;
    QLabel *m_connectionLatency = nullptr;
    QLabel *m_speed = nullptr;
    SpeedSparkline *m_sparkline = nullptr;
    QStackedWidget *m_stack = nullptr;

    NodeBadge *m_ipBarRegion = nullptr;
    QLabel *m_ipBarNode = nullptr;
    M3::Badge *m_ipBarProtocol = nullptr;
    QLabel *m_ipBarProtocolSeparator = nullptr;
    QLabel *m_ipBarTransport = nullptr;
    QLabel *m_ipBarSecurity = nullptr;
    QLabel *m_ipBarLatency = nullptr;
    M3::PillButton *m_ipBarTestButton = nullptr;
    M3::PillButton *m_ipBarSwitchButton = nullptr;
    M3::PillButton *m_ipDetailButton = nullptr;

    QLabel *m_cardLinkServer = nullptr;
    QLabel *m_cardLinkPort = nullptr;
    QLabel *m_cardLinkFlow = nullptr;
    QLabel *m_cardLinkFingerprint = nullptr;
    QLabel *m_cardLinkSni = nullptr;
    QLabel *m_cardLinkPath = nullptr;
    QLabel *m_cardLinkHost = nullptr;
    QLabel *m_cardLinkMux = nullptr;
    QLabel *m_cardLinkTls = nullptr;
    QLabel *m_cardExitIp = nullptr;
    QLabel *m_cardExitLocation = nullptr;
    QLabel *m_cardExitMethod = nullptr;
    QLabel *m_cardSpeedDown = nullptr;
    QLabel *m_cardSpeedUp = nullptr;
    QLabel *m_cardSpeedPeak = nullptr;
    QLabel *m_cardSpeedTotal = nullptr;
    SpeedSparkline *m_cardSpeedSparkline = nullptr;
    QLabel *m_cardSocks = nullptr;
    QLabel *m_cardHttp = nullptr;
    QLabel *m_cardListenScope = nullptr;
    QLabel *m_cardCore = nullptr;
    QLabel *m_cardCoreRuntime = nullptr;
    QString m_terminalProxyCommand;
    QString m_serverFull;

    QWidget *m_detailPage = nullptr;
    QLabel *m_detailIp = nullptr;
    QLabel *m_detailLocation = nullptr;
    QLabel *m_detailIsp = nullptr;
    QLabel *m_detailLatency = nullptr;
    QLabel *m_detailHopCount = nullptr;
    QLabel *m_routeStatus = nullptr;
    M3::PillButton *m_routeTestButton = nullptr;
    M3::Switch *m_showHopSwitch = nullptr;
    QListWidget *m_hopList = nullptr;
    QLabel *m_hopEmptyHint = nullptr;

    bool m_nodePressed = false;
    bool m_nodeDragging = false;
    QPoint m_nodePressGlobal;
    bool m_ipBarPressed = false;
    QPoint m_ipBarPressGlobal;

    QVariantAnimation *m_inspectorAnim = nullptr;
    qreal m_inspectorProgress = 0.0;
    bool m_inspectorShown = false;
    Snap m_snap = Snap::Collapsed;

    int m_panelAlpha = 230;
    int m_overlayLeftInset = 0;
    int m_lastEmittedHeight = -1;
    QRect m_lastDockRect;
    QRect m_lastInspectorTargetRect;
    QRect m_lastInspectorVisualRect;
    bool m_lastInspectorVisible = false;
    QRegion m_lastMask;
};
