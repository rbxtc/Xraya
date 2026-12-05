#pragma once
//
// Theme palette, QSS token replacement and themed icon rendering.

#include <QColor>
#include <QString>

class QApplication;

namespace Theme {

enum class Mode { Dark = 0, Light = 1 };

struct Palette
{
    Mode mode = Mode::Dark;

    QColor primary;
    QColor onPrimary;
    QColor primaryContainer;
    QColor onPrimaryContainer;

    QColor secondary;
    QColor onSecondary;
    QColor secondaryContainer;
    QColor onSecondaryContainer;

    QColor tertiary;
    QColor onTertiary;
    QColor tertiaryContainer;
    QColor onTertiaryContainer;

    QColor error;
    QColor onError;
    QColor errorContainer;
    QColor onErrorContainer;

    QColor surface;
    QColor surfaceDim;
    QColor surfaceBright;
    QColor surfaceLowest;
    QColor surfaceLow;
    QColor surfaceContainer;
    QColor surfaceHigh;
    QColor surfaceHighest;

    QColor onSurface;
    QColor onSurfaceVariant;
    QColor outline;
    QColor outlineVariant;
    QColor surfaceTint;

    QColor inverseSurface;
    QColor inverseOnSurface;
    QColor inversePrimary;
    QColor scrim;

    QColor window;            // = surface
    QColor sunken;
    QColor card;              // = surfaceLow
    QColor panel;
    QColor hover;
    QColor pressed;
    QColor textTertiary;
    QColor textDisabled;
    QColor scrollHandle;

    QColor primaryHover;
    QColor primaryPressed;
    QColor primaryContainerHover;
    QColor secondaryHover;
    QColor secondaryPressed;
    QColor secondaryContainerHover;

    QColor success;
    QColor successContainer;
    QColor warning;
    QColor warningContainer;
    QColor danger;            // = error
    QColor dangerFill;
    QColor dangerContainer;   // = errorContainer
    QColor dotIdle;

    QColor sidebar;
    QColor pageSurface;

    QColor mapOceanTop;
    QColor mapOceanMid;
    QColor mapOceanBottom;
    QColor mapLand;
    QColor mapGlow;
    QColor mapCoast;
    QColor mapGrid;
    QColor mapLabelBg;
    QColor mapLabelBorder;
    QColor mapLabelText;
    QColor mapLabelTextDim;

    QColor wallpaperTop;
    QColor wallpaperBottom;

    int shapeXs = 8;
    int shapeSm = 12;
    int shapeMd = 16;
    int shapeLg = 24;
    int shapeXl = 32;
    int shapeFull = 999;
};

void apply(QApplication &app, Mode mode = Mode::Dark, const QColor &accent = QColor());

const Palette &palette();

Mode mode();
bool isDark();

QString defaultAccent();

} // namespace Theme
