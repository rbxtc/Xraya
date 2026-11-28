// ============================================================================
// ui_contrast_probe.cpp —— 面板/地图层次**取色实测**（**不属于主工程**）
//
// 位置说明：本文件在 tools/ 下，而 CMakeLists.txt 只 GLOB_RECURSE `src/*.cpp`，
// 所以它**不会**被编进 xraya / xraya_tests，不影响零警告门禁。
//
// 它验证什么（UI-STYLE.md D1 / D2 的量化结论）：
//   D1 抽屉底板 vs 地图海洋 —— 改前实测 1.02~1.07:1（人眼阈值 1.25:1）
//      注：UI-STYLE.md 记的是「1.09:1（对海洋最顶端）」。实测更低，因为海洋是竖直
//      渐变、抽屉贴底，真正相邻的是接缝处（更暗）的海洋 —— 见 main() 里逐档取点。
//   D2 陆地填充 vs 海洋中段 —— 改前实测 1.08:1（规格记 1.11:1）
// 这两个数字不能靠算，必须从**真实渲染出来的像素**取 —— 因为抽屉底板带
// uiOpacity 的 alpha 混合、地图整层还叠了 painter.setOpacity，纸面推算容易偏。
//
// ---------------------------------------------------------------------------
// 跑法（离屏，不需要 X server）：
//
//   rm -rf /tmp/uiprobe && mkdir -p /tmp/uiprobe
//   cp tools/ui_contrast_probe.cpp /tmp/uiprobe/main.cpp
//   cp src/MapView.cpp src/MapView.h src/BottomSheet.cpp src/BottomSheet.h /tmp/uiprobe/
//   cp resources/map/world.json /tmp/uiprobe/
//   cat > /tmp/uiprobe/CMakeLists.txt <<'EOF'
//   cmake_minimum_required(VERSION 3.24)
//   project(uiprobe LANGUAGES CXX)
//   set(CMAKE_CXX_STANDARD 20)
//   find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
//   qt_standard_project_setup()
//   qt_add_executable(probe main.cpp MapView.cpp BottomSheet.cpp)
//   target_include_directories(probe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
//   qt_add_resources(probe "probe_res" PREFIX "/"
//                    FILES map/world.json)
//   target_link_libraries(probe PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)
//   EOF
//   cmake -S /tmp/uiprobe -B /tmp/uiprobe/build -G Ninja && cmake --build /tmp/uiprobe/build
//   QT_QPA_PLATFORM=offscreen /tmp/uiprobe/build/probe
//
// 输出：每个采样点一行「hex + 相对亮度 L + 与基准色的 WCAG 对比度」，最后两行结论。
// ============================================================================

#include "BottomSheet.h"
#include "MapView.h"

#include <QApplication>
#include <QImage>
#include <QPixmap>
#include <QtMath>
#include <cmath>
#include <cstdio>

namespace {

// WCAG 2.1 相对亮度：先把 sRGB 分量线性化，再按 0.2126/0.7152/0.0722 加权。
double relativeLuminance(const QColor &c)
{
    auto chan = [](double v) {
        v /= 255.0;
        return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * chan(c.red()) + 0.7152 * chan(c.green()) + 0.0722 * chan(c.blue());
}

// WCAG 对比度：(L1 + 0.05) / (L2 + 0.05)，L1 为较亮者。
double contrastRatio(const QColor &a, const QColor &b)
{
    const double la = relativeLuminance(a);
    const double lb = relativeLuminance(b);
    return (qMax(la, lb) + 0.05) / (qMin(la, lb) + 0.05);
}

void report(const char *label, const QColor &c)
{
    std::printf("  %-26s %s  L=%.5f\n", label,
                qPrintable(c.name(QColor::HexRgb).toUpper()), relativeLuminance(c));
}

// MapView 的 project()+toScreen() 在 zoom=1、pan=0 时的等价换算：
//   x = (lon+180)/360 * W
//   y = (0.5 - mercator/(2*maxMercator)) * H
QPoint mapScreenPos(double lon, double lat, int w, int h)
{
    constexpr double kMaxLatitude = 85.0;
    const double x = (lon + 180.0) / 360.0;
    const double rad = qDegreesToRadians(lat);
    const double mercator = qLn(qTan(M_PI / 4.0 + rad / 2.0));
    const double maxMercator = qLn(qTan(M_PI / 4.0 + qDegreesToRadians(kMaxLatitude) / 2.0));
    const double y = 0.5 - mercator / (2.0 * maxMercator);
    return QPoint(qRound(x * w), qRound(y * h));
}

} // namespace

int main(int argc, char **argv)
{
    QApplication app(argc, argv);

    constexpr int kW = 1280;
    constexpr int kH = 800;

    // ---------------- D2：地图（陆地 vs 海洋）----------------
    MapView map;
    map.resize(kW, kH);
    const QPixmap mapShot = map.grab();
    const QImage mapImg = mapShot.toImage();

    // 海洋：太平洋（无陆地）取多个纬度，覆盖抽屉会遮挡的那一段
    const QColor oceanTop = mapImg.pixelColor(mapScreenPos(-150.0, 80.0, kW, kH));
    const QColor oceanMid = mapImg.pixelColor(mapScreenPos(-150.0, 0.0, kW, kH));
    const QColor oceanBottom = mapImg.pixelColor(mapScreenPos(-150.0, -80.0, kW, kH));
    // ★ 抽屉真实遮挡的位置：Collapsed 96px / Half 40% / Expanded 88%，
    //   三者叠起来覆盖屏幕底部 88%，所以"抽屉和地图的接缝"最常发生在
    //   屏幕纵向 12%（Expanded 顶边）与 60%（Half 顶边）附近。
    //   只拿海洋最顶端的 #0D1421 去比是**对自己有利**的取法 —— 海洋是竖直渐变，
    //   越往下越暗，抽屉贴底，接缝处的海洋其实更暗，对比度也更高。
    //   下面两个点就取在这两处接缝的**上方一条线**（海洋侧）。
    const QColor oceanAtExpandedSeam =
        mapImg.pixelColor(QPoint(kW / 2, qRound(kH * 0.12) - 6));
    const QColor oceanAtHalfSeam =
        mapImg.pixelColor(QPoint(kW / 2, qRound(kH * 0.60) - 6));
    // 陆地：撒哈拉 / 西伯利亚 / 澳大利亚中部（都在大块陆地内部，远离海岸线）
    const QColor landSahara = mapImg.pixelColor(mapScreenPos(15.0, 22.0, kW, kH));
    const QColor landSiberia = mapImg.pixelColor(mapScreenPos(100.0, 62.0, kW, kH));
    const QColor landAustralia = mapImg.pixelColor(mapScreenPos(134.0, -25.0, kW, kH));

    std::printf("== D2 地图（MapView::paintEvent 真实像素）==\n");
    report("ocean top (-150,80)", oceanTop);
    report("ocean mid (-150,0)", oceanMid);
    report("ocean bottom (-150,-80)", oceanBottom);
    report("ocean at Expanded seam", oceanAtExpandedSeam);
    report("ocean at Half seam", oceanAtHalfSeam);
    report("land Sahara (15,22)", landSahara);
    report("land Siberia (100,62)", landSiberia);
    report("land Australia (134,-25)", landAustralia);
    std::printf("  陆地/海洋中段 对比度      = %.3f:1   （目标 >= 1.45，人眼阈值 1.30）\n",
                contrastRatio(landSahara, oceanMid));
    std::printf("  陆地/海洋顶部 对比度      = %.3f:1\n", contrastRatio(landSahara, oceanTop));

    // ---------------- D1：抽屉底板 vs 地图海洋 ----------------
    BottomSheet sheet;
    sheet.resize(kW, 400);
    sheet.applyPanelAlpha(255);   // uiOpacity = 100% 的情形（alpha 由 MainWindow 灌入）
    const QPixmap sheetShot = sheet.grab();
    const QImage sheetImg = sheetShot.toImage();
    // 取点：(6, 395) —— 在圆角内、在 root 内容 margins(16,26,16,10) 之外，纯底板
    const QColor panel = sheetImg.pixelColor(6, sheetImg.height() - 5);

    std::printf("== D1 抽屉（BottomSheet::paintEvent 真实像素）==\n");
    report("sheet panel (6,h-5)", panel);
    // ★ 三档接缝各算一次：Collapsed 96px 时抽屉顶边在 h-96，那里正对海洋中下部；
    //   Expanded 88% 时顶边在 12% 高度处。**逐档算**才是用户真正看到的比例，
    //   只报"海洋最顶端"那一个数会高估对比度（海洋渐变越往下越暗 → 对比度越高）。
    std::printf("  抽屉/海洋顶部 对比度      = %.3f:1\n", contrastRatio(panel, oceanTop));
    std::printf("  抽屉/海洋中段 对比度      = %.3f:1\n", contrastRatio(panel, oceanMid));
    std::printf("  抽屉/海洋@Expanded接缝    = %.3f:1   （展开态用户实际看到的比例）\n",
                contrastRatio(panel, oceanAtExpandedSeam));
    std::printf("  抽屉/海洋@Half接缝        = %.3f:1   （半展态用户实际看到的比例）\n",
                contrastRatio(panel, oceanAtHalfSeam));

    // ---------------- 层级总表 ----------------
    std::printf("== 层级（地图 < 顶卡 < 抽屉 < 抽屉内列表）==\n");
    std::printf("  map ocean-top L=%.5f  |  sheet panel L=%.5f  |  land L=%.5f\n",
                relativeLuminance(oceanTop), relativeLuminance(panel),
                relativeLuminance(landSahara));
    std::printf("  （列表凹槽底 rgba(11,12,15,140) 叠在 panel 上 ≈ 更暗一档，见 QSS）\n");
    return 0;
}
