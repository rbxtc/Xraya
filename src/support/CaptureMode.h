#pragma once
//
// Public contract for capture modes (CaptureMode).
//
// Design constraints (update docs/capture-modes.md and get captain approval
// before changing signatures):
//   1. Rule generation is pure: it only produces argv / nft text, never
//      executes, so unit tests and the helper can reuse it.
//   2. Execution happens only in the root helper xraya-captured (Unix socket
//      JSON IPC); the GUI never elevates privileges.
//   3. Capability probing must return immediately: only stat/findExecutable,
//      never spawn processes or wait on sockets.
//   4. All lifecycle operations are asynchronous: enableAsync/disableAsync/
//      cleanupResidualAsync only send requests and report results via signals,
//      never blocking the GUI thread.
//   5. Failures must roll back: no enable failure path may leave residual
//      rules behind (see §1.3).

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QtGlobal>

class CaptureMode : public QObject
{
    Q_OBJECT

public:
    // Same values as BuildOptions::captureMode and settings.json:captureMode.
    enum Mode {
        LocalOnly   = 0,  // Off: local socks/http inbounds only
        SystemProxy = 1,  // System proxy: generated xray config matches LocalOnly
        Tun         = 2,  // TUN device: routing and DNS handled by xray autoRoute
        Tproxy      = 3,  // TPROXY: transparent TCP+UDP proxy, needs policy routing
        Redirect    = 4,  // REDIRECT: transparent TCP-only proxy, no policy routing
    };
    Q_ENUM(Mode)

    // State machine (§1.2).
    enum class State { Disconnected, Preparing, Active, Stopping, Failed };
    Q_ENUM(State)

    // Stable error codes: never throws, never returns magic strings.
    enum class ErrorCode {
        None = 0,
        UnsupportedPlatform,   // Not Linux
        HelperMissing,         // xraya-captured not installed or socket missing
        HelperUnavailable,     // socket exists but connect/handshake failed
        PeerRejected,          // Peer rejected or socket access denied (wheel/permissions)
        ProtocolError,         // Invalid protocol version or frame
        Busy,                  // Another client or in-flight request
        InvalidMode,           // Mode out of range
        InvalidPort,           // capturePort outside 1..65535
        PortConflict,          // capturePort conflicts with socks/http/api
        InvalidOptions,        // Invalid mark/tproxyMark/routeTable/CIDR/tunDevice
        ToolMissing,           // Neither nft nor iptables is available
        RulesRejected,         // Rule precheck failed (nft -c / iptables-restore --test)
        ApplyFailed,           // Failed to apply rules or policy routing
        CoreFailed,            // xray config check failed or startup/readiness timeout
        Timeout,               // IPC timeout or heartbeat loss
        RollbackFailed,        // Rollback failed, residue remains (state file dirty)
        StateFailed,           // State file read/write failed
        Denied,                // Polkit denied during installation
        Internal,              // Other
    };
    Q_ENUM(ErrorCode)

    // Rule backend (§5.5). Auto appears only in requests; state/probe results
    // are only None / Nftables / Iptables (Auto is never persisted).
    enum class Backend { Auto = 0, None = 1, Nftables = 2, Iptables = 3 };
    Q_ENUM(Backend)

    // Best-effort, nonblocking kernel capability evidence gathered from procfs/sysfs.
    enum class KernelSupport { Unknown = 0, Available = 1, Missing = 2 };
    Q_ENUM(KernelSupport)

    // Best-effort AF_UNIX listener evidence gathered from /proc/net/unix.
    enum class ListenerState { Unknown = 0, Listening = 1, NotListening = 2 };
    Q_ENUM(ListenerState)

    // One rule command. ignoreFailure is for idempotent steps like deleting
    // objects that do not exist.
    struct Command {
        QStringList argv;
        bool ignoreFailure = false;
    };

    // Capability probe result (instant, cacheable, safe on the UI thread).
    struct Capabilities {
        bool linuxPlatform = false;
        bool helperInstalled = false;   // Binary exists
        bool helperSocket = false;      // /run/xraya/capture.sock is a socket node
        bool helperSocketAccessDenied = false;
        ListenerState helperListener = ListenerState::Unknown;
        bool tunDevice = false;         // /dev/net/tun exists
        bool nft = false;
        bool iptables = false;
        bool ipv6 = false;              // IPv6 not disabled
        bool inWheelGroup = false;
        Backend backend = Backend::None;   // Usable backend; None when all are missing
        KernelSupport nftTproxy = KernelSupport::Unknown;
        KernelSupport iptablesTproxy = KernelSupport::Unknown;
    };

    // Latest helper state learned from the hello/status protocol.
    struct HelperStatus {
        bool known = false;
        int protocolVersion = 0;
        QString helperVersion;
        bool dirty = false;
        State state = State::Disconnected;
        Mode mode = Mode::LocalOnly;
        int capturePort = 0;
        Backend backend = Backend::None;
        QString diagnostic;
    };

    // Inputs. Callers fill every field; the helper validates them again.
    struct Options {
        int capturePort = 0;              // 0 = automatic (scan from httpPort + 1)
        int socksPort = 10808;
        int httpPort = 10809;
        int apiPort = 10085;
        // Absolute path of the xray executable (required for TUN/TPROXY/REDIRECT,
        // hosted by the helper). Empty means unset -> validateOptions returns
        // InvalidOptions. ConnectionController must pass the canonical path from
        // Settings::corePath(); the helper also performs the full §2.5.1 trust
        // checks (whitelist directory/root:root/not writable/TOCTOU).
        QString xrayPath;
        int mark = kDefaultMark;          // Bypass mark written to sockopt.mark
        int tproxyMark = kDefaultTproxyMark;  // Routing mark, must differ from mark
        int routeTable = kDefaultRouteTable;
        QString tunDevice = QStringLiteral("xraya-tun");
        int tunMtu = kTunMtu;
        QString tunGateway = QStringLiteral("198.18.0.1/15");
        QStringList tunAutoSystemRoutingTable = {QStringLiteral("0.0.0.0/0"),
                                                 QStringLiteral("::/0")};
        QString tunOutboundsInterface = QStringLiteral("auto");
        bool tunSystemDnsToGateway = true;
        QStringList excludeCidrs;         // Extra exclusions (proxy server IPs, etc.)
        bool redirectRejectQuic = true;   // REDIRECT: reject UDP/443
        bool redirectRejectAllUdp = false; // REDIRECT: reject all IPv4 UDP
        Backend backend = Backend::Auto;  // Auto = probe nft then iptables
    };

    static constexpr int kDefaultCapturePort = 0;
    static constexpr int kDefaultMark = 0x1f3a;        // 7994
    static constexpr int kDefaultTproxyMark = 0x1f3b;  // 7995
    static constexpr int kDefaultRouteTable = 7994;
    static constexpr int kTunMtu = 1500;
    static constexpr int kMaxPortValue = 65535;
    static constexpr int kRequestTimeoutMs = 15000;
    static constexpr int kEnableTimeoutMs = 30000;
    static constexpr int kHeartbeatIntervalMs = 2000;
    // Number of unanswered pings tolerated while active before declaring the
    // helper unreachable (2 intervals of silence).
    static constexpr int kMaxUnansweredPings = 2;
    static constexpr int kPeerTimeoutMs = 6000;
    static constexpr int kProtocolVersion = 1;
    static constexpr int kMaxFrameBytes = 64 * 1024;

    static inline constexpr char kDefaultTunDevice[] = "xraya-tun";
    static inline constexpr char kSocketPath[] = "/run/xraya/capture.sock";
    static inline constexpr char kStatePath[] = "/run/xraya/capture-state.json";
    static inline constexpr char kRuntimeConfigPath[] = "/run/xraya/xray-config.json";
    static inline constexpr char kNftTable[] = "xray_capture";
    static inline constexpr char kIptTproxyChain[] = "XRAYA_TPROXY";
    static inline constexpr char kIptTproxyOutChain[] = "XRAYA_TPROXY_OUT";
    static inline constexpr char kIptRedirectChain[] = "XRAYA_REDIRECT";
    static inline constexpr char kIptRejectChain[] = "XRAYA_REJECT";
    static inline constexpr char kIptReject6Chain[] = "XRAYA_REJECT6";

    static CaptureMode *instance();

    explicit CaptureMode(QObject *parent = nullptr);
    ~CaptureMode() override;

    // ---- Read-only state ----
    Mode mode() const;
    State state() const;
    int effectiveCapturePort() const;
    Backend backend() const;
    ErrorCode lastErrorCode() const;
    QString lastErrorMessage() const;
    quint64 lastRequestId() const;
    HelperStatus helperStatus() const;
    bool helperDirty() const;
    QString helperVersion() const;

    // ---- Capability probing (instant, no spawn, no blocking) ----
    static Capabilities probe();
    static bool isSupported(Mode mode);
    static bool isSupported(int mode);
    static QString unsupportedReason(Mode mode);   // Chinese UI copy, shown directly in UI
    static bool isLinuxPlatform();
    static bool hasTunDevice();
    static bool hasNft();
    static bool hasIptables();
    static bool isPrivileged();                    // euid == 0 (logging only)
    static bool tunDeviceNameValid(const QString &name);

    // ---- Pure functions: validation and derivation ----
    static ErrorCode validateOptions(Mode mode, const Options &options,
                                     QString *error = nullptr);
    static ErrorCode validateOptions(int modeValue, const Options &options,
                                     QString *error = nullptr);
    static int effectiveCapturePort(const Options &options);
    static QString modeKey(Mode mode);             // "local"/"system-proxy"/"tun"/"tproxy"/"redirect"
    static Mode modeFromKey(const QString &key);
    static Mode modeFromInt(int value);
    static QString errorCodeKey(ErrorCode code);   // "helper-missing" ...
    static QString stateKey(State state);
    static QString backendKey(Backend backend);

    // ---- Pure functions: rule generators (implemented in CaptureRules.cpp) ----
    static QString nftRulesetText(Mode mode, const Options &options);
    static QList<Command> nftInstallCommands(Mode mode, const Options &options);
    static QList<Command> nftUninstallCommands(Mode mode, const Options &options);
    static QList<Command> iptablesInstallCommands(Mode mode, const Options &options);
    static QList<Command> iptablesUninstallCommands(Mode mode, const Options &options);
    static QList<Command> policyRoutingInstallCommands(const Options &options);
    static QList<Command> policyRoutingUninstallCommands(const Options &options);
    static QList<Command> installCommands(Mode mode, const Options &options, Backend backend);
    static QList<Command> uninstallCommands(Mode mode, const Options &options, Backend backend);
    static QStringList installedObjects(Mode mode, Backend backend);

    // ---- Pure functions: IPC payloads (unit-testable, no network) ----
    static QJsonObject buildEnableRequest(quint64 id, Mode mode, const Options &options,
                                          const QJsonObject &xrayConfig);
    static QJsonObject buildSimpleRequest(quint64 id, const QString &op);
    static bool parseResponse(const QByteArray &line, QJsonObject *response,
                              QString *error);

    // ---- Async lifecycle (send requests only, results via signals) ----
    void enableAsync(Mode mode, const Options &options, const QJsonObject &xrayConfig);
    void disableAsync();
    void cleanupResidualAsync();
    void shutdown();   // Called on exit: send disable + bye, wait up to 3 s

    // ---- Test injection ----
    static void setSocketPathForTesting(const QString &path);
    static void setCapabilitiesForTesting(const Capabilities &caps);
    // Test-only heartbeat interval override; 0 restores the production default.
    static void setHeartbeatIntervalForTesting(int intervalMs);
    static void clearTestingOverrides();

signals:
    void stateChanged(CaptureMode::State state);
    void modeChanged(int mode);
    void enableFinished(quint64 requestId, int mode, int errorCode, const QString &message);
    void disableFinished(quint64 requestId, int errorCode, const QString &message);
    void cleanupFinished(quint64 requestId, bool cleaned, int errorCode,
                         const QString &message);
    void coreReady(int capturePort);
    void coreExited(int exitCode);
    void helperUnavailable(const QString &reason);
    void helperStatusChanged();
    void logLine(const QString &line);

private:
    class Private;
    Private *d = nullptr;
};
