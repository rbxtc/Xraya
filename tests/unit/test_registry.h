#pragma once
//
// 极简测试注册表（Xraya 测试骨架专用，不依赖任何第三方库）
//
// 为什么需要它，而不是每个文件自己写 QTEST_MAIN：
//   构建契约要求"一个可执行目标 xraya_tests 跑完全部单测"，但 Qt Test 的
//   QTEST_GUILESS_MAIN 每个 .cpp 只能有一个 main。若每个文件各带 main，
//   它们就无法链接进同一个可执行文件。
//   所以：test_main.cpp 提供唯一的 main，各测试文件用下面的宏把
//   "测试类 → 工厂函数"登记进注册表，由 main 逐个 QTest::qExec。
//
// 注意：该机制要求测试源文件被**直接编进可执行文件**（而不是先打成静态库），
//       否则静态初始化器可能被链接器丢弃。当前 CMake 正是直接编入，符合要求。
//
// 用法（每个测试文件末尾）：
//     class FooTest : public QObject { Q_OBJECT ... };
//     XRAYA_REGISTER_TEST(FooTest)
//     #include "foo_test.moc"
//

#include <QObject>
#include <QString>

#include <functional>
#include <vector>

namespace XrayaTest {

struct Entry
{
    QString name;                        // 测试类名，用于过滤与展示
    std::function<QObject *()> factory;  // 每次创建一个新实例（互不污染）
};

void registerTest(const QString &name, std::function<QObject *()> factory);
const std::vector<Entry> &allTests();

} // namespace XrayaTest

// 登记一个 QObject 派生的测试类。放在文件作用域（匿名命名空间内），
// 依赖静态初始化在 main() 之前执行完毕。
#define XRAYA_REGISTER_TEST(ClassName)                                          \
    namespace                                                                   \
    {                                                                           \
    struct ClassName##Registrar                                                 \
    {                                                                           \
        ClassName##Registrar()                                                  \
        {                                                                       \
            XrayaTest::registerTest(QStringLiteral(#ClassName),                 \
                                    []() -> QObject * { return new ClassName(); }); \
        }                                                                       \
    };                                                                          \
    const ClassName##Registrar s_registrar_##ClassName;                         \
    }
