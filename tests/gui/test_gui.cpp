
#include "gui_fixtures.h"

#include "AppLog.h"
#include "BottomSheet.h"
#include "ConnectionController.h"
#include "MainWindow.h"
#include "MapPane.h"
#include "MapView.h"
#include "NodeEditorDialog.h"
#include "SettingsPage.h"
#include "SpeedSparkline.h"
#include "StatsPoller.h"
#include "Paths.h"
#include "ProfileStore.h"
#include "RoutingRule.h"
#include "RoutingRulesDialog.h"
#include "Settings.h"
#include "Subscription.h"
#include "SubscriptionDialog.h"
#include "Theme.h"
#include "ui/M3.h"

#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFontDatabase>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextDocument>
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
    void profileSearchFiltersAndUpdatesCount();
    void mapMarkerOnlyAppearsWhenConnected();
    void startClickDoesNotOptimisticallyReportConnected();
    void drawerOnlyOnMainPage();
    void drawerHeaderShowsNodeProtocolAndSpeed();
    void summaryRowHasFourBlocksInFixedOrder();
    void connectButtonFollowsThreeStates();
    void nodeBlockOpensQuickSwitchAndSwitchingUpdatesSummary();
    void settingsGroupsStayInSingleColumn();
    void settingsRowsHaveNoDeadGapOrTruncation();
    void sheetDetailRowsFollowSelection();
    void expandedShowsIpBarAndSpeedDetail();
    void ipBarOpensDetailAndBackReturns();
    void removingConnectedNodeConvergesUi();
    void disconnectClearsConnectionInsight();
    void collapsedLatencyAndCardSpeed();
    void mapRouteApi();
    void compactWindowKeepsSkeleton();

    void profileFilterChipsNarrowToSubscription();
    void logLevelFiltersAndAutoscrollToggle();
    void m3InputsClampBoundaries();
    void accentPaletteSwitchAndPersistence();
    void uiCopyHasNoEscapedPercentOrTypo();
    void expandedOverviewBadgeShowsStatus();
    void bottomSheetBindsLinkExitAndRuntime();
    void bottomSheetSpeedSamplingAndSummaryState();
    void profileQuickActionsAndBatchBar();
    void m3ExpressiveLibraryAndQuotaCard();
    void p0p2SettingsAndNodeEditor();
    void routingPageAndSubscriptionDialog();
    void captureScreenshotsWhenRequested();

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

    const int landPixels = countNear(img, QColor(0x44, 0x4e, 0x61), 10);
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
    QCOMPARE(sheet->x(), 80);
    QCOMPARE(sheet->y() + sheet->height(), pane->height());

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

    auto *summary = sheet->findChild<QLabel *>(QStringLiteral("sheetSummary"));
    auto *protocol = sheet->findChild<QLabel *>(QStringLiteral("sheetProtocol"));
    auto *speed = sheet->findChild<QLabel *>(QStringLiteral("sheetSpeed"));
    QVERIFY2(summary != nullptr, "抽屉里找不到 #sheetSummary（当前节点那一格）");
    QVERIFY2(protocol != nullptr, "抽屉里找不到 #sheetProtocol（协议那一格）");
    QVERIFY2(speed != nullptr, "抽屉里找不到 #sheetSpeed（速度那一格）");

    const int ySummary = summary->mapTo(sheet, QPoint(0, summary->height() / 2)).y();
    const int ySpeed = speed->mapTo(sheet, QPoint(0, speed->height() / 2)).y();
    auto *nodeBlock = sheet->findChild<QWidget *>(QStringLiteral("summaryNodeBlock"));
    auto *speedBlock = sheet->findChild<QWidget *>(QStringLiteral("summarySpeedBlock"));
    auto *summaryRow = sheet->findChild<QWidget *>(QStringLiteral("summaryRow"));
    auto *header = sheet->findChild<QWidget *>(QStringLiteral("sheetHeader"));
    auto *stack = sheet->findChild<QWidget *>(QStringLiteral("sheetStack"));
    QVERIFY2(qAbs(ySummary - ySpeed) <= 4,
             qPrintable(QStringLiteral("节点与速度不在同一行：y = %1 / %2"
                                       "（节点块 h=%3 y=%4，速度块 h=%5 y=%6，"
                                       "摘要行 h=%7，头部 h=%8，内容区可见=%9）")
                            .arg(ySummary).arg(ySpeed)
                            .arg(nodeBlock->height()).arg(nodeBlock->y())
                            .arg(speedBlock->height()).arg(speedBlock->y())
                            .arg(summaryRow->height()).arg(header->height())
                            .arg(stack->isVisible() ? 1 : 0)));

    for (QWidget *block : {nodeBlock, speedBlock}) {
        QVERIFY2(block->height() >= 64,
                 qPrintable(QStringLiteral("%1 只有 %2px 高，收起态内容会被压扁")
                                .arg(block->objectName()).arg(block->height())));
    }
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
    QVERIFY2(meta->text().contains(QStringLiteral("Trojan")),
             qPrintable(QStringLiteral("节点副行没写协议：%1").arg(meta->text())));
    QVERIFY2(summary->text().contains(QStringLiteral("东京")),
             qPrintable(QStringLiteral("节点名那格没跟着选中变化：%1").arg(summary->text())));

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

void GuiWiringTest::summaryRowHasFourBlocksInFixedOrder()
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
    auto *ipBlock = sheet->findChild<QWidget *>(QStringLiteral("summaryIpBlock"));
    auto *speedBlock = sheet->findChild<QWidget *>(QStringLiteral("summarySpeedBlock"));
    auto *actionBlock = sheet->findChild<QWidget *>(QStringLiteral("sheetActions"));
    QVERIFY2(nodeBlock != nullptr, "找不到 #summaryNodeBlock（节点/协议块）");
    QVERIFY2(ipBlock != nullptr, "找不到 #summaryIpBlock（连接 IP/地区块）");
    QVERIFY2(speedBlock != nullptr, "找不到 #summarySpeedBlock（速度块）");
    QVERIFY2(actionBlock != nullptr, "找不到 #sheetActions（连接控制块）");

    const QPoint nodeCenter = nodeBlock->mapTo(sheet, nodeBlock->rect().center());
    const QPoint ipCenter = ipBlock->mapTo(sheet, ipBlock->rect().center());
    const QPoint speedCenter = speedBlock->mapTo(sheet, speedBlock->rect().center());
    const QPoint actionCenter = actionBlock->mapTo(sheet, actionBlock->rect().center());

    QVERIFY2(qAbs(nodeCenter.y() - ipCenter.y()) <= 4
                 && qAbs(nodeCenter.y() - speedCenter.y()) <= 4
                 && qAbs(nodeCenter.y() - actionCenter.y()) <= 4,
             qPrintable(QStringLiteral("四块不在同一行：y = %1 / %2 / %3 / %4"
                                       "（块高 %5 / %6 / %7 / %8，摘要行高 %9，头部高 %10，"
                                       "抽屉高 %11，控制条可见 %12 高 %13）")
                            .arg(nodeCenter.y()).arg(ipCenter.y())
                            .arg(speedCenter.y()).arg(actionCenter.y())
                            .arg(nodeBlock->height()).arg(ipBlock->height())
                            .arg(speedBlock->height()).arg(actionBlock->height())
                            .arg(sheet->findChild<QWidget *>(QStringLiteral("summaryRow"))->height())
                            .arg(sheet->findChild<QWidget *>(QStringLiteral("sheetHeader"))->height())
                            .arg(sheet->height())
                            .arg(sheet->findChild<QWidget *>(QStringLiteral("sheetDockControls"))->isVisible() ? 1 : 0)
                            .arg(sheet->findChild<QWidget *>(QStringLiteral("sheetDockControls"))->height())));

    QVERIFY2(nodeCenter.x() < ipCenter.x(), "节点块必须在 IP 块左边");
    QVERIFY2(ipCenter.x() < speedCenter.x(), "IP 块必须在速度块左边");
    QVERIFY2(speedCenter.x() < actionCenter.x(), "速度块必须在连接按钮左边");

    for (QWidget *block : {nodeBlock, ipBlock, speedBlock, actionBlock})
        QVERIFY2(block->width() >= 100,
                 qPrintable(QStringLiteral("块 %1 只有 %2px 宽，四块相互挤压")
                                .arg(block->objectName()).arg(block->width())));
    QVERIFY(actionBlock->mapTo(sheet, QPoint(actionBlock->width(), 0)).x() <= sheet->width());

    m_window->resize(900, 800);
    QApplication::processEvents();
    const QPoint nodeNarrow = nodeBlock->mapTo(sheet, nodeBlock->rect().center());
    const QPoint ipNarrow = ipBlock->mapTo(sheet, ipBlock->rect().center());
    const QPoint speedNarrow = speedBlock->mapTo(sheet, speedBlock->rect().center());
    const QPoint actionNarrow = actionBlock->mapTo(sheet, actionBlock->rect().center());
    QVERIFY2(qAbs(nodeNarrow.y() - ipNarrow.y()) <= 4
                 && qAbs(nodeNarrow.y() - speedNarrow.y()) <= 4
                 && qAbs(nodeNarrow.y() - actionNarrow.y()) <= 4,
             "窗口变窄后四块换行了 —— 收起态必须始终是一行");
    QVERIFY(nodeNarrow.x() < ipNarrow.x() && ipNarrow.x() < speedNarrow.x()
            && speedNarrow.x() < actionNarrow.x());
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
    QCOMPARE(button->text(), QStringLiteral("连接中…"));
    QVERIFY2(!button->isEnabled(), "连接中按钮必须置灰，避免重复触发");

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

    for (int width : {900, 1500}) {
        m_window->resize(width, 800);
        QApplication::processEvents();
        int columnX = -1;
        for (QWidget *group : groups) {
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

    m_window->resize(1280, 800);
    QApplication::processEvents();

    nav->setCurrentRow(0);
    QApplication::processEvents();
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
    QCOMPARE(map->accentColor().name(), QStringLiteral("#5a9df5"));

    search->setText(QStringLiteral("东京"));
    QApplication::processEvents();
    QCOMPARE(countProfileRows(tree), 1);
    QVERIFY2(selectFirstProfileRow(tree), "东京过滤后找不到任何节点行");
    QApplication::processEvents();

    QTRY_VERIFY_WITH_TIMEOUT(map->contentOpacity() > 0.99, 3000);

    const QColor accent(0x5A, 0x9D, 0xF5);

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
    auto *sheet = m_window->findChild<BottomSheet *>();
    QVERIFY(nav != nullptr);
    QVERIFY(sheet != nullptr);

    nav->setCurrentRow(0);
    QApplication::processEvents();
    sheet->setSnap(BottomSheet::Snap::Half, /*animate=*/false);
    QApplication::processEvents();

    auto *summaryNodeBlock = sheet->findChild<QWidget *>(QStringLiteral("summaryNodeBlock"));
    auto *summaryIpBlock = sheet->findChild<QWidget *>(QStringLiteral("summaryIpBlock"));
    auto *summarySpeedBlock = sheet->findChild<QWidget *>(QStringLiteral("summarySpeedBlock"));
    auto *ipBar = sheet->findChild<QWidget *>(QStringLiteral("ipBar"));
    auto *infoCardSpeed = sheet->findChild<QWidget *>(QStringLiteral("infoCardSpeed"));
    auto *infoCardLocal = sheet->findChild<QWidget *>(QStringLiteral("infoCardLocal"));
    auto *infoCardLink = sheet->findChild<QWidget *>(QStringLiteral("infoCardLink"));
    auto *infoCardRouting = sheet->findChild<QWidget *>(QStringLiteral("infoCardRouting"));
    auto *bigSpark = sheet->findChild<QWidget *>(QStringLiteral("cardSpeedSparkline"));
    QVERIFY2(summaryNodeBlock != nullptr, "找不到 #summaryNodeBlock");
    QVERIFY2(summaryIpBlock != nullptr, "找不到 #summaryIpBlock");
    QVERIFY2(summarySpeedBlock != nullptr, "找不到 #summarySpeedBlock");
    QVERIFY2(ipBar != nullptr, "找不到 #ipBar（展开态大型 IP 栏）");
    QVERIFY2(infoCardSpeed != nullptr, "找不到 #infoCardSpeed");
    QVERIFY2(infoCardLocal != nullptr, "找不到 #infoCardLocal");
    QVERIFY2(infoCardLink != nullptr, "找不到 #infoCardLink");
    QVERIFY2(infoCardRouting != nullptr, "找不到 #infoCardRouting");
    QVERIFY2(bigSpark != nullptr, "详情页缺少大折线图 #cardSpeedSparkline");

    QVERIFY2(ipBar->isVisible(), "展开态大型 IP 栏必须可见");
    QVERIFY2(!summaryNodeBlock->isVisibleTo(sheet),
             "展开态摘要行仍然可见 —— 头部没有切到大型 IP 栏");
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

    const QPoint speedCenter = infoCardSpeed->mapTo(sheet, infoCardSpeed->rect().center());
    const QPoint localCenter = infoCardLocal->mapTo(sheet, infoCardLocal->rect().center());
    const QPoint linkCenter = infoCardLink->mapTo(sheet, infoCardLink->rect().center());
    const QPoint routingCenter = infoCardRouting->mapTo(sheet, infoCardRouting->rect().center());
    QVERIFY2(qAbs(linkCenter.y() - routingCenter.y()) <= 6,
             "链路卡与出口卡不在同一行");
    QVERIFY(routingCenter.x() > linkCenter.x());
    QVERIFY2(qAbs(speedCenter.y() - localCenter.y()) <= 6,
             "速率卡与本地入站卡不在同一行");
    QVERIFY(localCenter.x() > speedCenter.x());
    QVERIFY(speedCenter.y() > linkCenter.y());

    QStringList titles;
    for (QLabel *label : sheet->findChildren<QLabel *>(QStringLiteral("cardTitle")))
        titles << label->text();
    for (const QString &expected : {QStringLiteral("节点链路与安全参数"),
                                    QStringLiteral("出口网络与路由分流"),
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
    QVERIFY2(!collapse->isVisible(), "收起档仍显示收起按钮（四块布局会被挤）");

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
    QCOMPARE(sheet->x(), 80);
    QCOMPARE(sheet->y() + sheet->height(), pane->height());
    QVERIFY(pane->isMapVisible());

    nav->setCurrentRow(1);
    QApplication::processEvents();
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

    QVERIFY2(server->text().contains(QStringLiteral("***")),
             qPrintable(QStringLiteral("服务器没有默认掩码：%1").arg(server->text())));
    QCOMPARE(server->toolTip(), QStringLiteral("tk1.example.com"));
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

    QTest::mouseClick(server, Qt::LeftButton);
    QApplication::processEvents();
    QCOMPARE(server->text(), QStringLiteral("tk1.example.com"));
    QTest::mouseClick(server, Qt::LeftButton);
    QApplication::processEvents();
    QVERIFY(server->text().contains(QStringLiteral("***")));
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

    sheet->setInboundInfo(10808, 10801, true);
    QVERIFY(label("cardInboundSocks")->text().contains(QStringLiteral("10808")));
    QVERIFY(label("cardInboundHttp")->text().contains(QStringLiteral("10801")));
    QCOMPARE(label("cardListenScope")->text(), QStringLiteral("局域网 0.0.0.0"));
    sheet->setCoreRuntime(QStringLiteral("/usr/bin/xray"), QStringLiteral("v25.1.1"),
                          4242, QStringLiteral("00:01:23"), true);
    QVERIFY(label("cardCorePath")->text().contains(QStringLiteral("/usr/bin/xray")));
    QVERIFY(label("cardCorePath")->text().contains(QStringLiteral("v25.1.1")));
    QVERIFY(label("cardCoreRuntime")->text().contains(QStringLiteral("4242")));
    QVERIFY(label("cardCoreRuntime")->text().contains(QStringLiteral("00:01:23")));
    QVERIFY(label("cardProxyState")->text().contains(QStringLiteral("已接管")));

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
    m_window->resize(1280, 800);
    m_window->show();
    QApplication::processEvents();

    auto shoot = [&](const QString &name, const QString &suffix) {
        const QString path = dir.filePath(QStringLiteral("%1-%2.png").arg(name, suffix));
        QVERIFY2(m_window->grab().save(path),
                 qPrintable(QStringLiteral("截图保存失败：%1").arg(path)));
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

        nav->setCurrentRow(3);
        QApplication::processEvents();
        QTest::qWait(220);
        shoot(QStringLiteral("log"), suffix);

        nav->setCurrentRow(4);
        QApplication::processEvents();
        QTest::qWait(220);
        if (auto *scroll =
                m_window->findChild<QScrollArea *>(QStringLiteral("settingsScroll"))) {
            auto *bar = scroll->verticalScrollBar();
            bar->setValue(0);
            QApplication::processEvents();
            shoot(QStringLiteral("settings"), suffix);
            bar->setValue(bar->maximum() / 2);
            QApplication::processEvents();
            shoot(QStringLiteral("settings-mid"), suffix);
            bar->setValue(bar->maximum());
            QApplication::processEvents();
            shoot(QStringLiteral("settings-bottom"), suffix);
            bar->setValue(0);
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

QTEST_MAIN(GuiWiringTest)
#include "test_gui.moc"
