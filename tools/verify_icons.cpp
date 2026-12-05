
#include <QColor>
#include <QDir>
#include <QFileInfo>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QRgb>
#include <QSvgRenderer>
#include <QTextStream>

#include <cstdio>

namespace {

struct PixelStats
{
    int opaque = 0;
    int averageGray = -1;
};

PixelStats analyze(const QImage &image)
{
    PixelStats stats;
    qint64 graySum = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QRgb pixel = image.pixel(x, y);
            if (qAlpha(pixel) > 0) {
                ++stats.opaque;
                graySum += qGray(pixel);
            }
        }
    }
    if (stats.opaque > 0)
        stats.averageGray = int(graySum / stats.opaque);
    return stats;
}

} // namespace

int main(int argc, char *argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);

    QTextStream out(stdout);

    QString iconDir = QStringLiteral("resources/icons");
    if (!QDir(iconDir).exists()) {
        QDir probe = QCoreApplication::applicationDirPath();
        for (int depth = 0; depth < 6 && !QDir(probe.filePath(QStringLiteral("resources/icons"))).exists(); ++depth) {
            if (!probe.cdUp()) {
                break;
            }
        }
        const QString candidate = probe.filePath(QStringLiteral("resources/icons"));
        if (QDir(candidate).exists())
            iconDir = candidate;
    }

    const QString outDir = QStringLiteral("/tmp/icon-verify");
    QDir().mkpath(outDir);

    const QStringList files = QDir(iconDir).entryList({QStringLiteral("*.svg")},
                                                      QDir::Files, QDir::Name);
    out << "图标目录：" << iconDir << "\n";
    out << "SVG 数量：" << files.size() << "\n";

    if (files.isEmpty()) {
        out << "结果：目录里没有 SVG，无法验证（失败）\n";
        return 1;
    }

    int failures = 0;

    for (const QString &name : files) {
        const QString path = iconDir + QLatin1Char('/') + name;
        QSvgRenderer renderer(path);

        if (!renderer.isValid()) {
            out << "  [FAIL] " << name << "  QSvgRenderer 判定无效（XML 或路径语法错误）\n";
            ++failures;
            continue;
        }

        QImage image(24, 24, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        {
            QPainter painter(&image);
            painter.setRenderHint(QPainter::Antialiasing, true);
            renderer.render(&painter);
        }

        const PixelStats stats = analyze(image);

        const bool ok = stats.opaque > 20;
        out << (ok ? "  [ OK ] " : "  [FAIL] ") << name
            << "  已绘制像素=" << stats.opaque << "/576"
            << "  平均灰度=" << stats.averageGray
            << "  viewBox=" << renderer.defaultSize().width()
            << "x" << renderer.defaultSize().height()
            << "\n";
        if (!ok)
            ++failures;

        image.save(outDir + QLatin1Char('/') + QFileInfo(name).completeBaseName()
                   + QStringLiteral(".png"));
    }

    out << "结果：" << (failures == 0 ? QStringLiteral("全部通过") : QStringLiteral("有失败"))
        << "，失败 " << failures << " 个\n";
    out << "PNG 输出目录：" << outDir << "\n";

    return failures == 0 ? 0 : 1;
}
