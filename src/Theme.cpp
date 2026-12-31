#include "Theme.h"

#include <QApplication>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QPalette>
#include <QStyleFactory>

#include <algorithm>
#include <cmath>

namespace Theme {

namespace {

Mode g_mode = Mode::Dark;
Palette g_palette;

QColor blend(const QColor &foreground, const QColor &background, qreal alpha)
{
    const qreal a = qBound(0.0, alpha, 1.0);
    return QColor(qRound(foreground.red() * a + background.red() * (1.0 - a)),
                  qRound(foreground.green() * a + background.green() * (1.0 - a)),
                  qRound(foreground.blue() * a + background.blue() * (1.0 - a)));
}

qreal luminance(const QColor &c)
{
    auto channel = [](int v) {
        const qreal s = v / 255.0;
        return s <= 0.03928 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * channel(c.red()) + 0.7152 * channel(c.green())
           + 0.0722 * channel(c.blue());
}

struct OkLch
{
    double l = 0.0;
    double c = 0.0;
    double h = 0.0;
};

double srgbToLinear(double v)
{
    return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
}

double linearToSrgb(double v)
{
    const double c = std::clamp(v, 0.0, 1.0);
    return c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
}

struct LinearRgb
{
    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
};

OkLch toOklch(const QColor &color)
{
    const double r = srgbToLinear(color.redF());
    const double g = srgbToLinear(color.greenF());
    const double b = srgbToLinear(color.blueF());

    const double ll = 0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b;
    const double mm = 0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b;
    const double ss = 0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b;

    const double l_ = std::cbrt(ll);
    const double m_ = std::cbrt(mm);
    const double s_ = std::cbrt(ss);

    const double L = 0.2104542553 * l_ + 0.7936177850 * m_ - 0.0040720468 * s_;
    const double A = 1.9779984951 * l_ - 2.4285922050 * m_ + 0.4505937099 * s_;
    const double B = 0.0259040371 * l_ + 0.7827717662 * m_ - 0.8086757660 * s_;

    OkLch result;
    result.l = L;
    result.c = std::hypot(A, B);
    result.h = std::atan2(B, A) * 180.0 / M_PI;
    return result;
}

LinearRgb oklabToLinear(double L, double a, double b)
{
    const double l_ = L + 0.3963377774 * a + 0.2158037573 * b;
    const double m_ = L - 0.1055613458 * a - 0.0638541728 * b;
    const double s_ = L - 0.0894841775 * a - 1.2914855480 * b;

    const double l = l_ * l_ * l_;
    const double m = m_ * m_ * m_;
    const double s = s_ * s_ * s_;

    LinearRgb rgb;
    rgb.r = 4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s;
    rgb.g = -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s;
    rgb.b = -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s;
    return rgb;
}

bool inGamut(const LinearRgb &rgb)
{
    constexpr double eps = 1e-4;
    return rgb.r >= -eps && rgb.r <= 1.0 + eps
           && rgb.g >= -eps && rgb.g <= 1.0 + eps
           && rgb.b >= -eps && rgb.b <= 1.0 + eps;
}

double maxChroma(double lightness, double hueDegrees)
{
    const double radians = hueDegrees * M_PI / 180.0;
    double lo = 0.0;
    double hi = 0.5;
    for (int i = 0; i < 26; ++i) {
        const double mid = (lo + hi) * 0.5;
        const LinearRgb rgb = oklabToLinear(lightness,
                                            mid * std::cos(radians),
                                            mid * std::sin(radians));
        if (inGamut(rgb))
            lo = mid;
        else
            hi = mid;
    }
    return lo;
}

double toneToLightness(int tone)
{
    const double t = std::clamp(tone, 0, 100);
    const double y = t > 8.0 ? std::pow((t + 16.0) / 116.0, 3.0) : t / 903.3;
    return std::cbrt(y);
}

QColor toneColor(double hue, double chroma, int tone)
{
    const double L = toneToLightness(tone);
    const double c = std::min(chroma, maxChroma(L, hue));
    const double radians = hue * M_PI / 180.0;
    const LinearRgb linear = oklabToLinear(L, c * std::cos(radians), c * std::sin(radians));
    return QColor(qRound(linearToSrgb(linear.r) * 255.0),
                  qRound(linearToSrgb(linear.g) * 255.0),
                  qRound(linearToSrgb(linear.b) * 255.0));
}

struct TonalRamp
{
    double hue = 0.0;
    double chroma = 0.0;

    QColor at(int tone) const { return toneColor(hue, chroma, tone); }
};

Palette makePalette(Mode mode, const QColor &requestedAccent)
{
    const QColor seed = requestedAccent.isValid() ? requestedAccent
                                                  : QColor(0x4c, 0x8d, 0xf6);
    const OkLch seedLch = toOklch(seed);

    const double primaryChroma = std::clamp(seedLch.c * 1.05, 0.040, 0.160);
    const double secondaryChroma = std::clamp(primaryChroma * 0.38, 0.018, 0.055);
    const double tertiaryChroma = std::clamp(primaryChroma * 0.62, 0.030, 0.090);
    const double neutralChroma = 0.004 + std::min(0.004, primaryChroma * 0.02);
    const double neutralVariantChroma = 0.012 + std::min(0.010, primaryChroma * 0.05);

    const TonalRamp primary{seedLch.h, primaryChroma};
    const TonalRamp secondary{seedLch.h, secondaryChroma};
    const TonalRamp tertiary{seedLch.h + 60.0, tertiaryChroma};
    const TonalRamp neutral{seedLch.h, neutralChroma};
    const TonalRamp neutralVariant{seedLch.h, neutralVariantChroma};

    Palette p;
    p.mode = mode;

    if (mode == Mode::Dark) {
        p.primary = primary.at(80);
        p.onPrimary = primary.at(20);
        p.primaryContainer = primary.at(30);
        p.onPrimaryContainer = primary.at(90);

        p.secondary = secondary.at(80);
        p.onSecondary = secondary.at(20);
        p.secondaryContainer = secondary.at(30);
        p.onSecondaryContainer = secondary.at(90);

        p.tertiary = tertiary.at(80);
        p.onTertiary = tertiary.at(20);
        p.tertiaryContainer = tertiary.at(30);
        p.onTertiaryContainer = tertiary.at(90);

        p.error = QColor(0xff, 0xb4, 0xab);
        p.onError = QColor(0x69, 0x00, 0x05);
        p.errorContainer = QColor(0x93, 0x00, 0x0a);
        p.onErrorContainer = QColor(0xff, 0xda, 0xd6);

        p.surface = neutral.at(6);
        p.surfaceDim = neutral.at(6);
        p.surfaceBright = neutral.at(24);
        p.surfaceLowest = neutral.at(4);
        p.surfaceLow = neutral.at(10);
        p.surfaceContainer = neutral.at(12);
        p.surfaceHigh = neutral.at(17);
        p.surfaceHighest = neutral.at(22);
        p.onSurface = neutral.at(90);
        p.onSurfaceVariant = neutralVariant.at(80);
        p.outline = neutralVariant.at(60);
        p.outlineVariant = neutralVariant.at(30);

        p.inverseSurface = neutral.at(90);
        p.inverseOnSurface = neutral.at(20);
        p.inversePrimary = primary.at(40);
        p.scrim = QColor(0x00, 0x00, 0x00);

        p.textTertiary = neutralVariant.at(65);
        p.textDisabled = neutralVariant.at(38);
        p.scrollHandle = neutralVariant.at(40);

        p.dotIdle = QColor(0x24, 0x26, 0x2e);

        p.wallpaperTop = neutral.at(10);
        p.wallpaperBottom = neutral.at(5);

        p.mapOceanTop = secondary.at(16);
        p.mapOceanMid = secondary.at(14);
        p.mapOceanBottom = secondary.at(10);
        p.mapLand = secondary.at(32);
        p.mapGlow = secondary.at(48);
        p.mapGlow.setAlpha(55);
        p.mapCoast = secondary.at(60);
        p.mapGrid = secondary.at(35);
        p.mapGrid.setAlpha(140);
        p.mapLabelBg = neutral.at(14);
        p.mapLabelBg.setAlpha(230);
        p.mapLabelBorder = neutralVariant.at(30);
        p.mapLabelText = neutral.at(90);
        p.mapLabelTextDim = neutralVariant.at(65);

        p.success = QColor(0x3d, 0xdc, 0x97);
        p.warning = QColor(0xff, 0xb4, 0x54);
        p.dangerFill = QColor(0xc0, 0x39, 0x4b);
    } else {
        p.primary = primary.at(40);
        p.onPrimary = QColor(0xff, 0xff, 0xff);
        p.primaryContainer = primary.at(90);
        p.onPrimaryContainer = primary.at(10);

        p.secondary = secondary.at(40);
        p.onSecondary = QColor(0xff, 0xff, 0xff);
        p.secondaryContainer = secondary.at(90);
        p.onSecondaryContainer = secondary.at(10);

        p.tertiary = tertiary.at(40);
        p.onTertiary = QColor(0xff, 0xff, 0xff);
        p.tertiaryContainer = tertiary.at(90);
        p.onTertiaryContainer = tertiary.at(10);

        p.error = QColor(0xba, 0x1a, 0x1a);
        p.onError = QColor(0xff, 0xff, 0xff);
        p.errorContainer = QColor(0xff, 0xda, 0xd6);
        p.onErrorContainer = QColor(0x41, 0x00, 0x02);

        p.surface = neutral.at(98);
        p.surfaceDim = neutral.at(87);
        p.surfaceBright = neutral.at(98);
        p.surfaceLowest = QColor(0xff, 0xff, 0xff);
        p.surfaceLow = neutral.at(96);
        p.surfaceContainer = neutral.at(94);
        p.surfaceHigh = neutral.at(92);
        p.surfaceHighest = neutral.at(90);
        p.onSurface = neutral.at(10);
        p.onSurfaceVariant = neutralVariant.at(30);
        p.outline = neutralVariant.at(50);
        p.outlineVariant = neutralVariant.at(80);

        p.inverseSurface = neutral.at(20);
        p.inverseOnSurface = neutral.at(95);
        p.inversePrimary = primary.at(80);
        p.scrim = QColor(0x00, 0x00, 0x00);

        p.textTertiary = neutralVariant.at(45);
        p.textDisabled = neutralVariant.at(70);
        p.scrollHandle = neutralVariant.at(75);

        p.dotIdle = QColor(0x7a, 0x84, 0x94);

        p.wallpaperTop = neutral.at(94);
        p.wallpaperBottom = neutral.at(98);

        p.mapOceanTop = secondary.at(90);
        p.mapOceanMid = secondary.at(86);
        p.mapOceanBottom = secondary.at(82);
        p.mapLand = neutral.at(98);
        p.mapGlow = secondary.at(68);
        p.mapGlow.setAlpha(78);
        p.mapCoast = secondary.at(60);
        p.mapGrid = secondary.at(68);
        p.mapGrid.setAlpha(80);
        p.mapLabelBg = neutral.at(99);
        p.mapLabelBg.setAlpha(235);
        p.mapLabelBorder = neutralVariant.at(80);
        p.mapLabelText = neutral.at(10);
        p.mapLabelTextDim = neutralVariant.at(45);

        p.success = QColor(0x0e, 0x8a, 0x5a);
        p.warning = QColor(0x9a, 0x5b, 0x00);
        p.dangerFill = QColor(0xb3, 0x26, 0x1e);
    }

    p.danger = p.error;
    p.dangerContainer = p.errorContainer;

    p.window = p.surface;
    p.sunken = p.surfaceLowest;
    p.card = p.surfaceLow;
    p.panel = p.surfaceLow;
    p.sidebar = p.surfaceLow;
    p.pageSurface = p.surface;

    p.hover = blend(p.onSurface, p.surface, mode == Mode::Dark ? 0.06 : 0.05);
    p.pressed = blend(p.onSurface, p.surface, mode == Mode::Dark ? 0.12 : 0.09);

    p.primaryHover = blend(p.onPrimary, p.primary, 0.08);
    p.primaryPressed = blend(p.onPrimary, p.primary, 0.14);
    p.primaryContainerHover = blend(p.onPrimaryContainer, p.primaryContainer,
                                    mode == Mode::Dark ? 0.10 : 0.06);
    p.secondaryHover = blend(p.onSecondary, p.secondary, 0.08);
    p.secondaryPressed = blend(p.onSecondary, p.secondary, 0.14);
    p.secondaryContainerHover = blend(p.onSecondaryContainer, p.secondaryContainer,
                                      mode == Mode::Dark ? 0.10 : 0.06);

    p.successContainer = blend(p.success, p.surface, mode == Mode::Dark ? 0.16 : 0.12);
    p.warningContainer = blend(p.warning, p.surface, mode == Mode::Dark ? 0.16 : 0.12);

    p.surfaceTint = p.primary;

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

QList<QPair<QString, QString>> tokenTable(const Palette &p)
{
    auto color = [](const QColor &c) { return c.name(QColor::HexRgb); };
    auto px = [](int v) { return QStringLiteral("%1px").arg(v); };

    return {
        {QStringLiteral("@WINDOW@"), color(p.window)},
        {QStringLiteral("@SURFACE@"), color(p.surface)},
        {QStringLiteral("@SURFACE_DIM@"), color(p.surfaceDim)},
        {QStringLiteral("@SURFACE_BRIGHT@"), color(p.surfaceBright)},
        {QStringLiteral("@SURFACE_LOWEST@"), color(p.surfaceLowest)},
        {QStringLiteral("@SURFACE_LOW@"), color(p.surfaceLow)},
        {QStringLiteral("@SURFACE_CONTAINER@"), color(p.surfaceContainer)},
        {QStringLiteral("@SURFACE_HIGH@"), color(p.surfaceHigh)},
        {QStringLiteral("@SURFACE_HIGHEST@"), color(p.surfaceHighest)},
        {QStringLiteral("@SUNKEN@"), color(p.sunken)},
        {QStringLiteral("@CARD@"), color(p.card)},
        {QStringLiteral("@HOVER@"), color(p.hover)},
        {QStringLiteral("@PRESSED@"), color(p.pressed)},
        {QStringLiteral("@ON_SURFACE@"), color(p.onSurface)},
        {QStringLiteral("@ON_SURFACE_VARIANT@"), color(p.onSurfaceVariant)},
        {QStringLiteral("@TEXT_TERTIARY@"), color(p.textTertiary)},
        {QStringLiteral("@TEXT_DISABLED@"), color(p.textDisabled)},
        {QStringLiteral("@OUTLINE@"), color(p.outline)},
        {QStringLiteral("@OUTLINE_VARIANT@"), color(p.outlineVariant)},
        {QStringLiteral("@SCROLL@"), color(p.scrollHandle)},
        {QStringLiteral("@PRIMARY@"), color(p.primary)},
        {QStringLiteral("@ON_PRIMARY@"), color(p.onPrimary)},
        {QStringLiteral("@PRIMARY_HOVER@"), color(p.primaryHover)},
        {QStringLiteral("@PRIMARY_PRESSED@"), color(p.primaryPressed)},
        {QStringLiteral("@PRIMARY_CONTAINER@"), color(p.primaryContainer)},
        {QStringLiteral("@PRIMARY_CONTAINER_HOVER@"), color(p.primaryContainerHover)},
        {QStringLiteral("@ON_PRIMARY_CONTAINER@"), color(p.onPrimaryContainer)},
        {QStringLiteral("@SECONDARY@"), color(p.secondary)},
        {QStringLiteral("@ON_SECONDARY@"), color(p.onSecondary)},
        {QStringLiteral("@SECONDARY_HOVER@"), color(p.secondaryHover)},
        {QStringLiteral("@SECONDARY_PRESSED@"), color(p.secondaryPressed)},
        {QStringLiteral("@SECONDARY_CONTAINER@"), color(p.secondaryContainer)},
        {QStringLiteral("@SECONDARY_CONTAINER_HOVER@"), color(p.secondaryContainerHover)},
        {QStringLiteral("@ON_SECONDARY_CONTAINER@"), color(p.onSecondaryContainer)},
        {QStringLiteral("@TERTIARY@"), color(p.tertiary)},
        {QStringLiteral("@ON_TERTIARY@"), color(p.onTertiary)},
        {QStringLiteral("@TERTIARY_CONTAINER@"), color(p.tertiaryContainer)},
        {QStringLiteral("@ON_TERTIARY_CONTAINER@"), color(p.onTertiaryContainer)},
        {QStringLiteral("@ERROR@"), color(p.error)},
        {QStringLiteral("@ON_ERROR@"), color(p.onError)},
        {QStringLiteral("@ERROR_CONTAINER@"), color(p.errorContainer)},
        {QStringLiteral("@ON_ERROR_CONTAINER@"), color(p.onErrorContainer)},
        {QStringLiteral("@SUCCESS@"), color(p.success)},
        {QStringLiteral("@SUCCESS_CONTAINER@"), color(p.successContainer)},
        {QStringLiteral("@WARNING@"), color(p.warning)},
        {QStringLiteral("@WARNING_CONTAINER@"), color(p.warningContainer)},
        {QStringLiteral("@DANGER@"), color(p.danger)},
        {QStringLiteral("@DANGER_FILL@"), color(p.dangerFill)},
        {QStringLiteral("@DANGER_CONTAINER@"), color(p.dangerContainer)},
        {QStringLiteral("@DOT_IDLE@"), color(p.dotIdle)},
        {QStringLiteral("@INVERSE_SURFACE@"), color(p.inverseSurface)},
        {QStringLiteral("@INVERSE_ON_SURFACE@"), color(p.inverseOnSurface)},
        {QStringLiteral("@INVERSE_PRIMARY@"), color(p.inversePrimary)},
        {QStringLiteral("@SCRIM@"), color(p.scrim)},
        {QStringLiteral("@SHAPE_XS@"), px(p.shapeXs)},
        {QStringLiteral("@SHAPE_SM@"), px(p.shapeSm)},
        {QStringLiteral("@SHAPE_MD@"), px(p.shapeMd)},
        {QStringLiteral("@SHAPE_LG@"), px(p.shapeLg)},
        {QStringLiteral("@SHAPE_XL@"), px(p.shapeXl)},
        {QStringLiteral("@SHAPE_FULL@"), px(p.shapeFull)},
        {QStringLiteral("@CHECK_ICON_URL@"),
         luminance(p.primary) > 0.45 ? QStringLiteral(":/icons/check-dark.svg")
                                     : QStringLiteral(":/icons/check-light.svg")},
        {QStringLiteral("@DOT_ICON_URL@"),
         luminance(p.primary) > 0.45 ? QStringLiteral(":/icons/dot-dark.svg")
                                     : QStringLiteral(":/icons/dot-light.svg")},
    };
}

QString buildStyleSheet(const Palette &p)
{
    QFile file(QStringLiteral(":/theme/app.qss"));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};

    QString sheet = QString::fromUtf8(file.readAll());
    const auto table = tokenTable(p);
    QList<QPair<QString, QString>> sorted = table;
    std::sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) {
        return a.first.size() > b.first.size();
    });
    for (const auto &entry : sorted)
        sheet.replace(entry.first, entry.second);
    return sheet;
}

} // namespace

void apply(QApplication &app, Mode mode, const QColor &accent)
{
    g_mode = mode;
    g_palette = makePalette(mode, accent);

    app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));

    static bool s_fontsLoaded = false;
    if (!s_fontsLoaded) {
        s_fontsLoaded = true;
        QFontDatabase::addApplicationFont(
            QStringLiteral(":/fonts/NotoSansSC-Regular.otf"));
        QFontDatabase::addApplicationFont(
            QStringLiteral(":/fonts/JetBrainsMono-Regular.ttf"));
    }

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
