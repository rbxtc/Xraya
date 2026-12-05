#include "AppLog.h"

#include "Paths.h"
#include "Redact.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTextStream>
#include <QTime>

#include <algorithm>

namespace {

const QRegularExpression &logFilePattern()
{
    static const QRegularExpression re(
        QStringLiteral("^app-(\\d{8})(?:\\.(\\d+))?\\.log$"));
    return re;
}

} // namespace

AppLog::AppLog(QObject *parent)
    : QObject(parent)
{
}

AppLog::~AppLog() = default;

AppLog &AppLog::instance()
{
    static AppLog s_instance;
    return s_instance;
}

QString AppLog::levelTag(Level level)
{
    switch (level) {
    case Level::Debug:
        return QStringLiteral("DEBUG");
    case Level::Info:
        return QStringLiteral("INFO");
    case Level::Warn:
        return QStringLiteral("WARN");
    case Level::Error:
        return QStringLiteral("ERROR");
    }
    return QStringLiteral("INFO");
}

QString AppLog::formatLine(Level level, const QString &message, const QDateTime &when)
{
    return QStringLiteral("[%1] %2 %3")
        .arg(when.toString(QStringLiteral("HH:mm:ss")), levelTag(level), message);
}

QString AppLog::logDir() const
{
    return m_dir.isEmpty() ? Paths::logDir() : m_dir;
}

void AppLog::setLogDir(const QString &dir)
{
    m_dir = dir;
    m_currentBytes = -1;
    m_currentDate = QDate();
    Paths::ensureDir(logDir());
}

bool AppLog::fileLoggingEnabled() const
{
    return m_fileEnabled;
}

void AppLog::setFileLoggingEnabled(bool enabled)
{
    m_fileEnabled = enabled;
}

QString AppLog::filePathFor(const QDate &date) const
{
    return logDir() + QStringLiteral("/app-") + date.toString(QStringLiteral("yyyyMMdd"))
        + QStringLiteral(".log");
}

QString AppLog::currentFilePath() const
{
    return filePathFor(QDate::currentDate());
}

QStringList AppLog::recentLines() const
{
    return m_ring;
}

void AppLog::clear()
{
    m_ring.clear();
}

void AppLog::log(Level level, const QString &message)
{
    const QString safe = Redact::text(message);

    const QDateTime now = QDateTime::currentDateTime();
    const QString line = formatLine(level, safe, now);

    m_ring.append(line);
    while (m_ring.size() > kRingCapacity) {
        m_ring.removeFirst();
    }

    if (m_fileEnabled) {
        const QString dir = logDir();
        Paths::ensureDir(dir);

        const QDate today = now.date();
        if (today != m_currentDate) {
            m_currentDate = today;
            m_currentBytes = -1;
        }

        const QString path = filePathFor(today);
        const QByteArray bytes = (line + QLatin1Char('\n')).toUtf8();

        if (m_currentBytes < 0) {
            const QFileInfo info(path);
            m_currentBytes = info.exists() ? info.size() : 0;
        }
        rotateIfNeeded(bytes.size());

        QFile file(filePathFor(m_currentDate));
        if (file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
            file.write(bytes);
            file.close();
            m_currentBytes += bytes.size();
        }
    }

    emit lineAdded(line);
}

void AppLog::rotateIfNeeded(qint64 incomingBytes)
{
    if (m_currentBytes < 0) {
        return;
    }
    if (m_currentBytes + incomingBytes <= kMaxFileBytes) {
        return;
    }

    const QString dateTag = m_currentDate.toString(QStringLiteral("yyyyMMdd"));
    const QString dir = logDir();

    int maxIndex = -1;
    {
        const QStringList files = QDir(dir).entryList(
            { QStringLiteral("app-%1*.log").arg(dateTag) }, QDir::Files);
        for (const QString &name : files) {
            const auto m = logFilePattern().match(name);
            if (!m.hasMatch() || m.captured(1) != dateTag) {
                continue;
            }
            const int index = m.captured(2).isEmpty() ? 0 : m.captured(2).toInt();
            maxIndex = std::max(maxIndex, index);
        }
    }

    for (int i = maxIndex; i >= 0; --i) {
        const QString from = i == 0
            ? dir + QStringLiteral("/app-%1.log").arg(dateTag)
            : dir + QStringLiteral("/app-%1.%2.log").arg(dateTag).arg(i);
        const QString to = dir + QStringLiteral("/app-%1.%2.log").arg(dateTag).arg(i + 1);
        if (QFileInfo::exists(from)) {
            QFile::remove(to);
            QFile::rename(from, to);
        }
    }

    m_currentBytes = 0;
    pruneOldFiles();
}

void AppLog::pruneOldFiles()
{
    const QString dir = logDir();
    const QStringList files = QDir(dir).entryList({ QStringLiteral("app-*.log") }, QDir::Files);
    if (files.size() <= kMaxFiles) {
        return;
    }

    struct Entry
    {
        QString name;
        QDateTime mtime;
    };
    QList<Entry> entries;
    entries.reserve(files.size());
    for (const QString &name : files) {
        const QFileInfo info(QDir(dir).filePath(name));
        entries.append(Entry{ name, info.lastModified() });
    }
    std::sort(entries.begin(), entries.end(),
              [](const Entry &a, const Entry &b) { return a.mtime < b.mtime; });

    const int excess = entries.size() - kMaxFiles;
    for (int i = 0; i < excess; ++i) {
        QFile::remove(QDir(dir).filePath(entries.at(i).name));
    }
}

void AppLog::debug(const QString &message)
{
    log(Level::Debug, message);
}

void AppLog::info(const QString &message)
{
    log(Level::Info, message);
}

void AppLog::warn(const QString &message)
{
    log(Level::Warn, message);
}

void AppLog::error(const QString &message)
{
    log(Level::Error, message);
}
