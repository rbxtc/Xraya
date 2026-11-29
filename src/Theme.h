#pragma once

#include <QColor>
#include <QString>

class QApplication;

// Xraya 的视觉主题层：Material 3 风格的双主题（深色 / 浅色）。
//
// 分工与历史：
//   · 以前 Theme 只写死一套深色调色板，QSS 里另有一套写死的紫色 token，
//     两套色板各改各的，早已漂移（原生对话框会落回第二套配色）。
//   · 现在只有一个事实来源：下面的 Palette。Theme::apply() 用它同时生成
//     QPalette（原生控件 / 原生对话框兜底）和 QSS（把 resources/app.qss
//     里的 @TOKEN@ 全部替换成当前主题的色值）。
//   · 因此 app.qss 不再是"某套配色的拷贝"，而是**带占位符的模板**；
//     改色只改 Theme.cpp 的 makePalette()。
namespace Theme {

// 0 = 深色（默认），1 = 浅色。数值直接对应 QSettings 的 ui/themeMode。
enum class Mode { Dark = 0, Light = 1 };

// 当前主题的全部色值。自绘控件（MapView / BottomSheet / WallpaperLayer /
// SpeedSparkline）从这里取色，保证它们和 QSS 覆盖到的控件永远同一套配色。
struct Palette
{
    Mode mode = Mode::Dark;

    // —— 基础层次（Material 3 的 surface 系列，从低到高）——
    QColor window;            // 窗口底
    QColor surface;           // 侧栏 / 面板
    QColor surfaceLow;        // 卡片
    QColor surfaceHigh;       // 悬停容器 / 菜单
    QColor surfaceHighest;    // 滑块槽 / 强分隔
    QColor sunken;            // 输入框 / 列表凹槽
    QColor card;              // 设置分组卡
    QColor panel;             // 底部抽屉底板（自绘）
    QColor hover;             // 行悬停底色（实色，避免依赖透明度）
    QColor pressed;           // 按下底色

    // —— 文字 ——
    QColor onSurface;
    QColor onSurfaceVariant;
    QColor textTertiary;
    QColor textDisabled;

    // —— 描边 ——
    QColor outline;
    QColor outlineVariant;
    QColor scrollHandle;

    // —— 强调色（用户可调，下列派生值由它算出）——
    QColor primary;
    QColor onPrimary;
    QColor primaryHover;
    QColor primaryPressed;
    QColor primaryContainer;        // 淡强调底（选中态 / tonal 按钮）
    QColor primaryContainerHover;
    QColor onPrimaryContainer;      // 淡强调底上的文字

    // —— 语义色 ——
    QColor success;
    QColor warning;
    QColor danger;
    // 危险"填充"色：比 danger 更深，用来做已连接/断开按钮的实心底，
    // 保证白色文字/图标有足够对比度（dark 的亮红只适合做文字色）。
    QColor dangerFill;
    QColor dangerContainer;
    QColor dotIdle;                 // 状态灯未连接色

    // —— 整页底板 / 浮层（MainWindow 用 QPalette 注入 alpha）——
    QColor sidebar;
    QColor pageSurface;

    // —— 地图（MapView 自绘）——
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

    // —— 无壁纸时的兜底渐变 ——
    QColor wallpaperTop;
    QColor wallpaperBottom;
};

// 必须在创建任何 QWidget 之前调用（main.cpp / GUI 测试的 initTestCase）。
// accent 传无效色时使用默认 Google 蓝。
// 切主题 / 换强调色时再次调用即可全量刷新（QSS 与 QPalette 一起换）。
void apply(QApplication &app, Mode mode = Mode::Dark, const QColor &accent = QColor());

// 当前生效的色板。自绘控件在 paintEvent 里现取，切主题后 update() 即可生效。
const Palette &palette();

Mode mode();
bool isDark();

// 默认强调色（Google 蓝）。SettingsPage / MainWindow 的默认值都引用它，
// 避免"默认紫"这类旧值散落在三处。
QString defaultAccent();

} // namespace Theme
