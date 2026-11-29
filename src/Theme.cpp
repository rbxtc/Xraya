#include "Theme.h"

#include <QApplication>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QPalette>
#include <QStyleFactory>

#include <cmath>

namespace Theme {

namespace {

Mode g_mode = Mode::Dark;
Palette g_palette;

// 把前景色按 alpha 混到背景色上。QSS 里很多"淡彩底 / 悬停底"需要实色：
// 半透明 rgba 在浅色主题下会把窗口壁纸透出来，看起来脏；实色混合同样自然，
// 而且不依赖 uiOpacity。
QColor blend(const QColor &foreground, const QColor &background, qreal alpha)
{
    const qreal a = qBound(0.0, alpha, 1.0);
    return QColor(qRound(foreground.red() * a + background.red() * (1.0 - a)),
                  qRound(foreground.green() * a + background.green() * (1.0 - a)),
                  qRound(foreground.blue() * a + background.blue() * (1.0 - a)));
}

// WCAG 相对亮度：只用来决定强调色上的文字该用黑还是白。
qreal luminance(const QColor &c)
{
    auto channel = [](int v) {
        const qreal s = v / 255.0;
        return s <= 0.03928 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * channel(c.red()) + 0.7152 * channel(c.green())
           + 0.0722 * channel(c.blue());
}

Palette makePalette(Mode mode, const QColor &requestedAccent)
{
    const QColor accent = requestedAccent.isValid() ? requestedAccent
                                                    : QColor(0x4c, 0x8d, 0xf6);
    Palette p;
    p.mode = mode;

    if (mode == Mode::Dark) {
        p.window = QColor(0x0e, 0x10, 0x14);
        p.surface = QColor(0x12, 0x15, 0x1a);
        p.surfaceLow = QColor(0x17, 0x1b, 0x21);
        p.surfaceHigh = QColor(0x1e, 0x23, 0x2b);
        p.surfaceHighest = QColor(0x26, 0x2c, 0x35);
        p.sunken = QColor(0x0b, 0x0d, 0x11);
        p.card = QColor(0x17, 0x1b, 0x21);
        p.panel = QColor(0x1b, 0x20, 0x27);

        p.onSurface = QColor(0xe8, 0xea, 0xf0);
        p.onSurfaceVariant = QColor(0xb4, 0xbb, 0xc8);
        p.textTertiary = QColor(0x8b, 0x93, 0xa3);
        p.textDisabled = QColor(0x5a, 0x61, 0x70);

        p.outline = QColor(0x4b, 0x53, 0x63);
        p.outlineVariant = QColor(0x2a, 0x30, 0x3a);
        p.scrollHandle = QColor(0x3c, 0x45, 0x54);

        p.success = QColor(0x3d, 0xdc, 0x97);
        p.warning = QColor(0xff, 0xb4, 0x54);
        p.danger = QColor(0xff, 0x6b, 0x7a);
        p.dangerFill = QColor(0xc0, 0x39, 0x4b);
        p.dotIdle = QColor(0x24, 0x26, 0x2e);

        p.sidebar = QColor(0x12, 0x15, 0x1a);
        p.pageSurface = QColor(0x0b, 0x0d, 0x11);

        p.mapOceanTop = QColor(0x16, 0x1b, 0x26);
        p.mapOceanMid = QColor(0x1a, 0x20, 0x2b);
        p.mapOceanBottom = QColor(0x10, 0x14, 0x1d);
        p.mapLand = QColor(0x44, 0x4e, 0x61);
        p.mapGlow = QColor(0x52, 0x60, 0x78, 55);
        p.mapCoast = QColor(0x5e, 0x70, 0x91);
        p.mapGrid = QColor(0x25, 0x2c, 0x3a, 140);
        p.mapLabelBg = QColor(0x22, 0x27, 0x31, 230);
        p.mapLabelBorder = QColor(0x43, 0x4c, 0x5c);
        p.mapLabelText = QColor(0xe4, 0xe6, 0xea);
        p.mapLabelTextDim = QColor(0x8a, 0x8f, 0x9e);

        p.wallpaperTop = QColor(0x1a, 0x1d, 0x21);
        p.wallpaperBottom = QColor(0x0e, 0x10, 0x13);
    } else {
        p.window = QColor(0xf2, 0xf4, 0xf9);
        p.surface = QColor(0xff, 0xff, 0xff);
        p.surfaceLow = QColor(0xf7, 0xf9, 0xfc);
        p.surfaceHigh = QColor(0xed, 0xf1, 0xf7);
        p.surfaceHighest = QColor(0xe4, 0xe9, 0xf2);
        p.sunken = QColor(0xf2, 0xf5, 0xfa);
        p.card = QColor(0xff, 0xff, 0xff);
        p.panel = QColor(0xff, 0xff, 0xff);

        p.onSurface = QColor(0x1a, 0x1e, 0x26);
        p.onSurfaceVariant = QColor(0x4a, 0x53, 0x62);
        p.textTertiary = QColor(0x6d, 0x76, 0x87);
        p.textDisabled = QColor(0x9b, 0xa3, 0xb1);

        p.outline = QColor(0x8b, 0x95, 0xa6);
        p.outlineVariant = QColor(0xd8, 0xde, 0xe8);
        p.scrollHandle = QColor(0xb7, 0xc0, 0xce);

        p.success = QColor(0x0e, 0x8a, 0x5a);
        p.warning = QColor(0x9a, 0x5b, 0x00);
        p.danger = QColor(0xc0, 0x32, 0x4a);
        p.dangerFill = QColor(0xb3, 0x26, 0x1e);
        p.dotIdle = QColor(0x7a, 0x84, 0x94);

        p.sidebar = QColor(0xff, 0xff, 0xff);
        p.pageSurface = QColor(0xf7, 0xf9, 0xfc);

        p.mapOceanTop = QColor(0xcf, 0xe0, 0xf2);
        p.mapOceanMid = QColor(0xdc, 0xea, 0xf8);
        p.mapOceanBottom = QColor(0xe8, 0xf1, 0xfa);
        p.mapLand = QColor(0xf4, 0xf7, 0xfb);
        p.mapGlow = QColor(0x8f, 0xae, 0xcb, 70);
        p.mapCoast = QColor(0xa2, 0xb7, 0xce);
        p.mapGrid = QColor(0x9f, 0xb4, 0xcb, 90);
        p.mapLabelBg = QColor(0xff, 0xff, 0xff, 235);
        p.mapLabelBorder = QColor(0xc9, 0xd5, 0xe4);
        p.mapLabelText = QColor(0x1b, 0x1f, 0x27);
        p.mapLabelTextDim = QColor(0x6b, 0x74, 0x85);

        p.wallpaperTop = QColor(0xf0, 0xf4, 0xfa);
        p.wallpaperBottom = QColor(0xde, 0xe6, 0xf1);
    }

    // —— 强调色与派生 ——
    p.primary = accent;
    p.primaryHover = accent.lighter(112);
    p.primaryPressed = accent.darker(116);
    // 强调色上的文字：浅色强调（琥珀 / 黄）上用深色，其余用白。
    p.onPrimary = luminance(accent) > 0.55 ? QColor(0x0b, 0x12, 0x20)
                                           : QColor(0xff, 0xff, 0xff);
    p.primaryContainer = blend(accent, p.surfaceLow, mode == Mode::Dark ? 0.22 : 0.14);
    p.primaryContainerHover = blend(accent, p.surfaceLow,
                                    mode == Mode::Dark ? 0.30 : 0.22);
    p.onPrimaryContainer = mode == Mode::Dark ? accent.lighter(175)
                                              : accent.darker(140);

    p.dangerContainer = blend(p.danger, p.surfaceLow, mode == Mode::Dark ? 0.18 : 0.10);
    p.hover = blend(p.onSurface, p.surface, mode == Mode::Dark ? 0.07 : 0.05);
    p.pressed = blend(p.onSurface, p.surface, mode == Mode::Dark ? 0.12 : 0.09);

    return p;
}

void applyPalette(QApplication &app, const Palette &p)
{
    QPalette palette;

    palette.setColor(QPalette::Window, p.window);
    palette.setColor(QPalette::WindowText, p.onSurface);
    palette.setColor(QPalette::Base, p.sunken);
    palette.setColor(QPalette::AlternateBase, p.surfaceLow);
    palette.setColor(QPalette::Text, p.onSurface);
    palette.setColor(QPalette::Button, p.surfaceLow);
    palette.setColor(QPalette::ButtonText, p.onSurface);
    palette.setColor(QPalette::Highlight, p.primary);
    palette.setColor(QPalette::HighlightedText, p.onPrimary);
    palette.setColor(QPalette::ToolTipBase, p.surfaceHigh);
    palette.setColor(QPalette::ToolTipText, p.onSurface);
    palette.setColor(QPalette::PlaceholderText, p.textTertiary);
    palette.setColor(QPalette::Link, p.primary);

    // 3D 边框角色：不压暗的话 Fusion 会沿用系统默认的纯白 Light，露出亮线。
    palette.setColor(QPalette::Light, p.surfaceHighest);
    palette.setColor(QPalette::Midlight, p.surfaceHigh);
    palette.setColor(QPalette::Mid, p.surface);
    palette.setColor(QPalette::Dark, p.outlineVariant);
    palette.setColor(QPalette::Shadow, p.window.darker(130));

    palette.setColor(QPalette::Disabled, QPalette::Text, p.textDisabled);
    palette.setColor(QPalette::Disabled, QPalette::WindowText, p.textDisabled);
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, p.textDisabled);
    palette.setColor(QPalette::Disabled, QPalette::Highlight, p.surfaceHigh);

    app.setPalette(palette);
}

// QSS 模板里的占位符 → 当前色板。改色板时这里不用动；
// 新增 token 时两边（这里与 resources/app.qss）必须同时加。
QList<QPair<QString, QColor>> tokenTable(const Palette &p)
{
    return {
        {QStringLiteral("@WINDOW@"), p.window},
        {QStringLiteral("@SURFACE@"), p.surface},
        {QStringLiteral("@SURFACE_LOW@"), p.surfaceLow},
        {QStringLiteral("@SURFACE_HIGH@"), p.surfaceHigh},
        {QStringLiteral("@SURFACE_HIGHEST@"), p.surfaceHighest},
        {QStringLiteral("@SUNKEN@"), p.sunken},
        {QStringLiteral("@CARD@"), p.card},
        {QStringLiteral("@HOVER@"), p.hover},
        {QStringLiteral("@PRESSED@"), p.pressed},
        {QStringLiteral("@ON_SURFACE@"), p.onSurface},
        {QStringLiteral("@ON_SURFACE_VARIANT@"), p.onSurfaceVariant},
        {QStringLiteral("@TEXT_TERTIARY@"), p.textTertiary},
        {QStringLiteral("@TEXT_DISABLED@"), p.textDisabled},
        {QStringLiteral("@OUTLINE@"), p.outline},
        {QStringLiteral("@OUTLINE_VARIANT@"), p.outlineVariant},
        {QStringLiteral("@SCROLL@"), p.scrollHandle},
        {QStringLiteral("@PRIMARY@"), p.primary},
        {QStringLiteral("@ON_PRIMARY@"), p.onPrimary},
        {QStringLiteral("@PRIMARY_HOVER@"), p.primaryHover},
        {QStringLiteral("@PRIMARY_PRESSED@"), p.primaryPressed},
        {QStringLiteral("@PRIMARY_CONTAINER@"), p.primaryContainer},
        {QStringLiteral("@PRIMARY_CONTAINER_HOVER@"), p.primaryContainerHover},
        {QStringLiteral("@ON_PRIMARY_CONTAINER@"), p.onPrimaryContainer},
        {QStringLiteral("@SUCCESS@"), p.success},
        {QStringLiteral("@WARNING@"), p.warning},
        {QStringLiteral("@DANGER@"), p.danger},
        {QStringLiteral("@DANGER_FILL@"), p.dangerFill},
        {QStringLiteral("@DANGER_CONTAINER@"), p.dangerContainer},
        {QStringLiteral("@DOT_IDLE@"), p.dotIdle},
    };
}

QString buildStyleSheet(const Palette &p)
{
    QFile file(QStringLiteral(":/theme/app.qss"));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};

    QString sheet = QString::fromUtf8(file.readAll());
    for (const auto &entry : tokenTable(p))
        sheet.replace(entry.first, entry.second.name(QColor::HexRgb));
    return sheet;
}

} // namespace

void apply(QApplication &app, Mode mode, const QColor &accent)
{
    g_mode = mode;
    g_palette = makePalette(mode, accent);

    // 锁死绘制引擎，避免跟随 KDE/GNOME 的系统主题漂移。
    app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));

    // 应用字体：不指定会落到 DejaVu Sans，这是 Linux 老软件的视觉签名。
    // QSS 还会再按控件覆盖字号；这里管的是原生对话框等 QSS 够不着的地方。
    //
    // 自带字体只在首次调用时注册一次（static）：Theme::apply() 每次切换主题
    // 都会重跑，重复 addApplicationFont 会不断往字体库里追加重复项。
    static bool s_fontsLoaded = false;
    static bool s_notoLoaded = false;
    if (!s_fontsLoaded) {
        s_fontsLoaded = true;
        const int notoId = QFontDatabase::addApplicationFont(
            QStringLiteral(":/fonts/NotoSansSC-Regular.otf"));
        // 等宽字体注册失败不影响正文，QSS 的 font-family 里还有系统等宽兜底。
        QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/JetBrainsMono-Regular.ttf"));
        s_notoLoaded = notoId >= 0;
    }

    // 资源未挂载 / 字体注册失败时回退到系统里已有的 Noto Sans CJK SC。
    QFont font(s_notoLoaded ? QStringLiteral("Noto Sans SC")
                            : QStringLiteral("Noto Sans CJK SC"));
    font.setPointSizeF(10.0);
    app.setFont(font);

    applyPalette(app, g_palette);
    app.setStyleSheet(buildStyleSheet(g_palette));
}

const Palette &palette()
{
    return g_palette;
}

Mode mode()
{
    return g_mode;
}

bool isDark()
{
    return g_mode == Mode::Dark;
}

QString defaultAccent()
{
    return QStringLiteral("#4C8DF6");
}

} // namespace Theme
