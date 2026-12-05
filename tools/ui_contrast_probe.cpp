
#include "BottomSheet.h"
#include "MapView.h"

#include <QApplication>
#include <QImage>
#include <QPixmap>
#include <QtMath>
#include <cmath>
#include <cstdio>

namespace {

double relativeLuminance(const QColor &c)
{
    auto chan = [](double v) {
        v /= 255.0;
        return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * chan(c.red()) + 0.7152 * chan(c.green()) + 0.0722 * chan(c.blue());
}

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

    MapView map;
    map.resize(kW, kH);
    const QPixmap mapShot = map.grab();
    const QImage mapImg = mapShot.toImage();

    const QColor oceanTop = mapImg.pixelColor(mapScreenPos(-150.0, 80.0, kW, kH));
    const QColor oceanMid = mapImg.pixelColor(mapScreenPos(-150.0, 0.0, kW, kH));
    const QColor oceanBottom = mapImg.pixelColor(mapScreenPos(-150.0, -80.0, kW, kH));
    const QColor oceanAtExpandedSeam =
        mapImg.pixelColor(QPoint(kW / 2, qRound(kH * 0.12) - 6));
    const QColor oceanAtHalfSeam =
        mapImg.pixelColor(QPoint(kW / 2, qRound(kH * 0.60) - 6));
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

    BottomSheet sheet;
    sheet.resize(kW, 400);
    sheet.applyPanelAlpha(255);
    const QPixmap sheetShot = sheet.grab();
    const QImage sheetImg = sheetShot.toImage();
    const QColor panel = sheetImg.pixelColor(6, sheetImg.height() - 5);

    std::printf("== D1 抽屉（BottomSheet::paintEvent 真实像素）==\n");
    report("sheet panel (6,h-5)", panel);
    std::printf("  抽屉/海洋顶部 对比度      = %.3f:1\n", contrastRatio(panel, oceanTop));
    std::printf("  抽屉/海洋中段 对比度      = %.3f:1\n", contrastRatio(panel, oceanMid));
    std::printf("  抽屉/海洋@Expanded接缝    = %.3f:1   （展开态用户实际看到的比例）\n",
                contrastRatio(panel, oceanAtExpandedSeam));
    std::printf("  抽屉/海洋@Half接缝        = %.3f:1   （半展态用户实际看到的比例）\n",
                contrastRatio(panel, oceanAtHalfSeam));

    std::printf("== 层级（地图 < 顶卡 < 抽屉 < 抽屉内列表）==\n");
    std::printf("  map ocean-top L=%.5f  |  sheet panel L=%.5f  |  land L=%.5f\n",
                relativeLuminance(oceanTop), relativeLuminance(panel),
                relativeLuminance(landSahara));
    std::printf("  （列表凹槽底 rgba(11,12,15,140) 叠在 panel 上 ≈ 更暗一档，见 QSS）\n");
    return 0;
}
