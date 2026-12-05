#pragma once

#include <QString>

namespace Paths {

QString dataDir();

QString configDir();

QString profilesFile();  // dataDir()/profiles.json
QString subsFile();      // dataDir()/subscriptions.json
inline QString subscriptionsFile() { return subsFile(); }
QString settingsFile();  // configDir()/settings.json
QString geoCacheFile();  // dataDir()/geo-cache.json
QString geoDbDir();      // dataDir()/geo/
QString autostartFile();

QString configFile();        // dataDir()/config/config.json
QString configBackupFile();  // dataDir()/config/config.json.bak

QString logDir();  // dataDir()/logs/

QString geoipCsvFile();  // dataDir()/geoip/server-country-ipv4.csv

QString runtimeDir();    // dataDir()/runtime/
QString lockFile();
QString corePidFile();

void setOverrideRoot(const QString &root);

QString overrideRoot();

bool ensureDir(const QString &dir);

} // namespace Paths
