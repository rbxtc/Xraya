#pragma once

class QApplication;
class QColor;
class QString;

// 集中管理 Xraya 的视觉主题：Fusion 样式引擎 + 深色调色板 + QSS 样式表。
//
// 三者分工：
//   QStyle    —— 决定控件"怎么画"（几何、边框、动画），Fusion 用来抹平各平台差异
//   QPalette  —— 决定"用什么色"，作为 QSS 没覆盖到的地方的兜底
//   QSS       —— 最高优先级，真正决定成品外观
namespace Theme {

// 必须在创建任何 QWidget 之前调用。
void apply(QApplication &app);

// 用户换强调色时**必须**跟着调这个（除了换 QSS 之外）。
//
// 为什么需要它（实测，2026-11-28）：
//   强调色目前是 MainWindow::setAccentColor() 用「QSS 字符串替换」实现的。
//   那条路径只改 `qApp->setStyleSheet()`，**完全不动 QPalette**。
//   于是凡是 QSS 没覆盖到的绘制都会一直用 apply() 时的旧强调色：
//     · 原生/Qt 自绘的文件选择对话框里的选中行；
//     · 任何 QSS 通用选择器没命中的 QAbstractItemView；
//   用户把强调色改成天青后，这些地方仍然是紫的 —— 就是"配色没改干净"。
//
// 调用方：MainWindow::setAccentColor()（界面逻辑，属 @前端）。
// 本函数只负责把调色板的 Highlight 换掉，不做 QSS 替换 —— 那是界面层的职责。
void setAccentColor(const QColor &accent);

} // namespace Theme
