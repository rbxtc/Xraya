#pragma once

#include <QString>

namespace Autostart {

QString autostartDir();
QString desktopFilePath();

QString desktopEntryFor(const QString &execPath);

QString desktopEntryPathIn(const QString &dir);
bool isEnabledIn(const QString &dir);
bool setEnabledIn(const QString &dir, bool enabled, const QString &execPath, QString *error);

bool isEnabled();
bool setEnabled(bool enabled, const QString &execPath, QString *error = nullptr);

} // namespace Autostart
