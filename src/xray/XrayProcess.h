#pragma once
//
// xray-core subprocess lifecycle, readiness detection and log capture.

#include <QByteArray>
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

    // Validates the configuration with `-test`, launches the core asynchronously
    // and waits until both local SOCKS and HTTP inbounds accept connections.
    void start(const QString &corePath, const QJsonObject &config);

    // Fallback SOCKS port when the configuration does not provide one.
    void setSocksPortHint(int port);

    // Test-only timeout override for readiness checks.
    void setReadyTimeoutMsForTesting(int timeoutMs);

    // Graceful stop with a SIGTERM timeout followed by SIGKILL.
    void stop();

    // Blocking teardown used during application exit.
    void shutdownForExit();

    State state() const { return m_state; }
    bool isRunning() const;
    int processId() const;

    QString lastErrorCode() const { return m_lastErrorCode; }
    QString lastErrorDetail() const { return m_lastErrorDetail; }

    // Returns the first directory containing both geoip.dat and geosite.dat.
    // Searches XRAY_LOCATION_ASSET, the application data directory, the core
    // directory and standard system asset locations. The capture helper can
    // reuse this result in its allowlisted child environment.
    static QString geoAssetDirectory(const QString &corePath = QString());

    // Scans every outbound so global-direct routing (which places freedom
    // first) still selects the correct error-context translation.
    static void detectCoreContext(const QJsonObject &config, bool *reality,
                                  bool *hysteria);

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

    void parseInboundPorts(const QJsonObject &config);
    void runConfigTest();
    void launchCore();

    void onTestFinished(QProcess *process, quint64 generation, int exitCode,
                        QProcess::ExitStatus status);
    void onTestTimeout(quint64 generation);
    void onCoreStarted(QProcess *process, quint64 generation);
    void onCoreError(QProcess *process, quint64 generation, QProcess::ProcessError error);
    void onCoreFinished(QProcess *process, quint64 generation, int exitCode,
                        QProcess::ExitStatus status);
    void onReadyTimeout();

    void probePorts();
    void handleProbeSocketResult(bool socks, bool connected, quint64 cycleId);
    void finishProbeCycle(bool success);
    void abortProbeCycle();
    void clearProbeSockets();
    void checkReady();

    void stopRuntimeTimers();
    void stopAllTimers();
    void emitOutputBytes(const QByteArray &bytes, const QString &prefix, bool collect);
    void emitOutputLine(const QString &line, const QString &prefix, bool collect);
    void flushPartialBytes(const QString &prefix, bool collect);
    void appendDiagnosticText(const QString &line, bool isTestPhase);
    void drainOutput(QProcess *process, const QString &prefix, bool collect);

    void fail(const QString &code, const QString &detail,
              const QString &logDetail = QString());
    void setState(State s);
    void destroyProcess(QProcess *&process, bool graceful);
    void teardownProcessesSilently();

    void writePidFile(qint64 pid);
    void removePidFile();

    QProcess *m_proc = nullptr;
    QProcess *m_testProc = nullptr;
    QLockFile *m_lock = nullptr;
    QTimer *m_readyTimer = nullptr;
    QTimer *m_probeTimer = nullptr;
    QTimer *m_probeCycleTimer = nullptr;
    QTimer *m_testTimer = nullptr;
    QTcpSocket *m_socksProbeSocket = nullptr;
    QTcpSocket *m_httpProbeSocket = nullptr;

    State m_state = State::Idle;
    QString m_corePath;
    QString m_configPath;
    QJsonObject m_config;
    QByteArray m_partialBytes;
    QString m_lastCoreOutput;
    QString m_collectedTestOutput;
    QString m_lastErrorCode;
    QString m_lastErrorDetail;

    int m_testTimeoutMs = kTestTimeoutMs;
    int m_readyTimeoutMs = kReadyTimeoutMs;
    int m_probeIntervalMs = 120;
    int m_probeCycleTimeoutMs = 600;
    int m_requiredProbeSuccesses = 2;
    int m_consecutiveProbeSuccesses = 0;
    int m_socksPortHint = 0;
    int m_socksPort = 0;
    int m_httpPort = 0;
    int m_apiPort = 0;
    int m_lastExitCode = 0;
    quint64 m_probeCycleId = 0;
    quint64 m_generation = 0;

    bool m_stopRequested = false;
    bool m_probeCycleInFlight = false;
    bool m_probeSocksOk = false;
    bool m_probeHttpOk = false;
    bool m_realityContext = false;
    bool m_hysteriaContext = false;
};
