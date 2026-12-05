#include "Autostart.h"

#include "Paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

namespace {

constexpr const char *kDesktopFileName = "xraya.desktop";

QString quoteExec(const QString &path)
{
    const bool needsQuote = path.contains(QLatin1Char(' ')) || path.contains(QLatin1Char('\t'))
                            || path.contains(QLatin1Char('"')) || path.contains(QLatin1Char('\''))
                            || path.contains(QLatin1Char('\\')) || path.contains(QLatin1Char('$'))
                            || path.contains(QLatin1Char('`'));
    if (!needsQuote)
        return path;
    QString escaped = path;
    escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    escaped.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    escaped.replace(QLatin1Char('`'), QStringLiteral("\\`"));
    escaped.replace(QLatin1Char('$'), QStringLiteral("\\$"));
    return QStringLiteral("\"%1\"").arg(escaped);
}

} // namespace

namespace Autostart {

QString autostartDir()
{
    return QFileInfo(Paths::autostartFile()).absolutePath();
}

QString desktopEntryPathIn(const QString &dir)
{
    return dir + QLatin1Char('/') + QLatin1String(kDesktopFileName);
}

QString desktopFilePath()
{
    return Paths::autostartFile();
}

QString desktopEntryFor(const QString &execPath)
{
    return QStringLiteral(
               "[Desktop Entry]\n"
               "Type=Application\n"
               "Name=Xraya\n"
               "Comment=Xray 桌面客户端\n"
               "Exec=%1\n"
               "Terminal=false\n"
               "X-GNOME-Autostart-enabled=true\n"
               "Categories=Network;\n")
        .arg(quoteExec(execPath));
}

bool isEnabledIn(const QString &dir)
{
    return QFile::exists(desktopEntryPathIn(dir));
}

bool setEnabledIn(const QString &dir, bool enabled, const QString &execPath, QString *error)
{
    if (!enabled) {
        const QString path = desktopEntryPathIn(dir);
        if (!QFile::exists(path))
            return true;
        if (!QFile::remove(path)) {
            if (error)
                *error = QStringLiteral("无法删除 %1").arg(path);
            return false;
        }
        return true;
    }

    if (execPath.trimmed().isEmpty()) {
        if (error)
            *error = QStringLiteral("无法确定应用可执行文件路径，开机自启未写入。");
        return false;
    }
    if (!QDir().mkpath(dir)) {
        if (error)
            *error = QStringLiteral("无法创建目录 %1").arg(dir);
        return false;
    }

    QSaveFile file(desktopEntryPathIn(dir));
    if (!file.open(QIODevice::WriteOnly)) {
        if (error)
            *error = QStringLiteral("无法写入自启文件：%1").arg(file.errorString());
        return false;
    }
    file.write(desktopEntryFor(execPath).toUtf8());
    if (!file.commit()) {
        if (error)
            *error = QStringLiteral("自启文件保存失败：%1").arg(file.errorString());
        return false;
    }
    return true;
}

bool isEnabled()
{
    return isEnabledIn(autostartDir());
}

bool setEnabled(bool enabled, const QString &execPath, QString *error)
{
    return setEnabledIn(autostartDir(), enabled, execPath, error);
}

} // namespace Autostart
