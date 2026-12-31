#pragma once
//
// Internal interfaces of the controlled root helper xraya-capture-helper.
//
// Only translation units under helper/ include this file; it is NOT part of
// xraya_core (see the root CMakeLists.txt). Rule generation and the IPC schema
// reuse pure functions from src/support/ so GUI and helper see one contract
// (docs/capture-modes.md §2.1 boundary rule 2).

#include "CaptureIpc.h"
#include "CaptureMode.h"
#include "CaptureRules.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTimer>

namespace Helper {

// xray lifecycle budget: -test + readiness must fit well inside
// CaptureMode::kEnableTimeoutMs (30 s), leaving room for pre-cleanup, rule
// application and state persistence within the client timeout.
inline constexpr int kCoreTestTimeoutMs = 8000;
inline constexpr int kCoreReadyTimeoutMs = 10000;
inline constexpr int kCoreTailMaxLines = 20;
inline constexpr int kCoreTailMaxBytes = 4096;

// Unprivileged unit-test seams (never set in production). Tests can inject a
// fake xray executable path, writable config/ruleset paths, an inherited
// listening fd and bypass system port / interface readiness probes.
struct TestingOverrides {
    QString xrayExecutable;
    QString runtimeConfigPath;
    QString rulesetPath;
    bool readyImmediately = false;
    int systemdListenFd = -1;
};
void setTestingOverrides(const TestingOverrides &overrides);
const TestingOverrides &testingOverrides();
void clearTestingOverrides();

// ---- §2.5.1 xrayPath trust validation ----
struct XrayBinary {
    bool ok = false;
    QString canonicalPath;   // realpath result passed to execve
    QString errorCode;       // E-PARAM / E-CORE
    QString message;         // human-readable reason
    quint64 device = 0;      // st_dev (recorded in state file, logs only)
    quint64 inode = 0;       // st_ino (same)
    // Executable fd kept open after all nine checks; execution goes through
    // /proc/self/fd/<fd> to bind the validated inode to execve and prevent
    // post-validation path replacement (TOCTOU).
    int fd = -1;

    XrayBinary() = default;
    ~XrayBinary();
    XrayBinary(const XrayBinary &) = delete;
    XrayBinary &operator=(const XrayBinary &) = delete;
    XrayBinary(XrayBinary &&other) noexcept;
    XrayBinary &operator=(XrayBinary &&other) noexcept;
};

// All nine checks live here; any failure writes nothing, changes no rules and
// starts no process.
XrayBinary validateXrayBinary(const QString &path);

// Peer validation (§2.5): uid/gid/supplementary groups/liveness.
struct PeerIdentity {
    bool ok = false;
    QString errorCode;
    QString message;
    qint32 pid = 0;
    quint32 uid = 0;
    quint32 gid = 0;
};

// fd must be a connected Unix socket; SO_PEERCRED provides authoritative credentials.
PeerIdentity validatePeer(int fd);

// Process liveness check (kill(pid,0)), used for peerPid and helperPid re-checks.
bool processAlive(qint32 pid);

// ---- §6.1 State file ----
struct CaptureState {
    int schemaVersion = 1;
    bool active = false;
    bool dirty = false;
    bool rulesMayExist = true; // Older state files predate the installation marker.
    QString modeKey;        // tun / tproxy / redirect
    int modeValue = 0;
    QString backendKey;     // none / nft / iptables (never "auto")
    int capturePort = 0;
    int mark = CaptureMode::kDefaultMark;
    int tproxyMark = CaptureMode::kDefaultTproxyMark;
    int routeTable = CaptureMode::kDefaultRouteTable;
    QString tunDevice;
    int tunMtu = CaptureMode::kTunMtu;
    QString tunGateway = QStringLiteral("198.18.0.1/15");
    QStringList tunAutoSystemRoutingTable = {QStringLiteral("0.0.0.0/0"),
                                             QStringLiteral("::/0")};
    QString tunOutboundsInterface = QStringLiteral("auto");
    bool tunSystemDnsToGateway = true;
    int socksPort = 10808;
    int httpPort = 10809;
    int apiPort = 10085;
    QStringList excludeCidrs;
    bool redirectRejectQuic = true;
    bool redirectRejectAllUdp = false;
    QStringList objects;
    QString configPath;
    qint32 corePid = 0;
    qint32 helperPid = 0;
    qint64 installedAt = 0;
    QString lastError;
    QString xrayPath;
    quint64 xrayDevice = 0;
    quint64 xrayInode = 0;

    CaptureMode::Options toOptions() const;
    static CaptureState fromOptions(const CaptureMode::Options &options,
                                    CaptureMode::Mode mode,
                                    CaptureMode::Backend backend, int capturePort);
    QJsonObject toJson() const;
    static CaptureState fromJson(const QJsonObject &object);
};

// State file read/write (atomic + 0600 root). Returns false and fills *error on failure.
bool writeStateFile(const QString &path, const CaptureState &state, QString *error);
bool readStateFile(const QString &path, CaptureState *state, QString *error);
bool removeStateFile(const QString &path, QString *error);

// ---- Command execution ----
struct ExecResult {
    bool ok = false;
    int exitCode = -1;
    QString output;   // stdout+stderr excerpt (<= 2 KiB)
    QString error;    // startup/timeout reason
};

// Executes constant argv only: no shell, no string concatenation (§7.4 rule 4).
ExecResult runCommand(const QStringList &argv, int timeoutMs = 10000,
                      const QString &corePath = QString());

// Runs a command list sequentially; ignoreFailure failures are only logged.
// On failure *failedCommand is the failed command line and *output its stderr excerpt.
bool runCommands(const QList<CaptureMode::Command> &commands, QString *failedCommand,
                 QString *output);

// Backend detection (§5.5).
CaptureMode::Backend resolveBackend(CaptureMode::Backend requested);

// Writes ruleset text to a fixed path (0600 root, O_CREAT|O_TRUNC|O_NOFOLLOW).
bool writeRulesetFile(const QString &path, const QString &text, QString *error);

} // namespace Helper

// ---------------------------------------------------------------------------
// CaptureHelper: single-client model + JSON-Lines protocol + rule/process lifecycle
// ---------------------------------------------------------------------------

class CaptureHelper : public QObject
{
    Q_OBJECT

public:
    explicit CaptureHelper(QString socketPath, QString statePath, QObject *parent = nullptr);
    ~CaptureHelper() override;

    // Startup cleanup (§6.2). Returns false when the helper should exit (dual instance).
    bool prepare(QString *error);
    bool listen(QString *error);
    // Exit path: stop the core first, then roll back rules (§2.7 / systemd SIGTERM).
    void shutdownForExit();

    QString socketPath() const { return m_socketPath; }
    QString statePath() const { return m_statePath; }

    // Self-test / cleanup-only modes (used by install scripts).
    static int selfTest();
    int cleanupOnly();

private:
    void acceptClient(QLocalSocket *socket);
    void onReadyRead();
    void onDisconnected();
    void onHeartbeatTimeout();
    void onIdleTimeout();

    void handleLine(const QByteArray &line);
    void handleHello(const QJsonObject &request, quint64 id);
    void handleEnable(const QJsonObject &request, quint64 id);
    void handleDisable(quint64 id);
    void handleCleanup(quint64 id);
    void handleStatus(quint64 id);
    void handlePing(quint64 id);
    void handleBye(quint64 id);

    void send(const QJsonObject &frame);
    void sendError(quint64 id, const QString &code, const QString &message,
                   const QString &detail = QString());
    void sendEvent(const QString &event, const QJsonObject &payload = {});

    // Lifecycle
    bool stopCore(QString *error);
    bool rollback(QString *error);
    bool cleanupResidualObjects(QString *error, bool *cleaned = nullptr,
                                bool allowStatelessNftProbe = true);
    void cleanupStatelessResiduals(QStringList *failures, bool *didWork);
    bool applyRules(CaptureMode::Mode mode, const CaptureMode::Options &options,
                    CaptureMode::Backend backend, QString *errorCode, QString *error);
    bool startCore(const CaptureMode::Options &options, const QJsonObject &config,
                   QString *errorCode, QString *error);
    bool waitCoreReady(const CaptureMode::Options &options, int timeoutMs);

    // Real-time xray stdout/stderr streaming (merged channels) and crash tail.
    void drainCoreOutput();
    void flushCorePartialLine();
    void appendCoreLogLine(const QString &line);
    QString coreTailText() const;
    QString runtimeConfigPath() const;

    // Single-shot peer heartbeat watchdog helpers.
    void refreshHeartbeat();
    void pauseHeartbeat();
    void resumeHeartbeat();

    bool saveState(const Helper::CaptureState &state, QString *error);
    bool clearState(QString *error = nullptr);

    void rejectPeer(const QString &code, const QString &message);

    QString m_socketPath;
    QString m_statePath;
    QString m_rulesetPath;
    QString m_configPath;

    QLocalServer *m_server = nullptr;
    QLocalSocket *m_client = nullptr;
    QByteArray m_buffer;
    class QSocketNotifier *m_activatedListener = nullptr;

    QProcess *m_core = nullptr;
    QTimer *m_heartbeat = nullptr;
    QTimer *m_idle = nullptr;
    QByteArray m_coreStdoutBuffer;
    QStringList m_coreTail;
    int m_coreTailBytes = 0;
    bool m_heartbeatPaused = false;

    Helper::PeerIdentity m_peer;
    bool m_peerValidated = false;

    Helper::CaptureState m_state;
    bool m_stateValid = false;

    CaptureMode::Mode m_mode = CaptureMode::Mode::LocalOnly;
    CaptureMode::Backend m_backend = CaptureMode::Backend::None;
    CaptureMode::Options m_options;
    int m_capturePort = 0;
    bool m_busy = false;
    int m_xrayFd = -1;
    bool m_rollingBack = false;
    bool m_shuttingDown = false;
    bool m_dualInstance = false;
};
