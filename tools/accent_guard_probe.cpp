
#include <QColor>
#include <QRegularExpression>
#include <QString>
#include <cstdio>

namespace {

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

    check(!stillViolet(out), "十进制 rgba(122,108,255,*) 已全部替换（自检正则不命中）");
    check(out.contains(QStringLiteral("rgba(47, 191, 113, 41)")), "带空格变体已替换且 alpha=41 保留");
    check(out.contains(QStringLiteral("rgba(47, 191, 113, 230)")), "带空格变体已替换且 alpha=230 保留");
    check(out.contains(QStringLiteral("rgba(47,191,113,66)")), "无空格变体已替换且 alpha=66 保留");
    check(out.contains(QStringLiteral("rgba(47,191,113,61)")), "无空格变体已替换且 alpha=61 保留");
    check(out.contains(QStringLiteral("rgb(47,191,113)")), "无 alpha 的 rgb() 变体已替换");

    check(stillViolet(oldQss), "自检正则对未替换的旧 QSS 能命中（护栏不是聋子）");

    std::printf("\n--- 替换后片段 ---\n%s\n", qPrintable(out));
    std::printf("\n结果：%s（失败 %d 项）\n", g_fail == 0 ? "全部通过" : "有失败", g_fail);
    return g_fail == 0 ? 0 : 1;
}
