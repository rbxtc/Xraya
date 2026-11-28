#include "SettingsPage.h"

#include "Paths.h"
#include "Profile.h"
#include "Settings.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProcess>
#include <QPushButton>
// QResizeEvent：resizeEvent() 里要读 event->size()（见 applyColumnMode 的说明）。
// 头文件只前向声明它（避免把 QtGui 的重头文件拖进 .h），完整定义在这里取。
#include <QResizeEvent>
#include <QSettings>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace {

// 单列内容的最大宽度：设置页最怕横向拉满到 1200px，眼睛要来回扫。
// 720 是"标签 + 控件"两列都舒服的宽度。
//
// 本轮重构（抽屉 → 整页）后这个常量**不再直接**决定页面宽度：整页宽度下
// 布局改成"两列并排"（见 kColumnMinWidth / rebuildColumns），每列各自
// 用 720 作为上限。这样：
//   · 窗口宽（≥ 约 900px 可用宽度）→ 两列，首屏能放下全部设置项，不用滚；
//   · 窗口窄 → 退回单列（就是上一版的样子），保证极窄时不会把控件压成一条缝。
// 为什么不是"把 720 直接改成 1040 就完事"：单列拉到 1040 时，
// "地图透明度 [====滑块====] 100%"这一行里滑块会长到 900px，
// 拖动 1px 只变 0.1%——精确到没有意义，反而更难调到想要的值。
constexpr int kFormMaxWidth = 720;

// 两列布局的触发阈值：可用宽度 ≥ 2×kColumnMinWidth + 列间距才切两列。
// 360 是"每列至少能放下 96px 标签 + 一个像样的控件"的下限（360−96−12 = 252
// 给控件，滑块/输入框/下拉框都够用）。
// 取 360 而不是 380：900 宽的窗口下本页可用宽度是 788，阈值 380 时差 4px
// 就退回单列（实测 vscroll 0 → 234），而 360 的阈值是 752，能稳稳落在两列。
constexpr int kColumnMinWidth = 360;
// 两列之间的间距（16 = space-4，与组间距同档）。
constexpr int kColumnSpacing = 32;

// 标签列固定宽度（QSS 里 #settingsLabel 没有宽度，靠这里定死）。
// 96 是"内核 / 地图透明度 / 自动连接"这几个最长标签的两列对齐值。
constexpr int kLabelWidth = 96;

QLabel *sectionLabel(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("settingsSection"));
    return label;
}

// 一行「标签 + 控件」，标签固定宽度保证多行左对齐。
//
// F8 / F10（UI-STYLE.md §5.3）：
//   · objectName 统一为 settingsRow —— QSS 里的 `QWidget#settingsRow:hover`
//     规则靠它命中（整行悬停提亮，提示"这一行可交互"）。没有这个 objectName，
//     新加的每一行都是"死"的，hover 完全没反馈。
//   · 必须 setAttribute(WA_StyledBackground, true)：纯 QWidget 不设这个属性时
//     QSS 的 background **不生效**（#mapTopCard 就是靠这行才画出底的，
//     见 MainWindow.cpp:384）。漏掉的表现是"hover 规则写了但没反应"，
//     而且极难查 —— 选择器明明命中，只是控件自己不画背景。
//   · F10：所有新增行都必须走这个函数，不要各写一份 QHBoxLayout。
//     一份实现保证：spacing 12、标签 96px 右对齐、objectName 一致。
QWidget *formRow(const QString &labelText, QWidget *field, QWidget *parent)
{
    auto *row = new QWidget(parent);
    row->setObjectName(QStringLiteral("settingsRow"));
    row->setAttribute(Qt::WA_StyledBackground, true);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);

    auto *label = new QLabel(labelText, row);
    label->setObjectName(QStringLiteral("settingsLabel"));
    label->setFixedWidth(kLabelWidth);
    label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    layout->addWidget(label);
    layout->addWidget(field, 1);
    return row;
}

// 分组卡容器（F10）：组内行数超过 6 时套一层半透明底板，让"这一组到哪结束"
// 一眼可见。QSS 用 `QWidget#settingsGroup`（app.qss:1324）。
//
// 为什么同样要 WA_StyledBackground：理由同上 —— 不设属性 = QSS 的
// background-color 静默失效，分组卡会变成"只有边框没有底"的怪东西。
// 内边距 12 与圆角 12 对齐 app.qss 里 #settingsGroup 的 radius。
[[maybe_unused]] QWidget *settingsGroup(QWidget *parent)
{
    auto *box = new QWidget(parent);
    box->setObjectName(QStringLiteral("settingsGroup"));
    box->setAttribute(Qt::WA_StyledBackground, true);
    return box;
}

// 给分组卡里加行的统一入口：外层 QVBoxLayout 由调用方持有。
[[maybe_unused]] QVBoxLayout *groupLayout(QWidget *box, QVBoxLayout *root)
{
    auto *inner = new QVBoxLayout(box);
    inner->setContentsMargins(12, 10, 12, 10);
    // 组内行距 8：比组间的 16 小一档，读者的"同组"感知来自这个差值。
    inner->setSpacing(8);
    root->addWidget(box);
    return inner;
}

} // namespace

SettingsPage::SettingsPage(QWidget *parent)
    : QWidget(parent)
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 4, 0, 0);
    outer->setSpacing(0);

    auto *title = new QLabel(QStringLiteral("设置"), this);
    title->setObjectName(QStringLiteral("pageTitle"));
    outer->addWidget(title);

    // 可滚动：设置项会越来越多，小窗口下不能把底部的项挤出去。
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    // ---- 整页之后的布局：一列 or 两列（自适应）----
    //
    // 上一版这一页活在抽屉里，可用宽度 320~600，只能是单列 + 纵向滚动。
    // 升为整页后（见 MainWindow::wrapFullPage）宽度到了 1100+，
    // 若还是单列，用户会看到"左边一窄条设置、右边一大片空"，
    // 而且全部设置项加起来 875px 高，仍要滚 164px 才看得到「关于」——
    // 这正是"整页之后能放下所有设置项，不用滚动"要解决的问题。
    //
    // 做法：把 5 个分组按**语义**分到两列（不是按顺序硬劈一半）：
    //   左列 = 「外观」+「连接」（用户最常改的、需要看主窗口实时效果的）
    //   右列 = 「数据」+「关于」（配置一次就很少动的）
    // 这样两列高度接近（≈440 / ≈420），视觉上不会一列很长一列很短。
    //
    // 为什么用 QGridLayout 而不是两个并排 QVBoxLayout + resizeEvent 切换：
    //   resizeEvent 里 addWidget/removeWidget 会在拖动窗口时反复重排，
    //   而且重排过程中控件的父子关系变化会引起焦点丢失（用户正在编辑的
    //   QLineEdit 会在一次 resize 中失焦）。QGridLayout 的"同一批控件
    //   放 1 列或 2 列"只是换一个布局项的位置，控件本身不重建、不失焦。
    m_columns = new QGridLayout;
    m_columns->setContentsMargins(0, 8, 0, 8);
    // 列间距 32（两列之间的呼吸），行间距 16（组与组的呼吸，沿用 F9 的 16）。
    m_columns->setHorizontalSpacing(kColumnSpacing);
    m_columns->setVerticalSpacing(16);

    auto *leftColumn = new QWidget;
    auto *leftRoot = new QVBoxLayout(leftColumn);
    leftRoot->setContentsMargins(0, 0, 0, 0);
    leftRoot->setSpacing(16);
    buildAppearance(leftRoot);
    buildConnection(leftRoot);
    leftRoot->addStretch(1);

    auto *rightColumn = new QWidget;
    auto *rightRoot = new QVBoxLayout(rightColumn);
    rightRoot->setContentsMargins(0, 0, 0, 0);
    rightRoot->setSpacing(16);
    buildData(rightRoot);
    buildAbout(rightRoot);
    rightRoot->addStretch(1);

    m_leftColumn = leftColumn;
    m_rightColumn = rightColumn;

    // QGridLayout 不能直接当 scroll->setWidget() 的实参（那是 QWidget*），
    // 所以挂到一个容器上。容器自身不限宽 —— 宽度约束落在两个列容器上。
    //
    // 外层再套一层 QHBoxLayout + addStretch：**左对齐**而不是把两列撑满。
    // 没有这一层时，超宽窗口（1600+）上 QGridLayout 会把多余空间分给列，
    // 实测两个列标题会分别落在 x=5 与 x=762 —— 内容整体居中偏右，
    // 与侧栏形成的竖线断掉（x=5 那一列还压到了侧栏留白的边上）。
    // 有了 stretch，多出来的宽度留在右边（交给页面底板），
    // 两列始终贴着左边那条竖线，与主界面的抽屉左边界对齐。
    auto *host = new QWidget;
    host->setObjectName(QStringLiteral("settingsContent"));
    auto *hostLayout = new QHBoxLayout(host);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    hostLayout->setSpacing(0);
    hostLayout->addLayout(m_columns, 0);
    hostLayout->addStretch(1);

    // 首帧先按单列摆好（此时 width() 还是构造期默认值）。真正的两列判定
    // 由第一次 resizeEvent 触发 —— 那时页面已经拿到了整页宽度。
    applyColumnMode(false);
    scroll->setWidget(host);

    // ⚠️ 这行必须在 scroll->setWidget(host) **之后**（顺序是会踩坑的，别调换）：
    //   QScrollArea::setWidget() 会把塞进去的控件**强制设成
    //   autoFillBackground(true)**（它认为"内容控件应该自己刷底"）。
    //   于是整块设置内容用 QPalette::Window（Theme 里是 #1e2024 的旧窗口灰）
    //   刷一遍，把整页面板（#0C0D12）盖住 —— 实测症状正是
    //   "设置页是一整块比其它页亮一档的灰底"。
    //   app.qss 那边用 `QScrollArea QWidget#qt_scrollarea_viewport` 只把
    //   viewport 刷透明了，**内容控件**这一层不在它的管辖内（那段注释里也写了：
    //   "内容控件默认不画背景；只有被显式设了 autoFillBackground 时才需要处理"）。
    //   这里就是那个例外 —— 在 C++ 里关掉最稳，不必为它加一条 QSS 规则。
    host->setAutoFillBackground(false);

    outer->addWidget(scroll, 1);

    reload();
}

void SettingsPage::applyColumnMode(bool twoColumns)
{
    if (!m_columns || !m_leftColumn || !m_rightColumn)
        return;
    // 模式没变就什么都不做：resizeEvent 在拖动窗口时每帧都会来，
    // 无条件的 remove/add 会让布局每帧重算一次（并可能引起闪烁）。
    if (m_columnsReady && m_twoColumns == twoColumns)
        return;
    m_twoColumns = twoColumns;
    m_columnsReady = true;

    // 先把两列从布局里摘下来（不销毁控件，只是移出布局管理）——
    // 控件本身不重建，所以正在编辑的输入框不会因为一次窗口 resize 而失焦。
    m_columns->removeWidget(m_leftColumn);
    m_columns->removeWidget(m_rightColumn);

    // 每列都受 kFormMaxWidth 约束（窄窗口下它不会再起作用，因为拿不到那么宽）。
    m_leftColumn->setMaximumWidth(kFormMaxWidth);
    m_rightColumn->setMaximumWidth(kFormMaxWidth);

    if (twoColumns) {
        // 两列并排：左列第 0 列、右列第 1 列，各占一半宽度。
        m_columns->addWidget(m_leftColumn, 0, 0, Qt::AlignTop);
        m_columns->addWidget(m_rightColumn, 0, 1, Qt::AlignTop);
        m_columns->setColumnStretch(0, 1);
        m_columns->setColumnStretch(1, 1);
    } else {
        // 单列：两列上下堆在同一列（左列在上 → 视觉顺序与上一版完全一致：
        // 外观 → 连接 → 数据 → 关于）。
        m_columns->addWidget(m_leftColumn, 0, 0, Qt::AlignTop);
        m_columns->addWidget(m_rightColumn, 1, 0, Qt::AlignTop);
        m_columns->setColumnStretch(0, 1);
        m_columns->setColumnStretch(1, 0);
    }
    m_columns->invalidate();
}

void SettingsPage::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);

    // 自适应：可用宽度够两列就两列，否则单列。
    //
    // 阈值取 "2×列下限 + 列间距" 而不是写死 900：
    //   两列的每列都必须至少 kColumnMinWidth 宽（96px 标签 + 一个还能用的
    //   输入框/滑块），否则两列会比单列更难读 —— 那就不如老老实实单列。
    // 用 event->size().width() 而不是 this->width()：前者是本帧的真实尺寸，
    // 后者在 resizeEvent 里可能与 event 一致但语义更含糊。
    const int need = kColumnMinWidth * 2 + kColumnSpacing;
    applyColumnMode(event->size().width() >= need);
}

SettingsPage::~SettingsPage()
{
    // 见头文件：版本探测是异步的，用户可能在 5s 超时内就关掉窗口。
    // 这里显式收掉，避免 Qt 打印 "QProcess: Destroyed while process is still running"
    // 以及留下未回收的子进程。
    if (m_versionProbe && m_versionProbe->state() != QProcess::NotRunning) {
        m_versionProbe->kill();
        m_versionProbe->waitForFinished(300);
    }
}

void SettingsPage::buildAppearance(QVBoxLayout *root)
{
    root->addWidget(sectionLabel(QStringLiteral("外观"), this));

    // ---- 地图透明度 ----
    auto *mapSliderRow = new QWidget(this);
    auto *mapLayout = new QHBoxLayout(mapSliderRow);
    mapLayout->setContentsMargins(0, 0, 0, 0);
    mapLayout->setSpacing(12);

    m_mapOpacity = new QSlider(Qt::Horizontal, mapSliderRow);
    m_mapOpacity->setRange(0, 100);
    m_mapOpacityValue = new QLabel(QStringLiteral("100%"), mapSliderRow);
    m_mapOpacityValue->setObjectName(QStringLiteral("settingsValue"));
    m_mapOpacityValue->setFixedWidth(44);
    m_mapOpacityValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    mapLayout->addWidget(m_mapOpacity, 1);
    mapLayout->addWidget(m_mapOpacityValue);
    root->addWidget(formRow(QStringLiteral("地图透明度"), mapSliderRow, this));

    connect(m_mapOpacity, &QSlider::valueChanged, this, [this](int v) {
        m_mapOpacityValue->setText(QStringLiteral("%1%").arg(v));
        emit mapOpacityChanged(v);
        QSettings().setValue(QStringLiteral("ui/mapOpacity"), v);
    });

    // ---- 界面透明度 ----
    auto *uiSliderRow = new QWidget(this);
    auto *uiLayout = new QHBoxLayout(uiSliderRow);
    uiLayout->setContentsMargins(0, 0, 0, 0);
    uiLayout->setSpacing(12);

    m_uiOpacity = new QSlider(Qt::Horizontal, uiSliderRow);
    m_uiOpacity->setRange(kMinUiOpacity, 100);
    m_uiOpacityValue = new QLabel(QStringLiteral("100%"), uiSliderRow);
    m_uiOpacityValue->setObjectName(QStringLiteral("settingsValue"));
    m_uiOpacityValue->setFixedWidth(44);
    m_uiOpacityValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    uiLayout->addWidget(m_uiOpacity, 1);
    uiLayout->addWidget(m_uiOpacityValue);
    root->addWidget(formRow(QStringLiteral("界面透明度"), uiSliderRow, this));

    connect(m_uiOpacity, &QSlider::valueChanged, this, [this](int v) {
        m_uiOpacityValue->setText(QStringLiteral("%1%").arg(v));
        emit uiOpacityChanged(v);
        QSettings().setValue(QStringLiteral("ui/uiOpacity"), v);
    });

    auto *uiHint = new QLabel(
        QStringLiteral("最低 %1%%：再低面板几乎看不见，会无法点回设置。").arg(kMinUiOpacity), this);
    uiHint->setObjectName(QStringLiteral("settingsHint"));
    uiHint->setWordWrap(true);
    root->addWidget(formRow(QString(), uiHint, this));

    // ---- 强调色 ----
    m_accentRow = new QWidget(this);
    auto *accentLayout = new QHBoxLayout(m_accentRow);
    accentLayout->setContentsMargins(0, 0, 0, 0);
    accentLayout->setSpacing(8);

    struct Preset { const char *name; const char *hex; };
    static const Preset kPresets[] = {
        {"紫罗兰", "#7A6CFF"},   // 默认
        {"天青",   "#3B9EF5"},
        {"翠绿",   "#2FBF71"},
        {"琥珀",   "#E8A33D"},
        {"玫红",   "#E8558A"},
        {"石墨",   "#8E93A3"},
    };

    const QString currentAccent = QSettings()
        .value(QStringLiteral("ui/accentColor"), QStringLiteral("#7A6CFF")).toString();

    auto *group = new QButtonGroup(m_accentRow);
    group->setExclusive(true);
    for (const Preset &preset : kPresets) {
        auto *swatch = new QToolButton(m_accentRow);
        swatch->setFixedSize(26, 26);
        swatch->setCursor(Qt::PointingHandCursor);
        swatch->setToolTip(QString::fromUtf8(preset.name));
        swatch->setCheckable(true);
        const QString hex = QString::fromLatin1(preset.hex);
        swatch->setChecked(hex.compare(currentAccent, Qt::CaseInsensitive) == 0);
        swatch->setStyleSheet(QStringLiteral(
            "QToolButton { border: 2px solid transparent; border-radius: 13px;"
            "  background-color: %1; }"
            "QToolButton:hover { border-color: rgba(255,255,255,120); }"
            "QToolButton:checked { border-color: #FFFFFF; }").arg(hex));
        group->addButton(swatch);
        accentLayout->addWidget(swatch);
        connect(swatch, &QToolButton::clicked, this, [this, hex] {
            emit accentColorChanged(hex);
            QSettings().setValue(QStringLiteral("ui/accentColor"), hex);
        });
    }
    accentLayout->addStretch(1);
    root->addWidget(formRow(QStringLiteral("强调色"), m_accentRow, this));

    // ---- 壁纸 ----
    auto *wallpaperRow = new QWidget(this);
    auto *wallpaperLayout = new QHBoxLayout(wallpaperRow);
    wallpaperLayout->setContentsMargins(0, 0, 0, 0);
    wallpaperLayout->setSpacing(8);

    m_wallpaperName = new QLabel(wallpaperRow);
    m_wallpaperName->setObjectName(QStringLiteral("settingsValue"));
    m_wallpaperName->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

    auto *pickButton = new QPushButton(QStringLiteral("选择…"), wallpaperRow);
    connect(pickButton, &QPushButton::clicked, this, &SettingsPage::pickWallpaper);
    auto *clearButton = new QPushButton(QStringLiteral("清除"), wallpaperRow);
    connect(clearButton, &QPushButton::clicked, this, [this] {
        QSettings().remove(QStringLiteral("ui/wallpaperPath"));
        emit wallpaperCleared();
        reload();
    });

    wallpaperLayout->addWidget(m_wallpaperName, 1);
    wallpaperLayout->addWidget(pickButton);
    wallpaperLayout->addWidget(clearButton);
    root->addWidget(formRow(QStringLiteral("壁纸"), wallpaperRow, this));
}

void SettingsPage::buildConnection(QVBoxLayout *root)
{
    root->addWidget(sectionLabel(QStringLiteral("连接"), this));

    // ---- 内核路径 ----
    auto *coreRow = new QWidget(this);
    auto *coreLayout = new QHBoxLayout(coreRow);
    coreLayout->setContentsMargins(0, 0, 0, 0);
    coreLayout->setSpacing(8);

    m_corePath = new QLineEdit(coreRow);
    m_corePath->setPlaceholderText(QStringLiteral("xray 可执行文件路径"));
    m_corePath->setReadOnly(true);

    auto *browseButton = new QPushButton(QStringLiteral("浏览…"), coreRow);
    connect(browseButton, &QPushButton::clicked, this, &SettingsPage::pickCore);

    coreLayout->addWidget(m_corePath, 1);
    coreLayout->addWidget(browseButton);
    root->addWidget(formRow(QStringLiteral("内核"), coreRow, this));

    // ---- 本地端口 ----
    // 用户要知道代理挂在哪个端口，否则浏览器/系统代理没处填。
    auto *portRow = new QWidget(this);
    auto *portLayout = new QHBoxLayout(portRow);
    portLayout->setContentsMargins(0, 0, 0, 0);
    portLayout->setSpacing(8);

    auto *socksLabel = new QLabel(QStringLiteral("SOCKS"), portRow);
    socksLabel->setObjectName(QStringLiteral("settingsValue"));
    m_socksPort = new QSpinBox(portRow);
    m_socksPort->setRange(1024, 65535);
    m_socksPort->setValue(10808);

    auto *httpLabel = new QLabel(QStringLiteral("HTTP"), portRow);
    httpLabel->setObjectName(QStringLiteral("settingsValue"));
    m_httpPort = new QSpinBox(portRow);
    m_httpPort->setRange(1024, 65535);
    m_httpPort->setValue(10809);

    portLayout->addWidget(socksLabel);
    portLayout->addWidget(m_socksPort);
    portLayout->addSpacing(16);
    portLayout->addWidget(httpLabel);
    portLayout->addWidget(m_httpPort);
    portLayout->addStretch(1);
    root->addWidget(formRow(QStringLiteral("本地端口"), portRow, this));

    connect(m_socksPort, &QSpinBox::valueChanged, this, [this](int v) {
        // 本页只负责「控件 → 信号」和「界面回显用的 QSettings」。
        // 权威存储（Settings 单例，settings.json）由 MainWindow 的接线统一写 ——
        // 写入方只留一个，避免两边各写一次、字段规则悄悄分叉（这正是
        // "设置页说 2080、连接用 10808" 的成因）。
        emit socksPortChanged(v);
        QSettings().setValue(QStringLiteral("net/socksPort"), v);
    });
    connect(m_httpPort, &QSpinBox::valueChanged, this, [this](int v) {
        emit httpPortChanged(v);
        QSettings().setValue(QStringLiteral("net/httpPort"), v);
    });

    // 端口改动什么时候生效，必须写明白：端口是写进内核配置文件的，
    // 已连接的进程不会热改 —— 用户按了数字却什么都没发生会以为是 bug。
    auto *portHint = new QLabel(
        QStringLiteral("改动在下次连接时生效（内核按新端口重新生成配置）。"
                       "若端口被占用，会自动向后顺延尝试。"), this);
    portHint->setObjectName(QStringLiteral("settingsHint"));
    portHint->setWordWrap(true);
    root->addWidget(formRow(QString(), portHint, this));
}

void SettingsPage::buildData(QVBoxLayout *root)
{
    root->addWidget(sectionLabel(QStringLiteral("数据"), this));

    // ---- 地理定位方式 ----
    // 三档：名称启发式（离线、零请求）/ 离线 GeoIP 库 / 在线 API。
    // 默认用启发式：不联网、瞬时、绝大多数机场节点名里就带地名。
    m_geoMode = new QComboBox(this);
    m_geoMode->addItem(QStringLiteral("名称启发式（离线，推荐）"));
    m_geoMode->addItem(QStringLiteral("离线 GeoIP 库"));
    m_geoMode->addItem(QStringLiteral("在线 API（ip-api.com）"));
    m_geoMode->setCurrentIndex(0);
    root->addWidget(formRow(QStringLiteral("定位方式"), m_geoMode, this));

    connect(m_geoMode, &QComboBox::currentIndexChanged, this, [this](int idx) {
        // 同上：这里只广播 + 写回显用的 QSettings；
        // Settings 单例（权威）由 MainWindow 的接线写。
        emit geoModeChanged(idx);
        QSettings().setValue(QStringLiteral("geo/mode"), idx);
    });

    auto *geoHint = new QLabel(
        QStringLiteral("名称启发式：从节点名里识别国家/城市，不发起任何网络请求。"
                       "在线 API 会把节点地址发给第三方，仅在需要时启用。"),
        this);
    geoHint->setObjectName(QStringLiteral("settingsHint"));
    geoHint->setWordWrap(true);
    root->addWidget(formRow(QString(), geoHint, this));

    // ---- GeoIP 库更新 ----
    auto *geoRow = new QWidget(this);
    auto *geoLayout = new QHBoxLayout(geoRow);
    geoLayout->setContentsMargins(0, 0, 0, 0);
    geoLayout->setSpacing(8);

    auto *updateButton = new QPushButton(QStringLiteral("更新 GeoIP 数据"), geoRow);
    connect(updateButton, &QPushButton::clicked, this, &SettingsPage::geoUpdateRequested);

    geoLayout->addWidget(updateButton);
    geoLayout->addStretch(1);
    root->addWidget(formRow(QStringLiteral("GeoIP 库"), geoRow, this));
}

void SettingsPage::buildAbout(QVBoxLayout *root)
{
    // ---- 「关于」分组（UI-STYLE.md §4.6 的 Z1 / Z2 / Z5）----
    //
    // 为什么放在最底部、且**只读**：
    //   用户反馈"设置选项少了很多东西"。排障时用户的第一句话永远是
    //   "我这是哪个版本 / 内核是什么版本 / 配置到底存在哪" ——
    //   这三条以前只能去翻日志或猜，现在有一个固定落点。
    //   全部只读展示，不给任何会改状态的按钮：这一组的存在目的是"回答问题"，
    //   不是"操作"，混进操作按钮会让它变成又一个功能区块。
    root->addWidget(sectionLabel(QStringLiteral("关于"), this));

    // 组内 3 行 ≤ 6，按 F10 的口径不必套 #settingsGroup（那层底板是给
    // 长分组用的，3 行套上去会显得"框比内容还重"）。
    auto *versionRow = new QWidget(this);
    auto *versionLayout = new QHBoxLayout(versionRow);
    versionLayout->setContentsMargins(0, 0, 0, 0);
    versionLayout->setSpacing(8);
    m_appVersion = new QLabel(versionRow);
    // 复用 #settingsValue（等宽 + 正文色）：版本号是"一串数字"，等宽才对得齐。
    m_appVersion->setObjectName(QStringLiteral("settingsValue"));
    m_appVersion->setTextInteractionFlags(Qt::TextSelectableByMouse);
    versionLayout->addWidget(m_appVersion);
    versionLayout->addStretch(1);
    root->addWidget(formRow(QStringLiteral("应用版本"), versionRow, this));

    auto *coreVersionRow = new QWidget(this);
    auto *coreVersionLayout = new QHBoxLayout(coreVersionRow);
    coreVersionLayout->setContentsMargins(0, 0, 0, 0);
    coreVersionLayout->setSpacing(8);
    m_coreVersion = new QLabel(coreVersionRow);
    m_coreVersion->setObjectName(QStringLiteral("settingsValue"));
    m_coreVersion->setWordWrap(true);
    // 可选中复制：用户报 bug 时要把版本号贴给开发者，不能选中就得手抄。
    m_coreVersion->setTextInteractionFlags(Qt::TextSelectableByMouse);
    coreVersionLayout->addWidget(m_coreVersion, 1);
    root->addWidget(formRow(QStringLiteral("内核版本"), coreVersionRow, this));

    // 项目路径：用户说"项目路径"，这里给**数据目录**（配置 / 日志 / 节点都在其中）。
    // 显示的是静态文本，避免只读 QLineEdit 的"像一个输入框"的误导。
    auto *pathRow = new QWidget(this);
    auto *pathLayout = new QHBoxLayout(pathRow);
    pathLayout->setContentsMargins(0, 0, 0, 0);
    pathLayout->setSpacing(8);
    m_projectPath = new QLabel(pathRow);
    m_projectPath->setObjectName(QStringLiteral("settingsValue"));
    m_projectPath->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_projectPath->setWordWrap(true);
    // ellipsis 收窄：路径可能很长（/home/xxx/.local/share/Xraya），
    // 这里不给横向滚动条，宁可截断 —— 完整值在 tooltip 与"打开"按钮里。
    m_projectPath->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

    auto *openDirButton = new QPushButton(QStringLiteral("打开"), pathRow);
    openDirButton->setToolTip(QStringLiteral("在文件管理器中打开数据目录"));
    // 点击用 QDesktopServices 交给系统，不自己拼 `xdg-open`：
    // 跨平台、且不阻塞 UI 线程。
    connect(openDirButton, &QPushButton::clicked, this, [this] {
        const QString dir = Paths::dataDir();
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(dir)))
            m_projectPath->setToolTip(QStringLiteral("无法打开目录，路径：%1").arg(dir));
    });

    pathLayout->addWidget(m_projectPath, 1);
    pathLayout->addWidget(openDirButton);
    root->addWidget(formRow(QStringLiteral("数据目录"), pathRow, this));

    auto *aboutHint = new QLabel(
        QStringLiteral("内核版本由当前内核路径执行 `xray version` 得到（只读）。"),
        this);
    aboutHint->setObjectName(QStringLiteral("settingsHint"));
    aboutHint->setWordWrap(true);
    root->addWidget(formRow(QString(), aboutHint, this));
}

void SettingsPage::probeCoreVersion(const QString &corePath)
{
    if (!m_coreVersion)
        return;

    // 空路径 / 文件不存在：直接给结论，不起进程。
    // "未设置"与"检测失败"是两件事，文案必须分开 —— 前者是用户没配，
    // 后者是配了但跑不起来（权限、架构不对、选错了文件），对排障意义完全不同。
    if (corePath.isEmpty() || !QFileInfo::exists(corePath)) {
        m_coreVersion->setText(QStringLiteral("未设置内核路径"));
        m_coreVersion->setToolTip(QString());
        return;
    }

    if (!m_versionProbe) {
        m_versionProbe = new QProcess(this);
        // 合并 stderr：`xray version` 的问候语有时走 stderr，
        // 只读 stdout 会得到一个空字符串，看起来像探测失败。
        m_versionProbe->setProcessChannelMode(QProcess::MergedChannels);
    }
    // 同一时刻只允许一个探测：用户连续点两次"浏览…"时，
    // 旧进程的结果会覆盖新路径的结论（乱序完成），先杀掉再起。
    if (m_versionProbe->state() != QProcess::NotRunning) {
        m_versionProbe->kill();
        m_versionProbe->waitForFinished(500);
    }

    // 断掉上一次的连接（路径换过一次就重新绑，避免同一个 lambda 被触发两次
    // 而把旧路径的残留输出写进新结论）。
    QObject::disconnect(m_versionProbe, nullptr, this, nullptr);

    m_coreVersion->setText(QStringLiteral("正在检测…"));

    connect(m_versionProbe, &QProcess::errorOccurred, this,
            [this](QProcess::ProcessError) {
                // 起不来（没有执行权限 / 不是可执行文件）也算有结论，
                // 不能让界面永远停在"正在检测…"。
                m_coreVersion->setText(QStringLiteral("无法执行：%1").arg(m_versionProbe->errorString()));
            });
    connect(m_versionProbe, &QProcess::finished, this,
            [this](int exitCode, QProcess::ExitStatus status) {
                const QString out = QString::fromUtf8(m_versionProbe->readAll()).trimmed();
                if (status != QProcess::NormalExit || exitCode != 0 || out.isEmpty()) {
                    m_coreVersion->setText(
                        QStringLiteral("检测失败（退出码 %1）").arg(exitCode));
                    return;
                }
                // 只取第一行：`xray version` 第一行是 "Xray 26.11.9 (...)"，
                // 第二行是宣传语，放进设置页只是噪音。
                const QString firstLine = out.section(QLatin1Char('\n'), 0, 0).trimmed();
                m_coreVersion->setText(firstLine);
                m_coreVersion->setToolTip(out);   // 完整输出挂 tooltip，排障要看
                // 顺手存进 Settings：SPEC 的 coreVersion 字段本来就该有值，
                // 而 Settings 是权威存储（setup 里 coreVersion 一直是空的）。
                Settings &s = Settings::instance();
                s.setCoreVersion(firstLine);
                s.save();
            });

    m_versionProbe->start(corePath, {QStringLiteral("version")});
    // 5s 超时：网络盘 / 卡死的可执行文件不该让标签永远停在"正在检测…"。
    QTimer::singleShot(5000, this, [this] {
        if (m_versionProbe && m_versionProbe->state() != QProcess::NotRunning) {
            m_versionProbe->kill();
            m_coreVersion->setText(QStringLiteral("检测超时（5s 无响应）"));
        }
    });
}

void SettingsPage::reloadAbout()
{
    // 应用版本：编译期由 CMake 注入（CMakeLists.txt 的 XRAYA_VERSION）。
    // 不用 QCoreApplication::applicationVersion()：那依赖 main.cpp 先调
    // setApplicationVersion()，而设置页可能在测试里被单独构造 —— 直接读宏，
    // 任何构造路径都能拿到值，且和构建产物一一对应。
    if (m_appVersion)
        m_appVersion->setText(QStringLiteral(XRAYA_VERSION));

    if (m_projectPath) {
        const QString dir = Paths::dataDir();
        // 直接显示完整路径 + 自动换行，**不做**中间省略：
        // reload() 在构造期就会被调用，那时控件还没被布局赋宽（width() 是个
        // 几十像素的默认值），按宽度算省略号会把路径截成 "…a" 这种无信息量
        // 的样子，而且之后窗口变化也不会重算。换行是这里唯一稳的做法。
        m_projectPath->setText(dir);
        m_projectPath->setToolTip(dir);
    }

    // 内核版本：优先用已存的（避免每次打开设置页都起一个进程），
    // 没存过或路径变了才去探测一次。
    if (!m_coreVersion)
        return;
    const QString corePath = m_corePath ? m_corePath->text() : QString();
    const QString stored = Settings::instance().coreVersion();
    if (!stored.isEmpty()) {
        m_coreVersion->setText(stored);
        return;
    }
    probeCoreVersion(corePath);
}

void SettingsPage::pickWallpaper()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择壁纸"), QString(),
        QStringLiteral("图片 (*.png *.jpg *.jpeg *.webp *.bmp)"));
    if (path.isEmpty())
        return;
    QSettings().setValue(QStringLiteral("ui/wallpaperPath"), path);
    emit wallpaperPicked(path);
    reload();
}

void SettingsPage::reload()
{
    QSettings qs;

    // 端口 / 定位方式 / 内核路径从 **Settings 单例**读，而不是 QSettings。
    // 原因：连接逻辑（ConnectionController）只认 Settings（settings.json），
    // 本页若从 QSettings 回显，就会出现"界面显示 2080、实际连 10808"的分裂。
    // 外观三项仍从 QSettings 读：MainWindow 已经把它们同时写进两边，
    // 而 SettingsDialog（遗留代码，不许改）也只认 QSettings。
    Settings &settings = Settings::instance();

    // 用 QSignalBlocker 阻断：否则 setValue() 会把信号再打一轮，
    // 导致"打开设置页就把当前值又写了一遍盘"的无意义写入。
    {
        const QSignalBlocker b1(m_mapOpacity);
        const QSignalBlocker b2(m_uiOpacity);
        const QSignalBlocker b3(m_socksPort);
        const QSignalBlocker b4(m_httpPort);
        const QSignalBlocker b5(m_geoMode);

        m_mapOpacity->setValue(qs.value(QStringLiteral("ui/mapOpacity"), 100).toInt());
        m_uiOpacity->setValue(qs.value(QStringLiteral("ui/uiOpacity"), 100).toInt());
        m_socksPort->setValue(settings.socksPort());
        m_httpPort->setValue(settings.httpPort());

        // 枚举 → 下拉框索引（顺序必须与 addItem 的三档一致）
        int geoIndex = 0;
        switch (settings.geoMode()) {
        case Settings::GeoMode::Heuristic: geoIndex = 0; break;
        case Settings::GeoMode::Offline:   geoIndex = 1; break;
        case Settings::GeoMode::Online:    geoIndex = 2; break;
        }
        m_geoMode->setCurrentIndex(geoIndex);
    }

    m_mapOpacityValue->setText(QStringLiteral("%1%").arg(m_mapOpacity->value()));
    m_uiOpacityValue->setText(QStringLiteral("%1%").arg(m_uiOpacity->value()));

    const QString wallpaper = qs.value(QStringLiteral("ui/wallpaperPath")).toString();
    m_wallpaperName->setText(wallpaper.isEmpty()
                                 ? QStringLiteral("（未选择，使用深色渐变）")
                                 : QFileInfo(wallpaper).fileName());
    m_wallpaperName->setToolTip(wallpaper);

    // 内核路径同样以 Settings 为准，只在这边也为空时回落到 QSettings 里
    // 用户上次手选的路径（老版本只写 QSettings，升级后不该丢掉那个选择）。
    QString core = settings.corePath();
    if (core.isEmpty())
        core = qs.value(QStringLiteral("core/path")).toString();
    // 第三级回落：MainWindow 启动时若两边都为空、且 /usr/bin/xray 存在，
    // 会把它当作内核路径使用（见 MainWindow 的 m_corePath 初始化）。
    // 本页必须跟同一口径，否则会出现"实际连的是 /usr/bin/xray，
    // 设置页却显示未设置、关于里也显示未设置"这种最典型的界面/实际分裂。
    // 注意这**不是** SPEC 决策 9 禁止的"扫 PATH"：那说的是遍历 PATH 找内核，
    // 这里是 MainWindow 已采用的唯一固定已知路径，只是一个显示回落，不写盘。
    if (core.isEmpty() && QFileInfo::exists(QStringLiteral("/usr/bin/xray")))
        core = QStringLiteral("/usr/bin/xray");
    m_corePath->setText(core);

    // 「关于」组：必须在 m_corePath 填好之后再刷 —— 它要用内核路径决定
    // 是回显已存版本、还是去起一次 `xray version` 探测。
    reloadAbout();
}

void SettingsPage::pickCore()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择 xray 可执行文件"), QString(),
        QStringLiteral("可执行文件 (*)"));
    if (path.isEmpty())
        return;
    // QSettings 负责本页回显与遗留 SettingsDialog 的兼容；
    // Settings 单例（权威）由 MainWindow 的 corePathChanged 接线写。
    QSettings().setValue(QStringLiteral("core/path"), path);
    // 换了内核文件 → 旧版本号必然失效，先清掉再探测，
    // 否则"关于"里会一直显示上一个内核的版本（用户换了内核却显示旧版本号，
    // 是最容易让人怀疑"选没选上"的那类不一致）。
    Settings &s = Settings::instance();
    s.setCoreVersion(QString());
    s.save();
    emit corePathChanged(path);
    reload();
    probeCoreVersion(path);
}
