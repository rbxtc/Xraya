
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

    MapView map;
    map.resize(kW, kH);

    BottomSheet sheet(&map);
    sheet.resize(kW, qRound(kH * 0.40));
    sheet.move(0, kH - sheet.height());
    sheet.applyPanelAlpha(255);

    QPixmap canvas(map.grab());
    {
        QPainter p(&canvas);
        p.drawPixmap(0, sheet.y(), sheet.grab());
    }
    canvas.save(outPath);
    std::printf("saved %s (%dx%d)\n", qPrintable(outPath), canvas.width(), canvas.height());
    return 0;
}
