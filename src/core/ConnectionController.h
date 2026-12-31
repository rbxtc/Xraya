#pragma once
//
// Connection state machine: validates a profile, builds and persists the core
// configuration, starts either the local XrayProcess (mode 0/1) or the
// privileged CaptureMode helper (mode 2/3/4), probes the tunnel and reports
// state transitions.

#include "Profile.h"
#include "Settings.h"

#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>

class XrayProcess;
class CaptureMode;
class QTimer;
class TunnelProbe;

class ConnectionController : public QObject
{
    Q_OBJECT

public:
    // Connected means local readiness, tunnel probing and the optional
    // pre-connect gate all succeeded.
    enum class State { Disconnected, Connecting, Connected, Disconnecting, Failed };
    Q_ENUM(State)

    using PreConnectGate = std::function<bool(QString *errorMessage)>;

    explicit ConnectionController(QObject *parent = nullptr);
    ~ConnectionController() override;

    // Asynchronous. Returns while still Connecting in the normal case; the
    // final outcome is reported through stateChanged(). Invalid arguments or
    // a busy state fail immediately with errorOccurred().
    void connect(const Profile &p, const Settings &s);

    // Idempotent. Calling it while disconnected is a no-op.
    void disconnect();

    // Called on application shutdown; guarantees that no core process, no
    // capture rule and no lock file is left behind when it returns.
    void shutdownForExit();

    // Optional pre-connect system proxy gate, invoked after the tunnel probe
    // succeeds and before Connected is reported.
    void setPreConnectGate(PreConnectGate gate);

    // Application start: asks the helper to roll back rules left over from a
    // crashed session. Purely asynchronous (docs/capture-modes.md section 6.3).
    void cleanupCaptureResidualAsync();

    State state() const { return m_state; }
    // Effective local ports, which may differ from the configured values when
    // the preferred ports are occupied.
    int socksPort() const { return m_socksPort; }
    int httpPort() const { return m_httpPort; }
    // PID of the running core, or 0 when no core process is alive.
    int processId() const;

    // Capture mode actually used by this connection (0..4). When disconnected,
    // returns the value from Settings.
    int captureMode() const;
    // Effective transparent proxy port; always 0 for TUN and modes 0/1.
    int capturePort() const;
    // Helper-managed capture state (always Disconnected in local-only mode).
    int captureState() const;
    int captureBackend() const;
    // Single instance owned by this class for tray and status rendering.
    CaptureMode *captureModeController() const { return m_capture; }

    QString lastErrorCode() const { return m_lastErrorCode; }
    QString lastErrorDetail() const { return m_lastErrorDetail; }

    // Shutdown evidence for the owning UI. True when capture rollback could
    // not be confirmed and rules may still be installed.
    bool hasDirtyCaptureState() const { return m_rollbackFailed; }
    QString exitCaptureWarning() const { return m_exitCaptureWarning; }

    // Profile used by the current connection; UI selection changes do not
    // affect an established tunnel.
    QString activeProfileId() const { return m_activeProfile.id; }
    const Profile &activeProfile() const { return m_activeProfile; }
    int activeRoutingMode() const { return m_activeRoutingMode; }

    static QString stateName(State s);

signals:
    void stateChanged(State s);
    void logLine(const QString &line);
    // Emitted once for terminal failures with a stable error code and a
    // user-readable description.
    void errorOccurred(const QString &message, const QString &code);
    // Emitted when an outbound failure is observed while Connecting or Connected
    // (rate-limited).
    void outboundIssue(const QString &message);
    // Emitted during shutdownForExit when capture rollback could not be
    // confirmed; the message explains what may remain installed.
    void captureResidualStateRetained(const QString &message);
    void localPortsChanged(int socksPort, int httpPort);
    // Effective transparent proxy port changes (0 for modes 0/1).
    void capturePortChanged(int capturePort);

private slots:
    void onCoreStateChanged(int state);
    void onCoreReady();
    void onCoreStopped(int exitCode);
    void onCoreError(const QString &message, const QString &code);
    void onCoreLog(const QString &line);

    void onTunnelProbeFinished(int rttMs, int httpStatus);
    void onTunnelProbeFailed(const QString &reason);

    void onCaptureEnableFinished(quint64 requestId, int mode, int errorCode,
                                 const QString &message);
    void onCaptureDisableFinished(quint64 requestId, int errorCode, const QString &message);
    void onCaptureCoreReady(int capturePort);
    void onCaptureCoreExited(int exitCode);
    void onCaptureHelperUnavailable(const QString &reason);
    void onCaptureLog(const QString &line);
    void onCaptureStateChanged(int state);
    void onCaptureCleanupFinished(quint64 requestId, bool cleaned, int errorCode,
                                  const QString &message);
    void onCaptureTimeout();

private:
    void bindLifecycleSignals();
    void setState(State s);
    void fail(const QString &code, const QString &detail,
              const QString &logDetail = QString());
    void adoptCoreFailure(const QString &detail, const QString &code);
    void appendLog(const QString &line);
    bool persistConfigFile(const QJsonObject &config);

    // Connection flow: clean previous capture first, then start the target.
    void prepareTarget();
    void startTarget();
    void finishDisconnect();
    void armCaptureTimer(int timeoutMs);
    void stopCaptureTimer();
    void rollbackAfterFailure();
    void cleanupAfterReadinessFailure();
    void maybeStartTunnelProbe();
    void abortTunnelProbe();
    void maybeReportOutboundIssue(const QString &line);
    static QString captureErrorCodeString(int errorCode);

    XrayProcess *m_core = nullptr;
    CaptureMode *m_capture = nullptr;
    TunnelProbe *m_tunnelProbe = nullptr;
    QTimer *m_captureTimer = nullptr;

    State m_state = State::Disconnected;
    PreConnectGate m_preConnectGate;
    Profile m_activeProfile;
    int m_activeRoutingMode = 0;
    int m_socksPort = 0;
    int m_httpPort = 0;
    int m_apiPort = 0;
    QString m_lastErrorCode;
    QString m_lastErrorDetail;
    QString m_lastConnectingOutboundIssue;
    bool m_shutdownStarted = false;
    QString m_exitCaptureWarning;
    bool m_configWritten = false;

    // Target configuration for this connection.
    int m_captureMode = Settings::kCaptureModeLocalOnly;
    int m_capturePort = 0;
    bool m_redirectRejectAllUdp = false;
    QStringList m_captureExcludeCidrs;
    QString m_corePath;
    QJsonObject m_pendingConfig;

    // Snapshot of tunnel probe settings at connect time.
    QString m_probeUrl;
    int m_probePort = 0;
    QString m_probeToken;
    int m_probeTimeoutMs = 6000;
    bool m_probeStarted = false;
    bool m_probeInFlight = false;

    // Asynchronous capture bookkeeping.
    bool m_captureEnabled = false;         // helper confirmed capture active
    bool m_captureReady = false;           // coreReady event received
    bool m_enableInFlight = false;
    bool m_disableInFlight = false;
    bool m_pendingDisableAfterEnable = false;  // disconnect while enable in flight
    bool m_pendingStartAfterDisable = false;   // mode switch waiting for rollback
    // Previous rollback failed and rules may remain.
    bool m_rollbackFailed = false;
    // Helper may have installed rules (used to distinguish missing-helper failures).
    bool m_captureMayHaveRules = false;

    // Last capture log line and outbound issue rate limiting.
    QString m_captureTail;
    QElapsedTimer m_outboundIssueTimer;
};
