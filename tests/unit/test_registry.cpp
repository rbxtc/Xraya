#include "test_registry.h"

#include <vector>

namespace XrayaTest {
namespace {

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
