
#include "test_registry.h"

#include <QCoreApplication>
#include <QString>
#include <QStringList>

#include <QtTest>

#include <cstdio>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);

    const QStringList args = QCoreApplication::arguments();
    const QString filter = args.size() > 1 ? args.at(1) : QString();

    const auto &tests = XrayaTest::allTests();
    if (tests.empty()) {
        std::fprintf(stderr,
                     "[xraya_tests] 致命：未发现任何用例组。\n"
                     "  可能原因：测试源文件没有被编进 xraya_tests 目标，\n"
                     "  或静态注册器被链接器丢弃（测试 .cpp 必须直接编入可执行文件）。\n");
        return 2;
    }

    int suiteCount = 0;
    int failedSuites = 0;
    QStringList failedNames;

    for (const auto &entry : tests) {
        if (!filter.isEmpty() && !entry.name.contains(filter, Qt::CaseInsensitive)) {
            continue;
        }

        ++suiteCount;
        std::fprintf(stderr, "\n==================== 用例组：%s ====================\n",
                     qPrintable(entry.name));

        QObject *suite = entry.factory();
        if (suite == nullptr) {
            std::fprintf(stderr, "[xraya_tests] %s 工厂返回空指针，记为失败\n",
                         qPrintable(entry.name));
            ++failedSuites;
            failedNames << entry.name + QStringLiteral("(工厂为空)");
            continue;
        }

        const int rc = QTest::qExec(suite, QStringList() << entry.name);
        delete suite;

        if (rc != 0) {
            ++failedSuites;
            failedNames << entry.name;
        }
    }

    if (suiteCount == 0) {
        std::fprintf(stderr, "[xraya_tests] 致命：过滤串 \"%s\" 没有匹配到任何用例组。\n",
                     qPrintable(filter));
        return 2;
    }

    std::fprintf(stderr, "\n==================== 汇总 ====================\n");
    std::fprintf(stderr, "用例组：执行 %d 个，失败 %d 个\n", suiteCount, failedSuites);
    if (!failedNames.isEmpty()) {
        std::fprintf(stderr, "失败清单：\n");
        for (const QString &name : failedNames) {
            std::fprintf(stderr, "  - %s\n", qPrintable(name));
        }
    }
    std::fprintf(stderr, "提示：SKIP 表示该项未真正验证（例如缺 xray 二进制或数据文件），\n"
                         "      不等同于通过，请对照 tests/README.md 的「已跳过项」一节。\n");

    return failedSuites == 0 ? 0 : 1;
}
