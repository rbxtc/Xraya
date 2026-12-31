
#include "gui_fixtures.h"

#include "AppLog.h"
#include "BottomSheet.h"
#include "CaptureMode.h"
#include "ConfigBuilder.h"
#include "ConnectionController.h"
#include "IpGeoLookup.h"
#include "LatencyProbe.h"
#include "MainWindow.h"
#include "RealDelayProbe.h"
#include "MapPane.h"
#include "MapView.h"
#include "NodeEditorDialog.h"
#include "Profile.h"
#include "SettingsPage.h"
#include "SpeedSparkline.h"
#include "StatsPoller.h"
#include "SystemProxy.h"
#include "Paths.h"
#include "ProfileStore.h"
#include "ProfilesPage.h"
#include "RoutingPage.h"
#include "RoutingRule.h"
#include "RoutingRulesDialog.h"
#include "Settings.h"
#include "Subscription.h"
#include "SubscriptionDialog.h"
#include "Theme.h"
#include "support/Motion.h"
#include "ui/M3.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFocusEvent>
#include <QFontDatabase>
#include <QFontInfo>
#include <QHostAddress>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMenu>
#include <QMouseEvent>
#include <QNetworkReply>
#include <QPainter>
#include <QScopeGuard>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextDocument>
#include <QTcpServer>
#include <QTcpSocket>
#include <QVariantAnimation>
#include <QSet>
#include <QSettings>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QWidget>

#include <QtTest>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>

namespace {

bool colorNear(const QColor &a, const QColor &b, int tolerance = 40)
{
    return std::abs(a.red() - b.red()) <= tolerance
           && std::abs(a.green() - b.green()) <= tolerance
           && std::abs(a.blue() - b.blue()) <= tolerance;
}

double contrastRatio(const QColor &a, const QColor &b)
{
    const auto luminance = [](const QColor &color) {
        const auto channel = [](double value) {
            return value <= 0.04045 ? value / 12.92
                                    : std::pow((value + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * channel(color.redF())
            + 0.7152 * channel(color.greenF())
            + 0.0722 * channel(color.blueF());
    };
    const double first = luminance(a);
    const double second = luminance(b);
    return (qMax(first, second) + 0.05) / (qMin(first, second) + 0.05);
}

class PaintCountingMapView : public MapView
{
public:
    using MapView::MapView;
    int paintCount() const { return m_paintCount; }
    void resetPaintCount() { m_paintCount = 0; }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        ++m_paintCount;
        MapView::paintEvent(event);
    }

private:
    int m_paintCount = 0;
};

int countNear(const QImage &img, const QColor &target, int tolerance = 24)
{
    int n = 0;
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            if (colorNear(img.pixelColor(x, y), target, tolerance)) {
                ++n;
            }
        }
    }
    return n;
}

QColor centerPixel(QWidget *widget)
{
    const QImage img = widget->grab().toImage();
    if (img.isNull()) {
        return QColor();
    }
    return img.pixelColor(img.width() / 2, img.height() / 2);
}

int countProfileRows(QTreeWidget *tree)
{
    if (!tree)
        return 0;
    int n = 0;
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        n += tree->topLevelItem(i)->childCount();
    }
    return n;
}

bool selectFirstProfileRow(QTreeWidget *tree)
{
    if (!tree)
        return false;
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem *group = tree->topLevelItem(i);
        if (group->childCount() > 0) {
            tree->setCurrentItem(group->child(0));
            return true;
        }
    }
    return false;
}

bool emitFakeExitGeo(MainWindow *window)
{
    auto *geo = window ? window->findChild<IpGeoLookup *>(QStringLiteral("exitGeoLookup"))
                       : nullptr;
    if (geo == nullptr)
        return false;
    IpGeoLookup::GeoInfo info;
    info.ok = true;
    info.ip = QStringLiteral("203.0.113.7");
    info.countryCode = QStringLiteral("JP");
    info.country = QStringLiteral("Japan");
    info.region = QStringLiteral("Tokyo");
    info.city = QStringLiteral("Tokyo");
    info.isp = QStringLiteral("Test ISP");
    info.lat = 35.68;
    info.lon = 139.69;
    return QMetaObject::invokeMethod(geo, "finished", Qt::DirectConnection,
                                     Q_ARG(IpGeoLookup::GeoInfo, info));
}

QString dumpObjectNames(QWidget *root)
{
    QStringList names;
    for (const QLabel *l : root->findChildren<QLabel *>()) {
        if (!l->objectName().isEmpty()) {
            names << l->objectName();
        }
    }
    for (const QLineEdit *e : root->findChildren<QLineEdit *>()) {
        if (!e->objectName().isEmpty()) {
            names << e->objectName();
        }
    }
    names.sort();
    return names.join(QStringLiteral(", "));
}

QStringList captureModeDisplayNames()
{
    return {
        QStringLiteral("关闭（仅本地端口）"),
        QStringLiteral("系统代理（HTTP/SOCKS 指向本机）"),
        QStringLiteral("TUN 虚拟网卡（全局接管）"),
        QStringLiteral("TPROXY 透明代理（TCP+UDP）"),
        QStringLiteral("REDIRECT 透明代理（仅 TCP）"),
    };
}

CaptureMode::Capabilities allCaptureCapabilities()
{
    CaptureMode::Capabilities caps;
    caps.linuxPlatform = true;
    caps.helperInstalled = true;
    caps.helperSocket = true;
    caps.tunDevice = true;
    caps.nft = true;
    caps.iptables = true;
    caps.ipv6 = true;
    caps.inWheelGroup = true;
    caps.backend = CaptureMode::Backend::Nftables;
    return caps;
}

class LocalHttpResponseServer : public QObject
{
public:
    explicit LocalHttpResponseServer(QObject *parent = nullptr)
        : QObject(parent)
    {
        connect(&m_server, &QTcpServer::newConnection, this, [this]() {
            while (m_server.hasPendingConnections()) {
                QTcpSocket *socket = m_server.nextPendingConnection();
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket]() {
                    if (!socket->readAll().contains("\r\n\r\n"))
                        return;
                    const QByteArray header =
                        "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n"
                        "Connection: close\r\nContent-Length: "
                        + QByteArray::number(m_body.size()) + "\r\n\r\n";
                    socket->write(header + m_body);
                    socket->flush();
                    socket->disconnectFromHost();
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }

    bool listen() { return m_server.listen(QHostAddress::LocalHost, 0); }
    QString url() const
    {
        return QStringLiteral("http://127.0.0.1:%1/subscription").arg(m_server.serverPort());
    }
    void setBody(const QByteArray &body) { m_body = body; }

private:
    QTcpServer m_server;
    QByteArray m_body;
};

struct CaptureUiStateGuard
{
    int mode = 0;
    int port = 0;
    int socksPort = 10808;
    int httpPort = 10809;
    int apiPort = 10085;
    bool rejectAllUdp = false;
    bool dnsEnabled = false;
    QString corePath;
    SettingsPage *page = nullptr;

    CaptureUiStateGuard()
    {
        const Settings &s = Settings::instance();
        mode = s.captureMode();
        port = s.capturePort();
        socksPort = s.socksPort();
        httpPort = s.httpPort();
        apiPort = s.apiPort();
        rejectAllUdp = s.redirectRejectAllUdp();
        dnsEnabled = s.dnsEnabled();
        corePath = s.corePath();
    }

    ~CaptureUiStateGuard()
    {
        Settings &s = Settings::instance();
        s.setCapturePort(0);
        s.setSocksPort(socksPort);
        s.setHttpPort(httpPort);
        s.setApiPort(apiPort);
        s.setCaptureMode(mode);
        if (port > 0)
            s.setCapturePort(port);
        s.setRedirectRejectAllUdp(rejectAllUdp);
        s.setDnsEnabled(dnsEnabled);
        s.setCorePath(corePath);
        CaptureMode::clearTestingOverrides();
        CaptureMode::setSocketPathForTesting(
            Paths::dataDir() + QStringLiteral("/no-host-capture.sock"));
        if (page != nullptr)
            page->reload();
    }
};

} // namespace

class GuiWiringTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();

    void resourcesAreMounted();
    void mainWindowConstructsShowsAndGrabs();
    void statusDotFollowsConnectionState();
    void mapVisibilityFollowsPageSwitch();
    void mapOpacityAndMotionPolicy();
    void m3MotionLifecycle();
    void themeRetainsLogSelectionAndTypography();
    void profileSearchFiltersAndUpdatesCount();
    void mapMarkerOnlyAppearsWhenConnected();
    void startClickDoesNotOptimisticallyReportConnected();
    void drawerOnlyOnMainPage();
    void drawerHeaderShowsNodeProtocolAndSpeed();
    void sheetDockRowHasBlocksInFixedOrder();
    void connectButtonFollowsThreeStates();
    void nodeBlockOpensQuickSwitchAndSwitchingUpdatesSummary();
    void settingsGroupsStayInSingleColumn();
    void settingsIconsFollowTheme();
    void settingsRowsHaveNoDeadGapOrTruncation();
    void sheetDetailRowsFollowSelection();
    void expandedShowsIpBarAndSpeedDetail();
    void ipBarOpensDetailAndBackReturns();
    void removingConnectedNodeConvergesUi();
    void disconnectClearsConnectionInsight();
    void collapsedLatencyAndCardSpeed();
    void mapRouteApi();
    void mapLabelsDedupeLocalOriginAndHops();
    void compactWindowKeepsSkeleton();
    void hudExitChipNeverElides();
    void dockUnifiesCaptureModeControl();
    void inspectorExpandButtonSlideAndMask();
    void inspectorOverviewHasSingleColumnLinkAndCompactMetrics();
    void ipDetailPageCompactGridAndActions();

    void profileFilterChipsNarrowToSubscription();
    void logLevelFiltersAndAutoscrollToggle();
    void appLogReachesLogPage();
    void m3InputsClampBoundaries();
    void accentPaletteSwitchAndPersistence();
    void mapBackgroundFollowsAccentPalette();
    void themeAccentSourcesStayConsistent();
    void mapOpacityZeroClearsPreviousFrame();
    void mapOpacityOnlyAffectsBaseLayer();
    void mapRepaintsAfterDirectThemeApply();
    void settingsRuntimeRowDropsRemovedCopy();
    void destructiveButtonsMeetContrastInBothThemes();
    void routingGeoIconsFollowTheme();
    void disabledCustomControlsUseDisabledPalette();
    void chipActiveStateReservesIndicatorWidth();
    void hudSeparatorsBlendWithBackground();
    void keyboardFocusIndicatorsForDropdownAndSwatch();
    void settingsAccentSwatchesFollowReload();
    void uiCopyHasNoEscapedPercentOrTypo();
    void expandedOverviewBadgeShowsStatus();
    void bottomSheetBindsLinkExitAndRuntime();
    void bottomSheetSpeedSamplingAndSummaryState();
    void profileQuickActionsAndBatchBar();
    void m3ExpressiveLibraryAndQuotaCard();
    void p0p2SettingsAndNodeEditor();
    void routingPageAndSubscriptionDialog();
    void captureScreenshotsWhenRequested();
    void captureMapAccentScreenshotsWhenRequested();
    void sidebarSwitchMovesOnlyPill();
    void sidebarPillMotionPixelAssertions();
    void sidebarOnlyPillMovesPixelAssertions();
    void captureModeSettingsUi();
    void captureModeTrayMenuAndBusyState();
    void nodeSelectionAndActionGestures();
    void latencyBatchCancellationAndClassification();
    void latencyPersistsBeforeProbeRetirement();
    void latencySynchronousFailuresYieldAndSaveOnce();
    void latencyEditsAndOverlappingRequests();
    void latencyUpdatesKeepLargeTreeStable();
    void latencyIdentitySortingAndRollback();
    void restoreAndBrowsePreserveLastConnection();
    void failedRetryRestoresPrimaryAction();
    void liveQuickSwitchUsesLastRequest();
    void routingChoiceKeepsDraftRules();
    void subscriptionRowPreservesScheduleAndRollsBack();
    void subscriptionDialogKeepsControlsVisible();
    void subscriptionRefreshTracksIdentityAndRequestOrder();
    void subscriptionEmptyParsePreservesExistingNodes();
    void manualPasteImportAppendsInsteadOfReplacing();
    void logMaxLinesSelectionRetainsLines();

private:
    MainWindow *m_window = nullptr;
    QString m_dumpAllNames;

    std::unique_ptr<QTemporaryDir> m_tmp;
};

void GuiWiringTest::initTestCase()
{
    m_tmp = std::make_unique<QTemporaryDir>();
    QVERIFY2(m_tmp->isValid(), "临时目录创建失败（磁盘满或无写权限），无法隔离数据目录");
    Paths::setOverrideRoot(m_tmp->path());
    // Never talk to a real capture helper installed on the host: GUI tests use
    // an isolated socket path under the temporary directory unless a test
    // explicitly installs its own fake helper.
    CaptureMode::setSocketPathForTesting(
        Paths::dataDir() + QStringLiteral("/no-host-capture.sock"));

    AppLog::instance().setFileLoggingEnabled(false);
    AppLog::instance().clear();

    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_tmp->path());

    Settings::instance().resetToDefaults();

    QVERIFY2(!XrayaGuiTest::writeProfilesJson(Paths::dataDir()).isEmpty(),
             "profiles.json 写入失败，后续所有计数断言都会失去意义");

    {
        QSettings qs;
        qs.setValue(QStringLiteral("net/socksPort"), 21808);
        qs.setValue(QStringLiteral("net/httpPort"), 21809);
        qs.setValue(QStringLiteral("core/path"), QStringLiteral("/usr/bin/xray"));
        qs.sync();
    }

    QApplication::setApplicationName(QStringLiteral("Xraya"));
    Theme::apply(*qApp);

    m_window = new MainWindow;
    m_window->resize(1280, 800);
    m_window->show();
    QApplication::processEvents();

    m_dumpAllNames = dumpObjectNames(m_window);
}

void GuiWiringTest::cleanupTestCase()
{
    delete m_window;
    m_window = nullptr;
    CaptureMode::clearTestingOverrides();
}

void GuiWiringTest::resourcesAreMounted()
{
    QFile qss(QStringLiteral(":/theme/app.qss"));
    QVERIFY2(qss.open(QIODevice::ReadOnly | QIODevice::Text),
             ":/theme/app.qss 打不开 —— CMakeLists 没有给 xraya_gui_tests 挂 theme 资源");
    const QString sheet = QString::fromUtf8(qss.readAll());
    qss.close();
    QVERIFY(sheet.contains(QStringLiteral("QLineEdit")));
    QCOMPARE(Theme::palette().success.name(), QStringLiteral("#3ddc97"));

    QFile map(QStringLiteral(":/map/world.json"));
    QVERIFY2(map.open(QIODevice::ReadOnly),
             ":/map/world.json 打不开 —— CMakeLists 没有给 xraya_gui_tests 挂 mapdata 资源");
    const QByteArray mapJson = map.readAll();
    map.close();
    QVERIFY(mapJson.contains("\"points\""));

    const QStringList icons = {
        QStringLiteral(":/icons/map.svg"),    QStringLiteral(":/icons/nodes.svg"),
        QStringLiteral(":/icons/log.svg"),    QStringLiteral(":/icons/settings.svg"),
        QStringLiteral(":/icons/power.svg"),  QStringLiteral(":/icons/close.svg"),
    };
    for (const QString &path : icons) {
        QVERIFY2(!QIcon(path).isNull(),
                 qPrintable(QStringLiteral("图标资源缺失：%1").arg(path)));
    }

    const QStringList newIcons = {
        QStringLiteral(":/icons/arrow-back.svg"),   QStringLiteral(":/icons/download.svg"),
        QStringLiteral(":/icons/folder-open.svg"),  QStringLiteral(":/icons/image.svg"),
    };
    for (const QString &path : newIcons) {
        QVERIFY2(!QIcon(path).isNull(),
                 qPrintable(QStringLiteral("新增图标资源缺失：%1").arg(path)));
    }

    const QStringList fonts = {
        QStringLiteral(":/fonts/NotoSansSC-Regular.otf"),
        QStringLiteral(":/fonts/JetBrainsMono-Regular.ttf"),
    };
    for (const QString &path : fonts) {
        QFile font(path);
        QVERIFY2(font.open(QIODevice::ReadOnly),
                 qPrintable(QStringLiteral("字体资源打不开：%1").arg(path)));
        QVERIFY2(font.size() > 1000,
                 qPrintable(QStringLiteral("字体资源过小（%1 字节）：%2")
                                .arg(font.size()).arg(path)));
    }
    QVERIFY2(QFontDatabase::families().contains(QStringLiteral("Noto Sans SC")),
             "自带 Noto Sans SC 没有注册成功（字体资源可能未挂载）");
    QVERIFY2(!qApp->styleSheet().contains(QStringLiteral("font-family:")),
             "QSS 里仍有 font-family 声明：会覆盖用户的桌面字体设置");

    QVERIFY(!qApp->styleSheet().isEmpty());
}

void GuiWiringTest::mainWindowConstructsShowsAndGrabs()
{
    QVERIFY(m_window != nullptr);
    QVERIFY(m_window->isVisible());

    const QPixmap shot = m_window->grab();
    QVERIFY2(!shot.isNull(), "MainWindow::grab() 返回空 pixmap");
    QCOMPARE(shot.size(), QSize(1280, 800));

    const QImage img = shot.toImage();

    QSet<QRgb> distinct;
    for (int y = 0; y < img.height(); y += 4) {
        for (int x = 0; x < img.width(); x += 4) {
            distinct.insert(img.pixel(x, y));
        }
    }
    QVERIFY2(distinct.size() > 32,
             qPrintable(QStringLiteral("整窗只有 %1 种颜色，说明界面没有真正渲染")
                            .arg(distinct.size())));

    const QColor mapLand = Theme::palette().mapLand;
    const int landPixels = countNear(img, mapLand, 10);
    QVERIFY2(landPixels > 500,
             qPrintable(QStringLiteral("陆地色像素只有 %1 个（预期 >500），地图数据可能没画上")
                            .arg(landPixels)));
}

void GuiWiringTest::statusDotFollowsConnectionState()
{
    auto *dot = m_window->findChild<QLabel *>(QStringLiteral("statusDot"));
    QVERIFY2(dot != nullptr,
             qPrintable(QStringLiteral("找不到 statusDot。现有 objectName：%1").arg(m_dumpAllNames)));
    auto *statusText = m_window->findChild<QLabel *>(QStringLiteral("statusText"));
    QVERIFY2(statusText != nullptr, qPrintable(m_dumpAllNames));

    const bool okConnected = QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Connected)));
    QVERIFY2(okConnected, "onConnectionStateChanged 不是可反射调用的槽（签名被改过？）");
    QApplication::processEvents();

    QCOMPARE(dot->property("running").toBool(), true);
    QCOMPARE(statusText->text(), QStringLiteral("已连接"));

    const QColor green = centerPixel(dot);
    QVERIFY2(colorNear(green, QColor(0x3D, 0xDC, 0x97), 40),
             qPrintable(QStringLiteral("连接态灯色应为绿(#3DDC97)，实际 %1").arg(green.name())));

    const bool okDisconnected = QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Disconnected)));
    QVERIFY2(okDisconnected, "onConnectionStateChanged 调用失败");
    QApplication::processEvents();

    QCOMPARE(dot->property("running").toBool(), false);
    QCOMPARE(statusText->text(), QStringLiteral("已停止"));

    const QColor gray = centerPixel(dot);
    QVERIFY2(colorNear(gray, QColor(0x24, 0x26, 0x2E), 40),
             qPrintable(QStringLiteral("断开态灯色应为灰(#24262E)，实际 %1").arg(gray.name())));
    QVERIFY(!colorNear(gray, QColor(0x3D, 0xDC, 0x97), 30));
}

void GuiWiringTest::mapVisibilityFollowsPageSwitch()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    QVERIFY2(nav != nullptr, qPrintable(m_dumpAllNames));
    auto *pane = m_window->findChild<MapPane *>();
    QVERIFY2(pane != nullptr, "找不到 MapPane");

    nav->setCurrentRow(0);
    QApplication::processEvents();
    QVERIFY2(pane->isMapVisible(), "概览页地图应当可见");

    for (int page : {1, 2, 3, 4}) {
        nav->setCurrentRow(page);
        QApplication::processEvents();
        QVERIFY2(!pane->isMapVisible(),
                 qPrintable(QStringLiteral("切到第 %1 页后地图应当不可见").arg(page)));
    }

    nav->setCurrentRow(0);
    QApplication::processEvents();
    QVERIFY2(pane->isMapVisible(), "切回概览页后地图应当恢复可见");
}

void GuiWiringTest::mapOpacityAndMotionPolicy()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *pane = m_window->findChild<MapPane *>();
    QVERIFY(nav && pane);
    auto *map = pane->mapView();
    const auto old = m_window->mapOpacity();
    const auto restore = qScopeGuard([&] {
        nav->setCurrentRow(0);
        map->setMarkerActive(false);
        map->setContentOpacity(1.0);
        m_window->setMapOpacity(old);
    });
    nav->setCurrentRow(0);
    m_window->setMapOpacity(25);
    map->setMarkerActive(true);
    const auto running = [](QObject *owner) {
        for (auto *animation : owner->findChildren<QVariantAnimation *>()) {
            if (animation->state() == QAbstractAnimation::Running)
                return true;
        }
        return false;
    };
    QTRY_COMPARE(map->backgroundOpacity(), 0.25);
    QTRY_VERIFY_WITH_TIMEOUT(map->contentOpacity() > 0.99, 3000);
    QCOMPARE(running(map), Motion::enabled());
    for (int i = 0; i < 3; ++i) {
        nav->setCurrentRow(1);
        QVERIFY(!running(map));
        QCOMPARE(map->contentOpacity(), 0.0);
        QCOMPARE(map->backgroundOpacity(), 0.25);
        nav->setCurrentRow(0);
        if (!Motion::enabled())
            QCOMPARE(map->contentOpacity(), 1.0);
        QTest::qWait(35);
        QVERIFY(map->contentOpacity() > 0.0 && map->contentOpacity() <= 1.0);
    }
    m_window->setMapOpacity(15);
    QCOMPARE(map->backgroundOpacity(), 0.15);
    QCOMPARE(map->contentOpacity(), 1.0);
    pane->setMapVisible(false, false);
    QCOMPARE(map->contentOpacity(), 0.0);
    QCOMPARE(map->backgroundOpacity(), 0.15);
    QVERIFY(!running(map));
    pane->setMapVisible(true, false);
    QCOMPARE(map->contentOpacity(), 1.0);
    QCOMPARE(map->backgroundOpacity(), 0.15);
    M3::LinearProgress progress;
    progress.setIndeterminate(true);
    progress.show();
    QCOMPARE(running(&progress), Motion::enabled());
    progress.hide();
    QVERIFY(!running(&progress));
    M3::Slider slider;
    slider.show();
    QTest::mousePress(&slider, Qt::LeftButton);
    QCOMPARE(running(&slider), Motion::enabled());
    QTest::mouseRelease(&slider, Qt::LeftButton);
}

void GuiWiringTest::m3MotionLifecycle()
{
    const auto running = [](QObject *owner) {
        int count = 0;
        for (auto *animation : owner->findChildren<QVariantAnimation *>())
            count += animation->state() == QAbstractAnimation::Running;
        return count;
    };
    M3::PillButton button(QStringLiteral("Loading"));
    button.setLoading(true);
    QCOMPARE(running(&button), 0);
    button.show();
    QCOMPARE(running(&button), Motion::enabled() ? 1 : 0);
    button.hide();
    QCOMPARE(running(&button), 0);
    button.show();
    QCOMPARE(running(&button), Motion::enabled() ? 1 : 0);
    button.setLoading(false);
    QCOMPARE(running(&button), 0);
    button.morphTo(1.0);
    QTest::qWait(45);
    button.morphTo(0.0);
    QTest::qWait(45);
    button.morphTo(1.0);
    QTRY_COMPARE_WITH_TIMEOUT(button.morphProgress(), 1.0, 500);
    M3::Switch toggle;
    toggle.show();
    toggle.setChecked(true);
    QTest::qWait(40);
    toggle.setChecked(false);
    QTest::qWait(40);
    toggle.setChecked(true);
    QTRY_COMPARE_WITH_TIMEOUT(toggle.thumbProgress(), 1.0, 500);
    QTRY_COMPARE_WITH_TIMEOUT(running(&toggle), 0, 500);
    if (!Motion::enabled())
        QCOMPARE(running(&button), 0);
}

void GuiWiringTest::themeRetainsLogSelectionAndTypography()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *view = m_window->findChild<QPlainTextEdit *>(QStringLiteral("logView"));
    QVERIFY(nav && view);
    const auto previous = m_window->themeMode();
    const auto restore = qScopeGuard([&] {
        m_window->setThemeMode(previous);
        nav->setCurrentRow(0);
    });
    m_window->setThemeMode(0);
    nav->setCurrentRow(3);
    for (int i = 0; i < 90; ++i) {
        const auto line = QStringLiteral("Color sample %1").arg(i);
        QVERIFY(QMetaObject::invokeMethod(m_window, "onConnectionLog", Qt::DirectConnection,
                                          Q_ARG(QString, line)));
    }
    QCoreApplication::processEvents();
    auto selected = view->document()->find(QStringLiteral("Color sample 45"));
    QVERIFY(!selected.isNull());
    view->setTextCursor(selected);
    auto *scroll = view->verticalScrollBar();
    QVERIFY(scroll->maximum() > 0);
    scroll->setValue(scroll->maximum() / 2);
    const int position = scroll->value();
    const auto text = view->toPlainText();
    for (int mode : {1, 0}) {
        m_window->setThemeMode(mode);
        QCoreApplication::processEvents();
        QCOMPARE(view->toPlainText(), text);
        QCOMPARE(view->textCursor().selectedText(), QStringLiteral("Color sample 45"));
        QCOMPARE(view->textCursor().charFormat().foreground().color(), Theme::palette().onSurfaceVariant);
        QCOMPARE(scroll->value(), position);
        const auto titles = m_window->findChildren<QLabel *>(QStringLiteral("pageTitle"));
        QVERIFY(!titles.isEmpty());
        for (auto *title : titles) {
            title->ensurePolished();
            QCOMPARE(title->font().pixelSize(), 24);
            QVERIFY(title->font().bold());
        }
        for (auto *subtitle : m_window->findChildren<QLabel *>(QStringLiteral("pageSubtitle"))) {
            subtitle->ensurePolished();
            QCOMPARE(subtitle->font().pixelSize(), 13);
        }
    }
}

void GuiWiringTest::drawerOnlyOnMainPage()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *sheet = m_window->findChild<BottomSheet *>();
    auto *pane = m_window->findChild<MapPane *>();
    QVERIFY2(nav != nullptr, qPrintable(m_dumpAllNames));
    QVERIFY2(sheet != nullptr, "找不到 BottomSheet —— 抽屉不能消失（它是主界面的核心交互）");
    QVERIFY2(pane != nullptr, "找不到 MapPane");

    QWidget *ancestor = sheet->parentWidget();
    while (ancestor && ancestor->objectName() != QStringLiteral("pageStack"))
        ancestor = ancestor->parentWidget();
    QVERIFY2(ancestor != nullptr, "抽屉的祖先链上没有 pageStack —— 页面栈结构被改坏了");
    auto *stack = qobject_cast<QStackedWidget *>(ancestor);
    QVERIFY2(stack != nullptr, "pageStack 不是 QStackedWidget");
    QCOMPARE(stack->count(), 5);
    QVERIFY2(stack->widget(0) == pane,
             "页 0 必须是 MapPane —— 抽屉的宿主页面只能是主界面");

    for (int page : {1, 2, 3, 4}) {
        QWidget *w = stack->widget(page);
        QVERIFY2(w != nullptr, qPrintable(QStringLiteral("页 %1 是空的").arg(page)));
        QVERIFY2(w->findChild<BottomSheet *>() == nullptr,
                 qPrintable(QStringLiteral("页 %1 里居然有 BottomSheet —— 抽屉又跑出主界面了")
                                .arg(page)));
    }

    nav->setCurrentRow(0);
    QApplication::processEvents();
    QVERIFY2(stack->currentIndex() == 0, "选中主界面后 pageStack 应停在页 0");
    QVERIFY2(sheet->isVisible(), "主界面上抽屉必须可见（它是地图详情的入口）");
    QCOMPARE(sheet->geometry(), pane->rect());
    auto *dock = sheet->findChild<QWidget *>(QStringLiteral("sheetDock"));
    auto *inspector = sheet->findChild<QWidget *>(QStringLiteral("inspectorPanel"));
    QVERIFY2(dock != nullptr, "找不到底部单行控制坞 #sheetDock");
    QVERIFY2(inspector != nullptr, "找不到右侧详情抽屉 #inspectorPanel");
    QVERIFY2(dock->isVisible(), "主界面上底部控制坞必须可见");
    QVERIFY2(!inspector->isVisible(), "默认收起态不应显示右侧 Inspector");
    QVERIFY2(dock->height() >= 68 && dock->height() <= 76,
             qPrintable(QStringLiteral("收起态控制坞高度 %1px 超出 68–76px")
                            .arg(dock->height())));
    {
        const QRect dockRect(dock->mapTo(pane, QPoint(0, 0)), dock->size());
        QCOMPARE(dockRect.left(), pane->overlayLeftInset() + 16);
        QCOMPARE(dockRect.right(), pane->width() - 17);
        QCOMPARE(dockRect.bottom(), pane->height() - 13);
    }

    for (int page : {1, 2, 3, 4}) {
        nav->setCurrentRow(page);
        QApplication::processEvents();
        QCOMPARE(stack->currentIndex(), page);
        QVERIFY2(!sheet->isVisible(),
                 qPrintable(QStringLiteral("切到第 %1 页后抽屉仍然可见 —— 又回到"
                                           "「所有界面都有抽屉」了").arg(page)));
    }

    nav->setCurrentRow(0);
    QApplication::processEvents();
    QVERIFY2(sheet->isVisible(), "切回主界面后抽屉应当恢复可见");

    nav->setCurrentRow(1);
    QApplication::processEvents();
    auto *profilesPage = stack->widget(1);
    QVERIFY2(profilesPage->findChild<QLineEdit *>(QStringLiteral("profileSearch")) != nullptr,
             "页 1（节点）里找不到 #profileSearch —— 页面没被真正挂进 pageStack？");
    QVERIFY2(profilesPage->findChild<QTreeWidget *>(QStringLiteral("profileTree")) != nullptr,
             "页 1（节点）里找不到 #profileTree —— 节点页已改成两级分组树，"
             "旧的扁平 #profileList 不再存在");

    nav->setCurrentRow(3);
    QApplication::processEvents();
    auto *logPage = stack->widget(3);
    QVERIFY2(logPage->findChild<QWidget *>(QStringLiteral("logView")) != nullptr,
             "页 3（日志）里找不到 #logView");

    nav->setCurrentRow(2);
    QApplication::processEvents();
    QVERIFY2(stack->widget(2)->findChild<QWidget *>(QStringLiteral("routingRuleList")) != nullptr,
             "页 2（规则）里找不到 #routingRuleList");

    nav->setCurrentRow(4);
    QApplication::processEvents();
    auto *settingsPage = stack->widget(4);
    QVERIFY2(settingsPage->findChild<SettingsPage *>() != nullptr,
             "页 4（设置）里找不到 SettingsPage");

    nav->setCurrentRow(0);
    QApplication::processEvents();
}

void GuiWiringTest::drawerHeaderShowsNodeProtocolAndSpeed()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *sheet = m_window->findChild<BottomSheet *>();
    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    auto *tree = m_window->findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY(sheet != nullptr);
    QVERIFY(nav != nullptr);
    QVERIFY(search != nullptr);
    QVERIFY(tree != nullptr);

    nav->setCurrentRow(0);
    QApplication::processEvents();
    sheet->setSnap(BottomSheet::Snap::Collapsed, /*animate=*/false);
    QApplication::processEvents();

    auto *summary = sheet->findChild<QLabel *>(QStringLiteral("sheetSummary"));
    auto *protocol = sheet->findChild<QLabel *>(QStringLiteral("sheetProtocol"));
    auto *speed = sheet->findChild<QLabel *>(QStringLiteral("sheetSpeed"));
    QVERIFY2(summary != nullptr, "控制坞里找不到 #sheetSummary（当前节点）");
    QVERIFY2(protocol != nullptr, "控制坞里找不到 #sheetProtocol（协议标签）");
    QVERIFY2(speed != nullptr, "控制坞里找不到 #sheetSpeed（速度）");

    const int ySummary = summary->mapTo(sheet, QPoint(0, summary->height() / 2)).y();
    const int ySpeed = speed->mapTo(sheet, QPoint(0, speed->height() / 2)).y();
    auto *nodeBlock = sheet->findChild<QWidget *>(QStringLiteral("summaryNodeBlock"));
    auto *speedBlock = sheet->findChild<QWidget *>(QStringLiteral("summarySpeedBlock"));
    auto *dock = sheet->findChild<QWidget *>(QStringLiteral("sheetDock"));
    auto *controls = sheet->findChild<QWidget *>(QStringLiteral("sheetDockControls"));
    auto *actions = sheet->findChild<QWidget *>(QStringLiteral("sheetActions"));
    QVERIFY2(nodeBlock != nullptr, "找不到 #summaryNodeBlock");
    QVERIFY2(speedBlock != nullptr, "找不到 #summarySpeedBlock");
    QVERIFY2(dock != nullptr, "找不到 #sheetDock");
    QVERIFY2(controls != nullptr, "找不到 #sheetDockControls");
    QVERIFY2(actions != nullptr, "找不到 #sheetActions");
    QVERIFY2(dock->height() >= 68 && dock->height() <= 76,
             qPrintable(QStringLiteral("控制坞高度 %1px 超出 68–76px").arg(dock->height())));
    QVERIFY2(qAbs(ySummary - ySpeed) <= 4,
             qPrintable(QStringLiteral("节点与速度不在同一行：y = %1 / %2"
                                       "（节点块 h=%3 y=%4，速度块 h=%5 y=%6，"
                                       "控制坞 h=%7）")
                            .arg(ySummary).arg(ySpeed)
                            .arg(nodeBlock->height()).arg(nodeBlock->y())
                            .arg(speedBlock->height()).arg(speedBlock->y())
                            .arg(dock->height())));

    const QPoint nodeCenter = nodeBlock->mapTo(sheet, nodeBlock->rect().center());
    const QPoint controlsCenter = controls->mapTo(sheet, controls->rect().center());
    const QPoint speedCenter = speedBlock->mapTo(sheet, speedBlock->rect().center());
    const QPoint actionsCenter = actions->mapTo(sheet, actions->rect().center());
    QVERIFY2(qAbs(nodeCenter.y() - controlsCenter.y()) <= 4
                 && qAbs(nodeCenter.y() - actionsCenter.y()) <= 4,
             "节点 / 模式+路由 / 速率 / 动作不在控制坞同一行");
    QVERIFY(nodeCenter.x() < controlsCenter.x());
    QVERIFY(controlsCenter.x() < speedCenter.x());
    QVERIFY(speedCenter.x() < actionsCenter.x());

    auto *meta = sheet->findChild<QLabel *>(QStringLiteral("sheetSummaryMeta"));
    QVERIFY(meta != nullptr);
    QVERIFY2(meta->mapTo(nodeBlock, QPoint(0, meta->height())).y() <= nodeBlock->height(),
             qPrintable(QStringLiteral("节点块元信息行超出块底：meta 底=%1，块高=%2")
                            .arg(meta->mapTo(nodeBlock, QPoint(0, meta->height())).y())
                            .arg(nodeBlock->height())));

    const int xSummary = summary->mapTo(sheet, QPoint(0, 0)).x();
    const int xSpeed = speed->mapTo(sheet, QPoint(0, 0)).x();
    QVERIFY2(xSummary < xSpeed,
             qPrintable(QStringLiteral("节点名应在速度左边：x = %1 / %2").arg(xSummary).arg(xSpeed)));

    search->setText(QStringLiteral("东京"));
    QApplication::processEvents();
    QVERIFY2(selectFirstProfileRow(tree), "东京过滤后找不到可选的节点行");
    QApplication::processEvents();

    QCOMPARE(protocol->text(), QStringLiteral("Trojan"));
    QVERIFY2(protocol->isVisibleTo(sheet), "协议标签 #sheetProtocol 必须可见");
    QVERIFY2(meta->text().contains(QStringLiteral("tcp"))
                 && meta->text().contains(QStringLiteral("TLS")),
             qPrintable(QStringLiteral("节点副行没写传输/安全：%1").arg(meta->text())));
    QVERIFY2(summary->text().contains(QStringLiteral("东京")),
             qPrintable(QStringLiteral("节点名那格没跟着选中变化：%1").arg(summary->text())));
    QVERIFY2(protocol->fontMetrics().horizontalAdvance(protocol->text()) <= protocol->width(),
             "协议标签文字被截断");

    QCOMPARE(speed->text(), QStringLiteral("—"));
    QVERIFY2(!speed->text().contains(QStringLiteral("0 B/s")),
             "速度格显示了 B/s 数字 —— 目前没有真实速率数据源，"
             "任何具体数字都是编出来的");

    auto *spark = sheet->findChild<QWidget *>(QStringLiteral("speedSparkline"));
    QVERIFY2(spark != nullptr, "抽屉里找不到 #speedSparkline（速度折线图那一格）");
    {
        const QImage img = spark->grab().toImage();
        int colored = 0;
        for (int y = 0; y < img.height(); ++y) {
            for (int x = 0; x < img.width(); ++x) {
                const QColor c = img.pixelColor(x, y);
                if (c.alpha() > 0 && (qAbs(c.red() - c.green()) > 24
                                      || qAbs(c.green() - c.blue()) > 24)) {
                    ++colored;
                }
            }
        }
        QVERIFY2(colored == 0,
                 qPrintable(QStringLiteral("没有速率数据时折线图画出了 %1 个彩色像素 —— "
                                           "那是一条伪造的曲线").arg(colored)));
    }

    auto *stats = m_window->findChild<StatsPoller *>();
    QVERIFY2(stats != nullptr, "找不到 StatsPoller");
    for (int frame = 0; frame < 3; ++frame) {
        QVERIFY(QMetaObject::invokeMethod(stats, "sampled", Qt::DirectConnection,
                                          Q_ARG(qint64, 0), Q_ARG(qint64, 0),
                                          Q_ARG(bool, false)));
        QApplication::processEvents();
    }
    QVERIFY2(speed->text() == QStringLiteral("—"),
             qPrintable(QStringLiteral("读到 0 之后速度格是「%1」——"
                                       "这个数据源给不出可信的 0，不能显示成 0 B/s")
                            .arg(speed->text())));

    QVERIFY(QMetaObject::invokeMethod(stats, "sampled", Qt::DirectConnection,
                                      Q_ARG(qint64, 0), Q_ARG(qint64, 12345),
                                      Q_ARG(bool, false)));
    QApplication::processEvents();
    QVERIFY2(speed->text() != QStringLiteral("—"),
             "喂了非零样本速度格仍是 — —— 防线把真实数据也吞了");

    search->clear();
    QApplication::processEvents();
}

void GuiWiringTest::sheetDockRowHasBlocksInFixedOrder()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *sheet = m_window->findChild<BottomSheet *>();
    QVERIFY(nav != nullptr);
    QVERIFY(sheet != nullptr);

    nav->setCurrentRow(0);
    QApplication::processEvents();
    sheet->setSnap(BottomSheet::Snap::Collapsed, /*animate=*/false);
    QApplication::processEvents();

    auto *dock = sheet->findChild<QWidget *>(QStringLiteral("sheetDock"));
    auto *nodeBlock = sheet->findChild<QWidget *>(QStringLiteral("summaryNodeBlock"));
    auto *controls = sheet->findChild<QWidget *>(QStringLiteral("sheetDockControls"));
    auto *speedBlock = sheet->findChild<QWidget *>(QStringLiteral("summarySpeedBlock"));
    auto *actionBlock = sheet->findChild<QWidget *>(QStringLiteral("sheetActions"));
    auto *modeButton = sheet->findChild<M3::PillButton *>(QStringLiteral("captureModeButton"));
    auto *routing = sheet->findChild<M3::SegmentedControl *>(QStringLiteral("sheetRoutingControl"));
    auto *expand = sheet->findChild<QPushButton *>(QStringLiteral("sheetExpandButton"));
    auto *connect = sheet->findChild<QPushButton *>(QStringLiteral("primaryButton"));
    QVERIFY2(dock != nullptr, "找不到 #sheetDock（底部单行控制坞）");
    QVERIFY2(nodeBlock != nullptr, "找不到 #summaryNodeBlock（节点/协议块）");
    QVERIFY2(controls != nullptr, "找不到 #sheetDockControls（接管模式+路由分段）");
    QVERIFY2(speedBlock != nullptr, "找不到 #summarySpeedBlock（速度块）");
    QVERIFY2(actionBlock != nullptr, "找不到 #sheetActions（连接控制块）");
    QVERIFY2(modeButton != nullptr, "控制坞缺少唯一接管模式控件 #captureModeButton");
    QVERIFY2(routing != nullptr, "控制坞缺少路由分段 #sheetRoutingControl");
    QVERIFY2(expand != nullptr, "控制坞缺少展开按钮 #sheetExpandButton");
    QVERIFY2(connect != nullptr, "控制坞缺少主连接按钮 #primaryButton");

    auto verifyRow = [&](const char *label) {
        QVERIFY2(dock->height() >= 68 && dock->height() <= 76,
                 qPrintable(QStringLiteral("%1: 控制坞高度 %2px 超出 68–76px")
                                .arg(QString::fromLatin1(label)).arg(dock->height())));
        const QPoint nodeCenter = nodeBlock->mapTo(sheet, nodeBlock->rect().center());
        const QPoint controlsCenter = controls->mapTo(sheet, controls->rect().center());
        const QPoint speedCenter = speedBlock->mapTo(sheet, speedBlock->rect().center());
        const QPoint actionCenter = actionBlock->mapTo(sheet, actionBlock->rect().center());
        QVERIFY2(qAbs(nodeCenter.y() - controlsCenter.y()) <= 4
                     && qAbs(nodeCenter.y() - speedCenter.y()) <= 4
                     && qAbs(nodeCenter.y() - actionCenter.y()) <= 4,
                 qPrintable(QStringLiteral("%1: 四块不在同一行：y = %2 / %3 / %4 / %5")
                                .arg(QString::fromLatin1(label))
                                .arg(nodeCenter.y()).arg(controlsCenter.y())
                                .arg(speedCenter.y()).arg(actionCenter.y())));
        QVERIFY(nodeCenter.x() < controlsCenter.x());
        QVERIFY(controlsCenter.x() < speedCenter.x());
        QVERIFY(speedCenter.x() < actionCenter.x());

        const QRect dockRect(dock->mapTo(sheet, QPoint(0, 0)), dock->size());
        QWidget *blocks[] = {nodeBlock, controls, speedBlock, actionBlock};
        for (QWidget *block : blocks) {
            const QRect r(block->mapTo(sheet, QPoint(0, 0)), block->size());
            QVERIFY2(dockRect.contains(r),
                     qPrintable(QStringLiteral("%1: 块 %2 溢出控制坞")
                                    .arg(QString::fromLatin1(label), block->objectName())));
            QVERIFY2(block->width() >= 90,
                     qPrintable(QStringLiteral("%1: 块 %2 只有 %3px 宽")
                                    .arg(QString::fromLatin1(label), block->objectName())
                                    .arg(block->width())));
        }
        for (int i = 0; i + 1 < 4; ++i) {
            const QRect a(blocks[i]->mapTo(sheet, QPoint(0, 0)), blocks[i]->size());
            const QRect b(blocks[i + 1]->mapTo(sheet, QPoint(0, 0)), blocks[i + 1]->size());
            QVERIFY2(a.right() < b.left(),
                     qPrintable(QStringLiteral("%1: %2 与 %3 重叠")
                                    .arg(QString::fromLatin1(label), blocks[i]->objectName(),
                                         blocks[i + 1]->objectName())));
        }
    };

    QVERIFY(modeButton->isVisible() && routing->isVisible());
    QVERIFY(expand->isVisible() && connect->isVisible());
    QCOMPARE(routing->count(), 3);
    QVERIFY2(!modeButton->text().isEmpty(), "接管模式按钮没有文案");
    QVERIFY2(modeButton->width() >= modeButton->sizeHint().width(),
             qPrintable(QStringLiteral("接管模式按钮文字被截断：w=%1 hint=%2")
                            .arg(modeButton->width()).arg(modeButton->sizeHint().width())));
    QVERIFY2(routing->width() >= routing->sizeHint().width(),
             qPrintable(QStringLiteral("路由分段文字被截断：w=%1 hint=%2")
                            .arg(routing->width()).arg(routing->sizeHint().width())));
    verifyRow("1280");

    m_window->resize(900, 800);
    QApplication::processEvents();
    verifyRow("900");

    // At 900px width with non-zero traffic, the collapsed speed text must not be truncated.
    auto *stats = m_window->findChild<StatsPoller *>();
    QVERIFY(stats != nullptr);
    QVERIFY(QMetaObject::invokeMethod(stats, "sampled", Qt::DirectConnection,
                                      Q_ARG(qint64, 256 * 1024),
                                      Q_ARG(qint64, 2 * 1024 * 1024),
                                      Q_ARG(bool, false)));
    QApplication::processEvents();
    auto *speed = sheet->findChild<QLabel *>(QStringLiteral("sheetSpeed"));
    QVERIFY(speed != nullptr);
    QVERIFY2(speed->text() != QStringLiteral("—"), "非零样本未更新收起态速率");
    QVERIFY2(speed->fontMetrics().horizontalAdvance(speed->text()) <= speed->width(),
             qPrintable(QStringLiteral("900px 收起态速率被截断：「%1」 need=%2 w=%3")
                            .arg(speed->text())
                            .arg(speed->fontMetrics().horizontalAdvance(speed->text()))
                            .arg(speed->width())));
    QVERIFY(QMetaObject::invokeMethod(stats, "sampled", Qt::DirectConnection,
                                      Q_ARG(qint64, 0), Q_ARG(qint64, 0),
                                      Q_ARG(bool, false)));
    QApplication::processEvents();
    sheet->clearSpeedSamples();
    QApplication::processEvents();

    m_window->resize(1280, 800);
    QApplication::processEvents();
}

void GuiWiringTest::connectButtonFollowsThreeStates()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *sheet = m_window->findChild<BottomSheet *>();
    QVERIFY(nav != nullptr);
    QVERIFY(sheet != nullptr);

    auto *button = sheet->findChild<QPushButton *>(QStringLiteral("primaryButton"));
    QVERIFY2(button != nullptr, "抽屉的第四块里找不到连接按钮");

    nav->setCurrentRow(0);
    QApplication::processEvents();

    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Disconnected))));
    QApplication::processEvents();
    QCOMPARE(button->text(), QStringLiteral("连接"));
    QVERIFY2(button->isEnabled(), "未连接时连接按钮必须可点");

    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Connecting))));
    QApplication::processEvents();
    QCOMPARE(button->text(), QStringLiteral("取消连接"));
    QVERIFY2(button->isEnabled(), "连接中按钮必须可点以取消连接");

    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Connected))));
    QApplication::processEvents();
    QCOMPARE(button->text(), QStringLiteral("断开连接"));
    QVERIFY2(button->isEnabled(), "已连接时同一个按钮必须可点（点击即断开）");

    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Disconnected))));
    QApplication::processEvents();
    QCOMPARE(button->text(), QStringLiteral("连接"));
    QVERIFY(button->isEnabled());
}

void GuiWiringTest::nodeBlockOpensQuickSwitchAndSwitchingUpdatesSummary()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *sheet = m_window->findChild<BottomSheet *>();
    QVERIFY(nav != nullptr);
    QVERIFY(sheet != nullptr);

    nav->setCurrentRow(0);
    QApplication::processEvents();

    sheet->setSnap(BottomSheet::Snap::Collapsed, /*animate=*/false);
    QApplication::processEvents();

    auto *nodeBlock = sheet->findChild<QWidget *>(QStringLiteral("summaryNodeBlock"));
    QVERIFY(nodeBlock != nullptr);
    QTest::mouseClick(nodeBlock, Qt::LeftButton, Qt::NoModifier, nodeBlock->rect().center());
    QApplication::processEvents();

    QVERIFY2(sheet->snap() != BottomSheet::Snap::Collapsed,
             "点击节点块后抽屉没有展开");
    QVERIFY2(sheet->contentStack()->currentIndex() == 1,
             "点击节点块后没有切到节点快捷切换页");

    auto *list = sheet->findChild<QListWidget *>(QStringLiteral("quickSwitchList"));
    QVERIFY2(list != nullptr, "快捷切换页里找不到节点列表");
    QVERIFY2(list->count() > 0, "快捷切换列表是空的（夹具里应有节点）");

    QListWidgetItem *target = nullptr;
    for (int i = 0; i < list->count(); ++i) {
        if (list->item(i)->flags() & Qt::ItemIsEnabled) {
            target = list->item(i);
            break;
        }
    }
    QVERIFY2(target != nullptr, "快捷切换列表里没有可点击的节点");

    const QRect rect = list->visualItemRect(target);
    QVERIFY(rect.isValid());
    QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, rect.center());
    QApplication::processEvents();

    auto *summary = sheet->findChild<QLabel *>(QStringLiteral("sheetSummary"));
    auto *protocol = sheet->findChild<QLabel *>(QStringLiteral("sheetProtocol"));
    QVERIFY(summary != nullptr);
    QVERIFY(protocol != nullptr);
    QVERIFY2(summary->text() != QStringLiteral("未选择节点"),
             "在快捷切换里点了节点，折叠态节点块没有更新");
    QVERIFY2(protocol->text() != QStringLiteral("—"),
             "切换节点后协议没有更新");

    sheet->setContentIndex(0);
    sheet->setSnap(BottomSheet::Snap::Half, /*animate=*/false);
    QApplication::processEvents();
}

void GuiWiringTest::settingsGroupsStayInSingleColumn()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *stack = m_window->findChild<QStackedWidget *>(QStringLiteral("pageStack"));
    QVERIFY(nav != nullptr);
    QVERIFY(stack != nullptr);

    nav->setCurrentRow(4);
    QApplication::processEvents();
    auto *settingsPage = stack->widget(4)->findChild<SettingsPage *>();
    QVERIFY2(settingsPage != nullptr, "页 4 里找不到 SettingsPage");

    const QList<QWidget *> groups =
        settingsPage->findChildren<QWidget *>(QStringLiteral("settingsGroup"));
    QVERIFY2(groups.size() >= 4,
             qPrintable(QStringLiteral("设置分组只有 %1 个，预期至少 4 个")
                            .arg(groups.size())));

    const QList<QWidget *> blocks =
        settingsPage->findChildren<QWidget *>(QStringLiteral("settingsGroupBlock"));
    QVERIFY2(blocks.size() == 5,
             qPrintable(QStringLiteral("设置分组块应为 5 个，实际 %1 个")
                            .arg(blocks.size())));
    const QStringList expectedTitles = {
        QStringLiteral("外观"), QStringLiteral("连接与系统代理"),
        QStringLiteral("测速与连接诊断"), QStringLiteral("系统与启动"),
        QStringLiteral("数据管理与关于")};
    for (int i = 0; i < blocks.size(); ++i) {
        auto *title = blocks.at(i)->findChild<QLabel *>(QStringLiteral("settingsSection"));
        QVERIFY2(title != nullptr, "分组块缺少标题");
        QCOMPARE(title->text(), expectedTitles.at(i));
        auto *group = blocks.at(i)->findChild<QWidget *>(QStringLiteral("settingsGroup"));
        QVERIFY2(group != nullptr, "分组块缺少内部卡片");
        auto *blockLayout = qobject_cast<QVBoxLayout *>(blocks.at(i)->layout());
        QVERIFY2(blockLayout != nullptr, "分组块没有纵向布局");
        QCOMPARE(blockLayout->spacing(), 8);
    }

    int firstX = -1;
    int previousBottom = -1;
    for (QWidget *group : groups) {
        const QPoint pos = group->mapTo(settingsPage, QPoint(0, 0));
        if (firstX < 0) {
            firstX = pos.x();
        } else {
            QVERIFY2(qAbs(pos.x() - firstX) <= 1,
                     qPrintable(QStringLiteral("设置分组没有对齐到同一列：x = %1 vs %2")
                                    .arg(pos.x()).arg(firstX)));
        }
        QVERIFY2(pos.y() > previousBottom,
                 qPrintable(QStringLiteral("设置分组没有纵向依次排列：y = %1，上一组底部 = %2")
                                .arg(pos.y()).arg(previousBottom)));
        previousBottom = pos.y() + group->height();
    }

    auto *scroll = settingsPage->findChild<QScrollArea *>(QStringLiteral("settingsScroll"));
    QVERIFY(scroll);
    const auto restore = qScopeGuard([&] {
        m_window->resize(1280, 800);
        nav->setCurrentRow(0);
        QApplication::processEvents();
    });
    for (int width : {1280, 900, 1600, 900, 1500}) {
        m_window->resize(width, width == 900 ? 640 : 800);
        QApplication::processEvents();
        QCOMPARE(m_window->width(), width);
        const QWidget *viewport = scroll->viewport();
        QCOMPARE(scroll->horizontalScrollBar()->maximum(), 0);
        int columnX = -1;
        for (QWidget *group : groups) {
            const int left = group->mapTo(viewport, QPoint()).x();
            QVERIFY2(left >= 0 && left + group->width() <= viewport->width(),
                     qPrintable(QStringLiteral("Window %1: card x=%2 width=%3, viewport width=%4")
                                    .arg(width).arg(left).arg(group->width()).arg(viewport->width())));
            const int x = group->mapTo(settingsPage, QPoint(0, 0)).x();
            if (columnX < 0)
                columnX = x;
            QVERIFY2(qAbs(x - columnX) <= 1,
                     qPrintable(QStringLiteral("窗口宽 %1 时设置分组变成了多列：x = %2 vs %3")
                                    .arg(width).arg(x).arg(columnX)));
        }
        QVERIFY2(groups.first()->width() <= 940,
                 qPrintable(QStringLiteral("窗口宽 %1 时设置列宽 %2 超过 940")
                                .arg(width).arg(groups.first()->width())));
    }
}

void GuiWiringTest::settingsIconsFollowTheme()
{
    auto *page = m_window->findChild<SettingsPage *>();
    QVERIFY(page);
    const auto icons = page->findChildren<QLabel *>(QStringLiteral("settingsRowIcon"));
    QVERIFY(icons.size() >= 20);
    const auto previous = m_window->themeMode();
    const auto restore = qScopeGuard([&] { m_window->setThemeMode(previous); });
    for (int mode : {1, 0}) {
        m_window->setThemeMode(mode);
        const QColor ink = Theme::palette().onSecondaryContainer;
        for (int i = 0; i < icons.size(); ++i) {
            const QImage glyph = icons.at(i)->pixmap().toImage();
            QVERIFY2(!glyph.isNull(), "Missing settings row glyph");
            QVERIFY2(countNear(glyph, ink, 8) >= 8,
                     qPrintable(QStringLiteral("Settings icon %1 did not adopt theme %2")
                                    .arg(i).arg(mode)));
        }
    }
}

void GuiWiringTest::settingsRowsHaveNoDeadGapOrTruncation()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    QVERIFY(nav != nullptr);
    nav->setCurrentRow(4);
    QApplication::processEvents();

    const auto rows = m_window->findChildren<QWidget *>(QStringLiteral("settingsRow"));
    QVERIFY2(rows.size() >= 20,
             qPrintable(QStringLiteral("设置行只有 %1 行，页面可能没建全").arg(rows.size())));

    bool sawAllowInsecure = false;
    for (QWidget *row : rows) {
        if (!row->isVisible())
            continue;
        auto *title = row->findChild<QLabel *>(QStringLiteral("settingsLabel"));
        auto *hint = row->findChild<QLabel *>(QStringLiteral("settingsHint"));
        QVERIFY2(title != nullptr, "设置行缺少标题标签");
        if (title->text() == QStringLiteral("允许不安全 TLS"))
            sawAllowInsecure = true;

        if (hint && hint->isVisible() && !hint->text().isEmpty()) {
            const int titleBottom = title->mapTo(row, QPoint(0, title->height())).y();
            const int hintTop = hint->mapTo(row, QPoint(0, 0)).y();
            const int gap = hintTop - titleBottom;
            QVERIFY2(gap <= 8,
                     qPrintable(QStringLiteral("「%1」与说明之间有 %2px 死空白")
                                    .arg(title->text()).arg(gap)));
        }

        const int needed = title->heightForWidth(title->width());
        QVERIFY2(needed <= 0 || title->height() + 1 >= needed,
                 qPrintable(QStringLiteral("标题「%1」被截断：需要 %2px，只有 %3px")
                                .arg(title->text()).arg(needed).arg(title->height())));

        int rightMost = -1;
        for (QWidget *child : row->findChildren<QWidget *>()) {
            if (!child->isVisible() || child == title || child == hint)
                continue;
            if (child->objectName() == QStringLiteral("settingsRowIcon"))
                continue;
            rightMost = qMax(rightMost,
                             child->mapTo(row, QPoint(child->width(), 0)).x());
        }
        if (rightMost > 0 && title->parentWidget()) {
            QVERIFY2(row->width() - rightMost <= 48,
                     qPrintable(QStringLiteral("「%1」右侧控件距卡片右边 %2px"
                                               "（应 ≤ 48px，不能停在中间）")
                                    .arg(title->text()).arg(row->width() - rightMost)));
        }
    }
    QVERIFY2(sawAllowInsecure, "设置页缺少「允许不安全 TLS」整行（标题被改名或截断）");

    nav->setCurrentRow(0);
    QApplication::processEvents();
}

void GuiWiringTest::profileSearchFiltersAndUpdatesCount()
{
    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    auto *count = m_window->findChild<QLabel *>(QStringLiteral("profileCount"));
    auto *tree = m_window->findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY2(search != nullptr, qPrintable(m_dumpAllNames));
    QVERIFY2(count != nullptr, qPrintable(m_dumpAllNames));
    QVERIFY2(tree != nullptr, qPrintable(m_dumpAllNames));

    const int total = XrayaGuiTest::kFixtureProfileCount;

    const QString all = QStringLiteral("%1/%1").arg(total);
    QCOMPARE(count->text(), all);
    QCOMPARE(countProfileRows(tree), total);

    search->setText(QStringLiteral("香港"));
    QApplication::processEvents();
    QCOMPARE(count->text(), QStringLiteral("4/%1").arg(total));
    QCOMPARE(countProfileRows(tree), 4);

    search->setText(QStringLiteral("连不上的关键字"));
    QApplication::processEvents();
    QCOMPARE(count->text(), QStringLiteral("0/%1").arg(total));
    QCOMPARE(countProfileRows(tree), 0);

    search->clear();
    QApplication::processEvents();
    QCOMPARE(count->text(), all);
    QCOMPARE(countProfileRows(tree), total);

    search->setText(QStringLiteral("hk1.example.com"));
    QApplication::processEvents();
    QCOMPARE(countProfileRows(tree), 1);
    search->clear();
    QApplication::processEvents();
    QCOMPARE(countProfileRows(tree), total);
}

void GuiWiringTest::mapMarkerOnlyAppearsWhenConnected()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *map = m_window->findChild<MapView *>();
    auto *pane = m_window->findChild<MapPane *>();
    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    auto *tree = m_window->findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY(map != nullptr);
    QVERIFY(nav != nullptr);
    QVERIFY(pane != nullptr);
    QVERIFY(search != nullptr);
    QVERIFY(tree != nullptr);

    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Disconnected))));
    QApplication::processEvents();

    nav->setCurrentRow(0);
    QApplication::processEvents();
    QVERIFY(pane->isMapVisible());

    m_window->setAccentColor(QStringLiteral("#5A9DF5"));
    QApplication::processEvents();
    QCOMPARE(map->accentColor(), Theme::palette().primary);

    search->setText(QStringLiteral("东京"));
    QApplication::processEvents();
    QCOMPARE(countProfileRows(tree), 1);
    QVERIFY2(selectFirstProfileRow(tree), "东京过滤后找不到任何节点行");
    QApplication::processEvents();

    QTRY_COMPARE(map->backgroundOpacity(), 1.0);
    QTRY_VERIFY_WITH_TIMEOUT(map->contentOpacity() > 0.99, 3000);

    const QColor accent = Theme::palette().primary;

    QCOMPARE(map->markerActive(), false);
    {
        const QImage idleImg = map->grab().toImage();
        const int accentIdle = countNear(idleImg, accent, 30);
        QVERIFY2(accentIdle == 0,
                 qPrintable(QStringLiteral("未连接时地图上就有强调色定位点（%1 像素）——"
                                           "用户报的『没连接还显示一个定位点』复现了")
                                .arg(accentIdle)));

        QVERIFY2(!map->markerActive(),
                 "未连接时标记状态位必须为 false（绘制侧据此整段不画）");
    }

    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Connected))));
    QApplication::processEvents();
    // Node names no longer place a marker; only real geolocation data does.
    QCOMPARE(map->markerActive(), false);
    QVERIFY2(emitFakeExitGeo(m_window), "failed to inject exit geolocation");
    QApplication::processEvents();
    QCOMPARE(map->markerActive(), true);

    auto *summaryStatus = m_window->findChild<QLabel *>(QStringLiteral("summaryStatus"));
    QVERIFY2(summaryStatus != nullptr, "找不到折叠态连接状态 #summaryStatus");
    QVERIFY2(summaryStatus->text() != QStringLiteral("未连接"),
             qPrintable(QStringLiteral("已连接但摘要状态仍是「%1」").arg(summaryStatus->text())));

    const QImage activeImg = map->grab().toImage();
    const int blueActive = countNear(activeImg, accent, 30);
    QVERIFY2(blueActive > 0,
             qPrintable(QStringLiteral("连接态地图上找不到强调色标记点（蓝像素=%1，"
                                       "markerActive=%2，contentOpacity=%3，地图尺寸=%4×%5）")
                            .arg(blueActive)
                            .arg(map->markerActive())
                            .arg(map->contentOpacity())
                            .arg(activeImg.width())
                            .arg(activeImg.height())));

    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Disconnected))));
    QApplication::processEvents();
    QCOMPARE(map->markerActive(), false);

    const QImage inactiveImg = map->grab().toImage();
    const int blueInactive = countNear(inactiveImg, accent, 30);

    QVERIFY2(blueInactive == 0,
             qPrintable(QStringLiteral("断开后仍有强调色像素（%1 个），定位点没有被撤掉")
                            .arg(blueInactive)));
    QVERIFY(!map->markerActive());
    if (map->hasRoute())
        QVERIFY(map->routePreview());

    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Connected))));
    QApplication::processEvents();
    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Failed))));
    QApplication::processEvents();
    QCOMPARE(countNear(map->grab().toImage(), accent, 30), 0);

    search->clear();
    QApplication::processEvents();

    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Disconnected))));
    QApplication::processEvents();
}

void GuiWiringTest::startClickDoesNotOptimisticallyReportConnected()
{
    if (!QFile::exists(QStringLiteral("/usr/bin/xray"))) {
        QSKIP("环境里没有 /usr/bin/xray，无法验证『点连接后不乐观置位』（见 tests/README.md 未验证项）");
    }

    auto *statusText = m_window->findChild<QLabel *>(QStringLiteral("statusText"));
    auto *dot = m_window->findChild<QLabel *>(QStringLiteral("statusDot"));
    auto *tree = m_window->findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY(statusText != nullptr);
    QVERIFY(dot != nullptr);
    QVERIFY(tree != nullptr);

    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    QVERIFY(search != nullptr);
    search->setText(QStringLiteral("东京"));
    QApplication::processEvents();
    QVERIFY(countProfileRows(tree) > 0);
    QVERIFY(selectFirstProfileRow(tree));
    QApplication::processEvents();

    QCOMPARE(statusText->text(), QStringLiteral("已停止"));

    QVERIFY(QMetaObject::invokeMethod(m_window, "onStartClicked", Qt::DirectConnection));

    const QString immediate = statusText->text();
    QVERIFY2(immediate != QStringLiteral("已连接"),
             "点连接后立刻显示『已连接』—— 存在乐观置位（内核还没起来就宣布成功）");
    QCOMPARE(immediate, QStringLiteral("连接中…"));
    QCOMPARE(dot->property("running").toBool(), false);

    QVERIFY(QMetaObject::invokeMethod(m_window, "onStopClicked", Qt::DirectConnection));
    QApplication::processEvents();

    search->clear();
    QApplication::processEvents();
}

void GuiWiringTest::sheetDetailRowsFollowSelection()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *sheet = m_window->findChild<BottomSheet *>();
    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    auto *tree = m_window->findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY(sheet != nullptr);
    QVERIFY(nav != nullptr);
    QVERIFY(search != nullptr);
    QVERIFY(tree != nullptr);

    nav->setCurrentRow(0);
    QApplication::processEvents();
    sheet->setSnap(BottomSheet::Snap::Half, /*animate=*/false);
    QApplication::processEvents();

    auto *summary = sheet->findChild<QLabel *>(QStringLiteral("sheetSummary"));
    auto *protocol = sheet->findChild<QLabel *>(QStringLiteral("sheetProtocol"));
    auto *ipBarNode = sheet->findChild<QLabel *>(QStringLiteral("ipBarNode"));
    auto *ipBarProtocol = sheet->findChild<M3::Badge *>(QStringLiteral("ipBarProtocol"));
    QVERIFY2(summary != nullptr, "抽屉里找不到 #sheetSummary");
    QVERIFY2(protocol != nullptr, "抽屉里找不到 #sheetProtocol");
    QVERIFY2(ipBarNode != nullptr, "展开态找不到 IP 栏节点名 #ipBarNode");
    QVERIFY2(ipBarProtocol != nullptr, "展开态找不到 IP 栏协议徽章 #ipBarProtocol");

    QVERIFY2(sheet->findChild<QLabel *>(QStringLiteral("cardNodeValue")) == nullptr,
             "展开态又出现了节点卡 #cardNodeValue —— 信息重复");
    QVERIFY2(sheet->findChild<QLabel *>(QStringLiteral("cardProtocolValue")) == nullptr,
             "展开态又出现了协议卡 #cardProtocolValue —— 信息重复");

    search->setText(QStringLiteral("东京"));
    QApplication::processEvents();
    QVERIFY2(selectFirstProfileRow(tree), "东京过滤后找不到可选的节点行");
    QApplication::processEvents();

    QVERIFY2(summary->text().contains(QStringLiteral("东京")),
             qPrintable(QStringLiteral("折叠态摘要没同步东京：「%1」").arg(summary->text())));
    QCOMPARE(protocol->text(), QStringLiteral("Trojan"));
    QVERIFY2(ipBarNode->text().contains(QStringLiteral("东京")),
             qPrintable(QStringLiteral("IP 栏节点名没同步东京：「%1」").arg(ipBarNode->text())));
    QCOMPARE(ipBarProtocol->text().toLower(), QStringLiteral("trojan"));

    search->setText(QStringLiteral("洛杉矶"));
    QApplication::processEvents();
    QVERIFY2(selectFirstProfileRow(tree), "洛杉矶过滤后找不到可选的节点行");
    QApplication::processEvents();

    QVERIFY2(ipBarNode->text().contains(QStringLiteral("洛杉矶")),
             qPrintable(QStringLiteral("换节点后 IP 栏仍是「%1」").arg(ipBarNode->text())));
    QVERIFY2(!ipBarProtocol->text().isEmpty()
                 && ipBarProtocol->text() != QStringLiteral("—"),
             "换节点后 IP 栏协议徽章退回横杠 —— 说明灌值只在第一次生效");
    QVERIFY2(summary->text().contains(QStringLiteral("洛杉矶")),
             qPrintable(QStringLiteral("换节点后折叠态摘要没同步：「%1」").arg(summary->text())));

    search->clear();
    QApplication::processEvents();
}

void GuiWiringTest::removingConnectedNodeConvergesUi()
{
    auto *sheet = m_window->findChild<BottomSheet *>();
    auto *statusText = m_window->findChild<QLabel *>(QStringLiteral("statusText"));
    auto *summary = m_window->findChild<QLabel *>(QStringLiteral("sheetSummary"));
    auto *ipBarNode = m_window->findChild<QLabel *>(QStringLiteral("ipBarNode"));
    auto *connectionIp = m_window->findChild<QLabel *>(QStringLiteral("connectionIp"));
    auto *connectionLatency = m_window->findChild<QLabel *>(QStringLiteral("connectionLatency"));
    auto *cardExitIp = m_window->findChild<QLabel *>(QStringLiteral("cardExitIp"));
    auto *map = m_window->findChild<MapView *>();
    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    auto *tree = m_window->findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY(sheet != nullptr);
    QVERIFY(statusText != nullptr);
    QVERIFY(summary != nullptr);
    QVERIFY(ipBarNode != nullptr);
    QVERIFY(connectionIp != nullptr);
    QVERIFY(connectionLatency != nullptr);
    QVERIFY(cardExitIp != nullptr);
    QVERIFY(map != nullptr);
    QVERIFY(search != nullptr);
    QVERIFY(tree != nullptr);

    auto *store = m_window->findChild<ProfileStore *>();
    QVERIFY2(store != nullptr, "找不到 ProfileStore");

    search->setText(QStringLiteral("东京"));
    QApplication::processEvents();
    QVERIFY(selectFirstProfileRow(tree));
    QApplication::processEvents();
    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Connected))));
    QApplication::processEvents();
    QVERIFY2(emitFakeExitGeo(m_window), "failed to inject exit geolocation");
    QApplication::processEvents();

    QCOMPARE(statusText->text(), QStringLiteral("已连接"));
    QVERIFY2(summary->text().contains(QStringLiteral("东京")),
             qPrintable(QStringLiteral("连接态下摘要应显示节点名，实际「%1」").arg(summary->text())));
    QCOMPARE(map->markerActive(), true);

    QVERIFY2(store->removeProfiles({QStringLiteral("p-tk-1")}),
             "removeProfiles 失败 —— 夹具里没有 p-tk-1？");
    QApplication::processEvents();

    QVERIFY2(summary->text() == QStringLiteral("未选择节点"),
             qPrintable(QStringLiteral("删除后抽屉摘要仍是「%1」—— 界面没有跟着数据收敛，"
                                       "正是 QA 报的 B10 症状").arg(summary->text())));
    QVERIFY2(!ipBarNode->text().contains(QStringLiteral("东京")),
             qPrintable(QStringLiteral("删除后 IP 栏仍写着东京：「%1」").arg(ipBarNode->text())));
    QCOMPARE(connectionIp->text(), QStringLiteral("127.0.0.1:10808"));
    QCOMPARE(connectionLatency->text(), QStringLiteral("—"));
    QCOMPARE(cardExitIp->text(), QStringLiteral("本地直连"));
    QCOMPARE(map->markerActive(), false);
    QCOMPARE(map->hasRoute(), false);

    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Disconnected))));
    QApplication::processEvents();
    search->clear();
    QApplication::processEvents();

    QFile::remove(Paths::dataDir() + QStringLiteral("/profiles.json"));
    QVERIFY2(!XrayaGuiTest::writeProfilesJson(Paths::dataDir()).isEmpty(),
             "无法恢复夹具数据，后续用例会跟着红");
    store->load();
    QApplication::processEvents();
}

void GuiWiringTest::expandedShowsIpBarAndSpeedDetail()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *pane = m_window->findChild<MapPane *>();
    auto *sheet = m_window->findChild<BottomSheet *>();
    QVERIFY(nav != nullptr);
    QVERIFY(pane != nullptr);
    QVERIFY(sheet != nullptr);

    nav->setCurrentRow(0);
    QApplication::processEvents();
    sheet->setSnap(BottomSheet::Snap::Half, /*animate=*/false);
    QApplication::processEvents();

    auto *dock = sheet->findChild<QWidget *>(QStringLiteral("sheetDock"));
    auto *inspector = sheet->findChild<QWidget *>(QStringLiteral("inspectorPanel"));
    auto *summaryNodeBlock = sheet->findChild<QWidget *>(QStringLiteral("summaryNodeBlock"));
    auto *summarySpeedBlock = sheet->findChild<QWidget *>(QStringLiteral("summarySpeedBlock"));
    auto *ipBar = sheet->findChild<QWidget *>(QStringLiteral("ipBar"));
    auto *infoCardSpeed = sheet->findChild<QWidget *>(QStringLiteral("infoCardSpeed"));
    auto *infoCardLocal = sheet->findChild<QWidget *>(QStringLiteral("infoCardLocal"));
    auto *infoCardLink = sheet->findChild<QWidget *>(QStringLiteral("infoCardLink"));
    auto *infoCardRouting = sheet->findChild<QWidget *>(QStringLiteral("infoCardRouting"));
    auto *bigSpark = sheet->findChild<QWidget *>(QStringLiteral("cardSpeedSparkline"));
    QVERIFY2(dock != nullptr, "找不到 #sheetDock");
    QVERIFY2(inspector != nullptr, "找不到 #inspectorPanel");
    QVERIFY2(summaryNodeBlock != nullptr, "找不到 #summaryNodeBlock");
    QVERIFY2(summarySpeedBlock != nullptr, "找不到 #summarySpeedBlock");
    QVERIFY2(ipBar != nullptr, "找不到 #ipBar（展开态节点头）");
    QVERIFY2(infoCardSpeed != nullptr, "找不到 #infoCardSpeed");
    QVERIFY2(infoCardLocal != nullptr, "找不到 #infoCardLocal");
    QVERIFY2(infoCardLink != nullptr, "找不到 #infoCardLink");
    QVERIFY2(infoCardRouting != nullptr, "找不到 #infoCardRouting");
    QVERIFY2(bigSpark != nullptr, "详情页缺少大折线图 #cardSpeedSparkline");

    QVERIFY2(inspector->isVisible(), "展开态右侧 Inspector 必须可见");
    const QRect inspectorRect(inspector->mapTo(pane, QPoint(0, 0)), inspector->size());
    QVERIFY2(inspectorRect.width() >= 360 && inspectorRect.width() <= 390,
             qPrintable(QStringLiteral("Inspector 宽度 %1px 超出 360–390px")
                            .arg(inspectorRect.width())));
    QVERIFY2(inspectorRect.left() > pane->width() / 2,
             "Inspector 遮挡了地图左/中部");
    QVERIFY2(inspectorRect.right() <= pane->width() - 16 + 1,
             "Inspector 超出窗口右边缘");
    QVERIFY2(inspectorRect.top() >= 0, "Inspector 超出窗口顶部");
    const QRect dockRect(dock->mapTo(pane, QPoint(0, 0)), dock->size());
    QVERIFY2(inspectorRect.bottom() < dockRect.top(),
             "Inspector 与底部控制坞重叠");
    QVERIFY2(dock->isVisible() && summaryNodeBlock->isVisible(),
             "展开态仍应保留底部单行控制坞（节点摘要可见）");
    QVERIFY2(summarySpeedBlock->isVisible(), "展开态控制坞速度块不可见");

    QVERIFY2(ipBar->isVisible(), "展开态节点头 #ipBar 必须可见");
    auto *ipBarTest = sheet->findChild<M3::PillButton *>(QStringLiteral("ipBarTestButton"));
    auto *ipBarSwitch = sheet->findChild<M3::PillButton *>(QStringLiteral("ipBarSwitchButton"));
    QVERIFY2(ipBarTest != nullptr, "展开态缺少「测速」快捷按钮 #ipBarTestButton");
    QVERIFY2(ipBarSwitch != nullptr, "展开态缺少「换节点」快捷按钮 #ipBarSwitchButton");
    QVERIFY2(ipBarTest->isVisible() && ipBarSwitch->isVisible(),
             "展开态测速 / 换节点按钮不可见");

    int cardCount = 0;
    const QList<QWidget *> allWidgets = sheet->findChildren<QWidget *>();
    for (QWidget *widget : allWidgets) {
        if (widget->objectName().startsWith(QStringLiteral("infoCard")))
            ++cardCount;
    }
    QVERIFY2(cardCount == 4,
             qPrintable(QStringLiteral("展开态信息卡片有 %1 个，预期正好 4 个").arg(cardCount)));
    QVERIFY2(sheet->findChild<QWidget *>(QStringLiteral("infoCardNode")) == nullptr,
             "又出现了节点卡 —— 节点名在 Dock 摘要与 IP 栏已经各有一份");
    QVERIFY2(sheet->findChild<QWidget *>(QStringLiteral("infoCardProtocol")) == nullptr,
             "又出现了协议卡 —— 协议在 Dock 摘要与 IP 栏已经各有一份");

    const QPoint linkPos = infoCardLink->mapTo(sheet, QPoint(0, 0));
    const QPoint routingPos = infoCardRouting->mapTo(sheet, QPoint(0, 0));
    const QPoint speedPos = infoCardSpeed->mapTo(sheet, QPoint(0, 0));
    const QPoint localPos = infoCardLocal->mapTo(sheet, QPoint(0, 0));
    QVERIFY2(linkPos.y() < routingPos.y() && routingPos.y() < speedPos.y()
                 && speedPos.y() < localPos.y(),
             "四张卡片未按链路→出口→速率→本地纵向排列");
    QVERIFY2(qAbs(linkPos.x() - routingPos.x()) <= 1
                 && qAbs(linkPos.x() - speedPos.x()) <= 1
                 && qAbs(linkPos.x() - localPos.x()) <= 1,
             "四张卡片不在同一列（仍残留两列布局）");
    QVERIFY2(infoCardRouting->findChild<M3::SegmentedControl *>() == nullptr,
             "出口卡里又出现了第二个路由分段控件");
    int routingControlCount = 0;
    for (M3::SegmentedControl *control : sheet->findChildren<M3::SegmentedControl *>()) {
        if (control->objectName() == QStringLiteral("sheetRoutingControl"))
            ++routingControlCount;
    }
    QCOMPARE(routingControlCount, 1);

    QStringList titles;
    for (QLabel *label : sheet->findChildren<QLabel *>(QStringLiteral("cardTitle")))
        titles << label->text();
    for (const QString &expected : {QStringLiteral("节点链路与安全参数"),
                                    QStringLiteral("出口网络与路由"),
                                    QStringLiteral("实时速率与流量监控"),
                                    QStringLiteral("本地入站与运行诊断")}) {
        QVERIFY2(titles.contains(expected),
                 qPrintable(QStringLiteral("缺少卡片小标题「%1」，实际：%2")
                                .arg(expected, titles.join(QStringLiteral(", ")))));
    }

    auto *collapse = sheet->findChild<M3::PillButton *>(QStringLiteral("sheetCollapseButton"));
    QVERIFY2(collapse != nullptr, "展开态缺少右上角收起按钮 #sheetCollapseButton");
    QVERIFY2(collapse->isVisible(), "展开态收起按钮不可见");
    collapse->click();
    QApplication::processEvents();
    QVERIFY2(sheet->snap() == BottomSheet::Snap::Collapsed,
             "点击收起按钮后抽屉没有回到收起档");
    QVERIFY2(!collapse->isVisible(), "收起档仍显示收起按钮");
    QTest::qWait(300);
    QApplication::processEvents();
    QVERIFY2(!inspector->isVisible(), "收起后右侧 Inspector 仍可见");

    sheet->setSnap(BottomSheet::Snap::Half, /*animate=*/false);
    QApplication::processEvents();
}

void GuiWiringTest::ipBarOpensDetailAndBackReturns()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *sheet = m_window->findChild<BottomSheet *>();
    QVERIFY(nav != nullptr);
    QVERIFY(sheet != nullptr);

    nav->setCurrentRow(0);
    QApplication::processEvents();
    sheet->setSnap(BottomSheet::Snap::Half, /*animate=*/false);
    QApplication::processEvents();

    sheet->ensureDetailPageInstalled();
    QApplication::processEvents();
    QVERIFY(sheet->detailPage() != nullptr);

    auto *ipBar = sheet->findChild<QWidget *>(QStringLiteral("ipBar"));
    QVERIFY2(ipBar != nullptr, "找不到 #ipBar");
    QVERIFY2(ipBar->isVisible(), "IP 栏不可见，无法测试点击");

    QTest::mouseClick(ipBar, Qt::LeftButton, Qt::NoModifier,
                      QPoint(80, ipBar->height() / 2));
    QTest::qWait(50);
    QApplication::processEvents();

    QStackedWidget *stack = sheet->contentStack();
    QVERIFY(stack != nullptr);
    const int detailIndex = stack->indexOf(sheet->detailPage());
    QVERIFY2(detailIndex >= 0, "详情页没有加入内容栈");
    QVERIFY2(stack->currentIndex() == detailIndex,
             qPrintable(QStringLiteral("点击 IP 栏后内容栈停在第 %1 页，预期详情页 %2")
                            .arg(stack->currentIndex()).arg(detailIndex)));

    auto *back = sheet->findChild<QPushButton *>(QStringLiteral("ipDetailBack"));
    QVERIFY2(back != nullptr, "详情页里找不到返回按钮 #ipDetailBack");
    QTest::mouseClick(back, Qt::LeftButton, Qt::NoModifier, back->rect().center());
    QApplication::processEvents();
    QVERIFY2(stack->currentIndex() == 0,
             qPrintable(QStringLiteral("点返回后内容栈仍停在第 %1 页，预期概览 0")
                            .arg(stack->currentIndex())));
}

void GuiWiringTest::disconnectClearsConnectionInsight()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *sheet = m_window->findChild<BottomSheet *>();
    auto *map = m_window->findChild<MapView *>();
    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    auto *tree = m_window->findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY(nav != nullptr);
    QVERIFY(sheet != nullptr);
    QVERIFY(map != nullptr);
    QVERIFY(search != nullptr);
    QVERIFY(tree != nullptr);

    auto *connectionIp = sheet->findChild<QLabel *>(QStringLiteral("connectionIp"));
    auto *connectionLatency = sheet->findChild<QLabel *>(QStringLiteral("connectionLatency"));
    auto *summaryStatus = sheet->findChild<QLabel *>(QStringLiteral("summaryStatus"));
    auto *cardExitIp = sheet->findChild<QLabel *>(QStringLiteral("cardExitIp"));
    auto *cardExitLocation = sheet->findChild<QLabel *>(QStringLiteral("cardExitLocation"));
    QVERIFY(connectionIp != nullptr);
    QVERIFY(connectionLatency != nullptr);
    QVERIFY(summaryStatus != nullptr);
    QVERIFY(cardExitIp != nullptr);
    QVERIFY(cardExitLocation != nullptr);

    sheet->ensureDetailPageInstalled();
    QApplication::processEvents();
    auto *detailIp = sheet->findChild<QLabel *>(QStringLiteral("ipDetailIp"));
    auto *hopList = sheet->findChild<QListWidget *>(QStringLiteral("hopList"));
    auto *routeStatus = sheet->findChild<QLabel *>(QStringLiteral("routeStatusLabel"));
    QVERIFY(detailIp != nullptr);
    QVERIFY(hopList != nullptr);
    QVERIFY(routeStatus != nullptr);

    nav->setCurrentRow(0);
    QApplication::processEvents();
    sheet->setSnap(BottomSheet::Snap::Half, /*animate=*/false);
    QApplication::processEvents();

    search->setText(QStringLiteral("东京"));
    QApplication::processEvents();
    QVERIFY(selectFirstProfileRow(tree));
    QApplication::processEvents();
    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Connected))));
    QApplication::processEvents();

    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Disconnected))));
    QApplication::processEvents();

    QCOMPARE(connectionIp->text(), QStringLiteral("127.0.0.1:10808"));
    QCOMPARE(connectionLatency->text(), QStringLiteral("—"));
    QCOMPARE(summaryStatus->text(), QStringLiteral("未连接"));
    QCOMPARE(cardExitIp->text(), QStringLiteral("本地直连"));
    QCOMPARE(cardExitLocation->text(), QStringLiteral("—"));
    QCOMPARE(detailIp->text(), QStringLiteral("—"));
    QCOMPARE(hopList->count(), 0);
    QCOMPARE(routeStatus->text(), QStringLiteral("尚未测试当前线路"));

    QCOMPARE(map->markerActive(), false);
    if (map->hasRoute())
        QVERIFY2(map->routePreview(), "断开后仍有一条实线线路（应为预览虚线）");
    QCOMPARE(sheet->showHopRoute(), false);

    search->clear();
    QApplication::processEvents();
    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Disconnected))));
    QApplication::processEvents();
}

void GuiWiringTest::collapsedLatencyAndCardSpeed()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *sheet = m_window->findChild<BottomSheet *>();
    QVERIFY(nav != nullptr);
    QVERIFY(sheet != nullptr);

    nav->setCurrentRow(0);
    QApplication::processEvents();

    sheet->setSnap(BottomSheet::Snap::Collapsed, /*animate=*/false);
    QApplication::processEvents();
    auto *latency = sheet->findChild<QLabel *>(QStringLiteral("connectionLatency"));
    QVERIFY(latency != nullptr);
    sheet->setLatencyText(QStringLiteral("38 ms"));
    QApplication::processEvents();
    QVERIFY2(latency->text().contains(QStringLiteral("38 ms")),
             qPrintable(QStringLiteral("折叠态延迟没有显示 38 ms：「%1」").arg(latency->text())));
    sheet->setLatencyText(QStringLiteral("—"));
    QApplication::processEvents();
    QCOMPARE(latency->text(), QStringLiteral("—"));

    sheet->setSnap(BottomSheet::Snap::Half, /*animate=*/false);
    QApplication::processEvents();

    auto *down = sheet->findChild<QLabel *>(QStringLiteral("cardSpeedDown"));
    auto *up = sheet->findChild<QLabel *>(QStringLiteral("cardSpeedUp"));
    auto *peak = sheet->findChild<QLabel *>(QStringLiteral("cardSpeedPeak"));
    auto *spark = sheet->findChild<QWidget *>(QStringLiteral("cardSpeedSparkline"));
    QVERIFY2(down != nullptr, "找不到 #cardSpeedDown");
    QVERIFY2(up != nullptr, "找不到 #cardSpeedUp");
    QVERIFY2(peak != nullptr, "找不到 #cardSpeedPeak");
    QVERIFY2(spark != nullptr, "找不到 #cardSpeedSparkline");
    QVERIFY2(qobject_cast<SpeedSparkline *>(spark) != nullptr,
             "#cardSpeedSparkline 不是 SpeedSparkline");

    auto *stats = m_window->findChild<StatsPoller *>();
    QVERIFY2(stats != nullptr, "找不到 StatsPoller");

    QVERIFY(QMetaObject::invokeMethod(stats, "sampled", Qt::DirectConnection,
                                      Q_ARG(qint64, 6789), Q_ARG(qint64, 12345),
                                      Q_ARG(bool, false)));
    QApplication::processEvents();

    QVERIFY2(down->text().contains(QStringLiteral("KB/s")),
             qPrintable(QStringLiteral("下行卡片没显示 KB/s：「%1」").arg(down->text())));
    QVERIFY2(up->text() != QStringLiteral("—"),
             "注入上行非零样本后仍然是 —");
    QVERIFY2(peak->text() != QStringLiteral("—"),
             "注入非零样本后本轮峰值仍然是 —");

    QVERIFY(QMetaObject::invokeMethod(stats, "sampled", Qt::DirectConnection,
                                      Q_ARG(qint64, 0), Q_ARG(qint64, 0),
                                      Q_ARG(bool, false)));
    QApplication::processEvents();
    QVERIFY2(down->text() == QStringLiteral("—"),
             qPrintable(QStringLiteral("读到 0 后下行卡片是「%1」，应回横杠")
                            .arg(down->text())));
    QVERIFY2(up->text() == QStringLiteral("—"),
             qPrintable(QStringLiteral("读到 0 后上行卡片是「%1」，应回横杠")
                            .arg(up->text())));
    QVERIFY2(!down->text().contains(QStringLiteral("0 B/s")),
             "速度卡片出现了 0 B/s —— 这个数据源的 0 不可信");

    sheet->setSnap(BottomSheet::Snap::Half, /*animate=*/false);
    QApplication::processEvents();
}

void GuiWiringTest::mapRouteApi()
{
    auto *map = m_window->findChild<MapView *>();
    QVERIFY2(map != nullptr, "找不到 MapView");

    map->clearRoute();
    QCOMPARE(map->hasRoute(), false);

    map->setRouteEndpoints(QPointF(116.4, 39.9), QStringLiteral("本机"),
                           QPointF(139.7, 35.7), QStringLiteral("东京"));
    QCOMPARE(map->hasRoute(), true);

    const QVector<MapView::RoutePoint> hops = {
        MapView::RoutePoint{139.7, 35.7, QStringLiteral("1"), QString(), true},
        MapView::RoutePoint{0.0, 0.0, QStringLiteral("2"), QString(), false},
        MapView::RoutePoint{139.7, 35.7, QStringLiteral("3"), QString(), true},
    };
    map->setRouteHops(hops);
    QCOMPARE(map->routeHopCount(), 3);

    map->setShowHopRoute(true);
    QCOMPARE(map->showHopRoute(), true);

    map->clearRoute();
    QCOMPARE(map->hasRoute(), false);
    QCOMPARE(map->routeHopCount(), 0);
    QCOMPARE(map->showHopRoute(), false);
}

void GuiWiringTest::compactWindowKeepsSkeleton()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *pane = m_window->findChild<MapPane *>();
    auto *sheet = m_window->findChild<BottomSheet *>();
    QVERIFY(nav != nullptr);
    QVERIFY(pane != nullptr);
    QVERIFY(sheet != nullptr);

    m_window->resize(900, 640);
    QApplication::processEvents();

    nav->setCurrentRow(0);
    QApplication::processEvents();
    sheet->setSnap(BottomSheet::Snap::Collapsed, /*animate=*/false);
    QApplication::processEvents();
    QCOMPARE(sheet->geometry(), pane->rect());
    QVERIFY(pane->isMapVisible());
    auto *dock = sheet->findChild<QWidget *>(QStringLiteral("sheetDock"));
    auto *inspector = sheet->findChild<QWidget *>(QStringLiteral("inspectorPanel"));
    QVERIFY2(dock != nullptr, "小窗口下找不到底部控制坞 #sheetDock");
    QVERIFY2(inspector != nullptr, "小窗口下找不到 Inspector #inspectorPanel");
    QVERIFY(dock->isVisible());
    QVERIFY(!inspector->isVisible());
    const QRect dockRect(dock->mapTo(pane, QPoint(0, 0)), dock->size());
    QVERIFY2(dockRect.height() >= 68 && dockRect.height() <= 76,
             qPrintable(QStringLiteral("小窗口控制坞高度 %1px 超出 68–76px")
                            .arg(dockRect.height())));
    QCOMPARE(dockRect.left(), pane->overlayLeftInset() + 16);
    QCOMPARE(dockRect.right(), pane->width() - 17);
    QCOMPARE(dockRect.bottom(), pane->height() - 13);

    // In a small window, the expanded inspector stays inside the window and above the dock.
    sheet->setSnap(BottomSheet::Snap::Half, /*animate=*/false);
    QApplication::processEvents();
    QVERIFY(inspector->isVisible());
    const QRect inspectorRect(inspector->mapTo(pane, QPoint(0, 0)), inspector->size());
    QVERIFY2(inspectorRect.width() >= 360 && inspectorRect.width() <= 390,
             qPrintable(QStringLiteral("小窗口 Inspector 宽度 %1px 超出 360–390px")
                            .arg(inspectorRect.width())));
    QVERIFY2(inspectorRect.left() > pane->width() / 2, "小窗口 Inspector 遮挡地图中线");
    QVERIFY2(inspectorRect.right() <= pane->width() - 16 + 1,
             "小窗口 Inspector 溢出右侧");
    QVERIFY2(inspectorRect.top() >= 0, "小窗口 Inspector 溢出顶部");
    QVERIFY2(inspectorRect.bottom() < dockRect.top(),
             "小窗口 Inspector 与底部控制坞重叠");
    sheet->setSnap(BottomSheet::Snap::Collapsed, /*animate=*/false);
    QApplication::processEvents();

    nav->setCurrentRow(1);
    QApplication::processEvents();
    auto *profiles = m_window->findChild<ProfilesPage *>();
    QVERIFY(profiles);
    auto *subtitle = profiles->header()->findChild<QLabel *>(QStringLiteral("pageSubtitle"));
    QVERIFY(subtitle && subtitle->isVisible());
    const int textWidth = subtitle->fontMetrics().horizontalAdvance(subtitle->text());
    if (textWidth > subtitle->contentsRect().width()) {
        QVERIFY2(subtitle->wordWrap(), "Compact header clips the node subtitle");
        const int requiredHeight = subtitle->heightForWidth(subtitle->width());
        QVERIFY(requiredHeight > 0 && requiredHeight <= subtitle->height());
    }
    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    auto *fab = m_window->findChild<QWidget *>(QStringLiteral("fabButton"));
    QVERIFY2(search != nullptr, "小窗口下找不到节点搜索框");
    QVERIFY2(fab != nullptr, "小窗口下找不到导入 FAB");
    QVERIFY2(search->isVisible(), "小窗口下节点搜索框不可见");
    QVERIFY2(fab->isVisible(), "小窗口下导入 FAB 不可见");
    QVERIFY2(search->width() > 300,
             qPrintable(QStringLiteral("小窗口下搜索框只有 %1px 宽").arg(search->width())));
    QVERIFY2(fab->mapTo(m_window, QPoint(fab->width(), 0)).x() <= m_window->width(),
             "导入 FAB 被挤出窗口右侧");
    for (const QString &name : {QStringLiteral("latencyButton"),
                                QStringLiteral("realLatencyButton"),
                                QStringLiteral("manageSubscriptionsButton"),
                                QStringLiteral("addButton"),
                                QStringLiteral("fabButton")}) {
        auto *button = m_window->findChild<QWidget *>(name);
        QVERIFY2(button != nullptr, qPrintable(QStringLiteral("缺少页头动作 %1").arg(name)));
        QVERIFY2(button->isVisibleTo(m_window), qPrintable(name + QStringLiteral(" 不可见")));
        QVERIFY2(button->mapTo(m_window, QPoint(button->width(), 0)).x() <= m_window->width(),
                 qPrintable(name + QStringLiteral(" 被挤出窗口右侧")));
    }

    nav->setCurrentRow(4);
    QApplication::processEvents();
    auto *settingsPage = m_window->findChild<SettingsPage *>();
    QVERIFY(settingsPage != nullptr);
    const QList<QWidget *> groups =
        settingsPage->findChildren<QWidget *>(QStringLiteral("settingsGroup"));
    QVERIFY(groups.size() >= 4);
    int columnX = -1;
    for (QWidget *group : groups) {
        const QPoint pos = group->mapTo(settingsPage, QPoint(0, 0));
        if (columnX < 0)
            columnX = pos.x();
        QVERIFY2(qAbs(pos.x() - columnX) <= 1, "小窗口下设置分组变成了多列");
        QVERIFY2(group->width() <= 940, "小窗口下设置分组超过 940px");
        QVERIFY2(pos.x() + group->width() <= settingsPage->width(),
                 "小窗口下设置分组溢出页面右侧");
    }

    m_window->resize(1280, 800);
    QApplication::processEvents();
    nav->setCurrentRow(0);
    QApplication::processEvents();
}

void GuiWiringTest::mapLabelsDedupeLocalOriginAndHops()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *map = m_window->findChild<MapView *>();
    QVERIFY(nav != nullptr);
    QVERIFY(map != nullptr);

    m_window->resize(1280, 800);
    nav->setCurrentRow(0);
    QApplication::processEvents();

    map->clearRoute();
    map->clearMarker();
    map->setMarkerActive(false);
    map->clearLocalOrigin();
    map->setLocalOrigin(QPointF(121.47, 31.23), QStringLiteral("本地"));
    map->setRouteEndpoints(QPointF(121.47, 31.23), QStringLiteral("本地"),
                           QPointF(139.69, 35.68), QStringLiteral("Tokyo"));
    map->setRoutePreview(true);
    map->centerOn(130.0, 32.0, 1.6);
    QApplication::processEvents();
    QVERIFY(!map->grab().toImage().isNull());
    QCOMPARE(map->displayedLabelCount(), 2);

    map->setMarker(QPointF(139.69, 35.68), QStringLiteral("Tokyo"));
    map->setMarkerActive(true);
    QApplication::processEvents();
    QVERIFY(!map->grab().toImage().isNull());
    QCOMPARE(map->displayedLabelCount(), 2);

    const QVector<MapView::RoutePoint> hops = {
        MapView::RoutePoint{121.47, 31.23, QStringLiteral("1"), QString(), true},
        MapView::RoutePoint{121.47, 31.23, QStringLiteral("2"), QString(), true},
        MapView::RoutePoint{130.0, 32.0, QStringLiteral("3"), QString(), true},
        MapView::RoutePoint{130.0, 32.0, QStringLiteral("4"), QString(), true},
        MapView::RoutePoint{139.69, 35.68, QStringLiteral("5"), QString(), true},
    };
    map->setRouteHops(hops);
    map->setShowHopRoute(true);
    QCOMPARE(map->routeHopCount(), 5);
    QApplication::processEvents();
    QVERIFY(!map->grab().toImage().isNull());
    QCOMPARE(map->displayedHopBadgeCount(), 1);
    QCOMPARE(map->displayedLabelCount(), 2);

    map->clearRoute();
    map->clearMarker();
    map->setMarkerActive(false);
    map->clearLocalOrigin();
    map->setLocalOrigin(QPointF(121.47, 31.23), QStringLiteral("本地"));
    QApplication::processEvents();
}

void GuiWiringTest::hudExitChipNeverElides()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *pane = m_window->findChild<MapPane *>();
    QVERIFY(nav != nullptr);
    QVERIFY(pane != nullptr);

    m_window->resize(1280, 800);
    nav->setCurrentRow(0);
    QApplication::processEvents();
    QVERIFY2(m_window->findChild<QWidget *>(QStringLiteral("mapProxyChip")) == nullptr,
             "左上角不应再有第二个模式胶囊 #mapProxyChip");

    auto *chip = pane->findChild<M3::PillButton *>(QStringLiteral("mapExitChip"));
    auto *hudLeft = pane->findChild<QWidget *>(QStringLiteral("mapHudLeft"));
    auto *hudRight = pane->findChild<QWidget *>(QStringLiteral("mapHudRight"));
    QVERIFY2(chip != nullptr, "找不到出口胶囊 #mapExitChip");
    QVERIFY(hudLeft != nullptr);
    QVERIFY(hudRight != nullptr);
    QVERIFY2(chip->height() == 32,
             qPrintable(QStringLiteral("出口胶囊高度 %1px，应为 32px").arg(chip->height())));

    const QStringList samples = {
        QStringLiteral("本地直连"),
        QStringLiteral("出口：203.0.113.9 · JP"),
        QStringLiteral("出口：198.51.100.201 · 日本 · 东京"),
    };
    for (const QString &text : samples) {
        pane->setExitSummary(text);
        QApplication::processEvents();
        QCOMPARE(chip->text(), text);
        QVERIFY2(!chip->text().contains(QStringLiteral("…"))
                     && !chip->text().contains(QStringLiteral("...")),
                 "出口胶囊仍带省略号");
        QVERIFY2(chip->width() >= chip->sizeHint().width(),
                 qPrintable(QStringLiteral("出口胶囊被压缩截断：「%1」 w=%2 hint=%3")
                                .arg(text).arg(chip->width()).arg(chip->sizeHint().width())));
        QVERIFY2(chip->toolTip().contains(text), "出口胶囊 tooltip 未保留完整文案");
        const QRect leftRect(hudLeft->mapTo(pane, QPoint(0, 0)), hudLeft->size());
        const QRect rightRect(hudRight->mapTo(pane, QPoint(0, 0)), hudRight->size());
        QVERIFY2(leftRect.right() < rightRect.left(), "左上 HUD 与右侧缩放按钮重叠");
        QVERIFY2(rightRect.right() <= pane->width(), "右侧缩放按钮溢出窗口");
    }

    for (const char *name : {"mapZoomIn", "mapZoomOut", "mapZoomReset"}) {
        auto *zoom = pane->findChild<M3::PillButton *>(QString::fromLatin1(name));
        QVERIFY2(zoom != nullptr,
                 qPrintable(QStringLiteral("缺少缩放按钮 #%1").arg(QString::fromLatin1(name))));
        QCOMPARE(zoom->size(), QSize(32, 32));
        const QImage img = zoom->grab().toImage();
        const QColor background = Theme::palette().secondaryContainer;
        const QRect center = QRect(img.width() / 2 - 8, img.height() / 2 - 8, 16, 16);
        int glyphPixels = 0;
        for (int y = center.top(); y <= center.bottom(); ++y) {
            for (int x = center.left(); x <= center.right(); ++x) {
                const QColor pixel = img.pixelColor(x, y);
                const int delta = qAbs(pixel.red() - background.red())
                                  + qAbs(pixel.green() - background.green())
                                  + qAbs(pixel.blue() - background.blue());
                if (pixel.alpha() > 0 && delta > 60)
                    ++glyphPixels;
            }
        }
        QVERIFY2(glyphPixels > 0,
                 qPrintable(QStringLiteral("#%1 没有画出字形/图标（可用区域被 padding 吃光）")
                                .arg(QString::fromLatin1(name))));
    }

    m_window->resize(900, 640);
    QApplication::processEvents();
    pane->setExitSummary(QStringLiteral("出口：203.0.113.9 · JP"));
    QApplication::processEvents();
    QVERIFY2(chip->width() >= chip->sizeHint().width(),
             "900px 窗口下出口胶囊被截断");

    m_window->resize(1280, 800);
    QApplication::processEvents();
    pane->setExitSummary(QStringLiteral("本地直连"));
    QApplication::processEvents();
}

void GuiWiringTest::dockUnifiesCaptureModeControl()
{
    Settings &s = Settings::instance();
    CaptureUiStateGuard guard;

    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *sheet = m_window->findChild<BottomSheet *>();
    auto *button = m_window->findChild<M3::PillButton *>(QStringLiteral("captureModeButton"));
    auto *menu = m_window->findChild<QMenu *>(QStringLiteral("dockCaptureMenu"));
    QVERIFY(nav != nullptr);
    QVERIFY(sheet != nullptr);
    QVERIFY2(button != nullptr, "控制坞缺少唯一接管模式控件 #captureModeButton");
    QVERIFY2(menu != nullptr, "控制坞缺少接管模式菜单 #dockCaptureMenu");
    QVERIFY2(m_window->findChild<QWidget *>(QStringLiteral("mapProxyChip")) == nullptr,
             "左上角不应再有模式胶囊");
    QVERIFY2(m_window->findChild<QWidget *>(QStringLiteral("proxyQuickButton")) == nullptr,
             "旧控制条不应再有系统代理快捷按钮");
    QVERIFY2(m_window->findChild<QLabel *>(QStringLiteral("cardProxyState")) == nullptr,
             "诊断卡不应再重复系统代理状态");
    QVERIFY2(m_window->findChild<QLabel *>(QStringLiteral("cardListenScope")) != nullptr,
             "本地入站卡缺少监听范围标签");

    auto refresh = [this]() {
        const bool ok = QMetaObject::invokeMethod(
            m_window, "onConnectionStateChanged", Qt::DirectConnection,
            Q_ARG(int, static_cast<int>(ConnectionController::State::Disconnected)));
        QApplication::processEvents();
        return ok;
    };

    nav->setCurrentRow(0);
    CaptureMode::setCapabilitiesForTesting(allCaptureCapabilities());
    s.setCaptureMode(Settings::kCaptureModeLocalOnly);
    QVERIFY2(refresh(), "onConnectionStateChanged 调用失败");

    QCOMPARE(menu->actions().size(), 5);
    QCOMPARE(button->text(), QStringLiteral("仅本地入站"));
    for (int mode = 0; mode < Settings::kCaptureModeCount; ++mode) {
        QAction *action = menu->actions().at(mode);
        QCOMPARE(action->data().toInt(), mode);
        QVERIFY(action->isCheckable());
        QVERIFY2(action->isEnabled(), "全部能力可用时控制坞 5 项都应可点");
        QCOMPARE(action->isChecked(), mode == 0);
    }

    CaptureMode::Capabilities unsupported = allCaptureCapabilities();
    unsupported.tunDevice = false;
    unsupported.nft = false;
    unsupported.iptables = false;
    unsupported.backend = CaptureMode::Backend::None;
    CaptureMode::setCapabilitiesForTesting(unsupported);
    QVERIFY2(refresh(), "onConnectionStateChanged 调用失败");
    for (const int mode : {2, 3, 4}) {
        QAction *action = menu->actions().at(mode);
        QVERIFY2(!action->isEnabled(), "不可用模式在控制坞菜单中必须真禁用");
        QVERIFY2(action->text().contains(QStringLiteral("不可用")),
                 qPrintable(action->text()));
        QVERIFY2(action->toolTip().contains(QStringLiteral("不可用")),
                 qPrintable(action->toolTip()));
    }
    QVERIFY2(menu->actions().at(2)->text().contains(QStringLiteral("缺少 /dev/net/tun")),
             qPrintable(menu->actions().at(2)->text()));
    QVERIFY2(menu->actions().at(3)->text().contains(
                 QStringLiteral("nft 与 iptables 都不可用")),
             qPrintable(menu->actions().at(3)->text()));
    QVERIFY2(menu->actions().at(4)->text().contains(
                 QStringLiteral("nft 与 iptables 都不可用")),
             qPrintable(menu->actions().at(4)->text()));

    CaptureMode::setCapabilitiesForTesting(allCaptureCapabilities());
    QVERIFY2(refresh(), "onConnectionStateChanged 调用失败");
    menu->actions().at(1)->trigger();
    QApplication::processEvents();
    QCOMPARE(s.captureMode(), Settings::kCaptureModeSystemProxy);
    QCOMPARE(button->text(), QStringLiteral("系统代理"));
    QVERIFY(menu->actions().at(1)->isChecked());
    QVERIFY(!menu->actions().at(0)->isChecked());
    menu->actions().at(3)->trigger();
    QApplication::processEvents();
    QCOMPARE(s.captureMode(), Settings::kCaptureModeTproxy);
    QCOMPARE(button->text(), QStringLiteral("TPROXY"));
    menu->actions().at(0)->trigger();
    QApplication::processEvents();
    QCOMPARE(s.captureMode(), Settings::kCaptureModeLocalOnly);

    // When the system proxy is actually active (settings switch), the capture pill
    // must reflect that state rather than showing Local Only.
    auto *proxy = m_window->findChild<SystemProxy *>();
    QVERIFY2(proxy != nullptr, "找不到 SystemProxy");
    const QString proxyStatePath = SystemProxy::stateFilePath();
    QVERIFY(QDir().mkpath(QFileInfo(proxyStatePath).absolutePath()));
    {
        QFile stateFile(proxyStatePath);
        QVERIFY2(stateFile.open(QIODevice::WriteOnly | QIODevice::Truncate),
                 qPrintable(stateFile.errorString()));
        stateFile.write("{\"active\":true}");
    }
    QVERIFY(QMetaObject::invokeMethod(proxy, "activeChanged", Qt::DirectConnection,
                                      Q_ARG(bool, true)));
    QApplication::processEvents();
    QVERIFY2(button->text() == QStringLiteral("系统代理"),
             qPrintable(QStringLiteral("系统代理实际开启时模式胶囊仍显示「%1」")
                            .arg(button->text())));
    QVERIFY(menu->actions().at(1)->isChecked());
    QVERIFY2(button->toolTip().contains(QStringLiteral("系统代理已接管")),
             qPrintable(button->toolTip()));
    QFile::remove(proxyStatePath);
    QVERIFY(QMetaObject::invokeMethod(proxy, "activeChanged", Qt::DirectConnection,
                                      Q_ARG(bool, false)));
    QApplication::processEvents();
    QCOMPARE(button->text(), QStringLiteral("仅本地入站"));
    QVERIFY(menu->actions().at(0)->isChecked());

    // routingMode=3 (custom only) must not be disguised as global direct.
    s.setRoutingMode(3);
    QVERIFY2(refresh(), "onConnectionStateChanged 调用失败");
    auto *summaryRouting = m_window->findChild<QLabel *>(QStringLiteral("summaryRouting"));
    QVERIFY(summaryRouting != nullptr);
    QCOMPARE(summaryRouting->text(), QStringLiteral("纯自定义"));
    auto *routingControl =
        sheet->findChild<M3::SegmentedControl *>(QStringLiteral("sheetRoutingControl"));
    QVERIFY(routingControl != nullptr);
    QVERIFY2(!routingControl->isEnabled(),
             "纯自定义模式下路由分段仍可交互，会被误当成全局直连");
    QVERIFY(routingControl->toolTip().contains(QStringLiteral("纯自定义")));
    s.setRoutingMode(0);
    QVERIFY2(refresh(), "onConnectionStateChanged 调用失败");
    QVERIFY(routingControl->isEnabled());
    QCOMPARE(summaryRouting->text(), QStringLiteral("规则分流"));

    // During Preparing/Stopping, the button and all menu items are disabled with
    // a reason (fake local socket; only the IPC client path runs, never real
    // nft/iptables/ip commands).
    QTemporaryDir fakeDir;
    QVERIFY(fakeDir.isValid());
    QLocalServer server;
    const QString socketPath = fakeDir.filePath(QStringLiteral("capture.sock"));
    QVERIFY2(server.listen(socketPath), qPrintable(server.errorString()));
    CaptureMode::setSocketPathForTesting(socketPath);
    QLocalSocket *client = nullptr;
    QObject::connect(&server, &QLocalServer::newConnection, &server, [&]() {
        while (server.hasPendingConnections()) {
            QLocalSocket *accepted = server.nextPendingConnection();
            if (client == nullptr)
                client = accepted;
            else
                accepted->deleteLater();
        }
    });

    Profile profile;
    profile.id = QStringLiteral("11111111-2222-3333-4444-555555555555");
    profile.name = QStringLiteral("测试节点");
    profile.protocol = Protocol::Trojan;
    profile.server = QStringLiteral("node.example.com");
    profile.port = 443;
    profile.credentialPw = QStringLiteral("pw");
    profile.transport = Transport::Tcp;
    profile.security = Security::Tls;
    profile.sni = QStringLiteral("node.example.com");
    profile.supported = true;

    BuildOptions builderOptions;
    builderOptions.socksPort = 10808;
    builderOptions.httpPort = 10809;
    builderOptions.apiPort = 10085;
    builderOptions.captureMode = ConfigBuilder::kCaptureModeTproxy;
    builderOptions.capturePort = 0;
    const BuildResult built = ConfigBuilder::build(profile, builderOptions);
    QVERIFY2(built.ok, qPrintable(built.errorCode + QStringLiteral(": ")
                                      + built.errorDetail));

    CaptureMode::Options captureOptions;
    captureOptions.socksPort = 10808;
    captureOptions.httpPort = 10809;
    captureOptions.apiPort = 10085;
    captureOptions.capturePort = 0;
    captureOptions.xrayPath = QStringLiteral("/usr/bin/xray");

    CaptureMode *capture = CaptureMode::instance();
    capture->enableAsync(CaptureMode::Mode::Tproxy, captureOptions, built.config);
    QCOMPARE(capture->state(), CaptureMode::State::Preparing);
    QApplication::processEvents();
    QVERIFY2(!button->isEnabled(), "接管准备中控制坞模式按钮必须禁用");
    QVERIFY2(button->toolTip().contains(QStringLiteral("连接进行中")),
             qPrintable(button->toolTip()));
    for (int mode = 0; mode < Settings::kCaptureModeCount; ++mode) {
        QVERIFY2(!menu->actions().at(mode)->isEnabled(),
                 "Preparing 时控制坞菜单 5 项必须全部禁用");
    }
    QTRY_VERIFY_WITH_TIMEOUT(client != nullptr, 5000);
    client->abort();
    client->deleteLater();
    client = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT(capture->state() == CaptureMode::State::Failed, 5000);
    QApplication::processEvents();
    QVERIFY2(refresh(), "onConnectionStateChanged 调用失败");
    QVERIFY(button->isEnabled());
    for (int mode = 0; mode < Settings::kCaptureModeCount; ++mode)
        QVERIFY(menu->actions().at(mode)->isEnabled());

    capture->disableAsync();
    QCOMPARE(capture->state(), CaptureMode::State::Stopping);
    QApplication::processEvents();
    QVERIFY2(!button->isEnabled(), "撤销接管中控制坞模式按钮必须禁用");
    for (int mode = 0; mode < Settings::kCaptureModeCount; ++mode) {
        QVERIFY2(!menu->actions().at(mode)->isEnabled(),
                 "Stopping 时控制坞菜单 5 项必须全部禁用");
    }
    QTRY_VERIFY_WITH_TIMEOUT(client != nullptr, 5000);
    client->abort();
    client->deleteLater();
    client = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT(capture->state() == CaptureMode::State::Failed, 5000);
    QApplication::processEvents();
    QVERIFY2(refresh(), "onConnectionStateChanged 调用失败");
    QVERIFY(button->isEnabled());

    CaptureMode::clearTestingOverrides();
    CaptureMode::setSocketPathForTesting(
        Paths::dataDir() + QStringLiteral("/no-host-capture.sock"));
    server.close();
    s.setCaptureMode(Settings::kCaptureModeLocalOnly);
    QVERIFY(refresh());
}

void GuiWiringTest::inspectorExpandButtonSlideAndMask()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *pane = m_window->findChild<MapPane *>();
    auto *sheet = m_window->findChild<BottomSheet *>();
    QVERIFY(nav != nullptr);
    QVERIFY(pane != nullptr);
    QVERIFY(sheet != nullptr);

    m_window->resize(1280, 800);
    nav->setCurrentRow(0);
    QApplication::processEvents();
    sheet->setSnap(BottomSheet::Snap::Collapsed, /*animate=*/false);
    sheet->showMainExpanded();
    QApplication::processEvents();

    auto *expand = sheet->findChild<QPushButton *>(QStringLiteral("sheetExpandButton"));
    auto *dock = sheet->findChild<QWidget *>(QStringLiteral("sheetDock"));
    auto *inspector = sheet->findChild<QWidget *>(QStringLiteral("inspectorPanel"));
    QVERIFY(expand != nullptr);
    QVERIFY(dock != nullptr);
    QVERIFY(inspector != nullptr);
    QVERIFY(expand->isVisible());
    QVERIFY(!inspector->isVisible());

    const QPoint mapCenter = pane->rect().center();
    QVERIFY2(sheet->mask().contains(dock->mapTo(sheet, dock->rect().center())),
             "收起态 mask 未覆盖控制坞");
    QVERIFY2(!sheet->mask().contains(mapCenter),
             "收起态 mask 挡住了地图中心交互");

    expand->click();
    QApplication::processEvents();
    QVERIFY2(sheet->snap() != BottomSheet::Snap::Collapsed,
             "点击展开按钮未展开 Inspector");
    QTest::qWait(340);
    QApplication::processEvents();
    QVERIFY2(inspector->isVisible(), "展开动画结束后 Inspector 不可见");
    QCOMPARE(inspector->geometry(), sheet->inspectorGeometry());
    QVERIFY2(sheet->mask().contains(inspector->mapTo(sheet, inspector->rect().center())),
             "展开态 mask 未覆盖 Inspector");
    QVERIFY2(!sheet->mask().contains(mapCenter),
             "展开态 mask 挡住了地图中心交互");

    expand->click();
    QApplication::processEvents();
    QCOMPARE(sheet->snap(), BottomSheet::Snap::Collapsed);
    QTest::qWait(340);
    QApplication::processEvents();
    QVERIFY2(!inspector->isVisible(), "收起动画结束后 Inspector 仍可见");
    QVERIFY2(sheet->mask().contains(dock->mapTo(sheet, dock->rect().center())),
             "收起后 mask 未覆盖控制坞");
    QVERIFY2(!sheet->mask().contains(mapCenter),
             "收起后 mask 仍挡住地图中心交互");
}

void GuiWiringTest::inspectorOverviewHasSingleColumnLinkAndCompactMetrics()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *sheet = m_window->findChild<BottomSheet *>();
    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    auto *tree = m_window->findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY(nav != nullptr);
    QVERIFY(sheet != nullptr);
    QVERIFY(search != nullptr);
    QVERIFY(tree != nullptr);

    m_window->resize(1280, 800);
    nav->setCurrentRow(0);
    QApplication::processEvents();
    sheet->setSnap(BottomSheet::Snap::Half, /*animate=*/false);
    sheet->showMainExpanded();
    QApplication::processEvents();

    search->setText(QStringLiteral("东京"));
    QApplication::processEvents();
    QVERIFY2(selectFirstProfileRow(tree), "东京过滤后找不到可选的节点行");
    QApplication::processEvents();

    auto label = [sheet](const char *name) {
        return sheet->findChild<QLabel *>(QString::fromLatin1(name));
    };
    auto *linkCard = sheet->findChild<QWidget *>(QStringLiteral("infoCardLink"));
    QVERIFY2(linkCard != nullptr, "找不到 #infoCardLink");
    QVERIFY2(qobject_cast<M3::Card *>(linkCard) != nullptr, "链路卡应是 M3::Card");

    int captionX = -1;
    const QList<QLabel *> captions =
        linkCard->findChildren<QLabel *>(QStringLiteral("cardFieldCaption"));
    QVERIFY2(captions.size() >= 9,
             qPrintable(QStringLiteral("链路卡字段标题只有 %1 个").arg(captions.size())));
    for (QLabel *caption : captions) {
        const int x = caption->mapTo(linkCard, QPoint(0, 0)).x();
        if (captionX < 0)
            captionX = x;
        QVERIFY2(qAbs(x - captionX) <= 1, "链路卡字段标题未左对齐成单列");
    }

    const QStringList valueNames = {
        QStringLiteral("cardLinkServer"), QStringLiteral("cardLinkPort"),
        QStringLiteral("cardLinkFlow"), QStringLiteral("cardLinkFingerprint"),
        QStringLiteral("cardLinkSni"), QStringLiteral("cardLinkPath"),
        QStringLiteral("cardLinkHost"), QStringLiteral("cardLinkMux"),
        QStringLiteral("cardLinkTls"),
    };
    QWidget *previousValue = nullptr;
    for (const QString &name : valueNames) {
        QLabel *value = label(name.toLatin1().constData());
        QVERIFY2(value != nullptr, qPrintable(QStringLiteral("缺少 #%1").arg(name)));
        QVERIFY2(qobject_cast<M3::ElidedLabel *>(value) == nullptr,
                 qPrintable(QStringLiteral("#%1 不应使用 ElidedLabel 截断").arg(name)));
        const QRect rect(value->mapTo(linkCard, QPoint(0, 0)), value->size());
        QVERIFY2(rect.left() > captionX + 30,
                 qPrintable(QStringLiteral("#%1 未落在右侧数值列").arg(name)));
        QVERIFY2(rect.right() <= linkCard->width() - 8,
                 qPrintable(QStringLiteral("#%1 溢出链路卡").arg(name)));
        if (previousValue != nullptr) {
            const QRect prev(previousValue->mapTo(linkCard, QPoint(0, 0)),
                             previousValue->size());
            QVERIFY2(rect.top() >= prev.bottom() - 1,
                     qPrintable(QStringLiteral("#%1 与上一字段重叠（不是单列）").arg(name)));
        }
        previousValue = value;
    }
    auto *server = label("cardLinkServer");
    auto *tls = label("cardLinkTls");
    QVERIFY(server != nullptr);
    QVERIFY(tls != nullptr);
    QCOMPARE(server->text(), QStringLiteral("tk1.example.com"));
    QVERIFY2(server->wordWrap()
                 || server->fontMetrics().horizontalAdvance(server->text())
                        <= server->width(),
             "服务器地址被截断");
    QVERIFY2(tls->text().contains(QStringLiteral("严格校验")),
             qPrintable(tls->text()));
    QVERIFY2(tls->wordWrap()
                 || tls->fontMetrics().horizontalAdvance(tls->text()) <= tls->width(),
             "安全策略文字被截断");

    auto *speedCard = sheet->findChild<QWidget *>(QStringLiteral("infoCardSpeed"));
    QVERIFY2(speedCard != nullptr, "找不到 #infoCardSpeed");
    sheet->setSpeedMetrics(QStringLiteral("1.24 MB/s"), QStringLiteral("186 KB/s"),
                           QStringLiteral("2.00 MB/s"), QStringLiteral("12.3 MB"));
    QApplication::processEvents();
    auto *down = label("cardSpeedDown");
    auto *up = label("cardSpeedUp");
    auto *peak = label("cardSpeedPeak");
    auto *total = label("cardSpeedTotal");
    QVERIFY(down && up && peak && total);
    const QPoint downPos = down->mapTo(speedCard, QPoint(0, 0));
    const QPoint upPos = up->mapTo(speedCard, QPoint(0, 0));
    const QPoint peakPos = peak->mapTo(speedCard, QPoint(0, 0));
    const QPoint totalPos = total->mapTo(speedCard, QPoint(0, 0));
    QVERIFY2(qAbs(downPos.y() - upPos.y()) <= 2, "下行/上行不在同一行");
    QVERIFY2(upPos.x() > downPos.x(), "上行应位于下行右侧");
    QVERIFY2(peakPos.y() > downPos.y() && qAbs(peakPos.y() - totalPos.y()) <= 2,
             "本轮峰值/累计流量应位于第二行同一行");
    QVERIFY2(totalPos.x() > peakPos.x(), "累计流量应位于本轮峰值右侧");
    QCOMPARE(peak->text(), QStringLiteral("2.00 MB/s"));
    QVERIFY2(!peak->wordWrap(), "本轮峰值不应启用换行");
    QVERIFY2(peak->height() <= peak->fontMetrics().height() * 2,
             qPrintable(QStringLiteral("本轮峰值高度 %1 出现折行").arg(peak->height())));
    QVERIFY2(peak->width() >= peak->fontMetrics().horizontalAdvance(peak->text()),
             "本轮峰值数值被截断");
    for (QLabel *caption : speedCard->findChildren<QLabel *>(
             QStringLiteral("cardSpeedCaption"))) {
        QVERIFY2(!caption->wordWrap(), "速率指标标题不应折行");
        QVERIFY2(caption->width()
                     >= caption->fontMetrics().horizontalAdvance(caption->text()),
                 qPrintable(QStringLiteral("速率标题被截断：%1").arg(caption->text())));
    }

    sheet->setCoreRuntime(
        QStringLiteral("/usr/bin/xray"),
        QStringLiteral("Xray 26.11.9 (Xray, Penetrates Everything.) cc94037-dirty "
                       "(go1.27.4-X:nodwarf5 linux/amd64)"),
        4242, QStringLiteral("00:01:23"), false);
    QApplication::processEvents();
    auto *core = label("cardCorePath");
    QVERIFY(core != nullptr);
    QCOMPARE(core->text(), QStringLiteral("Xray 26.11.9 · Go 1.27"));
    QVERIFY2(qobject_cast<M3::ElidedLabel *>(core) == nullptr,
             "内核版本不应使用 ElidedLabel 截断");
    QVERIFY2(core->width() >= core->fontMetrics().horizontalAdvance(core->text()),
             "内核版本仍被截断");
    QVERIFY(core->toolTip().contains(QStringLiteral("/usr/bin/xray")));
    QVERIFY(core->toolTip().contains(QStringLiteral("cc94037-dirty")));

    // Changing the core path manually must refresh the diagnostic card without reconnecting.
    auto *settingsPage = m_window->findChild<SettingsPage *>();
    QVERIFY(settingsPage != nullptr);
    const QString previousCorePath = Settings::instance().corePath();
    QVERIFY(QMetaObject::invokeMethod(settingsPage, "corePathChanged", Qt::DirectConnection,
                                      Q_ARG(QString, QStringLiteral("/opt/xray-test/xray"))));
    QApplication::processEvents();
    QVERIFY2(core->toolTip().contains(QStringLiteral("/opt/xray-test/xray")),
             qPrintable(QStringLiteral("内核路径变更后诊断卡未刷新：%1").arg(core->toolTip())));
    QVERIFY(QMetaObject::invokeMethod(settingsPage, "corePathChanged", Qt::DirectConnection,
                                      Q_ARG(QString, previousCorePath)));
    QApplication::processEvents();

    for (const char *name : {"sessionDuration", "sessionTraffic", "cardInboundSocks",
                             "cardInboundHttp", "cardSpeedDown", "cardSpeedUp",
                             "cardSpeedPeak", "cardSpeedTotal", "cardLinkPort",
                             "cardCoreRuntime"}) {
        QLabel *metric = m_window->findChild<QLabel *>(QString::fromLatin1(name));
        if (metric == nullptr)
            metric = sheet->findChild<QLabel *>(QString::fromLatin1(name));
        QVERIFY2(metric != nullptr,
                 qPrintable(QStringLiteral("找不到等宽数字标签 #%1")
                                .arg(QString::fromLatin1(name))));
        QVERIFY2(QFontInfo(metric->font()).fixedPitch(),
                 qPrintable(QStringLiteral("#%1 未使用等宽字体：%2")
                                .arg(QString::fromLatin1(name), metric->font().family())));
    }

    search->clear();
    QApplication::processEvents();
}

void GuiWiringTest::ipDetailPageCompactGridAndActions()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *sheet = m_window->findChild<BottomSheet *>();
    QVERIFY(nav != nullptr);
    QVERIFY(sheet != nullptr);

    m_window->resize(1280, 800);
    nav->setCurrentRow(0);
    QApplication::processEvents();
    sheet->setSnap(BottomSheet::Snap::Half, /*animate=*/false);
    sheet->showIpDetail();
    QApplication::processEvents();
    QWidget *page = sheet->detailPage();
    QVERIFY2(page != nullptr, "详情页没有构建");
    QVERIFY2(sheet->contentStack()->currentWidget() == page,
             "showIpDetail 未切到 IP 详情页");

    sheet->setIpDetailData(QStringLiteral("203.0.113.9"), QStringLiteral("日本 · 东京"),
                           QStringLiteral("Example ISP / AS12345"), QStringLiteral("38 ms"),
                           QStringLiteral("7"));
    QApplication::processEvents();
    auto label = [sheet](const char *name) {
        return sheet->findChild<QLabel *>(QString::fromLatin1(name));
    };
    auto *ipLabel = label("ipDetailIp");
    auto *locLabel = label("ipDetailLocation");
    auto *ispLabel = label("ipDetailIsp");
    auto *latLabel = label("ipDetailLatency");
    auto *hopLabel = label("ipDetailHopCount");
    QVERIFY(ipLabel && locLabel && ispLabel && latLabel && hopLabel);
    QCOMPARE(ipLabel->text(), QStringLiteral("203.0.113.9"));
    QCOMPARE(locLabel->text(), QStringLiteral("日本 · 东京"));
    QCOMPARE(ispLabel->text(), QStringLiteral("Example ISP / AS12345"));
    QCOMPARE(latLabel->text(), QStringLiteral("38 ms"));
    QCOMPARE(hopLabel->text(), QStringLiteral("7"));
    QVERIFY(ipLabel->toolTip().contains(QStringLiteral("203.0.113.9")));

    auto *ipTile = ipLabel->parentWidget();
    auto *locTile = locLabel->parentWidget();
    auto *ispTile = ispLabel->parentWidget();
    auto *latTile = latLabel->parentWidget();
    auto *hopTile = hopLabel->parentWidget();
    QVERIFY(ipTile && locTile && ispTile && latTile && hopTile);
    const QRect ipR(ipTile->mapTo(page, QPoint(0, 0)), ipTile->size());
    const QRect locR(locTile->mapTo(page, QPoint(0, 0)), locTile->size());
    const QRect ispR(ispTile->mapTo(page, QPoint(0, 0)), ispTile->size());
    const QRect latR(latTile->mapTo(page, QPoint(0, 0)), latTile->size());
    const QRect hopR(hopTile->mapTo(page, QPoint(0, 0)), hopTile->size());
    QVERIFY2(ipR.width() > locR.width() + 40, "当前 IP 应通栏展示");
    QVERIFY2(qAbs(locR.top() - ispR.top()) <= 2, "归属地与运营商应同一行");
    QVERIFY(ispR.left() > locR.left());
    QVERIFY2(qAbs(latR.top() - hopR.top()) <= 2, "延迟与跳数应同一行");
    QVERIFY(hopR.left() > latR.left());
    QVERIFY(latR.top() > locR.top());
    QVERIFY2(locR.left() == latR.left(), "两列网格左列应对齐");
    QVERIFY2(locR.width() >= 120 && ispR.width() >= 120, "两列指标过窄");
    QVERIFY2(ispR.right() <= page->width() && hopR.right() <= page->width(),
             "指标网格溢出详情页");

    auto *routeBtn = sheet->findChild<M3::PillButton *>(QStringLiteral("routeTestButton"));
    auto *hopSwitch = sheet->findChild<M3::Switch *>(QStringLiteral("showHopRouteSwitch"));
    auto *hopSwitchLabel = sheet->findChild<QLabel *>(QStringLiteral("showHopRouteLabel"));
    QVERIFY(routeBtn && hopSwitch && hopSwitchLabel);
    const QPoint buttonPos = routeBtn->mapTo(page, routeBtn->rect().center());
    const QPoint switchPos = hopSwitch->mapTo(page, hopSwitch->rect().center());
    const QPoint switchLabelPos = hopSwitchLabel->mapTo(page, hopSwitchLabel->rect().center());
    QVERIFY2(qAbs(buttonPos.y() - switchPos.y()) <= 4
                 && qAbs(buttonPos.y() - switchLabelPos.y()) <= 4,
             "线路测试动作栏不在同一行");
    QVERIFY2(switchLabelPos.x() > buttonPos.x() && switchPos.x() > switchLabelPos.x(),
             "动作栏顺序应为 测试按钮→标签→开关");

    QSignalSpy routeSpy(sheet, &BottomSheet::routeTestRequested);
    routeBtn->click();
    QCOMPARE(routeSpy.count(), 1);
    sheet->setRouteTestBusy(true);
    QApplication::processEvents();
    QVERIFY(!routeBtn->isEnabled());
    QVERIFY(routeBtn->text().contains(QStringLiteral("正在测试")));
    sheet->setRouteTestBusy(false);
    QApplication::processEvents();
    QVERIFY(routeBtn->isEnabled());

    auto *hopList = sheet->findChild<QListWidget *>(QStringLiteral("hopList"));
    auto *hint = sheet->findChild<QLabel *>(QStringLiteral("hopEmptyHint"));
    auto *status = sheet->findChild<QLabel *>(QStringLiteral("routeStatusLabel"));
    QVERIFY(hopList && hint && status);
    QVERIFY2(!hopList->isVisible() && hint->isVisible(),
             "无跳点时应显示占位提示");
    QVERIFY2(hint->height() >= 60, "空跳点提示没有填充剩余空间");

    QVector<BottomSheet::RouteHopView> hops;
    BottomSheet::RouteHopView first;
    first.ttl = 1;
    first.address = QStringLiteral("192.0.2.1");
    first.location = QStringLiteral("本地网关");
    first.rttText = QStringLiteral("2 ms");
    first.hasReply = true;
    BottomSheet::RouteHopView second;
    second.ttl = 2;
    second.address = QStringLiteral("203.0.113.1");
    second.location = QStringLiteral("东京");
    second.rttText = QStringLiteral("18 ms");
    second.hasReply = true;
    hops << first << second;
    sheet->setRouteHops(hops);
    QApplication::processEvents();
    QVERIFY2(hopList->isVisible() && !hint->isVisible(),
             "有跳点时应显示列表并隐藏占位提示");
    QCOMPARE(hopList->count(), 2);
    QVERIFY2(hopList->height() >= 90, "跳点列表未填充剩余空间");

    sheet->clearRouteHops();
    QApplication::processEvents();
    QVERIFY(!hopList->isVisible() && hint->isVisible());
    sheet->clearIpDetail();
    QApplication::processEvents();
    QCOMPARE(ipLabel->text(), QStringLiteral("—"));
    QCOMPARE(status->text(), QStringLiteral("尚未测试当前线路"));
    QCOMPARE(hopList->count(), 0);

    sheet->showMainExpanded();
    QApplication::processEvents();
    QCOMPARE(sheet->contentStack()->currentIndex(), 0);
}

void GuiWiringTest::profileFilterChipsNarrowToSubscription()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *stack = m_window->findChild<QStackedWidget *>(QStringLiteral("pageStack"));
    auto *tree = m_window->findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    auto *count = m_window->findChild<QLabel *>(QStringLiteral("profileCount"));
    QVERIFY(nav != nullptr);
    QVERIFY(stack != nullptr);
    QVERIFY(tree != nullptr);
    QVERIFY(search != nullptr);
    QVERIFY(count != nullptr);

    nav->setCurrentRow(1);
    QApplication::processEvents();
    QWidget *page = stack->widget(1);

    auto chips = page->findChildren<M3::Chip *>(QStringLiteral("profileFilterChip"));
    QVERIFY2(chips.size() >= 3,
             qPrintable(QStringLiteral("订阅筛选胶囊只有 %1 颗（预期 全部 + 两个订阅）")
                            .arg(chips.size())));

    auto findChip = [page](const QString &text) -> M3::Chip * {
        const auto all =
            page->findChildren<M3::Chip *>(QStringLiteral("profileFilterChip"));
        for (M3::Chip *chip : all) {
            if (chip->text() == text)
                return chip;
        }
        return nullptr;
    };

    M3::Chip *backup = findChip(QStringLiteral("备用机场"));
    QVERIFY2(backup != nullptr, "找不到「备用机场」筛选胶囊");
    QTest::mouseClick(backup, Qt::LeftButton, Qt::NoModifier, backup->rect().center());
    QApplication::processEvents();
    QCOMPARE(countProfileRows(tree), 1);
    QCOMPARE(count->text(), QStringLiteral("1/%1").arg(XrayaGuiTest::kFixtureProfileCount));

    search->setText(QStringLiteral("东京"));
    QApplication::processEvents();
    QCOMPARE(countProfileRows(tree), 0);
    QCOMPARE(count->text(), QStringLiteral("0/%1").arg(XrayaGuiTest::kFixtureProfileCount));

    M3::Chip *all = findChip(QStringLiteral("全部"));
    QVERIFY2(all != nullptr, "找不到「全部」筛选胶囊");
    QTest::mouseClick(all, Qt::LeftButton, Qt::NoModifier, all->rect().center());
    QApplication::processEvents();
    search->clear();
    QApplication::processEvents();
    QCOMPARE(countProfileRows(tree), XrayaGuiTest::kFixtureProfileCount);

    nav->setCurrentRow(0);
    QApplication::processEvents();
}

void GuiWiringTest::logLevelFiltersAndAutoscrollToggle()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *view = m_window->findChild<QPlainTextEdit *>(QStringLiteral("logView"));
    auto *scrollButton =
        m_window->findChild<M3::PillButton *>(QStringLiteral("logAutoScrollButton"));
    QVERIFY(nav != nullptr);
    QVERIFY(view != nullptr);
    QVERIFY(scrollButton != nullptr);

    QVERIFY(QMetaObject::invokeMethod(m_window, "onConnectionLog", Qt::DirectConnection,
                                      Q_ARG(QString, QStringLiteral("[WARN] 测试警告标记"))));
    QVERIFY(QMetaObject::invokeMethod(m_window, "onConnectionLog", Qt::DirectConnection,
                                      Q_ARG(QString, QStringLiteral("[ERROR] 测试错误标记"))));
    QVERIFY(QMetaObject::invokeMethod(m_window, "onConnectionLog", Qt::DirectConnection,
                                      Q_ARG(QString, QStringLiteral("测试信息标记"))));
    QApplication::processEvents();

    nav->setCurrentRow(3);
    QApplication::processEvents();

    auto levelChip = [this](int level) -> M3::Chip * {
        const auto chips = m_window->findChildren<M3::Chip *>(
            QStringLiteral("logLevelChip"));
        for (M3::Chip *chip : chips) {
            if (chip->property("logLevel").toInt() == level)
                return chip;
        }
        return nullptr;
    };
    auto text = [view](const QString &token) {
        return view->toPlainText().contains(token);
    };

    M3::Chip *warnChip = levelChip(1);
    QVERIFY(warnChip != nullptr);
    QTest::mouseClick(warnChip, Qt::LeftButton, Qt::NoModifier, warnChip->rect().center());
    QApplication::processEvents();
    QVERIFY2(text(QStringLiteral("测试警告标记")), "WARN 筛选把警告行也滤掉了");
    QVERIFY2(!text(QStringLiteral("测试错误标记")), "WARN 筛选里混进了错误行");
    QVERIFY2(!text(QStringLiteral("测试信息标记")), "WARN 筛选里混进了普通信息行");

    M3::Chip *errorChip = levelChip(2);
    QVERIFY(errorChip != nullptr);
    QTest::mouseClick(errorChip, Qt::LeftButton, Qt::NoModifier, errorChip->rect().center());
    QApplication::processEvents();
    QVERIFY(text(QStringLiteral("测试错误标记")));
    QVERIFY(!text(QStringLiteral("测试警告标记")));

    M3::Chip *allChip = levelChip(-1);
    QVERIFY(allChip != nullptr);
    QTest::mouseClick(allChip, Qt::LeftButton, Qt::NoModifier, allChip->rect().center());
    QApplication::processEvents();
    QVERIFY(text(QStringLiteral("测试警告标记")));
    QVERIFY(text(QStringLiteral("测试错误标记")));
    QVERIFY(text(QStringLiteral("测试信息标记")));

    QVERIFY2(scrollButton->isSelected(), "自动滚动默认应当是开启的");
    QTest::mouseClick(scrollButton, Qt::LeftButton, Qt::NoModifier,
                      scrollButton->rect().center());
    QApplication::processEvents();
    QVERIFY2(!scrollButton->isSelected(), "点击后自动滚动没有关闭");
    QTest::mouseClick(scrollButton, Qt::LeftButton, Qt::NoModifier,
                      scrollButton->rect().center());
    QApplication::processEvents();
    QVERIFY2(scrollButton->isSelected(), "第二次点击没有恢复自动滚动");

    nav->setCurrentRow(0);
    QApplication::processEvents();
}

void GuiWiringTest::appLogReachesLogPage()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *view = m_window->findChild<QPlainTextEdit *>(QStringLiteral("logView"));
    QVERIFY(nav != nullptr);
    QVERIFY(view != nullptr);

    const QString marker = QStringLiteral("applog-direct-probe");
    AppLog::instance().info(marker);
    QApplication::processEvents();
    nav->setCurrentRow(3);
    QApplication::processEvents();
    QVERIFY2(view->toPlainText().contains(marker),
             "AppLog::lineAdded did not reach the Log page");

    const QString warnMarker = QStringLiteral("applog-warn-probe");
    AppLog::instance().warn(warnMarker);
    QApplication::processEvents();
    QVERIFY2(view->toPlainText().contains(warnMarker),
             "AppLog warn line did not reach the Log page");

    QVERIFY(QMetaObject::invokeMethod(m_window, "onConnectionError", Qt::DirectConnection,
                                      Q_ARG(QString, QStringLiteral("probe error message")),
                                      Q_ARG(QString, QStringLiteral("XE-TEST-999"))));
    QApplication::processEvents();
    auto *snack = m_window->findChild<M3::Snackbar *>();
    QVERIFY2(snack != nullptr && snack->isVisible(),
             "Connection error did not show the snackbar");

    nav->setCurrentRow(0);
    QApplication::processEvents();
}

void GuiWiringTest::m3InputsClampBoundaries()
{
    M3::NumberField portField;
    portField.setRange(1, 65535);
    portField.setValue(0);
    QCOMPARE(portField.value(), 1);
    portField.setValue(70000);
    QCOMPARE(portField.value(), 65535);
    portField.setValue(443);
    QCOMPARE(portField.value(), 443);
    QCOMPARE(portField.minimum(), 1);
    QCOMPARE(portField.maximum(), 65535);

    M3::Slider slider;
    slider.setRange(30, 100);
    slider.setValue(0);
    QCOMPARE(slider.value(), 30);
    slider.setValue(200);
    QCOMPARE(slider.value(), 100);
    slider.setValue(55);
    QCOMPARE(slider.value(), 55);
}

void GuiWiringTest::accentPaletteSwitchAndPersistence()
{
    const QColor primaryBefore = Theme::palette().primary;
    m_window->setAccentColor(QStringLiteral("#E05A8A"));
    QApplication::processEvents();

    QCOMPARE(m_window->accentColor(), QStringLiteral("#e05a8a"));
    QCOMPARE(QSettings().value(QStringLiteral("ui/accentColor")).toString(),
             QStringLiteral("#e05a8a"));
    QVERIFY2(Theme::palette().primary != primaryBefore,
             "强调色改了，但 Theme::palette().primary 没变");
    QVERIFY(Theme::palette().primaryContainer.isValid());
    QVERIFY(Theme::palette().onPrimaryContainer.isValid());
    QVERIFY(Theme::palette().surfaceTint.isValid());

    const QColor pinkPrimary = Theme::palette().primary;
    m_window->setAccentColor(QStringLiteral("#2BB673"));
    QApplication::processEvents();
    QVERIFY2(Theme::palette().primary != pinkPrimary,
             "第二次换色没有刷新调色板（tonal 表面仍是上一套）");

    m_window->setThemeMode(1);
    QApplication::processEvents();
    QCOMPARE(m_window->themeMode(), 1);
    QCOMPARE(QSettings().value(QStringLiteral("ui/themeMode")).toInt(), 1);
    m_window->setThemeMode(0);
    QApplication::processEvents();
    QCOMPARE(m_window->themeMode(), 0);
    QCOMPARE(QSettings().value(QStringLiteral("ui/themeMode")).toInt(), 0);

    m_window->setAccentColor(QStringLiteral("#4C8DF6"));
    QApplication::processEvents();
}

void GuiWiringTest::mapBackgroundFollowsAccentPalette()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *map = m_window->findChild<MapView *>();
    QVERIFY(nav != nullptr);
    QVERIFY(map != nullptr);

    const int previousTheme = m_window->themeMode();
    const QString previousAccent = m_window->accentColor();
    const auto restore = qScopeGuard([&] {
        m_window->setThemeMode(previousTheme);
        m_window->setAccentColor(previousAccent);
        nav->setCurrentRow(0);
        QApplication::processEvents();
    });

    nav->setCurrentRow(0);
    map->clearRoute();
    map->setShowHopRoute(false);
    map->setMarkerActive(false);
    map->clearLocalOrigin();
    map->setContentOpacity(1.0);
    QApplication::processEvents();

    for (int mode : {0, 1}) {
        m_window->setThemeMode(mode);
        m_window->setAccentColor(QStringLiteral("#C4316B"));
        QApplication::processEvents();
        const Theme::Palette rose = Theme::palette();
        const QImage roseImage = map->grab().toImage();
        QVERIFY2(!roseImage.isNull(), "MapView grab returned an empty image");

        m_window->setAccentColor(QStringLiteral("#1E9E63"));
        QApplication::processEvents();
        const Theme::Palette green = Theme::palette();
        const QImage greenImage = map->grab().toImage();
        QVERIFY2(!greenImage.isNull(), "MapView grab returned an empty image");

        QVERIFY2(green.mapOceanTop != rose.mapOceanTop
                     || green.mapOceanMid != rose.mapOceanMid
                     || green.mapOceanBottom != rose.mapOceanBottom,
                 qPrintable(QStringLiteral("Mode %1: map ocean colors ignored the accent change")
                                .arg(mode)));
        QVERIFY2(green.mapLand != rose.mapLand,
                 qPrintable(QStringLiteral("Mode %1: map land color ignored the accent change")
                                .arg(mode)));
        QVERIFY2(green.mapCoast != rose.mapCoast,
                 qPrintable(QStringLiteral("Mode %1: map coast color ignored the accent change")
                                .arg(mode)));
        QVERIFY2(greenImage != roseImage,
                 qPrintable(QStringLiteral("Mode %1: rendered map stayed identical across accents")
                                .arg(mode)));
        QVERIFY2(countNear(roseImage, rose.mapLand, 8) > 500,
                 qPrintable(QStringLiteral("Mode %1: rendered map does not use the rose land tone")
                                .arg(mode)));
        QVERIFY2(countNear(greenImage, green.mapLand, 8) > 500,
                 qPrintable(QStringLiteral("Mode %1: rendered map does not use the green land tone")
                                .arg(mode)));
        QVERIFY2(countNear(roseImage, rose.mapOceanMid, 15) > 500,
                 qPrintable(QStringLiteral("Mode %1: rendered map does not use the rose ocean tone")
                                .arg(mode)));
        QVERIFY2(countNear(greenImage, green.mapOceanMid, 15) > 500,
                 qPrintable(QStringLiteral("Mode %1: rendered map does not use the green ocean tone")
                                .arg(mode)));
    }
}

void GuiWiringTest::themeAccentSourcesStayConsistent()
{
    auto *map = m_window->findChild<MapView *>();
    auto *sheet = m_window->findChild<BottomSheet *>();
    QVERIFY(map != nullptr);
    QVERIFY(sheet != nullptr);
    auto *spark = sheet->findChild<SpeedSparkline *>(QStringLiteral("cardSpeedSparkline"));
    QVERIFY2(spark != nullptr, "Missing cardSpeedSparkline");

    const int previousTheme = m_window->themeMode();
    const QString previousAccent = m_window->accentColor();
    const auto restore = qScopeGuard([&] {
        m_window->setThemeMode(previousTheme);
        m_window->setAccentColor(previousAccent);
        QApplication::processEvents();
    });

    for (int mode : {0, 1}) {
        m_window->setThemeMode(mode);
        m_window->setAccentColor(QStringLiteral("#C4316B"));
        QApplication::processEvents();
        QCOMPARE(map->accentColor(), Theme::palette().primary);
        QCOMPARE(spark->accentColor(), Theme::palette().primary);

        m_window->setThemeMode(mode == 0 ? 1 : 0);
        QApplication::processEvents();
        QCOMPARE(map->accentColor(), Theme::palette().primary);
        QCOMPARE(spark->accentColor(), Theme::palette().primary);
    }
}

void GuiWiringTest::mapOpacityZeroClearsPreviousFrame()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *map = m_window->findChild<MapView *>();
    QVERIFY(nav != nullptr);
    QVERIFY(map != nullptr);

    const int previousOpacity = m_window->mapOpacity();
    const auto restore = qScopeGuard([&] {
        nav->setCurrentRow(0);
        m_window->setMapOpacity(previousOpacity);
        QApplication::processEvents();
    });

    nav->setCurrentRow(0);
    map->clearRoute();
    map->setShowHopRoute(false);
    map->setMarkerActive(false);
    map->clearLocalOrigin();
    m_window->setMapOpacity(100);
    QApplication::processEvents();
    QTRY_VERIFY_WITH_TIMEOUT(map->contentOpacity() > 0.99, 3000);

    const QPoint localPoint(int(map->width() * 0.39), int(map->height() * 0.55));
    const QPoint windowPoint = map->mapTo(m_window, localPoint);
    const QImage before = m_window->grab().toImage();
    QVERIFY2(!before.isNull(), "MainWindow grab before hiding the map failed");
    const QColor mapPixel = before.pixelColor(windowPoint);

    m_window->setMapOpacity(0);
    QApplication::processEvents();
    QTRY_COMPARE_WITH_TIMEOUT(map->backgroundOpacity(), 0.0, 1000);
    QCOMPARE(map->contentOpacity(), 1.0);
    const QImage after = m_window->grab().toImage();
    QVERIFY2(!after.isNull(), "MainWindow grab after hiding the map failed");
    const QColor actual = after.pixelColor(windowPoint);

    const qreal t = qBound(0.0, qreal(windowPoint.y()) / qMax(1, m_window->height() - 1), 1.0);
    const QColor top = Theme::palette().wallpaperTop;
    const QColor bottom = Theme::palette().wallpaperBottom;
    const QColor expected(qRound(top.red() * (1.0 - t) + bottom.red() * t),
                          qRound(top.green() * (1.0 - t) + bottom.green() * t),
                          qRound(top.blue() * (1.0 - t) + bottom.blue() * t));
    QVERIFY2(colorNear(actual, expected, 12),
             qPrintable(QStringLiteral("Map at 0% opacity left a stale pixel %1 instead of wallpaper %2")
                            .arg(actual.name(), expected.name())));
    QVERIFY2(actual != mapPixel,
             qPrintable(QStringLiteral("Map pixel %1 survived at 0% opacity").arg(actual.name())));
}

void GuiWiringTest::mapOpacityOnlyAffectsBaseLayer()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *map = m_window->findChild<MapView *>();
    QVERIFY(nav != nullptr);
    QVERIFY(map != nullptr);

    const int previousOpacity = m_window->mapOpacity();
    const auto restore = qScopeGuard([&] {
        nav->setCurrentRow(0);
        map->clearRoute();
        map->setShowHopRoute(false);
        map->setMarkerActive(false);
        map->clearLocalOrigin();
        map->setContentOpacity(1.0);
        m_window->setMapOpacity(previousOpacity);
        QApplication::processEvents();
    });

    nav->setCurrentRow(0);
    map->clearRoute();
    map->setShowHopRoute(false);
    map->clearLocalOrigin();
    m_window->setMapOpacity(0);
    map->setContentOpacity(1.0);
    map->setMarker(QPointF(139.7, 35.7), QStringLiteral("Tokyo"));
    map->setMarkerActive(true);
    QApplication::processEvents();

    QCOMPARE(map->backgroundOpacity(), 0.0);
    QCOMPARE(map->contentOpacity(), 1.0);
    const QImage image = map->grab().toImage();
    QVERIFY(!image.isNull());
    const QColor accent = Theme::palette().primary;
    QVERIFY2(countNear(image, accent, 30) > 0,
             "Route/marker disappeared when only the map base opacity was zero");
}

void GuiWiringTest::mapRepaintsAfterDirectThemeApply()
{
    const int previousTheme = m_window->themeMode();
    const QString previousAccent = m_window->accentColor();
    const auto restore = qScopeGuard([&] {
        m_window->setThemeMode(previousTheme == 0 ? 1 : 0);
        m_window->setThemeMode(previousTheme);
        m_window->setAccentColor(previousAccent);
        QApplication::processEvents();
    });

    Theme::apply(*qApp, Theme::Mode::Dark, QColor(QStringLiteral("#C4316B")));
    PaintCountingMapView map;
    SpeedSparkline spark;
    map.resize(640, 400);
    spark.resize(120, 24);
    map.show();
    spark.show();
    QApplication::processEvents();
    map.resetPaintCount();
    Theme::apply(*qApp, Theme::Mode::Light, QColor(QStringLiteral("#1E9E63")));
    QApplication::processEvents();
    QTest::qWait(20);
    QVERIFY2(map.paintCount() > 0, "MapView did not repaint after a direct Theme::apply");
    QCOMPARE(map.accentColor(), Theme::palette().primary);
    QCOMPARE(spark.accentColor(), Theme::palette().primary);
}

void GuiWiringTest::settingsRuntimeRowDropsRemovedCopy()
{
    auto *settings = m_window->findChild<SettingsPage *>();
    QVERIFY(settings != nullptr);
    bool sawRuntimeRow = false;
    for (QWidget *row : settings->findChildren<QWidget *>(QStringLiteral("settingsRow"))) {
        auto *title = row->findChild<QLabel *>(QStringLiteral("settingsLabel"));
        if (!title || title->text() != QStringLiteral("运行时与架构"))
            continue;
        sawRuntimeRow = true;
        auto *hint = row->findChild<QLabel *>(QStringLiteral("settingsHint"));
        QVERIFY2(!hint || !hint->isVisible() || hint->text().isEmpty(),
                 qPrintable(QStringLiteral("Removed runtime sentence still visible: %1")
                                .arg(hint ? hint->text() : QString())));
        QVERIFY2(!hint || !hint->text().contains(QStringLiteral("QML")),
                 "Removed QML sentence still present in the runtime row");
        QVERIFY2(!hint || !hint->text().contains(QStringLiteral("WebEngine")),
                 "Removed WebEngine sentence still present in the runtime row");
    }
    QVERIFY2(sawRuntimeRow, "Settings page lost the runtime and architecture row");
}

void GuiWiringTest::destructiveButtonsMeetContrastInBothThemes()
{
    M3::PillButton button(QStringLiteral("Delete"));
    button.setVariant(M3::ButtonVariant::Error);
    const int previousTheme = m_window->themeMode();
    const QString previousAccent = m_window->accentColor();
    const auto restore = qScopeGuard([&] {
        m_window->setThemeMode(previousTheme);
        m_window->setAccentColor(previousAccent);
        QApplication::processEvents();
    });
    for (int mode : {0, 1}) {
        m_window->setThemeMode(mode);
        m_window->setAccentColor(QStringLiteral("#4C8DF6"));
        QApplication::processEvents();
        const double ratio = contrastRatio(button.containerColor(), button.contentColor());
        QVERIFY2(ratio >= 4.5,
                 qPrintable(QStringLiteral("Mode %1 destructive button contrast is only %2")
                                .arg(mode)
                                .arg(ratio, 0, 'f', 2)));
    }
}

void GuiWiringTest::routingGeoIconsFollowTheme()
{
    auto *page = m_window->findChild<RoutingPage *>();
    QVERIFY(page != nullptr);
    const auto icons = page->findChildren<QLabel *>(QStringLiteral("routingGeoIcon"));
    QCOMPARE(icons.size(), 2);
    const int previousTheme = m_window->themeMode();
    const QString previousAccent = m_window->accentColor();
    const auto restore = qScopeGuard([&] {
        m_window->setThemeMode(previousTheme);
        m_window->setAccentColor(previousAccent);
        QApplication::processEvents();
    });
    for (int mode : {0, 1}) {
        m_window->setThemeMode(mode);
        m_window->setAccentColor(QStringLiteral("#4C8DF6"));
        QApplication::processEvents();
        const QColor ink = Theme::palette().onSecondaryContainer;
        for (QLabel *icon : icons) {
            const QImage glyph = icon->pixmap().toImage();
            QVERIFY2(!glyph.isNull(), "Missing routing Geo database icon");
            QVERIFY2(countNear(glyph, ink, 8) >= 8,
                     qPrintable(QStringLiteral("Routing Geo icon did not adopt theme %1").arg(mode)));
        }
    }
}

void GuiWiringTest::disabledCustomControlsUseDisabledPalette()
{
    const Theme::Palette p = Theme::palette();

    M3::Switch sw;
    sw.resize(52, 32);
    sw.setChecked(true);
    sw.setThumbProgress(1.0);
    sw.setEnabled(false);
    sw.show();
    QApplication::processEvents();
    const QImage switchImage = sw.grab().toImage();
    QVERIFY(!switchImage.isNull());
    const QColor switchTrack = switchImage.pixelColor(6, 16);
    QVERIFY2(colorNear(switchTrack, p.surfaceLow, 8),
             qPrintable(QStringLiteral("Disabled switch track %1 does not use disabled palette %2")
                            .arg(switchTrack.name(), p.surfaceLow.name())));
    QVERIFY(!colorNear(switchTrack, p.primary, 20));

    M3::SegmentedControl segmented;
    segmented.addOption(QStringLiteral("Proxy"));
    segmented.addOption(QStringLiteral("Direct"));
    segmented.resize(segmented.sizeHint());
    segmented.setCurrentIndex(0);
    segmented.setEnabled(false);
    segmented.show();
    QApplication::processEvents();
    const QImage segmentedImage = segmented.grab().toImage();
    QVERIFY(!segmentedImage.isNull());
    const QColor segmentFill = segmentedImage.pixelColor(segmented.width() / 4, 8);
    QVERIFY2(colorNear(segmentFill, p.surfaceHighest, 8),
             qPrintable(QStringLiteral("Disabled segment fill %1 does not use disabled palette %2")
                            .arg(segmentFill.name(), p.surfaceHighest.name())));
    QVERIFY(!colorNear(segmentFill, p.secondaryContainer, 20));

    M3::NumberField number;
    number.resize(132, 40);
    number.setEnabled(false);
    number.show();
    QApplication::processEvents();
    const QImage numberImage = number.grab().toImage();
    QVERIFY(!numberImage.isNull());
    const QColor numberFill = numberImage.pixelColor(8, 20);
    QVERIFY2(colorNear(numberFill, p.surfaceLow, 8),
             qPrintable(QStringLiteral("Disabled number field fill %1 does not use disabled palette %2")
                            .arg(numberFill.name(), p.surfaceLow.name())));
    QVERIFY(!colorNear(numberFill, p.surfaceHigh, 8));
}

void GuiWiringTest::chipActiveStateReservesIndicatorWidth()
{
    QWidget host;
    auto *layout = new QHBoxLayout(&host);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *chip = new M3::Chip(QStringLiteral("INFO 7"), &host);
    chip->setCheckIndicatorVisible(true);
    layout->addWidget(chip);
    layout->addStretch(1);
    host.resize(300, 48);
    host.show();
    QApplication::processEvents();
    const int inactiveWidth = chip->width();
    const int inactiveHint = chip->sizeHint().width();
    chip->setActive(true);
    QApplication::processEvents();
    QVERIFY2(chip->width() >= chip->sizeHint().width(),
             qPrintable(QStringLiteral("Active chip width %1 is smaller than its hint %2")
                            .arg(chip->width())
                            .arg(chip->sizeHint().width())));
    QVERIFY2(chip->width() > inactiveWidth, "Active chip did not reserve space for its check icon");
    QVERIFY2(chip->sizeHint().width() > inactiveHint, "Active chip sizeHint did not include its check icon");
}

void GuiWiringTest::hudSeparatorsBlendWithBackground()
{
    auto *pane = m_window->findChild<MapPane *>();
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    QVERIFY(pane != nullptr);
    QVERIFY(nav != nullptr);
    const auto separators = pane->findChildren<QWidget *>(QStringLiteral("mapHudSeparator"));
    QCOMPARE(separators.size(), 2);
    const int previousOpacity = m_window->mapOpacity();
    const auto restore = qScopeGuard([&] {
        nav->setCurrentRow(0);
        m_window->setMapOpacity(previousOpacity);
        QApplication::processEvents();
    });
    nav->setCurrentRow(0);
    m_window->setMapOpacity(100);
    QApplication::processEvents();
    const QPoint windowPoint = separators.first()->mapTo(
        m_window, QPoint(0, separators.first()->height() / 2));
    const QColor overMap = m_window->grab().toImage().pixelColor(windowPoint);
    m_window->setMapOpacity(0);
    QApplication::processEvents();
    const QColor overWallpaper = m_window->grab().toImage().pixelColor(windowPoint);
    QVERIFY2(overMap != overWallpaper,
             qPrintable(QStringLiteral("HUD separator stayed opaque (%1) over different backgrounds")
                            .arg(overMap.name())));
}

void GuiWiringTest::keyboardFocusIndicatorsForDropdownAndSwatch()
{
    const QColor primary = Theme::palette().primary;
    M3::Dropdown dropdown;
    dropdown.addItem(QStringLiteral("Sample"));
    dropdown.resize(200, 40);
    dropdown.show();
    dropdown.activateWindow();
    if (!QTest::qWaitForWindowActive(&dropdown, 1000))
        QSKIP("Platform does not grant window activation; skipping keyboard focus check");
    dropdown.clearFocus();
    QApplication::processEvents();
    const QImage dropdownIdle = dropdown.grab().toImage();
    dropdown.setFocus(Qt::TabFocusReason);
    QApplication::processEvents();
    QVERIFY2(dropdown.hasFocus(), "Dropdown did not accept keyboard focus");
    const QImage dropdownFocused = dropdown.grab().toImage();
    QVERIFY2(dropdownFocused != dropdownIdle, "Dropdown showed no keyboard focus indicator");
    QVERIFY2(countNear(dropdownFocused, primary, 24) > 0,
             "Dropdown focus border does not use the theme primary color");

    M3::ColorSwatch swatch(QColor(QStringLiteral("#C4316B")));
    swatch.show();
    swatch.activateWindow();
    if (!QTest::qWaitForWindowActive(&swatch, 1000))
        QSKIP("Platform does not grant window activation; skipping keyboard focus check");
    swatch.clearFocus();
    QApplication::processEvents();
    const QImage swatchIdle = swatch.grab().toImage();
    swatch.setFocus(Qt::TabFocusReason);
    QApplication::processEvents();
    QVERIFY2(swatch.hasFocus(), "ColorSwatch did not accept keyboard focus");
    const QImage swatchFocused = swatch.grab().toImage();
    QVERIFY2(swatchFocused != swatchIdle, "ColorSwatch showed no keyboard focus indicator");
    QVERIFY2(countNear(swatchFocused, primary, 24) > 0,
             "ColorSwatch focus ring does not use the theme primary color");
}

void GuiWiringTest::settingsAccentSwatchesFollowReload()
{
    auto *page = m_window->findChild<SettingsPage *>();
    QVERIFY(page != nullptr);
    const auto swatches = page->findChildren<M3::ColorSwatch *>();
    QCOMPARE(swatches.size(), 6);
    const QString previousAccent = m_window->accentColor();
    const auto restore = qScopeGuard([&] {
        m_window->setAccentColor(previousAccent);
        page->reload();
        QApplication::processEvents();
    });
    m_window->setAccentColor(QStringLiteral("#C4316B"));
    page->reload();
    QApplication::processEvents();
    int checked = 0;
    for (M3::ColorSwatch *swatch : swatches) {
        if (swatch->isChecked()) {
            ++checked;
            QCOMPARE(swatch->color().name(), QStringLiteral("#c4316b"));
        }
    }
    QCOMPARE(checked, 1);

    m_window->setAccentColor(QStringLiteral("#123456"));
    page->reload();
    QApplication::processEvents();
    checked = 0;
    for (M3::ColorSwatch *swatch : swatches)
        checked += swatch->isChecked() ? 1 : 0;
    QCOMPARE(checked, 0);
}

void GuiWiringTest::uiCopyHasNoEscapedPercentOrTypo()
{
    auto *settingsPage = m_window->findChild<SettingsPage *>();
    QVERIFY(settingsPage != nullptr);

    bool sawOpacityHint = false;
    const auto labels = m_window->findChildren<QLabel *>();
    for (const QLabel *label : labels) {
        const QString text = label->text();
        QVERIFY2(!text.contains(QStringLiteral("%%")),
                 qPrintable(QStringLiteral("界面文案出现 %% 转义泄漏：「%1」").arg(text)));
        QVERIFY2(!text.contains(QStringLiteral("后发式")),
                 qPrintable(QStringLiteral("界面文案仍有错别字「后发式」：「%1」").arg(text)));
        if (text.startsWith(QStringLiteral("最低"))) {
            sawOpacityHint = true;
            QVERIFY2(text.contains(QStringLiteral("30%")),
                     qPrintable(QStringLiteral("透明度下限提示文案不对：「%1」").arg(text)));
            QVERIFY2(!text.contains(QStringLiteral("30%%")),
                     qPrintable(QStringLiteral("透明度下限仍然是双百分号：「%1」").arg(text)));
        }
    }
    QVERIFY2(sawOpacityHint, "没有找到「最低 …%」的透明度提示标签");
}

void GuiWiringTest::expandedOverviewBadgeShowsStatus()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *sheet = m_window->findChild<BottomSheet *>();
    QVERIFY(nav != nullptr);
    QVERIFY(sheet != nullptr);

    nav->setCurrentRow(0);
    QApplication::processEvents();
    sheet->setSnap(BottomSheet::Snap::Half, /*animate=*/false);
    QApplication::processEvents();

    auto *badge = sheet->findChild<QWidget *>(QStringLiteral("ipBarRegion"));
    QVERIFY2(badge != nullptr, "找不到展开态地区徽章 #ipBarRegion");
    QVERIFY2(qobject_cast<QLabel *>(badge) == nullptr,
             "#ipBarRegion 仍是 QLabel —— 紫色 — 方块没有替换成自绘徽章");
    QCOMPARE(badge->size(), QSize(56, 56));

    const QImage idle = badge->grab().toImage();
    QVERIFY(!idle.isNull());
    QSet<QRgb> colors;
    for (int y = 0; y < idle.height(); y += 2) {
        for (int x = 0; x < idle.width(); x += 2)
            colors.insert(idle.pixel(x, y));
    }
    QVERIFY2(colors.size() > 6,
             qPrintable(QStringLiteral("徽章只有 %1 种颜色，可能没有画图标/状态点")
                            .arg(colors.size())));

    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Connecting))));
    QApplication::processEvents();
    const QImage pending = badge->grab().toImage();
    const QColor pendingDot = pending.pixelColor(46, 46);
    QVERIFY2(colorNear(pendingDot, QColor(0xFF, 0xB4, 0x54), 90),
             qPrintable(QStringLiteral("连接中徽章状态点不是琥珀色：%1")
                            .arg(pendingDot.name())));

    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Connected))));
    QApplication::processEvents();
    const QColor connectedDot = badge->grab().toImage().pixelColor(46, 46);
    QVERIFY2(colorNear(connectedDot, QColor(0x3D, 0xDC, 0x97), 90),
             qPrintable(QStringLiteral("已连接徽章状态点不是绿色：%1")
                            .arg(connectedDot.name())));

    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Disconnected))));
    QApplication::processEvents();
    const QColor idleDot = badge->grab().toImage().pixelColor(46, 46);
    QVERIFY2(!colorNear(idleDot, QColor(0x3D, 0xDC, 0x97), 30),
             "断开后徽章状态点仍然是绿的");

    sheet->setSnap(BottomSheet::Snap::Half, /*animate=*/false);
    QApplication::processEvents();
}

void GuiWiringTest::bottomSheetBindsLinkExitAndRuntime()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *sheet = m_window->findChild<BottomSheet *>();
    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    auto *tree = m_window->findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY(sheet != nullptr);
    QVERIFY(nav != nullptr);
    QVERIFY(search != nullptr);
    QVERIFY(tree != nullptr);

    nav->setCurrentRow(0);
    QApplication::processEvents();
    sheet->setSnap(BottomSheet::Snap::Half, /*animate=*/false);
    sheet->showMainExpanded();
    QApplication::processEvents();

    search->setText(QStringLiteral("东京"));
    QApplication::processEvents();
    QVERIFY2(selectFirstProfileRow(tree), "东京过滤后找不到可选的节点行");
    QApplication::processEvents();

    auto label = [sheet](const char *name) {
        return sheet->findChild<QLabel *>(QString::fromLatin1(name));
    };
    auto *server = label("cardLinkServer");
    auto *port = label("cardLinkPort");
    auto *flow = label("cardLinkFlow");
    auto *fingerprint = label("cardLinkFingerprint");
    auto *sni = label("cardLinkSni");
    auto *path = label("cardLinkPath");
    auto *host = label("cardLinkHost");
    auto *mux = label("cardLinkMux");
    auto *tls = label("cardLinkTls");
    auto *transport = label("ipBarTransport");
    auto *security = label("ipBarSecurity");
    QVERIFY(server && port && flow && fingerprint && sni && path && host && mux && tls);
    QVERIFY(transport && security);

    QVERIFY2(server->text() == QStringLiteral("tk1.example.com"),
             qPrintable(QStringLiteral("服务器地址应完整显示，实际：%1").arg(server->text())));
    QVERIFY2(server->toolTip().contains(QStringLiteral("tk1.example.com")),
             qPrintable(QStringLiteral("服务器 tooltip 应包含完整地址：%1").arg(server->toolTip())));
    QVERIFY2(qobject_cast<M3::ElidedLabel *>(server) == nullptr,
             "服务器地址仍用 ElidedLabel 截断");
    QCOMPARE(port->text(), QStringLiteral("443"));
    QCOMPARE(flow->text(), QStringLiteral("—"));
    QCOMPARE(fingerprint->text(), QStringLiteral("—"));
    QVERIFY2(sni->text().contains(QStringLiteral("tk1.example.com")),
             qPrintable(QStringLiteral("SNI 未绑定：%1").arg(sni->text())));
    QVERIFY(!path->text().isEmpty());
    QVERIFY(!host->text().isEmpty());
    QCOMPARE(mux->text(), QStringLiteral("关闭"));
    QVERIFY2(tls->text().contains(QStringLiteral("allowInsecure")),
             qPrintable(QStringLiteral("allowInsecure 状态未展示：%1").arg(tls->text())));
    QCOMPARE(transport->text(), QStringLiteral("tcp"));
    QCOMPARE(security->text(), QStringLiteral("TLS"));

    QApplication::clipboard()->clear();
    QTest::mouseClick(server, Qt::LeftButton);
    QApplication::processEvents();
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("tk1.example.com"));
    QCOMPARE(server->text(), QStringLiteral("tk1.example.com"));
    QApplication::clipboard()->clear();
    auto *copyServer = sheet->findChild<QPushButton *>(QStringLiteral("cardCopyServer"));
    QVERIFY(copyServer != nullptr);
    copyServer->click();
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("tk1.example.com"));

    QSignalSpy refreshSpy(sheet, &BottomSheet::exitIpRefreshRequested);
    auto *exitRefresh = sheet->findChild<QPushButton *>(QStringLiteral("cardExitRefresh"));
    QVERIFY(exitRefresh != nullptr);
    exitRefresh->click();
    QCOMPARE(refreshSpy.count(), 1);
    sheet->setExitInfo(QStringLiteral("203.0.113.9"), QStringLiteral("日本 · 东京"),
                       QStringLiteral("GeoIP"));
    QCOMPARE(label("cardExitIp")->text(), QStringLiteral("203.0.113.9"));
    QCOMPARE(label("cardExitLocation")->text(), QStringLiteral("日本 · 东京"));
    QCOMPARE(label("cardExitMethod")->text(), QStringLiteral("定位：GeoIP"));

    QSignalSpy routingSpy(sheet, &BottomSheet::routingModeChangeRequested);
    sheet->setRoutingMode(2);
    QCOMPARE(routingSpy.count(), 0);
    auto *routing = sheet->findChild<M3::SegmentedControl *>(QStringLiteral("sheetRoutingControl"));
    QVERIFY(routing != nullptr);
    QCOMPARE(routing->currentIndex(), 2);
    sheet->setRoutingMode(3);
    QVERIFY2(!routing->isEnabled(), "纯自定义模式下路由分段不应显示为全局直连");
    QVERIFY(routing->toolTip().contains(QStringLiteral("纯自定义")));
    sheet->setRoutingMode(2);
    QVERIFY(routing->isEnabled());
    QCOMPARE(routing->currentIndex(), 2);

    sheet->setInboundInfo(10808, 10801, true);
    QVERIFY(label("cardInboundSocks")->text().contains(QStringLiteral("10808")));
    QVERIFY(label("cardInboundHttp")->text().contains(QStringLiteral("10801")));
    QCOMPARE(label("cardListenScope")->text(), QStringLiteral("局域网 0.0.0.0"));
    sheet->setCoreRuntime(QStringLiteral("/usr/bin/xray"), QStringLiteral("v25.1.1"),
                          4242, QStringLiteral("00:01:23"), true);
    QCOMPARE(label("cardCorePath")->text(), QStringLiteral("Xray v25.1.1"));
    QVERIFY2(label("cardCorePath")->toolTip().contains(QStringLiteral("/usr/bin/xray")),
             "内核完整路径应保留在 tooltip 中");
    QVERIFY2(label("cardCorePath")->toolTip().contains(QStringLiteral("v25.1.1")),
             "内核完整版本应保留在 tooltip 中");
    QVERIFY(label("cardCoreRuntime")->text().contains(QStringLiteral("4242")));
    QVERIFY(label("cardCoreRuntime")->text().contains(QStringLiteral("00:01:23")));
    QVERIFY2(sheet->findChild<QLabel *>(QStringLiteral("cardProxyState")) == nullptr,
             "诊断卡不应再重复系统代理状态（已统一收拢到唯一接管模式控件）");
    sheet->setCoreRuntime(
        QStringLiteral("/usr/bin/xray"),
        QStringLiteral("Xray 26.11.9 (Xray, Penetrates Everything.) cc94037-dirty "
                       "(go1.27.4-X:nodwarf5 linux/amd64)"),
        4242, QStringLiteral("00:01:23"), false);
    QCOMPARE(label("cardCorePath")->text(), QStringLiteral("Xray 26.11.9 · Go 1.27"));
    QVERIFY(label("cardCorePath")->toolTip().contains(QStringLiteral("cc94037-dirty")));
    QVERIFY(label("cardCorePath")->toolTip().contains(QStringLiteral("go1.27.4")));
    QVERIFY2(!label("cardCorePath")->text().contains(QStringLiteral("/usr/bin/xray")),
             "主行不应再塞入长路径");

    sheet->setTerminalProxyCommand(QStringLiteral(
        "export http_proxy=http://127.0.0.1:10801 https_proxy=http://127.0.0.1:10801 "
        "ALL_PROXY=socks5://127.0.0.1:10808"));
    QApplication::clipboard()->clear();
    auto *copyEnv = sheet->findChild<QPushButton *>(QStringLiteral("cardCopyTerminalProxy"));
    QVERIFY(copyEnv != nullptr);
    copyEnv->click();
    QVERIFY(QApplication::clipboard()->text().contains(QStringLiteral("ALL_PROXY=socks5")));
    QVERIFY2(sheet->findChild<QPushButton *>(QStringLiteral("cardViewConfig")) != nullptr,
             "缺少「查看配置」入口");

    sheet->setRoutingMode(0);
    search->clear();
    QApplication::processEvents();
}

void GuiWiringTest::bottomSheetSpeedSamplingAndSummaryState()
{
    auto *sheet = m_window->findChild<BottomSheet *>();
    QVERIFY(sheet != nullptr);
    sheet->setSnap(BottomSheet::Snap::Half, /*animate=*/false);
    sheet->showMainExpanded();
    QApplication::processEvents();

    auto *down = sheet->findChild<QLabel *>(QStringLiteral("cardSpeedDown"));
    auto *up = sheet->findChild<QLabel *>(QStringLiteral("cardSpeedUp"));
    auto *peak = sheet->findChild<QLabel *>(QStringLiteral("cardSpeedPeak"));
    auto *total = sheet->findChild<QLabel *>(QStringLiteral("cardSpeedTotal"));
    auto *spark = sheet->findChild<SpeedSparkline *>(QStringLiteral("cardSpeedSparkline"));
    QVERIFY(down && up && peak && total && spark);
    QVERIFY2(spark->dualSeries(), "大折线图没有开启双色序列");
    QVERIFY2(spark->gridVisible(), "大折线图缺少基准网格");

    sheet->setSpeedMetrics(QStringLiteral("1.24 MB/s"), QStringLiteral("186 KB/s"),
                           QStringLiteral("2.00 MB/s"), QStringLiteral("12.3 MB"));
    QCOMPARE(down->text(), QStringLiteral("1.24 MB/s"));
    QCOMPARE(up->text(), QStringLiteral("186 KB/s"));
    QCOMPARE(peak->text(), QStringLiteral("2.00 MB/s"));
    QCOMPARE(total->text(), QStringLiteral("12.3 MB"));

    sheet->clearSpeedSamples();
    QCOMPARE(spark->sampleCount(), 0);
    sheet->pushSpeedSamples(1024.0 * 1024.0, 256.0 * 1024.0);
    sheet->pushSpeedSamples(2.0 * 1024.0 * 1024.0, 0.0);
    sheet->pushSpeedSamples(512.0 * 1024.0, 64.0 * 1024.0);
    QCOMPARE(spark->sampleCount(), 3);
    QCOMPARE(spark->upSampleCount(), 3);
    QVERIFY(spark->hasData());
    QVERIFY(spark->hasUplinkData());

    const QImage img = spark->grab().toImage();
    int colored = 0;
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            const QColor c = img.pixelColor(x, y);
            if (c.alpha() > 0 && (qAbs(c.red() - c.green()) > 24
                                  || qAbs(c.green() - c.blue()) > 24)) {
                ++colored;
            }
        }
    }
    QVERIFY2(colored > 0, "有真实样本时折线图没有画出彩色曲线");

    sheet->clearSpeedSamples();
    QCOMPARE(spark->sampleCount(), 0);
    QCOMPARE(spark->upSampleCount(), 0);

    sheet->setSummaryExitInfo(QStringLiteral("198.51.100.7"), QStringLiteral("全局代理"), true);
    auto *status = sheet->findChild<QLabel *>(QStringLiteral("summaryStatus"));
    auto *ip = sheet->findChild<QLabel *>(QStringLiteral("connectionIp"));
    auto *routing = sheet->findChild<QLabel *>(QStringLiteral("summaryRouting"));
    QVERIFY(status && ip && routing);
    QCOMPARE(status->text(), QStringLiteral("已连接"));
    QCOMPARE(status->property("connected").toBool(), true);
    QCOMPARE(ip->text(), QStringLiteral("198.51.100.7"));
    QCOMPARE(routing->text(), QStringLiteral("全局代理"));

    sheet->setSummaryExitInfo(QStringLiteral("127.0.0.1:10808"), QStringLiteral("规则分流"),
                              false);
    QCOMPARE(status->text(), QStringLiteral("未连接"));
    QCOMPARE(status->property("connected").toBool(), false);
    QCOMPARE(routing->text(), QStringLiteral("规则分流"));

    sheet->setSpeedMetrics(QStringLiteral("—"), QStringLiteral("—"), QStringLiteral("—"),
                           QStringLiteral("—"));
}

void GuiWiringTest::profileQuickActionsAndBatchBar()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *tree = m_window->findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    QVERIFY(nav != nullptr);
    QVERIFY(tree != nullptr);
    QVERIFY(search != nullptr);

    nav->setCurrentRow(1);
    search->clear();
    QApplication::processEvents();

    QTreeWidgetItem *group = nullptr;
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        if (tree->topLevelItem(i)->childCount() >= 2) {
            group = tree->topLevelItem(i);
            break;
        }
    }
    QVERIFY2(group != nullptr, "夹具里找不到含至少 2 个节点的订阅分组");
    QTreeWidgetItem *first = group->child(0);
    QTreeWidgetItem *second = group->child(1);

    tree->scrollToItem(first);
    QApplication::processEvents();
    const QRect cell = tree->visualRect(tree->indexFromItem(first, 1));
    QVERIFY2(cell.isValid() && cell.width() > 0, "节点行第 1 列没有有效几何");
    const int total = 5 * 26 + 4 * 4;
    const int left = cell.right() - 10 - total + 1;
    const QPoint copyPoint(left + 2 * (26 + 4) + 13, cell.center().y());
    QApplication::clipboard()->clear();
    QTest::mouseMove(tree->viewport(), cell.center());
    QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, copyPoint);
    QApplication::processEvents();
    QVERIFY2(!QApplication::clipboard()->text().isEmpty(),
             "点击行内「复制」后剪贴板仍为空");
    QVERIFY2(QApplication::clipboard()->text().contains(QStringLiteral(":443")),
             qPrintable(QStringLiteral("剪贴板内容不是节点地址：%1")
                            .arg(QApplication::clipboard()->text())));

    tree->setCurrentItem(first);
    second->setSelected(true);
    QApplication::processEvents();
    auto *batchBar = m_window->findChild<QWidget *>(QStringLiteral("profileBatchBar"));
    auto *batchCount = m_window->findChild<QLabel *>(QStringLiteral("profileBatchCount"));
    QVERIFY(batchBar != nullptr);
    QVERIFY(batchCount != nullptr);
    QVERIFY2(batchBar->isVisible(), "选中 2 行后批量工具栏没有出现");
    QVERIFY2(batchCount->text().contains(QStringLiteral("2")),
             qPrintable(QStringLiteral("批量计数不对：%1").arg(batchCount->text())));

    tree->clearSelection();
    QApplication::processEvents();
    {
        tree->scrollToItem(first);
        QApplication::processEvents();
        const QRect cell = tree->visualRect(tree->indexFromItem(first, 0));
        QVERIFY(cell.isValid());
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                          QPoint(cell.left() + 25, cell.center().y()));
        QApplication::processEvents();
        QVERIFY2(first->isSelected(), "点击行首复选框没有选中该节点");
    }
    tree->clearSelection();
    QApplication::processEvents();
    QVERIFY2(!batchBar->isVisible(), "取消选择后批量工具栏仍然可见");

    nav->setCurrentRow(0);
    QApplication::processEvents();
}

void GuiWiringTest::m3ExpressiveLibraryAndQuotaCard()
{
    M3::Switch toggle;
    QCOMPARE(toggle.isChecked(), false);
    toggle.click();
    QCOMPARE(toggle.isChecked(), true);
    QVERIFY(toggle.thumbProgress() >= 0.0 && toggle.thumbProgress() <= 1.0);

    M3::Chip chip(QStringLiteral("规则"));
    chip.setActive(true);
    QVERIFY(chip.isActive());
    QVERIFY(chip.sizeHint().height() == 32);

    M3::Dropdown dropdown;
    dropdown.addItem(QStringLiteral("规则分流"));
    dropdown.addItem(QStringLiteral("全局代理"));
    QSignalSpy indexSpy(&dropdown, &M3::Dropdown::currentIndexChanged);
    dropdown.setCurrentIndex(1);
    QCOMPARE(dropdown.currentIndex(), 1);
    QCOMPARE(dropdown.currentText(), QStringLiteral("全局代理"));
    QVERIFY(indexSpy.count() >= 1);

    M3::LinearProgress progress;
    progress.setValue(1.8);
    QCOMPARE(progress.value(), 1.0);
    progress.setValue(-0.2);
    QCOMPARE(progress.value(), 0.0);
    progress.setValue(0.42);
    QVERIFY(qAbs(progress.value() - 0.42) < 0.001);
    progress.setIndeterminate(true);
    QVERIFY(progress.isIndeterminate());

    M3::Badge badge(QStringLiteral("38 ms"), M3::Badge::Tone::Success);
    QVERIFY(badge.sizeHint().height() == 20);

    M3::Dialog dialog(m_window);
    dialog.setTitle(QStringLiteral("测试弹窗"));
    dialog.setMessage(QStringLiteral("M3 圆角弹窗 / 输入框 / 操作栏"));
    dialog.setInputEnabled(false, QStringLiteral("hello"));
    dialog.show();
    QApplication::processEvents();
    QVERIFY(dialog.isModal());
    QVERIFY2(dialog.width() >= 420, "M3 Dialog 宽度过小");
    dialog.close();
    QApplication::processEvents();

    auto *snack = m_window->findChild<M3::Snackbar *>();
    QVERIFY2(snack != nullptr, "MainWindow 里没有 M3::Snackbar（QStatusBar 尚未替换）");
    snack->showMessage(QStringLiteral("测试 Snackbar"), 60000);
    QApplication::processEvents();
    QVERIFY2(snack->isVisible(), "Snackbar 没有显示");
    m_window->resize(1000, 700);
    QApplication::processEvents();
    QVERIFY2(snack->geometry().bottom() < 700, "Snackbar 没有跟随窗口重新定位");
    snack->clearQueue();
    m_window->resize(1280, 800);
    QApplication::processEvents();

    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    QVERIFY(nav != nullptr);
    nav->setCurrentRow(1);
    QApplication::processEvents();
    auto *quotaCard = m_window->findChild<QWidget *>(QStringLiteral("quotaCard"));
    auto *quotaProgress = m_window->findChild<M3::LinearProgress *>(
        QStringLiteral("quotaProgress"));
    QVERIFY2(quotaCard != nullptr, "节点页缺少订阅配额卡 #quotaCard");
    QVERIFY2(quotaProgress != nullptr, "配额卡缺少 M3::LinearProgress");
    QVERIFY2(quotaCard->isVisible(), "夹具含 userInfo 但配额卡没有显示");
    QVERIFY(quotaProgress->value() > 0.1 && quotaProgress->value() < 0.4);

    nav->setCurrentRow(0);
    QApplication::processEvents();
}

void GuiWiringTest::p0p2SettingsAndNodeEditor()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *stack = m_window->findChild<QStackedWidget *>(QStringLiteral("pageStack"));
    QVERIFY(nav != nullptr);
    QVERIFY(stack != nullptr);

    nav->setCurrentRow(4);
    QApplication::processEvents();
    auto *settings = stack->widget(4)->findChild<SettingsPage *>();
    QVERIFY(settings != nullptr);

    const QStringList switchNames = {
        QStringLiteral("allowLanSwitch"),      QStringLiteral("muxSwitch"),
        QStringLiteral("allowInsecureSwitch"), QStringLiteral("dnsEnabledSwitch"),
        QStringLiteral("systemProxyNowSwitch"), QStringLiteral("closeToTraySwitch"),
        QStringLiteral("autoConnectLastSwitch"), QStringLiteral("autostartSwitch"),
        QStringLiteral("startMinimizedSwitch"), QStringLiteral("exitIpLookupSwitch"),
    };
    for (const QString &name : switchNames) {
        QVERIFY2(settings->findChild<M3::Switch *>(name) != nullptr,
                 qPrintable(QStringLiteral("设置页缺少开关 %1").arg(name)));
    }
    QVERIFY(settings->findChild<M3::Dropdown *>(QStringLiteral("routingModeDropdown")));
    QVERIFY(settings->findChild<M3::Dropdown *>(QStringLiteral("systemProxyModeDropdown")));
    QVERIFY(settings->findChild<M3::NumberField *>(QStringLiteral("realDelayConcurrencyField")));
    QVERIFY(settings->findChild<M3::Dropdown *>(QStringLiteral("subscriptionFetchDropdown")));
    QVERIFY(settings->findChild<QLineEdit *>(QStringLiteral("systemProxyBypassEdit")));
    QVERIFY(settings->findChild<QLineEdit *>(QStringLiteral("dnsRemoteEdit")));
    QVERIFY(settings->findChild<QLineEdit *>(QStringLiteral("realDelayUrlEdit")));

    auto *allowLan = settings->findChild<M3::Switch *>(QStringLiteral("allowLanSwitch"));
    const bool previousLan = Settings::instance().allowLan();
    allowLan->setChecked(!previousLan);
    QApplication::processEvents();
    QCOMPARE(Settings::instance().allowLan(), !previousLan);
    allowLan->setChecked(previousLan);
    Settings::instance().save();
    QApplication::processEvents();

    nav->setCurrentRow(1);
    QApplication::processEvents();
    QVERIFY(m_window->findChild<M3::Dropdown *>(QStringLiteral("profileSortDropdown")));
    QVERIFY(m_window->findChild<QPushButton *>(QStringLiteral("realLatencyButton")));
    QVERIFY(m_window->findChild<QPushButton *>(QStringLiteral("updateAllSubscriptionsButton")));
    QVERIFY(m_window->findChild<QPushButton *>(QStringLiteral("clearTimeoutButton")));
    QVERIFY(m_window->findChild<QLabel *>(QStringLiteral("sessionDuration")));
    QVERIFY(m_window->findChild<QLabel *>(QStringLiteral("sessionTraffic")));

    Profile profile;
    profile.name = QStringLiteral("REALITY 测试节点");
    profile.protocol = Protocol::Vless;
    profile.server = QStringLiteral("example.com");
    profile.port = 443;
    profile.credentialId = QStringLiteral("11111111-2222-3333-4444-555555555555");
    profile.transport = Transport::Tcp;
    profile.security = Security::Reality;
    profile.publicKey = QStringLiteral("PUBKEY");
    profile.shortId = QStringLiteral("abcd");
    profile.sni = QStringLiteral("www.example.com");
    profile.fingerprint = QStringLiteral("chrome");

    NodeEditorDialog dialog;
    dialog.setProfile(profile);
    dialog.show();
    QApplication::processEvents();

    auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("nodeNameField"));
    auto *pbk = dialog.findChild<QLineEdit *>(QStringLiteral("nodePbkField"));
    auto *protocol = dialog.findChild<M3::Dropdown *>(QStringLiteral("nodeProtocolDropdown"));
    auto *user = dialog.findChild<QLineEdit *>(QStringLiteral("nodeUserField"));
    QVERIFY(name && pbk && protocol && user);
    QCOMPARE(name->text(), profile.name);
    QCOMPARE(pbk->text(), profile.publicKey);
    QCOMPARE(protocol->currentIndex(), 1);   // VLESS
    QVERIFY(pbk->isVisibleTo(&dialog));

    auto *editorScroll = dialog.findChild<QScrollArea *>(QStringLiteral("nodeEditorScroll"));
    QVERIFY(editorScroll != nullptr);
    QCOMPARE(editorScroll->horizontalScrollBar()->maximum(), 0);
    QVERIFY2(dialog.width() >= 660, "节点编辑器宽度不足，字段会被截断");

    protocol->setCurrentIndex(5);
    QApplication::processEvents();
    QVERIFY(user->isVisibleTo(&dialog));
    QVERIFY(!pbk->isVisibleTo(&dialog));
    dialog.close();

    {
        QTemporaryDir rulesDir;
        QVERIFY(rulesDir.isValid());
        RoutingRuleStore store(rulesDir.path() + QStringLiteral("/rules.json"));
        QVERIFY(store.load());
        RoutingRulesDialog rules(&store);
        rules.show();
        QApplication::processEvents();
        auto *value = rules.findChild<QLineEdit *>(QStringLiteral("routingRuleValue"));
        auto *add = rules.findChild<QPushButton *>(QStringLiteral("routingRuleAdd"));
        QVERIFY(value && add);
        value->setText(QStringLiteral("example.com"));
        add->click();
        QApplication::processEvents();
        QCOMPARE(store.rules().size(), 1);
        QCOMPARE(store.rules().first().value, QStringLiteral("example.com"));
        QVERIFY(rules.findChild<QWidget *>(QStringLiteral("routingRuleRow")) != nullptr);
        rules.close();
    }

    nav->setCurrentRow(0);
    QApplication::processEvents();
}

void GuiWiringTest::routingPageAndSubscriptionDialog()
{
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *stack = m_window->findChild<QStackedWidget *>(QStringLiteral("pageStack"));
    QVERIFY(nav != nullptr);
    QVERIFY(stack != nullptr);

    nav->setCurrentRow(2);
    QApplication::processEvents();
    QWidget *page = stack->widget(2);
    QVERIFY(page != nullptr);
    QVERIFY2(page->findChild<QWidget *>(QStringLiteral("routingRuleList")) != nullptr,
             "规则页缺少 #routingRuleList");
    QVERIFY(page->findChild<QWidget *>(QStringLiteral("routingApplyButton")) != nullptr);
    QVERIFY(page->findChild<M3::SegmentedControl *>(QStringLiteral("routingModeControl")) != nullptr);
    QVERIFY(page->findChild<QWidget *>(QStringLiteral("routingGeoUpdate")) != nullptr);
    QVERIFY(page->findChild<M3::Dropdown *>(QStringLiteral("routingGeoMirror")) != nullptr);
    QVERIFY(page->findChild<M3::Switch *>(QStringLiteral("routingAdBlockSwitch")) != nullptr);
    QVERIFY(page->findChild<M3::Dropdown *>(QStringLiteral("routingDnsStrategy")) != nullptr);

    auto *kind = page->findChild<M3::Dropdown *>(QStringLiteral("routingRuleKind"));
    auto *value = page->findChild<QLineEdit *>(QStringLiteral("routingRuleValue"));
    auto *target = page->findChild<M3::Dropdown *>(QStringLiteral("routingRuleTarget"));
    auto *add = page->findChild<QPushButton *>(QStringLiteral("routingRuleAdd"));
    QVERIFY(kind && value && target && add);
    const int before = RoutingRuleStore::shared().rules().size();
    kind->setCurrentIndex(4);   // GeoSite
    value->setText(QStringLiteral("category-ads-all"));
    target->setCurrentIndex(2);
    add->click();
    QApplication::processEvents();
    QCOMPARE(RoutingRuleStore::shared().rules().size(), before + 1);
    QCOMPARE(RoutingRuleStore::shared().rules().last().kind, RoutingRuleKind::GeoSite);
    QVERIFY(page->findChild<QWidget *>(QStringLiteral("routingRuleRow")) != nullptr);

    {
        auto *modeControl = page->findChild<M3::SegmentedControl *>(
            QStringLiteral("routingModeControl"));
        auto *apply = page->findChild<QPushButton *>(QStringLiteral("routingApplyButton"));
        QVERIFY(modeControl && apply);
        const int previous = Settings::instance().routingMode();
        modeControl->setCurrentIndex(2);
        apply->click();
        QApplication::processEvents();
        QCOMPARE(Settings::instance().routingMode(), 2);
        Settings::instance().setRoutingMode(previous);
        Settings::instance().save();
    }

    RoutingRuleStore::shared().remove(RoutingRuleStore::shared().rules().last().id);

    nav->setCurrentRow(3);
    QApplication::processEvents();
    QWidget *logPage = stack->widget(3);
    QVERIFY(logPage->findChild<QWidget *>(QStringLiteral("logConfigButton")) != nullptr);
    QVERIFY(logPage->findChild<QWidget *>(QStringLiteral("logExportButton")) != nullptr);
    QVERIFY(logPage->findChild<M3::Dropdown *>(QStringLiteral("logMaxLinesDropdown")) != nullptr);

    nav->setCurrentRow(1);
    QApplication::processEvents();
    auto *manage = m_window->findChild<QPushButton *>(QStringLiteral("manageSubscriptionsButton"));
    QVERIFY(manage != nullptr);
    manage->click();
    QApplication::processEvents();
    auto *opened = m_window->findChild<SubscriptionDialog *>();
    QVERIFY2(opened != nullptr, "点「订阅管理」没有打开 SubscriptionDialog");
    opened->close();
    QApplication::processEvents();

    auto *store = m_window->findChild<ProfileStore *>();
    QVERIFY(store != nullptr);
    const int beforeSubs = store->subscriptions().size();
    SubscriptionDialog dialog(store, m_window);
    dialog.show();
    QApplication::processEvents();
    auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("subscriptionNameField"));
    auto *url = dialog.findChild<QLineEdit *>(QStringLiteral("subscriptionUrlField"));
    auto *ua = dialog.findChild<QLineEdit *>(QStringLiteral("subscriptionUserAgentField"));
    auto *submit = dialog.findChild<QPushButton *>(QStringLiteral("subscriptionSubmit"));
    QVERIFY(name && url && ua && submit);
    name->setText(QStringLiteral("测试订阅"));
    url->setText(QStringLiteral("https://test.example.com/sub"));
    ua->setText(QStringLiteral("Xraya-Test/1.0"));
    QSignalSpy fetchSpy(&dialog, &SubscriptionDialog::fetchRequested);
    submit->click();
    QApplication::processEvents();
    QCOMPARE(store->subscriptions().size(), beforeSubs + 1);
    QCOMPARE(fetchSpy.count(), 1);

    auto *editButton = [&]() -> QPushButton * {
        for (QWidget *row : dialog.findChildren<QWidget *>(QStringLiteral("subscriptionRow"))) {
            const QList<QLabel *> labels =
                row->findChildren<QLabel *>(QStringLiteral("settingsLabel"));
            if (!labels.isEmpty() && labels.first()->text() == QStringLiteral("测试订阅"))
                return row->findChild<QPushButton *>(QStringLiteral("subscriptionRowEdit"));
        }
        return nullptr;
    }();
    QVERIFY2(editButton != nullptr, "订阅行缺少编辑按钮 #subscriptionRowEdit");
    editButton->click();
    QApplication::processEvents();
    QCOMPARE(name->text(), QStringLiteral("测试订阅"));
    name->setText(QStringLiteral("测试订阅-改"));
    submit->click();
    QApplication::processEvents();
    bool renamed = false;
    for (const Subscription &sub : store->subscriptions()) {
        if (sub.name == QStringLiteral("测试订阅-改"))
            renamed = true;
    }
    QVERIFY2(renamed, "编辑订阅后没有写回新名称");
    QCOMPARE(store->subscriptions().size(), beforeSubs + 1);

    for (const Subscription &sub : store->subscriptions()) {
        if (sub.name == QStringLiteral("测试订阅-改")) {
            store->removeSubscription(sub.id);
            break;
        }
    }
    store->save();
    dialog.close();

    nav->setCurrentRow(0);
    QApplication::processEvents();
}

void GuiWiringTest::captureMapAccentScreenshotsWhenRequested()
{
    const QString shotDir = qEnvironmentVariable("XRAYA_SHOT_DIR");
    if (shotDir.isEmpty())
        QSKIP("XRAYA_SHOT_DIR is not set; skipping map accent screenshot probe");
    QDir dir(shotDir);
    QVERIFY2(dir.exists() || dir.mkpath(QStringLiteral(".")),
             qPrintable(QStringLiteral("Failed to create screenshot directory: %1").arg(shotDir)));
    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *map = m_window->findChild<MapView *>();
    QVERIFY(nav != nullptr);
    QVERIFY(map != nullptr);
    if (auto *snackbar = m_window->findChild<M3::Snackbar *>())
        snackbar->clearQueue();

    const int previousTheme = m_window->themeMode();
    const QString previousAccent = m_window->accentColor();
    const int previousOpacity = m_window->mapOpacity();
    const auto restore = qScopeGuard([&] {
        nav->setCurrentRow(0);
        map->clearRoute();
        map->setMarkerActive(false);
        map->setShowHopRoute(false);
        m_window->setMapOpacity(previousOpacity);
        m_window->setThemeMode(previousTheme);
        m_window->setAccentColor(previousAccent);
        QApplication::processEvents();
    });

    m_window->resize(1280, 800);
    m_window->show();
    QApplication::processEvents();
    nav->setCurrentRow(0);
    m_window->setMapOpacity(100);
    for (int mode : {0, 1}) {
        m_window->setThemeMode(mode);
        for (const QString &accent : {QStringLiteral("#4C8DF6"), QStringLiteral("#C4316B"),
                                      QStringLiteral("#1E9E63"), QStringLiteral("#B26A00")}) {
            m_window->setAccentColor(accent);
            map->clearRoute();
            map->setMarkerActive(false);
            map->setShowHopRoute(false);
            map->setContentOpacity(1.0);
            map->setMarker(QPointF(139.7, 35.7), QStringLiteral("Tokyo"));
            map->setMarkerActive(true);
            map->setRouteEndpoints(QPointF(116.4, 39.9), QStringLiteral("Local"),
                                   QPointF(139.7, 35.7), QStringLiteral("Tokyo"));
            QApplication::processEvents();
            QTest::qWait(Motion::enabled() ? 600 : 40);
            const QString path = dir.filePath(
                QStringLiteral("map-%1-%2.png")
                    .arg(mode == 1 ? QStringLiteral("light") : QStringLiteral("dark"),
                         accent.mid(1).toLower()));
            QVERIFY2(m_window->grab().save(path),
                     qPrintable(QStringLiteral("Failed to save screenshot: %1").arg(path)));
        }
    }
}

void GuiWiringTest::captureScreenshotsWhenRequested()
{
    const QString shotDir = qEnvironmentVariable("XRAYA_SHOT_DIR");
    if (shotDir.isEmpty())
        QSKIP("未设置 XRAYA_SHOT_DIR，跳过截图探针");

    QDir dir(shotDir);
    QVERIFY2(dir.exists() || dir.mkpath(QStringLiteral(".")),
             qPrintable(QStringLiteral("无法创建截图目录 %1").arg(shotDir)));

    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *sheet = m_window->findChild<BottomSheet *>();
    auto *map = m_window->findChild<MapView *>();
    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    auto *tree = m_window->findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY(nav != nullptr);
    QVERIFY(sheet != nullptr);
    QVERIFY(map != nullptr);
    QVERIFY(search != nullptr);
    QVERIFY(tree != nullptr);
    if (auto *snackbar = m_window->findChild<M3::Snackbar *>())
        snackbar->clearQueue();
    m_window->resize(1280, 800);
    m_window->show();
    QApplication::processEvents();

    auto shoot = [&](const QString &name, const QString &suffix) {
        const QString path = dir.filePath(QStringLiteral("%1-%2.png").arg(name, suffix));
        QVERIFY2(m_window->grab().save(path),
                 qPrintable(QStringLiteral("截图保存失败：%1").arg(path)));
    };

    auto shootOtherSizes = [&](const QString &name, const QString &suffix) {
        for (const auto &entry : {qMakePair(QSize(900, 640), QStringLiteral("compact")),
                                  qMakePair(QSize(1600, 1000), QStringLiteral("large"))}) {
            m_window->resize(entry.first);
            QApplication::processEvents();
            if (name == QStringLiteral("settings")) {
                auto *scroll = m_window->findChild<QScrollArea *>(QStringLiteral("settingsScroll"));
                QVERIFY(scroll && scroll->widget());
                QVERIFY2(scroll->widget()->width() <= scroll->viewport()->width(),
                         "Settings content overflows the viewport on the first frame after resize");
            }
            shoot(name + QLatin1Char('-') + entry.second, suffix);
        }
        m_window->resize(1280, 800);
        QApplication::processEvents();
    };

    for (int mode = 0; mode <= 1; ++mode) {
        m_window->setThemeMode(mode);
        QApplication::processEvents();
        const QString suffix = mode == 0 ? QStringLiteral("dark") : QStringLiteral("light");

        nav->setCurrentRow(0);
        QApplication::processEvents();
        QMetaObject::invokeMethod(
            m_window, "onConnectionStateChanged", Qt::DirectConnection,
            Q_ARG(int, static_cast<int>(ConnectionController::State::Disconnected)));
        sheet->setContentIndex(0);
        sheet->setSnap(BottomSheet::Snap::Collapsed, /*animate=*/false);
        map->centerOn(0.0, 0.0, 1.0);
        QTest::qWait(280);
        shoot(QStringLiteral("main"), suffix);
        shootOtherSizes(QStringLiteral("main"), suffix);

        search->setText(QStringLiteral("东京"));
        QApplication::processEvents();
        QVERIFY(selectFirstProfileRow(tree));
        search->clear();
        QApplication::processEvents();
        QMetaObject::invokeMethod(
            m_window, "onConnectionStateChanged", Qt::DirectConnection,
            Q_ARG(int, static_cast<int>(ConnectionController::State::Connected)));
        map->setRouteEndpoints(QPointF(116.4, 39.9), QStringLiteral("本机"),
                               QPointF(139.7, 35.7), QStringLiteral("东京"));
        QTest::qWait(500);
        shoot(QStringLiteral("main-connected"), suffix);

        sheet->setContentIndex(0);
        sheet->setSnap(BottomSheet::Snap::Expanded, /*animate=*/false);
        QTest::qWait(220);
        shoot(QStringLiteral("main-expanded"), suffix);
        if (auto *scroll =
                sheet->findChild<QScrollArea *>(QStringLiteral("inspectorScroll"))) {
            auto *bar = scroll->verticalScrollBar();
            bar->setValue(bar->maximum());
            QApplication::processEvents();
            shoot(QStringLiteral("main-expanded-bottom"), suffix);
            bar->setValue(0);
            QApplication::processEvents();
        }

        sheet->showIpDetail();
        QTest::qWait(220);
        shoot(QStringLiteral("main-ip-detail"), suffix);
        sheet->showMainExpanded();
        sheet->setContentIndex(0);
        QApplication::processEvents();

        m_window->resize(900, 640);
        QApplication::processEvents();
        sheet->setSnap(BottomSheet::Snap::Collapsed, /*animate=*/false);
        QTest::qWait(100);
        shoot(QStringLiteral("main-compact"), suffix);
        sheet->setSnap(BottomSheet::Snap::Half, /*animate=*/false);
        QTest::qWait(100);
        shoot(QStringLiteral("main-compact-expanded"), suffix);
        sheet->setSnap(BottomSheet::Snap::Collapsed, /*animate=*/false);
        m_window->resize(1280, 800);
        QApplication::processEvents();

        sheet->setSnap(BottomSheet::Snap::Collapsed, /*animate=*/false);
        QApplication::processEvents();
        QMetaObject::invokeMethod(
            m_window, "onConnectionStateChanged", Qt::DirectConnection,
            Q_ARG(int, static_cast<int>(ConnectionController::State::Connected)));
        QApplication::processEvents();

        QMetaObject::invokeMethod(sheet, "summaryNodeClicked", Qt::DirectConnection);
        QApplication::processEvents();
        QTest::qWait(260);
        shoot(QStringLiteral("quick-switch"), suffix);
        sheet->setContentIndex(0);
        sheet->setSnap(BottomSheet::Snap::Collapsed, /*animate=*/false);
        QApplication::processEvents();

        QMetaObject::invokeMethod(
            m_window, "onConnectionStateChanged", Qt::DirectConnection,
            Q_ARG(int, static_cast<int>(ConnectionController::State::Disconnected)));
        QApplication::processEvents();

        nav->setCurrentRow(1);
        QApplication::processEvents();
        QTest::qWait(220);
        shoot(QStringLiteral("nodes"), suffix);
        shootOtherSizes(QStringLiteral("nodes"), suffix);

        if (auto *more = m_window->findChild<M3::PillButton *>(
                QStringLiteral("profileMoreButton"))) {
            QTest::mouseClick(more, Qt::LeftButton, Qt::NoModifier, more->rect().center());
            QApplication::processEvents();
            if (auto *popup =
                    m_window->findChild<QWidget *>(QStringLiteral("profileMorePopup"))) {
                if (popup->isVisible()) {
                    QVERIFY(popup->grab().save(
                        dir.filePath(QStringLiteral("nodes-more-%1.png").arg(suffix))));
                    popup->hide();
                }
            }
            QApplication::processEvents();
        }

        if (auto *dd = m_window->findChild<M3::Dropdown *>(
                QStringLiteral("profileSortDropdown"))) {
            QTest::mouseClick(dd, Qt::LeftButton, Qt::NoModifier, dd->rect().center());
            QApplication::processEvents();
            if (auto *popup = dd->findChild<QWidget *>(
                    QStringLiteral("m3DropdownPopup"))) {
                if (popup->isVisible()) {
                    QVERIFY(popup->grab().save(
                        dir.filePath(QStringLiteral("dropdown-%1.png").arg(suffix))));
                    popup->hide();
                }
            }
            QApplication::processEvents();
        }

        nav->setCurrentRow(2);
        QApplication::processEvents();
        QTest::qWait(220);
        shoot(QStringLiteral("routing"), suffix);
        shootOtherSizes(QStringLiteral("routing"), suffix);

        nav->setCurrentRow(3);
        QApplication::processEvents();
        QTest::qWait(220);
        shoot(QStringLiteral("log"), suffix);
        shootOtherSizes(QStringLiteral("log"), suffix);

        nav->setCurrentRow(4);
        QApplication::processEvents();
        QTest::qWait(220);
        if (auto *scroll =
                m_window->findChild<QScrollArea *>(QStringLiteral("settingsScroll"))) {
            auto *bar = scroll->verticalScrollBar();
            bar->setValue(0);
            QApplication::processEvents();
            shoot(QStringLiteral("settings"), suffix);
            shootOtherSizes(QStringLiteral("settings"), suffix);
            bar->setValue(bar->maximum() / 2);
            QApplication::processEvents();
            shoot(QStringLiteral("settings-mid"), suffix);
            bar->setValue(bar->maximum());
            QApplication::processEvents();
            shoot(QStringLiteral("settings-bottom"), suffix);
            bar->setValue(0);
        }

        {
            SubscriptionDialog subscriptions(m_window->findChild<ProfileStore *>(), m_window);
            subscriptions.show();
            QApplication::processEvents();
            QVERIFY(subscriptions.grab().save(
                dir.filePath(QStringLiteral("subscriptions-%1.png").arg(suffix))));
            subscriptions.close();
        }

        {
            M3::Dialog dialog(m_window);
            dialog.setTitle(QStringLiteral("重命名节点"));
            dialog.setMessage(QStringLiteral("输入新的节点名称；保存后旧分享链接会失效。"));
            dialog.setInputEnabled(false, QStringLiteral("香港 01"));
            dialog.setButtons(QStringLiteral("保存"), QStringLiteral("取消"));
            dialog.show();
            QApplication::processEvents();
            QVERIFY(dialog.grab().save(
                dir.filePath(QStringLiteral("dialog-%1.png").arg(suffix))));
            dialog.close();
        }

        {
            Profile profile;
            profile.name = QStringLiteral("REALITY 测试节点");
            profile.protocol = Protocol::Vless;
            profile.server = QStringLiteral("example.com");
            profile.port = 443;
            profile.credentialId = QStringLiteral("11111111-2222-3333-4444-555555555555");
            profile.transport = Transport::Grpc;
            profile.security = Security::Reality;
            profile.publicKey = QStringLiteral("PUBKEY");
            profile.shortId = QStringLiteral("abcd");
            profile.sni = QStringLiteral("www.example.com");
            profile.fingerprint = QStringLiteral("chrome");
            NodeEditorDialog editor(m_window);
            editor.setProfile(profile);
            editor.show();
            QApplication::processEvents();
            QVERIFY(editor.grab().save(
                dir.filePath(QStringLiteral("node-editor-%1.png").arg(suffix))));
            editor.close();
        }

        {
            QTemporaryDir rulesDir;
            QVERIFY(rulesDir.isValid());
            RoutingRuleStore store(rulesDir.path() + QStringLiteral("/rules.json"));
            store.load();
            RoutingRule rule;
            rule.value = QStringLiteral("example.com");
            rule.target = RoutingRuleTarget::Block;
            store.add(rule);
            RoutingRule rule2;
            rule2.kind = RoutingRuleKind::IpCidr;
            rule2.value = QStringLiteral("10.0.0.0/8");
            rule2.target = RoutingRuleTarget::Direct;
            store.add(rule2);
            RoutingRulesDialog rules(&store, m_window);
            rules.show();
            QApplication::processEvents();
            QVERIFY(rules.grab().save(
                dir.filePath(QStringLiteral("routing-rules-%1.png").arg(suffix))));
            rules.close();
        }
    }

    m_window->setThemeMode(0);
    nav->setCurrentRow(0);
    QApplication::processEvents();
}

// ---------------------------------------------------------------------------
// Sidebar item-switch motion: only the accent pill (secondaryContainer rounded
// highlight) moves; all item icons and labels stay fixed in their slots.
// This case is independent of MainWindow and makes pixel assertions against
// M3::Sidebar. A subclass forces animationsEnabled() to true so intermediate
// frames can be asserted in offscreen mode as well.
// ---------------------------------------------------------------------------
namespace {

// Test-only sidebar that forces animations on and exposes pill animation state.
class PillProbeSidebar : public M3::Sidebar
{
public:
    using M3::Sidebar::Sidebar;

    void forceAnimations(bool on) { m_forced = on; }
    QRect pill(int index) const { return pillRectForItem(index); }
    QRect activePill() const { return activePillRect(); }
    qreal indicatorTop() const { return indicatorTopForTest(); }

protected:
    bool animationsEnabled() const override { return m_forced; }

private:
    bool m_forced = true;
};

// Restore the theme even when an assertion returns early (including QSKIP), so
// later tests are not polluted.
struct SidebarThemeRestorer
{
    explicit SidebarThemeRestorer(Theme::Mode mode) : previous(mode) {}
    ~SidebarThemeRestorer() { Theme::apply(*qApp, previous); }
    Theme::Mode previous;
};

// Glyph/icon ink bounds: the core pixels from tintedPixmap and drawText use the
// exact foreground color. Matching with a +/-2 tolerance yields a stable shape
// independent of the background or pill color. A passing pill changes only the
// background, not the set of pixels covered by glyphs, so these bounds directly
// detect whether an icon or label moved.
QRect inkBounds(const QImage &img, const QRect &region, const QColor &color, int tolerance = 2)
{
    QRect bounds;
    const QRect r = region.intersected(img.rect());
    for (int y = r.top(); y <= r.bottom(); ++y) {
        for (int x = r.left(); x <= r.right(); ++x) {
            const QColor c = img.pixelColor(x, y);
            if (std::abs(c.red() - color.red()) <= tolerance
                && std::abs(c.green() - color.green()) <= tolerance
                && std::abs(c.blue() - color.blue()) <= tolerance) {
                bounds = bounds.isNull() ? QRect(x, y, 1, 1)
                                         : bounds.united(QRect(x, y, 1, 1));
            }
        }
    }
    return bounds;
}

// Compare the solid foreground of icons, or labels on identical backgrounds.
QByteArray inkMask(const QImage &img, const QRect &region, const QColor &color,
                   int tolerance = 2)
{
    const QRect r = region.intersected(img.rect());
    QByteArray mask(r.width() * r.height(), Qt::Uninitialized);
    int i = 0;
    for (int y = r.top(); y <= r.bottom(); ++y) {
        for (int x = r.left(); x <= r.right(); ++x) {
            const QColor c = img.pixelColor(x, y);
            mask[i++] = (std::abs(c.red() - color.red()) <= tolerance
                         && std::abs(c.green() - color.green()) <= tolerance
                         && std::abs(c.blue() - color.blue()) <= tolerance)
                            ? 1 : 0;
        }
    }
    return mask;
}

// Text antialiasing blends edge pixels with the moving background. Repaint
// each static label independently on the same background and require every
// pixel to match. A one-pixel translation must fail the comparison.
bool matchesStaticSidebarLabel(const M3::Sidebar &side, const QImage &frame,
                               const QRect &pill, int index)
{
    const auto &palette = Theme::palette();
    const QRect band(6, 56 + index * 68, side.width() - 12, 14);
    const auto render = [&](int offset) {
        QImage reference(frame.size(), frame.format());
        reference.fill(palette.sidebar);
        QPainter painter(&reference);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(palette.secondaryContainer);
        painter.drawRoundedRect(pill, 16, 16);
        QFont font = side.font();
        font.setPixelSize(12);
        font.setWeight(index == 1 ? QFont::DemiBold : QFont::Medium);
        painter.setFont(font);
        painter.setPen(index == 1 ? palette.onSurface : palette.onSurfaceVariant);
        painter.drawText(band.translated(offset, 0), Qt::AlignCenter,
                         QStringLiteral("\u9875\u9762 %1").arg(index));
        painter.end();
        return reference.copy(band);
    };
    const QImage actual = frame.copy(band);
    return actual == render(0) && actual != render(1);
}

// Sample point inside the pill: 7px from the left edge and vertically centered.
// It lands in the rounded rectangle's solid area and avoids both the centered
// 24px icon and the label below.
QColor pillSample(const QImage &img, const QRect &pill)
{
    return img.pixelColor(QPoint(pill.left() + 7, pill.center().y()));
}

} // namespace

void GuiWiringTest::sidebarSwitchMovesOnlyPill()
{
    const SidebarThemeRestorer themeRestorer(Theme::mode());
    Theme::apply(*qApp, Theme::Mode::Dark);
    const Theme::Palette &p = Theme::palette();

    // Geometry contract: sidebar width, item height, and pill size must not change.
    QCOMPARE(M3::kSidebarWidth, 80);
    QCOMPARE(M3::kSidebarItemHeight, 64);

    PillProbeSidebar side;
    side.resize(96, 480);
    for (int i = 0; i < 5; ++i)
        side.addItem(QStringLiteral(":/icons/map.svg"), QStringLiteral("页面 %1").arg(i));
    side.setCurrentIndex(0);
    side.show();
    QApplication::processEvents();

    const auto image = [&side] { return side.grab().toImage(); };
    // Icon region = 24x24 centered on the static slot; label region = 14px high,
    // starting at slot bottom()+5.
    const auto iconRegion = [](const QRect &slot) {
        return QRect(slot.center().x() - 12, slot.center().y() - 12, 24, 24);
    };
    const auto labelRegion = [&side](const QRect &slot, int index) {
        const QRect item(4, 12 + 68 * index, side.width() - 8, M3::kSidebarItemHeight);
        return QRect(item.left() + 2, slot.bottom() + 5, item.width() - 4, 14);
    };
    const auto iconInk = [&](const QImage &img, int index, int selectedIndex) {
        const QColor color = index == selectedIndex ? p.onSecondaryContainer
                                                    : p.onSurfaceVariant;
        return inkBounds(img, iconRegion(side.pill(index)), color);
    };
    const auto labelInk = [&](const QImage &img, int index, int selectedIndex) {
        const QColor color = index == selectedIndex ? p.onSurface : p.onSurfaceVariant;
        return inkBounds(img, labelRegion(side.pill(index), index), color);
    };
    const auto countPill = [&p](const QImage &img) {
        return countNear(img, p.secondaryContainer, 8);
    };

    const QRect pill0 = side.pill(0);
    const QRect pill1 = side.pill(1);
    const QRect pill4 = side.pill(4);
    QVERIFY2(pill0.isValid() && pill1.isValid() && pill4.isValid(), "药丸几何查询失败");
    QCOMPARE(pill0.size(), QSize(56, 32));
    QVERIFY2(pill1.top() > pill0.top(), "相邻项药丸应在纵向错开");

    // Idle baseline: item 0 is selected and the pill sits in its slot; record
    // each icon/label ink bound.
    const QImage idle = image();
    QVERIFY2(colorNear(pillSample(idle, pill0), p.secondaryContainer, 6),
             "初始选中项没有画出 secondaryContainer 药丸");
    QCOMPARE(side.activePill(), pill0);
    QCOMPARE(qRound(side.indicatorTop()), pill0.top());
    for (int i = 0; i < 5; ++i) {
        QVERIFY2(!iconInk(idle, i, 0).isNull(),
                 qPrintable(QStringLiteral("基线第 %1 项图标包围盒为空").arg(i)));
        QVERIFY2(!labelInk(idle, i, 0).isNull(),
                 qPrintable(QStringLiteral("基线第 %1 项文字包围盒为空").arg(i)));
    }

    // 1) First frame: the pill is still on the old item (switching moves the pill,
    // never snaps it), and the new item has no pill yet.
    side.setCurrentIndex(1);
    QCOMPARE(side.currentIndex(), 1);
    const QImage immediate = image();
    QCOMPARE(side.activePill(), pill0);
    QVERIFY2(colorNear(pillSample(immediate, pill0), p.secondaryContainer, 6),
             "setCurrentIndex 当帧药丸应仍在旧项位置");
    QVERIFY2(colorNear(pillSample(immediate, pill1), p.sidebar, 8),
             "setCurrentIndex 当帧新项位置不应出现第二枚药丸");
    QVERIFY2(countPill(immediate) <= 1800, "当帧出现了第二枚药丸");

    // Icons and labels only change color, never move: ink bounds before and after
    // the selection change must be identical.
    QCOMPARE(iconInk(immediate, 0, 1), iconInk(idle, 0, 0));
    QCOMPARE(iconInk(immediate, 1, 1), iconInk(idle, 1, 0));
    QCOMPARE(labelInk(immediate, 0, 1), labelInk(idle, 0, 0));
    QCOMPARE(labelInk(immediate, 1, 1), labelInk(idle, 1, 0));

    // 2) Mid-animation (t~130ms): the pill is between the two slots while icon
    // and label placement matches t=0 exactly.
    auto *anim = side.findChild<QVariantAnimation *>();
    QVERIFY2(anim != nullptr, "切项没有创建药丸滑动动画对象");
    QCOMPARE(anim->duration(), 260);
    anim->pause();
    anim->setCurrentTime(130); // InOutCubic(0.5) = 0.5 → top = 20 + (88-20)/2 = 54
    QCOMPARE(qRound(side.indicatorTop()), 54);
    const QRect midPill = side.activePill();
    QVERIFY2(midPill.top() > pill0.top() && midPill.top() < pill1.top(),
             qPrintable(QStringLiteral("动画中段药丸不在两槽位之间（top=%1）")
                            .arg(midPill.top())));
    const QImage mid = image();
    QVERIFY2(colorNear(pillSample(mid, midPill), p.secondaryContainer, 6),
             "动画中段药丸没有画在动画位置上");
    QVERIFY2(colorNear(pillSample(mid, pill0), p.sidebar, 8), "动画中段旧槽位仍有药丸");
    QVERIFY2(colorNear(pillSample(mid, pill1), p.sidebar, 8), "动画中段新槽位已有药丸");
    QVERIFY2(countPill(mid) <= 1800, "动画中段出现了第二枚药丸");
    for (int i = 0; i < 5; ++i) {
        QCOMPARE(iconInk(mid, i, 1), iconInk(immediate, i, 1));
        QCOMPARE(labelInk(mid, i, 1), labelInk(immediate, i, 1));
        QVERIFY2(inkMask(mid, iconRegion(side.pill(i)),
                         i == 1 ? p.onSecondaryContainer : p.onSurfaceVariant)
                     == inkMask(immediate, iconRegion(side.pill(i)),
                                i == 1 ? p.onSecondaryContainer : p.onSurfaceVariant),
                 qPrintable(QStringLiteral("动画中段第 %1 项图标掩码变化（图标位移）").arg(i)));
        QVERIFY2(matchesStaticSidebarLabel(side, immediate, pill0, i)
                     && matchesStaticSidebarLabel(side, mid, midPill, i),
                 qPrintable(QStringLiteral("动画中段第 %1 项文字掩码变化（文字位移）").arg(i)));
    }

    // 3) Animation end: the pill settles on the new item, the old item has no
    // residue, and icons/labels still occupy their original positions.
    anim->resume();
    QTRY_VERIFY2(anim->state() != QAbstractAnimation::Running, "药丸动画没有结束");
    QCOMPARE(side.activePill(), pill1);
    QCOMPARE(qRound(side.indicatorTop()), pill1.top());
    const QImage settled = image();
    QVERIFY2(colorNear(pillSample(settled, pill1), p.secondaryContainer, 6),
             "动画结束新项没有药丸");
    QVERIFY2(colorNear(pillSample(settled, pill0), p.sidebar, 8),
             "动画结束旧项位置仍有残影");
    for (int i = 0; i < 5; ++i) {
        QCOMPARE(iconInk(settled, i, 1), iconInk(immediate, i, 1));
        QCOMPARE(labelInk(settled, i, 1), labelInk(immediate, i, 1));
    }

    // 4) Rapid switching: continue from the pill's current position, settle on
    // the last selected item, and keep exactly one pill.
    side.setCurrentIndex(2);
    QTRY_VERIFY2(side.activePill().top() > pill1.top() + 5, "药丸没有从第 1 项出发滑动");
    const int topBeforeRetarget = side.activePill().top();
    side.setCurrentIndex(4);
    const int topAfterRetarget = side.activePill().top();
    QVERIFY2(qAbs(topAfterRetarget - topBeforeRetarget) <= 12,
             qPrintable(QStringLiteral("连切续接位置跳变过大：%1 -> %2")
                            .arg(topBeforeRetarget).arg(topAfterRetarget)));
    QVERIFY2(topAfterRetarget != side.pill(2).top(),
             "连切后药丸是从上一个目标项重新出发的（未使用当前药丸位置）");
    QTRY_VERIFY2(anim->state() != QAbstractAnimation::Running, "连切后药丸动画没有结束");
    QCOMPARE(side.currentIndex(), 4);
    QCOMPARE(side.activePill(), pill4);
    const QImage rapid = image();
    QVERIFY2(colorNear(pillSample(rapid, pill4), p.secondaryContainer, 6),
             "连切后最后选中项没有药丸");
    for (int stale : {0, 1, 2, 3}) {
        const QRect slot = side.pill(stale);
        QVERIFY2(colorNear(pillSample(rapid, slot), p.sidebar, 8),
                 qPrintable(QStringLiteral("连切后第 %1 项位置仍有残影（%2）")
                                .arg(stale).arg(pillSample(rapid, slot).name())));
    }
    QVERIFY2(countPill(rapid) <= 1800, "连切后出现了第二枚药丸");

    // 5) Animations off: the pill snaps into place with no animation residue.
    side.forceAnimations(false);
    side.setCurrentIndex(0);
    QCOMPARE(side.activePill(), pill0);
    QVERIFY2(anim->state() != QAbstractAnimation::Running, "关闭动效后动画仍在运行");
    const QImage instant = image();
    QVERIFY2(colorNear(pillSample(instant, pill0), p.secondaryContainer, 6),
             "关闭动效后药丸没有瞬时落到新项");
    QVERIFY2(colorNear(pillSample(instant, pill4), p.sidebar, 8),
             "关闭动效后旧项仍有残影");

    // 6) Default path (animationsEnabled not overridden) follows Motion::enabled().
    M3::Sidebar plain;
    plain.resize(96, 480);
    for (int i = 0; i < 3; ++i)
        plain.addItem(QStringLiteral(":/icons/log.svg"), QStringLiteral("项 %1").arg(i));
    plain.setCurrentIndex(0);
    plain.show();
    QApplication::processEvents();
    plain.setCurrentIndex(2);
    const QRect plainPill0 = plain.pillRectForItem(0);
    const QRect plainPill2 = plain.pillRectForItem(2);
    if (!Motion::enabled()) {
        const QImage plainImg = plain.grab().toImage();
        QVERIFY2(colorNear(pillSample(plainImg, plainPill2), p.secondaryContainer, 6),
                 "关闭动效的默认路径下药丸没有瞬时落到新项");
        QVERIFY2(colorNear(pillSample(plainImg, plainPill0), p.sidebar, 8),
                 "关闭动效的默认路径下旧项位置出现残影");
        QVERIFY2(plain.findChild<QVariantAnimation *>() == nullptr,
                 "关闭动效的默认路径不应创建药丸动画对象");
    } else {
        QTRY_VERIFY2(plain.activePillRect() == plainPill2,
                     "开启动效的默认路径药丸没有落到新项");
        QVERIFY2(colorNear(pillSample(plain.grab().toImage(), plainPill2),
                           p.secondaryContainer, 6),
                 "开启动效的默认路径下药丸最终没有落到新项");
    }

    // 7) Hover remains surfaceHigh; the focus ring follows the selected pill and
    // remains primary.
    const QPoint hoverPos = side.pill(2).center();
    QMouseEvent hoverEvent(QEvent::MouseMove, QPointF(hoverPos), QPointF(hoverPos),
                           Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(&side, &hoverEvent);
    QApplication::processEvents();
    const QImage hovered = image();
    QVERIFY2(colorNear(pillSample(hovered, side.pill(2)), p.surfaceHigh, 6),
             "hover 高亮不再是 surfaceHigh");

    side.forceAnimations(true);
    side.setCurrentIndex(3);
    QTRY_VERIFY2(anim->state() != QAbstractAnimation::Running, "focus 断言前药丸动画未结束");
    // Platform adaptation: compositors such as Wayland may not grant client
    // window activation, so focus is unavailable. That is a platform limitation,
    // not a regression; skip this section (offscreen/X11 still assert strongly).
    side.activateWindow();
    const bool windowActive = QTest::qWaitForWindowActive(&side, 500)
                              && side.isActiveWindow();
    if (windowActive) {
        side.setFocus(Qt::TabFocusReason);
        QFocusEvent tabFocus(QEvent::FocusIn, Qt::TabFocusReason);
        QApplication::sendEvent(&side, &tabFocus);
        QApplication::processEvents();
    }
    if (!windowActive || !side.hasFocus()) {
        QSKIP("平台不授予窗口激活（Wayland），focus 环断言跳过");
    }
    const QImage focused = image();
    const QRect focusedPill = side.activePill();
    QCOMPARE(focusedPill, side.pill(3));
    QVERIFY2(countNear(focused, p.primary, 40) > 0,
             "focus 环没有画出来（应当仍是 primary 2px）");
    const QColor ring = focused.pixelColor(
        QPoint(focusedPill.left() - 2, focusedPill.center().y()));
    QVERIFY2(colorNear(ring, p.primary, 40),
             qPrintable(QStringLiteral("focus 环不再是 primary（实际 %1）").arg(ring.name())));
    side.clearFocus();
}

// ---------------------------------------------------------------------------
// Independent pixel regression (acceptance A-D): does not reuse the state-machine
// assertions from sidebarSwitchMovesOnlyPill; instead samples a freshly
// constructed Sidebar to prove what the user actually sees:
//   A On the switch frame the pill is still on the old item and the new item has
//     no second pill (the pill moves, it does not snap);
//   B Mid-animation the pill is between the two slots and all icon/label ink
//     bounds match t=0 exactly;
//   C At animation end the pill lands on the new slot, the old slot returns to
//     the background, and no residue remains;
//   D After three rapid switches only the last item keeps a pill; others have no residue.
// ---------------------------------------------------------------------------
void GuiWiringTest::sidebarPillMotionPixelAssertions()
{
    const SidebarThemeRestorer themeRestorer(Theme::mode());
    Theme::apply(*qApp, Theme::Mode::Dark);
    const Theme::Palette &p = Theme::palette();

    PillProbeSidebar side;
    side.resize(96, 480);
    for (int i = 0; i < 5; ++i)
        side.addItem(QStringLiteral(":/icons/map.svg"), QStringLiteral("页面 %1").arg(i));
    side.setCurrentIndex(0);
    side.show();
    QApplication::processEvents();

    const auto grab = [&side] { return side.grab().toImage(); };
    const auto iconRegion = [](const QRect &slot) {
        return QRect(slot.center().x() - 12, slot.center().y() - 12, 24, 24);
    };
    const auto labelRegion = [&side](const QRect &slot, int index) {
        const QRect item(4, 12 + 68 * index, side.width() - 8, M3::kSidebarItemHeight);
        return QRect(item.left() + 2, slot.bottom() + 5, item.width() - 4, 14);
    };
    const auto iconInk = [&](const QImage &img, int index, int selectedIndex) {
        const QColor color = index == selectedIndex ? p.onSecondaryContainer
                                                    : p.onSurfaceVariant;
        return inkBounds(img, iconRegion(side.pill(index)), color);
    };
    const auto labelInk = [&](const QImage &img, int index, int selectedIndex) {
        const QColor color = index == selectedIndex ? p.onSurface : p.onSurfaceVariant;
        return inkBounds(img, labelRegion(side.pill(index), index), color);
    };
    const auto countPill = [&p](const QImage &img) {
        return countNear(img, p.secondaryContainer, 8);
    };
    const auto cleanBackground = [&side](const QImage &img) {
        // y = height - 100 (380 at height 480): five items occupy 12-347 and the
        // status card occupies 400-463, so this point is always clean sidebar
        // background for a same-frame reference.
        return img.pixelColor(QPoint(side.pill(0).center().x(), side.height() - 100));
    };

    const QRect pill0 = side.pill(0);
    const QRect pill1 = side.pill(1);
    QVERIFY2(pill0.isValid() && pill1.isValid(), "药丸几何查询失败");
    QCOMPARE(pill0.size(), QSize(56, 32));
    QVERIFY2(pill1.top() > pill0.top(), "相邻项药丸应在纵向错开");

    // Baseline: with item 0 selected, both pill background and icon must be visible.
    {
        const QImage idle = grab();
        QVERIFY2(colorNear(pillSample(idle, pill0), p.secondaryContainer, 6),
                 "基线选中项没有 secondaryContainer 药丸底");
        QVERIFY2(countNear(idle.copy(pill0), p.onSecondaryContainer, 60) > 0,
                 "基线选中项药丸内没有 onSecondaryContainer 图标像素");
    }

    // ---- Assertion A: on the switch frame (without pumping events) the pill is
    // still on the old item and the new item has no second pill ----
    side.setCurrentIndex(1);
    const QImage immediate = grab();
    QVERIFY2(colorNear(pillSample(immediate, pill0), p.secondaryContainer, 6),
             qPrintable(QStringLiteral("当帧旧项药丸丢失（实际 %1，期望 %2）")
                            .arg(pillSample(immediate, pill0).name(),
                                 p.secondaryContainer.name())));
    QVERIFY2(colorNear(pillSample(immediate, pill1), p.sidebar, 10),
             qPrintable(QStringLiteral("当帧新项位置出现了第二枚药丸（%1）")
                            .arg(pillSample(immediate, pill1).name())));
    QVERIFY2(countPill(immediate) <= 1800,
             qPrintable(QStringLiteral("当帧药丸像素数 %1，疑似两枚药丸")
                            .arg(countPill(immediate))));
    QCOMPARE(side.activePill(), pill0);

    // ---- Assertion B: mid-animation the pill is between the slots and icon/label
    // ink bounds match t=0 exactly ----
    auto *anim = side.findChild<QVariantAnimation *>();
    QVERIFY2(anim != nullptr, "切项没有创建药丸滑动动画对象");
    anim->pause();
    anim->setCurrentTime(130); // Half of 260ms: InOutCubic(0.5)=0.5
    QVERIFY2(side.activePill().top() > pill0.top()
                 && side.activePill().top() < pill1.top(),
             qPrintable(QStringLiteral("动画中段药丸不在两项之间（top=%1）")
                            .arg(side.activePill().top())));
    const QImage mid = grab();
    const QRect midPill = side.activePill();
    const int midPillTop = midPill.top();
    QVERIFY2(colorNear(pillSample(mid, side.activePill()), p.secondaryContainer, 6),
             "动画中段药丸没有画在动画位置上");
    QVERIFY2(colorNear(pillSample(mid, pill0), p.sidebar, 10),
             qPrintable(QStringLiteral("动画中段旧槽位仍有药丸（%1）")
                            .arg(pillSample(mid, pill0).name())));
    QVERIFY2(colorNear(pillSample(mid, pill1), p.sidebar, 10),
             qPrintable(QStringLiteral("动画中段新槽位已有药丸（%1）")
                            .arg(pillSample(mid, pill1).name())));
    QVERIFY2(countPill(mid) <= 1800,
             qPrintable(QStringLiteral("动画中段药丸像素数 %1，疑似两枚药丸")
                            .arg(countPill(mid))));
    // Icon/label positions: compare per-item ink bounds, which must match t=0
    // exactly (the selected state is identical).
    for (int i = 0; i < 5; ++i) {
        QVERIFY2(iconInk(mid, i, 1) == iconInk(immediate, i, 1),
                 qPrintable(QStringLiteral("动画中段第 %1 项图标发生了位移（%2,%3 %4x%5 vs %6,%7 %8x%9）")
                                .arg(i)
                                .arg(iconInk(mid, i, 1).x()).arg(iconInk(mid, i, 1).y())
                                .arg(iconInk(mid, i, 1).width()).arg(iconInk(mid, i, 1).height())
                                .arg(iconInk(immediate, i, 1).x()).arg(iconInk(immediate, i, 1).y())
                                .arg(iconInk(immediate, i, 1).width())
                                .arg(iconInk(immediate, i, 1).height())));
        QVERIFY2(labelInk(mid, i, 1) == labelInk(immediate, i, 1),
                 qPrintable(QStringLiteral("动画中段第 %1 项文字发生了位移").arg(i)));
        QVERIFY2(inkMask(mid, iconRegion(side.pill(i)),
                         i == 1 ? p.onSecondaryContainer : p.onSurfaceVariant)
                     == inkMask(immediate, iconRegion(side.pill(i)),
                                i == 1 ? p.onSecondaryContainer : p.onSurfaceVariant),
                 qPrintable(QStringLiteral("动画中段第 %1 项图标掩码变化（逐像素位移）").arg(i)));
        QVERIFY2(matchesStaticSidebarLabel(side, immediate, pill0, i)
                     && matchesStaticSidebarLabel(side, mid, midPill, i),
                 qPrintable(QStringLiteral("动画中段第 %1 项文字掩码变化（逐像素位移）").arg(i)));
    }
    // While the pill passes through item 0's label band, the label remains fully
    // visible (drawn above the pill). If the pill covered the label, its bounds
    // would shrink or become empty; the assertion above covers that, and this adds
    // an explicit non-empty check.
    QVERIFY2(!labelInk(mid, 0, 1).isNull(), "动画中段第 0 项文字被药丸遮住");

    // ---- Assertion C: after animation the pill is on the new slot, the old slot
    // matches the background, and no residue remains ----
    anim->resume();
    QTRY_VERIFY2(anim->state() != QAbstractAnimation::Running, "动画结束后药丸动画未停止");
    QCOMPARE(side.activePill(), pill1);
    const QImage settled = grab();
    QVERIFY2(colorNear(pillSample(settled, pill1), p.secondaryContainer, 6),
             "动画结束新项药丸丢失");
    QVERIFY2(colorNear(pillSample(settled, pill0), p.sidebar, 8),
             qPrintable(QStringLiteral("动画结束旧项位置仍有残影（%1 vs %2）")
                            .arg(pillSample(settled, pill0).name(), p.sidebar.name())));
    QVERIFY2(countNear(settled.copy(pill0.adjusted(-2, -2, 2, 2)),
                       p.secondaryContainer, 12) == 0,
             "动画结束旧项药丸区域仍有药丸像素");
    for (int i = 0; i < 5; ++i) {
        QVERIFY2(iconInk(settled, i, 1) == iconInk(immediate, i, 1),
                 qPrintable(QStringLiteral("动画结束第 %1 项图标发生了位移").arg(i)));
        QVERIFY2(labelInk(settled, i, 1) == labelInk(immediate, i, 1),
                 qPrintable(QStringLiteral("动画结束第 %1 项文字发生了位移").arg(i)));
    }

    // ---- Assertion D: after three rapid switches only the last item has a pill ----
    side.setCurrentIndex(2);
    side.setCurrentIndex(3);
    side.setCurrentIndex(4);
    QCOMPARE(side.currentIndex(), 4);
    QTRY_VERIFY2(anim->state() != QAbstractAnimation::Running, "快速连切后药丸动画未停止");
    const QImage rapid = grab();
    QVERIFY2(colorNear(pillSample(rapid, side.pill(4)), p.secondaryContainer, 6),
             "快速连切后最后选中项没有药丸");
    QVERIFY2(countNear(rapid.copy(side.pill(4)), p.onSecondaryContainer, 60) > 0,
             "快速连切后最后选中项没有图标");
    for (int stale : {0, 1, 2, 3}) {
        const QRect stalePill = side.pill(stale);
        QVERIFY2(!colorNear(pillSample(rapid, stalePill), p.secondaryContainer, 20),
                 qPrintable(QStringLiteral("快速连切后第 %1 项位置仍有药丸色（%2）")
                                .arg(stale).arg(pillSample(rapid, stalePill).name())));
        QVERIFY2(colorNear(pillSample(rapid, stalePill), p.sidebar, 10),
                 qPrintable(QStringLiteral("快速连切后第 %1 项位置有残影（%2 vs %3）")
                                .arg(stale).arg(pillSample(rapid, stalePill).name(),
                                                p.sidebar.name())));
        QVERIFY2(countNear(rapid.copy(stalePill.adjusted(-2, -2, 2, 2)),
                           p.secondaryContainer, 12) == 0,
                 qPrintable(QStringLiteral("快速连切后第 %1 项药丸区域仍有药丸像素")
                                .arg(stale)));
    }
    QVERIFY2(countPill(rapid) <= 1800,
             qPrintable(QStringLiteral("快速连切后药丸像素数 %1，疑似两枚药丸")
                            .arg(countPill(rapid))));

    qInfo().nospace() << "sidebar pill probe: pill=" << p.secondaryContainer.name()
                      << " bg=" << p.sidebar.name()
                      << " clean=" << cleanBackground(settled).name()
                      << " t0(old)=" << pillSample(immediate, pill0).name()
                      << " mid(top)=" << midPillTop
                      << " settled(new)=" << pillSample(settled, pill1).name();
}

// ---------------------------------------------------------------------------
// t12 independent verification: only the accent pill moves when switching items;
// icons and labels are static on every frame (zero displacement). Named
// differently from t11's sidebarSwitchMovesOnlyPill / sidebarPillMotionPixelAssertions.
// Core criterion: across t=0, t~130ms, and the settled frame, the exact
// foreground-color masks of every icon and label in their static slots are
// byte-identical (same selected state, same color/weight), proving pixel position,
// bounds, and text baseline never move while the pill slides smoothly between slots.
// ---------------------------------------------------------------------------
namespace {

class OnlyPillProbeSidebar : public M3::Sidebar
{
public:
    using M3::Sidebar::Sidebar;

    void forceAnimations(bool on) { m_forced = on; }
    QRect pill(int index) const { return pillRectForItem(index); }
    QRect activePill() const { return activePillRect(); }
    qreal animatedTop() const { return indicatorTopForTest(); }

protected:
    bool animationsEnabled() const override { return m_forced; }

private:
    bool m_forced = true;
};

struct OnlyPillThemeGuard
{
    explicit OnlyPillThemeGuard(Theme::Mode mode) : previous(mode) {}
    ~OnlyPillThemeGuard() { Theme::apply(*qApp, previous); }
    Theme::Mode previous;
};

} // namespace

void GuiWiringTest::sidebarOnlyPillMovesPixelAssertions()
{
    const OnlyPillThemeGuard themeGuard(Theme::mode());
    Theme::apply(*qApp, Theme::Mode::Dark);
    const Theme::Palette &p = Theme::palette();

    OnlyPillProbeSidebar side;
    side.resize(96, 480);
    for (int i = 0; i < 5; ++i)
        side.addItem(QStringLiteral(":/icons/map.svg"), QStringLiteral("页面 %1").arg(i));
    side.setCurrentIndex(0);
    side.show();
    QApplication::processEvents();

    const auto grab = [&side] { return side.grab().toImage(); };
    const auto pillPixel = [](const QImage &img, const QRect &pill) {
        return img.pixelColor(QPoint(pill.left() + 7, pill.center().y()));
    };
    // Icon region = 24x24 centered on the static slot; label region = 14px high,
    // starting at slot bottom()+5.
    const auto iconRegion = [](const QRect &slot) {
        return QRect(slot.center().x() - 12, slot.center().y() - 12, 24, 24);
    };
    const auto labelRegion = [&side](const QRect &slot, int index) {
        const QRect item(4, 12 + 68 * index, side.width() - 8, M3::kSidebarItemHeight);
        return QRect(item.left() + 2, slot.bottom() + 5, item.width() - 4, 14);
    };
    // Icon foreground masks are compared separately from the label bands.
    const auto inkMask = [](const QImage &img, const QRect &region, const QColor &color) {
        const QRect r = region.intersected(img.rect());
        QByteArray mask(r.width() * r.height(), Qt::Uninitialized);
        int pos = 0;
        for (int y = r.top(); y <= r.bottom(); ++y) {
            for (int x = r.left(); x <= r.right(); ++x) {
                const QColor c = img.pixelColor(x, y);
                mask[pos++] = (std::abs(c.red() - color.red()) <= 2
                               && std::abs(c.green() - color.green()) <= 2
                               && std::abs(c.blue() - color.blue()) <= 2)
                                  ? 1
                                  : 0;
            }
        }
        return mask;
    };
    const auto inkBounds = [](const QImage &img, const QRect &region, const QColor &color) {
        QRect bounds;
        const QRect r = region.intersected(img.rect());
        for (int y = r.top(); y <= r.bottom(); ++y) {
            for (int x = r.left(); x <= r.right(); ++x) {
                const QColor c = img.pixelColor(x, y);
                if (std::abs(c.red() - color.red()) <= 2
                    && std::abs(c.green() - color.green()) <= 2
                    && std::abs(c.blue() - color.blue()) <= 2) {
                    const QRect px(x, y, 1, 1);
                    bounds = bounds.isNull() ? px : bounds.united(px);
                }
            }
        }
        return bounds;
    };

    const QRect pill0 = side.pill(0);
    const QRect pill1 = side.pill(1);
    QVERIFY2(pill0.isValid() && pill1.isValid(), "药丸几何查询失败");
    QCOMPARE(pill0.size(), QSize(56, 32));
    QVERIFY2(pill1.top() > pill0.top(), "相邻项药丸应在纵向错开");

    const QImage idle = grab();
    QVERIFY2(colorNear(pillPixel(idle, pill0), p.secondaryContainer, 6),
             "基线第 0 项没有 secondaryContainer 药丸");

    // ---- Assertion A: on the switch frame (without pumping events) the pill is
    // still on the old slot and the new slot has no second pill ----
    side.setCurrentIndex(1);
    QCOMPARE(side.currentIndex(), 1);
    const QImage t0 = grab();
    QCOMPARE(side.activePill(), pill0);
    QVERIFY2(colorNear(pillPixel(t0, pill0), p.secondaryContainer, 6),
             qPrintable(QStringLiteral("当帧旧项药丸丢失（实际 %1，期望 %2）")
                            .arg(pillPixel(t0, pill0).name(),
                                 p.secondaryContainer.name())));
    QVERIFY2(colorNear(pillPixel(t0, pill1), p.sidebar, 10),
             qPrintable(QStringLiteral("当帧新项位置出现第二枚药丸（%1）")
                            .arg(pillPixel(t0, pill1).name())));
    const int pillPixelsT0 = countNear(t0, p.secondaryContainer, 8);
    QVERIFY2(pillPixelsT0 <= 1800,
             qPrintable(QStringLiteral("当帧药丸像素数 %1，疑似两枚药丸").arg(pillPixelsT0)));

    // Note: selection changes between idle and t0 legitimately change icon tint
    // and label weight, so glyph pixels are not compared across those frames. Only
    // t=0, mid, and settled frames have the same selection and glyph placement.

    // ---- Assertion B: at t~130ms the pill rect is strictly between old/new slots ----
    auto *anim = side.findChild<QVariantAnimation *>();
    QVERIFY2(anim != nullptr, "切项没有创建药丸滑动动画对象");
    QCOMPARE(anim->duration(), 260);
    anim->pause();
    anim->setCurrentTime(130); // InOutCubic(0.5)=0.5 -> top = 20 + (88-20)/2 = 54
    QCOMPARE(qRound(side.animatedTop()), 54);
    const QRect midPill = side.activePill();
    QVERIFY2(midPill.top() > pill0.top() && midPill.top() < pill1.top(),
             qPrintable(QStringLiteral("动画中段药丸不在两槽位之间（top=%1，旧=%2，新=%3）")
                            .arg(midPill.top()).arg(pill0.top()).arg(pill1.top())));
    const QImage mid = grab();
    QVERIFY2(colorNear(pillPixel(mid, midPill), p.secondaryContainer, 6),
             "动画中段药丸没有画在动画位置上");
    QVERIFY2(colorNear(pillPixel(mid, pill0), p.sidebar, 10),
             qPrintable(QStringLiteral("动画中段旧槽位仍有药丸（%1）")
                            .arg(pillPixel(mid, pill0).name())));
    QVERIFY2(colorNear(pillPixel(mid, pill1), p.sidebar, 10),
             qPrintable(QStringLiteral("动画中段新槽位已有药丸（%1）")
                            .arg(pillPixel(mid, pill1).name())));
    QVERIFY2(countNear(mid, p.secondaryContainer, 8) <= 1800, "动画中段出现第二枚药丸");

    // Assertion C checks icon masks and full static label renders at both times.
    int inkMaskChecks = 0;
    for (int i = 0; i < 5; ++i) {
        const QColor iconColor = i == 1 ? p.onSecondaryContainer : p.onSurfaceVariant;
        const QColor labelColor = i == 1 ? p.onSurface : p.onSurfaceVariant;
        const QByteArray iconT0 = inkMask(t0, iconRegion(side.pill(i)), iconColor);
        const QByteArray iconMid = inkMask(mid, iconRegion(side.pill(i)), iconColor);
        QVERIFY2(!iconT0.isEmpty() && iconT0 == iconMid,
                 qPrintable(QStringLiteral("动画中段第 %1 项图标掩码变化（图标位移）").arg(i)));
        QVERIFY2(matchesStaticSidebarLabel(side, t0, pill0, i)
                     && matchesStaticSidebarLabel(side, mid, midPill, i),
                 qPrintable(QStringLiteral("动画中段第 %1 项文字掩码变化（文字位移）").arg(i)));
        QVERIFY2(inkBounds(mid, iconRegion(side.pill(i)), iconColor)
                     == inkBounds(t0, iconRegion(side.pill(i)), iconColor),
                 qPrintable(QStringLiteral("动画中段第 %1 项图标包围盒变化").arg(i)));
        QVERIFY2(inkBounds(mid, labelRegion(side.pill(i), i), labelColor)
                     == inkBounds(t0, labelRegion(side.pill(i), i), labelColor),
                 qPrintable(QStringLiteral("动画中段第 %1 项文字包围盒/基线变化").arg(i)));
        inkMaskChecks += 4;
    }

    // ---- Assertion D1: at animation end the pill lands on the new slot, the old
    // slot has no residue, and icons/labels still do not move ----
    anim->resume();
    QTRY_VERIFY2(anim->state() != QAbstractAnimation::Running, "动画结束后药丸动画未停止");
    QCOMPARE(side.activePill(), pill1);
    QCOMPARE(qRound(side.animatedTop()), pill1.top());
    const QImage settled = grab();
    QVERIFY2(colorNear(pillPixel(settled, pill1), p.secondaryContainer, 6),
             "动画结束新项没有药丸");
    QVERIFY2(colorNear(pillPixel(settled, pill0), p.sidebar, 8),
             qPrintable(QStringLiteral("动画结束旧项仍有残影（%1 vs %2）")
                            .arg(pillPixel(settled, pill0).name(), p.sidebar.name())));
    QVERIFY2(countNear(settled.copy(pill0.adjusted(-2, -2, 2, 2)),
                       p.secondaryContainer, 12) == 0,
             "动画结束旧项药丸区域仍有药丸像素");
    for (int i = 0; i < 5; ++i) {
        const QColor iconColor = i == 1 ? p.onSecondaryContainer : p.onSurfaceVariant;
        const QColor labelColor = i == 1 ? p.onSurface : p.onSurfaceVariant;
        QVERIFY2(inkMask(settled, iconRegion(side.pill(i)), iconColor)
                     == inkMask(t0, iconRegion(side.pill(i)), iconColor),
                 qPrintable(QStringLiteral("动画结束第 %1 项图标掩码变化").arg(i)));
        QVERIFY2(inkMask(settled, labelRegion(side.pill(i), i), labelColor)
                     == inkMask(t0, labelRegion(side.pill(i), i), labelColor),
                 qPrintable(QStringLiteral("动画结束第 %1 项文字掩码变化").arg(i)));
        inkMaskChecks += 2;
    }

    // ---- Assertion D2: after three rapid switches only the last item has a pill ----
    side.setCurrentIndex(2);
    side.setCurrentIndex(3);
    side.setCurrentIndex(4);
    QCOMPARE(side.currentIndex(), 4);
    QTRY_VERIFY2(anim->state() != QAbstractAnimation::Running, "快速连切后药丸动画未停止");
    QCOMPARE(side.activePill(), side.pill(4));
    const QImage rapid = grab();
    QVERIFY2(colorNear(pillPixel(rapid, side.pill(4)), p.secondaryContainer, 6),
             "快速连切后最后选中项没有药丸");
    for (int stale : {0, 1, 2, 3}) {
        const QRect stalePill = side.pill(stale);
        QVERIFY2(colorNear(pillPixel(rapid, stalePill), p.sidebar, 10),
                 qPrintable(QStringLiteral("快速连切后第 %1 项位置仍有药丸/残影（%2）")
                                .arg(stale).arg(pillPixel(rapid, stalePill).name())));
        QVERIFY2(countNear(rapid.copy(stalePill.adjusted(-2, -2, 2, 2)),
                           p.secondaryContainer, 12) == 0,
                 qPrintable(QStringLiteral("快速连切后第 %1 项药丸区域仍有药丸像素")
                                .arg(stale)));
    }
    QVERIFY2(countNear(rapid, p.secondaryContainer, 8) <= 1800,
             "快速连切后出现第二枚药丸");

    // ---- Assertion E: with animations off (animationsEnabled=false) the pill snaps
    // into place and no animation object remains active ----
    side.forceAnimations(false);
    side.setCurrentIndex(0);
    QCOMPARE(side.currentIndex(), 0);
    QCOMPARE(side.activePill(), pill0);
    bool anyAnimationRunning = false;
    for (QVariantAnimation *a : side.findChildren<QVariantAnimation *>()) {
        if (a->state() == QAbstractAnimation::Running)
            anyAnimationRunning = true;
    }
    QVERIFY2(!anyAnimationRunning, "关闭动效后仍存在运行中的 QVariantAnimation");
    const QImage instant = grab();
    QVERIFY2(colorNear(pillPixel(instant, pill0), p.secondaryContainer, 6),
             "关闭动效后药丸没有瞬时落到第 0 项");
    QVERIFY2(colorNear(pillPixel(instant, side.pill(4)), p.sidebar, 8),
             "关闭动效后第 4 项旧药丸位置有残影");

    qInfo().nospace() << "sidebar-only-pill probe: pill=" << p.secondaryContainer.name()
                      << " bg=" << p.sidebar.name()
                      << " t0(old)=" << pillPixel(t0, pill0).name()
                      << " t0(new)=" << pillPixel(t0, pill1).name()
                      << " mid(top)=" << midPill.top()
                      << " settled(new)=" << pillPixel(settled, pill1).name()
                      << " inkMaskChecks=" << inkMaskChecks;
}

void GuiWiringTest::captureModeSettingsUi()
{
    Settings &s = Settings::instance();
    CaptureUiStateGuard guard;
    SettingsPage *page = m_window->findChild<SettingsPage *>();
    QVERIFY2(page != nullptr, "找不到 SettingsPage");
    guard.page = page;

    CaptureMode::setCapabilitiesForTesting(allCaptureCapabilities());

    auto *nav = m_window->findChild<M3::Sidebar *>(QStringLiteral("navList"));
    auto *dropdown =
        page->findChild<M3::Dropdown *>(QStringLiteral("systemProxyModeDropdown"));
    auto *portField =
        page->findChild<M3::NumberField *>(QStringLiteral("capturePortField"));
    auto *autoLabel =
        page->findChild<QLabel *>(QStringLiteral("capturePortAutoLabel"));
    auto *hint = page->findChild<QLabel *>(QStringLiteral("captureModeHint"));
    auto *udpSwitch =
        page->findChild<M3::Switch *>(QStringLiteral("redirectRejectAllUdpSwitch"));
    QVERIFY2(nav != nullptr, qPrintable(m_dumpAllNames));
    QVERIFY2(dropdown != nullptr, qPrintable(m_dumpAllNames));
    QVERIFY2(portField != nullptr, qPrintable(m_dumpAllNames));
    QVERIFY2(autoLabel != nullptr, qPrintable(m_dumpAllNames));
    QVERIFY2(hint != nullptr, qPrintable(m_dumpAllNames));
    QVERIFY2(udpSwitch != nullptr, qPrintable(m_dumpAllNames));

    nav->setCurrentRow(4);
    s.setCaptureMode(Settings::kCaptureModeLocalOnly);
    QVERIFY(s.setCapturePort(0));
    s.setSocksPort(10808);
    s.setHttpPort(10809);
    s.setApiPort(10085);
    s.setRedirectRejectAllUdp(false);
    s.setDnsEnabled(false);
    page->reload();
    QApplication::processEvents();

    // AC-UI-1: exactly five dropdown items, with text matching section 1.1 verbatim.
    QCOMPARE(dropdown->count(), 5);
    const QStringList expected = captureModeDisplayNames();
    for (int mode = 0; mode < Settings::kCaptureModeCount; ++mode) {
        s.setCaptureMode(mode);
        page->reload();
        QApplication::processEvents();
        QCOMPARE(dropdown->currentIndex(), mode);
        QCOMPARE(dropdown->currentData().toInt(), mode);
        QVERIFY2(dropdown->currentText() == expected.at(mode),
                 qPrintable(QStringLiteral("第 %1 项文本不匹配：%2")
                                .arg(mode)
                                .arg(dropdown->currentText())));
    }

    // AC-UI-2: capturePortField range 0..65535; 0 shows "auto"; editable only in modes 3/4.
    QCOMPARE(portField->minimum(), 0);
    QCOMPARE(portField->maximum(), 65535);
    QCOMPARE(autoLabel->text(), QStringLiteral("自动"));
    for (const int mode :
         { Settings::kCaptureModeLocalOnly, Settings::kCaptureModeSystemProxy,
           Settings::kCaptureModeTun }) {
        s.setCaptureMode(mode);
        page->reload();
        QApplication::processEvents();
        QVERIFY2(!portField->isEnabled(),
                 qPrintable(QStringLiteral("模式 %1 下透明端口字段必须禁用").arg(mode)));
        QCOMPARE(portField->value(), 0);
        QCOMPARE(autoLabel->text(), QStringLiteral("自动"));
        QVERIFY2(autoLabel->isVisibleTo(page), "端口为 0 时必须显示「自动」标签");
    }
    s.setCaptureMode(Settings::kCaptureModeTproxy);
    QVERIFY(s.setCapturePort(0));
    page->reload();
    QApplication::processEvents();
    QVERIFY2(portField->isEnabled(), "TPROXY 模式必须允许编辑透明端口");
    QCOMPARE(portField->value(), 0);
    QVERIFY(autoLabel->isVisibleTo(page));

    // AC-UI-3: show a hint on port conflict and reject saving.
    QSignalSpy portSpy(page, &SettingsPage::capturePortChanged);
    portField->setValue(24680);
    QApplication::processEvents();
    QCOMPARE(s.capturePort(), 24680);
    QCOMPARE(portSpy.count(), 1);
    QVERIFY2(!autoLabel->isVisibleTo(page), "非 0 端口不应显示「自动」标签");

    portField->setValue(10808);
    QApplication::processEvents();
    QCOMPARE(s.capturePort(), 24680);
    QCOMPARE(portSpy.count(), 1);
    QCOMPARE(portField->value(), 24680);
    QVERIFY2(hint->text().contains(QStringLiteral("冲突")), qPrintable(hint->text()));
    QCOMPARE(hint->property("level").toString(), QStringLiteral("danger"));

    portField->setValue(10809);
    QApplication::processEvents();
    QCOMPARE(s.capturePort(), 24680);
    QCOMPARE(portSpy.count(), 1);
    QVERIFY2(hint->text().contains(QStringLiteral("冲突")), qPrintable(hint->text()));
    QCOMPARE(hint->property("level").toString(), QStringLiteral("danger"));

    // AC-UI-11 / AC-UI-12: mode 4 tradeoff hint and a UDP switch visible only in mode 4.
    s.setCaptureMode(Settings::kCaptureModeTproxy);
    page->reload();
    QApplication::processEvents();
    QVERIFY2(!udpSwitch->isVisibleTo(page), "模式 3 不应显示 REDIRECT UDP 开关");
    dropdown->setCurrentIndex(Settings::kCaptureModeRedirect);
    QApplication::processEvents();
    QCOMPARE(s.captureMode(), Settings::kCaptureModeRedirect);
    QVERIFY2(hint->text().contains(QStringLiteral("拒绝")), qPrintable(hint->text()));
    QVERIFY2(hint->text().contains(QStringLiteral("TPROXY")), qPrintable(hint->text()));
    QVERIFY2(hint->text().contains(QStringLiteral("DNS")), qPrintable(hint->text()));
    QVERIFY2(udpSwitch->isVisibleTo(page), "模式 4 必须显示 REDIRECT UDP 开关");
    QVERIFY2(!udpSwitch->isChecked(), "REDIRECT UDP 严苛开关默认必须关闭");
    QVERIFY(!s.redirectRejectAllUdp());

    udpSwitch->setChecked(true);
    QApplication::processEvents();
    QVERIFY(s.redirectRejectAllUdp());
    QVERIFY2(hint->text().contains(QStringLiteral("将拒绝全部 IPv4 UDP")),
             qPrintable(hint->text()));
    QCOMPARE(hint->property("level").toString(), QStringLiteral("warning"));
    udpSwitch->setChecked(false);
    QApplication::processEvents();
    QVERIFY(!s.redirectRejectAllUdp());
    QVERIFY(!hint->text().contains(QStringLiteral("将拒绝全部 IPv4 UDP")));

    // Unavailable mode: selecting it in Settings reverts immediately and shows the
    // localized reason in the hint row.
    CaptureMode::Capabilities noTun = allCaptureCapabilities();
    noTun.tunDevice = false;
    CaptureMode::setCapabilitiesForTesting(noTun);
    s.setCaptureMode(Settings::kCaptureModeLocalOnly);
    page->reload();
    QApplication::processEvents();
    dropdown->setCurrentIndex(Settings::kCaptureModeTun);
    QApplication::processEvents();
    QCOMPARE(dropdown->currentIndex(), 0);
    QCOMPARE(s.captureMode(), Settings::kCaptureModeLocalOnly);
    QVERIFY2(hint->text().contains(QStringLiteral("不可用")), qPrintable(hint->text()));
    QVERIFY2(hint->text().contains(QStringLiteral("/dev/net/tun")),
             qPrintable(hint->text()));
    QCOMPARE(hint->property("level").toString(), QStringLiteral("danger"));

    nav->setCurrentRow(0);
    QApplication::processEvents();
}

void GuiWiringTest::captureModeTrayMenuAndBusyState()
{
    Settings &s = Settings::instance();
    CaptureUiStateGuard guard;
    SettingsPage *page = m_window->findChild<SettingsPage *>();
    QVERIFY2(page != nullptr, "找不到 SettingsPage");
    guard.page = page;

    auto *menu = m_window->findChild<QMenu *>(QStringLiteral("trayCaptureMenu"));
    QVERIFY2(menu != nullptr, "找不到托盘的「代理接管模式」子菜单");
    QCOMPARE(menu->actions().size(), 5);

    auto refresh = [this]() -> bool {
        const bool ok = QMetaObject::invokeMethod(
            m_window, "onConnectionStateChanged", Qt::DirectConnection,
            Q_ARG(int, static_cast<int>(ConnectionController::State::Disconnected)));
        QApplication::processEvents();
        return ok;
    };

    const QStringList expected = captureModeDisplayNames();
    CaptureMode::setCapabilitiesForTesting(allCaptureCapabilities());
    s.setCaptureMode(Settings::kCaptureModeLocalOnly);
    QVERIFY2(refresh(), "onConnectionStateChanged 调用失败");

    QCOMPARE(menu->actions().size(), 5);
    for (int mode = 0; mode < Settings::kCaptureModeCount; ++mode) {
        QAction *action = menu->actions().at(mode);
        QCOMPARE(action->data().toInt(), mode);
        QCOMPARE(action->text(), expected.at(mode));
        QVERIFY(action->isCheckable());
        QVERIFY2(action->isEnabled(), "全部能力可用时托盘 5 项都应可点");
        QCOMPARE(action->isChecked(), mode == 0);
    }

    // AC-UI-5: unavailable modes are disabled and carry a localized reason suffix/tooltip.
    CaptureMode::Capabilities unsupported = allCaptureCapabilities();
    unsupported.tunDevice = false;
    unsupported.nft = false;
    unsupported.iptables = false;
    unsupported.backend = CaptureMode::Backend::None;
    CaptureMode::setCapabilitiesForTesting(unsupported);
    QVERIFY2(refresh(), "onConnectionStateChanged 调用失败");
    QCOMPARE(menu->actions().size(), 5);
    QVERIFY(menu->actions().at(0)->isEnabled());
    QVERIFY(menu->actions().at(1)->isEnabled());
    for (const int mode : { 2, 3, 4 }) {
        QAction *action = menu->actions().at(mode);
        QVERIFY2(!action->isEnabled(), "不可用模式在托盘中必须真禁用");
        QVERIFY2(action->text().contains(QStringLiteral("不可用")),
                 qPrintable(action->text()));
        QVERIFY2(action->toolTip().contains(QStringLiteral("不可用")),
                 qPrintable(action->toolTip()));
    }
    QVERIFY2(menu->actions().at(2)->text().contains(QStringLiteral("缺少 /dev/net/tun")),
             qPrintable(menu->actions().at(2)->text()));
    QVERIFY2(menu->actions().at(3)->text().contains(
                 QStringLiteral("nft 与 iptables 都不可用")),
             qPrintable(menu->actions().at(3)->text()));
    QVERIFY2(menu->actions().at(4)->text().contains(
                 QStringLiteral("nft 与 iptables 都不可用")),
             qPrintable(menu->actions().at(4)->text()));

    CaptureMode::setCapabilitiesForTesting(allCaptureCapabilities());
    QVERIFY2(refresh(), "onConnectionStateChanged 调用失败");
    for (int mode = 0; mode < Settings::kCaptureModeCount; ++mode) {
        QVERIFY(menu->actions().at(mode)->isEnabled());
        QCOMPARE(menu->actions().at(mode)->text(), expected.at(mode));
    }

    // Checked state follows Settings; selecting a transparent mode unchecks mode 1
    // (mutual exclusion).
    s.setCaptureMode(Settings::kCaptureModeTproxy);
    QVERIFY2(refresh(), "onConnectionStateChanged 调用失败");
    QVERIFY2(menu->actions().at(3)->isChecked(), "当前模式应勾选");
    QVERIFY2(!menu->actions().at(1)->isChecked(), "模式 1 与透明模式互斥");
    s.setCaptureMode(Settings::kCaptureModeLocalOnly);
    QVERIFY2(refresh(), "onConnectionStateChanged 调用失败");

    // AC-UI-6: all five tray items are disabled during Preparing/Stopping (fake local
    // socket; only the IPC client path runs, never real nft/iptables/ip commands).
    QTemporaryDir fakeDir;
    QVERIFY(fakeDir.isValid());
    QLocalServer server;
    const QString socketPath = fakeDir.filePath(QStringLiteral("capture.sock"));
    QVERIFY2(server.listen(socketPath), qPrintable(server.errorString()));
    CaptureMode::setSocketPathForTesting(socketPath);
    QLocalSocket *client = nullptr;
    QObject::connect(&server, &QLocalServer::newConnection, &server, [&]() {
        while (server.hasPendingConnections()) {
            QLocalSocket *accepted = server.nextPendingConnection();
            if (client == nullptr)
                client = accepted;
            else
                accepted->deleteLater();
        }
    });

    Profile profile;
    profile.id = QStringLiteral("11111111-2222-3333-4444-555555555555");
    profile.name = QStringLiteral("测试节点");
    profile.protocol = Protocol::Trojan;
    profile.server = QStringLiteral("node.example.com");
    profile.port = 443;
    profile.credentialPw = QStringLiteral("pw");
    profile.transport = Transport::Tcp;
    profile.security = Security::Tls;
    profile.sni = QStringLiteral("node.example.com");
    profile.supported = true;

    BuildOptions builderOptions;
    builderOptions.socksPort = 10808;
    builderOptions.httpPort = 10809;
    builderOptions.apiPort = 10085;
    builderOptions.captureMode = ConfigBuilder::kCaptureModeTproxy;
    builderOptions.capturePort = 0;
    const BuildResult built = ConfigBuilder::build(profile, builderOptions);
    QVERIFY2(built.ok, qPrintable(built.errorCode + QStringLiteral(": ")
                                      + built.errorDetail));

    CaptureMode::Options captureOptions;
    captureOptions.socksPort = 10808;
    captureOptions.httpPort = 10809;
    captureOptions.apiPort = 10085;
    captureOptions.capturePort = 0;
    captureOptions.xrayPath = QStringLiteral("/usr/bin/xray");

    CaptureMode *capture = CaptureMode::instance();
    capture->enableAsync(CaptureMode::Mode::Tproxy, captureOptions, built.config);
    QCOMPARE(capture->state(), CaptureMode::State::Preparing);
    QApplication::processEvents();
    for (int mode = 0; mode < Settings::kCaptureModeCount; ++mode) {
        QVERIFY2(!menu->actions().at(mode)->isEnabled(),
                 "Preparing 时托盘 5 项必须全部禁用");
    }
    QTRY_VERIFY_WITH_TIMEOUT(client != nullptr, 5000);
    QVERIFY2(menu->actions().at(0)->toolTip().contains(QStringLiteral("连接进行中")),
             qPrintable(menu->actions().at(0)->toolTip()));

    client->abort();
    client->deleteLater();
    client = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT(capture->state() == CaptureMode::State::Failed, 5000);
    QApplication::processEvents();
    QVERIFY2(refresh(), "onConnectionStateChanged 调用失败");
    for (int mode = 0; mode < Settings::kCaptureModeCount; ++mode) {
        QVERIFY2(menu->actions().at(mode)->isEnabled(), "空闲态托盘项应恢复可点");
    }

    capture->disableAsync();
    QCOMPARE(capture->state(), CaptureMode::State::Stopping);
    QApplication::processEvents();
    for (int mode = 0; mode < Settings::kCaptureModeCount; ++mode) {
        QVERIFY2(!menu->actions().at(mode)->isEnabled(),
                 "Stopping 时托盘 5 项必须全部禁用");
    }
    QTRY_VERIFY_WITH_TIMEOUT(client != nullptr, 5000);
    client->abort();
    client->deleteLater();
    client = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT(capture->state() == CaptureMode::State::Failed, 5000);
    QApplication::processEvents();
    QVERIFY2(refresh(), "onConnectionStateChanged 调用失败");
    for (int mode = 0; mode < Settings::kCaptureModeCount; ++mode) {
        QVERIFY2(menu->actions().at(mode)->isEnabled(), "停止后托盘项应恢复可点");
    }

    CaptureMode::clearTestingOverrides();
    CaptureMode::setSocketPathForTesting(
        Paths::dataDir() + QStringLiteral("/no-host-capture.sock"));
    server.close();
}

namespace {

Profile latencyTarget(int index, int port)
{
    Profile profile;
    profile.id = QStringLiteral("latency-%1").arg(index);
    profile.name = QStringLiteral("Target %1").arg(index);
    profile.server = QStringLiteral("127.0.0.1");
    profile.port = port;
    profile.protocol = Protocol::Http;
    profile.transport = Transport::Tcp;
    profile.security = Security::None;
    profile.supported = true;
    return profile;
}

QString latencyBadge(QTreeWidget *tree, const QString &id)
{
    for (QTreeWidgetItemIterator it(tree); *it; ++it) {
        if ((*it)->data(0, Qt::UserRole + 1).toString() == id)
            return (*it)->data(0, Qt::UserRole + 2).toString();
    }
    return QString();
}

} // namespace

void GuiWiringTest::nodeSelectionAndActionGestures()
{
    ProfileStore store;
    for (int i = 0; i < 3; ++i)
        QVERIFY(store.addProfile(latencyTarget(i, 30001 + i)));
    ProfilesPage page;
    page.setStore(&store);
    page.resize(1040, 760);
    page.show();
    auto *tree = page.findChild<QTreeWidget *>("profileTree");
    QVERIFY(tree);
    QTRY_VERIFY(tree->isVisible());
    auto *group = tree->topLevelItem(0);
    QVERIFY(group);
    QCOMPARE(group->childCount(), 3);
    auto *first = group->child(0);
    auto *second = group->child(1);
    tree->clearSelection();
    auto *viewport = tree->viewport();
    const auto check = [&](QTreeWidgetItem *item) {
        const QRect cell = tree->visualRect(tree->indexFromItem(item, 0));
        QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier,
                          QPoint(cell.left() + 25, cell.center().y()));
    };
    check(first);
    check(second);
    QVERIFY(first->isSelected());
    QVERIFY(second->isSelected());
    QCOMPARE(tree->selectedItems().size(), 2);
    auto *multi = page.findChild<M3::PillButton *>("profileMultiSelectButton");
    auto *all = page.findChild<QPushButton *>("profileSelectAllButton");
    QVERIFY(multi && all);
    multi->click();
    QCOMPARE(tree->selectedItems().size(), 1);
    QVERIFY(!multi->isSelected());
    all->click();
    QCOMPARE(tree->selectedItems().size(), 3);
    QVERIFY(multi->isSelected());
    QCOMPARE(tree->selectionMode(), QAbstractItemView::ExtendedSelection);
    QSignalSpy requested(&page, &ProfilesPage::connectRequested);
    const auto cell = tree->visualRect(tree->indexFromItem(first, 1));
    const QPoint power(cell.right() - 10 - (5 * 26 + 4 * 4) + 14, cell.center().y());
    QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, cell.topLeft() + QPoint(3, 6));
    QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, power);
    QCOMPARE(requested.count(), 0);
    QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, power);
    QCOMPARE(requested.count(), 1);
    QCOMPARE(requested.at(0).first().toString(), first->data(0, Qt::UserRole + 1).toString());
    auto *more = page.findChild<QPushButton *>("profileMoreButton");
    auto *popup = page.findChild<QWidget *>("profileMorePopup");
    QVERIFY(more && popup);
    more->click();
    QTRY_VERIFY(popup->isVisible());
    auto *best = popup->findChild<QPushButton *>("autoBestLatencyButton");
    QVERIFY(best);
    best->click();
    QTRY_VERIFY(!popup->isVisible());
    QVERIFY(!page.findChild<QWidget *>("profileBulkBar"));
}

void GuiWiringTest::latencyBatchCancellationAndClassification()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto old = Paths::overrideRoot();
    const auto cleanup = qScopeGuard([&] { Paths::setOverrideRoot(old); });
    Paths::setOverrideRoot(root.path());
    QTcpServer open, closed;
    QVERIFY(open.listen(QHostAddress::LocalHost));
    QVERIFY(closed.listen(QHostAddress::LocalHost));
    const auto good = latencyTarget(0, open.serverPort());
    const auto refused = latencyTarget(1, closed.serverPort());
    closed.close();
    MainWindow window;
    auto *page = window.findChild<ProfilesPage *>();
    auto *store = window.findChild<ProfileStore *>();
    auto *tree = window.findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY(page && store && tree);
    QVERIFY(store->addProfile(good));
    QVERIFY(store->addProfileAndSave(refused));
    const int initial = window.findChildren<LatencyProbe *>().size();
    QSignalSpy changed(store, &ProfileStore::changed);
    QSignalSpy reset(tree->model(), &QAbstractItemModel::modelReset);
    for (int i = 0; i < 25; ++i) {
        emit page->latencyTestRequested({good.id, good.id});
        QCOMPARE(window.findChildren<LatencyProbe *>().size(), initial + 1);
        QVERIFY(!latencyBadge(tree, good.id).isEmpty());
        emit page->latencyCancelRequested();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCOMPARE(window.findChildren<LatencyProbe *>().size(), initial);
        QVERIFY(latencyBadge(tree, good.id).isEmpty());
    }
    emit page->latencyTestRequested({good.id, refused.id});
    QTRY_VERIFY_WITH_TIMEOUT(open.hasPendingConnections(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(window.findChildren<LatencyProbe *>().size(), initial, 5000);
    const auto ms = store->find(good.id)->latencyMs;
    QVERIFY(ms.isValid() && ms.toInt() >= 0);
    QCOMPARE(latencyBadge(tree, good.id), QStringLiteral("%1 ms").arg(ms.toInt()));
    QCOMPARE(latencyBadge(tree, refused.id), ProfilesPage::tr("拒绝连接"));
    auto *remove = page->findChild<QPushButton *>(QStringLiteral("clearTimeoutButton"));
    QVERIFY(remove);
    QSignalSpy message(page, &ProfilesPage::statusMessage);
    remove->click();
    QCOMPARE(message.count(), 1);
    QCOMPARE(store->count(), 2);
    QCOMPARE(changed.count(), 0);
    QCOMPARE(reset.count(), 0);
    ProfileStore disk;
    QVERIFY(disk.load());
    QVERIFY(disk.find(good.id));
    QCOMPARE(disk.find(good.id)->latencyMs.toInt(), ms.toInt());
    QVERIFY(disk.find(good.id)->latencyMs.isValid());
    emit page->latencyTestRequested({good.id});
    emit page->latencyCancelRequested();
    QCOMPARE(latencyBadge(tree, good.id), QStringLiteral("%1 ms").arg(ms.toInt()));
}

void GuiWiringTest::latencyPersistsBeforeProbeRetirement()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto old = Paths::overrideRoot();
    const auto cleanup = qScopeGuard([&] { Paths::setOverrideRoot(old); });
    Paths::setOverrideRoot(root.path());
    QTcpServer open;
    QVERIFY(open.listen(QHostAddress::LocalHost));
    const auto target = latencyTarget(0, open.serverPort());
    MainWindow window;
    auto *page = window.findChild<ProfilesPage *>();
    auto *store = window.findChild<ProfileStore *>();
    auto *tree = window.findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY(page && store && tree);
    QVERIFY(store->addProfileAndSave(target));
    const auto permanent = window.findChildren<LatencyProbe *>();
    QSignalSpy errors(store, &ProfileStore::saveFailed);
    for (const bool blockSave : {false, true}) {
        if (blockSave) {
            const auto backup = Paths::profilesFile() + QStringLiteral(".bak");
            QVERIFY(QFile::remove(backup));
            QVERIFY(QDir().mkdir(backup));
        }
        emit page->latencyTestRequested({target.id});
        auto probes = window.findChildren<LatencyProbe *>();
        for (auto *probe : permanent)
            probes.removeOne(probe);
        QCOMPARE(probes.size(), 1);
        int measured = -1;
        int errorsAtFinish = -1;
        QVariant durable;
        QObject observer;
        // Read after the batch handler, before deferred deletion or another event turn.
        connect(probes.first(), &LatencyProbe::finished, &observer, [&](int ms) {
            measured = ms;
            errorsAtFinish = errors.count();
            ProfileStore disk;
            if (disk.load() && disk.find(target.id))
                durable = disk.find(target.id)->latencyMs;
        });
        QTRY_VERIFY_WITH_TIMEOUT(measured >= 0, 5000);
        QVERIFY(open.hasPendingConnections());
        delete open.nextPendingConnection();
        QVERIFY(durable.isValid());
        QCOMPARE(errorsAtFinish, blockSave ? 1 : 0);
        if (!blockSave)
            QCOMPARE(durable.toInt(), measured);
        QCOMPARE(store->find(target.id)->latencyMs, durable);
        QCOMPARE(latencyBadge(tree, target.id), QStringLiteral("%1 ms").arg(durable.toInt()));
        QTRY_COMPARE(window.findChildren<LatencyProbe *>(), permanent);
        QCOMPARE(errors.count(), errorsAtFinish);
    }
}

void GuiWiringTest::latencySynchronousFailuresYieldAndSaveOnce()
{
    if (!QFileInfo::exists(QStringLiteral("/usr/bin/xray")))
        QSKIP("The real Xray core is unavailable");
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto old = Paths::overrideRoot();
    auto &settings = Settings::instance();
    const auto saved = settings;
    const auto cleanup = qScopeGuard([&] { Paths::setOverrideRoot(old); settings = saved; });
    Paths::setOverrideRoot(root.path());
    MainWindow window;
    settings.setCorePath(QStringLiteral("/usr/bin/xray"));
    settings.setRealDelayConcurrency(2);
    settings.setRealDelayUrl(QStringLiteral("invalid"));
    auto *page = window.findChild<ProfilesPage *>();
    auto *store = window.findChild<ProfileStore *>();
    auto *button = window.findChild<QPushButton *>(QStringLiteral("realLatencyButton"));
    QVERIFY(page && store && button);
    const auto idle = button->text();
    QStringList ids;
    for (int i = 0; i < 17; ++i) {
        auto target = latencyTarget(i, 30001 + i);
        target.latencyMs = i + 1;
        QVERIFY(store->addProfile(target));
        ids.append(target.id);
    }
    QVERIFY(store->save());
    QFile primary(Paths::profilesFile());
    QVERIFY(primary.open(QIODevice::ReadOnly));
    const auto before = primary.readAll();
    primary.close();
    QVERIFY(!before.isEmpty());
    emit page->realLatencyTestRequested(ids);
    QCOMPARE(window.findChildren<RealDelayProbe *>().size(), 2);
    QVERIFY(!store->find(ids.first())->latencyMs.isValid());
    QVERIFY(store->find(ids.at(2))->latencyMs.isValid());
    QVERIFY(button->text() != idle);
    QTRY_COMPARE_WITH_TIMEOUT(button->text(), idle, 5000);
    QTRY_VERIFY(window.findChildren<RealDelayProbe *>().isEmpty());
    ProfileStore disk;
    QVERIFY(disk.load());
    for (const auto &id : ids) {
        QVERIFY(disk.find(id));
        QVERIFY(!disk.find(id)->latencyMs.isValid());
    }
    // A second save would replace the backup with a partially processed batch.
    QFile backup(Paths::profilesFile() + QStringLiteral(".bak"));
    QVERIFY(backup.open(QIODevice::ReadOnly));
    QCOMPARE(backup.readAll(), before);
}

void GuiWiringTest::latencyEditsAndOverlappingRequests()
{
    if (!QFileInfo::exists(QStringLiteral("/usr/bin/xray")))
        QSKIP("The real Xray core is unavailable");
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto old = Paths::overrideRoot();
    auto &settings = Settings::instance();
    const auto saved = settings;
    const auto cleanup = qScopeGuard([&] { Paths::setOverrideRoot(old); settings = saved; });
    Paths::setOverrideRoot(root.path());
    QTcpServer open;
    QVERIFY(open.listen(QHostAddress::LocalHost));
    settings.setRealDelayUrl(QStringLiteral("http://127.0.0.1:9/hold"));
    settings.setCorePath(QStringLiteral("/usr/bin/xray"));
    settings.setRealDelayTimeoutMs(1500);
    QVERIFY(settings.save());
    auto window = std::make_unique<MainWindow>();
    auto *page = window->findChild<ProfilesPage *>();
    auto *store = window->findChild<ProfileStore *>();
    auto *tree = window->findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY(page && store && tree);
    QVector<Profile> batch;
    QStringList ids;
    for (int i = 0; i < 7; ++i) {
        batch << latencyTarget(i, i ? 35000 + i : open.serverPort());
        ids << batch.last().id;
    }
    QVERIFY(store->replaceSubscriptionAndSave(ProfileStore::manualSubscriptionId(), batch));
    const auto initial = window->findChildren<LatencyProbe *>().size();
    emit page->latencyTestRequested(ids);
    QVERIFY(store->removeProfile(ids.at(5)));
    auto edited = batch.last();
    edited.port = 39009;
    QVERIFY(store->addProfile(edited));
    auto inFlight = batch.first();
    inFlight.port = 39010;
    QVERIFY(store->addProfile(inFlight));
    QTRY_COMPARE_WITH_TIMEOUT(window->findChildren<LatencyProbe *>().size(), initial, 5000);
    QVERIFY(!store->find(ids.at(5)));
    for (const auto &id : {edited.id, inFlight.id}) {
        QVERIFY(!store->find(id)->latencyMs.isValid());
        QVERIFY(latencyBadge(tree, id).isEmpty());
    }
    while (open.hasPendingConnections())
        delete open.nextPendingConnection();
    const auto good = batch.first();
    QVERIFY(store->addProfileAndSave(good));
    emit page->realLatencyTestRequested({good.id});
    QTRY_VERIFY_WITH_TIMEOUT(open.hasPendingConnections(), 10000);
    auto *pending = open.nextPendingConnection();
    QTRY_VERIFY_WITH_TIMEOUT(pending->bytesAvailable() > 0, 5000);
    emit page->latencyTestRequested({good.id});
    QTRY_VERIFY_WITH_TIMEOUT(store->find(good.id)->latencyMs.isValid(), 5000);
    const auto latest = latencyBadge(tree, good.id);
    QVERIFY(latest.endsWith(QStringLiteral(" ms")));
    QTRY_VERIFY_WITH_TIMEOUT(window->findChildren<RealDelayProbe *>().isEmpty(), 12000);
    QCOMPARE(latencyBadge(tree, good.id), latest);
    QVERIFY(store->find(good.id)->latencyMs.isValid());
    emit page->realLatencyTestRequested({good.id});
    emit page->latencyTestRequested({edited.id});
    window.reset();
    QTRY_VERIFY_WITH_TIMEOUT(QDir(Paths::runtimeDir()).entryList(
        {QStringLiteral("real-delay-*.json")}, QDir::Files).isEmpty(), 3000);
}

void GuiWiringTest::latencyUpdatesKeepLargeTreeStable()
{
    ProfileStore store;
    ProfilesPage page;
    page.setStore(&store);
    page.resize(1100, 700);
    page.show();
    QVector<Profile> batch;
    for (int i = 0; i < ProfileStore::kMaxProfiles; ++i)
        batch.append(latencyTarget(i, 30000 + i));
    Subscription subscription;
    subscription.id = QStringLiteral("bulk-group");
    subscription.name = QStringLiteral("Bulk");
    QVERIFY(store.upsertSubscription(subscription));
    auto tail = batch.takeLast();
    QVERIFY(store.addProfile(tail));
    QVERIFY(store.replaceSubscription(subscription.id, batch));
    QCOMPARE(store.count(), 2000);
    auto *search = page.findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    auto *tree = page.findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY(search && tree);
    search->setText(QStringLiteral("Target"));
    QCOMPARE(tree->topLevelItemCount(), 2);
    auto *folded = tree->topLevelItem(1);
    folded->setExpanded(false);
    page.selectProfile(batch.at(100).id);
    QCoreApplication::processEvents();
    auto *scroll = tree->verticalScrollBar();
    scroll->setValue(scroll->maximum() / 2);
    const int position = scroll->value();
    QVERIFY(position > 0);
    QSignalSpy reset(tree->model(), &QAbstractItemModel::modelReset);
    QSignalSpy changed(&store, &ProfileStore::changed);
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < 200; ++i) {
        const auto &target = batch.at(i);
        QVERIFY(store.updateLatency(target, i));
        page.setLatencyResult(target.id, i, ProbeFailure::None);
    }
    QCoreApplication::processEvents();
    qInfo() << "2000 rows, 200 latency updates in ms" << timer.elapsed();
    QCOMPARE(reset.count(), 0);
    QCOMPARE(changed.count(), 0);
    QCOMPARE(page.selectedProfileId(), batch.at(100).id);
    QCOMPARE(search->text(), QStringLiteral("Target"));
    QCOMPARE(scroll->value(), position);
    QVERIFY(!folded->isExpanded());
    QCOMPARE(latencyBadge(tree, batch.first().id), QStringLiteral("0 ms"));
}

void GuiWiringTest::latencyIdentitySortingAndRollback()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto previous = Paths::overrideRoot();
    const auto cleanup = qScopeGuard([&] { Paths::setOverrideRoot(previous); });
    Paths::setOverrideRoot(root.path());
    ProfileStore store;
    for (int i = 0; i < 3; ++i)
        QVERIFY(store.addProfile(latencyTarget(i, 30001 + i)));
    QVERIFY(store.save());
    ProfilesPage page;
    page.setStore(&store);
    page.resize(1040, 760);
    page.show();
    auto *tree = page.findChild<QTreeWidget *>("profileTree");
    QVERIFY(tree);
    const auto id = QStringLiteral("latency-0");
    page.setLatencyResult(id, -1, ProbeFailure::Refused,
                          QStringLiteral("Connection refused by 127.0.0.1 token=synthetic-token"));
    const auto diagnostic = tree->topLevelItem(0)->child(0)->toolTip(1);
    QVERIFY(diagnostic.contains(QStringLiteral("Connection refused")));
    QVERIFY(!diagnostic.contains(QStringLiteral("127.0.0.1")));
    QVERIFY(!diagnostic.contains(QStringLiteral("synthetic-token")));
    auto renamed = *store.find(id);
    renamed.name = QStringLiteral("Renamed target");
    QTest::qWait(3);
    QVERIFY(store.addProfile(renamed));
    QCOMPARE(latencyBadge(tree, id), ProfilesPage::tr("拒绝连接"));
    renamed.port += 100;
    QVERIFY(store.addProfileAndSave(renamed));
    QVERIFY(latencyBadge(tree, id).isEmpty());
    page.setSortMode(3);
    auto *group = tree->topLevelItem(0);
    QVERIFY(group);
    auto *item = group->child(0);
    item->setSelected(true);
    const QPersistentModelIndex persistent(tree->indexFromItem(item));
    QSignalSpy reset(tree->model(), &QAbstractItemModel::modelReset);
    for (int i = 0; i < 3; ++i) {
        const auto key = QStringLiteral("latency-%1").arg(i);
        page.setLatencyPending(key, true);
    }
    for (int i = 0; i < 3; ++i) {
        const auto key = QStringLiteral("latency-%1").arg(i);
        QVERIFY(store.updateLatency(*store.find(key), 90 - i * 40));
        page.setLatencyResult(key, 90 - i * 40, ProbeFailure::None);
    }
    QTRY_COMPARE(group->child(0)->data(0, Qt::UserRole + 1).toString(), QStringLiteral("latency-2"));
    QCOMPARE(reset.count(), 0);
    QVERIFY(persistent.isValid());
    QCOMPARE(tree->itemFromIndex(persistent), item);
    QVERIFY(item->isSelected());
    QVERIFY(store.save());
    // A failed save restores the last durable state, including the visible badges.
    QVERIFY(QFile::remove(Paths::profilesFile() + QStringLiteral(".bak")));
    QVERIFY(QDir().mkdir(Paths::profilesFile() + QStringLiteral(".bak")));
    auto clear = *store.find(id);
    clear.latencyMs.clear();
    clear.port += 1;
    QVERIFY(store.addProfile(clear));
    page.setLatencyResult(id, -1, ProbeFailure::Timeout);
    QVERIFY(!store.save());
    QCOMPARE(store.find(id)->latencyMs.toInt(), 90);
    QCOMPARE(latencyBadge(tree, id), QStringLiteral("90 ms"));
    QVERIFY(QDir().rmdir(Paths::profilesFile() + QStringLiteral(".bak")));
}

void GuiWiringTest::restoreAndBrowsePreserveLastConnection()
{
    auto &settings = Settings::instance();
    const auto saved = settings;
    const auto cleanup = qScopeGuard([&] { settings = saved; settings.save(); });
    const QString last = QStringLiteral("p-de-1");
    settings.setLastProfileId(last);
    settings.setAutoConnectLast(false);
    QVERIFY(settings.save());
    MainWindow window;
    window.show();
    auto *page = window.findChild<ProfilesPage *>();
    auto *tree = window.findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY(tree && page);
    QCOMPARE(settings.lastProfileId(), last);
    QCOMPARE(page->selectedProfileId(), last);
    QCOMPARE(tree->currentItem()->data(0, Qt::UserRole + 1).toString(), last);
    auto *other = tree->topLevelItem(0)->child(0);
    QVERIFY(other && other->data(0, Qt::UserRole + 1).toString() != last);
    tree->setCurrentItem(other);
    QCOMPARE(page->selectedProfileId(), other->data(0, Qt::UserRole + 1).toString());
    QCOMPARE(settings.lastProfileId(), last);
    const auto before = page->selectedProfileId();
    auto *search = window.findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    QVERIFY(search);
    search->setText(QStringLiteral("de1.example.com"));
    QCOMPARE(countProfileRows(tree), 1);
    QCOMPARE(page->selectedProfileId(), before);
    search->clear();
    QCOMPARE(tree->currentItem()->data(0, Qt::UserRole + 1).toString(), before);
}

void GuiWiringTest::failedRetryRestoresPrimaryAction()
{
    MainWindow window;
    auto *page = window.findChild<ProfilesPage *>();
    auto *sheet = window.findChild<BottomSheet *>();
    auto *controller = window.findChild<ConnectionController *>();
    QVERIFY(page && sheet && controller);
    auto *button = sheet->findChild<M3::PillButton *>(QStringLiteral("primaryButton"));
    QVERIFY(button);
    QSignalSpy errors(controller, &ConnectionController::errorOccurred);
    const QString id = QStringLiteral("p-tuic-1");
    for (int i = 1; i <= 2; ++i) {
        page->selectProfile(id);
        emit page->profileSelectionChanged(id);
        emit page->connectRequested(id);
        QCOMPARE(controller->state(), ConnectionController::State::Failed);
        QCOMPARE(errors.size(), i);
        QVERIFY(button->isEnabled());
        QVERIFY(!button->isLoading());
    }
}

void GuiWiringTest::liveQuickSwitchUsesLastRequest()
{
    if (!QFileInfo::exists(QStringLiteral("/usr/bin/xray")))
        QSKIP("The real Xray core is unavailable");
    using State = ConnectionController::State;
    auto &settings = Settings::instance();
    const auto saved = settings;
    const auto cleanup = qScopeGuard([&] { settings = saved; settings.save(); });
    LocalHttpResponseServer server;
    QVERIFY(server.listen());
    server.setBody("ok");
    settings.setRealDelayUrl(server.url());
    settings.setRoutingMode(2);
    settings.setCaptureMode(Settings::kCaptureModeLocalOnly);
    settings.setCorePath(QStringLiteral("/usr/bin/xray"));
    settings.setAutoConnectLast(false);
    settings.setDnsEnabled(false);
    QVERIFY(settings.save());
    MainWindow window;
    window.show();
    auto *page = window.findChild<ProfilesPage *>();
    auto *store = window.findChild<ProfileStore *>();
    auto *tree = window.findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    auto *list = window.findChild<QListWidget *>(QStringLiteral("quickSwitchList"));
    auto *summary = window.findChild<QLabel *>(QStringLiteral("sheetSummary"));
    auto *controller = window.findChild<ConnectionController *>();
    QVERIFY(page && store && tree && list && summary && controller);
    const auto profiles = store->profiles();
    const auto &a = profiles.at(0);
    const auto &b = profiles.at(1);
    const auto &c = profiles.at(2);
    auto quick = [&](const QString &id) {
        for (int i = 0; i < list->count(); ++i) {
            if (list->item(i)->data(Qt::UserRole).toString() == id) {
                list->setCurrentRow(i);
                QTest::keyClick(list, Qt::Key_Return);
                return;
            }
        }
        QFAIL("Quick switch row missing");
    };
    quick(a.id);
    QCOMPARE(controller->state(), State::Disconnected);
    QCOMPARE(page->selectedProfileId(), a.id);
    QCOMPARE(summary->text(), a.name);
    QSignalSpy requests(page, &ProfilesPage::connectRequested);
    QTest::keyClick(tree, Qt::Key_Return);
    QCOMPARE(requests.size(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(controller->state() == State::Connected
                             || controller->state() == State::Failed, 10000);
    QVERIFY2(controller->state() == State::Connected,
             qPrintable(controller->lastErrorCode() + QLatin1Char(' ') + controller->lastErrorDetail()));
    QCOMPARE(controller->activeProfileId(), a.id);
    QVERIFY(controller->processId() > 0);
    const auto rows = tree->findItems(b.name, Qt::MatchExactly | Qt::MatchRecursive, 0);
    QVERIFY(!rows.isEmpty());
    tree->setCurrentItem(rows.first());
    QCOMPARE(page->selectedProfileId(), b.id);
    QCOMPARE(summary->text(), a.name);
    QCOMPARE(settings.lastProfileId(), a.id);
    quick(b.id);
    QTRY_COMPARE_WITH_TIMEOUT(controller->state(), State::Connected, 10000);
    QCOMPARE(controller->activeProfileId(), b.id);
    QCOMPARE(summary->text(), b.name);
    quick(a.id);
    quick(b.id);
    quick(c.id);
    QTRY_VERIFY_WITH_TIMEOUT(controller->state() == State::Connected
                             && controller->activeProfileId() == c.id, 10000);
    QCOMPARE(settings.lastProfileId(), c.id);
    QCOMPARE(page->selectedProfileId(), c.id);
    QCOMPARE(summary->text(), c.name);
    quick(a.id);
    QVERIFY(QMetaObject::invokeMethod(&window, "onStopClicked", Qt::DirectConnection));
    QTRY_COMPARE_WITH_TIMEOUT(controller->state(), State::Disconnected, 5000);
    QTest::qWait(150);
    QCOMPARE(controller->state(), State::Disconnected);
    QCOMPARE(controller->processId(), 0);
}

void GuiWiringTest::routingChoiceKeepsDraftRules()
{
    MainWindow window;
    auto *sheet = window.findChild<BottomSheet *>();
    auto *page = window.findChild<RoutingPage *>();
    auto *dropdown = window.findChild<M3::Dropdown *>(QStringLiteral("routingModeDropdown"));
    auto *ad = window.findChild<M3::Switch *>(QStringLiteral("routingAdBlockSwitch"));
    QVERIFY(page && sheet && dropdown && ad);
    const int before = Settings::instance().routingMode();
    const auto cleanup = qScopeGuard([&] { emit sheet->routingModeChangeRequested(before); });
    const bool draft = !ad->isChecked();
    ad->setChecked(draft);
    const int mode = (before + 1) % 4;
    emit sheet->routingModeChangeRequested(mode);
    QCOMPARE(Settings::instance().routingMode(), mode);
    QCOMPARE(dropdown->currentIndex(), mode);
    QCOMPARE(page->routingMode(), mode);
    QCOMPARE(ad->isChecked(), draft);
}

void GuiWiringTest::subscriptionDialogKeepsControlsVisible()
{
    ProfileStore store;
    Subscription subscription;
    subscription.id = QStringLiteral("geometry");
    subscription.name = QStringLiteral("Geometry subscription");
    subscription.url = QStringLiteral("https://example.invalid/subscription/feed");
    QVERIFY(store.upsertSubscription(subscription));
    QWidget host;
    host.resize(900, 640);
    host.show();
    SubscriptionDialog dialog(&store, &host);
    dialog.show();
    QTest::qWait(20);
    const QStringList names{QStringLiteral("subscriptionNameField"),
                            QStringLiteral("subscriptionUrlField"),
                            QStringLiteral("subscriptionUserAgentField"),
                            QStringLiteral("subscriptionIntervalDropdown"),
                            QStringLiteral("subscriptionSubmit"),
                            QStringLiteral("subscriptionRowInterval"),
                            QStringLiteral("subscriptionRowEnabled"),
                            QStringLiteral("subscriptionRowUpdate"),
                            QStringLiteral("subscriptionRowEdit"),
                            QStringLiteral("subscriptionRowDelete")};
    const auto verifyControls = [&] {
        for (const QString &name : names) {
            const auto *control = dialog.findChild<QWidget *>(name);
            QVERIFY2(control && control->isVisible(), qPrintable(name));
            const QRect bounds(control->mapTo(&dialog, QPoint()), control->size());
            QVERIFY2(dialog.rect().adjusted(24, 0, -24, 0).contains(bounds), qPrintable(name));
        }
    };
    verifyControls();
    dialog.findChild<QPushButton *>(QStringLiteral("subscriptionRowEdit"))->click();
    QApplication::processEvents();
    verifyControls();
    const auto *cancel = dialog.findChild<QWidget *>(QStringLiteral("subscriptionCancelEdit"));
    QVERIFY(cancel && cancel->isVisible());
    QVERIFY(dialog.rect().contains(QRect(cancel->mapTo(&dialog, QPoint()), cancel->size())));
}

void GuiWiringTest::subscriptionRowPreservesScheduleAndRollsBack()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto old = Paths::overrideRoot();
    const auto cleanup = qScopeGuard([&] { Paths::setOverrideRoot(old); });
    Paths::setOverrideRoot(root.path());
    ProfileStore store;
    Subscription sub;
    sub.id = QStringLiteral("schedule");
    sub.name = QStringLiteral("<b>Schedule</b>");
    sub.url = QStringLiteral("https://example.invalid/feed");
    sub.userInfo.updateIntervalHours = 17;
    QVERIFY(store.upsertSubscription(sub));
    QVERIFY(store.save());
    SubscriptionDialog dialog(&store);
    dialog.show();
    const auto dropdown = [&]() -> M3::Dropdown * {
        for (auto *field : dialog.findChildren<M3::Dropdown *>("subscriptionRowInterval"))
            if (field->isVisible())
                return field;
        return nullptr;
    };
    QTRY_VERIFY(dropdown());
    QCOMPARE(dropdown()->currentData().toInt(), 17);
    const auto *row = dropdown()->parentWidget();
    auto *name = row->findChild<QLabel *>("settingsLabel");
    QVERIFY(name);
    QCOMPARE(name->textFormat(), Qt::PlainText);
    QSignalSpy changed(&dialog, &SubscriptionDialog::changed);
    auto *edit = row->findChild<QPushButton *>("subscriptionRowEdit");
    auto *form = dialog.findChild<M3::Dropdown *>("subscriptionIntervalDropdown");
    QVERIFY(edit && form);
    edit->click();
    QCOMPARE(form->currentData().toInt(), 17);
    for (const auto [index, hours] : {std::pair{2, 12}, {4, -1}, {0, 0}, {1, 6}, {3, 24}}) {
        dropdown()->setCurrentIndex(index);
        QApplication::processEvents();
        QTRY_VERIFY_WITH_TIMEOUT(dropdown(), 2000);
        QCOMPARE(dropdown()->currentData().toInt(), hours);
        QCOMPARE(form->currentData().toInt(), hours);
        ProfileStore disk;
        QVERIFY(disk.load());
        QVERIFY(disk.findSubscription(sub.id));
        QCOMPARE(disk.findSubscription(sub.id)->userInfo.updateIntervalHours, hours);
    }
    QCOMPARE(changed.count(), 5);
    const auto backup = Paths::profilesFile() + QStringLiteral(".bak");
    QVERIFY(QFile::remove(backup));
    QVERIFY(QDir().mkdir(backup));
    dropdown()->setCurrentIndex(2);
    QApplication::processEvents();
    QTRY_VERIFY_WITH_TIMEOUT(dropdown(), 2000);
    QCOMPARE(dropdown()->currentData().toInt(), 24);
    QCOMPARE(form->currentData().toInt(), 24);
    QCOMPARE(store.findSubscription(sub.id)->userInfo.updateIntervalHours, 24);
    QVERIFY(!store.lastSaveError().isEmpty());
    QCOMPARE(changed.count(), 5);
}

void GuiWiringTest::subscriptionRefreshTracksIdentityAndRequestOrder()
{
    auto *store = m_window->findChild<ProfileStore *>();
    QVERIFY(store);
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Subscription sub;
    sub.id = QStringLiteral("delayed-feed");
    sub.name = QStringLiteral("Local name");
    sub.url = QStringLiteral("http://127.0.0.1:%1/feed").arg(server.serverPort());
    sub.userAgent = QStringLiteral("LoopbackTest/1.0");
    sub.userInfo.updateIntervalHours = 6;
    sub.enabled = false;
    QVERIFY(store->upsertSubscription(sub));
    QVERIFY(store->save());
    const auto cleanup = qScopeGuard([&] {
        store->removeSubscription(sub.id);
        store->save();
    });
    QList<QTcpSocket *> sockets;
    auto request = [&] {
        QVERIFY(QMetaObject::invokeMethod(m_window, "startSubscriptionFetch", Qt::DirectConnection,
                                          Q_ARG(QString, sub.url)));
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 3000);
        QTcpSocket *socket = server.nextPendingConnection();
        sockets.append(socket);
        QTRY_VERIFY_WITH_TIMEOUT(socket->peek(8192).contains("\r\n\r\n"), 3000);
        QVERIFY(socket->readAll().contains("User-Agent: LoopbackTest/1.0"));
    };
    auto respond = [&](int index, int port) {
        QVERIFY(index < sockets.size());
        auto *socket = sockets.at(index);
        const QByteArray body = "#subscription-userinfo: upload=3; download=4; total=500\n"
                                "#profile-update-interval: 1\nsocks://127.0.0.1:"
                                + QByteArray::number(port) + "#Node\n";
        socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "
                      + QByteArray::number(body.size()) + "\r\n\r\n" + body);
        socket->disconnectFromHost();
    };
    auto pending = [&] {
        for (auto *reply : m_window->findChildren<QNetworkReply *>()) {
            if (reply->url().port() == server.serverPort() && !reply->isFinished())
                return true;
        }
        return false;
    };
    request();
    request();
    respond(1, 8082);
    QTRY_COMPARE_WITH_TIMEOUT(store->profilesOf(sub.id).size(), 1, 3000);
    respond(0, 8081);
    QTRY_VERIFY_WITH_TIMEOUT(!pending(), 3000);
    ProfileStore disk;
    QVERIFY(disk.load());
    QVERIFY(disk.findSubscription(sub.id));
    const auto saved = *disk.findSubscription(sub.id);
    QCOMPARE(saved.name, sub.name);
    QCOMPARE(saved.userAgent, sub.userAgent);
    QCOMPARE(saved.enabled, false);
    QCOMPARE(saved.userInfo.updateIntervalHours, 6);
    QCOMPARE(saved.userInfo.total, 500);
    QCOMPARE(disk.profilesOf(sub.id).value(0).port, 8082);

    request();
    sub.url += QStringLiteral("/new");
    QVERIFY(store->upsertSubscription(sub));
    respond(2, 8083);
    QTRY_VERIFY_WITH_TIMEOUT(!pending(), 3000);
    QCOMPARE(store->profilesOf(sub.id).value(0).port, 8082);
    request();
    QVERIFY(store->removeSubscription(sub.id));
    respond(3, 8084);
    QTRY_VERIFY_WITH_TIMEOUT(!pending(), 3000);
    QVERIFY(!store->subscriptionUrlInUse(sub.url));
    QVERIFY(store->profilesOf(sub.id).isEmpty());
}

void GuiWiringTest::subscriptionEmptyParsePreservesExistingNodes()
{
    auto *store = m_window->findChild<ProfileStore *>();
    QVERIFY2(store != nullptr, "找不到 ProfileStore");

    LocalHttpResponseServer server;
    QVERIFY2(server.listen(), "本地订阅测试服务器无法监听");
    server.setBody(QByteArrayLiteral("https://invalid\n"));

    Subscription sub;
    sub.id = QStringLiteral("gui-test-subscription");
    sub.name = QStringLiteral("GUI test subscription");
    sub.url = server.url();
    sub.enabled = true;
    QVERIFY(store->upsertSubscription(sub));

    Profile existing;
    existing.id = QStringLiteral("gui-test-keep-node");
    existing.subscriptionId = sub.id;
    existing.name = QStringLiteral("Keep me");
    existing.protocol = Protocol::Vless;
    existing.server = QStringLiteral("127.0.0.1");
    existing.port = 443;
    existing.credentialId = QStringLiteral("11111111-2222-3333-4444-555555555555");
    existing.supported = true;
    store->replaceSubscription(sub.id, QVector<Profile>{existing});
    QVERIFY(store->save());

    const int oldMode = Settings::instance().subscriptionFetchMode();
    Settings::instance().setSubscriptionFetchMode(0);
    const bool invoked = QMetaObject::invokeMethod(
        m_window, "startSubscriptionFetch", Qt::DirectConnection,
        Q_ARG(QString, server.url()));
    QVERIFY2(invoked, "startSubscriptionFetch slot 无法调用");
    QTRY_VERIFY_WITH_TIMEOUT(
        store->findSubscription(sub.id) != nullptr
            && !store->findSubscription(sub.id)->lastRefreshError.isEmpty(),
        5000);
    Settings::instance().setSubscriptionFetchMode(oldMode);

    const QVector<Profile> kept = store->profilesOf(sub.id);
    QCOMPARE(kept.size(), 1);
    QCOMPARE(kept.first().id, existing.id);
    QVERIFY(store->findSubscription(sub.id)->lastRefreshError.contains(
        QStringLiteral("有效节点")));

    store->removeSubscription(sub.id);
    store->save();
}

void GuiWiringTest::manualPasteImportAppendsInsteadOfReplacing()
{
    auto *store = m_window->findChild<ProfileStore *>();
    QVERIFY2(store != nullptr, "找不到 ProfileStore");
    const QString manualId = ProfileStore::manualSubscriptionId();

    Profile keep;
    keep.id = QStringLiteral("manual-keep-existing");
    keep.subscriptionId = manualId;
    keep.name = QStringLiteral("Existing manual node");
    keep.protocol = Protocol::Vless;
    keep.server = QStringLiteral("127.0.0.1");
    keep.port = 443;
    keep.credentialId = QStringLiteral("11111111-2222-3333-4444-555555555555");
    keep.supported = true;
    QVector<Profile> before = store->profilesOf(manualId);
    before.append(keep);
    store->replaceSubscription(manualId, before);
    QVERIFY(store->save());
    const QSet<QString> beforeIds = [&]() {
        QSet<QString> ids;
        for (const Profile &p : store->profilesOf(manualId))
            ids.insert(p.id);
        return ids;
    }();

    const QString uri = QStringLiteral(
        "vless://11111111-2222-3333-4444-555555555555@example.com:443"
        "?encryption=none&security=tls&sni=example.com#ManualTest");
    bool confirmed = false;
    QTimer dialogTimer;
    dialogTimer.setInterval(20);
    connect(&dialogTimer, &QTimer::timeout, &dialogTimer, [&]() {
        auto *modal = qobject_cast<M3::Dialog *>(QApplication::activeModalWidget());
        if (modal == nullptr)
            return;
        QLineEdit *edit = nullptr;
        for (QLineEdit *candidate : modal->findChildren<QLineEdit *>()) {
            if (candidate->isVisible()) {
                edit = candidate;
                break;
            }
        }
        if (edit == nullptr)
            return;
        edit->setText(uri);
        for (QPushButton *button : modal->findChildren<QPushButton *>()) {
            if (button->isVisible() && button->text().contains(QStringLiteral("确定"))) {
                button->click();
                confirmed = true;
                dialogTimer.stop();
                break;
            }
        }
    });
    dialogTimer.start();
    QVERIFY2(QMetaObject::invokeMethod(m_window, "onImportSubscriptionClicked",
                                       Qt::DirectConnection),
             "onImportSubscriptionClicked slot 无法调用");
    dialogTimer.stop();
    QVERIFY2(confirmed, "未自动确认导入对话框");

    const QVector<Profile> after = store->profilesOf(manualId);
    QSet<QString> afterIds;
    for (const Profile &p : after)
        afterIds.insert(p.id);
    QVERIFY2(beforeIds.contains(QStringLiteral("manual-keep-existing")),
             "test setup missing existing manual profile");
    QVERIFY2(afterIds.contains(QStringLiteral("manual-keep-existing")),
             "manual import must append instead of replacing existing manual nodes");
    QVERIFY2(after.size() > beforeIds.size(), "manual import did not add a node");

    QStringList addedIds;
    for (const Profile &p : after) {
        if (!beforeIds.contains(p.id))
            addedIds.append(p.id);
    }
    for (const QString &id : addedIds)
        store->removeProfile(id);
    store->removeProfile(QStringLiteral("manual-keep-existing"));
    store->save();
}

void GuiWiringTest::logMaxLinesSelectionRetainsLines()
{
    auto *dropdown = m_window->findChild<M3::Dropdown *>(
        QStringLiteral("logMaxLinesDropdown"));
    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("logSearch"));
    auto *view = m_window->findChild<QPlainTextEdit *>(QStringLiteral("logView"));
    auto *count = m_window->findChild<QLabel *>(QStringLiteral("logCount"));
    auto *clear = m_window->findChild<QPushButton *>(QStringLiteral("logClearButton"));
    QVERIFY(dropdown != nullptr);
    QVERIFY(search != nullptr);
    QVERIFY(view != nullptr);
    QVERIFY(count != nullptr);
    QVERIFY(clear != nullptr);

    clear->click();
    dropdown->setCurrentIndex(2);
    const QString marker = QStringLiteral("LOG_MARKER_KEEP_ME");
    AppLog::instance().info(marker);
    for (int i = 0; i < 5050; ++i)
        AppLog::instance().info(QStringLiteral("bulk log line %1").arg(i));
    QApplication::processEvents();
    QCOMPARE(view->document()->blockCount(), 5051);

    search->setText(marker);
    QApplication::processEvents();
    QVERIFY2(view->toPlainText().contains(marker),
             "20000-line mode must not truncate the backing log at 5000");
    QCOMPARE(count->text(), QStringLiteral("1/5051"));

    search->clear();
    dropdown->setCurrentIndex(1);
    clear->click();
    QApplication::processEvents();
}

QTEST_MAIN(GuiWiringTest)
#include "test_gui.moc"
