// ============================================================================
// accent_guard_probe.cpp —— 验证 F11 换色护栏（**不属于主工程**）
//
// 为什么必须实测而不能只读代码：
//   F11 的核心是"字符串替换能不能命中十进制写法"。这件事**只能**用真实 QSS
//   文本来验证 —— 一个空格之差就零命中，而那正是原 bug 的成因。
//
// 本探针把 MainWindow::setAccentColor() 里的替换算法**逐字复制**过来，
// 对三段构造的 QSS 文本跑一遍，断言：
//   ① 十六进制 #7A6CFF / #8E83FF / #6555F0 全部被替换；
//   ② rgba(122, 108, 255, x)（带空格）被替换，且 **alpha 原样保留**；
//   ③ rgba(122,108,255,x)（无空格）被替换；
//   ④ rgb(122,108,255)（无 alpha）被替换；
//   ⑤ 残留自检正则对"未替换的紫罗兰"能命中、对"已替换"不命中。
//
// 跑法：
//   cp tools/accent_guard_probe.cpp /tmp/agp/main.cpp
//   （CMakeLists 只需 Qt6::Core）
// ============================================================================

#include <QColor>
#include <QRegularExpression>
#include <QString>
#include <cstdio>

namespace {

// 与 MainWindow::setAccentColor() 中**完全一致**的替换逻辑（保持逐字同步）。
QString applyAccent(QString sheet, const QString &hex)
{
    const QColor base(hex);
    const QString hover = base.lighter(112).name();
    const QString active = base.darker(116).name();

    sheet.replace(QStringLiteral("#7A6CFF"), hex, Qt::CaseInsensitive);
    sheet.replace(QStringLiteral("#8E83FF"), hover, Qt::CaseInsensitive);
    sheet.replace(QStringLiteral("#6555F0"), active, Qt::CaseInsensitive);

    const QColor accent = base;
    const QString decCore = QStringLiteral("%1, %2, %3")
                                .arg(accent.red()).arg(accent.green()).arg(accent.blue());
    const QString decCoreCompact = QStringLiteral("%1,%2,%3")
                                       .arg(accent.red()).arg(accent.green()).arg(accent.blue());
    for (const QString &prefix : {QStringLiteral("rgba(122, 108, 255"),
                                  QStringLiteral("rgba(122,108,255"),
                                  QStringLiteral("rgb(122, 108, 255"),
                                  QStringLiteral("rgb(122,108,255")}) {
        // 判据：前缀里出现过 ", " 就是松散形式（不能用 contains("122,")，
        // 带空格的 "rgba(122, 108, 255" 也含 "122,"，会误判成紧凑型）。
        const bool compact = !prefix.contains(QStringLiteral(", "));
        const QString fn = prefix.startsWith(QStringLiteral("rgba")) ? QStringLiteral("rgba")
                                                                    : QStringLiteral("rgb");
        sheet.replace(prefix,
                      QStringLiteral("%1(%2").arg(fn, compact ? decCoreCompact : decCore),
                      Qt::CaseInsensitive);
    }
    return sheet;
}

bool stillViolet(const QString &sheet)
{
    static const QRegularExpression re(
        QStringLiteral("rgba?\\(\\s*122\\s*,\\s*108\\s*,\\s*255"),
        QRegularExpression::CaseInsensitiveOption);
    return re.match(sheet).hasMatch();
}

int g_fail = 0;
void check(bool ok, const char *what)
{
    std::printf("  [%s] %s\n", ok ? " OK " : "FAIL", what);
    if (!ok)
        ++g_fail;
}

} // namespace

int main()
{
    // 模拟旧 QSS：七处十进制漏点 + 三档十六进制实色
    const QString oldQss = QStringLiteral(
        "#primaryButton { border: 1px solid #7A6CFF; }\n"
        "#x { background: qlineargradient(x1:0,y1:0,x2:1,y2:1,"
        "stop:0 #8E83FF, stop:1 #6555F0); }\n"
        "QListWidget::item:selected { background: rgba(122, 108, 255, 41); }\n"
        "QLineEdit:focus { border: 1px solid rgba(122, 108, 255, 230); }\n"
        "QPlainTextEdit { selection-background-color: rgba(122,108,255,66); }\n"
        "QComboBox { selection-background-color: rgba(122,108,255,61); }\n"
        "QSlider::handle { background: rgb(122,108,255); }\n");

    const QString green = QStringLiteral("#2FBF71");
    const QColor g(green);

    std::printf("== 换色到翠绿 %s ==\n", qPrintable(green));
    const QString out = applyAccent(oldQss, green);

    check(!out.contains(QStringLiteral("#7A6CFF")), "#7A6CFF 已替换");
    check(!out.contains(QStringLiteral("#8E83FF")), "#8E83FF 已替换");
    check(!out.contains(QStringLiteral("#6555F0")), "#6555F0 已替换");
    check(out.contains(green), "主色十六进制已写入");

    // 十进制：带空格 / 无空格都要命中，且 alpha 必须原样保留
    check(!stillViolet(out), "十进制 rgba(122,108,255,*) 已全部替换（自检正则不命中）");
    check(out.contains(QStringLiteral("rgba(47, 191, 113, 41)")), "带空格变体已替换且 alpha=41 保留");
    check(out.contains(QStringLiteral("rgba(47, 191, 113, 230)")), "带空格变体已替换且 alpha=230 保留");
    check(out.contains(QStringLiteral("rgba(47,191,113,66)")), "无空格变体已替换且 alpha=66 保留");
    check(out.contains(QStringLiteral("rgba(47,191,113,61)")), "无空格变体已替换且 alpha=61 保留");
    check(out.contains(QStringLiteral("rgb(47,191,113)")), "无 alpha 的 rgb() 变体已替换");

    // 反向验证：自检正则必须能抓到"未替换"的紫罗兰（否则护栏是聋的）
    check(stillViolet(oldQss), "自检正则对未替换的旧 QSS 能命中（护栏不是聋子）");

    std::printf("\n--- 替换后片段 ---\n%s\n", qPrintable(out));
    std::printf("\n结果：%s（失败 %d 项）\n", g_fail == 0 ? "全部通过" : "有失败", g_fail);
    return g_fail == 0 ? 0 : 1;
}
