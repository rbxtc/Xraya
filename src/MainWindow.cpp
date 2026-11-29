#include "MainWindow.h"

#include "BottomSheet.h"
#include "ConnectionController.h"
#include "CoreLocator.h"
#include "MapPane.h"
#include "MapView.h"
#include "ProfilesPage.h"
#include "LatencyProbe.h"
#include "RouteProbe.h"
#include "SettingsPage.h"
#include "SpeedSparkline.h"
#include "StatsPoller.h"
#include "SubscriptionDecoder.h"
#include "Theme.h"
#include "UserLocation.h"
#include "WallpaperLayer.h"

#include "Profile.h"
#include "ProfileStore.h"
#include "Redact.h"
#include "Settings.h"
#include "Subscription.h"
#include "UriParser.h"

#include <QColor>
#include <QFileDialog>
#include <QDateTime>
#include <QFileInfo>
#include <QFont>
#include <QApplication>
#include <QIcon>
#include <QInputDialog>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPoint>
#include <QRect>
#include <QUrl>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
// QScrollBar / QTextCursor：日志页要"追加时跟随底部"与"过滤后跳到末尾"，
// 两者都要直接操作滚动条与光标（见 appendLogToView / rebuildLogView）。
#include <QScrollBar>
#include <QTextCursor>
#include <QTextDocument>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSize>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStyle>
#include <QTimer>
#include <QTime>
#include <QVBoxLayout>
// QShortcut 在 Qt6 里已从 QtWidgets 挪到 QtGui，但头文件名不变。
// 这里按模块内其余 include 的惯例用扁平写法（QtWidgets 已经 PUBLIC 链接）。
#include <QKeySequence>
#include <QShortcut>

// std::size()：对内置 C 数组安全求长度（用于 kNavItems）。
// 用它而不是 sizeof(a)/sizeof(a[0]) 或手写常量 —— 将来给 kNavItems
// 增删项时不需要再改任何计数（漏改就会越界或漏项，是最容易埋的雷）。
// 与其它标准库头统一放在 Qt 头之后、namespace 之前。
#include <iterator>
// std::as_const()：applyUiOpacity() 遍历 m_pageSurfaces 时只读，
// 避免容器被隐式 detach（Qt 的隐式共享容器在非 const 遍历时会深拷贝）。
#include <utility>

namespace {

// CoreLocator 的来源标识 → 日志里给人看的中文说明。
QString coreSourceLabel(const QString &source)
{
    if (source == QLatin1String("settings"))
        return QStringLiteral("设置");
    if (source == QLatin1String("qsettings"))
        return QStringLiteral("旧配置");
    if (source == QLatin1String("app-bin"))
        return QStringLiteral("应用 bin 目录");
    if (source == QLatin1String("app-dir"))
        return QStringLiteral("应用目录");
    if (source == QLatin1String("system"))
        return QStringLiteral("系统路径");
    return source;
}

// 侧栏导航项：图标资源路径 + 标题。
//
// 历史：这里原来是 `const char *glyph`，用 ◎ ≡ ▤ 三个 Unicode 符号当图标。
// 问题不只是"不好看"——字符图标在不同字族下笔画粗细、基线、视觉重心全都不一致，
// 三个"图标"放在一列里会显得歪歪扭扭，是"复古感"最直接的来源。现改为 SVG。
//
// 颜色不放这里：未选中态跟随主题的 textTertiary，选中态跟随可调的 m_accentColor，
// 两者都由 refreshNavIcons() 在渲染时决定（见那里）。
struct NavItem
{
    const char *icon;    // :/icons/ 下的文件名（由 CMakeLists 的 qt_add_resources 挂载）
    const char *title;   // 侧栏 tooltip
};

const NavItem kNavItems[] = {
    {":/icons/map.svg", "地图"},
    {":/icons/nodes.svg", "节点"},
    {":/icons/log.svg", "日志"},
    // 第 4 项：设置。它原来是侧栏底部一个独立的 QPushButton(#sidebarAction)。
    //
    // 为什么挪进 navList（本轮反馈的直接结论）：
    //   独立按钮的点击会切到设置页，但 navList 的选中态**还停在上一个页面**
    //   （比如"节点"）—— 视觉上"当前页"和"屏幕上的内容"对不上，
    //   用户看到的是"停在节点页却显示设置"。要修就得在点击时 clearSelection()，
    //   那又会出现"一个页面两套样式"（按钮 vs 列表项）。
    //   并进 navList 后：选中态、图标染色(refreshNavIcons)、切页入口(showPage)
    //   全部只有一套，不存在两处状态需要手工同步。
    {":/icons/settings.svg", "设置"},
};

// 侧栏图标的常态颜色不再写常量：它跟随主题（深色主题是浅灰、浅色主题是深灰），
// 由 refreshNavIcons() 从 Theme::palette().textTertiary 现取。
// 选中态则跟随用户可调的 m_accentColor —— 两处都不该有第二份色值。

// 侧栏图标渲染尺寸（比 24 略小，给 48px 宽的行留出呼吸）。
constexpr int kNavIconPixels = 22;

// 侧栏图标的「画布宽度」：图标画在一张更宽的透明画布上并居中，见 makeThemedIcon()。
//
// 数值必须等于 QSS 里导航项的**内容区宽度**，推导（改 QSS 时要同步）：
//   侧栏宽 64
//   − item 左右 margin 8+8         → item 矩形 48
//   − padding 左右 8+8             → 内容区 32
//   − 选中态 border-left 2 + padding-left 6 → 内容区仍是 32（6+2 = 8，等宽）
// ⇒ 内容区恒为 32，左边界恒在 x=16，中心恒在 x=32（＝侧栏中心）。
//   画布宽取 32：图标宽度正好填满内容区，左对齐即等价于居中，
//   不依赖 QStyle 对「空文字条目」的图标对齐策略。
constexpr int kNavCanvasWidth = 32;

// 导航项的行高（setSizeHint）。垂直方向要能装下 22px 图标：
//   46 − margin 3×2 = 40 − padding 8×2 = 24 ≥ 22 ✓（留 2px 呼吸，否则图标像被裁掉）
constexpr int kNavItemHeight = 46;

// 按钮内图标尺寸（16px 是深色 UI 的通行值：比文字略大，又不抢文字行高）。
constexpr int kButtonIconPixels = 16;

// 把 SVG 图标染成指定颜色并生成 QIcon。
//
// 为什么不能直接 QIcon(":/icons/map.svg") 了事：
//   本项目所有 SVG 都用 stroke="currentColor" 写死线条色 —— 这是 SVG 的"跟随文字色"
//   语义，但 Qt 的 SVG 渲染（QSvgRenderer / imageformats 插件）**不做 currentColor
//   解析**，绝大多数情况下会把它解析成黑色。黑图标放在 #16171C 的深色侧栏上等于隐形。
//
// 解法：先让 SVG 渲染成 pixmap，再用 CompositionMode_SourceIn 把整张图的非透明像素
//   无条件染成目标色。这样完全不依赖 Qt 对 currentColor 的支持程度，
//   颜色 100% 可控，而且同一个 SVG 能出多种颜色（不必为每个状态存一份文件）。
//
// canvasWidth 的用途（侧栏专用）：
//   侧栏导航项只有图标没有文字，Qt 会把 QIcon 画在条目的**内容区左端**，
//   图标因此偏左。不同 QStyle 对"空文字条目"的对齐处理并不一致，靠 QSS
//   的 text-align 改不了图标位置。这里改为「把图标画进一张更宽的透明画布
//   并居中」，图标尺寸正好等于内容区宽度 → 视觉上必然是居中的，
//   与 QStyle 实现无关。按钮场景传 0（默认），画布宽度就取图标尺寸。
//
// 高 DPI：QIcon::pixmap(QSize) 不带 DPR，2x 屏上会被系统拉伸而模糊。
//   因此这里手工塞两张图 —— 1x（逻辑尺寸）和 2x（双倍像素 + devicePixelRatio=2），
//   QIcon 会按目标设备的 DPR 自动挑最合适的一张。
QIcon makeThemedIcon(const QString &resourcePath, const QColor &color,
                     int glyphPixels, int canvasWidth = 0)
{
    const int canvasW = canvasWidth > 0 ? canvasWidth : glyphPixels;

    const QIcon source(resourcePath);
    if (source.isNull())
        return source;   // 资源没挂上（CMakeLists 未加 qt_add_resources）→ 返回空图标，不崩

    // 先把 SVG 渲染成 2x 的图标底图（再做居中合成），降采样后 1x 与 2x 同源，
    // 保证两个 DPR 下笔画粗细一致。
    QPixmap glyph = source.pixmap(QSize(glyphPixels, glyphPixels) * 2);
    if (glyph.isNull())
        return source;
    // QIcon::pixmap() 返回的图可能自带 DPR（取决于图标引擎），
    // 后面的算术全部按「设备像素」处理，所以这里统一归一到 1.0，避免双重缩放。
    glyph.setDevicePixelRatio(1.0);

    // 合成：在一张 canvasW×glyphPixels（逻辑）的透明画布上居中画出 glyph，再整体染色。
    // 关键顺序：**先按设备像素画完，最后才 setDevicePixelRatio**。
    // 反过来的话，QPainter 会按 DPR 再缩放一次坐标系，
    // 画出来的内容会变成 1/dpr 大小并偏到左上角。
    auto compose = [&glyph, &color, canvasW, glyphPixels](qreal dpr) {
        const QSize device(qRound(canvasW * dpr), qRound(glyphPixels * dpr));

        QPixmap canvas(device);
        canvas.fill(Qt::transparent);

        QPixmap scaled = glyph.scaled(QSize(qRound(glyphPixels * dpr), qRound(glyphPixels * dpr)),
                                      Qt::KeepAspectRatio, Qt::SmoothTransformation);
        scaled.setDevicePixelRatio(1.0);

        QPainter painter(&canvas);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        // 居中偏移（设备像素，整数避免半像素发虚）
        const int x = (device.width() - scaled.width()) / 2;
        const int y = (device.height() - scaled.height()) / 2;
        painter.drawPixmap(QPoint(x, y), scaled);
        // 染色：SourceIn 只保留目标色的 alpha 形状（= glyph 的轮廓）
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(QRect(QPoint(0, 0), device), color);
        painter.end();

        // 画完再声明 DPR：此后 QIcon 按「逻辑尺寸 = device / dpr」使用这张图。
        canvas.setDevicePixelRatio(dpr);
        return canvas;
    };

    QIcon icon;
    icon.addPixmap(compose(2.0));   // 2x
    icon.addPixmap(compose(1.0));   // 1x
    return icon;
}

QLabel *makeLabel(const QString &text, const char *objectName, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setObjectName(QString::fromLatin1(objectName));
    return label;
}

// 展开态双列卡片的统一外壳：objectName 里都带 infoCard，
// 后续 QSS 可以用 QWidget#infoCardNode 之类精确命中。
// WA_StyledBackground 必须置位：纯 QWidget 不设它时 background/border 不生效。
QWidget *makeInfoCard(const QString &objectName, const QString &title, QWidget *parent)
{
    auto *card = new QWidget(parent);
    card->setObjectName(objectName);
    card->setAttribute(Qt::WA_StyledBackground, true);
    card->setAttribute(Qt::WA_Hover, true);
    // M3 卡片而不是"列表行"：给足高度与内边距，让两张并排时看起来
    // 是两个独立方块（内容靠上，剩余高度由调用方用 stretch 吃掉）。
    card->setMinimumHeight(112);
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(16, 14, 16, 14);
    layout->setSpacing(4);

    // 卡片小标题：只做分组提示（连接节点 / 连接协议 / 连接速度），
    // 值仍由调用方按原结构追加，卡片骨架不变。
    auto *titleLabel = new QLabel(title, card);
    titleLabel->setObjectName(QStringLiteral("cardTitle"));
    layout->addWidget(titleLabel);
    return card;
}

// 卡片主值标签（objectName 由调用方指定，如 cardNodeValue）。
QLabel *makeCardValue(const QString &objectName, QWidget *parent)
{
    auto *label = new QLabel(QStringLiteral("—"), parent);
    label->setObjectName(objectName);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setWordWrap(true);
    return label;
}

// 卡片副标题 / 小字。
QLabel *makeCardSub(const QString &objectName, QWidget *parent, const QString &text)
{
    auto *label = new QLabel(text, parent);
    label->setObjectName(objectName);
    label->setWordWrap(true);
    return label;
}

// 速度卡里的一列：小标题 + 数值。数值标签的 objectName 交给调用方
// （cardSpeedDown / cardSpeedUp / cardSpeedPeak），方便 QSS 与测试定位。
QWidget *makeSpeedMetric(const QString &caption, const QString &valueObjectName,
                         QLabel **valueOut, QWidget *parent)
{
    auto *box = new QWidget(parent);
    auto *layout = new QVBoxLayout(box);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *captionLabel = new QLabel(caption, box);
    captionLabel->setObjectName(QStringLiteral("cardSpeedCaption"));
    auto *valueLabel = new QLabel(QStringLiteral("—"), box);
    valueLabel->setObjectName(valueObjectName);
    valueLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);

    layout->addWidget(captionLabel);
    layout->addWidget(valueLabel);
    *valueOut = valueLabel;
    return box;
}

// 字节/秒 → 人读速率（抽屉速度格用）。
//
// 为什么不用 QLocale 的数字格式化：这里要的是"1.2 MB/s"这种固定三位有效数字的
// 紧凑写法，宽度稳定 —— 速度格旁边就是折线图，数字宽度剧烈变化会让整行抖动。
// 单位用 1024 进制（KB/MB/GB）而不是 1000：用户对着 curl / 任务管理器核数时，
// 两者口径一致才不会以为是软件算错。
QString formatBytes(qint64 bytesPerSecond)
{
    if (bytesPerSecond < 0) {
        bytesPerSecond = 0;
    }
    const double value = static_cast<double>(bytesPerSecond);
    if (value < 1024.0) {
        return QStringLiteral("%1 B").arg(bytesPerSecond);
    }
    if (value < 1024.0 * 1024.0) {
        return QStringLiteral("%1 KB").arg(value / 1024.0, 0, 'f', 1);
    }
    if (value < 1024.0 * 1024.0 * 1024.0) {
        return QStringLiteral("%1 MB").arg(value / (1024.0 * 1024.0), 0, 'f', 1);
    }
    return QStringLiteral("%1 GB").arg(value / (1024.0 * 1024.0 * 1024.0), 0, 'f', 2);
}

// 经纬度是否可用于绘制：拒绝 NaN/Inf、越界与 (0,0)（几内亚湾的“空值哨兵”）。
bool validGeoPoint(double lon, double lat)
{
    if (!qIsFinite(lon) || !qIsFinite(lat))
        return false;
    if (lon < -180.0 || lon > 180.0 || lat < -90.0 || lat > 90.0)
        return false;
    if (qAbs(lon) < 0.0001 && qAbs(lat) < 0.0001)
        return false;
    return true;
}

// 把若干可能为空的文本用 " · " 连起来（用于 country/region/city、isp/org/asn）。
QString joinNonEmpty(const QStringList &parts, const QString &separator = QStringLiteral(" · "))
{
    QStringList kept;
    for (const QString &part : parts) {
        const QString trimmed = part.trimmed();
        if (!trimmed.isEmpty() && trimmed != QStringLiteral("—"))
            kept << trimmed;
    }
    return kept.join(separator);
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    // 主题必须在建任何控件之前落地：main.cpp 只应用了默认深色，
    // 用户上次选的浅色 / 强调色要在这里补上，否则首帧会闪一次深色。
    {
        QSettings appearance;
        m_themeMode = appearance.value(QStringLiteral("ui/themeMode"), 0).toInt() == 1 ? 1 : 0;
        const QColor storedAccent(
            appearance.value(QStringLiteral("ui/accentColor"), Theme::defaultAccent()).toString());
        if (storedAccent.isValid())
            m_accentColor = storedAccent.name();
        Theme::apply(*qApp,
                     m_themeMode == 1 ? Theme::Mode::Light : Theme::Mode::Dark,
                     QColor(m_accentColor));
    }

    buildUi();
    loadStoredAppearance();

    // 首帧必须落在主界面（index 0）：buildSidebar 里的 setCurrentRow(0) 发生在
    // connect 之前，onNavChanged 收不到那次信号，地图的初始显隐没人设过 ——
    // 显式走一次统一入口，让"第 0 页 + 地图可见"由同一段代码保证，
    // 不必依赖 MapPane 默认值恰好为 true 这种隐式约定。
    showPage(kOverviewPageIndex);

    setRunningState(false);

    // 抽屉折叠态的节点摘要与概览页里的 m_profileName 是"同一件事的两处展示"，
    // 这里先给初值，等节点数据接上后由同一处逻辑同时更新两者。
    m_sheet->setSummaryText(QStringLiteral("未选择节点"));
    // 协议 / 速度两格也给初值：折线图那里现在没有真实速率，
    // 显示 "—" 而不是 "0 B/s"（后者会被读成"测过了，真的是 0"）。
    m_sheet->setProtocolText(QString());
    m_sheet->setSpeedText(QStringLiteral("—"));
    m_sheet->setSparklineAccent(m_accentColor);
    m_sheet->setSparklineRunning(false);
    // 未连接：IP 块显示空状态（"未连接"），绝不显示 0.0.0.0 之类占位地址。
    m_sheet->clearConnectionInfo();
    // 概览各格同样给初值。注意这里只灌「内核」那一格有意义的值 ——
    // 没选节点时协议/地址/传输就该是横杠，不该编造。
    updateSheetDetail(nullptr);

    // ---- 业务接线（T15）----
    // 节点 / 订阅的唯一内存模型与持久化通道（T10）。
    // 必须在 buildUi() 之后创建：绑定的槽要用到节点页等控件。
    // 界面层**不再**自己读写 profiles.json —— 级联删除、孤儿清理、去重、
    // 计数这些数据层语义全在 ProfileStore 里，界面只看结果。
    m_store = new ProfileStore(this);

    // 把 store 交给「节点」页。之后**所有**"数据变了 → 重建分组树"的连接
    // 都在 ProfilesPage::setStore() 里建立 —— 窗口不再持有第二份连接。
    // 上一版这里是 `connect(changed, [this]{ rebuildProfileList(); })`，
    // 与节点页自己的重建逻辑叠在一起，一次修改会重建两遍（2000 节点时可感知）。
    m_profilesPage->setStore(m_store);

    connect(m_store, &ProfileStore::saveFailed, this, [this](const QString &error) {
        appendLog(QStringLiteral("节点保存失败：%1").arg(error));
        statusBar()->showMessage(QStringLiteral("节点保存失败（详见日志）"), 5000);
    });

    // 抽屉里的快捷切换列表是 store 的只读投影：数据一变就整体重算，
    // 不在窗口侧再存一份节点副本（两份真相必然失同步）。
    connect(m_store, &ProfileStore::changed, this, &MainWindow::rebuildQuickSwitchList);
    connect(m_store, &ProfileStore::loaded, this, &MainWindow::rebuildQuickSwitchList);

    // 数据一变就校验"界面还指着的东西是否还存在"。
    //
    // 这是 SPEC B10 的兜底那一半：ProfilesPage 会在删除前主动断开（见那边
    // 的确认框），但**任何**让节点消失的路径（删除 / 刷新订阅后节点没了 /
    // 导入去重把它并掉了）都必须让界面停止显示一个已经不存在的节点。
    // 不走这条的后果实测过：删除正在连接的节点后，抽屉摘要仍然
    // 写着那个节点的名字，而 store 里已经查不到它了。
    connect(m_store, &ProfileStore::changed, this, &MainWindow::onStoreChanged);

    // 连接状态机：唯一执行者，UI 只订阅它的信号，不自己管 QProcess。
    m_conn = new ConnectionController(this);
    connect(m_conn, &ConnectionController::stateChanged, this, [this](ConnectionController::State s) {
        onConnectionStateChanged(static_cast<int>(s));
    });
    connect(m_conn, &ConnectionController::logLine, this, &MainWindow::onConnectionLog);
    connect(m_conn, &ConnectionController::errorOccurred, this, &MainWindow::onConnectionError);

    // 真实速率采样：`xray api statsquery` 子进程（方案与实测见 StatsPoller.h）。
    //
    // 两条信号严格分工，这是本轮验收口径里最要紧的一条：
    //   · sampled()     → 有真实字节数，喂给 SpeedSparkline 与速度文案；
    //   · unavailable() → "查不到"，**必须显示 "—"**，绝不退化成 "0 B/s"。
    // 用户看到 "0 B/s" 会以为"测过了，确实没流量"，而真相往往是"压根没测成"。
    // —— 连接洞察：延迟 / 节点 IP 地理 / 本机位置 ——
    // 与 StatsPoller 分开：一个查速率，另外三个是“这次连到了哪里”的辅助信息。
    //
    // 三者的结果共享同一套展示口径：
    //   · 失败绝不写 0（0 ms 会被读成零延迟，0.0.0.0 会被读成真实地址）；
    //   · 断开 / 连接中立即清空，在途回调由 m_insightRequestGeneration 丢弃；
    //   · 只更新抽屉与地图，不参与连接逻辑。
    m_latency = new LatencyProbe(this);
    connect(m_latency, &LatencyProbe::finished, this,
            [this](int rttMs, LatencyProbe::Family family) {
                if (!m_insightConnected || m_insightRequestGeneration != m_insightGeneration)
                    return;
                // 标注地址族：双栈域名按 IPv6 优先连，测出的是实际会走的那条路。
                const QString fam = LatencyProbe::familyLabel(family);
                const QString suffix = fam.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(fam);
                m_insightLatency = QStringLiteral("%1 ms%2").arg(rttMs).arg(suffix);
                appendLog(QStringLiteral("连接耗时：%1 ms%2（含域名解析）")
                              .arg(rttMs)
                              .arg(suffix));
                refreshIpPresentation();
            });
    connect(m_latency, &LatencyProbe::failed, this, [this](const QString &reason) {
        if (!m_insightConnected || m_insightRequestGeneration != m_insightGeneration)
            return;
        // 失败**不写 0 ms**：0 会被读成"零延迟"。保持横杠，并把原因写进日志。
        m_insightLatency = QStringLiteral("—");
        appendLog(QStringLiteral("连接耗时测量失败：%1").arg(reason));
        refreshIpPresentation();
    });

    m_geo = new IpGeoLookup(this);
    connect(m_geo, &IpGeoLookup::finished, this,
            [this](const IpGeoLookup::GeoInfo &info) {
                if (!m_insightConnected || m_insightRequestGeneration != m_insightGeneration)
                    return;
                if (info.ok) {
                    m_nodeGeo = info;
                    m_insightIp = info.ip;
                    m_insightRegion = info.countryCode;
                    m_insightLocation = joinNonEmpty({info.country, info.region, info.city});
                    m_insightIsp = joinNonEmpty({info.isp, info.org, info.asn});
                    appendLog(QStringLiteral("节点 IP：%1（%2）")
                                  .arg(info.ip, m_insightLocation));
                } else {
                    // 查不到时保持横杠 / "未知"，不要把请求方自己的位置当成节点位置。
                    m_nodeGeo = IpGeoLookup::GeoInfo{};
                    m_insightIp = QStringLiteral("—");
                    m_insightRegion = QStringLiteral("—");
                    m_insightLocation = QStringLiteral("未知");
                    m_insightIsp = QStringLiteral("—");
                    appendLog(QStringLiteral("IP 归属地查询失败：%1").arg(info.error));
                }
                refreshIpPresentation();
                updateMapInsight();
            });

    m_userLocation = new UserLocation(this);
    connect(m_userLocation, &UserLocation::resolved, this, [this](UserLocation::Precision precision) {
        if (!m_insightConnected || m_insightRequestGeneration != m_insightGeneration)
            return;
        const QPointF coord = m_userLocation->coordinate();   // (经度, 纬度)
        const bool usable = (precision == UserLocation::Precision::Precise
                             || precision == UserLocation::Precision::Coarse)
                            && validGeoPoint(coord.x(), coord.y());
        m_hasOrigin = usable;
        if (usable) {
            m_originLonLat = coord;
            m_originLabel = joinNonEmpty({m_userLocation->cityName(),
                                          m_userLocation->countryCode()});
        } else {
            // 冲突 / 失败都不画起点 —— 画一条指向错误位置的线比不画更糟。
            m_originLonLat = QPointF();
            m_originLabel.clear();
        }
        updateMapInsight();
    });

    m_stats = new StatsPoller(this);
    connect(m_stats, &StatsPoller::sampled, this,
            [this](qint64 upBps, qint64 downBps, bool firstSample) {
                if (!m_sheet) {
                    return;
                }
                if (firstSample) {
                    // 首帧只用来建立基线：速率恒 0 且不可信。
                    // 此时显示 0 B/s 会误导（连接后立刻"速度是 0"），
                    // 保持 "—" 直到第一个真实差值到手。
                    return;
                }
                // —— 显示层防线：产品里不出现 "0 B/s" ——
                //
                // 背景（2026-11-28 QA 实测、@前端 独立复现）：Xray 的
                // inbound / outbound traffic 计数器**不是实时累加的**，它要等
                // TCP 连接关闭才结算一次。实测 60 MB 限速下载，传输全程
                // downlink 恒为 12 字节，连接关闭后才一次性砸出 62914779。
                //
                // 结论：这个数据源在"连接仍在传输"的整个期间给的都是旧值 0。
                // 也就是说 **0 不是"没流量"，而是"还不知道"** —— 我们没有任何
                // 工况下能确定它真的是 0。
                //
                // 所以不做"连续 N 帧为 0 才降级"这种阈值判断：按上面的实测，
                // 那种判断在真实下载里会覆盖绝大多数时间，等于用一个拍脑袋的
                // 阈值去描述一个必然发生的状态。直接的做法是 ——
                // **0 一律不显示成数字**。
                //
                // 代价与取舍：一条连接里真的没流量时，用户也看不到 "0 B/s"，
                // 只看到 "—"。这是有意的：宁可少一个数字，不要多一个假数字。
                // 等上游换成真正的实时数据源（per-connection / online 类接口），
                // 把这里的判断去掉即可 —— 那时 0 才是可信的 0。
                if (downBps > 0) {
                    m_sheet->pushSpeedSample(static_cast<double>(downBps));
                    m_sheet->setSpeedText(QStringLiteral("%1/s").arg(formatBytes(downBps)));
                    // 速度卡片：当前下行 + 本轮峰值 + 大折线图。
                    if (m_cardSpeedDown)
                        m_cardSpeedDown->setText(QStringLiteral("%1/s").arg(formatBytes(downBps)));
                    if (downBps > m_peakDownBps) {
                        m_peakDownBps = downBps;
                        if (m_cardSpeedPeak)
                            m_cardSpeedPeak->setText(
                                QStringLiteral("%1/s").arg(formatBytes(m_peakDownBps)));
                    }
                    if (m_cardSpeedSparkline)
                        m_cardSpeedSparkline->pushSample(static_cast<double>(downBps));
                } else {
                    // 0 不是可信的“零速率”（见上面的实测），一律显示横杠。
                    m_sheet->setSpeedText(QStringLiteral("—"));
                    if (m_cardSpeedDown)
                        m_cardSpeedDown->setText(QStringLiteral("—"));
                }
                if (m_cardSpeedUp)
                    m_cardSpeedUp->setText(upBps > 0
                                               ? QStringLiteral("%1/s").arg(formatBytes(upBps))
                                               : QStringLiteral("—"));
            });
    connect(m_stats, &StatsPoller::unavailable, this, [this](const QString &reason) {
        if (!m_sheet) {
            return;
        }
        // 降级：文案回 "—"，但**不清样本** —— 清掉曲线会让用户以为连接断了，
        // 而实际上只是这一秒没查到。曲线继续画最后一次已知的形状更诚实。
        m_sheet->setSpeedText(QStringLiteral("—"));
        // 只在日志里记一次原因，避免每秒刷屏把日志冲掉。
        if (m_statsLastError != reason) {
            m_statsLastError = reason;
            appendLog(QStringLiteral("速率查询不可用：%1").arg(reason));
        }
    });

    // 选中节点变化 → 顶部信息条 / 抽屉摘要 / 地图标记同步：
    // 这条 connect 在 buildProfilesPage() 里（那里才知道 m_profilesPage）。

    // 内核路径：Settings（settings.json）是权威，QSettings 的 core/path 只作为
    // 旧版本兼容的 legacy 输入。两者都交给 CoreLocator 统一搜索 ——
    // 这里不再硬编码 /usr/bin/xray，候选顺序只在 CoreLocator.cpp 一处定义。
    QSettings qs;
    const QString legacyCorePath = qs.value(QStringLiteral("core/path")).toString();
    Settings &settings = Settings::instance();
    const CoreLocator::Result coreResult =
        CoreLocator::locate(settings.corePath(), legacyCorePath);

    m_corePath.clear();
    if (coreResult.found) {
        m_corePath = coreResult.path;
        // 两边都写回同一个结果：Settings 是真正的权威存储，QSettings 只做旧兼容回显。
        if (settings.corePath() != coreResult.path) {
            settings.setCorePath(coreResult.path);
            settings.save();
        }
        if (legacyCorePath != coreResult.path) {
            qs.setValue(QStringLiteral("core/path"), coreResult.path);
            qs.sync();
        }
        appendLog(QStringLiteral("内核：%1（来源：%2）")
                      .arg(coreResult.path, coreSourceLabel(coreResult.source)));
    } else {
        // 明确告诉用户"下一步该做什么"，而不是只留一个空的路径字段。
        appendLog(QStringLiteral(
            "未检测到 Xray 核心，请将 xray 放到应用目录或 bin 目录，或在设置中选择。"));
    }

    // 端口 / 定位方式：把 QSettings 合并进 Settings 单例（连接逻辑只认它）。
    syncConnectionSettingsFromQSettings();

    // 时序：SettingsPage 在 buildUi() 里构造时就按 Settings 填了控件，那时
    // 还没合并 QSettings。老用户升级后如果只在 QSettings 里存过端口，
    // 不 reload 一遍就会看到控件还停在默认 10808，与实际生效值不一致。
    if (m_settingsPage)
        m_settingsPage->reload();

    // 恢复上次导入的节点 / 订阅（失败不阻断启动）。
    // load() 内部已经做了三件事：兼容 version 1 旧格式、补齐身份字段、
    // 扫一遍孤儿（warning 进日志，不弹窗）—— 界面层一行都不用管。
    m_store->load();
    // 快捷切换页的首帧内容：load() 之后立刻按真实数据重建一次
    // （构建 UI 时 store 还不存在，不能指望那时列表里有东西）。
    rebuildQuickSwitchList();
    // version 1 旧格式刚被迁移：补一次落盘，否则老用户的数据会永远停在旧格式，
    // 每次启动都重迁一遍（虽然幂等，但白白多一次迁移 + 日志噪音）。
    if (m_store->legacyMigrated())
        m_store->save();
    if (m_store->count() > 0) {
        const QVector<Subscription> subs = m_store->subscriptions();
        if (!subs.isEmpty())
            m_subName = subs.first().name;
        // 重建分组树：setStore() 时 store 还是空的（load 发生在之后），
        // 所以这里必须再重建一次，否则首次启动看到的是空树 ——
        // 而数据其实已经载入了，用户会以为"节点丢了"。
        m_profilesPage->rebuild();
        appendLog(QStringLiteral("已恢复上次导入的 %1 个节点").arg(m_store->count()));
    }
}

MainWindow::~MainWindow()
{
    // 退出前确保无残留内核进程（SPEC B12）
    if (m_conn)
        m_conn->shutdownForExit();
}

void MainWindow::buildUi()
{
    setWindowTitle(QStringLiteral("Xraya — Xray 客户端"));
    resize(1280, 800);

    // ---- 中央控件：壁纸宿主（整个窗口的最底层）----
    // 它自己 paintEvent 画壁纸，子控件全部半透明地叠在上面。
    m_host = new WallpaperHost(this);
    m_host->setObjectName(QStringLiteral("appHost"));

    // ---- 图层结构（F4，UI-STYLE.md §5.3 / UI.md §3.2、§7）----
    //
    // 改前是 `QHBoxLayout` 里「侧栏一列(64px) + MapPane 一列」——侧栏**占掉**
    // 64px 布局宽度，于是主界面是三块拼贴（侧栏列 / 地图 / 抽屉），而不是
    // 设计稿要的「一层地图 + 浮起的 UI」。用户的直接感受是"地图没有铺满窗口"。
    //
    // 改后只用**一个 QHBoxLayout 装 MapPane**（让 Qt 负责"地图跟着窗口长"），
    // 侧栏则**脱离布局**、成为 m_host 的兄弟子控件，由 syncSidebarGeometry()
    // 手工定位（本轮起 margin: 0 —— 贴左边、通高，见该函数里的实拍说明）。
    //
    // 为什么用"布局装地图 + 手工摆侧栏"而不是 UI.md 推荐的
    // QStackedLayout::StackAll：
    //   §8 R1 已写明 StackAll 的层序要靠 raise() 维持，且实测（temp 里的
    //   grab 验证）多层 StackAll 合成容易只拿到最底层；本项目现有的
    //   「父控件画壁纸 + 子控件半透明叠上去」已经是同一套语义，
    //   只是在"摆放方式"上把侧栏从布局里挪出来 —— 改动更小、回归面更窄，
    //   也不会引入 WA_TransparentForMouseEvents 的继承坑（R7）。
    //   代价是侧栏几何要自己算（见 syncSidebarGeometry），
    //   这是 20 行可穷举的代码，比一层新的堆叠语义更好维护。
    //
    // 本轮（抽屉 → 整页）之后，这个布局里装的**不再是地图**，而是页面栈：
    //   上一版 `layout->addWidget(m_pane)` 让地图直接吃掉整个窗口；
    //   现在装 m_pageStack（见下），页 0 才是 MapPane。
    //   布局本身的结构没变（仍然只有一个孩子 + 侧栏脱离布局），
    //   所以 F4 那套"浮层侧栏"的结论继续成立，不需要重做。
    auto *layout = new QHBoxLayout(m_host);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // ---- 右侧区域：一叠「整页」（本轮重构的核心）----
    //
    // 上一版这里直接 addWidget(m_pane)，而把节点 / 日志 / 设置三页塞进了
    // **抽屉内部**的 m_contentStack。结果是：不论切到哪一页，屏幕下半部分
    // 都还是那块抽屉 —— 用户的反馈原话是"怎么所有界面都有那个抽屉"。
    //
    // 改成 QStackedWidget 之后，页面切换 = setCurrentIndex()，只换右侧这一层：
    //   [页0] MapPane      ← 地图 + 抽屉（抽屉只属于这一页，结构上就出不去）
    //   [页1] ProfilesPage ← 全屏
    //   [页2] LogPage      ← 全屏
    //   [页3] SettingsPage ← 全屏
    // 好处不只是"观感对了"：非地图页从此能拿到整页宽度
    // （节点列表铺满、日志行数翻倍、设置页不必再挤在 320~600px 的抽屉里），
    // 而地图页的抽屉仍然是那个可上拉的地图详情，两者各归各位、互不牵制。
    //
    // 注意 QStackedWidget 本身不画底（它只负责叠放），壁纸照旧从 WallpaperHost
    // 透上来；显式关掉 autoFillBackground 是为了不依赖 QStackedWidget 的默认行为。
    m_pageStack = new QStackedWidget(m_host);
    m_pageStack->setObjectName(QStringLiteral("pageStack"));
    m_pageStack->setAutoFillBackground(false);
    layout->addWidget(m_pageStack, 1);

    // ---- [页 0] 主界面：地图铺满整个窗口（含侧栏下方的区域）----
    // MapPane 不再有 m_host 作父：它现在是 m_pageStack 的一页，
    // 由 addWidget() 接管父子关系与尺寸（这就是"整页"的含义）。
    m_pane = new MapPane;
    m_map = m_pane->mapView();
    m_sheet = m_pane->bottomSheet();
    m_pageStack->addWidget(m_pane);

    // ---- 浮：侧栏（overlay，不占布局宽度）----
    // buildSidebar() 里已以 m_host 为父；这里只负责把它抬到最上层。
    // 必须在 m_pane 之后：后创建的子控件天然在上层，再显式 raise() 一次，
    // 不依赖构造顺序这种隐式约定。
    m_sidebar = buildSidebar();
    m_sidebar->raise();

    // 抽屉左侧让位（「抽屉不压侧栏」）：left = 64(侧栏宽) + 0(左缝) + 0(间距)
    // = 64。侧栏已贴左边、没有缝隙，抽屉紧贴侧栏右边缘开始。
    // 每个数字只在一个常量里写死，改侧栏宽度/缝隙时两边不会漂移。
    m_pane->setOverlayLeftInset(kSidebarWidth + kSidebarMarginLeft + kSidebarGap);

    // 安装事件过滤器：宿主尺寸变化（含首次 show）时重新摆侧栏与让位量。
    // 用事件过滤器而不是重载 MainWindow::resizeEvent：宿主是 m_host，
    // 它的尺寸才是侧栏定位的依据；主窗口的 resize 之后宿主还要再被
    // central widget 的布局排一次，两处都能收到 resize，用过滤器的时机更准。
    m_host->installEventFilter(this);

    setCentralWidget(m_host);

    // ---- 连接按钮（单按钮：文案 + 图标 + 底色一起随状态变化）----
    // 用户要求（2026-11-29 布局重构）：
    //   · 开始连接与断开连接**必须**是同一个按钮，不允许拆成两个；
    //   · 未连接显示「连接」，已连接显示「断开连接」；
    //   · 连接中显示「连接中…」（置灰，避免重复点击）。
    // 点击行为按当前状态分流到 onStartClicked / onStopClicked。
    m_startButton = new QPushButton(QStringLiteral("连接"));
    m_startButton->setObjectName(QStringLiteral("primaryButton"));
    m_startButton->setMinimumWidth(112);
    // 注意：这里的图标会被 setRunningState() 按连接态重建（power ↔ close），
    // 这一行只负责首帧。
    m_startButton->setIcon(makeThemedIcon(QStringLiteral(":/icons/power.svg"),
                                          Theme::palette().onPrimary, kButtonIconPixels));
    m_startButton->setIconSize(QSize(kButtonIconPixels, kButtonIconPixels));
    m_startButton->setCursor(Qt::PointingHandCursor);
    connect(m_startButton, &QPushButton::clicked, this, [this] {
        // 同一个按钮，按连接状态分流（避免两个按钮抢位置，也避免状态失同步）
        if (m_connected)
            onStopClicked();
        else
            onStartClicked();
    });

    // 断开动作由同一颗按钮触发：不再保留第二个（隐藏的）停止按钮，
    // 避免"界面上一个按钮、代码里两个按钮"的双入口。

    // ---- 抽屉内容：概览 + 节点快捷切换两页 ----
    // 概览是"看"的页；快捷切换是点击折叠态节点块后临时打开的"换"的页。
    // 两页都在抽屉里，节点 / 日志 / 设置仍是独立整页。
    m_sheet->setContentWidget(buildSheetOverview());
    m_sheet->setContentWidget(buildQuickSwitchPage());
    // 详情页由抽屉自己创建，这里只负责“装进内容栈”：
    // 此时 0=概览、1=快捷切换，详情页必然是索引 2（顺序不能被打乱）。
    m_sheet->ensureDetailPageInstalled();

    // 折叠态「节点 + 协议」块点击 → 展开快捷切换。
    connect(m_sheet, &BottomSheet::summaryNodeClicked, this, &MainWindow::showQuickSwitch);

    // 折叠态「连接 IP」块点击 → 展开到 Half 并回到概览页。
    connect(m_sheet, &BottomSheet::summaryIpBlockClicked, this, [this] {
        if (!m_sheet)
            return;
        if (m_sheet->snap() == BottomSheet::Snap::Collapsed)
            m_sheet->setSnap(BottomSheet::Snap::Half, true);
        m_sheet->showMainExpanded();
    });
    // 展开态大型 IP 栏点击 → 打开 IP 详情页（折叠态先展开）。
    connect(m_sheet, &BottomSheet::ipBarClicked, this, [this] {
        if (!m_sheet)
            return;
        if (m_sheet->snap() == BottomSheet::Snap::Collapsed)
            m_sheet->setSnap(BottomSheet::Snap::Half, true);
        m_sheet->showIpDetail();
    });
    // 线路测试与跳点连线：RouteProbe 只负责跳点，逐跳地理由独立的
    // IpGeoLookup 顺序补全（不能与节点地理共用，见 m_hopGeo 的说明）。
    m_routeProbe = new RouteProbe(this);
    m_hopGeo = new IpGeoLookup(this);
    connect(m_sheet, &BottomSheet::routeTestRequested, this, &MainWindow::startRouteTest);
    connect(m_sheet, &BottomSheet::showHopRouteChanged, this, [this](bool enabled) {
        if (!m_map)
            return;
        if (enabled) {
            // 没有可用跳点（未测 / 无应答 / 地理全失败）时不画线，
            // 并把开关退回关态 —— 否则用户会看到一个“开着却什么都没变”的开关。
            if (!applyHopRouteToMap()) {
                if (m_sheet) {
                    m_sheet->setShowHopRoute(false);
                    m_sheet->setRouteStatus(QStringLiteral("尚无可用跳点数据，请先测试当前线路"),
                                            false);
                }
            }
        } else {
            // 关闭跳点线路后由 MapView 恢复默认的「本机 → 节点」弧线。
            m_map->setShowHopRoute(false);
        }
    });
    connect(m_routeProbe, &RouteProbe::finished, this,
            [this](const QVector<RouteProbe::Hop> &hops, bool truncated) {
                const bool connectedNow = m_insightConnected && m_connected && m_conn
                                          && m_conn->state() == ConnectionController::State::Connected;
                // 旧连接 / 旧一次测试的结果直接丢弃。
                if (!connectedNow || m_routeProbeGeneration != m_routeGeneration)
                    return;

                m_routeTestBusy = false;
                if (hops.isEmpty()) {
                    m_hopDisplays.clear();
                    m_hopGeoIndex = 0;
                    m_hopCountText = QStringLiteral("—");
                    if (m_sheet) {
                        m_sheet->setRouteTestBusy(false);
                        m_sheet->setRouteStatus(QStringLiteral("未获得跳点（目标可能屏蔽探测）"),
                                                true);
                    }
                    if (m_map) {
                        m_map->setRouteHops({});
                        m_map->setShowHopRoute(false);
                    }
                    refreshIpPresentation();
                    appendLog(QStringLiteral("线路测试未获得跳点（目标可能屏蔽探测）"));
                    return;
                }

                m_routeTruncated = truncated;
                m_hopDisplays.clear();
                m_hopGeoIndex = 0;
                int maxTtl = 0;
                for (const RouteProbe::Hop &hop : hops) {
                    HopDisplay display;
                    display.ttl = hop.ttl;
                    display.address = hop.address;
                    display.hasReply = hop.hasReply;
                    if (hop.hasReply) {
                        display.rttText = hop.rttMs >= 0
                                              ? QStringLiteral("%1 ms").arg(hop.rttMs)
                                              : QStringLiteral("—");
                        // 有应答但没有地址：没有可查询的目标，归属地只能留“未知”。
                        if (hop.address.isEmpty())
                            display.location = QStringLiteral("未知");
                    } else {
                        display.location = QStringLiteral("无应答");
                        display.rttText = QStringLiteral("—");
                    }
                    maxTtl = qMax(maxTtl, hop.ttl);
                    m_hopDisplays.append(display);
                }

                // 跳数用真实 TTL 的最大值；工具输出缺少 TTL 时退回条数，
                // 绝不把 0 展示成“0 跳”。
                const int hopCount = maxTtl > 0 ? maxTtl : hops.size();
                m_hopCountText = QStringLiteral("%1 跳").arg(hopCount);
                if (truncated)
                    appendLog(QStringLiteral("线路测试结果可能不完整（超时）"));
                refreshIpPresentation();

                // 地理查询是顺序的：先定位第一个应答跳。
                if (m_sheet)
                    m_sheet->setRouteTestBusy(true);
                resolveNextHopGeo();
            });
    connect(m_routeProbe, &RouteProbe::failed, this, [this](const QString &reason) {
        const bool connectedNow = m_insightConnected && m_connected && m_conn
                                  && m_conn->state() == ConnectionController::State::Connected;
        if (!connectedNow || m_routeProbeGeneration != m_routeGeneration)
            return;

        m_routeTestBusy = false;
        m_hopDisplays.clear();
        m_hopGeoIndex = 0;
        m_hopCountText = QStringLiteral("—");
        if (m_sheet) {
            m_sheet->setRouteTestBusy(false);
            m_sheet->setRouteStatus(reason, true);
        }
        if (m_map) {
            m_map->setRouteHops({});
            m_map->setShowHopRoute(false);
        }
        refreshIpPresentation();
        appendLog(QStringLiteral("线路测试失败：%1").arg(reason));
    });
    connect(m_hopGeo, &IpGeoLookup::finished, this,
            [this](const IpGeoLookup::GeoInfo &info) {
                const bool connectedNow = m_insightConnected && m_connected && m_conn
                                          && m_conn->state() == ConnectionController::State::Connected;
                if (!connectedNow || m_hopGeoGeneration != m_routeGeneration)
                    return;

                if (m_hopGeoIndex >= 0 && m_hopGeoIndex < m_hopDisplays.size()) {
                    HopDisplay &hop = m_hopDisplays[m_hopGeoIndex];
                    if (info.ok) {
                        hop.geoOk = true;
                        hop.lon = info.lon;
                        hop.lat = info.lat;
                        QString location = joinNonEmpty({info.city, info.region, info.country});
                        if (location.isEmpty())
                            location = info.countryCode.isEmpty() ? QStringLiteral("未知")
                                                                  : info.countryCode;
                        hop.location = location;
                    } else {
                        hop.geoOk = false;
                        hop.location = QStringLiteral("未知");
                    }
                }
                ++m_hopGeoIndex;
                resolveNextHopGeo();
            });

    // 抽屉的**初始档位**只在这里给一次（Half = 宿主高的 40%）。
    //
    // 为什么初始给 Half 而不是 Collapsed（96px）：
    //   96px 只能放下一行摘要 + 按钮，用户开屏看不到展开态的双列卡片，
    //   会以为抽屉里是空的；而 Half 正好露出概览的全部内容，同时地图还剩 60%
    //   —— "地图是背景"的关系不变。
    // 为什么初始不给 Expanded（88%）：那会把地图压成一条缝，
    //   而主界面的第一眼应该是地图。
    // animate=false：启动时不播动画（抽屉从 96 长到 320 的那 200ms 会让人
    //   以为程序在加载什么）。
    // 之后切页不再重设档位（见 showPage 的说明），用户怎么拖就怎么留着。
    m_sheet->setSnap(BottomSheet::Snap::Half, /*animate=*/false);

    // ---- [页 1..3] 三个独立整页 ----
    // 每一页都经 wrapFullPage() 套统一外框（左让位侧栏 64 / 上 12 / 右 24 / 下 16），
    // 并且都直接 addWidget 到 m_pageStack —— 不再经过抽屉。
    // 顺序就是侧栏索引：1=节点 2=日志 3=设置（见 kNavItems 的 static_assert）。
    m_pageStack->addWidget(wrapFullPage(buildProfilesPage()));

    m_pageStack->addWidget(wrapFullPage(buildLogPage()));

    // 设置页：整页之后能放下全部设置项（不再需要"为了装下而给全展档"）。
    // 它内部仍是 QScrollArea + kFormMaxWidth，见 SettingsPage.cpp 的说明。
    m_settingsPage = new SettingsPage;
    m_pageStack->addWidget(wrapFullPage(m_settingsPage));
    connect(m_settingsPage, &SettingsPage::mapOpacityChanged, this, &MainWindow::setMapOpacity);
    connect(m_settingsPage, &SettingsPage::uiOpacityChanged, this, &MainWindow::setUiOpacity);
    connect(m_settingsPage, &SettingsPage::themeModeChanged, this, &MainWindow::setThemeMode);
    connect(m_settingsPage, &SettingsPage::accentColorChanged, this, &MainWindow::setAccentColor);
    connect(m_settingsPage, &SettingsPage::wallpaperPicked, this, &MainWindow::setWallpaper);
    connect(m_settingsPage, &SettingsPage::wallpaperCleared, this, [this] { setWallpaper(QString()); });
    connect(m_settingsPage, &SettingsPage::corePathChanged, this, [this](const QString &p) {
        m_corePath = p;
        Settings &s = Settings::instance();
        s.setCorePath(p);
        s.save();
        appendLog(QStringLiteral("内核路径：%1").arg(p));
    });

    // —— 端口 / 定位方式 ——
    // ⚠️ 用户反馈问的那句"确认 ConnectionController 真的读了"的答案是：**读了，但读的是
    //    Settings 单例，不是 QSettings**。ConnectionController::connect() 里用的是
    //    s.socksPort() / s.httpPort()（见 src/core/ConnectionController.cpp 的端口探测段），
    //    而 SettingsPage 原来只写 QSettings —— 于是"设置里改端口"对真正连接毫无影响。
    //    所以这里必须把改动**同时**灌进 Settings（内存 + settings.json），
    //    QSettings 那份只留给界面回显（reload() 读它）。
    //    不这么做的话，症状是"设置页显示 2080，实际连的还是 10808"，且两边各自为政。
    connect(m_settingsPage, &SettingsPage::socksPortChanged, this, [this](int port) {
        Settings &s = Settings::instance();
        s.setSocksPort(port);
        s.save();   // 失败不阻断：本次运行仍然用内存里的值
        appendLog(QStringLiteral("SOCKS 端口：%1").arg(port));
    });
    connect(m_settingsPage, &SettingsPage::httpPortChanged, this, [this](int port) {
        Settings &s = Settings::instance();
        s.setHttpPort(port);
        s.save();
        appendLog(QStringLiteral("HTTP 端口：%1").arg(port));
    });
    // 定位方式：目前只有"名称启发式"真正实现（guessLocation 的查表），
    // 另两档留给后续任务。仍然写进 Settings —— 那是配置的权威存储，
    // 将来接上离线库/在线 API 时不必再补一次写盘逻辑。
    connect(m_settingsPage, &SettingsPage::geoModeChanged, this, [this](int mode) {
        Settings &s = Settings::instance();
        switch (mode) {
        case 1:  s.setGeoMode(Settings::GeoMode::Offline); break;
        case 2:  s.setGeoMode(Settings::GeoMode::Online); break;
        default: s.setGeoMode(Settings::GeoMode::Heuristic); break;
        }
        s.save();
        appendLog(QStringLiteral("定位方式：%1").arg(
            Settings::geoModeToKey(s.geoMode())));
    });
    // GeoIP 库更新：功能尚未实现。**明确回一句日志**而不是留空连接 ——
    // 留空的话用户点按钮没有任何反馈，会以为是界面卡了（比"未实现"更糟）。
    connect(m_settingsPage, &SettingsPage::geoUpdateRequested, this, [this] {
        appendLog(QStringLiteral("GeoIP 库更新暂未实现（当前使用名称启发式定位，不依赖该库）。"));
        statusBar()->showMessage(QStringLiteral("GeoIP 库更新暂未实现"), 5000);
    });

    // 抽屉内容区：0=概览、1=快捷切换、2=IP 详情（由 ensureDetailPageInstalled 安装）。
    // 这次显式写 setContentIndex(0) 只是把"初始停在第 0 页"写进代码，
    // 不依赖 QStackedWidget 的默认值。
    m_sheet->setContentIndex(0);

    // ---- 把「连接 / 断开」放进折叠态第四块 ----
    // 用户明确要求"连接节点放在地图下面那个抽屉那里"，所以不再放顶部条。
    auto *actionLayout = static_cast<QHBoxLayout *>(m_sheet->actionHost()->layout());
    m_startButton->setParent(m_sheet->actionHost());
    actionLayout->addWidget(m_startButton);

    // 抽屉状态变化 → 同步摘要区显示（展开时摘要仍可见，只是内容多了）。
    connect(m_sheet, &BottomSheet::snapChanged, this, [this](BottomSheet::Snap snap) {
        // 折叠时内容区被隐藏，这里把焦点还给抽屉，保证 Esc 一定收得到。
        if (snap == BottomSheet::Snap::Collapsed)
            m_sheet->setFocus(Qt::OtherFocusReason);
    });

    statusBar()->showMessage(QStringLiteral("就绪"));
}

QWidget *MainWindow::buildSidebar()
{
    // 侧栏项与 m_pageStack 的页面是**同一个索引空间**（第 i 项 ↔ 第 i 页）。
    // 这个断言是给"以后再加页面"的人看的：加了一项却忘了建页面（或反之），
    // 编译期就红，而不是等到运行期点了没反应再去翻代码。
    // 注意：它只能钉住"侧栏项数 = 设置页索引 + 1"，钉不住"pageStack 里真的
    // 加了那么多页"（那是运行期的 count()）。后者由 GUI 测试的
    // drawerOnlyOnMainPage 断言 stack->count() == 4 来兜。
    static_assert(std::size(kNavItems) == static_cast<std::size_t>(kSettingsPageIndex) + 1,
                  "kNavItems 必须与页面栈一一对应（0 主界面 / 1 节点 / 2 日志 / 3 设置）");

    auto *sidebar = new QWidget(m_host);
    sidebar->setObjectName(QStringLiteral("sidebar"));
    // 不设 setFixedWidth：F4 之后侧栏是 overlay，宽度由 syncSidebarGeometry()
    // 在每次宿主 resize 时按 kSidebarWidth 给定。用 setFixedWidth 会把宽度
    // 钉死在布局系统里，窗口极窄时它会顶出屏幕（overlay 没有布局替它收缩）。
    sidebar->setMinimumWidth(40);

    auto *layout = new QVBoxLayout(sidebar);
    layout->setContentsMargins(0, 10, 0, 10);
    layout->setSpacing(2);

    m_nav = new QListWidget(sidebar);
    m_nav->setObjectName(QStringLiteral("navList"));
    m_nav->setFrameShape(QFrame::NoFrame);
    m_nav->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_nav->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_nav->setSelectionMode(QAbstractItemView::SingleSelection);

    // 图标染色统一走 refreshNavIcons()（成员函数），**不在这里另写一套**。
    //
    // 为什么要自己染色：QListWidget 的 QSS ::item:selected 只能改**文字色**，
    // 改不到 QIcon 的颜色。既然图标是单色线条，最省事的做法就是用
    // CompositionMode_SourceIn 重新生成一张（代价是每项 32×22 的 pixmap，
    // 四个导航项之和不到 15KB，可以忽略）。
    //
    // 为什么用成员函数而不是局部 lambda：换强调色时（setAccentColor）
    // 也必须重刷图标 —— 图标是按当前色预先染好的位图，不重刷就会停在旧色。
    // 若这里用 lambda，setAccentColor 就没法复用，只能复制一份逻辑，
    // 两份逻辑迟早会漂移（这就是"改了样式图标没变"这类问题的成因）。
    for (int i = 0; i < static_cast<int>(std::size(kNavItems)); ++i) {
        const NavItem &item = kNavItems[i];
        auto *navItem = new QListWidgetItem(m_nav);
        navItem->setToolTip(QString::fromUtf8(item.title));
        navItem->setSizeHint(QSize(48, kNavItemHeight));
    }

    // 图标尺寸 == 画布尺寸（宽 32 × 高 22）：QIcon 已是完整内容区宽度，
    // 因此图标必然水平居中，且**不需要**再设 setTextAlignment / QSS text-align
    // —— 空文字条目上那两个都对图标无效（QSS 的 text-align 只影响文字）。
    m_nav->setIconSize(QSize(kNavCanvasWidth, kNavIconPixels));
    m_nav->setCurrentRow(0);
    connect(m_nav, &QListWidget::currentRowChanged, this, &MainWindow::onNavChanged);

    // 选中项变化 → 重刷整列图标（只有真实变化才重绘）。
    connect(m_nav, &QListWidget::currentRowChanged, this, [this](int) { refreshNavIcons(); });

    // 首帧：上面的 setCurrentRow(0) 发生在 connect 之前，信号已经错过，
    // 这里显式刷一次，保证启动时第 0 项就是选中色。
    refreshNavIcons();

    // 快捷键 Ctrl+,：桌面软件打开设置的通例（macOS「偏好设置」、VS Code、
    // 浏览器、GNOME 全家都是它）。侧栏齿轮从底部按钮挪进 navList 之后，
    // 键盘用户只剩这一条路，所以不能省。
    // 放在 buildSidebar() 而不是 buildUi()：它和"设置这个页面"同属侧栏职责，
    // 将来再加导航快捷键（Ctrl+1..4）也都在这里。
    auto *settingsShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+,")), this);
    settingsShortcut->setContext(Qt::WindowShortcut);
    connect(settingsShortcut, &QShortcut::activated, this, &MainWindow::onOpenSettings);

    layout->addWidget(m_nav);
    layout->addStretch(1);

    // ---- 设置入口原来是这里一个独立的齿轮 QPushButton(#sidebarAction) ----
    // 已并入 navList 的第 4 项（见 kNavItems 的说明）。这里不再放按钮：
    // 保留它就会有两套"设置入口"、两套选中态，迟早又不一致。
    // 快捷键 Ctrl+, 仍然保留（桌面软件通行约定，见下面的 QShortcut）。
    // 注：QSS 里的 QPushButton#sidebarAction 规则已无人使用，删不删由 UI 成员定
    // （本任务不动 resources/app.qss）。

    // ---- 底部状态灯 ----
    // objectName 保持 "statusDot"：QSS 里 QLabel#statusDot 与 [running="true"]
    // 变体都依赖这个名字，改名会让绿点失效。
    m_statusDot = new QLabel(sidebar);
    m_statusDot->setObjectName(QStringLiteral("statusDot"));
    m_statusDot->setFixedSize(12, 12);
    m_statusDot->setToolTip(QStringLiteral("未连接"));
    // 浅色主题下亮绿/浅灰对比不足，QSS 用 [theme="light"] 单独给一档。
    m_statusDot->setProperty("theme", Theme::isDark() ? "dark" : "light");

    auto *dotRow = new QHBoxLayout;
    dotRow->addStretch(1);
    dotRow->addWidget(m_statusDot);
    dotRow->addStretch(1);
    layout->addLayout(dotRow);

    return sidebar;
}

void MainWindow::syncSidebarGeometry()
{
    if (!m_host || !m_sidebar)
        return;

    // ---- ① 侧栏：贴左边、通高，仍是浮层（不占布局宽度）----
    //
    // 用户在下述三选一里选了「浮层但贴左侧边」：
    //   · 保持 overlay（侧栏不占布局宽度，地图从它背后铺过整窗）；
    //   · 去掉外圈空隙（原来的 margin 12 0 12 12 归零）。
    //
    // 为什么选了「方案 A：左右上下全 margin 0」而不是「方案 B：左 0、上 8、下 8」：
    //   实拍对比（/tmp 里的 offscreen grab，1280×800，宿主 1280×778）：
    //   · 方案 A：侧栏 x=0 y=0 w=64 h=778，左侧两角做直角 → 侧栏读起来是
    //     **窗口的一条边**（像 VS Code 的活动栏），地图从它右边铺开。
    //   · 方案 B：y=8 会在顶部漂出一道 8px 的地图缝。实测（offscreen grab，
    //     1280×800）那 8px 条带里 512 个像素中露出的全是地图色 (13,20,33)，
    //     而侧栏底色是 (16,17,22) —— 整条缝就是一道**亮线**，且它的左边没有
    //     任何留白与之呼应（原来左缝 12 有四周留白配套，看起来像"浮岛"）；
    //     一旦左边贴死，上下的缝就只剩"窗口没铺满"这一种读法。
    //     底部同理更糟：那 8px 直接压在抽屉顶边上，接缝被切成三段。
    //   结论：上下各留一点只在**左右也有留白**（浮岛形态）时成立；左边贴死之后
    //     上下必须一起贴死，用"左直角 + 右圆角"表达"这是贴在左边缘的一块面板"。
    //   所以取 A，并且左侧两角改直角（见 ①b）。
    //
    // 窗口宽度不足时**优先保证侧栏仍可点**：先夹侧栏自身宽度（最小 40px，
    // 仍能点中 22px 的图标），再把"侧栏宽 + 左缝 + 间距"作为抽屉的让位量。
    // 不做"窗口小于 X 就把侧栏藏起来"那种逻辑 —— 侧栏是唯一导航入口，
    // 藏起来等于把用户关在页面里出不去。
    const int hostW = m_host->width();
    const int hostH = m_host->height();
    const int sidebarW = qBound(40, kSidebarWidth, qMax(40, hostW / 4));
    const int top = kSidebarMarginVertical;
    // 通高：hostH − 上下各 0 = hostH。用 max(0, …) 而不是减法本身，
    // 是为了将来若把上下留白调回非 0 也不会出现负高度（setGeometry 会警告）。
    const int sidebarH = qMax(0, hostH - 2 * kSidebarMarginVertical);
    m_sidebar->setGeometry(kSidebarMarginLeft, top, sidebarW, sidebarH);
    // 每一次都重新 raise：抽屉的 raise() 在 MapPane::layoutChildren() 里，
    // 而 layoutChildren() 在 resize 时也会跑 —— 两者谁后跑没有保证。
    // 在这里无条件 raise 一次，侧栏就永远是浮层里最上面的那块。
    m_sidebar->raise();

    // ---- ①b 侧栏圆角：左边直角、右边圆角（UI.md §7 的 14px 只留右侧）----
    //
    // 为什么用 QRegion 遮罩而不是 QSS 的 border-radius：
    //   侧栏的底色来自 QPalette（见 applyUiOpacity：透明度要能连续调节，
    //   而 QSS 拼不出变量式 rgba，所以底色改走 palette）。QSS 的 border-radius
    //   只有在控件按 QSS 的 background 自己画底板时才生效，而这里的底色是
    //   palette 给的 —— 两个来源，圆角会失效（画出来仍是直角，只是没人报错）。
    //   QRegion 做的是"把控件可见区域裁成圆角矩形"，与底色来源无关，
    //   palette 画的底也会被一起裁圆。这是不动 app.qss 就能拿到圆角的做法。
    //   代价：每次尺寸变化重算一次（resize 时才发生，成本可忽略）。
    //
    // 为什么左侧两角必须是直角（本轮变更）：
    //   贴左边（x=0）之后，左上/左下角外侧就是**窗口边缘**。那里若还倒 14px
    //   圆角，角上会透出一块地图 —— 侧栏看起来是"悬在窗口左边外面"的一块
    //   浮岛，而不是"窗口的一条边"。左侧直角 + 右侧圆角才能同时表达
    //   "贴着左边"和"浮在地图上"这两件事。
    //   判据（实测）：grad 图上侧栏 rect 的 (x,y) 与 (x+1,y+1) 都等于侧栏底色，
    //   而 (right,top) 仍不是底色 —— 见 /tmp 的验证程序输出。
    // 判据：只需要保证右侧那两个圆角画得开，即"宽 > r 且 高 > 2r"。
    //   左侧已是直角，不再像旧版那样要求"宽 > 2r"（那要求本来是为左右都圆
    //   准备的）。当前 sidebarW 最小 40 > 14，所以这个分支实际恒走 setMask；
    //   clearMask 作为防御保留 —— 将来若把 kSidebarWidth 调得比圆角还窄，
    //   这里会静默退化成直角，而不是画出被削尖的一条边。
    if (sidebarW > kSidebarRadius && sidebarH > 2 * kSidebarRadius)
        m_sidebar->setMask(roundedRegion(m_sidebar->rect(), kSidebarRadius, CornersRight));
    else
        m_sidebar->clearMask();

    // ---- ② 抽屉左侧让位：侧栏宽 + 左缝 + 间距（本轮 = 64 + 0 + 0 = 64）----
    // 托盘给 MapPane 去夹上界（它知道自己的宽度），这里只负责算"应该让多少"。
    if (m_pane)
        m_pane->setOverlayLeftInset(kSidebarMarginLeft + sidebarW + kSidebarGap);
}

QRegion MainWindow::roundedRegion(const QRect &rect, int radius, unsigned corners)
{
    // 圆角矩形 = 中段全宽矩形 + 中间竖条 + 若干圆角（各取对应象限的 1/4 圆）。
    // corners 决定哪几个角做圆角；未选中的角保持直角（矩形边直接铺到角落）。
    //
    // 为什么不用 QPainterPath::toFillPolygon 再转 QRegion：
    //   那条路会把圆弧变成多边形近似，边缘出现锯齿状台阶。
    //   这里用 QRegion 的**圆**来拼角，圆的栅格化与 QSS border-radius 的
    //   视觉一致，且完全精确 —— 也省掉一次 path → region 的转换。
    const int r = qBound(0, radius, qMin(rect.width(), rect.height()) / 2);
    if (r <= 0)
        return QRegion(rect);

    QRegion region;
    // 中段：去掉上下各 r 的全宽矩形
    region += QRect(rect.left(), rect.top() + r, rect.width(), rect.height() - 2 * r);
    // 中间竖条：连接上下两组圆角之间的直线段。
    // 左右两侧都要按"该侧是否圆角"来缩：两侧都圆时缩 r（原行为）；
    // 某侧不圆时那一侧直接铺到边（缩 0）——否则贴边侧会留出一条 r 宽的空洞，
    // 表现为侧栏左上/左下角"缺一块"，比倒错圆角更难查。
    const int insetLeft = (corners & (CornerTopLeft | CornerBottomLeft)) ? r : 0;
    const int insetRight = (corners & (CornerTopRight | CornerBottomRight)) ? r : 0;
    region += QRect(rect.left() + insetLeft, rect.top(),
                    rect.width() - insetLeft - insetRight, rect.height());

    // 四个 1/4 圆：先造整圆 region，再与对应象限的矩形求交，只留那一块
    const QPoint centers[4] = {
        QPoint(rect.left() + r, rect.top() + r),        // 左上
        QPoint(rect.right() - r + 1, rect.top() + r),   // 右上
        QPoint(rect.left() + r, rect.bottom() - r + 1), // 左下
        QPoint(rect.right() - r + 1, rect.bottom() - r + 1), // 右下
    };
    const QRect quadrants[4] = {
        QRect(rect.left(), rect.top(), r, r),
        QRect(rect.right() - r + 1, rect.top(), r, r),
        QRect(rect.left(), rect.bottom() - r + 1, r, r),
        QRect(rect.right() - r + 1, rect.bottom() - r + 1, r, r),
    };
    // 与上面 centers/quadrants 的顺序严格对应，改数组时这里要一起改。
    const unsigned bits[4] = {CornerTopLeft, CornerTopRight, CornerBottomLeft, CornerBottomRight};
    for (int i = 0; i < 4; ++i) {
        if ((corners & bits[i]) == 0)
            continue;   // 直角：不加入圆角，矩形本身已经铺到角上
        // 2r+1 的直径让圆正好覆盖 r×r 的象限（半径 r 的栅格圆在边界上
        // 会差半像素，用 +1 补上，否则四个角各缺 1px 显示成"啃掉的小缺口"）。
        const QRegion disc(centers[i].x() - r, centers[i].y() - r, 2 * r + 1, 2 * r + 1,
                           QRegion::Ellipse);
        region += disc.intersected(QRegion(quadrants[i]));
    }
    return region;
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    // 只看宿主的尺寸变化：侧栏的 overlay 几何完全由宿主 rect 决定。
    // 不监听 QEvent::Move —— 宿主是 central widget，位置恒为 (0,0)，
    // 监听它只会让这个过滤器多一条永远不会走到的分支。
    if (watched == m_host && (event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
        syncSidebarGeometry();

        // ---- F4 的必要补丁：首帧补一次侧栏底板 ----
        //
        // 既有缺陷（实测，非本次引入）：applyUiOpacity() 里给侧栏灌的
        // QPalette::Window 底色，会在**首次 polish 时被 QSS 覆盖掉**。
        // app.qss 的 `QWidget#sidebar { background: transparent; }` 被
        // QStyleSheetStyle 解析后会把 palette 的 Window 角色改成全透明，
        // 并且顺带把 autoFillBackground 复位 —— 于是启动后侧栏是**没有底**的，
        // 只有图标和选中高亮漂在地图上（实测 grab 中央像素 = 0x00000000）。
        // 症状很隐蔽：用户调一次"界面透明度"滑块，底色又回来了
        // （setUiOpacity → applyUiOpacity 重设 palette，这一次没有被 polish 吃掉）。
        //
        // 为什么必须在 F4 里修：改动前侧栏是布局里的一列，"没有底"看起来只是
        // 一块比右边略深的区域；改动后侧栏浮在地图之上，没有底就**完全看不见**，
        // 用户会以为导航消失了。overlay 的底板是 F4 成立的前提，不是装饰。
        //
        // 为什么用 queued 调用：Show 事件到达时控件树还没 polish 完，
        // 此刻设 palette 仍会被随后的一次 polish 覆盖。排到事件循环下一轮，
        // polish 已经结束，palette 才能站住。
        //
        // 为什么只做一次：QSS 的 polish 只在控件首次上屏时跑一遍，覆盖只发生
        // 一次。之后每次 resize 都重设 palette 会白白触发一次样式重算，
        // 拖动窗口时是纯浪费。用 m_sidebarBackdropSynced 钉住，只补这一次。
        if (!m_sidebarBackdropSynced) {
            m_sidebarBackdropSynced = true;
            QMetaObject::invokeMethod(this, [this] { applyUiOpacity(); }, Qt::QueuedConnection);
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

QWidget *MainWindow::buildSheetOverview()
{
    // 抽屉内容（**只服务主界面**）。
    //
    // 展开态的版式（2026-11-29 规格）：
    //   状态行 → 双列卡片（节点 / 协议 / 速度）→ 日常操作行。
    // 原来的六格 infoCell（协议 / 地址 / 传输 / 本地端口 / 订阅用量 / 内核）
    // 已按规格删除：地址与归属地改由大型 IP 栏与 IP 详情页承担，
    // 本地端口 / 订阅用量 / 内核属于设置页或折叠态摘要，不再在展开态重复。
    auto *page = new QWidget;
    // 页面必须横向吃满抽屉内容区：否则卡片网格会缩回 sizeHint，
    // 右侧留出一条与抽屉宽度无关的空白。
    page->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 4, 0, 0);
    layout->setSpacing(12);

    // m_profileName 仍然保留（SPEC 要求 #profileName 存在，测试按它找），
    // 但不显示 —— 折叠态摘要已经写了节点名，展开态再写一遍就是重复。
    m_profileName = makeLabel(QStringLiteral("未选择节点"), "profileName", page);
    m_profileName->setVisible(false);
    // 状态行：GUI 测试依赖 #statusText 显示“已连接 / 已停止”。
    m_statusText = makeLabel(QStringLiteral("已停止"), "statusText", page);

    auto *titleRow = new QHBoxLayout;
    titleRow->setSpacing(10);
    titleRow->addWidget(m_statusText);
    titleRow->addStretch(1);
    layout->addLayout(titleRow);

    // ---- 双列卡片区：第一行 节点 / 协议；第二行 速度（右侧留空）----
    auto *grid = new QGridLayout;
    grid->setHorizontalSpacing(12);
    grid->setVerticalSpacing(12);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);

    // 节点卡：当前节点名 + 小字“已连接 / 未连接 / 未选择节点”。
    auto *nodeCard = makeInfoCard(QStringLiteral("infoCardNode"), QStringLiteral("连接节点"), page);
    auto *nodeLayout = static_cast<QVBoxLayout *>(nodeCard->layout());
    m_cardNodeValue = makeCardValue(QStringLiteral("cardNodeValue"), nodeCard);
    m_cardNodeSub = makeCardSub(QStringLiteral("cardNodeSub"), nodeCard,
                                QStringLiteral("未选择节点"));
    nodeLayout->addWidget(m_cardNodeValue);
    nodeLayout->addWidget(m_cardNodeSub);
    // 内容之后吃掉剩余高度：标题 / 值贴着卡片顶部往下排，
    // 而不是被垂直居中成一条"列表行"。
    nodeLayout->addStretch(1);

    // 协议卡：协议名 + 小字 security / transport。
    auto *protocolCard = makeInfoCard(QStringLiteral("infoCardProtocol"), QStringLiteral("连接协议"), page);
    auto *protocolLayout = static_cast<QVBoxLayout *>(protocolCard->layout());
    m_cardProtocolValue = makeCardValue(QStringLiteral("cardProtocolValue"), protocolCard);
    m_cardProtocolSub = makeCardSub(QStringLiteral("cardProtocolSub"), protocolCard,
                                    QStringLiteral("—"));
    protocolLayout->addWidget(m_cardProtocolValue);
    protocolLayout->addWidget(m_cardProtocolSub);
    protocolLayout->addStretch(1);

    // 速度卡：当前下行 / 上行 / 本轮峰值 + 大折线图。
    // 比上面两张卡更高：多一行指标 + 48px 折线图，150 起步才不显拥挤。
    auto *speedCard = makeInfoCard(QStringLiteral("infoCardSpeed"), QStringLiteral("连接速度"), page);
    speedCard->setMinimumHeight(150);
    auto *speedLayout = static_cast<QVBoxLayout *>(speedCard->layout());
    auto *speedMetrics = new QHBoxLayout;
    speedMetrics->setSpacing(24);
    speedMetrics->addWidget(makeSpeedMetric(QStringLiteral("下行"),
                                            QStringLiteral("cardSpeedDown"),
                                            &m_cardSpeedDown, speedCard));
    speedMetrics->addWidget(makeSpeedMetric(QStringLiteral("上行"),
                                            QStringLiteral("cardSpeedUp"),
                                            &m_cardSpeedUp, speedCard));
    speedMetrics->addWidget(makeSpeedMetric(QStringLiteral("本轮峰值"),
                                            QStringLiteral("cardSpeedPeak"),
                                            &m_cardSpeedPeak, speedCard));
    speedMetrics->addStretch(1);
    speedLayout->addLayout(speedMetrics);

    m_cardSpeedSparkline = new SpeedSparkline(speedCard);
    m_cardSpeedSparkline->setObjectName(QStringLiteral("cardSpeedSparkline"));
    m_cardSpeedSparkline->setMinimumHeight(48);
    m_cardSpeedSparkline->setMaximumHeight(48);
    m_cardSpeedSparkline->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_cardSpeedSparkline->setAccentColor(QColor(m_accentColor));
    speedLayout->addWidget(m_cardSpeedSparkline);
    // 折线图之下不再拉伸：指标与曲线整体贴顶，多余高度留在卡片底部。
    speedLayout->addStretch(1);

    grid->addWidget(nodeCard, 0, 0);
    grid->addWidget(protocolCard, 0, 1);
    grid->addWidget(speedCard, 1, 0);
    layout->addLayout(grid);

    // ---- 日常操作行（2026-11-28 用户反馈"常用操作都分开了"）----
    // 日常三件事：连、导入订阅、加一个节点；批量整理才去节点页。
    auto *buttonRow = new QHBoxLayout;
    buttonRow->setSpacing(8);

    auto *importButton = new QPushButton(page);
    importButton->setObjectName(QStringLiteral("sheetImportButton"));
    importButton->setText(QString());
    importButton->setToolTip(QStringLiteral("导入订阅：粘贴机场订阅链接，或直接粘贴分享链接"));
    importButton->setProperty("iconOnly", true);
    importButton->setFixedSize(40, 40);
    importButton->setIcon(makeThemedIcon(QStringLiteral(":/icons/download.svg"),
                                         Theme::palette().onPrimaryContainer, 20));
    importButton->setIconSize(QSize(20, 20));
    connect(importButton, &QPushButton::clicked, this, &MainWindow::onImportSubscriptionClicked);

    // 「新增节点」复用节点页的同一个动作（ProfilesPage::onAddClicked 走
    // 本类已有的信号），而不是在这里再写一遍粘贴-解析-落库 —— 那会变成
    // 第二条导入链路，两边的错误提示迟早不一致。
    auto *addButton = new QPushButton(page);
    addButton->setObjectName(QStringLiteral("sheetAddNodeButton"));
    addButton->setText(QString());
    addButton->setToolTip(QStringLiteral("新增节点：粘贴一条（或多条）分享链接，加入「手动添加」"));
    addButton->setProperty("iconOnly", true);
    addButton->setFixedSize(40, 40);
    addButton->setIcon(makeThemedIcon(QStringLiteral(":/icons/plus.svg"),
                                      Theme::palette().onPrimaryContainer, 20));
    addButton->setIconSize(QSize(20, 20));
    connect(addButton, &QPushButton::clicked, this, [this] {
        // 转给节点页执行：它是"新增"这件事的唯一实现点。
        if (m_profilesPage != nullptr)
            QMetaObject::invokeMethod(m_profilesPage, "onAddClicked");
    });

    buttonRow->addWidget(importButton);
    buttonRow->addWidget(addButton);
    buttonRow->addStretch(1);
    layout->addLayout(buttonRow);

    layout->addStretch(1);
    return page;
}

QWidget *MainWindow::buildQuickSwitchPage()
{
    // 抽屉内容区第 1 页：点折叠态「节点 + 协议」块后展开。
    //
    // 这一页只做一件事：**换一条节点**。所以它只有搜索框 + 节点列表，
    // 没有导入 / 删除 / 分组整理 —— 那些是节点整页的职责。
    // 选中即调用 ProfilesPage::selectProfile()，复用窗口唯一的选中链路，
    // 保证摘要、IP 块、卡片、地图全部同步（不在这里手写第二套更新）。
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 4, 0, 0);
    layout->setSpacing(10);

    auto *head = new QHBoxLayout;
    head->setSpacing(8);
    auto *title = new QLabel(QStringLiteral("节点快捷切换"), page);
    title->setObjectName(QStringLiteral("quickSwitchTitle"));
    head->addWidget(title);
    head->addStretch(1);

    auto *backButton = new QPushButton(page);
    backButton->setObjectName(QStringLiteral("quickSwitchBack"));
    backButton->setText(QString());
    backButton->setToolTip(QStringLiteral("返回概览"));
    backButton->setProperty("iconOnly", true);
    backButton->setFixedSize(40, 40);
    backButton->setCursor(Qt::PointingHandCursor);
    backButton->setIcon(makeThemedIcon(QStringLiteral(":/icons/arrow-back.svg"),
                                       Theme::palette().onSurfaceVariant, 20));
    backButton->setIconSize(QSize(20, 20));
    connect(backButton, &QPushButton::clicked, this, [this] {
        if (m_sheet)
            m_sheet->setContentIndex(0);
    });
    head->addWidget(backButton);
    layout->addLayout(head);

    auto *searchRow = new QHBoxLayout;
    searchRow->setSpacing(8);
    m_quickSwitchSearch = new QLineEdit(page);
    m_quickSwitchSearch->setObjectName(QStringLiteral("quickSwitchSearch"));
    m_quickSwitchSearch->setPlaceholderText(QStringLiteral("搜索节点 / 服务器…"));
    m_quickSwitchSearch->setClearButtonEnabled(true);
    connect(m_quickSwitchSearch, &QLineEdit::textChanged, this,
            [this](const QString &) { rebuildQuickSwitchList(); });
    searchRow->addWidget(m_quickSwitchSearch, 1);

    m_quickSwitchCount = new QLabel(page);
    m_quickSwitchCount->setObjectName(QStringLiteral("quickSwitchCount"));
    m_quickSwitchCount->setMinimumWidth(52);
    m_quickSwitchCount->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    searchRow->addWidget(m_quickSwitchCount);
    layout->addLayout(searchRow);

    m_quickSwitchList = new QListWidget(page);
    m_quickSwitchList->setObjectName(QStringLiteral("quickSwitchList"));
    m_quickSwitchList->setFrameShape(QFrame::NoFrame);
    m_quickSwitchList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_quickSwitchList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_quickSwitchList->setMinimumHeight(150);
    connect(m_quickSwitchList, &QListWidget::itemClicked, this,
            [this](QListWidgetItem *item) {
                if (!item || !(item->flags() & Qt::ItemIsEnabled))
                    return;
                const QString id = item->data(Qt::UserRole).toString();
                if (id.isEmpty())
                    return;
                // 先让节点页同步选中态（它按 id 记忆，过滤中也能对齐），
                // 再走窗口的统一回调更新主界面所有展示位。
                if (m_profilesPage)
                    m_profilesPage->selectProfile(id);
                onProfileSelected(id);
            });
    // 键盘用户：回车 / 双击同样能切换。
    connect(m_quickSwitchList, &QListWidget::itemActivated, this,
            [this](QListWidgetItem *item) {
                if (!item || !(item->flags() & Qt::ItemIsEnabled))
                    return;
                const QString id = item->data(Qt::UserRole).toString();
                if (!id.isEmpty())
                    onProfileSelected(id);
            });
    layout->addWidget(m_quickSwitchList, 1);

    m_quickSwitchEmpty = new QLabel(
        QStringLiteral("还没有节点。\n先到「节点」页导入订阅或新增一条分享链接。"), page);
    m_quickSwitchEmpty->setObjectName(QStringLiteral("quickSwitchEmpty"));
    m_quickSwitchEmpty->setAlignment(Qt::AlignCenter);
    m_quickSwitchEmpty->setWordWrap(true);
    layout->addWidget(m_quickSwitchEmpty, 1);

    return page;
}

void MainWindow::rebuildQuickSwitchList()
{
    if (!m_quickSwitchList || !m_store)
        return;

    const QString needle = m_quickSwitchSearch ? m_quickSwitchSearch->text().trimmed() : QString();
    const QVector<Profile> profiles = m_store->profiles();
    int shown = 0;

    {
        // 重建期间不发任何信号：itemClicked 只在用户真的点时才触发，
        // 这里 clear/add 属于程序行为，不需要也不该惊动选中链路。
        const QSignalBlocker blocker(m_quickSwitchList);
        m_quickSwitchList->clear();

        for (const Profile &p : profiles) {
            if (!needle.isEmpty()
                && !p.name.contains(needle, Qt::CaseInsensitive)
                && !p.server.contains(needle, Qt::CaseInsensitive)) {
                continue;
            }

            auto *item = new QListWidgetItem(
                QStringLiteral("%1    ·    %2").arg(p.name, protocolDisplayName(p.protocol)),
                m_quickSwitchList);
            item->setData(Qt::UserRole, p.id);
            item->setToolTip(QStringLiteral("%1:%2").arg(p.server).arg(p.port));
            if (!isKernelSupported(p.protocol)) {
                item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
                item->setToolTip(QStringLiteral("%1（内核不支持该协议）")
                                     .arg(QStringLiteral("%1:%2").arg(p.server).arg(p.port)));
            }
            ++shown;
        }

        m_quickSwitchList->setVisible(shown > 0);
        m_quickSwitchEmpty->setVisible(shown == 0);
    }

    if (m_quickSwitchCount) {
        m_quickSwitchCount->setText(needle.isEmpty()
                                        ? QStringLiteral("%1 个").arg(shown)
                                        : QStringLiteral("%1/%2").arg(shown).arg(profiles.size()));
    }

    syncQuickSwitchSelection();
}

void MainWindow::syncQuickSwitchSelection()
{
    if (!m_quickSwitchList)
        return;

    // 只更新加粗与当前行，不重建列表 —— 否则用户在节点页切换时，
    // 抽屉里的滚动位置会被无谓地重置。
    const QSignalBlocker blocker(m_quickSwitchList);
    for (int i = 0; i < m_quickSwitchList->count(); ++i) {
        QListWidgetItem *item = m_quickSwitchList->item(i);
        const bool current = item->data(Qt::UserRole).toString() == m_selectedProfileId;
        QFont font = item->font();
        if (font.bold() != current) {
            font.setBold(current);
            item->setFont(font);
        }
        if (current)
            m_quickSwitchList->setCurrentItem(item);
    }
}

void MainWindow::showQuickSwitch()
{
    if (!m_sheet)
        return;

    rebuildQuickSwitchList();
    m_sheet->setContentIndex(1);
    // 折叠态点击节点块 → 必须真的"展开"快捷切换界面；
    // 已经是半开 / 全开时不再打断用户当前高度。
    if (m_sheet->snap() == BottomSheet::Snap::Collapsed)
        m_sheet->setSnap(BottomSheet::Snap::Half, true);

    if (m_quickSwitchSearch) {
        m_quickSwitchSearch->setFocus(Qt::OtherFocusReason);
        m_quickSwitchSearch->selectAll();
    }
}

QWidget *MainWindow::wrapFullPage(QWidget *content)
{
    // 整页外框：让"非地图页"从侧栏右边开始，并统一页边距节奏。
    //
    // 为什么需要这一层（而不是直接把页面 addWidget 进 m_pageStack）：
    //   ① 侧栏是**浮层**，不占布局宽度（见 MainWindow.h 的说明）。地图页为此
    //      把抽屉的 left 让到 64（64 侧栏 + 0 左缝 + 0 间距）；非地图页如果
    //      从 x=0 铺满，内容就会整片压在侧栏下面 —— 用户看到的是"侧栏浮在文字上面"，
    //      左上角那片字还永远点不到、读不全。所以整页页面必须自己让出同一条缝。
    //   ② 整页需要一块**页面底板**。上一版内容活在抽屉里，抽屉自带底板；
    //      升为整页后若让内容直接漂在壁纸上，列表/输入框会散成"没有容器的控件"，
    //      "页面 < 面板 < 列表凹槽"这三级层次就断了。
    //
    // 为什么左让位用常量算、而不是读侧栏实测宽度：
    //   两者必须一致才不会出现"抽屉对齐了、页面没对齐"。而 syncSidebarGeometry()
    //   在窗口极窄时会把侧栏夹到 40px —— 那种情况下抽屉会让位得更少（永远跟着侧栏走），
    //   整页页面若钉死 64 反而更安全：极窄时多让一点不会让内容不可用，
    //   少让则会压住侧栏（不可点）。这里选"宁可多让"。
    //
    // 为什么这里**不限制**内容最大宽度：
    //   节点列表与日志页的价值恰恰在"能铺开"（用户的原话："列表可以铺满"、
    //   "全屏后能显示更多行"）。需要收窄的是表单类页面（设置页），
    //   而那个限制属于设置页自己（SettingsPage 的 kFormMaxWidth），
    //   放在这里会让三个页面被迫共用同一个尺度，反而做不对。
    auto *outer = new QWidget;
    outer->setObjectName(QStringLiteral("pageSurface"));
    // 底板跟着 uiOpacity 变，所以底色交给 QPalette（与侧栏同一套做法）：
    //   · QSS 拼不出变量式 rgba（alpha 要能连续调），
    //   · 而给整页 setStyleSheet 会屏蔽这棵子树对 app.qss 的继承
    //     （实测过：透明度一调，卡片/按钮/列表选中态全失效）。
    //   QPalette 不参与 QSS 级联，是这里唯一干净的做法 —— 灌值点在 applyUiOpacity()。
    outer->setAutoFillBackground(true);
    m_pageSurfaces.append(outer);

    auto *outerLayout = new QVBoxLayout(outer);
    outerLayout->setContentsMargins(kSidebarMarginLeft + kSidebarWidth + kSidebarGap
                                        + kPageMarginLeft,
                                    kPageMarginTop,
                                    kPageMarginRight,
                                    kPageMarginBottom);
    outerLayout->setSpacing(0);

    outerLayout->addWidget(content, 1);
    return outer;
}

QWidget *MainWindow::buildProfilesPage()
{
    // 「节点」页已拆成独立组件（src/ProfilesPage.*），这里只负责两件事：
    //   ① 建出来交给页面栈；
    //   ② 把它的**窗口级**信号接回 MainWindow。
    //
    // 为什么搬走：这一页自己有一整套状态（分组树展开/折叠、多选、过滤串、
    // 选中记忆、右键菜单上下文），而用户投诉的两个问题（"删不掉" / "不分组"）
    // 恰好都在这里。留在 2300 行的 MainWindow 里，任何一个"重建列表"的调用点
    // 都可能顺手搅乱别的页面的状态（上一轮"过滤时动了数据源"就是这么发生的）。
    // 搬走后的边界很清楚：
    //   · ProfilesPage 只认 ProfileStore，自己管树、管过滤、管增删；
    //   · 需要窗口能力的事（弹导入框 / 发 HTTP 刷新订阅 / 写日志 / 状态栏）
    //     一律通过信号回到窗口 —— 这样"导入"永远只有一条实现。
    m_profilesPage = new ProfilesPage;

    // 选中节点变化 → 抽屉摘要 / 卡片 / 地图标记同步（原构造函数里的 lambda）。
    connect(m_profilesPage, &ProfilesPage::profileSelectionChanged,
            this, &MainWindow::onProfileSelected);
    // 节点页的「导入订阅」按钮：复用窗口的导入流程（弹框 / 解析 / 落库 / 流量条）。
    connect(m_profilesPage, &ProfilesPage::importRequested,
            this, &MainWindow::onImportSubscriptionClicked);
    // 订阅右键「刷新这个订阅」：由窗口发起 HTTP，复用同一条导入链路。
    connect(m_profilesPage, &ProfilesPage::refreshSubscriptionRequested,
            this, &MainWindow::refreshSubscriptionById);
    connect(m_profilesPage, &ProfilesPage::logMessage, this, &MainWindow::appendLog);
    connect(m_profilesPage, &ProfilesPage::statusMessage, this,
            [this](const QString &text, int timeoutMs) {
                statusBar()->showMessage(text, timeoutMs);
            });

    // ---- SPEC B10：删除"正在连接"的节点必须先断开 ----
    //
    // 节点页不能直接调 ConnectionController（它不持有控制器，见 ProfilesPage.h
    // 的边界说明），所以这里给两根线：
    //   ① 一个**回调**告诉它"现在连的是哪个 id"（传回调而不是 id 快照：
    //      连接目标随时会变，缓存一份就是第二份真相）；
    //   ② 一个信号接收它的"请先断开"请求。
    m_profilesPage->setConnectedProfileIdProvider([this]() -> QString {
        if (!m_conn)
            return QString();
        // 只把"真的连着"的情况算进来：Disconnecting 之后节点已经不归它管了，
        // Failed 更是没连上 —— 这两种都不该触发"正在连接"的确认框。
        const auto state = m_conn->state();
        if (state != ConnectionController::State::Connected
            && state != ConnectionController::State::Connecting) {
            return QString();
        }
        return m_conn->activeProfileId();
    });
    connect(m_profilesPage, &ProfilesPage::disconnectRequested, this,
            [this](const QString &reason) {
                appendLog(reason);
                statusBar()->showMessage(reason, 6000);
                // 用**同步**断开：删除紧接着就要清 store，把断开丢到异步队列里
                // 会让"删完节点"和"内核还在"重叠更久，而那正是这个 bug 的样子。
                if (m_conn)
                    m_conn->disconnect();
            });

    return m_profilesPage;
}

QWidget *MainWindow::buildLogPage()
{
    // 日志页（**整页**，侧栏第 3 项）。
    //
    // 与上一版的差别：
    //   ① 它是独立整页，不再塞在抽屉里 —— 日志本来就是"要看得多"的界面，
    //      塞进 40% 高的抽屉只能看七八行，而这页现在能看 30+ 行；
    //   ② 顶部那个"过滤日志…"输入框在上一版是**死的**（建了但从没接线，
    //      用户输入任何内容都没反应）。本次顺手接上：它不只是装饰，
    //      而且是这个页面唯一的检索手段 —— 出问题时用户第一件事就是搜关键字。
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(14);

    auto *topRow = new QHBoxLayout;
    topRow->setSpacing(12);
    topRow->addWidget(makeLabel(QStringLiteral("日志"), "pageTitle", page));
    topRow->addStretch(1);
    // 清空按钮：日志是持续追加的，用户搜完想回到"全部"却不想手动删字。
    auto *clearButton = new QPushButton(page);
    clearButton->setObjectName(QStringLiteral("logClearButton"));
    clearButton->setText(QString());
    clearButton->setToolTip(QStringLiteral("清空当前日志"));
    clearButton->setProperty("iconOnly", true);
    clearButton->setFixedSize(40, 40);
    clearButton->setIcon(makeThemedIcon(QStringLiteral(":/icons/trash.svg"),
                                        Theme::palette().onSurfaceVariant, 20));
    clearButton->setIconSize(QSize(20, 20));
    connect(clearButton, &QPushButton::clicked, this, [this] {
        // 清空**两份**：全量行与视图。只清视图的话，下一次 rebuildLogView()
        // （比如用户改一下过滤词）会把刚清掉的日志又全倒回来 ——
        // 那种"清空失败"的观感比没有清空按钮更糟。
        m_logLines.clear();
        rebuildLogView();
    });
    topRow->addWidget(clearButton);

    // 页头：标题 + 一句说明（Material 3 页面的 supporting text）。
    auto *header = new QVBoxLayout;
    header->setContentsMargins(0, 0, 0, 0);
    header->setSpacing(2);
    header->addLayout(topRow);
    header->addWidget(makeLabel(QStringLiteral("内核输出与连接事件，按时间顺序追加。"),
                                "pageSubtitle", page));
    layout->addLayout(header);

    // 过滤行：输入框 + 右侧命中计数（与节点页的 N/M 同一套读法）。
    auto *filterRow = new QHBoxLayout;
    filterRow->setSpacing(8);

    auto *search = new QLineEdit(page);
    search->setObjectName(QStringLiteral("logSearch"));
    search->setPlaceholderText(QStringLiteral("过滤日志…（空格分隔多个关键字，全部命中才显示）"));
    search->setClearButtonEnabled(true);
    // 实时过滤：与节点页同理，几千行以内的 substring 匹配是微秒级，不需要防抖。
    // 注意这里调的是 rebuildLogView()（全量重建），**不是** appendLogToView()：
    // 过滤串一变，屏幕上该显示哪些行就整体变了，只能重建。
    connect(search, &QLineEdit::textChanged, this, [this](const QString &) {
        m_logFilter = logFilterTerms();
        rebuildLogView();
    });
    filterRow->addWidget(search, 1);

    m_logCountLabel = new QLabel(page);
    m_logCountLabel->setObjectName(QStringLiteral("logCount"));
    m_logCountLabel->setMinimumWidth(72);
    m_logCountLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_logCountLabel->setToolTip(QStringLiteral("显示行数 / 总行数"));
    // 颜色与等宽字体由 app.qss 的 QLabel#logCount 统一给（跟随主题），
    // 不再写控件级样式表 —— 那会屏蔽主题切换。
    filterRow->addWidget(m_logCountLabel);
    layout->addLayout(filterRow);

    m_logView = new QPlainTextEdit(page);
    m_logView->setObjectName(QStringLiteral("logView"));
    m_logView->setReadOnly(true);
    // 上限按"行"算而不是按字节：用户关心的是能往回翻多少条。
    // 5000 条在整页高度下能翻很久，同时把内存钉在约 1 MB 以内。
    m_logView->setMaximumBlockCount(kMaxLogLines);
    // 字族由 app.qss 的 QPlainTextEdit#logView 统一给（等宽）；
    // 这里只把"行距不要太挤"交给 QSS 的 padding，不在这里造第二套样式。

    // 空状态：日志页在"刚启动 / 清空 / 过滤无命中"时会是一整块深色空白。
    // 空白本身不传递任何信息（用户分不清"没日志"还是"界面坏了"），
    // 所以这里放一个与节点页同源的空状态，给出"日志从哪来"的解释。
    m_logStage = new QStackedWidget(page);
    m_logStage->setObjectName(QStringLiteral("logStage"));
    m_logStage->addWidget(m_logView);

    auto *empty = new QWidget(m_logStage);
    empty->setObjectName(QStringLiteral("emptyState"));
    auto *emptyLayout = new QVBoxLayout(empty);
    emptyLayout->setContentsMargins(32, 32, 32, 32);
    emptyLayout->setSpacing(8);
    emptyLayout->addStretch(1);

    auto *emptyIcon = new QLabel(empty);
    emptyIcon->setObjectName(QStringLiteral("emptyStateIcon"));
    emptyIcon->setAlignment(Qt::AlignCenter);
    m_logEmptyIcon = emptyIcon;
    emptyIcon->setPixmap(makeThemedIcon(QStringLiteral(":/icons/log.svg"),
                                        Theme::palette().textTertiary, 44)
                             .pixmap(44, 44));
    emptyLayout->addWidget(emptyIcon);

    m_logEmptyTitle = new QLabel(empty);
    m_logEmptyTitle->setObjectName(QStringLiteral("emptyStateTitle"));
    m_logEmptyTitle->setAlignment(Qt::AlignCenter);
    emptyLayout->addWidget(m_logEmptyTitle);

    m_logEmptyHint = new QLabel(empty);
    m_logEmptyHint->setObjectName(QStringLiteral("emptyStateHint"));
    m_logEmptyHint->setAlignment(Qt::AlignCenter);
    m_logEmptyHint->setWordWrap(true);
    m_logEmptyHint->setMaximumWidth(360);
    m_logEmptyHint->setMinimumWidth(200);
    // 同节点页：addWidget 带 Qt::AlignHCenter 会让布局按单行高度分配，
    // wordWrap 的第二行与第一行重叠。用 HBox + 两侧 stretch 居中。
    auto *hintRow = new QHBoxLayout;
    hintRow->setContentsMargins(0, 0, 0, 0);
    hintRow->setSpacing(0);
    hintRow->addStretch(1);
    hintRow->addWidget(m_logEmptyHint, 0);
    hintRow->addStretch(1);
    emptyLayout->addLayout(hintRow);
    emptyLayout->addStretch(1);

    m_logStage->addWidget(empty);
    layout->addWidget(m_logStage, 1);

    // 首帧判定一次：启动阶段若一条日志都还没写，直接显示空状态；
    // 之后由 appendLogToView() / rebuildLogView() 维护。
    updateLogEmptyState();

    return page;
}

QStringList MainWindow::logFilterTerms() const
{
    // 过滤串的唯一出处：日志页的输入框。
    // 抽成函数的原因：appendLogToView() 与 rebuildLogView() 都要用同一份规则，
    // 两处各解析一遍 `split(' ')` 迟早会漂移（比如一边加了 trim 一边没加）。
    auto *search = findChild<QLineEdit *>(QStringLiteral("logSearch"));
    if (!search)
        return {};
    return search->text().split(QLatin1Char(' '), Qt::SkipEmptyParts);
}

bool MainWindow::logLineMatches(const QString &line) const
{
    // 空格分隔的多个关键字是 **AND** 语义：全部命中才显示。
    //
    // 为什么是 AND 不是 OR：用户搜 "error xray" 想找的是"和 xray 有关的错误"；
    // OR 会把所有 error 行和所有 xray 行一起倒出来，等于没过滤。
    // 这也是 grep 管道的默认直觉（`grep error | grep xray`）。
    for (const QString &term : m_logFilter) {
        if (!line.contains(term, Qt::CaseInsensitive))
            return false;
    }
    return true;
}

void MainWindow::appendLogToView(const QString &line)
{
    if (!m_logView)
        return;
    if (!logLineMatches(line))
        return;   // 被过滤掉了：不写进视图，但**已经**进了 m_logLines（可被搜回来）

    // 追加前先记住"用户是不是已经贴在底部"。
    //   为什么不无脑 appendPlainText()：QPlainTextEdit 在 append 时如果滚动条
    //   不在底部，会自动跳到新行 —— 用户正在往回翻日志会被打断，
    //   表现为"刚滚上去看错误，一秒后又被弹回底部"。
    //   正确行为是终端那种：贴在底部才跟随，翻上去了就停在原地。
    QScrollBar *bar = m_logView->verticalScrollBar();
    const bool atBottom = bar->value() >= bar->maximum() - 2;
    m_logView->appendPlainText(line);
    if (atBottom)
        bar->setValue(bar->maximum());
    updateLogEmptyState();
}

void MainWindow::rebuildLogView()
{
    if (!m_logView)
        return;

    // 全量重建：只在"过滤串变了"和"清空"这两个时机调用。
    // 平时追加日志走 appendLogToView()（增量），不要在这里逐条重排 5000 行。
    QStringList visible;
    visible.reserve(m_logLines.size());
    for (const QString &line : m_logLines) {
        if (logLineMatches(line))
            visible.append(line);
    }
    m_logView->setPlainText(visible.join(QLatin1Char('\n')));
    // 过滤后滚到底：最新日志在末尾，看日志的习惯是从下往上看。
    m_logView->moveCursor(QTextCursor::End);
    m_logView->ensureCursorVisible();

    if (m_logCountLabel) {
        // 形如 "12/340"；总数为 0 时留空（新建用户看到 "0/0" 只会困惑，
        // 与节点页的 N/M 口径一致）。
        m_logCountLabel->setText(m_logLines.isEmpty()
                                     ? QString()
                                     : QStringLiteral("%1/%2").arg(visible.size()).arg(m_logLines.size()));
    }

    updateLogEmptyState();
}

void MainWindow::updateLogEmptyState()
{
    if (!m_logStage || !m_logView)
        return;

    // document()->isEmpty() 比 "visible.isEmpty()" 更可靠：
    // 清空、过滤、追加三条路径最终都会落到文档内容上，这里只认最终事实。
    const bool hasText = !m_logView->document()->isEmpty();
    if (hasText) {
        if (m_logStage->currentIndex() != 0)
            m_logStage->setCurrentIndex(0);
        return;
    }

    // 两种"空"要分开说：本来就没有日志 vs 过滤把日志全滤掉了。
    //
    // 只有「库里确实有日志，且过滤词非空」才是"没有匹配"；
    // 其余一律是"暂无日志"。反例（QA 指出）：用户点「清空」时搜索框里的词
    // 不会被清掉，若只看 m_logFilter，清空后会误报"没有匹配的日志" ——
    // 实际是没有日志，不是没匹配上。
    if (m_logLines.isEmpty() || m_logFilter.isEmpty()) {
        if (m_logEmptyTitle)
            m_logEmptyTitle->setText(QStringLiteral("暂无日志"));
        if (m_logEmptyHint)
            m_logEmptyHint->setText(QStringLiteral("连接节点或导入订阅后，内核输出会显示在这里。"));
    } else {
        if (m_logEmptyTitle)
            m_logEmptyTitle->setText(QStringLiteral("没有匹配的日志"));
        if (m_logEmptyHint)
            m_logEmptyHint->setText(QStringLiteral("当前过滤条件没有命中任何一行，清空过滤词即可查看全部。"));
    }

    if (m_logStage->currentIndex() != 1)
        m_logStage->setCurrentIndex(1);
}

void MainWindow::showPage(int pageIndex)
{
    if (!m_pageStack)
        return;

    // 越界夹回合法区间而不是直接返回：调用方（导航 / 快捷键 / 未来入口）
    // 传错索引时，最差的结果应该是"停在一个有效页面"，而不是"界面不动、日志无声"。
    const int pageCount = m_pageStack->count();
    if (pageCount <= 0)
        return;
    const int page = qBound(0, pageIndex, pageCount - 1);

    // ① 页面切换：右侧那一叠只换一页。
    //
    // 这是本轮重构的核心。上一版这里做的是"切抽屉内容 + 把抽屉拉起来"，
    // 于是节点 / 日志 / 设置永远活在那个 320~600px 宽的抽屉里 ——
    // 用户的原话是"怎么所有界面都有那个抽屉"。
    // 现在抽屉只是页 0（MapPane）内部的一个控件，切到页 1/2/3 时它**结构上**
    // 就不在屏幕上了，不需要任何显隐代码去"把它藏起来"。
    m_pageStack->setCurrentIndex(page);

    // ② 抽屉档位：**故意不在这里设**。
    //
    // 上一版每次切页都 setSnap(Expanded/Half)：那是"抽屉里装四页"时代的补丁
    // （设置页在抽屉里装不下，所以进设置页就把抽屉拉到 88%）。现在设置页是整页，
    // 这个理由消失了；而"每次回主界面都把用户拖过的抽屉高度重置"是纯粹的反效果
    // —— 用户拉开抽屉看详情，去日志页转一圈回来，抽屉又缩回去了。
    // 所以初始档只在 buildUi() 里给一次（Half），之后完全交给用户
    // （拖动 / 滚轮 / 双击循环 / Esc 折叠），切页不再干扰它。
    // 切回主界面时抽屉贴底的几何由 MapPane::layoutChildren() 在 resize/绘制时重算。

    // ③ 地图显隐：地图只在「主界面（页 0）」显示（用户要求）。
    //
    // 注意这一条现在**不是**"页面之间的差别"的主手段 —— 页面切换本身就会
    // 把整个 MapPane（含地图）移出屏幕。这里仍然显式设一次，有两个理由：
    //   ① 测试与其它代码用 isMapVisible() 判断"当前是不是主界面"，
    //      它是一个有语义的状态位，不能因为"反正看不见"就让它永远为 true；
    //   ② 淡出/淡入是 MapView 的 contentOpacity 通道（与"地图透明度"设置共用），
    //      切回主界面时要靠它把透明度恢复到用户设定值（见下面第 ④ 步）。
    //
    //    ⚠️ 整个工程里**只有这一处**决定地图显隐。上一版在 onNavChanged 和
    //    onOpenSettings 里各写一遍，从齿轮进设置页的那条路径就漏了 —— 这正是
    //    上一轮修过的 bug。新增页面/入口时请调 showPage，不要自己 setMapVisible。
    const bool onMapPage = (page == kOverviewPageIndex);
    if (m_pane)
        m_pane->setMapVisible(onMapPage);

    // ④ 从别的页面回到地图页后，把用户设置的地图透明度补回去
    //    （MapPane 的淡入动画会把它落到 1.0，见实现处的说明）。
    if (onMapPage)
        restoreMapOpacityAfterFadeIn();

    // ⑤ 侧栏选中态：页面若是被"别的入口"切过来的（快捷键 Ctrl+, / 以后可能的深链接），
    //    侧栏必须跟着跳到对应项，否则又会出现"停在节点页却显示设置"。
    //    用 setCurrentRow 而不是 blockSignals：目的就是让 onNavChanged 也跑一遍
    //    （它此刻只是重复设置同一页，幂等），保持"侧栏 ↔ 页面"永远同源。
    if (m_nav && m_nav->currentRow() != page)
        m_nav->setCurrentRow(page);
}

void MainWindow::restoreMapOpacityAfterFadeIn()
{
    // 为什么需要这一步（一个真实的坑）：
    //   MapPane::setMapVisible() 的过场动画写在 MapView 的**同一个** contentOpacity
    //   通道上（切换与用户调透明度共用一条渲染路径，本身是对的）。
    //   代价是淡入结束时它把透明度落到 1.0 —— 用户若把地图透明度设成 60%，
    //   从日志页切回地图后会看到地图突然变 100%，像"设置被重置了"。
    //   过场动画 180ms，这里留 40ms 余量后把用户的值补回去。
    //   MapPane 不在本任务的写权限内，所以只能从外侧补。
    QTimer::singleShot(220, this, [this] {
        if (!m_pane || !m_map || !m_pane->isMapVisible())
            return;   // 这 220ms 内用户又切走了 → 别把地图按回来
        m_map->setContentOpacity(m_mapOpacity / 100.0);
    });
}

void MainWindow::onNavChanged(int index)
{
    if (index < 0)
        return;
    showPage(index);
}

void MainWindow::onOpenSettings()
{
    // 侧栏齿轮按钮已并入 navList 第 4 项，正常点击走的是 onNavChanged。
    // 这个入口保留给快捷键（Ctrl+,）与以后可能的深链接，仍然**只**调 showPage ——
    // 本轮修的 bug 就是这里曾经自己手写两行、漏了地图显隐那一行。
    showPage(kSettingsPageIndex);
}

void MainWindow::setMapOpacity(int percent)
{
    m_mapOpacity = qBound(0, percent, 100);

    // 只在"地图正显示着"的时候改渲染透明度。
    //
    // 为什么必须判断：MapPane 的淡出/淡入动画和这里的"地图透明度"共用
    // MapView 的同一个 contentOpacity 通道（MapPane.h 的设计如此）。
    // 若在设置页拖着透明度滑块却直接写 contentOpacity，等于把刚淡出到 0 的
    // 地图又画回来了 —— 症状是"在设置页调透明度，地图从后面冒出来"。
    // 记下值即可，切回地图页时由 restoreMapOpacityAfterFadeIn() 补上。
    if (!m_pane || m_pane->isMapVisible())
        m_map->setContentOpacity(m_mapOpacity / 100.0);

    // 落盘只在「用户真的动了滑块」时发生。
    //   SettingsPage 那边已经写过一次 QSettings（界面回显用），这里补的是
    //   Settings 单例（连接逻辑的权威）；启动时灌初值和切页补透明度都置了
    //   m_syncingAppearance，不会把默认值刻进磁盘。
    if (m_syncingAppearance)
        return;
    Settings &s = Settings::instance();
    s.setMapOpacity(m_mapOpacity / 100.0);
    s.save();
}

void MainWindow::setUiOpacity(int percent)
{
    // 下限 30%：再低面板几乎看不见，用户会失去"点回设置"的能力。
    m_uiOpacity = qBound(SettingsPage::kMinUiOpacity, percent, 100);
    applyUiOpacity();

    if (m_syncingAppearance)
        return;
    Settings &s = Settings::instance();
    s.setUiOpacity(m_uiOpacity / 100.0);
    s.save();
}

void MainWindow::applyUiOpacity()
{
    // 底板 alpha：30% → 76，100% → 255。
    const int alpha = qRound(m_uiOpacity * 255.0 / 100.0);

    // ---- 统一给容器灌一份样式表 ----
    // 为什么不在每个控件上单独 setStyleSheet：
    //   每个控件一份样式表会让 Qt 为每个控件单独维护一个 QSS 引擎，
    //   样式重算走 O(n) 的控件遍历，性能差且难维护。
    //   这里维护一份带占位符的基准串，替换后整体 setStyleSheet 给容器，
    //   子控件通过选择器命中，只走一次样式重算。
    // ⚠️ 这里**不能**用 m_host->setStyleSheet() 来控制透明度。
    //
    // 踩过的坑（实测确认）：控件级 setStyleSheet 的优先级高于
    // qApp->setStyleSheet()，而且它只对**该控件子树**生效 —— 一旦给 m_host
    // 灌一份只含 `QWidget#sidebar{...}` 的样式表，宿主子树里所有依赖
    // app.qss 的规则（#primaryButton 渐变 / #navList::item:selected
    // 等）全部失效。症状是"换色和透明度都不生效、卡片完全透明"，
    // 因为 Qt 会认为该子树已有自己的样式表就不再从 app 级继承那些规则。
    //
    // 正确做法：侧栏的 alpha 通过**动态属性**告诉 QSS 用哪个 alpha，
    // 让 app.qss 里的 `QWidget#sidebar[panelAlpha="N"]` 选择器命中。
    // 这样只有一条规则变化，其余规则仍然由 app.qss 提供。
    // 用 palette 而不是样式表来调侧栏透明度。
    // QPalette 是"画控件时查的颜色表"，不参与 QSS 的级联优先级，
    // 因此不会像 setStyleSheet 那样把 app.qss 的规则整片屏蔽掉。
    // 前提：侧栏自身设了 WA_StyledBackground（QSS 的 background-color 才会生效），
    //       这里我们改为让 QSS 保持"不设底色"，由 palette 提供 Window 色。
    // 底板颜色跟随主题（深色 #12151A / 浅色 #FFFFFF），alpha 由 uiOpacity 决定。
    const Theme::Palette &theme = Theme::palette();
    if (m_sidebar) {
        QColor sidebarColor = theme.sidebar;
        sidebarColor.setAlpha(alpha);
        QPalette pal = m_sidebar->palette();
        pal.setColor(QPalette::Window, sidebarColor);
        m_sidebar->setPalette(pal);
        m_sidebar->setAutoFillBackground(true);
        m_sidebar->update();
    }

    // 抽屉底板是自绘的（只有上方两个圆角），QSS 管不到，单独灌 alpha。
    if (m_sheet)
        m_sheet->applyPanelAlpha(alpha);

    // 非地图页（页 1..3）的整页底板：同样走 palette，理由见 wrapFullPage()。
    //
    // 整页底板色也来自主题（深色 #0B0D11 / 浅色 #F7F9FC），比侧栏暗一档：
    //   · 侧栏是"浮在最上层的 chrome"，页面是"内容井"，暗的井 + 亮的浮层
    //     是桌面软件的通行层级（VS Code / Figma 都是这个方向）；
    //   · 若两者同色，侧栏浮在整页上时只剩那条 1px 描边可辨 —— 视觉上
    //     "导航条被页面吞掉"。浅色主题里 pageSurface 同样比白色侧栏暗一档。
    for (QWidget *surface : std::as_const(m_pageSurfaces)) {
        if (!surface)
            continue;
        QColor surfaceColor = theme.pageSurface;
        surfaceColor.setAlpha(alpha);
        QPalette pal = surface->palette();
        pal.setColor(QPalette::Window, surfaceColor);
        surface->setPalette(pal);
        surface->update();
    }
}

void MainWindow::setWallpaper(const QString &path)
{
    if (path.isEmpty()) {
        m_host->clearWallpaper();
        return;
    }

    // 加载失败不弹窗（非阻断口径）：WallpaperHost 会自动退回主题默认渐变。
    if (!m_host->setWallpaper(path))
        statusBar()->showMessage(QStringLiteral("壁纸加载失败：%1").arg(path), 5000);
}

void MainWindow::loadStoredAppearance()
{
    // 启动时把持久化的外观设置应用上。
    // 用显式 ("Xraya","Xraya") 而不是无参 QSettings，避免依赖 main.cpp 的调用顺序 ——
    // Settings::makeUiSettings() 用的就是这一组固定参数，两边必须一致才能读到同一份。
    QSettings qs;

    // 置位期间不回写（见 m_syncingAppearance 的说明）：
    // 否则"启动 = 把当前值当默认值写一遍"，以后改默认值对老用户永远不生效。
    // 也正因为置位，setMapOpacity 在这段里不会去碰地图渲染通道 ——
    // 启动时地图本来就该可见，透明度该立刻生效，所以这里显式补一次。
    m_syncingAppearance = true;
    setMapOpacity(qs.value(QStringLiteral("ui/mapOpacity"), 100).toInt());
    setUiOpacity(qs.value(QStringLiteral("ui/uiOpacity"), 100).toInt());
    setWallpaper(qs.value(QStringLiteral("ui/wallpaperPath")).toString());
    m_syncingAppearance = false;

    // 上面 setMapOpacity 在置位期间不动渲染通道（见那里的说明），而启动时
    // 地图就是可见的，透明度必须立刻生效 —— 这里补一次真实绘制。
    m_map->setContentOpacity(m_mapOpacity / 100.0);

    // 强调色：默认 Google 蓝，用户改过就用改过的
    setAccentColor(qs.value(QStringLiteral("ui/accentColor"), Theme::defaultAccent()).toString());
}

void MainWindow::syncConnectionSettingsFromQSettings()
{
    // 为什么需要这一次"单向合并"：
    //   · SettingsPage 把端口 / 定位方式写在 QSettings（net/socksPort 等）；
    //   · ConnectionController 只认 Settings 单例（settings.json）。
    //   老版本留下的 QSettings 值若不合并进来，用户会在设置页看到 2080、
    //   实际连接却走 10808 —— 这是最难查的一类 bug（界面说的是 A，行为是 B）。
    //   只在启动时合并一次：运行期由设置页的信号直接写 Settings，不必反复搬。
    //   不覆盖的原则：QSettings 里没有这个键就完全不动 Settings（尊重 json 里的值）。
    QSettings qs;
    Settings &s = Settings::instance();
    bool changed = false;

    if (qs.contains(QStringLiteral("net/socksPort"))) {
        s.setSocksPort(qs.value(QStringLiteral("net/socksPort")).toInt());
        changed = true;
    }
    if (qs.contains(QStringLiteral("net/httpPort"))) {
        s.setHttpPort(qs.value(QStringLiteral("net/httpPort")).toInt());
        changed = true;
    }
    if (qs.contains(QStringLiteral("geo/mode"))) {
        switch (qs.value(QStringLiteral("geo/mode")).toInt()) {
        case 1:  s.setGeoMode(Settings::GeoMode::Offline); break;
        case 2:  s.setGeoMode(Settings::GeoMode::Online); break;
        default: s.setGeoMode(Settings::GeoMode::Heuristic); break;
        }
        changed = true;
    }
    // 内核路径不在这里合并：它已由构造函数的 CoreLocator 统一处理
    // （Settings 权威 + QSettings 旧兼容），这里再搬一次只会把自动定位的
    // 结果用旧的、可能无效的 QSettings 值覆盖掉。

    // 合并完再落一次盘，让 settings.json 与界面从此只有一个真相。
    // 没有可合并的键就不写 —— 每次启动都重写一遍配置文件既无意义，
    // 也会在只读环境里刷出一堆无害但吵人的失败。
    if (changed)
        s.save();
}

QString MainWindow::iconResourceForRow(int row)
{
    if (row < 0 || row >= static_cast<int>(std::size(kNavItems)))
        return QString();
    return QString::fromLatin1(kNavItems[row].icon);
}

void MainWindow::setAccentColor(const QString &hex)
{
    // 强调色可调（用户要求："默认是紫，然后用户可以调"）。
    //
    // 实现已经收敛到 Theme：QSS 模板里的 @PRIMARY@ 系列占位符由
    // Theme::apply() 一次性替换，不再在界面层做"三段字符串替换"。
    // 好处是十进制 rgba(...) 那种漏替换的坑从根上不存在了 ——
    // 模板里根本没有写死的紫色字面量。
    const QColor base(hex);
    if (!base.isValid())
        return;

    m_accentColor = base.name();

    Theme::apply(*qApp,
                 m_themeMode == 1 ? Theme::Mode::Light : Theme::Mode::Dark,
                 base);

    QSettings().setValue(QStringLiteral("ui/accentColor"), m_accentColor);

    // 自绘控件不走 QSS，单独灌色并重绘。
    if (m_map)
        m_map->setAccentColor(base);
    if (m_sheet)
        m_sheet->setSparklineAccent(base);
    if (m_cardSpeedSparkline)
        m_cardSpeedSparkline->setAccentColor(base);

    applyTheme();
}

void MainWindow::setThemeMode(int mode)
{
    const int normalized = (mode == 1) ? 1 : 0;
    if (normalized == m_themeMode)
        return;
    m_themeMode = normalized;

    Theme::apply(*qApp,
                 m_themeMode == 1 ? Theme::Mode::Light : Theme::Mode::Dark,
                 QColor(m_accentColor));
    QSettings().setValue(QStringLiteral("ui/themeMode"), m_themeMode);

    // 设置页的分段按钮跟着切（程序内其他入口切主题时也能对上）。
    if (m_settingsPage)
        m_settingsPage->reload();

    applyTheme();
}

void MainWindow::applyTheme()
{
    // 主题切换 / 换色后的一次性收尾：只处理**不走 QSS** 的部分。
    //   · QPalette 已由 Theme::apply() 重置 → 侧栏 / 整页底板的 alpha 要补回去；
    //   · 预染色图标（侧栏、空状态、按钮）不会自动变色，必须重建；
    //   · 自绘控件（地图 / 抽屉 / 折线图 / 壁纸）从 Theme::palette() 现取色，
    //     重新 update() 即可。
    applyUiOpacity();

    refreshNavIcons();

    if (m_logEmptyIcon) {
        m_logEmptyIcon->setPixmap(
            makeThemedIcon(QStringLiteral(":/icons/log.svg"),
                           Theme::palette().textTertiary, 44)
                .pixmap(44, 44));
    }

    // 抽屉里的 icon-only 按钮（导入 / 新增 / 快捷切换返回）。
    const QColor tonalIcon = Theme::palette().onPrimaryContainer;
    const QColor mutedIcon = Theme::palette().onSurfaceVariant;
    if (m_sheet) {
        if (auto *button = m_sheet->findChild<QPushButton *>(QStringLiteral("sheetImportButton"))) {
            button->setIcon(makeThemedIcon(QStringLiteral(":/icons/download.svg"),
                                           tonalIcon, 20));
        }
        if (auto *button = m_sheet->findChild<QPushButton *>(QStringLiteral("sheetAddNodeButton"))) {
            button->setIcon(makeThemedIcon(QStringLiteral(":/icons/plus.svg"),
                                           tonalIcon, 20));
        }
        if (auto *button = m_sheet->findChild<QPushButton *>(QStringLiteral("quickSwitchBack"))) {
            button->setIcon(makeThemedIcon(QStringLiteral(":/icons/arrow-back.svg"),
                                           mutedIcon, 20));
        }
        m_sheet->update();
    }

    // 日志页的 icon-only「清空」。
    if (auto *button = findChild<QPushButton *>(QStringLiteral("logClearButton"))) {
        button->setIcon(makeThemedIcon(QStringLiteral(":/icons/trash.svg"), mutedIcon, 20));
    }

    // 主按钮图标：按连接态重建（不要调 setRunningState —— 那会重启统计轮询）。
    if (m_startButton) {
        const bool running = m_connected;
        m_startButton->setIcon(makeThemedIcon(
            running ? QStringLiteral(":/icons/close.svg") : QStringLiteral(":/icons/power.svg"),
            running ? QColor(QStringLiteral("#FFFFFF")) : Theme::palette().onPrimary,
            kButtonIconPixels));
    }

    // 状态灯若有内联的 pending/failed 样式，按新主题重刷。
    if (m_statusDot) {
        m_statusDot->setProperty("theme", Theme::isDark() ? "dark" : "light");
        setStatusDotPhase(m_dotPhase);
    }

    if (m_map)
        m_map->update();
    // 速度卡片的大折线图是自绘的：主题切换后只要重绘，颜色由 Theme::palette() 现取。
    if (m_cardSpeedSparkline)
        m_cardSpeedSparkline->update();
    if (m_host)
        m_host->update();
    if (m_profilesPage)
        m_profilesPage->applyTheme();
    if (m_settingsPage)
        m_settingsPage->applyTheme();
    if (m_sheet)
        m_sheet->applyTheme();
}

void MainWindow::refreshNavIcons()
{
    if (!m_nav)
        return;

    // 强调色可调（setAccentColor 会改 m_accentColor），所以选中态的图标色
    // 必须每次都从 m_accentColor 现取，不能写死。
    // 未选中态跟随主题的 textTertiary（深色主题浅灰 / 浅色主题深灰）。
    const QColor selectedTint(m_accentColor);
    const QColor idleTint(Theme::palette().textTertiary);

    for (int i = 0; i < m_nav->count(); ++i) {
        QListWidgetItem *item = m_nav->item(i);
        const QString iconRes = iconResourceForRow(i);
        if (!item || iconRes.isEmpty())
            continue;
        const bool selected = (i == m_nav->currentRow());
        // 画布宽度必须与 app.qss 的内容区宽度一致，否则图标不居中 —— 见 kNavCanvasWidth 注释
        item->setIcon(makeThemedIcon(iconRes, selected ? selectedTint : idleTint,
                                     kNavIconPixels, kNavCanvasWidth));
    }
}

void MainWindow::updateSheetDetail(const Profile *profile)
{
    // 展开态双列卡片：只更新节点卡与协议卡。
    // IP / 归属地 / 运营商 / 延迟属于“连接洞察”，由 refreshIpPresentation() 负责。
    // 没有节点时也照样写中性文案，避免留下上一个节点的名字。
    if (!profile) {
        if (m_cardNodeValue)
            m_cardNodeValue->setText(QStringLiteral("—"));
        if (m_cardNodeSub)
            m_cardNodeSub->setText(QStringLiteral("未选择节点"));
        if (m_cardProtocolValue)
            m_cardProtocolValue->setText(QStringLiteral("—"));
        if (m_cardProtocolSub)
            m_cardProtocolSub->setText(QStringLiteral("—"));
        return;
    }

    if (m_cardNodeValue)
        m_cardNodeValue->setText(profile->name);
    if (m_cardNodeSub) {
        // “已连接”只属于**当前连接目标**：已连接状态下另选一条节点时，
        // 新节点尚未被使用，不能跟着显示“已连接”。
        bool activeTarget = m_connected;
        if (activeTarget) {
            const Profile *connected = connectionProfile();
            if (connected != nullptr)
                activeTarget = (connected->id == profile->id);
        }
        m_cardNodeSub->setText(activeTarget ? QStringLiteral("已连接")
                                            : QStringLiteral("未连接"));
    }

    QString protocol = protocolDisplayName(profile->protocol);
    if (!isKernelSupported(profile->protocol))
        protocol += QStringLiteral("（内核不支持）");
    if (m_cardProtocolValue)
        m_cardProtocolValue->setText(protocol);
    if (m_cardProtocolSub) {
        // 单看 “VLESS” 看不出走不走 TLS/REALITY，也看不出传输层。
        m_cardProtocolSub->setText(QStringLiteral("%1 · %2")
                                       .arg(securityName(profile->security),
                                            transportName(profile->transport)));
    }
}

const Profile *MainWindow::connectionProfile() const
{
    // "正在使用哪台机器"的唯一来源是 ConnectionController 的 activeProfileId。
    // 不能用 currentProfile()：连接后用户仍可在节点页点别的节点，
    // 那时选中项与出口 IP 不是同一台，混用会显示错误的 IP / 地区。
    if (!m_store || !m_conn)
        return nullptr;
    const QString id = m_conn->activeProfileId();
    if (id.isEmpty())
        return nullptr;
    return m_store->find(id);
}

void MainWindow::setConnectButtonBusy(const QString &text)
{
    if (!m_startButton)
        return;
    m_startButton->setEnabled(false);
    m_startButton->setText(text);
    m_startButton->setToolTip(QStringLiteral("正在处理，请稍候…"));
}

void MainWindow::setRunningState(bool running)
{
    m_connected = running;

    // 单按钮：同一颗按钮承担「连接 / 断开连接」，文案、图标、底色都随状态变。
    //   · 未连接：文字「连接」，电源图标，强调色实心底
    //   · 已连接：文字「断开连接」，关闭图标，危险色实心底
    //   · 连接中 / 断开中：由 setConnectButtonBusy() 置灰并改文案
    if (m_startButton) {
        m_startButton->setEnabled(true);
        m_startButton->setText(running ? QStringLiteral("断开连接") : QStringLiteral("连接"));
        if (running) {
            // 已连接：图标换成关闭（X），底色走 danger 态（白图标）
            m_startButton->setIcon(makeThemedIcon(QStringLiteral(":/icons/close.svg"),
                                                  QColor(QStringLiteral("#FFFFFF")), kButtonIconPixels));
            m_startButton->setProperty("connected", true);
            m_startButton->setToolTip(QStringLiteral("点击断开当前连接"));
        } else {
            // 未连接：电源图标（颜色跟随强调色上的文字色）
            m_startButton->setIcon(makeThemedIcon(QStringLiteral(":/icons/power.svg"),
                                                  Theme::palette().onPrimary, kButtonIconPixels));
            m_startButton->setProperty("connected", false);
            m_startButton->setToolTip(QStringLiteral("点击连接选中节点"));
        }
        // 动态属性变了必须重新 polish，否则 QSS 的 [connected="true"] 不生效
        m_startButton->style()->unpolish(m_startButton);
        m_startButton->style()->polish(m_startButton);
        m_startButton->update();
    }
    if (m_statusText)
        m_statusText->setText(running ? QStringLiteral("已连接") : QStringLiteral("已停止"));

    // 抽屉折叠态的状态也同步（用户要求连接信息在抽屉里）。
    //
    // ⚠️ 这里**不再**拼 "↓ 0 B/s ↑ 0 B/s" —— 那是硬编码假数据（README 已知
    // 限制第 1 条），也是用户说"抽屉消息太少"的直接来源。现在速度一格交给
    // SpeedSparkline 与 setSpeedText()：没有真实数据源时它显示 "—" 并画平底纹。
    // 等 `xray api statsquery` 接好之后，这里只多一行 pushSpeedSample(速率)。
    if (m_sheet) {
        m_sheet->setSparklineRunning(running);
        if (!running) {
            // 断开时清掉样本：那条曲线描述的是"上一次连接期间的速率"，
            // 留着会让人以为现在还在跑。
            m_sheet->clearSpeedSamples();
            m_sheet->setSpeedText(QStringLiteral("—"));
        }
    }

    // 速度卡片：连接开始时清零本轮峰值与折线，断开时清空。
    if (m_cardSpeedSparkline)
        m_cardSpeedSparkline->setRunning(running);
    resetCardSpeed();

    // 节点卡的“已连接 / 未连接”小字跟着连接态变。
    updateSheetDetail(currentProfile());

    // —— 真实速率的采样生命周期，跟着这一处布尔走 ——
    //
    // 为什么挂在 setRunningState() 而不是各状态分支里：
    //   Connected / Disconnected / Failed 三条路径最终都汇到这里（上面 Disconnected
    //   与 Failed 分支都是先调它、再做自己那点事），在这里启停**一次**就覆盖了全部
    //   出口。挂到各分支里的写法漏一个出口的症状很隐蔽 —— 例如"失败态没停轮询"，
    //   表现是每次失败后多一个每秒 fork 的进程，用户完全看不出来。
    if (m_stats != nullptr) {
        if (running) {
            // statsEnabled 必须在生成 config 时就为真，否则内核里根本没有
            // stats/api 段，查也查不到。Settings 侧已改为默认开（见 Settings.cpp）。
            const Settings &s = Settings::instance();
            m_statsLastError.clear();
            m_stats->start(s.corePath(), s.apiPort());
        } else {
            // stop() 内部会清基线：不清的话下次连接首帧会拿上一会话的累计值
            // 做差，吐一个巨大的假尖峰。
            m_stats->stop();
            m_statsLastError.clear();
        }
    }

    if (m_statusDot) {
        // F3：bool 只能区分两态，所以这里只在"明确的运行/停止"上落色；
        // "连接中 / 失败"由 onConnectionStateChanged() 调 setStatusDotPhase()
        // 单独指定 —— 不能只靠 running 属性，否则那两态会落到灰色，
        // 用户点完连接看到的仍是"什么都没发生"。
        setStatusDotPhase(running ? DotPhase::Connected : DotPhase::Idle);
        m_statusDot->setToolTip(running ? QStringLiteral("已连接") : QStringLiteral("未连接"));
    }
}

void MainWindow::resetCardSpeed()
{
    // “本轮”只描述当前这次连接：新连接 / 断开都从零开始。
    // 这里只清展示，不碰 StatsPoller —— 它的生命周期由 setRunningState 管。
    m_peakDownBps = 0;
    if (m_cardSpeedDown)
        m_cardSpeedDown->setText(QStringLiteral("—"));
    if (m_cardSpeedUp)
        m_cardSpeedUp->setText(QStringLiteral("—"));
    if (m_cardSpeedPeak)
        m_cardSpeedPeak->setText(QStringLiteral("—"));
    if (m_cardSpeedSparkline) {
        m_cardSpeedSparkline->clearSamples();
        m_cardSpeedSparkline->setRunning(m_connected);
    }
}

void MainWindow::setStatusDotPhase(DotPhase phase)
{
    // F3：状态灯四态。为什么"两态走 QSS、两态走 C++"（这是与 UI 成员的分工边界）：
    //   · app.qss 已有 `QLabel#statusDot`（idle 灰）与 `[running="true"]`（绿）两条规则，
    //     **继续让它们生效** —— 单一事实来源留在 QSS，UI 成员以后调色我只跟着变；
    //   · 缺的两态（连接中 / 失败）需要新色值，而 resources/app.qss 不在我的写权限内，
    //     所以用**控件级** setStyleSheet 覆盖：Qt 里控件级样式表优先级高于应用级，
    //     只在这两个状态下把底/边换成琥珀/红；
    //   · 回到 Idle / Connected 时 setStyleSheet(QString()) **清空**，让 app.qss 重新接管。
    //     不在这里重复写死 #24262E / #3DDC97 的理由：写死就意味着以后 UI 成员改动
    //     这两个色值时，程序里还有一份同名旧值在打架 —— 正是"改了没生效"的经典成因。
    //
    // 色值来源（app.qss 文件头定义的 token，不新造色）：
    //   pending #FFB454（warning）/ failed #FF5D6C（danger）
    //   边框用"同色 71 alpha"当光晕：比 QGraphicsDropShadowEffect 便宜几个数量级，
    //   也不会像阴影那样在拖动时触发离屏渲染（与 app.qss 里绿点的做法一致）。
    if (!m_statusDot)
        return;

    m_dotPhase = phase;

    const Theme::Palette &theme = Theme::palette();
    switch (phase) {
    case DotPhase::Pending:
        // 12×12 的灯：半径固定 6 才保证是正圆（QSS 的 border-radius 不吃百分比）
        m_statusDot->setStyleSheet(QStringLiteral(
            "QLabel#statusDot { border-radius: 6px;"
            " background-color: %1;"
            " border: 1px solid rgba(%2, %3, %4, 71); }")
                .arg(theme.warning.name())
                .arg(theme.warning.red())
                .arg(theme.warning.green())
                .arg(theme.warning.blue()));
        break;
    case DotPhase::Failed:
        m_statusDot->setStyleSheet(QStringLiteral(
            "QLabel#statusDot { border-radius: 6px;"
            " background-color: %1;"
            " border: 1px solid rgba(%2, %3, %4, 71); }")
                .arg(theme.danger.name())
                .arg(theme.danger.red())
                .arg(theme.danger.green())
                .arg(theme.danger.blue()));
        break;
    case DotPhase::Connected:
    case DotPhase::Idle:
        // 清空 → 回落到 app.qss（灰 / 绿由 QSS 决定）
        m_statusDot->setStyleSheet(QString());
        break;
    }

    // running 动态属性继续维护：app.qss 的 [running="true"] 就靠它命中。
    // 顺序不能反 —— 必须**先**属性、**后** unpolish/polish，否则 QSS 引擎
    // 读到的仍是旧属性值（表现为"绿点晚一帧"或干脆不变色）。
    m_statusDot->setProperty("running", phase == DotPhase::Connected);
    m_statusDot->style()->unpolish(m_statusDot);
    m_statusDot->style()->polish(m_statusDot);
    m_statusDot->update();
}

void MainWindow::appendLog(const QString &text)
{
    // 日志有两份：
    //   · m_logLines：**全量**原始行（上限 kMaxLogLines 条）。过滤的真相在这里 ——
    //     只有保留全量，"清空搜索框后能看到之前被过滤掉的行"才成立。
    //   · m_logView：按当前过滤串**渲染出来的**子集。
    // 为什么必须分开：QPlainTextEdit 里一旦只写了过滤后的行，原始行就永久丢了
    // （只能靠再读一次日志文件，而我们并不保证文件里有）。
    // 上一版节点页的教训正是"过滤时顺手动了数据源，清空后恢复不回来"。
    const QString line = QStringLiteral("[%1] %2")
                             .arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")), text);
    m_logLines.append(line);
    // 上限：超出就丢掉最旧的。用 removeFirst 而不是每次 reserve/clear ——
    // 单条上限下这个开销可以忽略，而"保留最近 N 条"正是用户对日志的期望。
    while (m_logLines.size() > kMaxLogLines)
        m_logLines.removeFirst();

    appendLogToView(line);

    // 计数标签跟着更新：追加的行可能被过滤掉，所以不能简单地 +1。
    if (m_logCountLabel && !m_logFilter.isEmpty())
        rebuildLogView();
    else if (m_logCountLabel)
        m_logCountLabel->setText(QStringLiteral("%1/%1").arg(m_logLines.size()));
}

void MainWindow::onPickCoreClicked()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择 xray 可执行文件"), QString(), QStringLiteral("可执行文件 (*)"));
    if (path.isEmpty())
        return;

    m_corePath = path;
    appendLog(QStringLiteral("内核路径：%1").arg(path));
    statusBar()->showMessage(QStringLiteral("内核：%1").arg(path), 5000);
}

void MainWindow::onStartClicked()
{
    // 幂等闸门：按钮在连接中 / 断开中已置灰，正常点击到不了这里；
    // 但自动化或快捷键仍可能直接触发，不能让它把按钮卡在"连接中…"。
    if (m_conn) {
        const auto state = m_conn->state();
        if (state == ConnectionController::State::Connecting
            || state == ConnectionController::State::Connected
            || state == ConnectionController::State::Disconnecting) {
            statusBar()->showMessage(QStringLiteral("连接正在进行中，请稍候"), 3000);
            return;
        }
    }

    const Profile *p = currentProfile();
    if (!p) {
        appendLog(QStringLiteral("请先在「节点」页选择一个节点。"));
        statusBar()->showMessage(QStringLiteral("未选择节点"), 5000);
        return;
    }

    Settings &settings = Settings::instance();
    settings.load();

    // 当前生效路径：界面里刚选过的（m_corePath，可能还没落盘）优先，
    // 其次才是内存里的 Settings（load() 已按 settings.json 刷新）。
    QString currentCore = m_corePath.trimmed();
    if (currentCore.isEmpty())
        currentCore = settings.corePath().trimmed();

    const auto coreUsable = [](const QString &path) {
        return !path.isEmpty() && QFileInfo::exists(path) && QFileInfo(path).isExecutable();
    };

    // 连接前重新定位一次：路径为空 / 不存在 / 不可执行时，按同一套候选顺序再找。
    // 这样用户把 xray 放进 bin 目录后不必重启程序；也绝不再拼接 /usr/bin/xray。
    if (!coreUsable(currentCore)) {
        QSettings qs;
        const QString legacyCorePath = qs.value(QStringLiteral("core/path")).toString();
        const CoreLocator::Result located =
            CoreLocator::locate(settings.corePath(), legacyCorePath);
        if (located.found) {
            currentCore = located.path;
            m_corePath = located.path;
            if (settings.corePath() != located.path) {
                settings.setCorePath(located.path);
                settings.save();
            }
            if (legacyCorePath != located.path) {
                qs.setValue(QStringLiteral("core/path"), located.path);
                qs.sync();
            }
            appendLog(QStringLiteral("内核：%1（来源：%2）")
                          .arg(located.path, coreSourceLabel(located.source)));
        }
    }

    if (!coreUsable(currentCore)) {
        // 清空而不是留着一个"看起来有、其实不能用"的路径；
        // 一次连接只提示一次，不在别处重复弹窗。
        m_corePath.clear();
        appendLog(QStringLiteral(
            "未检测到 Xray 核心，无法连接。请将 xray 放到应用目录或 bin 目录，或在设置中选择。"));
        QMessageBox::warning(
            this, QStringLiteral("内核缺失"),
            QStringLiteral(
                "未检测到 Xray 核心。\n\n"
                "请将 xray（Windows 为 xray.exe）放到应用目录，或应用目录下的 bin 目录；\n"
                "也可以在「设置 → 内核」中点「浏览…」手动选择可执行文件。"));
        return;
    }

    // ConnectionController 只认 Settings，所以把最终确定的可执行路径写进去。
    settings.setCorePath(currentCore);

    // ⚠️ 这里**不能**调 setRunningState(true) —— 那是"乐观置位"，是真 bug。
    //
    // 为什么：connect() 是异步的（参数校验 → 挑端口 → 写配置 → 起进程 → 等端口在听），
    // 返回时通常还停在 Connecting，甚至可能直接进 Failed（端口全占、内核跑不起来、
    // `-test` 不过……）。提前把 UI 设成"已连接"的后果是把一次失败演示成
    // "连上了又断了"：绿点亮起 → 半秒后熄灭，用户第一反应是"网络不稳定"，
    // 而不是"这条节点根本连不上"——错误归因比不报错更难查。
    //
    // 正确分工（SPEC B18 / CONTRACT §7 I1）：UI 只用**中间态**表达"我刚点了连接"，
    // 之后四个展示位（状态文案 / 侧栏灯 / 按钮 / 地图标记）全部由
    // ConnectionController::stateChanged 驱动，一处信号一处真相。
    appendLog(QStringLiteral("正在连接：%1").arg(p->name));
    if (m_statusText)
        m_statusText->setText(QStringLiteral("连接中…"));   // 中间态，不是"已连接"
    // 立即把按钮切到"进行中"，不等状态机信号 —— 用户点下去的第一帧
    // 就该看到变化，否则会以为没点中而再点一次。
    setConnectButtonBusy(QStringLiteral("连接中…"));
    m_conn->connect(*p, settings);
}

void MainWindow::onStopClicked()
{
    if (!m_conn)
        return;

    // 非连接态直接收敛（直接调用本槽的测试 / 退出路径可能走到这里）；
    // 不要留下"断开中…"的置灰按钮 —— 那会是一个永远回不到「连接」的死状态。
    const auto state = m_conn->state();
    if (state == ConnectionController::State::Disconnected
        || state == ConnectionController::State::Failed) {
        setRunningState(false);
        return;
    }

    appendLog(QStringLiteral("正在断开…"));
    setConnectButtonBusy(QStringLiteral("断开中…"));
    m_conn->disconnect();
}

void MainWindow::onImportSubscriptionClicked()
{
    bool accepted = false;
    const QString url = QInputDialog::getText(
        this, QStringLiteral("导入订阅"),
        QStringLiteral("粘贴机场订阅链接（http/https），或直接粘贴分享链接文本："),
        QLineEdit::Normal, QString(), &accepted);
    if (!accepted || url.trimmed().isEmpty())
        return;

    const QString text = url.trimmed();

    // 直接粘贴的是分享链接正文（不是 URL）→ 走本地解析
    if (!text.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)
        && !text.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
        // 走带错误码的重载：贴进来的东西**可能根本不是订阅**
        // （HTML 页面、随便一段文字、粘贴时被截断的 base64）。
        // 原来直接调 parseLines(text) 会得到"0 个节点、跳过 1 行"，
        // 用户完全看不出问题出在哪；现在把解码层的判断结果明确报出来。
        QString decodeErrorCode;
        QString decodeErrorDetail;
        auto parsed = UriParser::parseLines(text, &decodeErrorCode, &decodeErrorDetail);
        if (!decodeErrorCode.isEmpty()) {
            appendLog(QStringLiteral("粘贴内容无法识别 [%1]：%2")
                          .arg(decodeErrorCode, decodeErrorDetail));
            statusBar()->showMessage(QStringLiteral("无法识别粘贴的内容"), 5000);
            return;
        }
        QVector<Profile> drafts;
        drafts.reserve(parsed.nodes.size());
        for (const auto &n : parsed.nodes)
            drafts.append(n.outcome.profile);
        m_subName = QStringLiteral("手动粘贴");
        // 空 URL = 手工节点：归属 "manual"，不建 Subscription 记录
        // （它是分享链接正文，没有可再次拉取的地址）。
        const QString manualId = applyImportedProfiles(drafts, m_subName, QString());
        appendLog(QStringLiteral("粘贴导入：%1 个节点，跳过 %2 行")
                      .arg(m_store->profilesOf(manualId).size())
                      .arg(parsed.skipped.size()));
        return;
    }

    startSubscriptionFetch(text);
}

QString MainWindow::applyImportedProfiles(const QVector<Profile> &profiles,
                                          const QString &subscriptionName,
                                          const QString &subscriptionUrl,
                                          const SubscriptionMeta *userInfo,
                                          const QString &forcedSubscriptionId)
{
    // —— 归属谁 ——
    //
    // 三条路径，优先级从高到低：
    //   ① forcedSubscriptionId 非空：这是"刷新已有订阅"，归属**已经确定**，
    //      不能再按 URL 查一次（见 refreshSubscriptionById 的说明）；
    //   ② URL 为空：手工节点（"manual" 伪订阅，purgeOrphans 会放行它）；
    //   ③ URL 非空：交给 ProfileStore 的 upsert 做**归一化查重**（SPEC R7）——
    //      同一个机场再导入一次不会多出一条订阅，节点 id 也会被继承下来，
    //      这正是旧临时代码做不到的"重复导入不产生重复节点"。
    QString subscriptionId = ProfileStore::manualSubscriptionId();
    if (!forcedSubscriptionId.isEmpty()) {
        subscriptionId = forcedSubscriptionId;
        // 刷新成功：把整条 Subscription 重新写一遍（时间戳 / userInfo / 清空错误码）。
        // 用 upsert + 非空 id，走"按 id 更新"分支，不会误命中另一条。
        if (const Subscription *existing = m_store->findSubscription(forcedSubscriptionId)) {
            Subscription sub = *existing;      // 先拷：upsert 之后指针失效
            sub.lastRefreshAt = QDateTime::currentDateTimeUtc();
            sub.lastRefreshError.clear();
            if (userInfo)
                sub.userInfo = *userInfo;
            m_store->upsertSubscription(sub);
        }
    } else if (!subscriptionUrl.trimmed().isEmpty()) {
        Subscription sub;
        sub.url = subscriptionUrl.trimmed();
        sub.name = subscriptionName.trimmed().isEmpty() ? QUrl(subscriptionUrl).host()
                                                        : subscriptionName.trimmed();
        sub.lastRefreshAt = QDateTime::currentDateTimeUtc();
        sub.lastRefreshError.clear();
        // 流量 / 到期：来自订阅正文的 `#subscription-userinfo:` 行，解析器已经
        // 解析好（UriParser::parseLines 的 parsed.meta），这里原样带进 store。
        //
        // 为什么在界面层做这件事（而不是等 ProfileStore 自己解析）：
        //   store 只认"订阅身份 + 节点"，它看不到 HTTP 响应正文，也没有理由
        //   去理解 `#subscription-userinfo` 这种正文行格式 —— 那是解析层的职责。
        //   所以链路是：解析层解析 → 界面层把结果交给 store（upsert 整条替换
        //   Subscription，包含 userInfo）→ 存储层落盘 → 节点页读出来显示。
        //   这条链路断了的表现就是"流量条永远是空的"：T14 缺 userInfo 的根因
        //   正是这里没有把 meta 交出去，而不是少了某个控件。
        if (userInfo)
            sub.userInfo = *userInfo;
        if (!m_store->upsertSubscription(sub)) {
            // 50 条上限（SPEC R10 / XE-SUB-LIMIT-007）：不写入，明确告知
            appendLog(QStringLiteral("订阅数已达上限 %1，未导入：%2")
                          .arg(ProfileStore::kMaxSubscriptions)
                          .arg(Redact::subscriptionUrl(subscriptionUrl)));
            statusBar()->showMessage(QStringLiteral("订阅数已达上限 %1").arg(ProfileStore::kMaxSubscriptions),
                                     5000);
            return QString();
        }

        // upsert 内部可能复用已有订阅的 id（按归一化 URL 命中），所以这里
        // 必须**重新查一次**拿到真正生效的 id，不能沿用入参 s.id（它可能是空的）。
        const QString normalized = ProfileStore::normalizeUrl(sub.url);
        for (const Subscription &existing : m_store->subscriptions()) {
            if (ProfileStore::normalizeUrl(existing.url) == normalized) {
                subscriptionId = existing.id;
                break;
            }
        }
    }

    // 整批替换该订阅的节点：别的订阅的节点一个字节都不动（语义见 ProfileStore）。
    // 注意：这里**不**在循环里逐条 addProfile —— 那会写 500 次盘且中途崩溃
    // 留下半份数据，所以 ProfileStore 采用"修改只动内存 + 显式 save()"。
    m_store->replaceSubscription(subscriptionId, profiles);
    if (!m_store->save()) {
        // saveFailed 信号已经写过日志，这里只在状态栏给用户一个可见提示。
        statusBar()->showMessage(QStringLiteral("节点保存失败（详见日志）"), 5000);
    }
    return subscriptionId;
}

void MainWindow::startSubscriptionFetch(const QString &url)
{
    if (!m_net)
        m_net = new QNetworkAccessManager(this);

    QNetworkRequest req{QUrl(url)};
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Xraya/0.1.0"));
    req.setTransferTimeout(15000);

    appendLog(QStringLiteral("正在拉取订阅：%1").arg(QUrl(url).host()));
    QNetworkReply *reply = m_net->get(req);
    reply->setProperty("subUrl", url);
    connect(reply, &QNetworkReply::finished, this, &MainWindow::onSubscriptionFetched);
}

void MainWindow::onSubscriptionFetched()
{
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (!reply)
        return;
    reply->deleteLater();

    const QString url = reply->property("subUrl").toString();
    if (reply->error() != QNetworkReply::NoError) {
        appendLog(QStringLiteral("订阅拉取失败：%1").arg(reply->errorString()));
        statusBar()->showMessage(QStringLiteral("订阅拉取失败"), 5000);
        return;
    }

    const QByteArray body = reply->readAll();
    if (body.isEmpty()) {
        appendLog(QStringLiteral("订阅内容为空（服务器返回 0 字节）。"));
        return;
    }

    // base64 解码由 UriParser::parseLines **内部**完成（它调 SubscriptionDecoder）。
    //
    // 历史：这里曾经直接 `QString::fromUtf8(body)` 传给 parseLines，而当时
    // parseLines 还没做整份解码 ⇒ 机场的 base64 订阅被当成"一行非法链接"，
    // 结果是"0 个节点 + 跳过 1 行"（用户真实订阅 120 个节点全部导入失败）。
    // 现在解码下沉到 parser（SPEC 方案 A），**调用方不要再解一次** ——
    // 重复解码虽然对本例无损（第二遍会原样放行），但会让错误码分支判断错位，
    // 也让人误以为这里有第二份"解码真相"。
    QString decodeErrorCode;
    QString decodeErrorDetail;
    auto parsed = UriParser::parseLines(QString::fromUtf8(body), &decodeErrorCode,
                                       &decodeErrorDetail);
    if (!decodeErrorCode.isEmpty()) {
        // 典型场景：机场欠费后返回一张 HTML 页面 / JSON 错误对象，
        // 或者 token 过期返回纯文本提示。这些都不是"0 个节点"，
        // 而是"这份响应根本不是订阅" —— 必须让用户看到区别。
        appendLog(QStringLiteral("订阅内容无法识别 [%1]：%2")
                      .arg(decodeErrorCode, decodeErrorDetail));
        statusBar()->showMessage(QStringLiteral("无法识别订阅内容"), 5000);
        return;
    }
    if (parsed.decodedFromBase64) {
        // 明确记一笔"做过解码"：用户报"导不进来"时，日志里这一行能立刻
        // 区分"没解出来"与"解出来了但节点都有问题"。
        appendLog(QStringLiteral("订阅正文为 base64 形态，已解码（%1 个节点）")
                      .arg(parsed.nodes.size()));
    }

    QVector<Profile> drafts;
    drafts.reserve(parsed.nodes.size());
    for (const auto &n : parsed.nodes)
        drafts.append(n.outcome.profile);

    // 是"刷新某个已有订阅"还是"新导入"？
    //   刷新路径（节点页右键 → 刷新这个订阅）在发起时记下了目标 subscriptionId，
    //   这里必须沿用它 —— 否则 upsertSubscription 会按归一化 URL 再查一次，
    //   一旦期间用户改名/改地址，节点就会被写到另一个组里（"刷新后节点跑到别处"）。
    //   用完立刻清空，防止下一次普通导入误用上一次的目标。
    const QString refreshTarget = m_refreshTargetSubscriptionId;
    m_refreshTargetSubscriptionId.clear();
    if (refreshTarget.isEmpty())
        m_subName = QUrl(url).host();
    else if (const Subscription *existing = m_store->findSubscription(refreshTarget))
        m_subName = existing->name;   // 刷新时保留用户改过的订阅名，不要被 host 冲掉

    // 交给 store（替换该订阅的节点 + 落盘）。原来的手工 JSON 拼装已删除 ——
    // 格式只由 ProfileStore 决定，界面层不再持有第二份落盘逻辑。
    // 第四个参数带上 `#subscription-userinfo` 元信息：这是节点页流量条
    // （已用 / 总量 · 到期）唯一的来源，不传就永远是空的。
    //
    // ⚠️ 这里有**两个同名的 SubscriptionMeta**：
    //   · UriParser::SubscriptionMeta —— 解析层的产物（只描述"正文里写了什么"）；
    //   · ::SubscriptionMeta（core/Subscription.h）—— 存储层的类型
    //     （带 summaryText() 这类展示口径，也被 Subscription::toJson 落盘）。
    // 两者字段一一对应但**故意不共用**：解析层不该反向依赖存储层的展示逻辑。
    // 所以这里显式逐字段搬运 —— 多写 8 行，换来"哪一层欠哪一层"一眼可见；
    // 用 memcpy / 强制转换会让将来任一侧加字段时静默丢失。
    SubscriptionMeta userInfo;
    if (parsed.meta.hasUserInfo) {
        userInfo.hasUserInfo = parsed.meta.hasUserInfo;
        userInfo.upload = parsed.meta.upload;
        userInfo.download = parsed.meta.download;
        userInfo.total = parsed.meta.total;
        userInfo.expire = parsed.meta.expire;
        userInfo.title = parsed.meta.title;
        userInfo.updateIntervalHours = parsed.meta.updateIntervalHours;
    }
    const QString subscriptionId = applyImportedProfiles(
        drafts, m_subName, url, userInfo.hasUserInfo ? &userInfo : nullptr,
        refreshTarget);   // 刷新路径：沿用它发起时记下的目标 id（空串 = 普通导入）
    if (subscriptionId.isEmpty())
        return;   // 被订阅数上限拒绝，applyImportedProfiles 已经写过日志与状态栏

    // 统计口径以 store 里的**实际结果**为准：去重与 2000 条截断都可能
    // 让入库数少于解析数，拿 drafts.size() 会虚报。
    const QVector<Profile> stored = m_store->profilesOf(subscriptionId);
    const int unsupported = std::count_if(stored.cbegin(), stored.cend(),
                                          [](const Profile &p) { return !isKernelSupported(p.protocol); });
    QString message = QStringLiteral("订阅导入完成：%1 个节点（%2 个内核不支持），跳过 %3 行")
                          .arg(stored.size())
                          .arg(unsupported)
                          .arg(parsed.skipped.size());
    if (m_store->truncated())
        message += QStringLiteral("，已截断至 %1 条").arg(ProfileStore::kMaxProfiles);
    appendLog(message);
    statusBar()->showMessage(QStringLiteral("已导入 %1 个节点").arg(stored.size()), 5000);
}

void MainWindow::onStoreChanged()
{
    // 节点/订阅变了之后，界面里所有"指着某个节点"的地方都要重新核对。
    //
    // 只处理"它没了"这一种情况：如果选中的节点还在，什么都不用做 ——
    // 重建分组树由 ProfilesPage 自己负责（它连了同一个 changed 信号），
    // 这里再刷一遍摘要会把用户正在看的信息闪一下。
    if (m_selectedProfileId.isEmpty() || !m_store)
        return;

    if (m_store->find(m_selectedProfileId))
        return;   // 还在：不动

    // 选中的节点已经不存在了。currentProfile() 内部会清掉这条失效记忆，
    // 但我们不能只清记忆而把界面留在旧文案上 —— 那正是"删完还显示它"的样子。
    const QString goneId = m_selectedProfileId;
    m_selectedProfileId.clear();

    // 删除的正是（或可能是）当前连接目标：立刻清掉 IP / 延迟 / 线路展示。
    // 是否真的断开仍由下面那段决定；这里只负责不让旧数据继续显示。
    const QString activeId = m_conn ? m_conn->activeProfileId() : QString();
    if (activeId.isEmpty() || activeId == goneId)
        clearConnectionInsight();

    onProfileSelected(QString());

    // 如果它正是刚被删掉的那个连接目标，链路也一起收敛干净：
    // 内核可能还在跑（ProfilesPage 的删除前断开是异步的），而状态机已经
    // 没有节点可指向了。主动再断一次是幂等的（ConnectionController::disconnect
    // 在非连接态下是 no-op），所以这里可以无条件调。
    if (m_conn && m_conn->activeProfileId() == goneId) {
        appendLog(QStringLiteral("连接中的节点已被删除，断开连接"));
        m_conn->disconnect();
    }

    // lastProfileId 不需要在这里单独清：上面 onProfileSelected(QString())
    // 会把它一起写成空串（那是"上次用的节点"的唯一写入点，见那里的注释）。
    // 保留这段会让同一件事有两个实现点 —— 将来只要有一处改条件，
    // "删完 lastProfileId 还指着不存在的节点"就会静默回来。
}

void MainWindow::startConnectionInsight(const Profile *profile)
{
    const int gen = ++m_insightGeneration;
    m_insightRequestGeneration = gen;
    m_insightConnected = true;

    // 新一轮从空开始：绝不把上一轮的 IP / 延迟 / 线路留在界面上。
    m_insightIp.clear();
    m_insightRegion.clear();
    m_insightLocation.clear();
    m_insightIsp.clear();
    m_insightLatency.clear();
    m_nodeGeo = IpGeoLookup::GeoInfo{};
    m_hasOrigin = false;
    m_originLonLat = QPointF();
    m_originLabel.clear();

    // 新连接开始：上一轮线路测试立即作废（在途 traceroute / 逐跳地理都不再落地）。
    ++m_routeGeneration;
    m_routeProbeGeneration = m_routeGeneration;
    m_hopGeoGeneration = m_routeGeneration;
    if (m_routeProbe)
        m_routeProbe->cancel();
    if (m_hopGeo)
        m_hopGeo->cancel();
    m_hopDisplays.clear();
    m_hopGeoIndex = 0;
    m_routeTestBusy = false;
    m_hopCountText = QStringLiteral("—");
    m_routeTruncated = false;

    if (m_sheet) {
        m_sheet->clearConnectionInfo();
        m_sheet->setLatencyText(QStringLiteral("—"));
        m_sheet->clearIpDetail();
        m_sheet->setRouteTestBusy(false);
        m_sheet->setShowHopRoute(false);
        m_sheet->clearRouteHops();
        m_sheet->setRouteStatus(QStringLiteral("尚未测试当前线路"));
        // 占位而不是假 IP：用户能看出“正在定位”，也不会把 0.0.0.0 当真。
        m_sheet->setIpBarData(QStringLiteral("—"), QStringLiteral("—"),
                              QStringLiteral("定位中…"), QStringLiteral("—"));
    }
    if (m_map) {
        m_map->setRouteHops({});
        m_map->setShowHopRoute(false);
        m_map->clearRoute();
    }

    // 地理尚未返回时用名字启发式先给一个终点标记（保持既有 GUI 测试的
    // “Connected 后能看到 marker”行为）；线路只在起点与终点都有效时才画。
    updateMapInsight();

    if (profile == nullptr)
        return;

    // 三个探测器各自取消上一次在途请求，语义都是“最后一次意图为准”。
    if (m_latency)
        m_latency->probe(profile->server, profile->port);
    if (m_geo)
        m_geo->lookup(profile->server);
    if (m_userLocation)
        m_userLocation->query();
}

void MainWindow::clearConnectionInsight()
{
    ++m_insightGeneration;
    m_insightRequestGeneration = 0;
    m_insightConnected = false;

    if (m_geo)
        m_geo->cancel();
    if (m_latency)
        m_latency->cancel();
    if (m_userLocation)
        m_userLocation->cancel();

    m_insightIp.clear();
    m_insightRegion.clear();
    m_insightLocation.clear();
    m_insightIsp.clear();
    m_insightLatency.clear();
    m_nodeGeo = IpGeoLookup::GeoInfo{};
    m_hasOrigin = false;
    m_originLonLat = QPointF();
    m_originLabel.clear();

    // 断开 / 切换节点：线路测试的旧结果（含在途地理）一并作废。
    ++m_routeGeneration;
    m_routeProbeGeneration = m_routeGeneration;
    m_hopGeoGeneration = m_routeGeneration;
    if (m_routeProbe)
        m_routeProbe->cancel();
    if (m_hopGeo)
        m_hopGeo->cancel();
    m_hopDisplays.clear();
    m_hopGeoIndex = 0;
    m_routeTestBusy = false;
    m_hopCountText = QStringLiteral("—");
    m_routeTruncated = false;

    if (m_sheet) {
        m_sheet->clearConnectionInfo();
        m_sheet->setLatencyText(QStringLiteral("—"));
        m_sheet->setIpBarData(QStringLiteral("—"), QStringLiteral("—"),
                              QStringLiteral("未连接"), QStringLiteral("—"));
        m_sheet->clearIpDetail();
        m_sheet->clearRouteHops();
        m_sheet->setRouteTestBusy(false);
        m_sheet->setRouteStatus(QStringLiteral("尚未测试当前线路"));
        m_sheet->setShowHopRoute(false);
    }
    if (m_map) {
        m_map->setRouteHops({});
        m_map->setShowHopRoute(false);
        m_map->clearRoute();
        m_map->setMarkerActive(false);
    }

    // 注意：这里**不**调 setRunningState —— 连接态由 onConnectionStateChanged
    // 的分支负责，避免重复启动/停止 StatsPoller 或递归。
    updateSheetDetail(currentProfile());
}

void MainWindow::refreshIpPresentation()
{
    if (!m_sheet)
        return;

    if (!m_insightConnected) {
        m_sheet->clearConnectionInfo();
        m_sheet->setLatencyText(QStringLiteral("—"));
        m_sheet->setIpBarData(QStringLiteral("—"), QStringLiteral("—"),
                              QStringLiteral("未连接"), QStringLiteral("—"));
        m_sheet->clearIpDetail();
        return;
    }

    const QString ip = m_insightIp.isEmpty() ? QStringLiteral("—") : m_insightIp;
    const QString region = m_insightRegion.isEmpty() ? QStringLiteral("—") : m_insightRegion;
    // geo 还没回来时保留“定位中…”占位；失败时回调会写“未知”。
    const QString location = m_insightLocation.isEmpty() ? QStringLiteral("定位中…")
                                                         : m_insightLocation;
    const QString isp = m_insightIsp.isEmpty() ? QStringLiteral("—") : m_insightIsp;
    const QString latency = m_insightLatency.isEmpty() ? QStringLiteral("—")
                                                       : m_insightLatency;

    m_sheet->setConnectionInfo(m_insightIp, m_insightRegion);
    m_sheet->setLatencyText(m_insightLatency);
    m_sheet->setIpBarData(region, ip, location, latency);
    // 跳数由线路测试填充（未测试 / 无结果时是 "—"）。
    m_sheet->setIpDetailData(ip, location, isp, latency, m_hopCountText);
}

void MainWindow::updateMapInsight()
{
    if (!m_insightConnected || !m_map)
        return;

    // 连接目标优先用 activeProfileId；测试 / 部分状态里没有它时退回选中节点。
    const Profile *p = connectionProfile();
    if (!p)
        p = currentProfile();

    // 终点：优先用真实地理结果；没有则用名称启发式兜底（只为保持既有测试）。
    QPointF destination;
    QString destinationLabel;
    bool destinationValid = false;
    if (m_nodeGeo.ok && validGeoPoint(m_nodeGeo.lon, m_nodeGeo.lat)) {
        destination = QPointF(m_nodeGeo.lon, m_nodeGeo.lat);
        destinationLabel = joinNonEmpty({m_nodeGeo.city, m_nodeGeo.region, m_nodeGeo.country});
        destinationValid = true;
    } else if (p != nullptr) {
        QPointF lonLat;
        QString label;
        if (guessLocation(p->name, &lonLat, &label)) {
            destination = lonLat;
            destinationLabel = label;
            destinationValid = true;
        }
    }

    if (destinationValid) {
        m_map->setMarker(destination, destinationLabel);
        m_map->setMarkerActive(true);
        m_map->centerOn(destination.x(), destination.y());
    } else {
        // 没有可信坐标时不画点：不伪造坐标。
        m_map->clearMarker();
    }

    if (destinationValid && m_hasOrigin
        && validGeoPoint(m_originLonLat.x(), m_originLonLat.y())) {
        m_map->setRouteEndpoints(m_originLonLat, QStringLiteral("本机"),
                                 destination, destinationLabel);
    } else if (m_map->showHopRoute()) {
        // 跳点线路显示期间不能 clearRoute —— MapView::clearRoute 会把跳点一起清掉。
        // 用 NaN 让默认起终点失效：(-1,-1) 仍在合法经纬度范围内，会被当成真实坐标。
        const QPointF invalid(qQNaN(), qQNaN());
        m_map->setRouteEndpoints(invalid, QString(), invalid, QString());
    } else {
        m_map->clearRoute();
    }
}

void MainWindow::startRouteTest()
{
    if (!m_sheet)
        return;

    const bool connectedNow = m_insightConnected && m_connected && m_conn
                              && m_conn->state() == ConnectionController::State::Connected;
    if (!connectedNow) {
        m_sheet->setRouteStatus(QStringLiteral("请先连接节点"), true);
        return;
    }

    // 测的是“当前连接目标”；没有 activeProfileId 时退回用户选中的节点。
    const Profile *p = connectionProfile();
    if (!p)
        p = currentProfile();
    if (!p) {
        m_sheet->setRouteStatus(QStringLiteral("请先选择节点"), true);
        return;
    }

    // 新一次测试让旧的 traceroute / 逐跳地理结果全部作废。
    ++m_routeGeneration;
    m_routeProbeGeneration = m_routeGeneration;
    m_hopGeoGeneration = m_routeGeneration;
    if (m_hopGeo)
        m_hopGeo->cancel();

    m_hopDisplays.clear();
    m_hopGeoIndex = 0;
    m_routeTestBusy = true;
    m_hopCountText = QStringLiteral("—");
    m_routeTruncated = false;

    m_sheet->clearRouteHops();
    m_sheet->setRouteStatus(QStringLiteral("正在测试线路…"));
    m_sheet->setRouteTestBusy(true);
    // 测试期间先收起跳点线路，让 MapView 回到默认起终点弧线（不伪造跳点）。
    if (m_map) {
        m_map->setRouteHops({});
        m_map->setShowHopRoute(false);
    }
    refreshIpPresentation();

    appendLog(QStringLiteral("开始线路测试：%1").arg(p->server));
    if (m_routeProbe)
        m_routeProbe->start(p->server);
}

void MainWindow::resolveNextHopGeo()
{
    if (!m_routeTestBusy || !m_hopGeo)
        return;

    // 无应答 / 没有地址的跳不需要查地理，直接跳过。
    // IpGeoLookup 单实例一次只能查一个，必须等 finished 后再发下一个。
    while (m_hopGeoIndex < m_hopDisplays.size()) {
        const HopDisplay &hop = m_hopDisplays.at(m_hopGeoIndex);
        if (hop.hasReply && !hop.address.isEmpty()) {
            m_hopGeoGeneration = m_routeGeneration;
            m_hopGeo->lookup(hop.address);
            return;
        }
        ++m_hopGeoIndex;
    }
    finishHopGeolocation();
}

void MainWindow::finishHopGeolocation()
{
    m_routeTestBusy = false;
    if (!m_sheet)
        return;

    m_sheet->setRouteTestBusy(false);

    QVector<BottomSheet::RouteHopView> views;
    views.reserve(m_hopDisplays.size());
    for (const HopDisplay &hop : m_hopDisplays) {
        BottomSheet::RouteHopView view;
        view.ttl = hop.ttl;
        view.address = hop.address;
        view.rttText = hop.rttText;
        view.hasReply = hop.hasReply;
        if (!hop.hasReply) {
            view.location = QStringLiteral("无应答");
        } else if (hop.geoOk) {
            view.location = hop.location.isEmpty() ? QStringLiteral("未知") : hop.location;
        } else {
            view.location = QStringLiteral("未知");
        }
        views.append(view);
    }
    m_sheet->setRouteHops(views);

    QString status = QStringLiteral("线路测试完成（%1）").arg(m_hopCountText);
    if (m_routeTruncated)
        status += QStringLiteral("（部分结果）");
    m_sheet->setRouteStatus(status, false);

    refreshIpPresentation();

    // 开关在测试前就是开的：等地全部查完后按新数据决定能否继续显示。
    if (m_sheet->showHopRoute() && !applyHopRouteToMap()) {
        m_sheet->setShowHopRoute(false);
        m_sheet->setRouteStatus(status + QStringLiteral("；可用跳点不足以绘制连线"), false);
    }
}

bool MainWindow::applyHopRouteToMap()
{
    if (!m_map)
        return false;

    QVector<MapView::RoutePoint> points;
    points.reserve(m_hopDisplays.size() + 1);
    int validCount = 0;

    // 起点「本机」：只有本机位置可信时才放；没有就整条线从第一个有效跳点开始。
    if (m_hasOrigin && validGeoPoint(m_originLonLat.x(), m_originLonLat.y())) {
        MapView::RoutePoint origin;
        origin.lon = m_originLonLat.x();
        origin.lat = m_originLonLat.y();
        origin.label = QStringLiteral("本机");
        origin.valid = true;
        points.append(origin);
        ++validCount;
    }

    // 每一跳都保留在数组里：无应答 / 无坐标的跳 valid=false，
    // MapView 会在那里断线，而不是把前后两跳直接连成一条假线。
    for (const HopDisplay &hop : m_hopDisplays) {
        MapView::RoutePoint point;
        point.lon = hop.lon;
        point.lat = hop.lat;
        point.ip = hop.address;
        point.label = hop.location.isEmpty() ? hop.address : hop.location;
        point.valid = hop.hasReply && hop.geoOk && validGeoPoint(hop.lon, hop.lat);
        if (point.valid)
            ++validCount;
        points.append(point);
    }

    // 有效点不足两个就画不出线（一个点只会是孤立的圆点），保持默认线路。
    if (validCount < 2)
        return false;

    m_map->setRouteHops(points);
    m_map->setShowHopRoute(true);
    return true;
}

void MainWindow::onProfileSelected(const QString &profileId)
{
    // 「节点」页选中变化 → 抽屉摘要 / 卡片 / 地图标记三处同步。
    //
    // 这三处以前是构造函数里一个 connect 到 QListWidget::currentRowChanged 的
    // lambda。现在节点页是独立组件，选中语义由 ProfilesPage 负责（它按 id 记忆，
    // 不按行号 —— 过滤时行号会平移），窗口只接收"哪条被选中"这一个事实。
    m_selectedProfileId = profileId;

    // 已连接状态下另选一条节点：**不断开**现有连接，但必须停止展示旧节点的
    // IP / 延迟 / 线路，并明确告诉用户“重新连接后才更新线路”。
    const bool connectedNow = m_connected && m_conn
                              && m_conn->state() == ConnectionController::State::Connected;
    const QString activeId = m_conn ? m_conn->activeProfileId() : QString();
    const bool switchedWhileConnected = connectedNow && !activeId.isEmpty()
                                        && profileId != activeId;
    if (switchedWhileConnected) {
        clearConnectionInsight();
        if (m_sheet) {
            const QString tip = QStringLiteral("节点已切换，重新连接后更新线路");
            m_sheet->setIpBarData(QStringLiteral("—"), QStringLiteral("—"), tip,
                                  QStringLiteral("—"));
            m_sheet->setIpDetailData(QStringLiteral("—"), tip, QStringLiteral("—"),
                                     QStringLiteral("—"), QStringLiteral("—"));
        }
    }

    // 连接洞察只跟“连接目标”走；这里不再取消 LatencyProbe ——
    // 换节点并不会让已发起的测量落到新节点上（结果写入的是 m_insight*）。
    // 断开 / 切换连接目标时由 clearConnectionInsight() 统一取消。

    // 「上次用的节点」落盘（SPEC settings.json 含 lastProfileId；
    // CONTRACT §schema 也定义了它）。
    //
    // 之前这个字段是**死的**：`Settings::setLastProfileId()` 全库零调用，
    // 只有定义。于是 B10 要求"删除后清空 lastProfileId"变成了一句空话 ——
    // 它从来没被写过，也就无所谓清空。QA 把它当缺陷报了上来。
    //
    // 现在在这里写：选中变化本就是"上次用的节点"这个语义的产生点。
    // 注意**空串不写**：onStoreChanged() 会因为节点被删而用空串回调这里，
    // 那时应该清空（下面这个分支处理），而"用户取消选中"同样是清空 ——
    // 两者语义一致，都是"当前没有在用的节点"。
    {
        Settings &s = Settings::instance();
        if (s.lastProfileId() != profileId) {
            s.setLastProfileId(profileId);
            s.save();
        }
    }

    const Profile *p = currentProfile();
    if (!p) {
        // 没有选中：把摘要退回中性文案，而不是留着上一个节点的名字
        // （那会让用户以为"还连着刚才那台"）。
        if (m_profileName)
            m_profileName->setText(QStringLiteral("未选择节点"));
        if (m_sheet) {
            m_sheet->setSummaryText(QStringLiteral("未选择节点"));
            m_sheet->setProtocolText(QString());   // 空串 → 抽屉里显示 "—"
        }
        updateSheetDetail(nullptr);   // 卡片一起退回中性
        // 地图标记必须撤掉。
        //
        // 这条是自测抓出来的真 bug：删除正在连接的节点时，onStoreChanged()
        // 会把选中清空并走到这里，但原来这里**没有**碰地图 —— 于是标记亮着，
        // 指向一个已经不存在的节点。用户看到的是"地图上还标着某个国家，
        // 而节点列表里根本没有它"。
        m_map->clearMarker();
        syncQuickSwitchSelection();
        return;
    }

    if (m_profileName)
        m_profileName->setText(p->name);
    // 折叠态四格里"当前节点"和"协议"两格。
    //
    // 节点名这里**只放名字**：原来写的是 "%1 · 未连接"，把状态塞进名字那一格，
    // 于是窄窗口下节点名被截断成"🇭🇰_香…" —— 而"有没有连上"由按钮图标、
    // 侧栏灯、节点卡小字三处同时表达，不该再占最宝贵的那一格。
    m_sheet->setSummaryText(p->name);
    m_sheet->setProtocolText(protocolDisplayName(p->protocol));
    // 节点卡 / 协议卡同步（展开态）。
    updateSheetDetail(p);

    QPointF lonLat;
    QString label;
    if (guessLocation(p->name, &lonLat, &label)) {
        m_map->setMarker(lonLat, label);
        // 用户要求"地图自动居中到节点所在地"：选节点就飞过去，
        // 不用用户自己拖地图找。
        m_map->centerOn(lonLat.x(), lonLat.y());
        // ⚠️ 打点沿用**当前真实连接态**：未连接时地图上不该出现任何定位点。
        //
        // 用户原话："现在地图没有连接的时候仍然会显示一个定位点"。
        // 旧实现是"断开态下选节点 → 画一个灰点（位置照样标出来）"，
        // 观感是"我还没连，地图上就已经标着一个国家"，很容易被读成
        // "已经连上了这台机器"。现在未连接 = 不画（连灰点也不画）。
        //
        // 已连接状态下另选了别的节点时也先不点亮：那条连接仍指向旧节点，
        // 亮一个新点会让人以为已经切过去了。
        m_map->setMarkerActive(m_connected && !switchedWhileConnected);
    } else {
        m_map->clearMarker();
    }

    // 快捷切换列表里同步高亮这一条。IP 展示只在连接目标变化时才更新，
    // 由连接洞察负责，这里不再按“选中项”重查地址。
    syncQuickSwitchSelection();
}

void MainWindow::refreshSubscriptionById(const QString &subscriptionId)
{
    if (!m_store)
        return;
    const Subscription *sub = m_store->findSubscription(subscriptionId);
    if (!sub) {
        // 该组可能是"手动添加"或孤儿（没有 Subscription 记录）：说明白，
        // 不要静默什么都不做 —— 静默正是"点了没反应"观感的来源。
        appendLog(QStringLiteral("这一组没有订阅地址，无法刷新（手动添加的节点只能删掉重加）"));
        statusBar()->showMessage(QStringLiteral("这一组没有订阅地址，无法刷新"), 5000);
        return;
    }

    // 先拷一份 url：findSubscription 返回的是 store 内部 QVector 元素的指针，
    // 拉取回来的 onSubscriptionFetched() 会 upsert + replaceSubscription
    // （vector 扩容，指针立刻失效）。跨异步边界持有它必然踩已释放内存。
    const QString url = sub->url;
    const QString name = sub->name;

    // 记住"这次刷新的是哪一个订阅"：onSubscriptionFetched() 里需要把结果
    // 归到**同一个 subscriptionId**，而不是按 URL 重新查一次（那会在
    // upsert 因 50 条上限失败时把节点写到别的组里）。
    m_refreshTargetSubscriptionId = subscriptionId;
    m_subName = name;
    appendLog(QStringLiteral("刷新订阅「%1」：%2")
                  .arg(name, Redact::subscriptionUrl(url)));
    startSubscriptionFetch(url);
}

const Profile *MainWindow::currentProfile() const
{
    if (!m_store)
        return nullptr;

    // ① 优先按"记住的选择"取。
    //    搜索过滤时该节点可能不在树上，但用户的选择**依然是它的意图** ——
    //    从控件反查会把"过滤"误解成"没选过"。
    if (!m_selectedProfileId.isEmpty()) {
        if (const Profile *p = m_store->find(m_selectedProfileId))
            return p;
        // 记着的节点已被删除 / 被订阅刷掉了：清掉这条失效记忆，返回"无选中"。
        // 这里**不再**去猜"用户大概想选哪一个" —— 猜错会让「连接」按钮
        // 连到一台用户没点的机器上，比"请先选择节点"坏得多。
        m_selectedProfileId.clear();
    }
    return nullptr;
}

void MainWindow::onConnectionStateChanged(int state)
{
    using S = ConnectionController::State;
    switch (static_cast<S>(state)) {
    case S::Connecting:
        m_statusText->setText(QStringLiteral("连接中…"));
        // 同一颗按钮进入"进行中"：置灰 + 改文案，避免用户重复点击。
        setConnectButtonBusy(QStringLiteral("连接中…"));
        // 还未连上：取消在途查询并清空上一轮的 IP / 延迟 / 线路。
        clearConnectionInsight();
        // F3：连接中必须给琥珀色反馈。这段是"用户点完连接后 1~3 秒"里唯一的
        // 视觉信号 —— 原来这里只有一行文字，而文字在抽屉里的状态行、不在视线焦点上，
        // 侧栏灯一直灰着，用户会再点一次（触发 BUSY）或以为卡死。
        setStatusDotPhase(DotPhase::Pending);
        if (m_statusDot)
            m_statusDot->setToolTip(QStringLiteral("连接中…"));
        break;
    case S::Connected: {
        setRunningState(true);
        m_statusText->setText(QStringLiteral("已连接"));
        appendLog(QStringLiteral("已连接（本地代理 127.0.0.1:%1 / :%2）")
                      .arg(m_conn->socksPort()).arg(m_conn->httpPort()));
        // 连接目标优先取 activeProfileId；测试 / 部分状态里退回当前选中节点。
        const Profile *p = connectionProfile();
        if (!p)
            p = currentProfile();
        // 自动检测：延迟 / 节点 IP 地理 / 本机位置。
        // 地图 marker 也由 updateMapInsight() 统一更新；地理尚未返回时先用
        // guessLocation 兜底，保证"Connected 就能看到标记"的既有行为。
        startConnectionInsight(p);
        break;
    }
    case S::Disconnecting:
        m_statusText->setText(QStringLiteral("断开中…"));
        setConnectButtonBusy(QStringLiteral("断开中…"));
        // 断开中同样是"正在动"：取消在途查询，避免结果在断开后才落地。
        clearConnectionInsight();
        // 断开中也是"正在动"：沿用 pending 琥珀，语义是"请稍等"，
        // 而不是给它单独造第五个颜色（用户分辨不出"连接中的琥珀"和"断开中的另一个琥珀"）。
        setStatusDotPhase(DotPhase::Pending);
        if (m_statusDot)
            m_statusDot->setToolTip(QStringLiteral("断开中…"));
        break;
    case S::Disconnected:
        setRunningState(false);
        m_statusText->setText(QStringLiteral("已停止"));
        // 断开 = 地图上不该再有定位点、IP 栏回到空状态。
        // 在途回调由 generation 丢弃（见 clearConnectionInsight）。
        clearConnectionInsight();
        break;
    case S::Failed:
        setRunningState(false);
        m_statusText->setText(QStringLiteral("连接失败"));
        // F3：失败要红。setRunningState(false) 刚把灯落成灰的"未连接"，
        // 这里必须**覆盖**成 danger —— 否则"内核起不来"和"用户自己断开"
        // 在侧栏看起来一模一样，而这两件事的处理方式完全不同。
        setStatusDotPhase(DotPhase::Failed);
        if (m_statusDot)
            m_statusDot->setToolTip(QStringLiteral("连接失败"));
        // 失败时同样回到空状态：连接未建立，任何地址都是假的。
        clearConnectionInsight();
        break;
    }
}

void MainWindow::onConnectionLog(const QString &line)
{
    appendLog(line);
}

void MainWindow::onConnectionError(const QString &message, const QString &code)
{
    appendLog(QStringLiteral("[%1] %2").arg(code, message));
    statusBar()->showMessage(message, 8000);
}

bool MainWindow::guessLocation(const QString &name, QPointF *lonLat, QString *label,
                               QString *regionCode)
{
    // 节点名启发式：机场普遍在名字里带国家/城市（含 emoji 国旗）。
    // 认不出就返回 false，让调用方清掉标记——**绝不猜**（错误的标记比没有更糟）。
    //
    // code 是 ISO 3166-1 两位国家/地区代码：折叠态「连接 IP · 地区」块用它
    // 显示地区，地图标记仍只用城市名。两者共用同一张表，避免"地图认得东京、
    // IP 块却认不出"这种同源数据的分裂。
    struct Entry {
        const char *key;
        double lon;
        double lat;
        const char *city;
        const char *code;
    };
    static const Entry kTable[] = {
        {"东京", 139.69, 35.68, "Tokyo", "JP"},       {"tokyo", 139.69, 35.68, "Tokyo", "JP"},
        {"日本", 139.69, 35.68, "Tokyo", "JP"},       {"japan", 139.69, 35.68, "Japan", "JP"},
        {"大阪", 135.50, 34.69, "Osaka", "JP"},       {"osaka", 135.50, 34.69, "Osaka", "JP"},
        {"香港", 114.17, 22.32, "Hong Kong", "HK"},   {"hong", 114.17, 22.32, "Hong Kong", "HK"},
        {"台湾", 121.56, 25.03, "Taipei", "TW"},      {"台北", 121.56, 25.03, "Taipei", "TW"},
        {"taiwan", 121.56, 25.03, "Taipei", "TW"},    {"taipei", 121.56, 25.03, "Taipei", "TW"},
        {"新加坡", 103.82, 1.35, "Singapore", "SG"},  {"singapore", 103.82, 1.35, "Singapore", "SG"},
        {"韩国", 126.98, 37.57, "Seoul", "KR"},       {"首尔", 126.98, 37.57, "Seoul", "KR"},
        {"korea", 126.98, 37.57, "Seoul", "KR"},      {"seoul", 126.98, 37.57, "Seoul", "KR"},
        {"美国", -118.24, 34.05, "Los Angeles", "US"},{"洛杉矶", -118.24, 34.05, "Los Angeles", "US"},
        {"los angeles", -118.24, 34.05, "Los Angeles", "US"},
        {"纽约", -74.01, 40.71, "New York", "US"},    {"new york", -74.01, 40.71, "New York", "US"},
        {"西雅图", -122.33, 47.61, "Seattle", "US"},  {"seattle", -122.33, 47.61, "Seattle", "US"},
        {"硅谷", -122.03, 37.35, "San Jose", "US"},   {"san jose", -122.03, 37.35, "San Jose", "US"},
        {"英国", -0.13, 51.51, "London", "GB"},       {"伦敦", -0.13, 51.51, "London", "GB"},
        {"london", -0.13, 51.51, "London", "GB"},
        {"德国", 8.68, 50.11, "Frankfurt", "DE"},     {"法兰克福", 8.68, 50.11, "Frankfurt", "DE"},
        {"frankfurt", 8.68, 50.11, "Frankfurt", "DE"},
        {"荷兰", 4.90, 52.37, "Amsterdam", "NL"},     {"阿姆斯特丹", 4.90, 52.37, "Amsterdam", "NL"},
        {"俄罗斯", 37.62, 55.76, "Moscow", "RU"},     {"莫斯科", 37.62, 55.76, "Moscow", "RU"},
        {"澳大利亚", 151.21, -33.87, "Sydney", "AU"}, {"悉尼", 151.21, -33.87, "Sydney", "AU"},
        {"sydney", 151.21, -33.87, "Sydney", "AU"},
        {"法国", 2.35, 48.86, "Paris", "FR"},         {"巴黎", 2.35, 48.86, "Paris", "FR"},
        {"土耳其", 28.98, 41.01, "Istanbul", "TR"},   {"istanbul", 28.98, 41.01, "Istanbul", "TR"},
        {"印度", 72.88, 19.08, "Mumbai", "IN"},       {"mumbai", 72.88, 19.08, "Mumbai", "IN"},
    };

    const QString lower = name.toLower();
    for (const Entry &e : kTable) {
        if (lower.contains(QString::fromUtf8(e.key))) {
            *lonLat = QPointF(e.lon, e.lat);
            *label = QString::fromUtf8(e.city);
            if (regionCode != nullptr)
                *regionCode = QString::fromLatin1(e.code);
            return true;
        }
    }
    return false;
}
