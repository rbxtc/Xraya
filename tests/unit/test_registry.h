#pragma once

#include <QObject>
#include <QString>

#include <functional>
#include <vector>

// Minimal self-registering test registry. Test translation units must be
// linked directly into the test executable; static registrars inside a static
// library may be discarded by the linker.
namespace XrayaTest {

struct Entry
{
    QString name;
    std::function<QObject *()> factory;
};

void registerTest(const QString &name, std::function<QObject *()> factory);
const std::vector<Entry> &allTests();

} // namespace XrayaTest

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
