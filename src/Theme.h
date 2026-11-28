#pragma once

class QApplication;

// 集中管理 Xraya 的视觉主题：Fusion 样式引擎 + 深色调色板 + QSS 样式表。
//
// 三者分工：
//   QStyle    —— 决定控件"怎么画"（几何、边框、动画），Fusion 用来抹平各平台差异
//   QPalette  —— 决定"用什么色"，作为 QSS 没覆盖到的地方的兜底
//   QSS       —— 最高优先级，真正决定成品外观
namespace Theme {

// 必须在创建任何 QWidget 之前调用。
void apply(QApplication &app);

} // namespace Theme
