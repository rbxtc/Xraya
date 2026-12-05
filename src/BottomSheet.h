#pragma once

#include <QColor>
#include <QPoint>
#include <QPointer>
#include <QString>
#include <QVector>
#include <QWidget>

class NodeBadge;
class QLabel;
class QListWidget;
class QPropertyAnimation;
class QStackedWidget;
class QGraphicsOpacityEffect;
class QVariantAnimation;
class SpeedSparkline;

namespace M3 {
class PillButton;
class Switch;
class Badge;
class SegmentedControl;
} // namespace M3

// Draggable bottom sheet floating above the map.
//
// Layout invariants:
//   * The sheet is parented by MapPane and positioned by its owner. It is not
//     part of a QLayout, so it owns its own height and y position.
//   * Height changes are animated through the `sheetHeight` property; every
//     animation frame resizes the widget, which gives a smooth grow/shrink.
//   * Dragging updates the height directly without animation. Releasing snaps
//     to the nearest of the three detents.
//
// Collapsed summary row:
//   | node | exit + routing | live rate | connect / disconnect |
//   The four blocks never wrap and always keep this order.
//
// The collapsed row answers four questions: which node is selected, which exit
// is in use (never invented when disconnected), how fast traffic is flowing,
// and how to toggle the tunnel. Speed samples come from StatsPoller; a missing
// sample is rendered as "—" rather than a fabricated zero.
class BottomSheet : public QWidget
{
    Q_OBJECT
    Q_PROPERTY(int sheetHeight READ sheetHeight WRITE setSheetHeight)

public:
    enum class Snap { Collapsed, Half, Expanded };
    Q_ENUM(Snap)

    explicit BottomSheet(QWidget *parent = nullptr);

    // Target height for a detent. Collapsed is fixed; Half and Expanded are
    // derived from the host height and the measured content height.
    int heightForSnap(Snap snap) const;

    Snap snap() const { return m_snap; }
    void setSnap(Snap snap, bool animate = true);

    // Adds a content page. MainWindow normally provides the overview page and
    // the quick-switch page; the IP detail page is installed lazily.
    void setContentWidget(QWidget *widget);
    QStackedWidget *contentStack() const { return m_stack; }
    void setContentIndex(int index);
    int contentCount() const;

    // Builds the expanded overview: 2x2 live-data cards plus the hidden
    // #profileName label retained for object-name compatibility.
    QWidget *createOverviewPage();

    // ---- Collapsed summary row ----
    void setSummaryText(const QString &text);
    void setSummaryDetail(const QString &text);
    void setProtocolText(const QString &protocol);
    void setSummaryRegion(const QString &regionCode);

    // Exit IP (or the local endpoint when disconnected), routing mode text and
    // the connection state chip shown in the second summary block.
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

    // ---- Expanded card data ----
    // Link and security parameters rendered in the top-left card.
    void setLinkDetails(const QString &server, const QString &port, const QString &flow,
                        const QString &fingerprint, const QString &sni, const QString &path,
                        const QString &host, bool mux, bool allowInsecure);
    // Exit network card: IP, location label and the geo lookup method name.
    void setExitInfo(const QString &ip, const QString &location, const QString &method);
    void setRoutingMode(int mode);
    // Local inbound card: ports, LAN exposure and the current core runtime.
    void setInboundInfo(int socksPort, int httpPort, bool allowLan);
    void setCoreRuntime(const QString &corePath, const QString &version, int pid,
                        const QString &uptime, bool proxyActive);
    void setTerminalProxyCommand(const QString &command);
    // Compact metric labels for the live-rate card.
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

    // Speed block. Pass "—" when no trustworthy sample exists.
    void setSpeedText(const QString &text);
    void setSparklineAccent(const QColor &color);
    void setSparklineRunning(bool running);
    void pushSpeedSample(double bytesPerSecond);
    void pushSpeedSamples(double downBytesPerSecond, double upBytesPerSecond);
    void clearSpeedSamples();
    QWidget *sparkline() const;

    // Host provided by MainWindow for the connect / disconnect button.
    QWidget *actionHost() const { return m_actionHost; }

    // Persistent quick controls (session state, proxy, routing).
    QWidget *controlHost() const { return m_controlHost; }

    void applyPanelAlpha(int alpha);
    void applyTheme();
    void syncGeometry();

    // ---- Animated property ----
    int sheetHeight() const { return m_targetHeight; }
    void setSheetHeight(int px);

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

    // Overview card actions. Business state remains owned by MainWindow.
    void routingModeChangeRequested(int mode);
    void exitIpRefreshRequested();
    void configPreviewRequested();
    void copied(const QString &label);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void setupUi();
    void buildDetailPage();
    void syncHeaderMode();
    bool isInDragZone(const QPoint &pos) const;
    void updateCursorFor(const QPoint &pos);
    void applyPixelHeight(int px);
    void animateTo(int targetHeight);
    void syncStackVisibility();
    void fadeInContent();
    void fadeOutContent();
    void clearContentFade();
    void refreshContentHeight();

    static constexpr int kCollapsedHeight = 96;
    static constexpr int kControlStripHeight = 40;
    static constexpr int kIpBarHeight = 76;
    static constexpr int kExpandedPadding = 24;
    static constexpr int kDragZoneHeight = 72;
    static constexpr int kHandleWidth = 36;
    static constexpr int kHandleHeight = 4;
    static constexpr int kHandleTopMargin = 12;

    QWidget *m_header = nullptr;
    QStackedWidget *m_headerStack = nullptr;
    QWidget *m_summaryRow = nullptr;
    QWidget *m_ipBar = nullptr;
    QWidget *m_nodeBlock = nullptr;
    QWidget *m_ipBlock = nullptr;
    QWidget *m_speedBlock = nullptr;
    QWidget *m_actionHost = nullptr;
    M3::PillButton *m_collapseButton = nullptr;
    QWidget *m_controlHost = nullptr;

    QLabel *m_summaryFlag = nullptr;
    QLabel *m_summary = nullptr;
    QLabel *m_summaryMeta = nullptr;
    QLabel *m_protocol = nullptr;
    QLabel *m_summaryStatus = nullptr;
    QLabel *m_summaryRouting = nullptr;
    QLabel *m_connectionIp = nullptr;
    QLabel *m_connectionLatency = nullptr;
    QLabel *m_speed = nullptr;
    QWidget *m_sparkline = nullptr;
    QStackedWidget *m_stack = nullptr;

    // Expanded banner.
    NodeBadge *m_ipBarRegion = nullptr;
    QLabel *m_ipBarNode = nullptr;
    M3::Badge *m_ipBarProtocol = nullptr;
    QLabel *m_ipBarTransport = nullptr;
    QLabel *m_ipBarSecurity = nullptr;
    QLabel *m_ipBarLatency = nullptr;
    M3::PillButton *m_ipBarTestButton = nullptr;
    M3::PillButton *m_ipBarSwitchButton = nullptr;

    // Overview cards.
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
    M3::SegmentedControl *m_cardRoutingControl = nullptr;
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
    QLabel *m_cardProxyState = nullptr;
    QString m_terminalProxyCommand;
    QString m_serverFull;
    QString m_serverMasked;
    bool m_serverMaskedState = true;

    // IP detail page.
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

    bool m_blockPressed = false;
    bool m_blockDragging = false;
    QPoint m_blockPressGlobal;

    bool m_ipBarPressed = false;
    QPoint m_ipBarPressGlobal;
    bool m_headerShowsSummary = true;

    QPropertyAnimation *m_animation = nullptr;
    QPointer<QGraphicsOpacityEffect> m_contentFadeEffect;
    QVariantAnimation *m_contentFadeAnim = nullptr;
    bool m_fadingOutContent = false;

    Snap m_snap = Snap::Collapsed;
    bool m_dragging = false;
    bool m_dragMoved = false;
    bool m_handleHovered = false;
    bool m_inSyncGeometry = false;
    int m_dragStartY = 0;
    int m_dragStartHeight = 0;
    int m_targetHeight = kCollapsedHeight;
    int m_contentHeight = 0;
    int m_panelAlpha = 220;
};
