// ============================================================================
// verify_icons.cpp —— 图标渲染验证（**不属于主工程**）
//
// 位置说明：本文件在 tools/ 下，而 CMakeLists.txt 只 GLOB_RECURSE `src/*.cpp`，
// 所以它**不会**被编进 xraya / xraya_tests，不影响零警告门禁。
//
// 用途：把 resources/icons/*.svg 逐个交给 QSvgRenderer 渲染成 24×24 PNG，
// 并统计非透明像素数 —— 证明图标是「合法 SVG 且不是空白」。
//
// 为什么需要这个验证：手写 SVG 最容易犯两种错，且都无法靠 review 看出来：
//   ① 路径语法错 → Qt 静默判无效（isValid()==false）
//   ② 坐标超出 viewBox → 画到可视区外，渲染结果空白
// 只有真渲染才发现得了。
//
// ---------------------------------------------------------------------------
// 跑法（本会话没有 shell，请有 shell 的角色执行）：
//
//   mkdir -p /tmp/iconverify
//   cp tools/verify_icons.cpp /tmp/iconverify/main.cpp
//   cat > /tmp/iconverify/CMakeLists.txt <<'EOF'
//   cmake_minimum_required(VERSION 3.24)
//   project(v LANGUAGES CXX)
//   set(CMAKE_CXX_STANDARD 20)
//   find_package(Qt6 REQUIRED COMPONENTS Core Gui Svg)
//   qt_standard_project_setup()
//   qt_add_executable(v main.cpp)
//   target_link_libraries(v PRIVATE Qt6::Core Qt6::Gui Qt6::Svg)
//   EOF
//   cmake -S /tmp/iconverify -B /tmp/iconverify/build -G Ninja
//   cmake --build /tmp/iconverify/build
//   QT_QPA_PLATFORM=offscreen /tmp/iconverify/build/v
//
// 期望：每个图标一行 [ OK ]，最后「结果：全部通过，失败 0 个」，退出码 0。
// 副产物 PNG 落在 /tmp/icon-verify/，可直接查看。
//
// 注意：这里链接 Qt6::Svg 是为了用 QSvgRenderer 的 C++ API。
// 主程序**不需要**这条链接 —— QIcon(":/icons/x.svg") 走的是运行时
// imageformats 插件（libqsvg.so），不产生链接依赖。
// ============================================================================

#include <QColor>          // qAlpha / qGray（PixelStats 用）
#include <QDir>
#include <QFileInfo>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QRgb>
#include <QSvgRenderer>
#include <QTextStream>

// stdout 来自 <cstdio>；QTextStream 的头并不保证把它带进来，
// 因此显式包含，避免"某个 Qt 版本能编、另一个编不过"。
#include <cstdio>

namespace {

// 统计一张图里 alpha > 0 的像素数量，以及这些像素的平均灰度。
// 平均灰度用来判断 currentColor 被解析成了什么颜色（0 = 纯黑）。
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
    // 无头环境：QImage + QPainter 需要 GUI 模块初始化，走 offscreen 最省事。
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);

    // Qt 默认会把 qDebug/qWarning 写到 stderr；这里只关心自己的报告，
    // 所以 QTextStream 直接绑到 stdout（见下）。
    QTextStream out(stdout);

    // 图标源目录：优先相对当前工作目录（在项目根目录跑）；
    // 找不到就沿可执行文件路径往上找仓库根。
    // 这里**不写死绝对路径**：公开仓库里的 /mnt/data/Xraya 对别人是无效值，
    // 而且会把某个人的本机目录结构带进源码里。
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

        // ① 合法性：解析失败 → isValid() == false
        if (!renderer.isValid()) {
            out << "  [FAIL] " << name << "  QSvgRenderer 判定无效（XML 或路径语法错误）\n";
            ++failures;
            continue;
        }

        // ② 渲染成应用内的实际尺寸 24×24
        QImage image(24, 24, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        {
            QPainter painter(&image);
            painter.setRenderHint(QPainter::Antialiasing, true);
            // currentColor 在 QSvgRenderer 里通常解析为黑色；
            // 我们只关心「有没有画出东西」。颜色由 MainWindow 的
            // makeThemedIcon() 用 CompositionMode_SourceIn 统一染，故此处不处理。
            renderer.render(&painter);
        }

        const PixelStats stats = analyze(image);

        // ③ 非空白：阈值 20。一个 stroke-width=2 的图标即使在 24×24 下
        //    也应有 60+ 像素；低于 20 基本可判定"只画出一两个点"= 坐标算错了。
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
