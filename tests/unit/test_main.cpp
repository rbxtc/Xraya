//
// xraya_tests 的唯一入口。
//
// 职责：
//   ① 遍历注册表里的全部测试类，逐个交给 Qt Test 执行；
//   ② 汇总"有几个用例组失败"，据此决定进程退出码（CTest 只看退出码）；
//   ③ fail-closed：若一个用例组都没发现，直接返回非 0 ——
//      避免"测试根本没跑"被误判成"测试全绿"（这类空转绿是本项目明令禁止的）。
//
// 用法：
//   ./build/xraya_tests                 # 跑全部
//   ./build/xraya_tests Parser          # 只跑类名包含 Parser 的用例组
//   ./build/xraya_tests -functions      # 该参数会被当作过滤串，故不推荐；过滤用类名子串
//

#include "test_registry.h"

#include <QCoreApplication>
#include <QString>
#include <QStringList>

#include <QtTest>

#include <cstdio>

int main(int argc, char **argv)
{
    // 用 QCoreApplication 而非 QApplication：
    // 当前这批单测都是无 UI 的纯逻辑（解析 / 配置生成），不需要 QWidget 与显示环境。
    // 一旦将来要测 UI，应在 CMake 里单独建 xraya_gui_tests 目标，而不是把这里改成 QApplication
    // （否则无头 CI 会因连不上 X server 而整体失败）。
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

        // 把类名作为 argv 传进去，Qt Test 打印时就能带上用例组名。
        const int rc = QTest::qExec(suite, QStringList() << entry.name);
        delete suite;

        // rc != 0 表示有失败；rc == 0 覆盖"全过"与"全 skip"两种情况。
        // skip 由用例自身用 QSKIP 显式发起（例如环境里没有 xray 二进制），
        // 属于"未验证"，不算通过也不算失败 —— 汇总里会单独提示未验证数量。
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
