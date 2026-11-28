//
// tests/gui/test_gui.cpp —— GUI 回归测试（xraya_gui_tests 的唯一入口）
//
// ─────────────────────────────────────────────────────────────────────────────
// 为什么必须单独一个可执行目标，而不是并进 xraya_tests：
//   tests/unit/ 的入口是 QCoreApplication（见 tests/unit/test_main.cpp），
//   它**创建不了 QWidget**（Qt 在 QCoreApplication 下会直接 abort：
//   "QWidget: Cannot create a QWidget without QApplication"）。
//   所以凡是"窗口真的画出来没有""状态灯颜色对不对""地图显隐有没有跟着切页"
//   这类断言，过去只能写进 temp/verify_wiring.cpp 手工跑 ——
//   它不在 ctest 里，等于没有自动回归，T14/T15 验收里写"已验证"的那些项
//   实际是**人工点过**，而不是每次提交都会跑。
//
// 本文件把这些断言搬进 ctest，并额外补了三条 verify_wiring 当时靠肉眼确认的项：
//   · 资源（theme / map / icons）是否真的挂在测试目标上
//   · 强调色是否从 MainWindow 一路灌到 MapView（F7）
//   · 整窗 grab 是否真渲染出了内容（而不是一片纯色）
//
// 8 组断言：
//   ① 资源是否真的挂上了（QSS / 地图数据 / 图标）
//   ② 主窗口能构造 / show / grab（且 grab 出的是真内容）
//   ③ 状态灯：连接态 → running=true + 绿；断开 → running=false + 灰
//   ④ 地图显隐：showPage(0) 可见，showPage(1/2/3) 不可见
//   ⑤ 搜索过滤：节点页输入后 N/M 计数变化
//   ⑥ 标记状态：setMarkerActive(false) 后**转灰而非消失**（位置仍在）
//   ⑦ 点「连接」后不能乐观显示"已连接"
//   ⑧ **本轮新增**：页面架构 —— 抽屉只在主界面，其余三页是独立全屏页面
//
// 为什么第 ⑧ 组必须存在（这是本轮重构的核心不变量）：
//   重构前的 bug 是"所有界面都有那个抽屉"。如果只靠肉眼看截图，
//   以后任何人往 m_pageStack 里再加一页、或把某个页面塞回抽屉，
//   都不会有任何自动回归拦住它 —— 又会退回"每个界面都顶着一个抽屉"。
//   这条断言把"抽屉的父链只在页 0"钉死成结构约束，而不是视觉约定。
//
// 运行方式（必须 offscreen，否则无头环境连 X11 会直接失败）：
//   QT_QPA_PLATFORM=offscreen ./build/xraya_gui_tests
//   ctest --test-dir build -R xraya_gui_tests --output-on-failure
// 注：ctest 里由 CMakeLists 的 set_tests_properties 自动注入
//     QT_QPA_PLATFORM=offscreen，手工跑时才需要自己带上。
// ─────────────────────────────────────────────────────────────────────────────

#include "gui_fixtures.h"

#include "AppLog.h"
#include "BottomSheet.h"
#include "ConnectionController.h"
#include "MainWindow.h"
#include "MapPane.h"
#include "MapView.h"
#include "SettingsPage.h"
#include "StatsPoller.h"
#include "Paths.h"
#include "ProfileStore.h"
#include "Settings.h"
#include "Theme.h"

#include <QApplication>
#include <QColor>
#include <QElapsedTimer>
#include <QFile>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPixmap>
#include <QSet>
#include <QSettings>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QTreeWidgetItem>

#include <QtTest>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>

namespace {

// ---------------------------------------------------------------------------
// 像素断言辅助
// ---------------------------------------------------------------------------

// 颜色近似比较：抗锯齿 / 圆环描边会让中心像素偏离色值几个单位，
// 钉死精确相等会把断言变成"测试实现细节"。
bool colorNear(const QColor &a, const QColor &b, int tolerance = 40)
{
    return std::abs(a.red() - b.red()) <= tolerance
           && std::abs(a.green() - b.green()) <= tolerance
           && std::abs(a.blue() - b.blue()) <= tolerance;
}

// 整图里与目标色相近的像素数。
// 为什么不取一个固定坐标的像素：标记落点会随 centerOn() 的边界约束（clampPan）
// 微调几个像素，钉死坐标会让断言变成"标记在哪个像素"而不是"标记画出来了"。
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

// 控件中心像素（状态灯的 12×12 小图直接取中心即可）。
QColor centerPixel(QWidget *widget)
{
    const QImage img = widget->grab().toImage();
    if (img.isNull()) {
        return QColor();
    }
    return img.pixelColor(img.width() / 2, img.height() / 2);
}

// 节点页的树：只统计**二级项**（真正的节点行），不数订阅分组项。
//
// 为什么需要它：节点页从 QListWidget 改成了 QTreeWidget（两级分组），
// `list->count()` 这个"一行一个节点"的语义在树上不再成立 ——
// 树的 topLevelItemCount() 是**分组数**，把分组数当节点数会让所有计数断言
// 变成"测试自己算错了"，而不是"实现坏了"。所以统一走这个函数。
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

// 选中"第一条真正的节点行"（跳过订阅分组项）。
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

// 把 QWidget 的父子链上所有 QLabel/QLineEdit 的 objectName 打出来 —— 只在
// 断言失败时用：findChild 找不到控件时，光看 "nullptr" 无法定位是谁改了名字。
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

// ===========================================================================
// 测试夹具
// ===========================================================================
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
    // 本轮重构新增：抽屉只在主界面
    void drawerOnlyOnMainPage();
    // 抽屉折叠态：|当前节点|协议|当前速度(小折线图)|连接按钮|
    void drawerHeaderShowsNodeProtocolAndSpeed();
    // 抽屉概览四行（协议/地址/传输/内核）真的会变
    void sheetDetailRowsFollowSelection();
    // SPEC B10：删除正在连接的节点后界面收敛
    void removingConnectedNodeConvergesUi();

private:
    // —— 断言用的控件指针（initTestCase 里一次性取好）——
    MainWindow *m_window = nullptr;
    QString m_dumpAllNames;

    // QTemporaryDir 必须在 window 之前构造、之后析构：
    // 窗口构造期就会读 profiles.json、QSettings，路径一失效就全乱。
    std::unique_ptr<QTemporaryDir> m_tmp;
};

// ---------------------------------------------------------------------------
// 一次性准备：数据隔离 + 主题 + 建窗
// ---------------------------------------------------------------------------
void GuiWiringTest::initTestCase()
{
    // ① 数据隔离：绝不碰用户真实的 ~/.local/share/Xraya 与 ~/.config/Xraya。
    //    Paths::setOverrideRoot() 是项目约定的唯一重定向入口（CONTRACT §9.1）。
    m_tmp = std::make_unique<QTemporaryDir>();
    QVERIFY2(m_tmp->isValid(), "临时目录创建失败（磁盘满或无写权限），无法隔离数据目录");
    Paths::setOverrideRoot(m_tmp->path());

    AppLog::instance().setFileLoggingEnabled(false);
    AppLog::instance().clear();

    // ② QSettings 也重定向到临时目录。
    //    ⚠️ 顺序：必须在**任何** QSettings 对象构造之前设置默认格式与路径，
    //    而 Settings::instance() 内部就会构造 QSettings —— 所以这一步要抢在它前面。
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_tmp->path());

    Settings::instance().resetToDefaults();

    // ③ 夹具数据：1 个订阅 + 8 条节点（数量由 kFixtureProfileCount 单点定义）
    QVERIFY2(!XrayaGuiTest::writeProfilesJson(Paths::dataDir()).isEmpty(),
             "profiles.json 写入失败，后续所有计数断言都会失去意义");

    // ④ 端口用高位，避免与开发机上正在跑的代理/测试撞车；
    //    内核路径只是写进 QSettings，本文件除最后一条用例外都不会真的启动它。
    {
        QSettings qs;
        qs.setValue(QStringLiteral("net/socksPort"), 21808);
        qs.setValue(QStringLiteral("net/httpPort"), 21809);
        qs.setValue(QStringLiteral("core/path"), QStringLiteral("/usr/bin/xray"));
        qs.sync();
    }

    // ⑤ 主题必须在**创建任何 QWidget 之前**应用：
    //    Theme::apply() 里 setStyleSheet() 只对之后创建的控件生效。
    QApplication::setApplicationName(QStringLiteral("Xraya"));
    Theme::apply(*qApp);

    // ⑥ 建窗。1280×800 是 verify_wiring 用过的尺寸，像素断言的余量按它算过。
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
    // m_tmp 由 unique_ptr 自动清理（Qt 会连同 profiles.json 一起删掉）。
}

// ---------------------------------------------------------------------------
// ① 资源是否真的挂到了测试目标上
//
// 这条断言是"GUI 测试可信"的前提：CMakeLists 若忘了给 xraya_gui_tests 挂
// qt_add_resources，窗口照样能构造、grab 也不为空 —— 只是样式和图标全是空的。
// 那种"绿得毫无意义"的测试比没有测试更危险，所以先钉死资源。
// ---------------------------------------------------------------------------
void GuiWiringTest::resourcesAreMounted()
{
    // 主题 QSS：窗口样式、状态灯色值（#3DDC97 等）全部来自它。
    QFile qss(QStringLiteral(":/theme/app.qss"));
    QVERIFY2(qss.open(QIODevice::ReadOnly | QIODevice::Text),
             ":/theme/app.qss 打不开 —— CMakeLists 没有给 xraya_gui_tests 挂 theme 资源");
    const QString sheet = QString::fromUtf8(qss.readAll());
    qss.close();
    QVERIFY(sheet.contains(QStringLiteral("QLabel#statusDot")));
    QVERIFY(sheet.contains(QStringLiteral("#3DDC97")));   // 连接态绿灯的色值来源

    // 地图数据：没有它 MapView 只画网格和空白海面，标记断言会"碰巧通过"。
    QFile map(QStringLiteral(":/map/world.json"));
    QVERIFY2(map.open(QIODevice::ReadOnly),
             ":/map/world.json 打不开 —— CMakeLists 没有给 xraya_gui_tests 挂 mapdata 资源");
    const QByteArray mapJson = map.readAll();
    map.close();
    QVERIFY(mapJson.contains("\"points\""));

    // 图标：侧栏四个导航项都靠它，资源缺失时 QIcon 是 null（不崩，但界面空白）。
    const QStringList icons = {
        QStringLiteral(":/icons/map.svg"),    QStringLiteral(":/icons/nodes.svg"),
        QStringLiteral(":/icons/log.svg"),    QStringLiteral(":/icons/settings.svg"),
        QStringLiteral(":/icons/power.svg"),  QStringLiteral(":/icons/close.svg"),
    };
    for (const QString &path : icons) {
        QVERIFY2(!QIcon(path).isNull(),
                 qPrintable(QStringLiteral("图标资源缺失：%1").arg(path)));
    }

    // Theme::apply() 的 QSS 必须已经落在 qApp 上（否则 QSS 一条都没生效）。
    QVERIFY(!qApp->styleSheet().isEmpty());
}

// ---------------------------------------------------------------------------
// ② 主窗口：能构造、能 show、grab 出来的是**真内容**
//
// 只断言 "pixmap.isNull() == false" 是不够的：一个全透明的窗口也能通过。
// 所以这里同时统计"整窗出现的颜色种类"与"地图陆地色像素数"——
// 只有真的完成了一次 paintEvent 合成，才会同时出现这两种东西。
// ---------------------------------------------------------------------------
void GuiWiringTest::mainWindowConstructsShowsAndGrabs()
{
    QVERIFY(m_window != nullptr);
    QVERIFY(m_window->isVisible());

    const QPixmap shot = m_window->grab();
    QVERIFY2(!shot.isNull(), "MainWindow::grab() 返回空 pixmap");
    QCOMPARE(shot.size(), QSize(1280, 800));

    const QImage img = shot.toImage();

    // 颜色种类：全窗只有一两种颜色说明"什么都没画出来"（典型是布局没生效）。
    QSet<QRgb> distinct;
    for (int y = 0; y < img.height(); y += 4) {
        for (int x = 0; x < img.width(); x += 4) {
            distinct.insert(img.pixel(x, y));
        }
    }
    QVERIFY2(distinct.size() > 32,
             qPrintable(QStringLiteral("整窗只有 %1 种颜色，说明界面没有真正渲染")
                            .arg(distinct.size())));

    // 陆地填充色：证明 :/map/world.json 被解析并画了出来。
    //
    // ⚠️ 这个色值来自 src/MapView.cpp 的陆地填充，是**样式层**的数据。
    //   2026-11-28 配色改了两轮，陆地从 #2B3C4F → #3A3562（紫）→ #444E61（冷蓝）：
    //     第一轮把色相统一到强调色 246°，用户看后反馈"配色统一了但怪怪的"；
    //     第二轮回到低饱和冷蓝（H≈219°）并提一档明度 —— 因为实测整窗 98% 以上的
    //     像素亮度低于 0.05，在那么暗的底子上色相差 27° 人眼分辨不出来，
    //     能做层次的只有亮度。
    //   这里跟着改是**事实同步**，不是放宽断言：判据仍是"按陆地色取到足够多像素"，
    //   漏改的表现是这条测试变红（正确的失败），而不是静默通过。
    //   实测：按 #444E61 容差 10 命中 168216 像素；旧色 #3A3562 只剩 257 个。
    const int landPixels = countNear(img, QColor(0x44, 0x4e, 0x61), 10);
    QVERIFY2(landPixels > 500,
             qPrintable(QStringLiteral("陆地色像素只有 %1 个（预期 >500），地图数据可能没画上")
                            .arg(landPixels)));
}

// ---------------------------------------------------------------------------
// ③ 侧栏状态灯
//
// 断言"可见状态"而不是"内部布尔值"：verify_wiring 当时只看了 property，
// 而用户能看到的其实是 QSS 上色后的像素。两样都断言才算真验证。
//
// ⚠️ setRunningState(bool) 是 private 且**不是槽**，测试侧无法直接调用
//    （要调它就得改 src/MainWindow.h 加 friend，那属于别人的写权限）。
//    这里改走它的唯一真实调用点 onConnectionStateChanged()（private slot，
//    QMetaObject::invokeMethod 可达），这也是生产代码里状态灯唯一的驱动路径。
// ---------------------------------------------------------------------------
void GuiWiringTest::statusDotFollowsConnectionState()
{
    auto *dot = m_window->findChild<QLabel *>(QStringLiteral("statusDot"));
    QVERIFY2(dot != nullptr,
             qPrintable(QStringLiteral("找不到 statusDot。现有 objectName：%1").arg(m_dumpAllNames)));
    auto *statusText = m_window->findChild<QLabel *>(QStringLiteral("statusText"));
    QVERIFY2(statusText != nullptr, qPrintable(m_dumpAllNames));

    // —— 连接态：running 属性为 true，灯变绿 ——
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

    // —— 断开态：running 属性为 false，灯变灰 ——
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
    // 负向断言：断开后不能还是绿的（否则"绿点常亮"这种回归会被放过）
    QVERIFY(!colorNear(gray, QColor(0x3D, 0xDC, 0x97), 30));
}

// ---------------------------------------------------------------------------
// ④ 地图显隐：只在「概览（第 0 页）」显示
//
// 切页路径用侧栏 navList 的 setCurrentRow()，这是**真实用户路径**
// （currentRowChanged → onNavChanged → showPage）。
// 不直接 invokeMethod("showPage")：它虽然存在，但声明在 private 里、
// 不是槽，反射调用会失败 —— verify_wiring 里那一行其实一直是空转的
// （它没检查返回值，且窗口本来就停在第 0 页，所以看起来"通过了"）。
// ---------------------------------------------------------------------------
void GuiWiringTest::mapVisibilityFollowsPageSwitch()
{
    auto *nav = m_window->findChild<QListWidget *>(QStringLiteral("navList"));
    QVERIFY2(nav != nullptr, qPrintable(m_dumpAllNames));
    auto *pane = m_window->findChild<MapPane *>();
    QVERIFY2(pane != nullptr, "找不到 MapPane");

    // 第 0 页（概览 / 主界面）：地图可见
    nav->setCurrentRow(0);
    QApplication::processEvents();
    QVERIFY2(pane->isMapVisible(), "概览页地图应当可见");

    // 第 1/2/3 页（节点 / 日志 / 设置）：地图淡出
    for (int page : {1, 2, 3}) {
        nav->setCurrentRow(page);
        QApplication::processEvents();
        QVERIFY2(!pane->isMapVisible(),
                 qPrintable(QStringLiteral("切到第 %1 页后地图应当不可见").arg(page)));
    }

    // 回到第 0 页应当恢复（这条防的是"切出去回不来"的半吊子实现）
    nav->setCurrentRow(0);
    QApplication::processEvents();
    QVERIFY2(pane->isMapVisible(), "切回概览页后地图应当恢复可见");
}

// ---------------------------------------------------------------------------
// ⑧ 页面架构：抽屉**只在主界面**，其余三页是独立全屏页面（本轮重构的核心）
//
// 重构前的 bug：四页内容全塞在抽屉里，切到任何界面都还是那块抽屉
// （用户的原话："怎么所有界面都有那个抽屉"）。
// 重构后的结构约束（MainWindow::buildUi）：
//   QStackedWidget m_pageStack
//     ├ [页0] MapPane        ← 地图 + BottomSheet（抽屉只属于这一页）
//     ├ [页1] ProfilesPage   ← 整页
//     ├ [页2] LogPage        ← 整页
//     └ [页3] SettingsPage   ← 整页
//
// 这条断言分三层验证，缺一层都会被"看起来通过了"骗过去：
//   ① 结构层：BottomSheet 是页 0（MapPane）的后代，**不是**页 1/2/3 的后代；
//   ② 可见层：切到页 1/2/3 时 sheet->isVisible() == false（父链不可见）；
//      这一项不能只判 geometry —— 切走的页面几何还在，只是不显示；
//   ③ 反向层：每一页自己的关键控件在它自己那一页里（防止"页面建好了但
//      没 addWidget 进 m_pageStack"，那种情况下页面尺寸是 100x30、
//      用户看到的是空白页，而其它断言仍然是绿的）。
// ---------------------------------------------------------------------------
void GuiWiringTest::drawerOnlyOnMainPage()
{
    auto *nav = m_window->findChild<QListWidget *>(QStringLiteral("navList"));
    auto *sheet = m_window->findChild<BottomSheet *>();
    auto *pane = m_window->findChild<MapPane *>();
    QVERIFY2(nav != nullptr, qPrintable(m_dumpAllNames));
    QVERIFY2(sheet != nullptr, "找不到 BottomSheet —— 抽屉不能消失（它是主界面的核心交互）");
    QVERIFY2(pane != nullptr, "找不到 MapPane");

    // ---- ① 结构层：抽屉的祖先链上，MapPane 必须在 stack 的页 0 ----
    QWidget *ancestor = sheet->parentWidget();
    while (ancestor && ancestor->objectName() != QStringLiteral("pageStack"))
        ancestor = ancestor->parentWidget();
    QVERIFY2(ancestor != nullptr, "抽屉的祖先链上没有 pageStack —— 页面栈结构被改坏了");
    auto *stack = qobject_cast<QStackedWidget *>(ancestor);
    QVERIFY2(stack != nullptr, "pageStack 不是 QStackedWidget");
    QCOMPARE(stack->count(), 4);   // 主界面 + 节点 + 日志 + 设置
    QVERIFY2(stack->widget(0) == pane,
             "页 0 必须是 MapPane —— 抽屉的宿主页面只能是主界面");

    // 反向：抽屉不在页 1/2/3 的子树里（这是"抽屉只在主界面"的结构证据）
    for (int page : {1, 2, 3}) {
        QWidget *w = stack->widget(page);
        QVERIFY2(w != nullptr, qPrintable(QStringLiteral("页 %1 是空的").arg(page)));
        QVERIFY2(w->findChild<BottomSheet *>() == nullptr,
                 qPrintable(QStringLiteral("页 %1 里居然有 BottomSheet —— 抽屉又跑出主界面了")
                                .arg(page)));
    }

    // ---- ② 可见层：逐页切换看抽屉的在屏状态 ----
    nav->setCurrentRow(0);
    QApplication::processEvents();
    QVERIFY2(stack->currentIndex() == 0, "选中主界面后 pageStack 应停在页 0");
    QVERIFY2(sheet->isVisible(), "主界面上抽屉必须可见（它是地图详情的入口）");
    // 抽屉贴底 + 左侧让位侧栏（64 = 64 + 0 + 0），这条顺带钉住 F4 的几何不变量。
    // 本轮变更：侧栏改为"浮层但贴左侧边"，左缝与间距都归零，让位量从 88 降到 64。
    QCOMPARE(sheet->x(), 64);
    QCOMPARE(sheet->y() + sheet->height(), pane->height());

    for (int page : {1, 2, 3}) {
        nav->setCurrentRow(page);
        QApplication::processEvents();
        QCOMPARE(stack->currentIndex(), page);
        QVERIFY2(!sheet->isVisible(),
                 qPrintable(QStringLiteral("切到第 %1 页后抽屉仍然可见 —— 又回到"
                                           "「所有界面都有抽屉」了").arg(page)));
    }

    // 回到主界面：抽屉必须回来（防"切出去回不来"）
    nav->setCurrentRow(0);
    QApplication::processEvents();
    QVERIFY2(sheet->isVisible(), "切回主界面后抽屉应当恢复可见");

    // ---- ③ 反向层：每一页的关键控件确实在它自己那一页里 ----
    // 节点页：搜索框 / 列表
    nav->setCurrentRow(1);
    QApplication::processEvents();
    auto *profilesPage = stack->widget(1);
    QVERIFY2(profilesPage->findChild<QLineEdit *>(QStringLiteral("profileSearch")) != nullptr,
             "页 1（节点）里找不到 #profileSearch —— 页面没被真正挂进 pageStack？");
    QVERIFY2(profilesPage->findChild<QTreeWidget *>(QStringLiteral("profileTree")) != nullptr,
             "页 1（节点）里找不到 #profileTree —— 节点页已改成两级分组树，"
             "旧的扁平 #profileList 不再存在");

    // 日志页：日志视图在页 2
    nav->setCurrentRow(2);
    QApplication::processEvents();
    auto *logPage = stack->widget(2);
    QVERIFY2(logPage->findChild<QWidget *>(QStringLiteral("logView")) != nullptr,
             "页 2（日志）里找不到 #logView");

    // 设置页：SettingsPage 本体在页 3
    nav->setCurrentRow(3);
    QApplication::processEvents();
    auto *settingsPage = stack->widget(3);
    QVERIFY2(settingsPage->findChild<SettingsPage *>() != nullptr,
             "页 3（设置）里找不到 SettingsPage");

    // 收尾：回到主界面，避免影响后续用例（后面的像素断言假设当前是地图页）
    nav->setCurrentRow(0);
    QApplication::processEvents();
}

// ---------------------------------------------------------------------------
// ⑨ 抽屉折叠态的四格排布
//
// 用户指定的形状（2026-11-28）：
//   |当前节点 | 协议 | 当前速度(小折线图) | 连接按钮|
//
// 这条用例钉住三件事：
//   ① 三格控件都存在且**按这个顺序**排在同一行（不是散在别处）；
//   ② 选节点时"协议"那一格真的显示协议名（不是永远一个 "—"）；
//   ③ 没有真实速率时速度格显示 "—"、折线图画平底纹，**绝不显示 "0 B/s"**
//      或伪造曲线 —— 假数据比空着更糟，用户会把它读成真实速率。
// ---------------------------------------------------------------------------
void GuiWiringTest::drawerHeaderShowsNodeProtocolAndSpeed()
{
    auto *nav = m_window->findChild<QListWidget *>(QStringLiteral("navList"));
    auto *sheet = m_window->findChild<BottomSheet *>();
    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    auto *tree = m_window->findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY(sheet != nullptr);
    QVERIFY(nav != nullptr);
    QVERIFY(search != nullptr);
    QVERIFY(tree != nullptr);

    nav->setCurrentRow(0);
    QApplication::processEvents();

    // ---- ① 三格都存在，且横向顺序是 节点 → 协议 → 速度 ----
    auto *summary = sheet->findChild<QLabel *>(QStringLiteral("sheetSummary"));
    auto *protocol = sheet->findChild<QLabel *>(QStringLiteral("sheetProtocol"));
    auto *speed = sheet->findChild<QLabel *>(QStringLiteral("sheetSpeed"));
    QVERIFY2(summary != nullptr, "抽屉里找不到 #sheetSummary（当前节点那一格）");
    QVERIFY2(protocol != nullptr, "抽屉里找不到 #sheetProtocol（协议那一格）");
    QVERIFY2(speed != nullptr, "抽屉里找不到 #sheetSpeed（速度那一格）");

    // 折叠态（96px）下三格必须在同一行内 —— 用 y 中心判断，
    // 不比较 x 的绝对值（那会变成断言具体像素排版）。
    const int ySummary = summary->mapTo(sheet, QPoint(0, summary->height() / 2)).y();
    const int yProtocol = protocol->mapTo(sheet, QPoint(0, protocol->height() / 2)).y();
    const int ySpeed = speed->mapTo(sheet, QPoint(0, speed->height() / 2)).y();
    QVERIFY2(qAbs(ySummary - yProtocol) <= 4 && qAbs(ySummary - ySpeed) <= 4,
             qPrintable(QStringLiteral("三格不在同一行：y = %1 / %2 / %3")
                            .arg(ySummary).arg(yProtocol).arg(ySpeed)));

    const int xSummary = summary->mapTo(sheet, QPoint(0, 0)).x();
    const int xProtocol = protocol->mapTo(sheet, QPoint(0, 0)).x();
    const int xSpeed = speed->mapTo(sheet, QPoint(0, 0)).x();
    QVERIFY2(xSummary < xProtocol,
             qPrintable(QStringLiteral("节点名应在协议左边：x = %1 / %2").arg(xSummary).arg(xProtocol)));
    QVERIFY2(xProtocol < xSpeed,
             qPrintable(QStringLiteral("协议应在速度左边：x = %1 / %2").arg(xProtocol).arg(xSpeed)));

    // ---- ② 选一个节点：协议那格要真的变成协议名 ----
    search->setText(QStringLiteral("东京"));
    QApplication::processEvents();
    QVERIFY2(selectFirstProfileRow(tree), "东京过滤后找不到可选的节点行");
    QApplication::processEvents();

    QCOMPARE(protocol->text(), QStringLiteral("Trojan"));
    QVERIFY2(summary->text().contains(QStringLiteral("东京")),
             qPrintable(QStringLiteral("节点名那格没跟着选中变化：%1").arg(summary->text())));

    // ---- ③ 速度：没有数据源时必须显示 "—"，不能是假的 "0 B/s" ----
    QCOMPARE(speed->text(), QStringLiteral("—"));
    QVERIFY2(!speed->text().contains(QStringLiteral("0 B/s")),
             "速度格显示了 B/s 数字 —— 目前没有真实速率数据源，"
             "任何具体数字都是编出来的");


    // 折线图控件必须在（用户要求这一格有图），且此刻**没有样本**。
    auto *spark = sheet->findChild<QWidget *>(QStringLiteral("speedSparkline"));
    QVERIFY2(spark != nullptr, "抽屉里找不到 #speedSparkline（速度折线图那一格）");
    // 负向：没样本时它不该画任何强调色/曲线像素，只有一条中性平底纹。
    // 取整块控件的像素，断言"没有彩色像素"比断言具体颜色更稳。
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

    // ---- ③b 显示层防线：**0 值一律不显示成数字** ----
    //
    // （放在折线图"无样本"断言之后：那一条要求此刻确实还没有样本。）
    //
    // 背景（QA 2026-11-28 实测）：Xray 的 traffic 计数器要等 TCP 连接
    // **关闭**才结算一次，传输期间读数恒为 0。所以"正在下载"和"真的没流量"
    // 在数据上完全一样。我们没有能力区分时，不能替用户断言"速率是 0"。
    //
    // 注意判据是"读到 0 就不显示数字"，**不是**"连续 N 帧为 0 才降级"：
    // 按 QA 的实测，这个数据源在传输期间给的就是旧值 0，0 从来不是可信答案，
    // 所以不存在"连续几帧之后才该降级"这种阈值问题。
    // 走 StatsPoller::sampled 的公开信号（不依赖真内核）。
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

    // 负向对照：有真实非零样本时必须显示数字（防线不能把所有值都吃掉）
    QVERIFY(QMetaObject::invokeMethod(stats, "sampled", Qt::DirectConnection,
                                      Q_ARG(qint64, 0), Q_ARG(qint64, 12345),
                                      Q_ARG(bool, false)));
    QApplication::processEvents();
    QVERIFY2(speed->text() != QStringLiteral("—"),
             "喂了非零样本速度格仍是 — —— 防线把真实数据也吞了");

    search->clear();
    QApplication::processEvents();
}

// ---------------------------------------------------------------------------
// ⑤ 节点页搜索：N/M 计数随输入变化
// ---------------------------------------------------------------------------
void GuiWiringTest::profileSearchFiltersAndUpdatesCount()
{
    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    auto *count = m_window->findChild<QLabel *>(QStringLiteral("profileCount"));
    auto *tree = m_window->findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY2(search != nullptr, qPrintable(m_dumpAllNames));
    QVERIFY2(count != nullptr, qPrintable(m_dumpAllNames));
    QVERIFY2(tree != nullptr, qPrintable(m_dumpAllNames));

    const int total = XrayaGuiTest::kFixtureProfileCount;

    // 初始：全部命中
    const QString all = QStringLiteral("%1/%1").arg(total);
    QCOMPARE(count->text(), all);
    QCOMPARE(countProfileRows(tree), total);

    // 搜「香港」：3 条名称命中 + 1 条「香港 TUIC」= 4 条
    search->setText(QStringLiteral("香港"));
    QApplication::processEvents();
    QCOMPARE(count->text(), QStringLiteral("4/%1").arg(total));
    QCOMPARE(countProfileRows(tree), 4);

    // 负向：搜一个不可能命中的串 → 0/N，而不是"保持原样"
    search->setText(QStringLiteral("连不上的关键字"));
    QApplication::processEvents();
    QCOMPARE(count->text(), QStringLiteral("0/%1").arg(total));
    QCOMPARE(countProfileRows(tree), 0);

    // 清空 → 恢复全量（防止"过滤时顺手删数据"这类回归）
    search->clear();
    QApplication::processEvents();
    QCOMPARE(count->text(), all);
    QCOMPARE(countProfileRows(tree), total);

    // 也支持按 server 搜（过滤不只匹配名称，实现里 name/server 都可命中）
    search->setText(QStringLiteral("hk1.example.com"));
    QApplication::processEvents();
    QCOMPARE(countProfileRows(tree), 1);
    search->clear();
    QApplication::processEvents();
    QCOMPARE(countProfileRows(tree), total);
}

// ---------------------------------------------------------------------------
// ⑥ 地图标记：**只有已连接才画**，未连接连灰点都不许有
//
// 用户反馈：「现在地图没有连接的时候仍然会显示一个定位点」。
// 旧实现是"断开后转灰、位置留着"，观感上是"还没连，地图上就已经标着一个国家"，
// 容易被读成"已经连上了这台机器"。现在的契约是二元的：
//   · 已连接 → 强调色圆点 + 光晕（像素 > 0）
//   · 未连接 → 整段不画（强调色像素 == 0，灰点像素 == 0）
// 且"选节点"这个动作本身**不能**让点出现（那正是用户看到的那一幕）。
// ---------------------------------------------------------------------------
void GuiWiringTest::mapMarkerOnlyAppearsWhenConnected()
{
    auto *nav = m_window->findChild<QListWidget *>(QStringLiteral("navList"));
    auto *map = m_window->findChild<MapView *>();
    auto *pane = m_window->findChild<MapPane *>();
    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    auto *tree = m_window->findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY(map != nullptr);
    QVERIFY(nav != nullptr);
    QVERIFY(pane != nullptr);
    QVERIFY(search != nullptr);
    QVERIFY(tree != nullptr);

    // 先确保处在"未连接"：用例顺序不该决定这条断言的前提。
    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Disconnected))));
    QApplication::processEvents();

    // 先切回地图页：地图被淡出到 opacity=0 时 grab 出来是空的，
    // 像素断言会变成"随机失败"（这条是 verify_wiring 没意识到的坑）。
    nav->setCurrentRow(0);
    QApplication::processEvents();
    QVERIFY(pane->isMapVisible());

    // 强调色显式设成 #5A9DF5：默认值取决于 QSettings（用户可能改过），
    // 把它钉死，像素断言才有确定的目标色。
    // 顺带验证 F7「换色一路灌到地图」——地图是自绘的，不走 QSS。
    m_window->setAccentColor(QStringLiteral("#5A9DF5"));
    QCOMPARE(map->accentColor().name(), QStringLiteral("#5a9df5"));

    // 选中「东京 01」：guessLocation() 认得它 —— 但**未连接时不该出现任何点**
    search->setText(QStringLiteral("东京"));
    QApplication::processEvents();
    QCOMPARE(countProfileRows(tree), 1);
    QVERIFY2(selectFirstProfileRow(tree), "东京过滤后找不到任何节点行");
    QApplication::processEvents();

    // 等淡入动画（180ms）与 restoreMapOpacityAfterFadeIn 的 220ms 补偿跑完，
    // 否则 contentOpacity 还停在 0.x，蓝点像素会被 alpha 混成别的颜色。
    QTRY_VERIFY_WITH_TIMEOUT(map->contentOpacity() > 0.99, 3000);

    const QColor accent(0x5A, 0x9D, 0xF5);


    // —— 未连接：选完节点，地图上什么都不许有 ——
    QCOMPARE(map->markerActive(), false);
    {
        const QImage idleImg = map->grab().toImage();
        const int accentIdle = countNear(idleImg, accent, 30);
        QVERIFY2(accentIdle == 0,
                 qPrintable(QStringLiteral("未连接时地图上就有强调色定位点（%1 像素）——"
                                           "用户报的『没连接还显示一个定位点』复现了")
                                .arg(accentIdle)));

        // ⚠️ 这里**不再**"全图扫灰色"（2026-11-28 修）。
        //
        // 原写法：countNear(img, #6E7382, 12) == 0。
        // 它在旧配色下成立（海岸线是紫的，抗锯齿过渡带扫不到这个灰）；
        // 换成冷蓝配色后，海岸线 #5E7091 与填充 #444E61 之间的**抗锯齿
        // 过渡带必然**扫过 #6E7382±12 —— 实测纯地图（无任何标记）就有
        // 约 2600 个像素命中。
        //
        // 所以那条断言测的已经不再是"标记有没有残留"，而是"配色里有没有
        // 某个中间色恰好落进这个窗口"。判据失效，不是回归。
        //
        // 换成不依赖颜色的结构性判据：
        //   · markerActive()==false —— 绘制侧据此**整段不画**（MapView.cpp
        //     的 if (m_markerActive && ...)）；
        //   · 无强调色像素 —— 证明没有按"已连接"样式画出来。
        // 两条足以证明"没画点"，且以后改多少次配色都不会假红。
        QVERIFY2(!map->markerActive(),
                 "未连接时标记状态位必须为 false（绘制侧据此整段不画）");
    }

    // —— 连接态：标记是强调色圆点 ——
    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Connected))));
    QApplication::processEvents();
    QCOMPARE(map->markerActive(), true);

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

    // —— 断开态：点必须消失（不是转灰）——
    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Disconnected))));
    QApplication::processEvents();
    QCOMPARE(map->markerActive(), false);

    const QImage inactiveImg = map->grab().toImage();
    const int blueInactive = countNear(inactiveImg, accent, 30);
    const int grayInactive = countNear(inactiveImg, QColor(0x6E, 0x73, 0x82), 12);

    QVERIFY2(blueInactive == 0,
             qPrintable(QStringLiteral("断开后仍有强调色像素（%1 个），定位点没有被撤掉")
                            .arg(blueInactive)));
    QVERIFY2(grayInactive == 0,
             qPrintable(QStringLiteral("断开后地图上还留着灰点（%1 像素）——"
                                       "契约是未连接整段不画")
                            .arg(grayInactive)));

    // —— 失败态同样不该留点 ——
    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Connected))));
    QApplication::processEvents();
    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Failed))));
    QApplication::processEvents();
    QCOMPARE(countNear(map->grab().toImage(), accent, 30), 0);

    // 收尾：清掉搜索词，避免影响后续用例
    search->clear();
    QApplication::processEvents();

    // 状态也归位成"已停止"：这条用例最后一步是 Failed，
    // 而后面 startClickDoesNotOptimisticallyReportConnected 的第一句断言
    // 就是状态文案 == "已停止"。用例顺序不该决定它的前提。
    QVERIFY(QMetaObject::invokeMethod(
        m_window, "onConnectionStateChanged", Qt::DirectConnection,
        Q_ARG(int, static_cast<int>(ConnectionController::State::Disconnected))));
    QApplication::processEvents();
}

// ---------------------------------------------------------------------------
// ⑦ 点「连接」后**不能**乐观显示"已连接"（T15 的核心缺陷回归）
//
// 这条需要真实内核（/usr/bin/xray）：onStartClicked() 会进入 Connecting 并
// 异步拉起进程。环境里没有内核时按项目约定 QSKIP 并在 tests/README.md 登记，
// 绝不把"没跑"伪装成"通过"。
// ---------------------------------------------------------------------------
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

    // 先选一个内核支持的节点（东京 01 = trojan）
    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    QVERIFY(search != nullptr);
    search->setText(QStringLiteral("东京"));
    QApplication::processEvents();
    QVERIFY(countProfileRows(tree) > 0);
    QVERIFY(selectFirstProfileRow(tree));
    QApplication::processEvents();

    QCOMPARE(statusText->text(), QStringLiteral("已停止"));

    QVERIFY(QMetaObject::invokeMethod(m_window, "onStartClicked", Qt::DirectConnection));

    // ⚠️ 刻意**不跑事件循环**：要的就是 onStartClicked 返回那一刻的界面状态。
    //    乐观置位的 bug 正是在这一刻就把文案写成"已连接"。
    const QString immediate = statusText->text();
    QVERIFY2(immediate != QStringLiteral("已连接"),
             "点连接后立刻显示『已连接』—— 存在乐观置位（内核还没起来就宣布成功）");
    QCOMPARE(immediate, QStringLiteral("连接中…"));
    QCOMPARE(dot->property("running").toBool(), false);

    // 收尾：停掉可能已经起来的内核进程（SPEC B12 不允许残留）
    QVERIFY(QMetaObject::invokeMethod(m_window, "onStopClicked", Qt::DirectConnection));
    QApplication::processEvents();

    search->clear();
    QApplication::processEvents();
}

// ---------------------------------------------------------------------------
// ⑩ 抽屉概览四行真的会变（SPEC 缺陷 ② 的回归）
//
// 这四行曾经是**四个永久横杠**：`buildSheetOverview()` 里用字面量 "—"
// 造出来，全库再无 setText，也没有成员指针指向它们。用户报"抽屉消息太少"、
// QA 报缺陷 ②，指的都是这里。
//
// 断言四件事：
//   ① 未选节点时是中性文案（不是空白、也不是上个节点的残留）；
//   ② 选中节点后 协议 / 地址 / 传输 三行都变成真实值；
//   ③ 地址那行必须是 host:port 的形态（不是只有 host）；
//   ④ 换一个节点，值跟着换（防"只在第一次生效"）。
// ---------------------------------------------------------------------------
void GuiWiringTest::sheetDetailRowsFollowSelection()
{
    auto *sheet = m_window->findChild<BottomSheet *>();
    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    auto *tree = m_window->findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY(sheet != nullptr);
    QVERIFY(search != nullptr);
    QVERIFY(tree != nullptr);

    // 概览四行的值标签：objectName 都是 infoValue，靠顺序区分。
    // 依次是 协议 / 地址 / 传输 / 内核 —— 与 buildSheetOverview() 的构造顺序一致。
    const QList<QLabel *> values = sheet->findChildren<QLabel *>(QStringLiteral("infoValue"));
    QVERIFY2(values.size() >= 4,
             qPrintable(QStringLiteral("抽屉概览只有 %1 个 #infoValue，预期 4 个")
                            .arg(values.size())));
    QLabel *protocol = values.at(0);
    QLabel *address = values.at(1);
    QLabel *transport = values.at(2);

    // ---- ① 先选一个节点，确认它真的有值（正向）----
    //
    // 注意**不能**用"搜一个不可能命中的词"来制造"无选中"：按设计，过滤
    // 不会清掉"当前节点"（用户搜别的词时不该丢掉正在连接的那台）。
    // "无选中"只在节点被删掉之后出现 —— 那条路径在用例 ⑪ 里覆盖。

    // ---- ② 选「东京 01」（夹具里是 trojan + tcp + tls）----
    search->setText(QStringLiteral("东京"));
    QApplication::processEvents();
    QVERIFY(selectFirstProfileRow(tree));
    QApplication::processEvents();

    QVERIFY2(protocol->text().startsWith(QStringLiteral("Trojan")),
             qPrintable(QStringLiteral("协议那行应为 Trojan，实际「%1」").arg(protocol->text())));
    QCOMPARE(transport->text(), QStringLiteral("tcp"));
    // ---- ③ 地址必须是 host:port ----
    QCOMPARE(address->text(), QStringLiteral("tk1.example.com:443"));

    // ---- ③c 抽屉内容区不再重复显示节点名（用户反馈"抽屉里没什么东西"）----
    //
    // 根因不是内容少，是"一拉开先看到一半是重复的"：折叠态头行已有节点名，
    // 内容区又写一遍。现在 #profileName 隐藏（指针保留，SPEC 要求它存在），
    // 内容区只写折叠态没有的信息。
    auto *profileName = sheet->findChild<QLabel *>(QStringLiteral("profileName"));
    QVERIFY2(profileName != nullptr, "SPEC 要求 #profileName 存在，不能删");
    QVERIFY2(!profileName->isVisible(),
             "抽屉内容区又重复显示节点名了 —— 折叠头行已经有它，重复会让人觉得"
             "抽屉里没东西");

    // ---- ③d 新增的两行必须是真信息，不能是新的永久横杠 ----
    // 本地端口：未连接时显示设置值并注明，不能让用户拿它去配浏览器还不知道真假。
    const QList<QLabel *> vals = sheet->findChildren<QLabel *>(QStringLiteral("infoValue"));
    QVERIFY2(vals.size() >= 6,
             qPrintable(QStringLiteral("抽屉只有 %1 行 infoValue，应为 6 行").arg(vals.size())));
    QVERIFY2(vals.at(3)->text().contains(QStringLiteral("socks")),
             qPrintable(QStringLiteral("「本地端口」那行没灌值：「%1」").arg(vals.at(3)->text())));
    QVERIFY2(vals.at(3)->text() != QStringLiteral("—"),
             "「本地端口」还是横杠 —— 那是新增的空位，不是真信息");

    // ---- ④ 换一个节点：值要跟着换，不能停在东京 ----
    search->setText(QStringLiteral("洛杉矶"));
    QApplication::processEvents();
    QVERIFY(selectFirstProfileRow(tree));
    QApplication::processEvents();
    QCOMPARE(address->text(), QStringLiteral("us1.example.com:443"));
    QVERIFY2(protocol->text() != QStringLiteral("—"),
             "换节点后协议那行退回横杠 —— 说明灌值只在第一次生效");

    search->clear();
    QApplication::processEvents();
}

// ---------------------------------------------------------------------------
// ⑪ SPEC B10：删除正在连接的节点，界面必须收敛
//
// QA 用真内核端到端复现过高危缺陷：连接 → 删除该节点 → 内核仍在跑、
// 状态仍显示"已连接"、activeProfileId 指向已不存在的 id、抽屉摘要还写着
// 那个节点的名字。
//
// 本用例**不起内核**（GUI 测试不该拉进程），走一条等价且更严格的路径：
// 直接制造"store 里那个节点消失了"这个事实，断言界面自己收敛。
// "删除前弹专用确认框并先断开"由 ProfilesPage 的代码路径覆盖 ——
// 那要 mock 模态框，本用例不做。
// 末段把夹具补回去，避免影响后面的用例。
// ---------------------------------------------------------------------------
void GuiWiringTest::removingConnectedNodeConvergesUi()
{
    auto *sheet = m_window->findChild<BottomSheet *>();
    auto *statusText = m_window->findChild<QLabel *>(QStringLiteral("statusText"));
    auto *summary = m_window->findChild<QLabel *>(QStringLiteral("sheetSummary"));
    auto *map = m_window->findChild<MapView *>();
    auto *search = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    auto *tree = m_window->findChild<QTreeWidget *>(QStringLiteral("profileTree"));
    QVERIFY(sheet != nullptr);
    QVERIFY(statusText != nullptr);
    QVERIFY(summary != nullptr);
    QVERIFY(map != nullptr);
    QVERIFY(search != nullptr);
    QVERIFY(tree != nullptr);

    auto *store = m_window->findChild<ProfileStore *>();
    QVERIFY2(store != nullptr, "找不到 ProfileStore");

    // 选「东京 01」并标成"已连接"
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

    // 核心动作：让 store 里那个节点消失（= "删除节点"这个事实）
    QVERIFY2(store->removeProfiles({QStringLiteral("p-tk-1")}),
             "removeProfiles 失败 —— 夹具里没有 p-tk-1？");
    QApplication::processEvents();

    // ① 摘要必须退回中性文案，不能还写着已删除的节点名
    QVERIFY2(summary->text() == QStringLiteral("未选择节点"),
             qPrintable(QStringLiteral("删除后抽屉摘要仍是「%1」—— 界面没有跟着数据收敛，"
                                       "正是 QA 报的 B10 症状").arg(summary->text())));
    // ② 概览四行也要退回横杠
    const QList<QLabel *> values = sheet->findChildren<QLabel *>(QStringLiteral("infoValue"));
    QVERIFY(values.size() >= 2);
    QCOMPARE(values.at(0)->text(), QStringLiteral("—"));
    QCOMPARE(values.at(1)->text(), QStringLiteral("—"));
    // ③ 地图定位点必须撤掉（连着一个已删除的节点不该还标在图上）
    QCOMPARE(map->markerActive(), false);

    // 收尾：状态归位 + 清搜索词 + 把夹具补回去（后面的用例还要 8 条节点）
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

QTEST_MAIN(GuiWiringTest)
#include "test_gui.moc"
