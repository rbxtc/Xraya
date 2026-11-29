#pragma once

// Xraya 预编译头（PCH）。
//
// 为什么需要：src/ 下每个编译单元几乎都会拖进 QString / QVector / QWidget /
// QPainter 这几组重头文件；不带 PCH 时每个 .cpp 都要重新解析一遍，Qt 6 的
// 模板与 moc 头尤其耗时。把这些稳定不变的 Qt 伞形头放进 PCH，ccache 的
// 首次命中之后，每个编译单元只需要加载一次预处理后的二进制状态。
//
// 为什么是伞形头（<QtCore/QtCore> 等）而不是逐个列头文件：
//   · 逐个列会漏（新增一个 QJsonObject 就得多改一次 CMake 且不易发现）；
//   · 伞形头本身在 Qt 内部就是按模块组织的，解析成本已由 PCH 摊薄；
//   · 本文件只在**构建**期生效，不参与代码语义，也不会被业务代码 include。
//
// ⚠️ 约束：PCH 里的头文件必须对所有使用它的编译单元都合法（当前只有
// xraya_core 使用它）；不要在这里放任何依赖 XRAYA_VERSION 或业务宏的头。
// 若将来某个源文件定义了 QT_NO_KEYWORDS 之类的全局宏，需要同时改这里，
// 否则 GCC 会因 PCH 宏状态不一致而报 "PCH file was compiled with different
// flags"。
#include <QtCore/QtCore>
#include <QtGui/QtGui>
#include <QtWidgets/QtWidgets>
