#include "SettingsPage.h"

#include "Autostart.h"
#include "CoreLocator.h"
#include "Paths.h"
#include "RoutingRule.h"
#include "RoutingRulesDialog.h"
#include "Profile.h"
#include "Settings.h"
#include "Theme.h"
#include "support/CaptureMode.h"

#include <QButtonGroup>
#include <QColor>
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
#include <QSettings>
#include <QScrollArea>
#include <QStyle>
#include <QSysInfo>
#include <QTimer>
#include <QUrl>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <utility>

namespace {

constexpr int kFormMaxWidth = 920;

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

QWidget *formRow(const QString &iconResource, const QString &titleText,
                 const QString &supportingText, QWidget *field, QWidget *parent,
                 QLabel **supportingOut = nullptr, const char *level = nullptr)
{
    auto *row = new QWidget(parent);
    row->setObjectName(QStringLiteral("settingsRow"));
    row->setAttribute(Qt::WA_Hover, true);
    row->setAttribute(Qt::WA_StyledBackground, true);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(10, 8, 10, 8);
    layout->setSpacing(14);

    auto *icon = new QLabel(row);
    icon->setObjectName(QStringLiteral("settingsRowIcon"));
    icon->setFixedSize(36, 36);
    icon->setAlignment(Qt::AlignCenter);
    const QString glyph = iconResource.isEmpty() ? QStringLiteral(":/icons/info.svg") : iconResource;
    icon->setProperty("iconResource", glyph);
    icon->setPixmap(themedIcon(glyph, Theme::palette().onSecondaryContainer).pixmap(20, 20));
    layout->addWidget(icon, 0, Qt::AlignVCenter);

    auto *textColumn = new QWidget(row);
    auto *textLayout = new QVBoxLayout(textColumn);
    textLayout->setContentsMargins(0, 0, 0, 0);
    textLayout->setSpacing(2);

    textLayout->addStretch(1);

    auto *title = new QLabel(titleText, textColumn);
    title->setObjectName(QStringLiteral("settingsLabel"));
    title->setWordWrap(true);
    title->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    title->setMinimumWidth(120);
    title->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    textLayout->addWidget(title);

    auto *supporting = new QLabel(supportingText, textColumn);
    supporting->setObjectName(QStringLiteral("settingsHint"));
    supporting->setWordWrap(true);
    supporting->setMinimumWidth(120);
    supporting->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    if (level != nullptr)
        supporting->setProperty("level", level);
    supporting->setVisible(!supportingText.isEmpty());
    textLayout->addWidget(supporting);

    textLayout->addStretch(1);
    if (supportingOut != nullptr)
        *supportingOut = supporting;

    layout->addWidget(textColumn, 1);

    auto *fieldHost = new QWidget(row);
    auto *fieldLayout = new QHBoxLayout(fieldHost);
    fieldLayout->setContentsMargins(0, 0, 0, 0);
    fieldLayout->setSpacing(0);
    fieldLayout->addWidget(field, 0, Qt::AlignRight | Qt::AlignVCenter);
    fieldHost->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    layout->addWidget(fieldHost, 0, Qt::AlignVCenter);

    if (auto *edit = qobject_cast<QLineEdit *>(field)) {
        edit->setMinimumWidth(260);
        edit->setMaximumWidth(400);
    } else if (auto *dropdown = qobject_cast<M3::Dropdown *>(field)) {
        dropdown->setMinimumWidth(180);
        dropdown->setMaximumWidth(280);
    } else if (auto *slider = qobject_cast<M3::Slider *>(field)) {
        slider->setMinimumWidth(200);
        slider->setMaximumWidth(320);
    } else if (auto *number = qobject_cast<M3::NumberField *>(field)) {
        number->setFixedWidth(132);
    } else if (auto *toggle = qobject_cast<M3::Switch *>(field)) {
        toggle->setFixedWidth(52);
    }
    return row;
}

M3::Switch *makeSwitch(const QString &objectName, QWidget *parent, bool checked = false)
{
    auto *toggle = new M3::Switch(parent);
    toggle->setObjectName(objectName);
    toggle->setChecked(checked);
    return toggle;
}

QWidget *settingsGroup(QWidget *parent)
{
    auto *box = new M3::Card(M3::CardRole::SurfaceContainer, M3::Shape::Xl, parent);
    box->setObjectName(QStringLiteral("settingsGroup"));
    return box;
}

QVBoxLayout *settingsGroupBlock(QVBoxLayout *root, const QString &title, QWidget *parent)
{
    auto *block = new QWidget(parent);
    block->setObjectName(QStringLiteral("settingsGroupBlock"));
    block->setAttribute(Qt::WA_StyledBackground, true);

    auto *blockLayout = new QVBoxLayout(block);
    blockLayout->setContentsMargins(0, 0, 0, 0);
    blockLayout->setSpacing(8);

    auto *label = new QLabel(title, block);
    label->setObjectName(QStringLiteral("settingsSection"));
    blockLayout->addWidget(label);

    auto *box = settingsGroup(block);
    auto *inner = new QVBoxLayout(box);
    inner->setContentsMargins(16, 12, 16, 12);
    inner->setSpacing(4);
    blockLayout->addWidget(box);

    root->addWidget(block);
    return inner;
}

} // namespace

SettingsPage::SettingsPage(QWidget *parent)
    : M3::Page(QStringLiteral(":/icons/settings.svg"), QStringLiteral("设置"),
               QStringLiteral("外观、连接与数据管理。改动即时生效并自动保存。"), parent)
{
    auto *outer = bodyLayout();

    auto *scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("settingsScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setMaximumWidth(960);

    auto *column = new QWidget;
    column->setObjectName(QStringLiteral("settingsColumn"));
    column->setMaximumWidth(kFormMaxWidth);

    auto *root = new QVBoxLayout(column);
    root->setContentsMargins(0, 16, 0, 24);
    root->setSpacing(24);
    buildAppearance(root);
    buildConnection(root);
    buildSystem(root);
    buildData(root);
    buildAbout(root);
    root->addStretch(1);

    auto *host = new QWidget;
    host->setObjectName(QStringLiteral("settingsContent"));
    auto *hostLayout = new QHBoxLayout(host);
    // Let the viewport resize its content in the same frame as the window.
    hostLayout->setContentsMargins(16, 0, 16, 0);
    hostLayout->setSpacing(0);
    hostLayout->addWidget(column, 1, Qt::AlignTop);

    scroll->setWidget(host);

    host->setAutoFillBackground(false);

    auto *scrollHost = new QWidget(this);
    auto *scrollHostLayout = new QHBoxLayout(scrollHost);
    scrollHostLayout->setContentsMargins(24, 0, 24, 0);
    scrollHostLayout->setSpacing(0);
    scrollHostLayout->addWidget(scroll, 1);
    outer->addWidget(scrollHost, 1);

    reload();
}

SettingsPage::~SettingsPage()
{
    if (m_versionProbe && m_versionProbe->state() != QProcess::NotRunning) {
        m_versionProbe->kill();
        m_versionProbe->waitForFinished(300);
    }
}

void SettingsPage::buildAppearance(QVBoxLayout *root)
{
    auto *g = settingsGroupBlock(root, QStringLiteral("外观"), this);

    auto *themeRow = new QWidget(this);
    auto *themeLayout = new QHBoxLayout(themeRow);
    themeLayout->setContentsMargins(0, 0, 0, 0);
    themeLayout->setSpacing(8);

    m_themeSegment = new M3::SegmentedControl(themeRow);
    m_themeSegment->setObjectName(QStringLiteral("themeSegment"));
    m_themeSegment->addOption(QStringLiteral("深色"), QStringLiteral(":/icons/moon.svg"));
    m_themeSegment->addOption(QStringLiteral("浅色"), QStringLiteral(":/icons/sun.svg"));
    connect(m_themeSegment, &M3::SegmentedControl::currentChanged, this, [this](int mode) {
        emit themeModeChanged(mode);
        QSettings().setValue(QStringLiteral("ui/themeMode"), mode);
    });
    themeLayout->addWidget(m_themeSegment);
    themeLayout->addStretch(1);
    themeRow->setMinimumWidth(260);
    g->addWidget(formRow(QStringLiteral(":/icons/palette.svg"), QStringLiteral("主题"),
                         QStringLiteral("深色 / 浅色即时切换，整套色调板同步更新。"),
                         themeRow, this));

    auto *mapSliderRow = new QWidget(this);
    auto *mapLayout = new QHBoxLayout(mapSliderRow);
    mapLayout->setContentsMargins(0, 0, 0, 0);
    mapLayout->setSpacing(12);

    m_mapOpacity = new M3::Slider(mapSliderRow);
    m_mapOpacity->setRange(0, 100);
    m_mapOpacityValue = new QLabel(QStringLiteral("100%"), mapSliderRow);
    m_mapOpacityValue->setObjectName(QStringLiteral("settingsValue"));
    m_mapOpacityValue->setFixedWidth(44);
    m_mapOpacityValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    mapLayout->addWidget(m_mapOpacity, 1);
    mapLayout->addWidget(m_mapOpacityValue);
    mapSliderRow->setFixedWidth(340);
    g->addWidget(formRow(QStringLiteral(":/icons/layers.svg"), QStringLiteral("地图透明度"),
                         QStringLiteral("只影响地图底图；0% 时完全隐去，保留壁纸。"),
                         mapSliderRow, this));

    connect(m_mapOpacity, &QSlider::valueChanged, this, [this](int v) {
        m_mapOpacityValue->setText(QStringLiteral("%1%").arg(v));
        emit mapOpacityChanged(v);
        QSettings().setValue(QStringLiteral("ui/mapOpacity"), v);
    });

    auto *uiSliderRow = new QWidget(this);
    auto *uiLayout = new QHBoxLayout(uiSliderRow);
    uiLayout->setContentsMargins(0, 0, 0, 0);
    uiLayout->setSpacing(12);

    m_uiOpacity = new M3::Slider(uiSliderRow);
    m_uiOpacity->setRange(kMinUiOpacity, 100);
    m_uiOpacityValue = new QLabel(QStringLiteral("100%"), uiSliderRow);
    m_uiOpacityValue->setObjectName(QStringLiteral("settingsValue"));
    m_uiOpacityValue->setFixedWidth(44);
    m_uiOpacityValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    uiLayout->addWidget(m_uiOpacity, 1);
    uiLayout->addWidget(m_uiOpacityValue);
    uiSliderRow->setFixedWidth(340);
    g->addWidget(formRow(QStringLiteral(":/icons/opacity.svg"), QStringLiteral("界面透明度"),
                         QStringLiteral("最低 %1%：再低面板几乎看不见，会无法点回设置。")
                             .arg(kMinUiOpacity),
                         uiSliderRow, this));

    connect(m_uiOpacity, &QSlider::valueChanged, this, [this](int v) {
        m_uiOpacityValue->setText(QStringLiteral("%1%").arg(v));
        emit uiOpacityChanged(v);
        QSettings().setValue(QStringLiteral("ui/uiOpacity"), v);
    });

    m_accentRow = new QWidget(this);
    auto *accentLayout = new QHBoxLayout(m_accentRow);
    accentLayout->setContentsMargins(0, 0, 0, 0);
    accentLayout->setSpacing(8);

    struct Preset { const char *name; const char *hex; };
    static const Preset kPresets[] = {
        {"靛蓝", "#4C8DF6"},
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
        const QString hex = QString::fromLatin1(preset.hex);
        auto *swatch = new M3::ColorSwatch(QColor(hex), m_accentRow);
        swatch->setObjectName(QStringLiteral("accentSwatch"));
        swatch->setToolTip(QString::fromUtf8(preset.name));
        swatch->setChecked(hex.compare(currentAccent, Qt::CaseInsensitive) == 0);
        group->addButton(swatch);
        accentLayout->addWidget(swatch);
        connect(swatch, &QAbstractButton::clicked, this, [this, hex] {
            emit accentColorChanged(hex);
            QSettings().setValue(QStringLiteral("ui/accentColor"), hex);
        });
    }
    accentLayout->addStretch(1);
    m_accentRow->setMinimumWidth(280);
    g->addWidget(formRow(QStringLiteral(":/icons/colorize.svg"), QStringLiteral("强调色"),
                         QStringLiteral("强调色只做种子，自动展开为完整色调板；只做点缀。"),
                         m_accentRow, this));

    auto *wallpaperRow = new QWidget(this);
    auto *wallpaperLayout = new QHBoxLayout(wallpaperRow);
    wallpaperLayout->setContentsMargins(0, 0, 0, 0);
    wallpaperLayout->setSpacing(8);

    m_wallpaperName = new QLabel(wallpaperRow);
    m_wallpaperName->setObjectName(QStringLiteral("settingsValue"));
    m_wallpaperName->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_wallpaperName->setWordWrap(true);

    auto *pickButton = new M3::PillButton(QString(), wallpaperRow);
    pickButton->setObjectName(QStringLiteral("settingsWallpaperPick"));
    pickButton->setButtonSize(M3::ButtonSize::Medium);
    pickButton->setVariant(M3::ButtonVariant::Text);
    pickButton->setIconOnly(true);
    pickButton->setLeadingIcon(QStringLiteral(":/icons/image.svg"), 20);
    pickButton->setToolTip(QStringLiteral("选择壁纸图片"));
    connect(pickButton, &QPushButton::clicked, this, &SettingsPage::pickWallpaper);
    m_iconButtons.append(pickButton);
    auto *clearButton = new M3::PillButton(QString(), wallpaperRow);
    clearButton->setObjectName(QStringLiteral("settingsWallpaperClear"));
    clearButton->setButtonSize(M3::ButtonSize::Medium);
    clearButton->setVariant(M3::ButtonVariant::Text);
    clearButton->setIconOnly(true);
    clearButton->setLeadingIcon(QStringLiteral(":/icons/trash.svg"), 20);
    clearButton->setToolTip(QStringLiteral("清除壁纸"));
    m_iconButtons.append(clearButton);
    connect(clearButton, &QPushButton::clicked, this, [this] {
        QSettings().remove(QStringLiteral("ui/wallpaperPath"));
        emit wallpaperCleared();
        reload();
    });

    wallpaperLayout->addWidget(m_wallpaperName, 1);
    wallpaperLayout->addWidget(pickButton);
    wallpaperLayout->addWidget(clearButton);
    wallpaperRow->setMinimumWidth(340);
    g->addWidget(formRow(QStringLiteral(":/icons/image.svg"), QStringLiteral("壁纸"),
                         QStringLiteral("支持 PNG / JPG / WebP；清除后回到主题默认渐变。"),
                         wallpaperRow, this));
}

void SettingsPage::buildConnection(QVBoxLayout *root)
{
    auto *g = settingsGroupBlock(root, QStringLiteral("连接与系统代理"), this);

    auto *coreRow = new QWidget(this);
    auto *coreLayout = new QHBoxLayout(coreRow);
    coreLayout->setContentsMargins(0, 0, 0, 0);
    coreLayout->setSpacing(8);

    m_corePath = new QLineEdit(coreRow);
    m_corePath->setPlaceholderText(QStringLiteral("xray 可执行文件路径"));
    m_corePath->setReadOnly(true);

    auto *browseButton = new M3::PillButton(QString(), coreRow);
    browseButton->setObjectName(QStringLiteral("settingsCoreBrowse"));
    browseButton->setButtonSize(M3::ButtonSize::Medium);
    browseButton->setVariant(M3::ButtonVariant::Text);
    browseButton->setIconOnly(true);
    browseButton->setLeadingIcon(QStringLiteral(":/icons/folder-open.svg"), 20);
    browseButton->setToolTip(QStringLiteral("浏览、选择 xray 可执行文件"));
    connect(browseButton, &QPushButton::clicked, this, &SettingsPage::pickCore);
    m_iconButtons.append(browseButton);

    coreLayout->addWidget(m_corePath, 1);
    coreLayout->addWidget(browseButton);
    coreRow->setMinimumWidth(380);
    g->addWidget(formRow(QStringLiteral(":/icons/terminal.svg"), QStringLiteral("Xray 内核路径"),
                         QStringLiteral("用于启动 Xray 核心；自动搜索应用目录与系统路径。"),
                         coreRow, this, &m_coreHint));

    auto *portRow = new QWidget(this);
    auto *portLayout = new QHBoxLayout(portRow);
    portLayout->setContentsMargins(0, 0, 0, 0);
    portLayout->setSpacing(8);

    auto *socksLabel = new QLabel(QStringLiteral("SOCKS"), portRow);
    socksLabel->setObjectName(QStringLiteral("settingsValue"));
    m_socksPort = new M3::NumberField(portRow);
    m_socksPort->setObjectName(QStringLiteral("socksPortField"));
    m_socksPort->setRange(1, 65535);
    m_socksPort->setValue(10808);
    m_socksPort->setMinimumWidth(132);

    auto *httpLabel = new QLabel(QStringLiteral("HTTP"), portRow);
    httpLabel->setObjectName(QStringLiteral("settingsValue"));
    m_httpPort = new M3::NumberField(portRow);
    m_httpPort->setObjectName(QStringLiteral("httpPortField"));
    m_httpPort->setRange(1, 65535);
    m_httpPort->setValue(10809);
    m_httpPort->setMinimumWidth(132);

    portLayout->addWidget(socksLabel);
    portLayout->addWidget(m_socksPort);
    portLayout->addSpacing(16);
    portLayout->addWidget(httpLabel);
    portLayout->addWidget(m_httpPort);
    portLayout->setSizeConstraint(QLayout::SetMinimumSize);
    portRow->setMinimumWidth(320);
    g->addWidget(formRow(QStringLiteral(":/icons/lan.svg"), QStringLiteral("本地端口"),
                         QStringLiteral("改动在下次连接时生效；端口被占用会自动向后顺延。"),
                         portRow, this, &m_portConflictHint));

    auto updatePortConflict = [this] {
        if (!m_portConflictHint || !m_socksPort || !m_httpPort)
            return;
        const bool conflict = m_socksPort->value() == m_httpPort->value();
        m_portConflictHint->setText(conflict
                                        ? QStringLiteral("SOCKS 与 HTTP 端口不能相同。")
                                        : QStringLiteral("改动在下次连接时生效；"
                                                         "端口被占用会自动向后顺延。"));
        m_portConflictHint->setProperty("level", conflict ? "danger" : QVariant());
        m_portConflictHint->style()->unpolish(m_portConflictHint);
        m_portConflictHint->style()->polish(m_portConflictHint);
        m_portConflictHint->update();
    };

    connect(m_socksPort, &M3::NumberField::valueChanged, this,
            [this, updatePortConflict](int v) {
                emit socksPortChanged(v);
                updatePortConflict();
                updateCaptureModeUi();
            });
    connect(m_httpPort, &M3::NumberField::valueChanged, this,
            [this, updatePortConflict](int v) {
                emit httpPortChanged(v);
                updatePortConflict();
                updateCaptureModeUi();
            });

    m_systemProxyMode = new M3::Dropdown(this);
    m_systemProxyMode->setObjectName(QStringLiteral("systemProxyModeDropdown"));
    rebuildCaptureModeItems();
    connect(m_systemProxyMode, &M3::Dropdown::currentIndexChanged, this,
            &SettingsPage::onCaptureModeSelected);
    g->addWidget(formRow(QStringLiteral(":/icons/power.svg"),
                         QStringLiteral("代理接管模式"),
                         QStringLiteral("关闭=仅本地端口；系统代理只改桌面设置；"
                                        "TUN/TPROXY/REDIRECT 需要已安装接管助手。"),
                         m_systemProxyMode, this, &m_captureModeHint));
    // Contract §8.1: the hint row must be addressable as captureModeHint (GUI tests assert it by name).
    if (m_captureModeHint)
        m_captureModeHint->setObjectName(QStringLiteral("captureModeHint"));

    // ---- Transparent proxy port (editable only in TPROXY/REDIRECT) ----
    auto *capturePortRow = new QWidget(this);
    auto *capturePortLayout = new QHBoxLayout(capturePortRow);
    capturePortLayout->setContentsMargins(0, 0, 0, 0);
    capturePortLayout->setSpacing(8);
    m_capturePort = new M3::NumberField(capturePortRow);
    m_capturePort->setObjectName(QStringLiteral("capturePortField"));
    m_capturePort->setRange(0, 65535);
    m_capturePort->setValue(0);
    m_capturePort->setMinimumWidth(132);
    auto *capturePortAutoLabel = new QLabel(QStringLiteral("自动"), capturePortRow);
    capturePortAutoLabel->setObjectName(QStringLiteral("capturePortAutoLabel"));
    capturePortAutoLabel->setProperty("level", "info");
    capturePortAutoLabel->setToolTip(
        QStringLiteral("0 = 自动：从 HTTP 端口 + 1 起向后扫描空闲端口（默认 10810）。"));
    capturePortLayout->addWidget(m_capturePort);
    capturePortLayout->addWidget(capturePortAutoLabel);
    capturePortLayout->setSizeConstraint(QLayout::SetMinimumSize);
    capturePortRow->setMinimumWidth(240);
    connect(m_capturePort, &M3::NumberField::valueChanged, this,
            &SettingsPage::onCapturePortEdited);
    connect(m_capturePort, &M3::NumberField::valueChanged, this,
            [this, capturePortAutoLabel](int) {
                capturePortAutoLabel->setVisible(m_capturePort->value() == 0);
            });
    g->addWidget(formRow(QStringLiteral(":/icons/lan.svg"),
                         QStringLiteral("透明代理端口"),
                         QStringLiteral("TPROXY / REDIRECT 的 dokodemo-door 入站端口；"
                                        "0 = 自动（默认 10810）。与 SOCKS/HTTP/API 端口冲突时拒绝保存。"),
                         capturePortRow, this));

    // ---- REDIRECT strict UDP rejection (visible only in mode 4) ----
    m_redirectRejectAllUdp = makeSwitch(QStringLiteral("redirectRejectAllUdpSwitch"), this);
    connect(m_redirectRejectAllUdp, &QAbstractButton::toggled, this, [this](bool checked) {
        Settings &s = Settings::instance();
        s.setRedirectRejectAllUdp(checked);
        s.save();
        emit redirectRejectAllUdpChanged(checked);
        updateCaptureModeUi();
    });
    m_redirectRejectAllUdpRow =
        formRow(QStringLiteral(":/icons/lan.svg"),
                QStringLiteral("REDIRECT 拒绝全部 IPv4 UDP"),
                QStringLiteral("默认关闭。开启后拒绝所有 IPv4 UDP（含 NTP、游戏、WebRTC），"
                               "只保留 TCP 透明代理。"),
                m_redirectRejectAllUdp, this);
    g->addWidget(m_redirectRejectAllUdpRow);

    m_systemProxyBypass = new QLineEdit(this);
    m_systemProxyBypass->setObjectName(QStringLiteral("systemProxyBypassEdit"));
    m_systemProxyBypass->setPlaceholderText(
        QStringLiteral("localhost,127.0.0.0/8,10.0.0.0/8,172.16.0.0/12,192.168.0.0/16,::1"));
    connect(m_systemProxyBypass, &QLineEdit::editingFinished, this, [this] {
        emit systemProxyBypassChanged(m_systemProxyBypass->text());
    });
    g->addWidget(formRow(QStringLiteral(":/icons/lan.svg"),
                         QStringLiteral("系统代理绕过地址"),
                         QStringLiteral("逗号分隔；支持 CIDR 与 ::1，匹配的地址直连。"),
                         m_systemProxyBypass, this));

    m_systemProxyNow = makeSwitch(QStringLiteral("systemProxyNowSwitch"), this);
    connect(m_systemProxyNow, &QAbstractButton::toggled, this, [this](bool checked) {
        emit systemProxyToggled(checked);
    });
    g->addWidget(formRow(QStringLiteral(":/icons/globe.svg"),
                         QStringLiteral("立即启用系统代理"),
                         QStringLiteral("接管 HTTP / HTTPS / SOCKS5；关闭时恢复接管前的设置，"
                                        "退出应用会安全清理。"),
                         m_systemProxyNow, this));

    m_routingMode = new M3::Dropdown(this);
    m_routingMode->setObjectName(QStringLiteral("routingModeDropdown"));
    m_routingMode->addItem(QStringLiteral("规则分流（绕过局域网与大陆）"));
    m_routingMode->addItem(QStringLiteral("全局代理"));
    m_routingMode->addItem(QStringLiteral("全局直连"));
    m_routingMode->addItem(QStringLiteral("纯自定义规则模式"));
    connect(m_routingMode, &M3::Dropdown::currentIndexChanged, this, [this](int index) {
        emit routingModeChanged(index);
    });
    g->addWidget(formRow(QStringLiteral(":/icons/globe.svg"), QStringLiteral("路由模式"),
                         QStringLiteral("规则分流绕过私网与大陆站点；纯自定义只执行你写的规则。"
                                        "完整编辑在「规则」页。"),
                         m_routingMode, this));

    m_allowLan = makeSwitch(QStringLiteral("allowLanSwitch"), this);
    connect(m_allowLan, &QAbstractButton::toggled, this, [this](bool checked) {
        emit allowLanChanged(checked);
    });
    g->addWidget(formRow(QStringLiteral(":/icons/lan.svg"), QStringLiteral("允许局域网连接 (LAN)"),
                         QStringLiteral("开启后绑定 0.0.0.0，同一局域网的设备也能使用本机代理；"
                                        "关闭时只绑定 127.0.0.1。"),
                         m_allowLan, this));

    // ---- Mux ----
    m_mux = makeSwitch(QStringLiteral("muxSwitch"), this);
    connect(m_mux, &QAbstractButton::toggled, this, [this](bool checked) {
        emit muxChanged(checked);
    });
    g->addWidget(formRow(QStringLiteral(":/icons/layers.svg"), QStringLiteral("Mux 多路复用"),
                         QStringLiteral("多条连接复用一条底层连接；VLESS xhttp / Vision "
                                        "流控节点通常建议保持关闭以发挥最佳性能。"),
                         m_mux, this));

    m_allowInsecure = makeSwitch(QStringLiteral("allowInsecureSwitch"), this);
    connect(m_allowInsecure, &QAbstractButton::toggled, this, [this](bool checked) {
        if (m_allowInsecureHint) {
            m_allowInsecureHint->setText(
                checked ? QStringLiteral("⚠ 当前 Xray 26.x 已移除 allowInsecure：开启不会写入配置，"
                                         "连接时会给出警告。请改用有效证书。")
                        : QString());
            m_allowInsecureHint->setVisible(checked);
        }
        emit allowInsecureChanged(checked);
    });
    g->addWidget(formRow(QStringLiteral(":/icons/signal.svg"), QStringLiteral("允许不安全 TLS"),
                         QStringLiteral("跳过证书校验；仅用于自签名测试环境。"),
                         m_allowInsecure, this, &m_allowInsecureHint, "danger"));
    m_allowInsecureHint->setVisible(false);
}

void SettingsPage::buildSystem(QVBoxLayout *root)
{
    auto *g = settingsGroupBlock(root, QStringLiteral("测速与连接诊断"), this);

    auto *urlRow = new QWidget(this);
    auto *urlLayout = new QHBoxLayout(urlRow);
    urlLayout->setContentsMargins(0, 0, 0, 0);
    urlLayout->setSpacing(6);
    m_realDelayUrl = new QLineEdit(urlRow);
    m_realDelayUrl->setObjectName(QStringLiteral("realDelayUrlEdit"));
    m_realDelayUrl->setPlaceholderText(QStringLiteral("https://www.gstatic.com/generate_204"));
    m_realDelayUrl->setMinimumWidth(220);
    connect(m_realDelayUrl, &QLineEdit::editingFinished, this, [this] {
        emit realDelayUrlChanged(m_realDelayUrl->text().trimmed());
    });
    auto *gstatic = new M3::PillButton(QStringLiteral("gstatic"), urlRow);
    gstatic->setObjectName(QStringLiteral("realDelayPresetGstatic"));
    gstatic->setButtonSize(M3::ButtonSize::Small);
    gstatic->setVariant(M3::ButtonVariant::Text);
    connect(gstatic, &QPushButton::clicked, this, [this] {
        m_realDelayUrl->setText(QStringLiteral("https://www.gstatic.com/generate_204"));
        emit realDelayUrlChanged(m_realDelayUrl->text());
    });
    auto *cloudflare = new M3::PillButton(QStringLiteral("cloudflare"), urlRow);
    cloudflare->setObjectName(QStringLiteral("realDelayPresetCloudflare"));
    cloudflare->setButtonSize(M3::ButtonSize::Small);
    cloudflare->setVariant(M3::ButtonVariant::Text);
    connect(cloudflare, &QPushButton::clicked, this, [this] {
        m_realDelayUrl->setText(QStringLiteral("https://cp.cloudflare.com/generate_204"));
        emit realDelayUrlChanged(m_realDelayUrl->text());
    });
    urlLayout->addWidget(m_realDelayUrl, 1);
    urlLayout->addWidget(gstatic);
    urlLayout->addWidget(cloudflare);
    g->addWidget(formRow(QStringLiteral(":/icons/signal.svg"),
                         QStringLiteral("真测速目标 URL"),
                         QStringLiteral("建议使用 generate_204 类接口；支持并发与取消。"),
                         urlRow, this));

    auto *probeRow = new QWidget(this);
    auto *probeLayout = new QHBoxLayout(probeRow);
    probeLayout->setContentsMargins(0, 0, 0, 0);
    probeLayout->setSpacing(8);
    probeLayout->addWidget(new QLabel(QStringLiteral("并发"), probeRow));
    m_realDelayConcurrency = new M3::NumberField(probeRow);
    m_realDelayConcurrency->setObjectName(QStringLiteral("realDelayConcurrencyField"));
    m_realDelayConcurrency->setRange(1, 32);
    m_realDelayConcurrency->setValue(8);
    m_realDelayConcurrency->setMinimumWidth(132);
    connect(m_realDelayConcurrency, &M3::NumberField::valueChanged, this,
            [this](int value) { emit realDelayConcurrencyChanged(value); });
    probeLayout->addWidget(m_realDelayConcurrency);
    probeLayout->addSpacing(12);
    probeLayout->addWidget(new QLabel(QStringLiteral("超时(ms)"), probeRow));
    m_realDelayTimeout = new M3::NumberField(probeRow);
    m_realDelayTimeout->setObjectName(QStringLiteral("realDelayTimeoutField"));
    m_realDelayTimeout->setRange(1000, 60000);
    m_realDelayTimeout->setValue(8000);
    m_realDelayTimeout->setStep(500);
    m_realDelayTimeout->setMinimumWidth(132);
    connect(m_realDelayTimeout, &M3::NumberField::valueChanged, this,
            [this](int ms) { emit realDelayTimeoutChanged(ms); });
    probeLayout->addWidget(m_realDelayTimeout);
    g->addWidget(formRow(QStringLiteral(":/icons/terminal.svg"),
                         QStringLiteral("测速并发数与超时"),
                         QStringLiteral("并发过高会打满文件描述符；超时用于判定「节点已失效」。"),
                         probeRow, this));

    m_exitIpLookup = makeSwitch(QStringLiteral("exitIpLookupSwitch"), this, true);
    connect(m_exitIpLookup, &QAbstractButton::toggled, this, [this](bool checked) {
        emit exitIpLookupChanged(checked);
    });
    g->addWidget(formRow(QStringLiteral(":/icons/globe.svg"),
                         QStringLiteral("出口 IP 查询"),
                         QStringLiteral("连接后查询出口 IP 与归属地，用于地图标点；"
                                        "关闭可减少第三方请求。"),
                         m_exitIpLookup, this));

    m_dnsEnabled = makeSwitch(QStringLiteral("dnsEnabledSwitch"), this);
    connect(m_dnsEnabled, &QAbstractButton::toggled, this, [this](bool checked) {
        if (m_dnsRemote)
            m_dnsRemote->setEnabled(checked);
        if (m_dnsDirect)
            m_dnsDirect->setEnabled(checked);
        emit dnsEnabledChanged(checked);
        updateCaptureModeUi();
    });
    g->addWidget(formRow(QStringLiteral(":/icons/database.svg"), QStringLiteral("安全 DNS"),
                         QStringLiteral("由内核接管 DNS，代理流量走远程 DoH，避免 DNS 泄漏。"),
                         m_dnsEnabled, this));

    m_dnsRemote = new QLineEdit(this);
    m_dnsRemote->setObjectName(QStringLiteral("dnsRemoteEdit"));
    m_dnsRemote->setPlaceholderText(QStringLiteral("https://1.1.1.1/dns-query"));
    connect(m_dnsRemote, &QLineEdit::editingFinished, this, [this] {
        emit dnsRemoteChanged(m_dnsRemote->text().trimmed());
    });
    g->addWidget(formRow(QStringLiteral(":/icons/globe.svg"), QStringLiteral("远程 DNS"),
                         QStringLiteral("用于代理流量（DoH / 经代理解析）。"),
                         m_dnsRemote, this));

    m_dnsDirect = new QLineEdit(this);
    m_dnsDirect->setObjectName(QStringLiteral("dnsDirectEdit"));
    m_dnsDirect->setPlaceholderText(QStringLiteral("223.5.5.5"));
    connect(m_dnsDirect, &QLineEdit::editingFinished, this, [this] {
        emit dnsDirectChanged(m_dnsDirect->text().trimmed());
    });
    g->addWidget(formRow(QStringLiteral(":/icons/lan.svg"), QStringLiteral("直连 DNS"),
                         QStringLiteral("只用于国内直连域名解析。"),
                         m_dnsDirect, this));
}

void SettingsPage::buildData(QVBoxLayout *root)
{
    auto *g = settingsGroupBlock(root, QStringLiteral("系统与启动"), this);

    m_autostart = makeSwitch(QStringLiteral("autostartSwitch"), this);
    connect(m_autostart, &QAbstractButton::toggled, this, [this](bool checked) {
        emit autostartChanged(checked);
    });
    g->addWidget(formRow(QStringLiteral(":/icons/refresh.svg"), QStringLiteral("开机自启动"),
                         QStringLiteral("写入 ~/.config/autostart/xraya.desktop，"
                                        "不依赖 systemd / root 权限。"),
                         m_autostart, this));

    m_autoConnectLast = makeSwitch(QStringLiteral("autoConnectLastSwitch"), this);
    connect(m_autoConnectLast, &QAbstractButton::toggled, this, [this](bool checked) {
        emit autoConnectLastChanged(checked);
    });
    g->addWidget(formRow(QStringLiteral(":/icons/power.svg"),
                         QStringLiteral("启动时自动连接上次节点"),
                         QStringLiteral("启动后自动连接上次使用的节点（若仍存在）。"),
                         m_autoConnectLast, this));

    m_closeToTray = makeSwitch(QStringLiteral("closeToTraySwitch"), this);
    connect(m_closeToTray, &QAbstractButton::toggled, this, [this](bool checked) {
        emit closeToTrayChanged(checked);
    });
    g->addWidget(formRow(QStringLiteral(":/icons/close.svg"),
                         QStringLiteral("关闭窗口时最小化到系统托盘"),
                         QStringLiteral("点关闭按钮只隐藏窗口；从托盘右键菜单「退出 Xraya」"
                                        "才会彻底结束内核。"),
                         m_closeToTray, this));

    m_startMinimized = makeSwitch(QStringLiteral("startMinimizedSwitch"), this);
    connect(m_startMinimized, &QAbstractButton::toggled, this, [this](bool checked) {
        emit startMinimizedChanged(checked);
    });
    g->addWidget(formRow(QStringLiteral(":/icons/download.svg"),
                         QStringLiteral("启动时最小化到托盘"),
                         QStringLiteral("登录桌面后直接驻留托盘；本地代理仍会按上次节点连接。"),
                         m_startMinimized, this));
}

void SettingsPage::buildAbout(QVBoxLayout *root)
{
    auto *g = settingsGroupBlock(root, QStringLiteral("数据管理与关于"), this);

    auto *backupRow = new QWidget(this);
    auto *backupLayout = new QHBoxLayout(backupRow);
    backupLayout->setContentsMargins(0, 0, 0, 0);
    backupLayout->setSpacing(8);
    auto *exportButton = new M3::PillButton(QStringLiteral("导出备份 JSON"), backupRow);
    exportButton->setObjectName(QStringLiteral("settingsBackupExport"));
    exportButton->setButtonSize(M3::ButtonSize::Medium);
    exportButton->setVariant(M3::ButtonVariant::Tonal);
    connect(exportButton, &QPushButton::clicked, this, &SettingsPage::backupExportRequested);
    auto *importButton = new M3::PillButton(QStringLiteral("从备份恢复"), backupRow);
    importButton->setObjectName(QStringLiteral("settingsBackupImport"));
    importButton->setButtonSize(M3::ButtonSize::Medium);
    importButton->setVariant(M3::ButtonVariant::Outlined);
    connect(importButton, &QPushButton::clicked, this, &SettingsPage::backupImportRequested);
    backupLayout->addWidget(exportButton);
    backupLayout->addWidget(importButton);
    backupLayout->addStretch(1);
    g->addWidget(formRow(QStringLiteral(":/icons/database.svg"),
                         QStringLiteral("配置导入与导出"),
                         QStringLiteral("备份包含所有节点、订阅、分流规则与设置，可用于迁移设备。"),
                         backupRow, this));

    auto *pathRow = new QWidget(this);
    auto *pathLayout = new QHBoxLayout(pathRow);
    pathLayout->setContentsMargins(0, 0, 0, 0);
    pathLayout->setSpacing(8);
    m_projectPath = new QLabel(pathRow);
    m_projectPath->setObjectName(QStringLiteral("settingsValue"));
    m_projectPath->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_projectPath->setWordWrap(true);
    m_projectPath->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

    auto *openDirButton = new M3::PillButton(QString(), pathRow);
    openDirButton->setObjectName(QStringLiteral("settingsOpenDir"));
    openDirButton->setButtonSize(M3::ButtonSize::Medium);
    openDirButton->setVariant(M3::ButtonVariant::Text);
    openDirButton->setIconOnly(true);
    openDirButton->setLeadingIcon(QStringLiteral(":/icons/folder.svg"), 20);
    openDirButton->setToolTip(QStringLiteral("在文件管理器中打开数据目录"));
    m_iconButtons.append(openDirButton);
    connect(openDirButton, &QPushButton::clicked, this, [this] {
        const QString dir = Paths::dataDir();
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(dir)))
            m_projectPath->setToolTip(QStringLiteral("无法打开目录，路径：%1").arg(dir));
    });

    pathLayout->addWidget(m_projectPath, 1);
    pathLayout->addWidget(openDirButton);
    pathRow->setMinimumWidth(360);
    g->addWidget(formRow(QStringLiteral(":/icons/folder.svg"), QStringLiteral("数据目录"),
                         QStringLiteral("配置、日志与节点数据都保存在这里，可选中复制。"),
                         pathRow, this));

    m_subscriptionFetchMode = new M3::Dropdown(this);
    m_subscriptionFetchMode->setObjectName(QStringLiteral("subscriptionFetchDropdown"));
    m_subscriptionFetchMode->addItem(QStringLiteral("直连拉取"));
    m_subscriptionFetchMode->addItem(QStringLiteral("通过当前代理"));
    m_subscriptionFetchMode->addItem(QStringLiteral("直连优先，失败后走代理"));
    connect(m_subscriptionFetchMode, &M3::Dropdown::currentIndexChanged, this, [this](int index) {
        emit subscriptionFetchModeChanged(index);
    });
    g->addWidget(formRow(QStringLiteral(":/icons/download.svg"), QStringLiteral("订阅拉取"),
                         QStringLiteral("直连更省节点流量；走代理适合订阅源被墙的情况。"),
                         m_subscriptionFetchMode, this));

    m_geoMode = new M3::Dropdown(this);
    m_geoMode->addItem(QStringLiteral("离线 GeoIP 库"));
    m_geoMode->addItem(QStringLiteral("在线 API（第三方，需要联网）"));
    m_geoMode->setCurrentIndex(0);
    g->addWidget(formRow(QStringLiteral(":/icons/globe.svg"), QStringLiteral("定位方式"),
                         QStringLiteral("离线库不联网；在线 API 会把节点地址发给第三方。"),
                         m_geoMode, this));
    connect(m_geoMode, &M3::Dropdown::currentIndexChanged, this, [this](int idx) {
        emit geoModeChanged(idx);
    });

    auto *geoRow = new QWidget(this);
    auto *geoLayout = new QHBoxLayout(geoRow);
    geoLayout->setContentsMargins(0, 0, 0, 0);
    geoLayout->setSpacing(8);
    auto *updateButton = new M3::PillButton(QStringLiteral("更新 GeoIP 数据"), geoRow);
    updateButton->setObjectName(QStringLiteral("settingsGeoUpdate"));
    updateButton->setButtonSize(M3::ButtonSize::Medium);
    updateButton->setVariant(M3::ButtonVariant::Outlined);
    connect(updateButton, &QPushButton::clicked, this, &SettingsPage::geoUpdateRequested);
    geoLayout->addWidget(updateButton);
    geoLayout->addStretch(1);
    g->addWidget(formRow(QStringLiteral(":/icons/database.svg"), QStringLiteral("GeoIP 库"),
                         QStringLiteral("下载离线 geoip.dat / geosite.dat，用于离线定位与分流。"),
                         geoRow, this));

    auto *rulesRow = new QWidget(this);
    auto *rulesLayout = new QHBoxLayout(rulesRow);
    rulesLayout->setContentsMargins(0, 0, 0, 0);
    rulesLayout->setSpacing(8);
    auto *rulesButton = new M3::PillButton(QStringLiteral("管理路由规则…"), rulesRow);
    rulesButton->setObjectName(QStringLiteral("routingRulesButton"));
    rulesButton->setButtonSize(M3::ButtonSize::Medium);
    rulesButton->setVariant(M3::ButtonVariant::Outlined);
    connect(rulesButton, &QPushButton::clicked, this, [this] {
        RoutingRulesDialog dialog(&RoutingRuleStore::shared(), this);
        dialog.exec();
    });
    rulesLayout->addWidget(rulesButton);
    rulesLayout->addStretch(1);
    g->addWidget(formRow(QStringLiteral(":/icons/layers.svg"), QStringLiteral("分流规则"),
                         QStringLiteral("规则页提供完整编辑器；这里是快速入口。"),
                         rulesRow, this));

    auto *configRow = new QWidget(this);
    auto *configLayout = new QHBoxLayout(configRow);
    configLayout->setContentsMargins(0, 0, 0, 0);
    configLayout->setSpacing(8);
    auto *previewButton = new M3::PillButton(QStringLiteral("查看运行配置"), configRow);
    previewButton->setObjectName(QStringLiteral("settingsConfigPreview"));
    previewButton->setButtonSize(M3::ButtonSize::Medium);
    previewButton->setVariant(M3::ButtonVariant::Outlined);
    connect(previewButton, &QPushButton::clicked, this, &SettingsPage::configPreviewRequested);
    configLayout->addWidget(previewButton);
    configLayout->addStretch(1);
    g->addWidget(formRow(QStringLiteral(":/icons/terminal.svg"), QStringLiteral("运行配置"),
                         QStringLiteral("查看即将写入内核的 JSON（凭据自动脱敏）。"),
                         configRow, this));

    auto *coreUpdateRow = new QWidget(this);
    auto *coreUpdateLayout = new QHBoxLayout(coreUpdateRow);
    coreUpdateLayout->setContentsMargins(0, 0, 0, 0);
    coreUpdateLayout->setSpacing(8);
    auto *coreUpdateButton = new M3::PillButton(QStringLiteral("检查内核更新"), coreUpdateRow);
    coreUpdateButton->setObjectName(QStringLiteral("settingsCoreUpdate"));
    coreUpdateButton->setButtonSize(M3::ButtonSize::Medium);
    coreUpdateButton->setVariant(M3::ButtonVariant::Outlined);
    connect(coreUpdateButton, &QPushButton::clicked, this, &SettingsPage::coreUpdateRequested);
    coreUpdateLayout->addWidget(coreUpdateButton);
    coreUpdateLayout->addStretch(1);
    g->addWidget(formRow(QStringLiteral(":/icons/download.svg"), QStringLiteral("内核更新"),
                         QStringLiteral("从 GitHub Releases 下载对应架构压缩包并校验替换。"),
                         coreUpdateRow, this));

    auto *versionRow = new QWidget(this);
    auto *versionLayout = new QHBoxLayout(versionRow);
    versionLayout->setContentsMargins(0, 0, 0, 0);
    versionLayout->setSpacing(8);
    m_appVersion = new QLabel(versionRow);
    m_appVersion->setObjectName(QStringLiteral("settingsValue"));
    m_appVersion->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_appVersion->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    versionLayout->addWidget(m_appVersion, 1);
    versionRow->setMinimumWidth(160);
    g->addWidget(formRow(QStringLiteral(":/icons/info.svg"), QStringLiteral("应用版本"),
                         QStringLiteral("Xraya 客户端构建版本。"),
                         versionRow, this));

    auto *coreVersionRow = new QWidget(this);
    auto *coreVersionLayout = new QHBoxLayout(coreVersionRow);
    coreVersionLayout->setContentsMargins(0, 0, 0, 0);
    coreVersionLayout->setSpacing(8);
    m_coreVersion = new QLabel(coreVersionRow);
    m_coreVersion->setObjectName(QStringLiteral("settingsValue"));
    m_coreVersion->setWordWrap(true);
    m_coreVersion->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_coreVersion->setTextInteractionFlags(Qt::TextSelectableByMouse);
    coreVersionLayout->addWidget(m_coreVersion, 1);
    coreVersionRow->setMinimumWidth(300);
    g->addWidget(formRow(QStringLiteral(":/icons/terminal.svg"), QStringLiteral("内核版本"),
                         QStringLiteral("由当前内核执行 `xray version` 得到（只读）。"),
                         coreVersionRow, this));

    auto *qtRow = new QWidget(this);
    auto *qtLayout = new QHBoxLayout(qtRow);
    qtLayout->setContentsMargins(0, 0, 0, 0);
    qtLayout->setSpacing(8);
    m_qtVersion = new QLabel(qtRow);
    m_qtVersion->setObjectName(QStringLiteral("settingsValue"));
    m_qtVersion->setWordWrap(true);
    m_qtVersion->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_qtVersion->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_qtVersion->setText(QStringLiteral("Qt %1 · C++23 · %2")
                             .arg(QString::fromLatin1(qVersion()),
                                  QSysInfo::currentCpuArchitecture()));
    qtLayout->addWidget(m_qtVersion, 1);
    g->addWidget(formRow(QStringLiteral(":/icons/terminal.svg"),
                         QStringLiteral("运行时与架构"),
                         QString(),
                         qtRow, this));
}

void SettingsPage::probeCoreVersion(const QString &corePath)
{
    if (!m_coreVersion)
        return;

    const quint64 generation = ++m_versionProbeGeneration;

    if (!m_versionProbe) {
        m_versionProbe = new QProcess(this);
        m_versionProbe->setProcessChannelMode(QProcess::MergedChannels);
    }
    QObject::disconnect(m_versionProbe, nullptr, this, nullptr);
    if (m_versionProbe->state() != QProcess::NotRunning) {
        m_versionProbe->kill();
        m_versionProbe->waitForFinished(500);
    }

    if (corePath.isEmpty() || !QFileInfo::exists(corePath)) {
        m_coreVersion->setText(QStringLiteral("未检测到内核"));
        m_coreVersion->setToolTip(QString());
        if (m_coreHint)
            m_coreHint->setText(QStringLiteral("当前内核：未检测到可执行文件"));
        return;
    }

    m_coreVersion->setText(QStringLiteral("正在检测…"));
    m_coreVersion->setToolTip(QString());
    if (m_coreHint)
        m_coreHint->setText(QStringLiteral("当前内核：正在检测版本…"));

    connect(m_versionProbe, &QProcess::errorOccurred, this,
            [this, generation](QProcess::ProcessError processError) {
                if (generation != m_versionProbeGeneration)
                    return;
                if (processError != QProcess::FailedToStart)
                    return;
                m_coreVersion->setText(QStringLiteral("无法执行：%1").arg(m_versionProbe->errorString()));
            });
    connect(m_versionProbe, &QProcess::finished, this,
            [this, generation](int exitCode, QProcess::ExitStatus status) {
                if (generation != m_versionProbeGeneration)
                    return;
                const QString out = QString::fromUtf8(m_versionProbe->readAll()).trimmed();
                if (status != QProcess::NormalExit || exitCode != 0 || out.isEmpty()) {
                    m_coreVersion->setText(
                        QStringLiteral("检测失败（退出码 %1）").arg(exitCode));
                    return;
                }
                const QString firstLine = out.section(QLatin1Char('\n'), 0, 0).trimmed();
                m_coreVersion->setText(firstLine);
                m_coreVersion->setToolTip(out);
                if (m_coreHint)
                    m_coreHint->setText(QStringLiteral("当前内核：%1").arg(firstLine));
                Settings &s = Settings::instance();
                s.setCoreVersion(firstLine);
                s.save();
            });

    m_versionProbe->start(corePath, {QStringLiteral("version")});
    QTimer::singleShot(5000, this, [this, generation] {
        if (generation != m_versionProbeGeneration || !m_versionProbe)
            return;
        if (m_versionProbe->state() != QProcess::NotRunning) {
            ++m_versionProbeGeneration;
            QObject::disconnect(m_versionProbe, nullptr, this, nullptr);
            m_versionProbe->kill();
            m_versionProbe->waitForFinished(300);
            m_coreVersion->setText(QStringLiteral("检测超时（5s 无响应）"));
        }
    });
}

void SettingsPage::reloadAbout()
{
    if (m_appVersion)
        m_appVersion->setText(QStringLiteral(XRAYA_VERSION));

    if (m_projectPath) {
        const QString dir = Paths::dataDir();
        m_projectPath->setText(dir);
        m_projectPath->setToolTip(dir);
    }

    if (!m_coreVersion)
        return;
    const CoreLocator::Result located = CoreLocator::locate(
        Settings::instance().corePath(),
        QSettings().value(QStringLiteral("core/path")).toString());
    const QString usableCorePath = located.path;
    const QString stored = Settings::instance().coreVersion();
    if (!usableCorePath.isEmpty() && !stored.isEmpty()) {
        m_coreVersion->setText(stored);
        if (m_coreHint)
            m_coreHint->setText(QStringLiteral("当前内核：%1").arg(stored));
        return;
    }
    probeCoreVersion(usableCorePath);
}

void SettingsPage::setSystemProxyActive(bool active)
{
    if (!m_systemProxyNow || m_systemProxyNow->isChecked() == active)
        return;
    const QSignalBlocker blocker(m_systemProxyNow);
    m_systemProxyNow->setChecked(active);
}

// ---- Five capture modes (docs/capture-modes.md §8.1) ----

namespace {

// User-visible names must match the settings page, tray and §1.1 verbatim.
QString captureModeDisplayName(int mode)
{
    switch (mode) {
    case Settings::kCaptureModeLocalOnly:
        return QStringLiteral("关闭（仅本地端口）");
    case Settings::kCaptureModeSystemProxy:
        return QStringLiteral("系统代理（HTTP/SOCKS 指向本机）");
    case Settings::kCaptureModeTun:
        return QStringLiteral("TUN 虚拟网卡（全局接管）");
    case Settings::kCaptureModeTproxy:
        return QStringLiteral("TPROXY 透明代理（TCP+UDP）");
    case Settings::kCaptureModeRedirect:
        return QStringLiteral("REDIRECT 透明代理（仅 TCP）");
    default:
        return QStringLiteral("关闭（仅本地端口）");
    }
}

} // namespace

void SettingsPage::rebuildCaptureModeItems()
{
    if (!m_systemProxyMode)
        return;

    const CaptureMode::Capabilities caps = CaptureMode::probe();
    const int previous = m_systemProxyMode->currentIndex();
    {
        const QSignalBlocker blocker(m_systemProxyMode);
        m_systemProxyMode->clearItems();
        for (int mode = 0; mode < Settings::kCaptureModeCount; ++mode) {
            QString text = captureModeDisplayName(mode);
            // M3::Dropdown has no per-item disable API (Item only has text/data),
            // so the reason is appended to the text and selection reverts in onCaptureModeSelected.
            if (!CaptureMode::isSupported(static_cast<CaptureMode::Mode>(mode))) {
                const QString reason =
                    CaptureMode::unsupportedReason(static_cast<CaptureMode::Mode>(mode));
                text += QStringLiteral("（不可用：%1）")
                            .arg(reason.isEmpty() ? QStringLiteral("当前环境不支持") : reason);
            }
            m_systemProxyMode->addItem(text, mode);
        }
        m_systemProxyMode->setCurrentIndex(
            qBound(0, previous, Settings::kCaptureModeCount - 1));
    }
    Q_UNUSED(caps)
}

void SettingsPage::onCaptureModeSelected(int index)
{
    if (!m_systemProxyMode)
        return;
    const int mode = qBound(0, index, Settings::kCaptureModeCount - 1);
    Settings &s = Settings::instance();

    if (!CaptureMode::isSupported(static_cast<CaptureMode::Mode>(mode))) {
        // Unavailable item: revert immediately to the current valid value and explain why in the hint row.
        const int fallback = qBound(0, s.captureMode(), Settings::kCaptureModeCount - 1);
        {
            const QSignalBlocker blocker(m_systemProxyMode);
            m_systemProxyMode->setCurrentIndex(fallback);
        }
        const QString reason =
            CaptureMode::unsupportedReason(static_cast<CaptureMode::Mode>(mode));
        // Store as a one-shot notice so the immediately following updateCaptureModeUi() does not overwrite it.
        m_captureModeNotice =
            QStringLiteral("「%1」当前不可用：%2")
                .arg(captureModeDisplayName(mode),
                     reason.isEmpty() ? QStringLiteral("当前环境不支持") : reason);
        m_captureModeNoticeLevel = QStringLiteral("danger");
        updateCaptureModeUi();
        return;
    }

    m_captureModeNotice.clear();
    m_captureModeNoticeLevel.clear();
    s.setCaptureMode(mode);
    s.save();
    updateCaptureModeUi();
    emit captureModeChanged(mode);
    emit systemProxyModeChanged(mode);
    emit systemProxyAutoChanged(s.systemProxyAuto());
}

void SettingsPage::onCapturePortEdited(int port)
{
    Settings &s = Settings::instance();
    if (!s.setCapturePort(port)) {
        // Rejected save: keep the previous valid value and restore the control so UI and settings stay consistent.
        const QString conflict = s.capturePortConflict(port);
        m_captureModeNotice =
            conflict.isEmpty()
                ? QStringLiteral("透明代理端口 %1 非法，已保留上一次合法值").arg(port)
                : conflict + QStringLiteral("，已保留上一次合法值");
        m_captureModeNoticeLevel = QStringLiteral("danger");
        const bool transparent = s.captureMode() == Settings::kCaptureModeTproxy
            || s.captureMode() == Settings::kCaptureModeRedirect;
        const int displayedPort = transparent ? s.capturePort() : 0;
        if (m_capturePort) {
            const QSignalBlocker blocker(m_capturePort);
            m_capturePort->setValue(displayedPort);
        }
        if (auto *autoLabel = findChild<QLabel *>(QStringLiteral("capturePortAutoLabel"))) {
            autoLabel->setVisible(displayedPort == 0);
        }
        updateCaptureModeUi();
        return;
    }
    m_captureModeNotice.clear();
    m_captureModeNoticeLevel.clear();
    s.save();
    updateCaptureModeUi();
    emit capturePortChanged(port);
}

void SettingsPage::updateCaptureModeUi()
{
    Settings &s = Settings::instance();
    const int mode = qBound(0, s.captureMode(), Settings::kCaptureModeCount - 1);
    const bool transparent =
        mode == Settings::kCaptureModeTproxy || mode == Settings::kCaptureModeRedirect;

    if (m_systemProxyMode) {
        const QSignalBlocker blocker(m_systemProxyMode);
        m_systemProxyMode->setCurrentIndex(mode);
    }

    const int displayedPort = transparent ? s.capturePort() : 0;
    if (m_capturePort) {
        const QSignalBlocker blocker(m_capturePort);
        m_capturePort->setValue(displayedPort);
        m_capturePort->setEnabled(transparent);
        m_capturePort->setToolTip(
            transparent ? QStringLiteral("0 = 自动（从 HTTP 端口 + 1 起扫描，默认 10810）")
                        : QStringLiteral("只有 TPROXY / REDIRECT 使用透明代理端口"));
    }
    if (auto *autoLabel = findChild<QLabel *>(QStringLiteral("capturePortAutoLabel"))) {
        autoLabel->setVisible(displayedPort == 0);
    }

    if (m_systemProxyNow) {
        const bool proxySwitchAllowed =
            mode == Settings::kCaptureModeLocalOnly || mode == Settings::kCaptureModeSystemProxy;
        m_systemProxyNow->setEnabled(proxySwitchAllowed);
        m_systemProxyNow->setToolTip(
            proxySwitchAllowed
                ? QString()
                : QStringLiteral("透明代理模式下由连接流程驱动，无法单独启用系统代理"));
    }

    if (m_redirectRejectAllUdp) {
        const QSignalBlocker blocker(m_redirectRejectAllUdp);
        m_redirectRejectAllUdp->setChecked(s.redirectRejectAllUdp());
        m_redirectRejectAllUdp->setEnabled(mode == Settings::kCaptureModeRedirect);
    }
    if (m_redirectRejectAllUdpRow)
        m_redirectRejectAllUdpRow->setVisible(mode == Settings::kCaptureModeRedirect);

    if (!m_captureModeHint)
        return;

    // Hint precedence: one-shot notice (unavailable item/port conflict) > persisted mode unavailable
    // > port conflict > REDIRECT tradeoff > default description.
    QString hint;
    QString level;
    if (!m_captureModeNotice.isEmpty()) {
        hint = m_captureModeNotice;
        level = m_captureModeNoticeLevel;
    }
    if (hint.isEmpty() && !CaptureMode::isSupported(static_cast<CaptureMode::Mode>(mode))) {
        // Example: TUN was selected last session but /dev/net/tun is missing on this boot. Tell the user explicitly;
        // otherwise they will think capture is active (same principle as AC-UI-10 "never lie").
        const QString reason =
            CaptureMode::unsupportedReason(static_cast<CaptureMode::Mode>(mode));
        hint = QStringLiteral("已保存的模式「%1」当前不可用：%2；连接时会回退到仅本地端口。")
                   .arg(captureModeDisplayName(mode),
                        reason.isEmpty() ? QStringLiteral("当前环境不支持") : reason);
        level = QStringLiteral("danger");
    }
    if (hint.isEmpty() && transparent) {
        const QString conflict = s.capturePortConflict(s.capturePort());
        if (!conflict.isEmpty()) {
            hint = conflict + QStringLiteral("，已拒绝保存");
            level = QStringLiteral("danger");
        }
    }
    if (mode == Settings::kCaptureModeRedirect) {
        const QString redirectNote =
            QStringLiteral("REDIRECT 仅接管 TCP；公网 UDP/53、UDP/853、UDP/443 会被拒绝"
                           "以防泄漏，需要完整 UDP 代理请改用 TPROXY 或 TUN。");
        if (hint.isEmpty()) {
            hint = redirectNote;
            level = QStringLiteral("warning");
        } else {
            hint += QStringLiteral(" ") + redirectNote;
        }
        if (s.redirectRejectAllUdp()) {
            hint += QStringLiteral(" 当前已开启「拒绝全部 IPv4 UDP」，"
                                   "将拒绝全部 IPv4 UDP，可能影响 NTP、游戏、WebRTC。");
            if (level.isEmpty() || level == QStringLiteral("warning"))
                level = QStringLiteral("warning");
        }
        if (!s.dnsEnabled()) {
            hint += QStringLiteral(" REDIRECT 下建议启用 DNS 接管，"
                                   "否则公网 DNS 查询会被拒绝导致解析失败。");
        }
    }
    if (hint.isEmpty() && mode == Settings::kCaptureModeTproxy) {
        hint = QStringLiteral("TPROXY 同时接管 TCP 与 UDP，需要已安装的接管助手安装 nft/iptables "
                              "规则与策略路由。");
    }
    if (hint.isEmpty() && mode == Settings::kCaptureModeTun) {
        hint = QStringLiteral("TUN 由 xray autoRoute 接管全局流量与 DNS，需要 root 助手创建虚拟网卡。");
    }
    if (hint.isEmpty()) {
        hint = QStringLiteral("关闭=仅本地端口；系统代理只改桌面设置；"
                              "TUN/TPROXY/REDIRECT 需要已安装接管助手。");
    }
    m_captureModeHint->setText(hint);
    m_captureModeHint->setProperty("level", level.isEmpty() ? QVariant() : QVariant(level));
    m_captureModeHint->style()->unpolish(m_captureModeHint);
    m_captureModeHint->style()->polish(m_captureModeHint);
    m_captureModeHint->update();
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

void SettingsPage::setRoutingMode(int mode)
{
    const QSignalBlocker blocker(m_routingMode);
    m_routingMode->setCurrentIndex(qBound(0, mode, 3));
}

void SettingsPage::reload()
{
    QSettings qs;

    Settings &settings = Settings::instance();
    m_captureModeNotice.clear();
    m_captureModeNoticeLevel.clear();

    {
        const QSignalBlocker b1(m_mapOpacity);
        const QSignalBlocker b2(m_uiOpacity);
        const QSignalBlocker b3(m_socksPort);
        const QSignalBlocker b4(m_httpPort);
        const QSignalBlocker b5(m_geoMode);
        const QSignalBlocker b6(m_routingMode);
        const QSignalBlocker b7(m_allowLan);
        const QSignalBlocker b8(m_mux);
        const QSignalBlocker b9(m_allowInsecure);
        const QSignalBlocker b10(m_systemProxyMode);
        const QSignalBlocker b11(m_systemProxyBypass);
        const QSignalBlocker b10b(m_capturePort);
        const QSignalBlocker b10c(m_redirectRejectAllUdp);
        const QSignalBlocker b12(m_closeToTray);
        const QSignalBlocker b13(m_autoConnectLast);
        const QSignalBlocker b14(m_autostart);
        const QSignalBlocker b21(m_startMinimized);
        const QSignalBlocker b22(m_exitIpLookup);
        const QSignalBlocker b23(m_realDelayConcurrency);
        const QSignalBlocker b15(m_dnsEnabled);
        const QSignalBlocker b16(m_dnsRemote);
        const QSignalBlocker b17(m_dnsDirect);
        const QSignalBlocker b18(m_subscriptionFetchMode);
        const QSignalBlocker b19(m_realDelayUrl);
        const QSignalBlocker b20(m_realDelayTimeout);

        m_mapOpacity->setValue(qs.value(QStringLiteral("ui/mapOpacity"), 100).toInt());
        m_uiOpacity->setValue(qs.value(QStringLiteral("ui/uiOpacity"), 100).toInt());
        m_socksPort->setValue(settings.socksPort());
        m_httpPort->setValue(settings.httpPort());

        const int geoIndex =
            settings.geoMode() == Settings::GeoMode::Online ? 1 : 0;
        m_geoMode->setCurrentIndex(geoIndex);

        m_routingMode->setCurrentIndex(qBound(0, settings.routingMode(), 3));
        m_allowLan->setChecked(settings.allowLan());
        m_mux->setChecked(settings.muxEnabled());
        m_allowInsecure->setChecked(settings.allowInsecure());
        if (m_allowInsecureHint) {
            m_allowInsecureHint->setText(
                settings.allowInsecure()
                    ? QStringLiteral("⚠ 当前 Xray 26.x 已移除 allowInsecure：开启不会写入配置，"
                                     "连接时会给出警告。请改用有效证书。")
                    : QString());
            m_allowInsecureHint->setVisible(settings.allowInsecure());
        }
        if (m_systemProxyMode)
            m_systemProxyMode->setCurrentIndex(
                qBound(0, settings.captureMode(), Settings::kCaptureModeCount - 1));
        if (m_capturePort)
            m_capturePort->setValue(settings.capturePort());
        if (m_redirectRejectAllUdp)
            m_redirectRejectAllUdp->setChecked(settings.redirectRejectAllUdp());
        m_systemProxyBypass->setText(settings.systemProxyBypass());
        m_closeToTray->setChecked(settings.closeToTray());
        m_autoConnectLast->setChecked(settings.autoConnectLast());
        m_autostart->setChecked(Autostart::isEnabled());
        if (m_startMinimized)
            m_startMinimized->setChecked(settings.startMinimized());
        if (m_exitIpLookup)
            m_exitIpLookup->setChecked(settings.exitIpLookup());
        if (m_realDelayConcurrency)
            m_realDelayConcurrency->setValue(settings.realDelayConcurrency());

        m_dnsEnabled->setChecked(settings.dnsEnabled());
        m_dnsRemote->setText(settings.dnsRemote());
        m_dnsDirect->setText(settings.dnsDirect());
        m_dnsRemote->setEnabled(settings.dnsEnabled());
        m_dnsDirect->setEnabled(settings.dnsEnabled());
        m_subscriptionFetchMode->setCurrentIndex(qBound(0, settings.subscriptionFetchMode(), 2));
        m_realDelayUrl->setText(settings.realDelayUrl());
        m_realDelayTimeout->setValue(qBound(1000, settings.realDelayTimeoutMs(), 60000));

        for (QLineEdit *edit : {m_systemProxyBypass, m_dnsRemote, m_dnsDirect,
                                m_realDelayUrl}) {
            if (edit)
                edit->setCursorPosition(0);
        }
    }

    m_mapOpacityValue->setText(QStringLiteral("%1%").arg(m_mapOpacity->value()));
    m_uiOpacityValue->setText(QStringLiteral("%1%").arg(m_uiOpacity->value()));

    if (m_themeSegment)
        m_themeSegment->setCurrentIndex(qs.value(QStringLiteral("ui/themeMode"), 0).toInt());
    const QString currentAccent =
        qs.value(QStringLiteral("ui/accentColor"), Theme::defaultAccent()).toString();
    auto *accentGroup = m_accentRow ? m_accentRow->findChild<QButtonGroup *>() : nullptr;
    if (accentGroup)
        accentGroup->setExclusive(false);
    for (M3::ColorSwatch *swatch : findChildren<M3::ColorSwatch *>()) {
        const bool selected =
            swatch->color().name().compare(currentAccent, Qt::CaseInsensitive) == 0;
        if (swatch->isChecked() != selected)
            swatch->setChecked(selected);
    }
    if (accentGroup)
        accentGroup->setExclusive(true);

    const QString wallpaper = qs.value(QStringLiteral("ui/wallpaperPath")).toString();
    m_wallpaperName->setText(wallpaper.isEmpty()
                                 ? QStringLiteral("（未选择，使用默认渐变）")
                                 : QFileInfo(wallpaper).fileName());
    m_wallpaperName->setToolTip(wallpaper);

    const QString explicitCore = settings.corePath();
    const QString legacyCore = qs.value(QStringLiteral("core/path")).toString();
    const CoreLocator::Result located = CoreLocator::locate(explicitCore, legacyCore);

    if (located.found) {
        m_corePath->setText(located.path);
        m_corePath->setToolTip(located.path);
    } else if (!explicitCore.trimmed().isEmpty() && QFileInfo::exists(explicitCore)) {
        m_corePath->setText(explicitCore);
        m_corePath->setToolTip(QStringLiteral(
            "该路径存在，但不是可执行文件（或没有执行权限），不能作为内核使用。"));
    } else {
        m_corePath->setText(QStringLiteral("未检测到内核"));
        m_corePath->setToolTip(QStringLiteral(
            "请将 xray 放到应用目录或应用目录下的 bin 目录，或点「浏览…」手动选择。"));
    }
    m_corePath->setCursorPosition(0);

    // Capability probing is instant (stat/findExecutable only) and may run directly on the UI thread.
    rebuildCaptureModeItems();
    updateCaptureModeUi();

    reloadAbout();

    applyTheme();
}

void SettingsPage::applyTheme()
{
    header()->refreshTheme();
    for (M3::PillButton *button : std::as_const(m_iconButtons)) {
        if (button)
            button->refreshTheme();
    }
    if (m_themeSegment)
        m_themeSegment->update();
    const QColor iconColor = Theme::palette().onSecondaryContainer;
    const auto icons = findChildren<QLabel *>(QStringLiteral("settingsRowIcon"));
    for (QLabel *icon : icons) {
        const QString glyph = icon->property("iconResource").toString();
        icon->setPixmap(themedIcon(glyph, iconColor).pixmap(20, 20));
    }
}

void SettingsPage::pickCore()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择 xray 可执行文件"), QString(),
        QStringLiteral("可执行文件 (*)"));
    if (path.isEmpty())
        return;
    QSettings().setValue(QStringLiteral("core/path"), path);
    Settings &s = Settings::instance();
    s.setCoreVersion(QString());
    s.save();
    emit corePathChanged(path);
    reload();
    probeCoreVersion(path);
}
