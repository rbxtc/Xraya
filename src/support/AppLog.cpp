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

// 日志文件名的模式：app-YYYYMMDD.log 与轮转后的 app-YYYYMMDD.N.log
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
    // 函数内静态：既保证线程安全的首次初始化，也规避静态初始化顺序问题。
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
    // 行格式：[HH:mm:ss] LEVEL 消息（契约逐字）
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
    m_currentBytes = -1;  // 换了目录，下次写之前重新 stat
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
    // ① 自动脱敏。放在最前面：后面的缓冲、信号、文件都只接触脱敏后的文本，
    //    不存在"某条路径忘了调 Redact"的可能。
    const QString safe = Redact::text(message);

    const QDateTime now = QDateTime::currentDateTime();
    const QString line = formatLine(level, safe, now);

    // ② 环形缓冲
    m_ring.append(line);
    while (m_ring.size() > kRingCapacity) {
        m_ring.removeFirst();
    }

    // ③ 落盘
    if (m_fileEnabled) {
        const QString dir = logDir();
        Paths::ensureDir(dir);

        const QDate today = now.date();
        if (today != m_currentDate) {
            // 跨天：换成新日期的文件（旧的留着，由 pruneOldFiles 控总量）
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
        // 写文件失败要**静默**：日志系统自身故障绝不能反过来把程序弄崩，
        // 也不能递归调用 error()（那样会无限循环）。内存缓冲里仍有这一行。
    }

    // ④ 通知 UI（已脱敏）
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

    // 轮转：app-YYYYMMDD.log → app-YYYYMMDD.1.log → app-YYYYMMDD.2.log …
    // 从大到小改名，避免覆盖。
    const QString dateTag = m_currentDate.toString(QStringLiteral("yyyyMMdd"));
    const QString dir = logDir();

    // 找出该日期已有的最大序号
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

    // 倒序改名：.N → .N+1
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

    // 按修改时间排序（旧 → 新），删掉最老的若干份，只留 kMaxFiles。
    // 用 mtime 而不是文件名：跨天后文件名序号会重复，mtime 才是真实先后。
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
