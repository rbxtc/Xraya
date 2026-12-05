#pragma once
//
// Application log ring buffer with optional file output.

#include <QDate>
#include <QDateTime>
#include <QObject>
#include <QString>
#include <QStringList>

class AppLog : public QObject
{
    Q_OBJECT

public:
    enum class Level { Debug, Info, Warn, Error };
    Q_ENUM(Level)

    static constexpr int kRingCapacity = 500;
    static constexpr qint64 kMaxFileBytes = 5 * 1024 * 1024;
    static constexpr int kMaxFiles = 3;

    static AppLog &instance();

    void log(Level level, const QString &message);
    void debug(const QString &message);
    void info(const QString &message);
    void warn(const QString &message);
    void error(const QString &message);

    QStringList recentLines() const;
    void clear();

    void setLogDir(const QString &dir);
    QString logDir() const;
    void setFileLoggingEnabled(bool enabled);
    bool fileLoggingEnabled() const;

    QString currentFilePath() const;

    static QString levelTag(Level level);  // "DEBUG"/"INFO"/"WARN"/"ERROR"
    static QString formatLine(Level level, const QString &message, const QDateTime &when);

signals:
    void lineAdded(const QString &line);

private:
    explicit AppLog(QObject *parent = nullptr);
    ~AppLog() override;

    void rotateIfNeeded(qint64 incomingBytes);
    void pruneOldFiles();
    QString filePathFor(const QDate &date) const;

    QString m_dir;
    QStringList m_ring;
    bool m_fileEnabled = true;
    qint64 m_currentBytes = -1;
    QDate m_currentDate;
};
