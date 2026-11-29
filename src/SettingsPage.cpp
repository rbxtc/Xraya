#include "SettingsPage.h"

#include "CoreLocator.h"
#include "Paths.h"
#include "Profile.h"
#include "Settings.h"
#include "Theme.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPixmap>
#include <QProcess>
#include <QPushButton>
// QResizeEvent：resizeEvent() 只夹单列宽度（见头文件，不切换列数）。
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
// 720 是"标签 + 控件"一行都舒服的宽度。
//
// 布局约束（2026-11-29）：本页**严格单列**，这个常量决定单列的内容宽度上限；
// 超宽窗口下多余空间留在右侧，不再切换成并排两列。
constexpr int kFormMaxWidth = 720;

// 标签列固定宽度（QSS 里 #settingsLabel 没有宽度，靠这里定死）。
// 80 是"地图透明度 / 界面透明度 / 本地端口"这些最长标签在 13px 下的
// 对齐值；窄窗口下 96 会把输入控件挤出可视区。
constexpr int kLabelWidth = 80;

// icon-only 按钮的图标染色：QIcon 不跟随 QSS 的 color，必须按当前主题预先染色。
QIcon themedIcon(const QString &resourcePath, const QColor &color, int pixels = 20)
{
    const QIcon source(resourcePath);
    if (source.isNull())
        return source;

    QPixmap glyph = source.pixmap(QSize(pixels, pixels));
    if (glyph.isNull())
        return source;
    glyph.setDevicePixelRatio(1.0);

    QPixmap canvas(glyph.size());
    canvas.fill(Qt::transparent);
    {
        QPainter painter(&canvas);
        painter.drawPixmap(0, 0, glyph);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(canvas.rect(), color);
    }
    return QIcon(canvas);
}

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

// 分组卡容器（F10）：每个设置分组都套一层半透明底板，让"这一组从哪到哪"
// 一眼可见。QSS 用 `QWidget#settingsGroup`（app.qss 的「设置分组卡」一节）。
//
// 为什么同样要 WA_StyledBackground：理由同上 —— 不设属性 = QSS 的
// background-color 静默失效，分组卡会变成"只有边框没有底"的怪东西。
// 内边距 12 与圆角 12 对齐 app.qss 里 #settingsGroup 的 radius。
QWidget *settingsGroup(QWidget *parent)
{
    auto *box = new QWidget(parent);
    box->setObjectName(QStringLiteral("settingsGroup"));
    box->setAttribute(Qt::WA_StyledBackground, true);
    return box;
}

// 给分组卡里加行的统一入口：外层 QVBoxLayout 由调用方持有。
QVBoxLayout *groupLayout(QWidget *box, QVBoxLayout *root)
{
    auto *inner = new QVBoxLayout(box);
    inner->setContentsMargins(16, 12, 16, 12);
    // 组内行距 4：行本身有 40px 最小高度与 hover 底色，靠行高形成节奏；
    // 组间 20 才是"换了一组"的感知来源。
    inner->setSpacing(4);
    root->addWidget(box);
    return inner;
}

} // namespace

SettingsPage::SettingsPage(QWidget *parent)
    : QWidget(parent)
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    auto *header = new QVBoxLayout;
    header->setContentsMargins(0, 0, 0, 0);
    header->setSpacing(2);
    auto *title = new QLabel(QStringLiteral("设置"), this);
    title->setObjectName(QStringLiteral("pageTitle"));
    header->addWidget(title);
    auto *subtitle = new QLabel(QStringLiteral("外观、连接与数据管理。改动即时生效并自动保存。"), this);
    subtitle->setObjectName(QStringLiteral("pageSubtitle"));
    header->addWidget(subtitle);
    outer->addLayout(header);

    // 可滚动：设置项会越来越多，小窗口下不能把底部的项挤出去。
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    // ---- 整页布局：严格单列纵向排列 ----
    //
    // 用户明确要求（2026-11-29）：设置页禁止多列 / 网格 / 左右并排。
    // 所以这里不再按宽度在两列与单列之间切换，而是一条固定的纵向流：
    //   外观 → 连接 → 数据 → 关于
    // 每个分组自身也是一张卡、组内行继续纵向排列。
    // 单列的内容宽度仍受 kFormMaxWidth 约束，超宽窗口下多余空间留在右侧。
    auto *column = new QWidget;
    column->setObjectName(QStringLiteral("settingsColumn"));
    // 初始给一个最小可用宽度；真实宽度在第一次 resizeEvent 里按页面宽度夹取。
    column->setFixedWidth(360);
    m_column = column;

    auto *root = new QVBoxLayout(column);
    root->setContentsMargins(0, 12, 0, 12);
    // 组与组的间距 20：分组卡内部行距只有 4，
    // 组间留白是"换了一组"的感知来源。
    root->setSpacing(20);
    buildAppearance(root);
    buildConnection(root);
    buildData(root);
    buildAbout(root);
    root->addStretch(1);

    // QScrollArea 需要 QWidget 作为内容；外层 QHBoxLayout + 尾部 stretch
    // 让单列**贴左**。列宽由 resizeEvent 夹到 min(720, 可用宽度)。
    auto *host = new QWidget;
    host->setObjectName(QStringLiteral("settingsContent"));
    auto *hostLayout = new QHBoxLayout(host);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    hostLayout->setSpacing(0);
    hostLayout->addWidget(column, 0, Qt::AlignTop);
    hostLayout->addStretch(1);

    scroll->setWidget(host);

    // ⚠️ 这行必须在 scroll->setWidget(host) **之后**（顺序是会踩坑的，别调换）：
    //   QScrollArea::setWidget() 会把塞进去的控件**强制设成
    //   autoFillBackground(true)**（它认为"内容控件应该自己刷底"）。
    //   于是整块设置内容用 QPalette::Window（当前主题的窗口色）刷一遍，
    //   把整页底板（Theme::palette().pageSurface）盖住 —— 实测症状正是
    //   "设置页是一整块比其它页亮一档的灰底"。
    //   app.qss 那边用 `QScrollArea QWidget#qt_scrollarea_viewport` 只把
    //   viewport 刷透明了，**内容控件**这一层不在它的管辖内（那段注释里也写了：
    //   "内容控件默认不画背景；只有被显式设了 autoFillBackground 时才需要处理"）。
    //   这里就是那个例外 —— 在 C++ 里关掉最稳，不必为它加一条 QSS 规则。
    host->setAutoFillBackground(false);

    outer->addWidget(scroll, 1);

    reload();
}

void SettingsPage::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);

    // 严格单列：这里只改宽度，不改变列数 / 不搬动任何分组。
    // 预留 16px 给纵向滚动条与描边，避免出现横向滚动。
    if (m_column) {
        const int available = qMax(320, event->size().width() - 16);
        m_column->setFixedWidth(qMin(kFormMaxWidth, available));
    }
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

    // 每个分组用一张半透明卡片兜住：分组标题留在卡片外，
    // 卡片负责"这一组从哪到哪"的视觉边界。理由见 settingsGroup() 的注释。
    auto *card = settingsGroup(this);
    auto *g = groupLayout(card, root);

    // ---- 主题（深色 / 浅色）----
    // 分段按钮而不是下拉框：只有两个选项，分段一眼可见当前值，
    // 也符合 Material 3 的 segmented button 语言。
    auto *themeRow = new QWidget(this);
    auto *themeLayout = new QHBoxLayout(themeRow);
    themeLayout->setContentsMargins(0, 0, 0, 0);
    themeLayout->setSpacing(8);

    auto *segment = new QWidget(themeRow);
    segment->setObjectName(QStringLiteral("themeSegment"));
    auto *segmentLayout = new QHBoxLayout(segment);
    segmentLayout->setContentsMargins(4, 4, 4, 4);
    segmentLayout->setSpacing(2);

    m_themeGroup = new QButtonGroup(segment);
    m_themeGroup->setExclusive(true);
    struct ThemeOption { const char *text; int mode; };
    static const ThemeOption kThemeOptions[] = {{"深色", 0}, {"浅色", 1}};
    for (const ThemeOption &option : kThemeOptions) {
        auto *button = new QToolButton(segment);
        button->setObjectName(QStringLiteral("segmentButton"));
        button->setText(QString::fromUtf8(option.text));
        button->setCheckable(true);
        button->setCursor(Qt::PointingHandCursor);
        m_themeGroup->addButton(button, option.mode);
        segmentLayout->addWidget(button);
        connect(button, &QToolButton::clicked, this, [this, mode = option.mode] {
            emit themeModeChanged(mode);
            QSettings().setValue(QStringLiteral("ui/themeMode"), mode);
        });
    }
    m_themeGroup->button(0)->setChecked(true);

    themeLayout->addWidget(segment);
    themeLayout->addStretch(1);
    g->addWidget(formRow(QStringLiteral("主题"), themeRow, this));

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
    g->addWidget(formRow(QStringLiteral("地图透明度"), mapSliderRow, this));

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
    g->addWidget(formRow(QStringLiteral("界面透明度"), uiSliderRow, this));

    connect(m_uiOpacity, &QSlider::valueChanged, this, [this](int v) {
        m_uiOpacityValue->setText(QStringLiteral("%1%").arg(v));
        emit uiOpacityChanged(v);
        QSettings().setValue(QStringLiteral("ui/uiOpacity"), v);
    });

    auto *uiHint = new QLabel(
        QStringLiteral("最低 %1%%：再低面板几乎看不见，会无法点回设置。").arg(kMinUiOpacity), this);
    uiHint->setObjectName(QStringLiteral("settingsHint"));
    uiHint->setWordWrap(true);
    g->addWidget(formRow(QString(), uiHint, this));

    // ---- 强调色 ----
    m_accentRow = new QWidget(this);
    auto *accentLayout = new QHBoxLayout(m_accentRow);
    accentLayout->setContentsMargins(0, 0, 0, 0);
    accentLayout->setSpacing(8);

    struct Preset { const char *name; const char *hex; };
    // 全部选择"白字可读"的深度档位：强调色还会被用作实心按钮底色，
    // 过浅的色（旧版的浅琥珀）会让白字对比度掉到 2:1 以下。
    static const Preset kPresets[] = {
        {"靛蓝", "#4C8DF6"},   // 默认（Google 蓝）
        {"天青", "#0E8FA8"},
        {"翠绿", "#1E9E63"},
        {"琥珀", "#B26A00"},
        {"玫红", "#C4316B"},
        {"石墨", "#5B6472"},
    };

    const QString currentAccent = QSettings()
        .value(QStringLiteral("ui/accentColor"), Theme::defaultAccent()).toString();

    auto *group = new QButtonGroup(m_accentRow);
    group->setExclusive(true);
    for (const Preset &preset : kPresets) {
        auto *swatch = new QToolButton(m_accentRow);
        swatch->setObjectName(QStringLiteral("accentSwatch"));
        swatch->setFixedSize(26, 26);
        swatch->setCursor(Qt::PointingHandCursor);
        swatch->setToolTip(QString::fromUtf8(preset.name));
        swatch->setCheckable(true);
        const QString hex = QString::fromLatin1(preset.hex);
        swatch->setChecked(hex.compare(currentAccent, Qt::CaseInsensitive) == 0);
        // 只写底色；边框 / 选中环交给 app.qss（带 @ON_SURFACE@ token），
        // 这样换主题时不用重建色板按钮。
        swatch->setStyleSheet(QStringLiteral(
            "QToolButton#accentSwatch { background-color: %1; }").arg(hex));
        group->addButton(swatch);
        accentLayout->addWidget(swatch);
        connect(swatch, &QToolButton::clicked, this, [this, hex] {
            emit accentColorChanged(hex);
            QSettings().setValue(QStringLiteral("ui/accentColor"), hex);
        });
    }
    accentLayout->addStretch(1);
    g->addWidget(formRow(QStringLiteral("强调色"), m_accentRow, this));

    // ---- 壁纸 ----
    auto *wallpaperRow = new QWidget(this);
    auto *wallpaperLayout = new QHBoxLayout(wallpaperRow);
    wallpaperLayout->setContentsMargins(0, 0, 0, 0);
    wallpaperLayout->setSpacing(8);

    m_wallpaperName = new QLabel(wallpaperRow);
    m_wallpaperName->setObjectName(QStringLiteral("settingsValue"));
    m_wallpaperName->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    // 允许换行：窄窗口下"（未选择，使用默认渐变）"这类长文案会把
    // 后面的选择/清除按钮挤出可视区（520px 实测）。
    m_wallpaperName->setWordWrap(true);

    auto *pickButton = new QPushButton(wallpaperRow);
    pickButton->setObjectName(QStringLiteral("settingsWallpaperPick"));
    pickButton->setText(QString());
    pickButton->setToolTip(QStringLiteral("选择壁纸图片"));
    pickButton->setProperty("iconOnly", true);
    pickButton->setFixedSize(40, 40);
    pickButton->setIcon(themedIcon(QStringLiteral(":/icons/image.svg"),
                                   Theme::palette().onSurfaceVariant));
    pickButton->setIconSize(QSize(20, 20));
    connect(pickButton, &QPushButton::clicked, this, &SettingsPage::pickWallpaper);
    auto *clearButton = new QPushButton(wallpaperRow);
    clearButton->setObjectName(QStringLiteral("settingsWallpaperClear"));
    clearButton->setText(QString());
    clearButton->setToolTip(QStringLiteral("清除壁纸"));
    clearButton->setProperty("iconOnly", true);
    clearButton->setFixedSize(40, 40);
    clearButton->setIcon(themedIcon(QStringLiteral(":/icons/trash.svg"),
                                    Theme::palette().onSurfaceVariant));
    clearButton->setIconSize(QSize(20, 20));
    connect(clearButton, &QPushButton::clicked, this, [this] {
        QSettings().remove(QStringLiteral("ui/wallpaperPath"));
        emit wallpaperCleared();
        reload();
    });

    wallpaperLayout->addWidget(m_wallpaperName, 1);
    wallpaperLayout->addWidget(pickButton);
    wallpaperLayout->addWidget(clearButton);
    g->addWidget(formRow(QStringLiteral("壁纸"), wallpaperRow, this));
}

void SettingsPage::buildConnection(QVBoxLayout *root)
{
    root->addWidget(sectionLabel(QStringLiteral("连接"), this));

    auto *group = settingsGroup(this);
    auto *g = groupLayout(group, root);

    // ---- 内核路径 ----
    auto *coreRow = new QWidget(this);
    auto *coreLayout = new QHBoxLayout(coreRow);
    coreLayout->setContentsMargins(0, 0, 0, 0);
    coreLayout->setSpacing(8);

    m_corePath = new QLineEdit(coreRow);
    m_corePath->setPlaceholderText(QStringLiteral("xray 可执行文件路径"));
    m_corePath->setReadOnly(true);

    auto *browseButton = new QPushButton(coreRow);
    browseButton->setObjectName(QStringLiteral("settingsCoreBrowse"));
    browseButton->setText(QString());
    browseButton->setToolTip(QStringLiteral("浏览、选择 xray 可执行文件"));
    browseButton->setProperty("iconOnly", true);
    browseButton->setFixedSize(40, 40);
    browseButton->setIcon(themedIcon(QStringLiteral(":/icons/folder-open.svg"),
                                     Theme::palette().onSurfaceVariant));
    browseButton->setIconSize(QSize(20, 20));
    connect(browseButton, &QPushButton::clicked, this, &SettingsPage::pickCore);

    coreLayout->addWidget(m_corePath, 1);
    coreLayout->addWidget(browseButton);
    g->addWidget(formRow(QStringLiteral("内核"), coreRow, this));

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
    // 窄窗口下限宽：默认 sizeHint 会把「SOCKS + HTTP」两行挤出可视区。
    m_socksPort->setMinimumWidth(72);
    m_socksPort->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    auto *httpLabel = new QLabel(QStringLiteral("HTTP"), portRow);
    httpLabel->setObjectName(QStringLiteral("settingsValue"));
    m_httpPort = new QSpinBox(portRow);
    m_httpPort->setRange(1024, 65535);
    m_httpPort->setValue(10809);
    m_httpPort->setMinimumWidth(72);
    m_httpPort->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    portLayout->addWidget(socksLabel);
    portLayout->addWidget(m_socksPort);
    portLayout->addSpacing(12);
    portLayout->addWidget(httpLabel);
    portLayout->addWidget(m_httpPort);
    portLayout->addStretch(1);
    g->addWidget(formRow(QStringLiteral("本地端口"), portRow, this));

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
    g->addWidget(formRow(QString(), portHint, this));
}

void SettingsPage::buildData(QVBoxLayout *root)
{
    root->addWidget(sectionLabel(QStringLiteral("数据"), this));

    auto *group = settingsGroup(this);
    auto *g = groupLayout(group, root);

    // ---- 地理定位方式 ----
    // 三档：名称启发式（离线、零请求）/ 离线 GeoIP 库 / 在线 API。
    // 默认用启发式：不联网、瞬时、绝大多数机场节点名里就带地名。
    m_geoMode = new QComboBox(this);
    m_geoMode->addItem(QStringLiteral("名称启发式（离线，推荐）"));
    m_geoMode->addItem(QStringLiteral("离线 GeoIP 库"));
    m_geoMode->addItem(QStringLiteral("在线 API（ip-api.com）"));
    m_geoMode->setCurrentIndex(0);
    g->addWidget(formRow(QStringLiteral("定位方式"), m_geoMode, this));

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
    g->addWidget(formRow(QString(), geoHint, this));

    // ---- GeoIP 库更新 ----
    auto *geoRow = new QWidget(this);
    auto *geoLayout = new QHBoxLayout(geoRow);
    geoLayout->setContentsMargins(0, 0, 0, 0);
    geoLayout->setSpacing(8);

    auto *updateButton = new QPushButton(QStringLiteral("更新 GeoIP 数据"), geoRow);
    connect(updateButton, &QPushButton::clicked, this, &SettingsPage::geoUpdateRequested);

    geoLayout->addWidget(updateButton);
    geoLayout->addStretch(1);
    g->addWidget(formRow(QStringLiteral("GeoIP 库"), geoRow, this));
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

    // 虽然只有 3 行，仍然套分组卡：整页四个分组若三个有卡、一个没有，
    // 读者会以为「关于」是漏排的散行。一致的结构比"按行数省一层框"重要。
    auto *group = settingsGroup(this);
    auto *g = groupLayout(group, root);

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
    g->addWidget(formRow(QStringLiteral("应用版本"), versionRow, this));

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
    g->addWidget(formRow(QStringLiteral("内核版本"), coreVersionRow, this));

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

    auto *openDirButton = new QPushButton(pathRow);
    openDirButton->setObjectName(QStringLiteral("settingsOpenDir"));
    openDirButton->setText(QString());
    openDirButton->setToolTip(QStringLiteral("在文件管理器中打开数据目录"));
    openDirButton->setProperty("iconOnly", true);
    openDirButton->setFixedSize(40, 40);
    openDirButton->setIcon(themedIcon(QStringLiteral(":/icons/folder.svg"),
                                      Theme::palette().onSurfaceVariant));
    openDirButton->setIconSize(QSize(20, 20));
    // 点击用 QDesktopServices 交给系统，不自己拼 `xdg-open`：
    // 跨平台、且不阻塞 UI 线程。
    connect(openDirButton, &QPushButton::clicked, this, [this] {
        const QString dir = Paths::dataDir();
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(dir)))
            m_projectPath->setToolTip(QStringLiteral("无法打开目录，路径：%1").arg(dir));
    });

    pathLayout->addWidget(m_projectPath, 1);
    pathLayout->addWidget(openDirButton);
    g->addWidget(formRow(QStringLiteral("数据目录"), pathRow, this));

    auto *aboutHint = new QLabel(
        QStringLiteral("内核版本由当前内核路径执行 `xray version` 得到（只读）。"),
        this);
    aboutHint->setObjectName(QStringLiteral("settingsHint"));
    aboutHint->setWordWrap(true);
    g->addWidget(formRow(QString(), aboutHint, this));
}

void SettingsPage::probeCoreVersion(const QString &corePath)
{
    if (!m_coreVersion)
        return;

    // 空路径 / 文件不存在：直接给结论，不起进程。
    // "未设置"与"检测失败"是两件事，文案必须分开 —— 前者是用户没配，
    // 后者是配了但跑不起来（权限、架构不对、选错了文件），对排障意义完全不同。
    if (corePath.isEmpty() || !QFileInfo::exists(corePath)) {
        m_coreVersion->setText(QStringLiteral("未检测到内核"));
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

    // 内核版本：路径口径与上面完全一致 —— 直接问 CoreLocator 要"可用路径"，
    // 不读 m_corePath 控件里的展示文本（那里可能是"未检测到内核"或一个
    // 存在但不可执行的错误路径）。这样就不存在第二套路径判断。
    if (!m_coreVersion)
        return;
    const CoreLocator::Result located = CoreLocator::locate(
        Settings::instance().corePath(),
        QSettings().value(QStringLiteral("core/path")).toString());
    const QString usableCorePath = located.path;   // 未命中时为空
    const QString stored = Settings::instance().coreVersion();
    if (!usableCorePath.isEmpty() && !stored.isEmpty()) {
        m_coreVersion->setText(stored);
        return;
    }
    probeCoreVersion(usableCorePath);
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

    // 主题分段按钮跟随持久化值（外部切主题后再打开本页也能对上）。
    if (m_themeGroup) {
        const int themeMode = qs.value(QStringLiteral("ui/themeMode"), 0).toInt();
        if (auto *button = m_themeGroup->button(themeMode == 1 ? 1 : 0))
            button->setChecked(true);
    }

    const QString wallpaper = qs.value(QStringLiteral("ui/wallpaperPath")).toString();
    m_wallpaperName->setText(wallpaper.isEmpty()
                                 ? QStringLiteral("（未选择，使用默认渐变）")
                                 : QFileInfo(wallpaper).fileName());
    m_wallpaperName->setToolTip(wallpaper);

    // 内核路径：与 MainWindow 用同一套自动定位（CoreLocator）。
    // explicit = Settings（权威），legacy = QSettings（旧版本兼容）。
    // 本页不再自行回落 /usr/bin/xray —— 候选顺序只存在于 CoreLocator 一处，
    // 否则会出现"实际连的路径"与"这里显示的路径"分裂。
    const QString explicitCore = settings.corePath();
    const QString legacyCore = qs.value(QStringLiteral("core/path")).toString();
    const CoreLocator::Result located = CoreLocator::locate(explicitCore, legacyCore);

    if (located.found) {
        m_corePath->setText(located.path);
        m_corePath->setToolTip(located.path);
    } else if (!explicitCore.trimmed().isEmpty() && QFileInfo::exists(explicitCore)) {
        // explicit 存在但不可执行：把路径显示出来，让用户看到自己配错了；
        // 但它**不算可用内核**，「关于」里的版本探测不会拿它去跑。
        m_corePath->setText(explicitCore);
        m_corePath->setToolTip(QStringLiteral(
            "该路径存在，但不是可执行文件（或没有执行权限），不能作为内核使用。"));
    } else {
        m_corePath->setText(QStringLiteral("未检测到内核"));
        m_corePath->setToolTip(QStringLiteral(
            "请将 xray 放到应用目录或应用目录下的 bin 目录，或点「浏览…」手动选择。"));
    }

    // 「关于」组：必须在 m_corePath 填好之后再刷 —— 它要用内核路径决定
    // 是回显已存版本、还是去起一次 `xray version` 探测。
    reloadAbout();

    // 图标是预先染色的位图：任何 reload（含构造 / 切主题）都按当前色板重刷。
    applyTheme();
}

void SettingsPage::applyTheme()
{
    const QColor iconColor = Theme::palette().onSurfaceVariant;
    if (auto *button = findChild<QPushButton *>(QStringLiteral("settingsWallpaperPick"))) {
        button->setIcon(themedIcon(QStringLiteral(":/icons/image.svg"), iconColor));
    }
    if (auto *button = findChild<QPushButton *>(QStringLiteral("settingsWallpaperClear"))) {
        button->setIcon(themedIcon(QStringLiteral(":/icons/trash.svg"), iconColor));
    }
    if (auto *button = findChild<QPushButton *>(QStringLiteral("settingsCoreBrowse"))) {
        button->setIcon(themedIcon(QStringLiteral(":/icons/folder-open.svg"), iconColor));
    }
    if (auto *button = findChild<QPushButton *>(QStringLiteral("settingsOpenDir"))) {
        button->setIcon(themedIcon(QStringLiteral(":/icons/folder.svg"), iconColor));
    }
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
