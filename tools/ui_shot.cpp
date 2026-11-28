// ============================================================================
// ui_shot.cpp —— 主界面离屏抓图（**不属于主工程**）
//
// 用途：给「F1 面板浮不起来 / F2 地图看不见陆地」留一份可肉眼对比的证据。
// 只抓 MapView + BottomSheet 组合（MapPane 的最小复刻），不依赖 MainWindow ——
// 因为这里要验证的正是这两个自绘层的颜色，不是上层布局。
//
// 跑法：
//   cp tools/ui_shot.cpp /tmp/uishot/main.cpp
//   cp src/MapView.* src/BottomSheet.* /tmp/uishot/
//   （CMakeLists 同 ui_contrast_probe，加 Qt6::Widgets + world.json 资源）
//   QT_QPA_PLATFORM=offscreen /tmp/uishot/build/shot /tmp/out.png
// ============================================================================

#include "BottomSheet.h"
#include "MapView.h"

#include <QApplication>
#include <QImage>
#include <QPainter>
#include <QPixmap>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);

    const QString outPath = argc > 1 ? QString::fromLocal8Bit(argv[1])
                                     : QStringLiteral("/tmp/ui-shot.png");

    constexpr int kW = 1280;
    constexpr int kH = 800;

    // 底下：地图铺满
    MapView map;
    map.resize(kW, kH);

    // 上面：抽屉浮在底部（半展 40%，与用户日常看到的一致）
    BottomSheet sheet(&map);
    sheet.resize(kW, qRound(kH * 0.40));
    sheet.move(0, kH - sheet.height());
    sheet.applyPanelAlpha(255);

    // 抓图：先抓地图，再把抽屉合成上去 —— 与 MapPane 的真实叠放等价
    // （MapPane 里抽屉是地图的子控件 + raise()，构图顺序相同）。
    QPixmap canvas(map.grab());
    {
        QPainter p(&canvas);
        p.drawPixmap(0, sheet.y(), sheet.grab());
    }
    canvas.save(outPath);
    std::printf("saved %s (%dx%d)\n", qPrintable(outPath), canvas.width(), canvas.height());
    return 0;
}
