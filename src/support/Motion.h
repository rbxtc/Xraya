#pragma once
//
// Shared animation and easing helpers.

#include <QGuiApplication>
#include <QString>
#include <QtGlobal>

namespace Motion {

inline bool enabled()
{
    static const bool value =
        !qEnvironmentVariableIsSet("XRAYA_REDUCED_MOTION")
        && (qEnvironmentVariableIsSet("XRAYA_FORCE_MOTION")
            || QGuiApplication::platformName() != QLatin1String("offscreen"));
    return value;
}

inline int duration(int ms)
{
    return enabled() ? ms : 0;
}

} // namespace Motion
