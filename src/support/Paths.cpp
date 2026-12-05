#include "Paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

namespace {

QString &overrideRootRef()
{
    static QString s_root;
    return s_root;
}

bool makePrivateDir(const QString &dir)
{
    if (dir.isEmpty()) {
        return false;
    }
    if (!QDir().mkpath(dir)) {
        return QFileInfo::exists(dir) && QFileInfo(dir).isDir();
    }
    return QFile::setPermissions(dir,
                                 QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                     | QFileDevice::ExeOwner);
}

} // namespace

namespace Paths {

QString overrideRoot()
{
    return overrideRootRef();
}

void setOverrideRoot(const QString &root)
{
    overrideRootRef() = root;
}

QString dataDir()
{
    const QString root = overrideRootRef();
    if (!root.isEmpty()) {
        const QString dir = root + QStringLiteral("/data");
        makePrivateDir(dir);
        return dir;
    }

    const QByteArray env = qgetenv("XRAYA_DATA_DIR");
    if (!env.isEmpty()) {
        const QString dir = QString::fromLocal8Bit(env);
        makePrivateDir(dir);
        return dir;
    }

    const QString dir =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    makePrivateDir(dir);
    return dir;
}

QString configDir()
{
    const QString root = overrideRootRef();
    if (!root.isEmpty()) {
        const QString dir = root + QStringLiteral("/config");
        makePrivateDir(dir);
        return dir;
    }

    const QByteArray env = qgetenv("XRAYA_DATA_DIR");
    if (!env.isEmpty()) {
        const QString dir = QString::fromLocal8Bit(env);
        makePrivateDir(dir);
        return dir;
    }

    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    makePrivateDir(dir);
    return dir;
}

QString profilesFile()
{
    return dataDir() + QStringLiteral("/profiles.json");
}

QString subsFile()
{
    return dataDir() + QStringLiteral("/subscriptions.json");
}

QString settingsFile()
{
    return configDir() + QStringLiteral("/settings.json");
}

QString geoCacheFile()
{
    return dataDir() + QStringLiteral("/geo-cache.json");
}

QString geoDbDir()
{
    const QString dir = dataDir() + QStringLiteral("/geo");
    makePrivateDir(dir);
    return dir;
}

QString configFile()
{
    const QString dir = dataDir() + QStringLiteral("/config");
    makePrivateDir(dir);
    return dir + QStringLiteral("/config.json");
}

QString configBackupFile()
{
    return configFile() + QStringLiteral(".bak");
}

QString logDir()
{
    const QString dir = dataDir() + QStringLiteral("/logs");
    makePrivateDir(dir);
    return dir;
}

QString geoipCsvFile()
{
    const QString dir = dataDir() + QStringLiteral("/geoip");
    makePrivateDir(dir);
    return dir + QStringLiteral("/server-country-ipv4.csv");
}

QString autostartFile()
{
    QString dir;
    if (overrideRoot().isEmpty()) {
        dir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
              + QStringLiteral("/autostart");
    } else {
        dir = configDir() + QStringLiteral("/autostart");
    }
    QDir().mkpath(dir);
    return dir + QStringLiteral("/xraya.desktop");
}

QString runtimeDir()
{
    const QString dir = dataDir() + QStringLiteral("/runtime");
    makePrivateDir(dir);
    return dir;
}

QString lockFile()
{
    return runtimeDir() + QStringLiteral("/xraya.lock");
}

QString corePidFile()
{
    return runtimeDir() + QStringLiteral("/xray.pid");
}

bool ensureDir(const QString &dir)
{
    return makePrivateDir(dir);
}

} // namespace Paths
