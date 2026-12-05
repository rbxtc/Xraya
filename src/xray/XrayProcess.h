#pragma once
//
// xray-core subprocess lifecycle, readiness detection and log capture.

#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QString>

class QLockFile;
class QTcpSocket;
class QTimer;

// Owns the xray-core child process. Exactly one instance is expected per
// application; a lock file prevents concurrent launches.
class XrayProcess : public QObject
{
    Q_OBJECT

public:
    enum class State { Idle, Starting, Running, Stopping, Failed };
    Q_ENUM(State)

    static constexpr int kTestTimeoutMs = 8000;
    static constexpr int kReadyTimeoutMs = 10000;
    static constexpr int kTerminateWaitMs = 2000;
    static constexpr int kKillWaitMs = 1000;
    static constexpr int kOrphanWaitMs = 1000;

    explicit XrayProcess(QObject *parent = nullptr);
    ~XrayProcess() override;

    // Validates the configuration with `-test`, launches the core and waits
    // until the SOCKS inbound is accepting connections.
    void start(const QString &corePath, const QJsonObject &config);

    // Port used for readiness probing before the config is parsed.
    void setSocksPortHint(int port);

    // Graceful stop with a SIGTERM timeout followed by SIGKILL.
    void stop();

    // Blocking teardown used during application exit.
    void shutdownForExit();

    State state() const { return m_state; }
    bool isRunning() const;
    int processId() const;

    QString lastErrorCode() const { return m_lastErrorCode; }
    QString lastErrorDetail() const { return m_lastErrorDetail; }

    static QString translateCoreMessage(const QString &rawOutput, bool realityContext,
                                        bool hysteriaContext);

    static QString stateName(State s);

signals:
    void stateChanged(State s);
    void logLine(const QString &line);
    void errorOccurred(const QString &message, const QString &code);
    void started();
    void stopped(int exitCode);
    void ready();

private:
    bool acquireSingleInstanceLock();
    void releaseSingleInstanceLock();
    void reapOrphanCore();
    bool validateCorePath(const QString &corePath);
    bool persistConfig(const QJsonObject &config);
    void runConfigTest();
    void launchCore();
    void startReadyTimer();
    void probeSocksPort();
    void checkStartedKeyword();
    void checkReady();

    void onFinished(int exitCode, QProcess::ExitStatus status);
    void emitOutputLines(const QString &text, const QString &prefix, bool collect);
    void appendDiagnosticText(const QString &line, bool isTestPhase);
    void fail(const QString &code, const QString &detail);
    void setState(State s);

    void writePidFile(qint64 pid);
    void removePidFile();
    int socksPortFromConfig(const QJsonObject &config) const;
    void teardownProcessesSilently();

    QProcess *m_proc = nullptr;
    QProcess *m_testProc = nullptr;
    QLockFile *m_lock = nullptr;
    QTimer *m_readyTimer = nullptr;
    QTimer *m_probeTimer = nullptr;
    QTcpSocket *m_probeSocket = nullptr;

    State m_state = State::Idle;
    QString m_corePath;
    QString m_configPath;
    QJsonObject m_config;
    QString m_partial;
    QString m_lastCoreOutput;
    QString m_lastLogLine;
    int m_logLineCounter = 0;
    QString m_collectedTestOutput;
    int m_socksPortHint = 0;
    int m_socksPort = 0;
    int m_lastExitCode = 0;
    QString m_lastErrorCode;
    QString m_lastErrorDetail;
    bool m_stopRequested = false;
    bool m_realityContext = false;
    bool m_hysteriaContext = false;
};
