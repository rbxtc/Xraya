#include "test_registry.h"

#include <vector>

namespace XrayaTest {
namespace {

// 函数内静态：规避"静态初始化顺序灾难"。
// 各测试文件的注册器是静态对象，可能在本文件任何静态对象之前构造，
// 用函数内静态可保证注册表在使用时才初始化。
std::vector<Entry> &store()
{
    static std::vector<Entry> s_entries;
    return s_entries;
}

} // namespace

void registerTest(const QString &name, std::function<QObject *()> factory)
{
    store().push_back(Entry{ name, std::move(factory) });
}

const std::vector<Entry> &allTests()
{
    return store();
}

} // namespace XrayaTest
