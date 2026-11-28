#include "Theme.h"

#include <QApplication>
#include <QColor>
#include <QFile>
#include <QPalette>
#include <QStyleFactory>

namespace Theme {

namespace {

// 调色板兜底色（QSS 够不着的地方才用它）。
//
// ⚠️ 本结构体原来的注释写的是「整套配色的单一事实来源。改这里，调色板和 QSS
//    一起变」—— 那句话**不成立**，已按实测改正：
//
//   · QSS 是 `resources/app.qss` 里的一堆字面量，与这里的 struct **没有任何
//     代码联系**（没有生成、没有共享常量），改这边不会带动那边；
//   · 于是两套色板长期并存且**已经漂移**：这里的 accent 是 #3F8CF0（浏览器默认蓝），
//     app.qss 是 #7A6CFF（紫罗兰），base 是 #15171A 而 QSS 的 surface-0 是 #0B0C0F。
//
//   实测后果（offscreen 抓图取像素，2026-11-28）：凡是 QSS 没覆盖到的控件都会
//   落回这套旧色板 ——
//     · 原生/Qt 自绘的文件选择对话框主底色实测 #15171A（= 这里的 base）；
//     · QTreeWidget 在补样式之前，选中行实测 **#3F8CF0**（= 这里的 accent）。
//   所以本次改造的目标不是"再选一套更好看的色"，而是**让兜底色与 QSS 对齐**，
//   把"用户会看到第二套旧配色"这个缺口堵掉。
//
//   取值来源：app.qss 文件头的 token 表（surface-0/1/2、text-primary 等）。
//   改这里时请对照那张表；两边**仍然没有编译期联系**，这是当前架构的已知弱点，
//   真正修掉要给 QSS 做生成步骤（属于构建改造，不在样式层这一轮的范围里）。
struct Colors
{
    QColor window{0x10, 0x11, 0x16};   // surface-1 #101116 窗口底（QMainWindow/QDialog）
    QColor surface{0x16, 0x17, 0x1c};  // surface-2 #16171C 卡片/工具栏/按钮
    QColor base{0x0b, 0x0c, 0x0f};     // surface-0 #0B0C0F 输入框/列表底（最暗）
    QColor text{0xed, 0xee, 0xf2};     // text-primary   #EDEEF2
    QColor textDim{0x72, 0x76, 0x87};  // text-tertiary  #727687
    QColor accent{0x7a, 0x6c, 0xff};   // accent #7A6CFF（与 QSS 同源，不再是浏览器蓝）
    QColor ok{0x3d, 0xdc, 0x97};       // success #3DDC97
    QColor warn{0xff, 0xb4, 0x54};     // warning #FFB454
    QColor danger{0xff, 0x5d, 0x6c};   // danger  #FF5D6C
};

void applyPalette(QApplication &app, const Colors &c)
{
    QPalette palette;

    palette.setColor(QPalette::Window, c.window);
    palette.setColor(QPalette::WindowText, c.text);
    palette.setColor(QPalette::Base, c.base);
    palette.setColor(QPalette::AlternateBase, c.surface);
    palette.setColor(QPalette::Text, c.text);
    palette.setColor(QPalette::Button, c.surface);
    palette.setColor(QPalette::ButtonText, c.text);
    palette.setColor(QPalette::Highlight, c.accent);
    palette.setColor(QPalette::HighlightedText, QColor(0xff, 0xff, 0xff));
    palette.setColor(QPalette::ToolTipBase, c.surface);
    palette.setColor(QPalette::ToolTipText, c.text);
    palette.setColor(QPalette::PlaceholderText, c.textDim);

    // 3D 边框角色：不压暗的话 Fusion 会沿用系统默认的纯白 Light，露出亮线。
    palette.setColor(QPalette::Light, QColor(0x35, 0x39, 0x3f));
    palette.setColor(QPalette::Midlight, QColor(0x2c, 0x30, 0x35));
    palette.setColor(QPalette::Mid, QColor(0x1a, 0x1c, 0x1f));
    palette.setColor(QPalette::Dark, QColor(0x12, 0x14, 0x16));
    palette.setColor(QPalette::Shadow, QColor(0x0b, 0x0c, 0x0e));

    // 禁用态三件套：文字、窗口文字、按钮文字都要单独指定。
    palette.setColor(QPalette::Disabled, QPalette::Text, c.textDim);
    palette.setColor(QPalette::Disabled, QPalette::WindowText, c.textDim);
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, c.textDim);
    palette.setColor(QPalette::Disabled, QPalette::Highlight, c.surface);

    app.setPalette(palette);
}

// 读取 :/theme/app.qss（编译进二进制，不依赖外部文件）。
QString loadStyleSheet()
{
    QFile file(QStringLiteral(":/theme/app.qss"));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    return QString::fromUtf8(file.readAll());
}

} // namespace

void apply(QApplication &app)
{
    // ① 锁死绘制引擎，避免跟随 KDE/GNOME 的系统主题漂移。
    app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));

    // ② 调色板兜底原生控件与原生对话框。
    const Colors colors;
    applyPalette(app, colors);

    // ③ QSS 覆盖一切，优先级最高。
    app.setStyleSheet(loadStyleSheet());
}

void setAccentColor(const QColor &accent)
{
    // 只改调色板里的强调角色，其余角色保持 apply() 时的那一套。
    // 为什么不整个重调 applyPalette()：那会把 Window/Base/Text 全部重设一遍，
    // 而运行期这些角色可能已被 MainWindow::applyUiOpacity() 按用户透明度改过
    // （它直接改侧栏/页面底板的 palette）。整体重设会把用户的透明度设置抹掉。
    if (!accent.isValid())
        return;

    QApplication *app = qApp;
    if (!app)
        return;

    QPalette palette = app->palette();
    palette.setColor(QPalette::Highlight, accent);
    // HighlightedText 恒为白色：实测 #7A6CFF 上白字对比 4.9:1，
    // 而换成浅色强调（如琥珀 #FFB454）时黑字才够 —— 这里**不**动态算，
    // 因为工具提示/选中行的文字在深色主题下统一用白，与 QSS 的
    // selection-color: #FFFFFF 一致；要改就两处一起改。
    palette.setColor(QPalette::HighlightedText, QColor(0xff, 0xff, 0xff));
    // 禁用态的强调角色保持"面板色"，与 applyPalette() 同口径。
    palette.setColor(QPalette::Disabled, QPalette::Highlight, QColor(0x16, 0x17, 0x1c));

    app->setPalette(palette);
}

} // namespace Theme
