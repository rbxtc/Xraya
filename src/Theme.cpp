#include "Theme.h"

#include <QApplication>
#include <QColor>
#include <QFile>
#include <QPalette>
#include <QStyleFactory>

namespace Theme {

namespace {

// 整套配色的单一事实来源。改这里，调色板和 QSS 一起变。
struct Colors
{
    QColor window{0x1e, 0x20, 0x24};   // 窗口底色
    QColor surface{0x24, 0x27, 0x2c};  // 卡片/工具栏
    QColor base{0x15, 0x17, 0x1a};     // 输入框/列表底
    QColor text{0xe4, 0xe6, 0xea};     // 主文字
    QColor textDim{0x95, 0x9b, 0xa5};  // 次要文字
    QColor accent{0x3f, 0x8c, 0xf0};   // 强调色
    QColor ok{0x4e, 0xc9, 0x7f};       // 运行中
    QColor warn{0xe0, 0xa1, 0x3a};     // 警告
    QColor danger{0xe5, 0x5c, 0x5c};   // 错误/停止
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

} // namespace Theme
