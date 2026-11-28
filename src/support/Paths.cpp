#include "Paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

namespace {

// 测试重定向根目录。函数内静态，规避静态初始化顺序问题。
QString &overrideRootRef()
{
    static QString s_root;
    return s_root;
}

// 创建目录（含父目录）并设 0700。
bool makePrivateDir(const QString &dir)
{
    if (dir.isEmpty()) {
        return false;
    }
    if (!QDir().mkpath(dir)) {
        // mkpath 在目录已存在时返回 true；走到这里说明真的建不出来
        // （父目录只读、磁盘满、路径被普通文件占了……）。
        return QFileInfo::exists(dir) && QFileInfo(dir).isDir();
    }
    // mkpath 会用当前 umask 建目录，可能是 0755 —— 数据目录里有订阅凭据，
    // 必须显式收紧到 0700。已存在的旧目录也一并补正（不做则老用户升级后仍是宽权限）。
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
    // ① 单测重定向优先
    const QString root = overrideRootRef();
    if (!root.isEmpty()) {
        const QString dir = root + QStringLiteral("/data");
        makePrivateDir(dir);
        return dir;
    }

    // ② qa 自动化隔离：XRAYA_DATA_DIR 覆盖（CONTRACT §9.1 硬要求）
    const QByteArray env = qgetenv("XRAYA_DATA_DIR");
    if (!env.isEmpty()) {
        const QString dir = QString::fromLocal8Bit(env);
        makePrivateDir(dir);
        return dir;
    }

    // ③ 默认：~/.local/share/Xraya（Linux）
    //    writableLocation 在 AppDataLocation 下**不会**自动创建目录，必须自己 mkpath。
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
        // 环境变量覆盖时，配置也放进同一个隔离根，避免"数据在临时目录、配置在真实家目录"
        // 这种半隔离状态（qa 的用例会互相污染）。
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
