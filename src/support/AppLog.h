#pragma once
//
// AppLog —— 应用日志（CONTRACT §9.1、SPEC B9）
//
// 三件事，缺一不可：
//   ① **环形缓冲**：内存里保留最近 N 行，UI 的日志面板直接读它
//      （用户点开日志就能看到刚才发生了什么，不需要去翻文件）。
//   ② **落盘**：logs/app-YYYYMMDD.log，行格式 `[HH:mm:ss] LEVEL 消息`。
//      单文件 ≤5MiB、最多保留 3 份（超出就删最老的），防止长期运行把磁盘写满。
//   ③ **自动脱敏**：所有入口先过 Redact::text()。
//      这一条是硬约束 —— 日志里出现 uuid/密码就是安全事故，
//      而日志是**唯一**会被人随手贴到聊天窗口的产物。所以脱敏放在 AppLog
//      内部做，而不是指望每个调用方都记得调。
//
// 单例的生命周期：进程级。测试里可以 setLogDir() 重定向到临时目录，
// 以及 clear() 清空，避免污染真实用户目录、也便于断言。
//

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

    // 内存环形缓冲的容量。500 行足够 UI 面板展示，也不会占内存。
    static constexpr int kRingCapacity = 500;
    // 单个日志文件上限 5 MiB；超过就换下一份。
    static constexpr qint64 kMaxFileBytes = 5 * 1024 * 1024;
    // 保留份数（含当前正在写的那份）。
    static constexpr int kMaxFiles = 3;

    static AppLog &instance();

    // 写一行。message 会被 Redact::text() 脱敏。
    void log(Level level, const QString &message);
    void debug(const QString &message);
    void info(const QString &message);
    void warn(const QString &message);
    void error(const QString &message);

    // 最近的行（旧 → 新）。UI 首次打开面板时用它一次性填满。
    QStringList recentLines() const;
    // 清空内存缓冲（文件不动）。
    void clear();

    // 日志目录。默认 Paths::logDir()；测试可重定向到临时目录。
    void setLogDir(const QString &dir);
    QString logDir() const;
    // 是否真的写文件。单测里断言缓冲时关掉，避免留下垃圾文件。
    void setFileLoggingEnabled(bool enabled);
    bool fileLoggingEnabled() const;

    // 当前日志文件路径（按日期）。测试用它断言文件数与大小。
    QString currentFilePath() const;

    static QString levelTag(Level level);  // "DEBUG"/"INFO"/"WARN"/"ERROR"
    static QString formatLine(Level level, const QString &message, const QDateTime &when);

signals:
    // 每写一行发一次（已脱敏）。UI 的日志面板连它。
    void lineAdded(const QString &line);

private:
    explicit AppLog(QObject *parent = nullptr);
    ~AppLog() override;

    // 超过 kMaxFileBytes 时轮转：把当前文件改名成 .1/.2，超出的删掉。
    void rotateIfNeeded(qint64 incomingBytes);
    // 只保留最新的 kMaxFiles 份，删多余的最老文件。
    void pruneOldFiles();
    QString filePathFor(const QDate &date) const;

    QString m_dir;
    QStringList m_ring;  // 旧 → 新
    bool m_fileEnabled = true;
    qint64 m_currentBytes = -1;  // -1 = 尚未 stat 过
    QDate m_currentDate;
};
