#include "CaptureMode.h"

#include "CaptureIpc.h"
#include "CaptureRules.h"

#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QLocalSocket>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

#ifdef Q_OS_LINUX
#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

// CaptureMode is the GUI's only privileged-layer client:
//   - It NEVER runs nft/iptables/ip/pkexec; it only talks to the root helper
//     over /run/xraya/capture.sock (docs/capture-modes.md §2.1 rules 1/3).
//   - All lifecycle methods only send requests and report through signals
//     (§7.1 implementation constraint).
//   - Capability probing only uses stat / PATH lookup, never spawns processes
//     (§7.1 implementation constraint 3).

namespace {

constexpr const char *kHelperBinaryName = "xraya-capture-helper";
constexpr const char *kWheelGroup = "wheel";
constexpr const char *kTunDevicePath = "/dev/net/tun";

// ---- Test injection (process-wide, tests only; always empty/unset in production) ----
QString &socketPathOverride()
{
    static QString path;
    return path;
}

CaptureMode::Capabilities &capabilitiesOverride()
{
    static CaptureMode::Capabilities caps;
    return caps;
}

bool &capabilitiesOverridden()
{
    static bool overridden = false;
    return overridden;
}

QString socketPath()
{
    const QString &override = socketPathOverride();
    return override.isEmpty() ? QString::fromLatin1(CaptureMode::kSocketPath) : override;
}

int &heartbeatIntervalOverrideMs()
{
    static int intervalMs = 0;
    return intervalMs;
}

int heartbeatIntervalMs()
{
    const int overrideMs = heartbeatIntervalOverrideMs();
    return overrideMs > 0 ? overrideMs : CaptureMode::kHeartbeatIntervalMs;
}

bool fileIsExecutable(const QString &path)
{
    const QFileInfo info(path);
    return info.exists() && info.isFile() && info.isExecutable();
}

// Helper installation paths (§2.2: /usr/local/libexec; also distro /usr/libexec).
QStringList helperCandidatePaths()
{
    return {
        QStringLiteral("/usr/local/libexec/") + QLatin1String(kHelperBinaryName),
        QStringLiteral("/usr/libexec/") + QLatin1String(kHelperBinaryName),
        QStringLiteral("/usr/local/bin/") + QLatin1String(kHelperBinaryName),
    };
}

QString helperExecutableFromUnit()
{
    const QStringList unitPaths = {
        QStringLiteral("/etc/systemd/system/xraya-captured.service"),
        QStringLiteral("/run/systemd/system/xraya-captured.service"),
        QStringLiteral("/usr/lib/systemd/system/xraya-captured.service"),
        QStringLiteral("/usr/local/lib/systemd/system/xraya-captured.service"),
    };
    for (const QString &unitPath : unitPaths) {
        QFile file(unitPath);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        while (!file.atEnd()) {
            const QString line = QString::fromUtf8(file.readLine()).trimmed();
            if (!line.startsWith(QLatin1String("ExecStart=")))
                continue;
            QString value = line.mid(10).trimmed();
            static const QString prefixes = QStringLiteral("-@+!:");
            while (!value.isEmpty() && prefixes.contains(value.front()))
                value.remove(0, 1);
            const int separator = value.indexOf(QRegularExpression(QStringLiteral("\\s")));
            const QString executable = separator >= 0 ? value.left(separator) : value;
            if (executable.startsWith(QLatin1Char('/')) && fileIsExecutable(executable))
                return executable;
        }
    }
    return QString();
}

QString helperPath()
{
    const QString envPath = QFile::decodeName(qgetenv("XRAYA_CAPTURE_HELPER")).trimmed();
    if (fileIsExecutable(envPath))
        return envPath;
    for (const QString &candidate : helperCandidatePaths()) {
        if (fileIsExecutable(candidate))
            return candidate;
    }
    const QString unitPath = helperExecutableFromUnit();
    if (!unitPath.isEmpty())
        return unitPath;
    const QString fromPath = QStandardPaths::findExecutable(QLatin1String(kHelperBinaryName));
    if (!fromPath.isEmpty() && fileIsExecutable(fromPath))
        return fromPath;
    return QString();
}

enum class SocketNodeLookup { PresentSocket, Missing, NotSocket, AccessDenied, OtherError };

SocketNodeLookup lookupSocketNode(const QString &path)
{
#ifdef Q_OS_LINUX
    struct stat st{};
    if (::lstat(QFile::encodeName(path).constData(), &st) == 0)
        return S_ISSOCK(st.st_mode) ? SocketNodeLookup::PresentSocket
                                    : SocketNodeLookup::NotSocket;
    if (errno == ENOENT || errno == ENOTDIR)
        return SocketNodeLookup::Missing;
    if (errno == EACCES || errno == EPERM)
        return SocketNodeLookup::AccessDenied;
    return SocketNodeLookup::OtherError;
#else
    if (!QFileInfo::exists(path))
        return SocketNodeLookup::Missing;
    return SocketNodeLookup::PresentSocket;
#endif
}

CaptureMode::ListenerState unixListenerState(const QString &path)
{
#ifdef Q_OS_LINUX
    QFile file(QStringLiteral("/proc/net/unix"));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return CaptureMode::ListenerState::Unknown;
    const QByteArray encodedPath = QFile::encodeName(path);
    while (true) {
        const QByteArray rawLine = file.readLine();
        if (rawLine.isEmpty())
            break;
        const QByteArray line = rawLine.trimmed();
        if (!line.endsWith(encodedPath))
            continue;
        const QList<QByteArray> tokens = line.simplified().split(' ');
        if (tokens.size() != 8 || tokens.at(7) != encodedPath)
            continue;
        bool ok = false;
        const quint32 flags = tokens.at(3).toUInt(&ok, 16);
        if (ok && (flags & 0x00010000u))
            return CaptureMode::ListenerState::Listening;
    }
    return CaptureMode::ListenerState::NotListening;
#else
    Q_UNUSED(path)
    return CaptureMode::ListenerState::Unknown;
#endif
}

QString kernelRelease()
{
    QFile file(QStringLiteral("/proc/sys/kernel/osrelease"));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return QString();
    return QString::fromUtf8(file.readLine()).trimmed();
}

bool procFileContains(const QString &path, const QString &needle)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;
    return QString::fromUtf8(file.readAll()).contains(needle, Qt::CaseInsensitive);
}

CaptureMode::KernelSupport kernelConfigOptionState(const QString &option)
{
#ifdef Q_OS_LINUX
    const QString release = kernelRelease();
    if (release.isEmpty())
        return CaptureMode::KernelSupport::Unknown;
    const QStringList candidates = {
        QStringLiteral("/boot/config-%1").arg(release),
        QStringLiteral("/usr/lib/modules/%1/config").arg(release),
        QStringLiteral("/lib/modules/%1/config").arg(release),
    };
    const QByteArray key = option.toLatin1();
    const QByteArray enabledPrefix = key + QByteArrayLiteral("=");
    const QByteArray disabledLine =
        QByteArrayLiteral("# ") + key + QByteArrayLiteral(" is not set");
    for (const QString &configPath : candidates) {
        QFile file(configPath);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        while (!file.atEnd()) {
            const QByteArray line = file.readLine().trimmed();
            if (line == disabledLine)
                return CaptureMode::KernelSupport::Missing;
            if (line.startsWith(enabledPrefix)) {
                const QByteArray value = line.mid(enabledPrefix.size()).trimmed();
                return (value == "y" || value == "m")
                           ? CaptureMode::KernelSupport::Available
                           : CaptureMode::KernelSupport::Missing;
            }
        }
        return CaptureMode::KernelSupport::Unknown;
    }
#else
    Q_UNUSED(option)
#endif
    return CaptureMode::KernelSupport::Unknown;
}

CaptureMode::KernelSupport kernelModuleTreeState(const QString &moduleName)
{
#ifdef Q_OS_LINUX
    const QString release = kernelRelease();
    if (release.isEmpty())
        return CaptureMode::KernelSupport::Unknown;
    QString moduleDir;
    for (const QString &candidate :
         { QStringLiteral("/lib/modules/%1").arg(release),
           QStringLiteral("/usr/lib/modules/%1").arg(release) }) {
        if (QFileInfo::exists(candidate)) {
            moduleDir = candidate;
            break;
        }
    }
    if (moduleDir.isEmpty())
        return CaptureMode::KernelSupport::Unknown;

    const QByteArray needle =
        moduleName.toLower().toLatin1() + QByteArrayLiteral(".ko");
    int inspectedIndexes = 0;
    for (const QString &fileName :
         { QStringLiteral("modules.builtin"), QStringLiteral("modules.dep") }) {
        QFile file(QDir(moduleDir).filePath(fileName));
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        ++inspectedIndexes;
        if (file.readAll().toLower().contains(needle))
            return CaptureMode::KernelSupport::Available;
    }
    if (inspectedIndexes == 2)
        return CaptureMode::KernelSupport::Missing;
#else
    Q_UNUSED(moduleName)
#endif
    return CaptureMode::KernelSupport::Unknown;
}

CaptureMode::KernelSupport nftTproxyState()
{
#ifdef Q_OS_LINUX
    if (QFileInfo::exists(QStringLiteral("/sys/module/nft_tproxy"))
        || procFileContains(QStringLiteral("/proc/modules"), QStringLiteral("nft_tproxy"))) {
        return CaptureMode::KernelSupport::Available;
    }
    const CaptureMode::KernelSupport inModuleTree =
        kernelModuleTreeState(QStringLiteral("nft_tproxy"));
    if (inModuleTree != CaptureMode::KernelSupport::Unknown)
        return inModuleTree;
    return kernelConfigOptionState(QStringLiteral("CONFIG_NFT_TPROXY"));
#else
    return CaptureMode::KernelSupport::Unknown;
#endif
}

CaptureMode::KernelSupport iptablesTproxyState()
{
#ifdef Q_OS_LINUX
    if (procFileContains(QStringLiteral("/proc/net/ip_tables_targets"),
                         QStringLiteral("tproxy"))
        || procFileContains(QStringLiteral("/proc/modules"), QStringLiteral("xt_tproxy"))) {
        return CaptureMode::KernelSupport::Available;
    }
    const CaptureMode::KernelSupport inModuleTree =
        kernelModuleTreeState(QStringLiteral("xt_TPROXY"));
    if (inModuleTree != CaptureMode::KernelSupport::Unknown)
        return inModuleTree;
    return kernelConfigOptionState(QStringLiteral("CONFIG_NETFILTER_XT_TARGET_TPROXY"));
#else
    return CaptureMode::KernelSupport::Unknown;
#endif
}

bool tproxyBackendUsable(const CaptureMode::Capabilities &caps)
{
    if (caps.backend == CaptureMode::Backend::Nftables)
        return caps.nft && caps.nftTproxy != CaptureMode::KernelSupport::Missing;
    if (caps.backend == CaptureMode::Backend::Iptables)
        return caps.iptables && caps.iptablesTproxy != CaptureMode::KernelSupport::Missing;
    return false;
}

QString helperUnavailableReason(const CaptureMode::Capabilities &caps)
{
    if (!caps.helperInstalled)
        return QStringLiteral("未安装接管助手（xraya-capture-helper）");
    if (!caps.helperSocket) {
        if (caps.helperSocketAccessDenied) {
            return QStringLiteral(
                "无法访问接管助手 socket %1（请确认当前用户属于 wheel 组，"
                "且 /run/xraya 为 root:wheel 0750、socket 为 root:wheel 0660）")
                .arg(socketPath());
        }
        if (caps.helperListener == CaptureMode::ListenerState::Listening) {
            return QStringLiteral(
                "接管助手正在监听，但 %1 节点缺失"
                "（请重启 xraya-captured.socket；刚更新内核或软件包后可重启系统）")
                .arg(socketPath());
        }
        return QStringLiteral(
            "接管助手 socket 不存在（xraya-captured.socket 未启动；"
            "刚更新内核或软件包后可重启系统）");
    }
    if (caps.helperListener == CaptureMode::ListenerState::NotListening) {
        return QStringLiteral(
            "接管助手 socket 文件存在但无人监听（请启动或重启 xraya-captured.socket）");
    }
    return QString();
}

bool ipv6Enabled()
{
#ifdef Q_OS_LINUX
    QFile file(QStringLiteral("/proc/sys/net/ipv6/conf/all/disable_ipv6"));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;   // Missing file means the kernel has IPv6 disabled
    const QByteArray value = file.readAll().trimmed();
    return value == "0";
#else
    return false;
#endif
}

bool currentUserInWheel()
{
#ifdef Q_OS_LINUX
    const struct group *wheel = ::getgrnam(kWheelGroup);
    if (wheel == nullptr)
        return false;
    const gid_t wheelGid = wheel->gr_gid;
    if (::getegid() == wheelGid || ::getgid() == wheelGid)
        return true;

    // wheel is often only in supplementary groups, so fetch the full group list
    // (§2.5). This probes the GUI process's user, not the helper (the helper uses
    // SO_PEERCRED + getpwuid/getgrouplist for the peer uid).
    const struct passwd *pw = ::getpwuid(::getuid());
    if (pw != nullptr && pw->pw_name != nullptr) {
        QByteArray userName(pw->pw_name);
        const gid_t primaryGid = pw->pw_gid;
        QList<gid_t> groups(64);
        for (int attempt = 0; attempt < 4; ++attempt) {
            int ngroups = groups.size();
            const int result = ::getgrouplist(userName.constData(), primaryGid,
                                              groups.data(), &ngroups);
            if (result >= 0) {
                const int filled =
                    qBound(0, ngroups, static_cast<int>(groups.size()));
                for (int i = 0; i < filled; ++i) {
                    if (groups.at(i) == wheelGid)
                        return true;
                }
                break;
            }
            if (ngroups <= groups.size() || ngroups > 65536)
                break;
            groups.resize(ngroups);
        }
    }

    // Fallback: if getpwuid/getgrouplist fails, use the process supplementary groups.
    const int count = ::getgroups(0, nullptr);
    if (count > 0) {
        QList<gid_t> groups;
        groups.resize(count);
        const int filled = ::getgroups(count, groups.data());
        for (int i = 0; i < filled; ++i) {
            if (groups.at(i) == wheelGid)
                return true;
        }
    }
    return false;
#else
    return false;
#endif
}

QString statePath()
{
    return QString::fromLatin1(CaptureMode::kStatePath);
}

// §3.7 automatic capture port algorithm (must match ConfigBuilder / helper).
int autoCapturePort(const CaptureMode::Options &options)
{
    int port = options.httpPort + 1;
    for (int tries = 0; tries < 64; ++tries) {
        if (port < 1 || port > CaptureMode::kMaxPortValue)
            port = 1024;
        if (port != options.socksPort && port != options.httpPort && port != options.apiPort)
            return port;
        ++port;
    }
    return 10810;
}

bool portInRange(int port)
{
    return port >= 1 && port <= CaptureMode::kMaxPortValue;
}

QString xeCodeFor(CaptureMode::ErrorCode code)
{
    // The 8 runtime codes from §7.3; other codes have no XE- number and fall
    // back to a kebab key.
    switch (code) {
    case CaptureMode::ErrorCode::PeerRejected:
        return QStringLiteral("XE-CAPTURE-PEER-060");
    case CaptureMode::ErrorCode::HelperMissing:
    case CaptureMode::ErrorCode::HelperUnavailable:
        return QStringLiteral("XE-CAPTURE-HELPER-061");
    case CaptureMode::ErrorCode::Timeout:
        return QStringLiteral("XE-CAPTURE-TIMEOUT-062");
    case CaptureMode::ErrorCode::ApplyFailed:
        return QStringLiteral("XE-CAPTURE-APPLY-063");
    case CaptureMode::ErrorCode::RollbackFailed:
        return QStringLiteral("XE-CAPTURE-ROLLBACK-064");
    case CaptureMode::ErrorCode::Busy:
        return QStringLiteral("XE-CAPTURE-BUSY-065");
    case CaptureMode::ErrorCode::CoreFailed:
        return QStringLiteral("XE-CAPTURE-CORE-066");
    case CaptureMode::ErrorCode::Denied:
        return QStringLiteral("XE-CAPTURE-DENIED-067");
    default:
        break;
    }
    return QString();
}

QString kebabCodeFor(CaptureMode::ErrorCode code)
{
    switch (code) {
    case CaptureMode::ErrorCode::None:
        return QStringLiteral("none");
    case CaptureMode::ErrorCode::UnsupportedPlatform:
        return QStringLiteral("unsupported-platform");
    case CaptureMode::ErrorCode::HelperMissing:
        return QStringLiteral("helper-missing");
    case CaptureMode::ErrorCode::HelperUnavailable:
        return QStringLiteral("helper-unavailable");
    case CaptureMode::ErrorCode::PeerRejected:
        return QStringLiteral("peer-rejected");
    case CaptureMode::ErrorCode::ProtocolError:
        return QStringLiteral("protocol-error");
    case CaptureMode::ErrorCode::Busy:
        return QStringLiteral("busy");
    case CaptureMode::ErrorCode::InvalidMode:
        return QStringLiteral("invalid-mode");
    case CaptureMode::ErrorCode::InvalidPort:
        return QStringLiteral("invalid-port");
    case CaptureMode::ErrorCode::PortConflict:
        return QStringLiteral("port-conflict");
    case CaptureMode::ErrorCode::InvalidOptions:
        return QStringLiteral("invalid-options");
    case CaptureMode::ErrorCode::ToolMissing:
        return QStringLiteral("tool-missing");
    case CaptureMode::ErrorCode::RulesRejected:
        return QStringLiteral("rules-rejected");
    case CaptureMode::ErrorCode::ApplyFailed:
        return QStringLiteral("apply-failed");
    case CaptureMode::ErrorCode::CoreFailed:
        return QStringLiteral("core-failed");
    case CaptureMode::ErrorCode::Timeout:
        return QStringLiteral("timeout");
    case CaptureMode::ErrorCode::RollbackFailed:
        return QStringLiteral("rollback-failed");
    case CaptureMode::ErrorCode::StateFailed:
        return QStringLiteral("state-failed");
    case CaptureMode::ErrorCode::Denied:
        return QStringLiteral("denied");
    case CaptureMode::ErrorCode::Internal:
        break;
    }
    return QStringLiteral("internal");
}

} // namespace

// ---------------------------------------------------------------------------
// Private: state + asynchronous IPC session
// ---------------------------------------------------------------------------

class CaptureMode::Private
{
public:
    enum class Pending { None, Enable, Disable, Cleanup, Shutdown };

    explicit Private(CaptureMode *owner)
        : q(owner)
    {
    }

    CaptureMode *q = nullptr;

    State state = State::Disconnected;
    Mode mode = Mode::LocalOnly;
    Backend backend = Backend::None;
    ErrorCode lastError = ErrorCode::None;
    QString lastMessage;
    quint64 lastRequestId = 0;
    quint64 nextRequestId = 1;
    Options options;
    int effectivePort = 0;

    QLocalSocket *socket = nullptr;
    QTimer *requestTimer = nullptr;
    QTimer *heartbeatTimer = nullptr;
    QByteArray buffer;
    QSet<quint64> pingIds;
    QElapsedTimer lastPongAt;

    Pending pending = Pending::None;
    quint64 pendingId = 0;
    CaptureMode::HelperStatus helperStatus;
    bool helloPending = false;
    bool helloVerified = false;
    quint64 helloId = 0;
    bool shutdownInProgress = false;
    bool socketFailureReported = false;
    QString connectedPath;
    // Intentional close (reconnect/exit) must mask errorOccurred:
    // QLocalSocket::abort() emits errorOccurred synchronously, and with pending
    // set it would be misclassified as a connection failure.
    bool closingIntentionally = false;

    void setState(State next)
    {
        if (state == next)
            return;
        state = next;
        emit q->stateChanged(next);
    }

    void fail(ErrorCode code, const QString &message)
    {
        lastError = code;
        lastMessage = message;
        socketFailureReported = true;
        helperStatus.known = false;
        helperStatus.diagnostic = message;
        emit q->helperStatusChanged();
        emit q->helperUnavailable(message);
    }

    void stopTimers()
    {
        if (requestTimer)
            requestTimer->stop();
    }

    void failPending(ErrorCode code, const QString &message)
    {
        stopTimers();
        if (heartbeatTimer)
            heartbeatTimer->stop();
        lastError = code;
        lastMessage = message;
        helperStatus.diagnostic = message;
        emit q->helperStatusChanged();
        if (pending == Pending::None)
            return;
        const Pending failed = pending;
        pending = Pending::None;
        switch (failed) {
        case Pending::Enable:
            setState(State::Failed);
            emit q->enableFinished(pendingId, static_cast<int>(mode),
                                   static_cast<int>(code), message);
            break;
        case Pending::Disable:
            setState(State::Failed);
            emit q->disableFinished(pendingId, static_cast<int>(code), message);
            break;
        case Pending::Cleanup:
            emit q->cleanupFinished(pendingId, false, static_cast<int>(code), message);
            break;
        case Pending::Shutdown:
            shutdownInProgress = false;
            break;
        case Pending::None:
            break;
        }
    }

    void closeSocket()
    {
        helloPending = false;
        helloVerified = false;
        helloId = 0;
        connectedPath.clear();
        pendingConnectedCallback = nullptr;
        buffer.clear();
        pingIds.clear();
        if (heartbeatTimer)
            heartbeatTimer->stop();
        if (!socket)
            return;
        QLocalSocket *dying = socket;
        socket = nullptr;          // Detach first so later signal handlers return early
        closingIntentionally = true;
        dying->abort();            // Emits errorOccurred synchronously; onSocketError returns early
        closingIntentionally = false;
        dying->deleteLater();
    }

    // Establish a connection (async, never blocking). Returns false when no
    // attempt is needed (socket path does not exist).
    bool connectToHelper(const std::function<void()> &onConnected)
    {
        // The helper is single-client (§2.5 d): reuse an active connection to
        // avoid needless reconnects and abort() breaking an ongoing session.
        const QString path = socketPath();
        if (socket && connectedPath != path) {
            closeSocket();
        } else if (socket && socket->state() == QLocalSocket::ConnectedState) {
            if (helloVerified) {
                if (onConnected)
                    onConnected();
                return true;
            }
            if (helloPending) {
                pendingConnectedCallback = onConnected;
                return true;
            }
            closeSocket();
        } else {
            closeSocket();
        }
        const SocketNodeLookup node = lookupSocketNode(path);
        if (node != SocketNodeLookup::PresentSocket) {
            const CaptureMode::ListenerState listener = unixListenerState(path);
            if (node == SocketNodeLookup::AccessDenied) {
                fail(ErrorCode::PeerRejected,
                     QStringLiteral("Permission denied while accessing capture helper socket "
                                    "%1. Ensure the current user is in the wheel group and "
                                    "/run/xraya is root:wheel 0750 with the socket root:wheel "
                                    "0660.")
                         .arg(path));
            } else if (node == SocketNodeLookup::NotSocket) {
                fail(ErrorCode::HelperUnavailable,
                     QStringLiteral("Capture helper path %1 exists but is not a usable Unix "
                                    "socket. Restart xraya-captured.socket or reinstall xraya.")
                         .arg(path));
            } else if (listener == CaptureMode::ListenerState::Listening) {
                fail(ErrorCode::HelperUnavailable,
                     QStringLiteral("Capture helper listener is active, but socket node %1 is "
                                    "missing. Restart xraya-captured.socket so the pathname is "
                                    "recreated.")
                         .arg(path));
            } else {
                fail(ErrorCode::HelperMissing,
                     QStringLiteral("Capture helper socket is missing at %1. Install "
                                    "xraya-capture-helper and enable xraya-captured.socket; if a "
                                    "kernel or package update just occurred, reboot or restart "
                                    "the service.")
                         .arg(path));
            }
            return false;
        }

        socket = new QLocalSocket(q);
        QLocalSocket *created = socket;
        connectedPath = path;
        pendingConnectedCallback = onConnected;
        QObject::connect(socket, &QLocalSocket::connected, q, [this, created]() {
            if (socket != created)
                return;
            helloVerified = false;
            socketFailureReported = false;
            pingIds.clear();
            lastPongAt.start();
            startHelloHandshake();
        });
        QObject::connect(socket, &QLocalSocket::readyRead, q, [this, created]() {
            if (socket != created)
                return;
            onReadyRead();
        });
        QObject::connect(socket, &QLocalSocket::errorOccurred, q,
                         [this, created](QLocalSocket::LocalSocketError error) {
                             if (socket != created)
                                 return;
                             onSocketError(error);
                         });
        QObject::connect(socket, &QLocalSocket::disconnected, q, [this, created]() {
            if (socket != created)
                return;
            onDisconnected();
        });
        socket->connectToServer(path);
        return true;
    }

    void send(const QJsonObject &request)
    {
        if (!socket || socket->state() != QLocalSocket::ConnectedState)
            return;
        socket->write(CaptureIpc::encodeFrame(request));
        socket->flush();
    }

    void startHelloHandshake()
    {
        if (!socket || socket->state() != QLocalSocket::ConnectedState)
            return;
        helloPending = true;
        helloVerified = false;
        helloId = nextRequestId++;
        send(CaptureIpc::buildSimpleRequest(
            helloId, QString::fromLatin1(CaptureIpc::kOpHello)));
        armRequestTimer(pendingTimeoutMs());
    }

    int pendingTimeoutMs() const
    {
        return pending == Pending::Enable ? CaptureMode::kEnableTimeoutMs
                                          : CaptureMode::kRequestTimeoutMs;
    }

    void failHello(ErrorCode code, const QString &message)
    {
        helloPending = false;
        stopTimers();
        pendingConnectedCallback = nullptr;
        helperStatus.known = false;
        helperStatus.diagnostic = message;
        lastError = code;
        lastMessage = message;
        socketFailureReported = true;
        closeSocket();
        emit q->logLine(message);
        emit q->helperStatusChanged();
        if (pending != Pending::None) {
            failPending(code, message);
        } else {
            emit q->helperUnavailable(message);
        }
    }

    void handleHelloResponse(const QJsonObject &response)
    {
        const bool hasOk = response.value(QStringLiteral("ok")).isBool();
        const bool ok = response.value(QStringLiteral("ok")).toBool(false);
        if (!hasOk || !ok) {
            QString codeKey = QString::fromLatin1(CaptureIpc::kErrProto);
            QString message = QStringLiteral("Capture helper rejected the hello handshake");
            if (hasOk) {
                const QJsonObject error = response.value(QStringLiteral("error")).toObject();
                codeKey = error.value(QStringLiteral("code")).toString(codeKey);
                message = error.value(QStringLiteral("message")).toString(message);
            }
            ErrorCode code = CaptureIpc::errorCodeFromKey(codeKey);
            if (codeKey == QLatin1String(CaptureIpc::kErrProto))
                code = ErrorCode::ProtocolError;
            failHello(code, message);
            return;
        }

        const bool hasProtocol = response.contains(QStringLiteral("v"));
        const bool hasVersion = response.contains(QStringLiteral("helperVersion"));

        const QJsonValue protocolValue = response.value(QStringLiteral("v"));
        const bool protocolValid = protocolValue.isDouble()
            && protocolValue.toDouble()
                   == static_cast<double>(CaptureMode::kProtocolVersion);
        if (!hasProtocol || !protocolValid) {
            const QString reported = hasProtocol
                ? QString::number(protocolValue.toDouble())
                : QStringLiteral("missing");
            failHello(ErrorCode::ProtocolError,
                      QStringLiteral("Capture helper protocol mismatch: helper reports v=%1, "
                                     "app requires v=%2. Update xraya and "
                                     "xraya-capture-helper from the same package, then restart "
                                     "xraya-captured.socket.")
                          .arg(reported)
                          .arg(CaptureMode::kProtocolVersion));
            return;
        }

        const QJsonValue versionValue = response.value(QStringLiteral("helperVersion"));
        const QString reportedVersion =
            versionValue.isString() ? versionValue.toString().trimmed() : QString();
        if (!hasVersion || reportedVersion.isEmpty()) {
            failHello(ErrorCode::ProtocolError,
                      QStringLiteral("Capture helper response is missing helperVersion "
                                     "(app requires %1). Update xraya and "
                                     "xraya-capture-helper from the same package, then restart "
                                     "xraya-captured.socket.")
                          .arg(QStringLiteral(XRAYA_VERSION)));
            return;
        }
        const QString appVersion = QStringLiteral(XRAYA_VERSION);
        if (reportedVersion != appVersion) {
            failHello(ErrorCode::ProtocolError,
                      QStringLiteral("Capture helper version mismatch: helper %1, app %2. "
                                     "Reinstall matching xraya and xraya-capture-helper "
                                     "packages, then restart xraya-captured.socket.")
                          .arg(reportedVersion, appVersion));
            return;
        }

        helperStatus.known = true;
        helperStatus.protocolVersion = CaptureMode::kProtocolVersion;
        helperStatus.helperVersion = reportedVersion;
        helperStatus.diagnostic.clear();
        helperStatus.dirty = response.value(QStringLiteral("dirty")).toBool(false);
        const bool reportedActive = response.value(QStringLiteral("active")).toBool(false);
        const QString stateKey = response.value(QStringLiteral("state")).toString();
        if (helperStatus.dirty || stateKey == QLatin1String("failed"))
            helperStatus.state = State::Failed;
        else if (reportedActive || stateKey == QLatin1String("active"))
            helperStatus.state = State::Active;
        else if (stateKey == QLatin1String("preparing"))
            helperStatus.state = State::Preparing;
        else if (stateKey == QLatin1String("stopping"))
            helperStatus.state = State::Stopping;
        else
            helperStatus.state = State::Disconnected;
        helperStatus.mode = CaptureMode::modeFromInt(
            response.value(QStringLiteral("mode")).toInt(0));
        helperStatus.capturePort =
            response.value(QStringLiteral("capturePort")).toInt(0);
        helperStatus.backend =
            backendFromKey(response.value(QStringLiteral("backend")).toString());

        helloPending = false;
        helloVerified = true;
        socketFailureReported = false;
        if (pending == Pending::None)
            stopTimers();
        else
            armRequestTimer(pendingTimeoutMs());
        if (helperStatus.dirty) {
            const QString lastError =
                response.value(QStringLiteral("lastError")).toString();
            helperStatus.diagnostic =
                lastError.isEmpty()
                    ? QStringLiteral("Capture helper reports dirty residual state; "
                                     "run residual cleanup")
                    : QStringLiteral("Capture helper reports dirty residual state (%1); "
                                     "run residual cleanup")
                          .arg(lastError);
            this->lastError = ErrorCode::RollbackFailed;
            this->lastMessage = helperStatus.diagnostic;
            emit q->logLine(helperStatus.diagnostic);
        }
        emit q->helperStatusChanged();
        if (pendingConnectedCallback) {
            auto callback = pendingConnectedCallback;
            pendingConnectedCallback = nullptr;
            callback();
        }
    }

    void armRequestTimer(int timeoutMs)
    {
        if (!requestTimer)
            return;
        requestTimer->start(timeoutMs);
    }

    void stopHeartbeat()
    {
        pingIds.clear();
        if (heartbeatTimer)
            heartbeatTimer->stop();
    }

    void startHeartbeat()
    {
        pingIds.clear();
        lastPongAt.start();
        if (!heartbeatTimer)
            return;
        heartbeatTimer->setInterval(heartbeatIntervalMs());
        heartbeatTimer->start();
    }

    void onHeartbeatTick()
    {
        if (!socket || socket->state() != QLocalSocket::ConnectedState) {
            stopHeartbeat();
            return;
        }
        // While a request is pending the request timeout governs; never let
        // pings confuse or preempt enable/disable/cleanup.
        if (pending != Pending::None)
            return;
        if (state != State::Active)
            return;
        if (pingIds.size() >= CaptureMode::kMaxUnansweredPings) {
            handleHeartbeatLost();
            return;
        }
        const quint64 pingId = nextRequestId++;
        pingIds.insert(pingId);
        send(CaptureIpc::buildSimpleRequest(pingId, QString::fromLatin1(CaptureIpc::kOpPing)));
    }

    void handleHeartbeatLost()
    {
        stopHeartbeat();
        closeSocket();
        const QString message =
            QStringLiteral("Capture helper heartbeat timeout "
                           "(no ping response for %1 ms)")
                .arg(heartbeatIntervalMs() * (CaptureMode::kMaxUnansweredPings + 1));
        if (pending != Pending::None) {
            failPending(ErrorCode::Timeout, message);
            emit q->helperUnavailable(message);
            return;
        }
        if (state == State::Active) {
            backend = Backend::None;
            effectivePort = 0;
            lastError = ErrorCode::Timeout;
            lastMessage = message;
            mode = Mode::LocalOnly;
            setState(State::Failed);
            emit q->modeChanged(static_cast<int>(Mode::LocalOnly));
            emit q->helperUnavailable(message);
            emit q->coreExited(-1);
            return;
        }
        lastError = ErrorCode::Timeout;
        lastMessage = message;
        emit q->helperUnavailable(message);
    }

    void onReadyRead()
    {
        if (!socket)
            return;
        buffer.append(socket->readAll());
        int newline = buffer.indexOf('\n');
        while (newline >= 0) {
            const QByteArray line = buffer.left(newline);
            buffer.remove(0, newline + 1);
            handleLine(line);
            newline = buffer.indexOf('\n');
        }
        // Oversized frame with no newline: protocol error and disconnect (§2.6 <= 64 KiB).
        if (buffer.size() > CaptureMode::kMaxFrameBytes) {
            buffer.clear();
            const QString message =
                QStringLiteral("Capture helper returned an oversized frame (> %1 bytes)")
                    .arg(CaptureMode::kMaxFrameBytes);
            emit q->logLine(message);
            socketFailureReported = true;
            failPending(ErrorCode::ProtocolError, message);
            if (socket)
                socket->abort();
        }
    }

    void handleLine(const QByteArray &line)
    {
        QJsonObject response;
        QString parseError;
        if (!CaptureIpc::parseResponse(line, &response, &parseError)) {
            emit q->logLine(parseError);
            socketFailureReported = true;
            failPending(ErrorCode::ProtocolError, parseError);
            if (socket)
                socket->abort();
            return;
        }

        const QString event = response.value(QStringLiteral("event")).toString();
        if (!event.isEmpty()) {
            handleEvent(event, response);
            return;
        }
        handleResponse(response);
    }

    void handleResponse(const QJsonObject &response)
    {
        const QJsonValue idValue = response.value(QStringLiteral("id"));
        quint64 id = 0;
        if (idValue.isDouble()) {
            const double rawId = idValue.toDouble();
            if (std::isfinite(rawId) && rawId >= 0.0
                && rawId <= static_cast<double>(std::numeric_limits<quint64>::max())
                && std::floor(rawId) == rawId) {
                id = static_cast<quint64>(rawId);
            }
        }
        const bool hasOk = response.value(QStringLiteral("ok")).isBool();
        const bool ok = response.value(QStringLiteral("ok")).toBool(false);
        const bool serverLevelError = (id == 0) && (!hasOk || !ok);

        if (helloPending && (id == helloId || serverLevelError)) {
            handleHelloResponse(response);
            return;
        }

        // Ping responses are tracked separately and must never touch pending.
        if (pingIds.contains(id)) {
            pingIds.remove(id);
            if (lastPongAt.isValid())
                lastPongAt.restart();
            else
                lastPongAt.start();
            return;
        }

        if (pending == Pending::None) {
            if (id == 0 && !ok) {
                emit q->logLine(
                    QStringLiteral("Capture helper reported an error with no pending request: %1")
                        .arg(errorSummary(response)));
            } else if (id != 0 || !ok) {
                emit q->logLine(
                    QStringLiteral("Ignoring response for non-pending request (id=%1)").arg(id));
            }
            return;
        }
        if (id != pendingId && !serverLevelError) {
            emit q->logLine(QStringLiteral("Ignoring response for non-pending request "
                                           "(id=%1, pending=%2)")
                                .arg(id)
                                .arg(pendingId));
            return;
        }

        QString codeKey;
        QString message;
        if (!hasOk) {
            codeKey = QString::fromLatin1(CaptureIpc::kErrProto);
            message = QStringLiteral("Capture helper response is missing a boolean ok field");
        } else if (!ok) {
            const QJsonObject error = response.value(QStringLiteral("error")).toObject();
            codeKey = error.value(QStringLiteral("code")).toString();
            message = error.value(QStringLiteral("message")).toString();
            const QString detail = error.value(QStringLiteral("detail")).toString();
            if (!detail.isEmpty())
                message = message.isEmpty() ? detail
                                            : QStringLiteral("%1 (%2)").arg(message, detail);
        }
        if (serverLevelError) {
            // Server-level id=0 errors (peer rejected / busy / protocol error)
            // terminate this session; drop the socket before reporting so a
            // re-entrant follow-up (e.g. rollback) cannot be double-failed by
            // the helper's imminent disconnect.
            closeSocket();
        }
        completePending(ok, response, codeKey, message);
    }

    QString errorSummary(const QJsonObject &response) const
    {
        const QJsonObject error = response.value(QStringLiteral("error")).toObject();
        QString code = error.value(QStringLiteral("code")).toString();
        QString message = error.value(QStringLiteral("message")).toString();
        if (code.isEmpty())
            code = QString::fromLatin1(CaptureIpc::kErrInternal);
        if (message.isEmpty())
            message = QStringLiteral("no error message");
        return QStringLiteral("%1: %2").arg(code, message);
    }

    void completePending(bool ok, const QJsonObject &response, const QString &codeKey,
                         const QString &message)
    {
        const Pending completed = pending;
        if (completed == Pending::None)
            return;
        pending = Pending::None;
        stopTimers();
        stopHeartbeat();
        if (!ok)
            socketFailureReported = true;

        if (!ok) {
            lastError = CaptureIpc::errorCodeFromKey(codeKey);
            lastMessage = message.isEmpty()
                              ? QStringLiteral("Capture helper returned an error response")
                              : message;
            helperStatus.diagnostic = lastMessage;
        } else {
            lastError = ErrorCode::None;
            lastMessage.clear();
        }

        switch (completed) {
        case Pending::Enable:
            finishEnable(ok, response, lastMessage);
            break;
        case Pending::Disable:
            finishDisable(ok, ok ? QString() : lastMessage);
            break;
        case Pending::Cleanup:
            finishCleanup(ok, response, ok ? QString() : lastMessage);
            break;
        case Pending::Shutdown:
            shutdownInProgress = false;
            break;
        case Pending::None:
            break;
        }
    }

    void handleEvent(const QString &event, const QJsonObject &message)
    {
        if (event == QLatin1String("ready")) {
            const int capturePort = message.value(QStringLiteral("capturePort")).toInt();
            lastMessage =
                QStringLiteral("Capture core is ready (capture port %1)").arg(capturePort);
            helperStatus.capturePort = capturePort;
            helperStatus.state = State::Active;
            emit q->helperStatusChanged();
            emit q->coreReady(capturePort);
            return;
        }
        if (event == QLatin1String("coreExited")) {
            const int exitCode = message.value(QStringLiteral("exitCode")).toInt(-1);
            const bool rollbackOk = message.value(QStringLiteral("rollbackOk")).toBool(false);
            QString tail = message.value(QStringLiteral("tail")).toString();
            if (!tail.isEmpty())
                tail = CaptureIpc::truncateLogMessage(tail, CaptureIpc::kMaxLogMessageBytes);
            stopHeartbeat();
            backend = Backend::None;
            effectivePort = 0;
            QString exitMessage;
            if (rollbackOk) {
                mode = Mode::LocalOnly;
                lastError = ErrorCode::CoreFailed;
                exitMessage = QStringLiteral("Capture core exited unexpectedly (exit=%1); "
                                             "capture rules rolled back")
                                  .arg(exitCode);
            } else {
                lastError = ErrorCode::RollbackFailed;
                exitMessage = QStringLiteral("Capture core exited unexpectedly (exit=%1); "
                                             "rollback failed and rules may remain")
                                  .arg(exitCode);
            }
            if (!tail.isEmpty())
                exitMessage += QStringLiteral("\nRecent core output:\n") + tail;
            lastMessage = exitMessage;
            helperStatus.dirty = !rollbackOk;
            helperStatus.state = State::Failed;
            helperStatus.mode = rollbackOk ? Mode::LocalOnly : helperStatus.mode;
            helperStatus.capturePort = 0;
            helperStatus.backend = Backend::None;
            helperStatus.diagnostic = exitMessage;
            emit q->helperStatusChanged();
            if (rollbackOk) {
                setState(State::Failed);
                emit q->modeChanged(static_cast<int>(Mode::LocalOnly));
            } else {
                setState(State::Failed);
            }
            emit q->logLine(lastMessage);
            emit q->coreExited(exitCode);
            return;
        }
        if (event == QLatin1String("log")) {
            QString logText;
            QString logError;
            const QString logCode = CaptureIpc::validateLogEvent(message, &logText, &logError);
            if (!logCode.isEmpty()) {
                emit q->logLine(
                    QStringLiteral("Ignoring invalid helper log event: %1").arg(logError));
                return;
            }
            emit q->logLine(logText);
            return;
        }
        if (event == QLatin1String("rollback")) {
            const bool ok = message.value(QStringLiteral("ok")).toBool();
            const bool wasActive = (state == State::Active || state == State::Preparing);
            if (!ok) {
                stopHeartbeat();
                backend = Backend::None;
                effectivePort = 0;
                mode = Mode::LocalOnly;
                lastError = ErrorCode::RollbackFailed;
                lastMessage = QStringLiteral("Capture helper rollback failed; rules may remain");
                setState(State::Failed);
                emit q->modeChanged(static_cast<int>(Mode::LocalOnly));
                if (wasActive)
                    emit q->coreExited(-1);
            } else if (wasActive) {
                stopHeartbeat();
                backend = Backend::None;
                effectivePort = 0;
                mode = Mode::LocalOnly;
                lastError = ErrorCode::CoreFailed;
                lastMessage = QStringLiteral("Capture helper rolled back capture rules");
                setState(State::Failed);
                emit q->modeChanged(static_cast<int>(Mode::LocalOnly));
                emit q->coreExited(-1);
            }
            emit q->logLine(ok ? QStringLiteral("Capture helper confirmed rollback of capture rules")
                               : QStringLiteral("Capture helper rollback failed; rules may remain"));
            helperStatus.dirty = !ok;
            helperStatus.state = ok ? State::Disconnected : State::Failed;
            helperStatus.mode = Mode::LocalOnly;
            helperStatus.capturePort = 0;
            helperStatus.backend = Backend::None;
            helperStatus.diagnostic = ok
                ? QStringLiteral("Capture helper confirmed rollback")
                : QStringLiteral("Capture helper rollback failed; rules may remain");
            emit q->helperStatusChanged();
            return;
        }
        if (event == QLatin1String("state")) {
            emit q->logLine(QStringLiteral("Capture helper state event: %1")
                                .arg(message.value(QStringLiteral("state")).toString()));
        }
    }

    void finishEnable(bool ok, const QJsonObject &response, const QString &message)
    {
        if (ok) {
            backend = backendFromKey(response.value(QStringLiteral("backend")).toString());
            effectivePort = response.value(QStringLiteral("capturePort")).toInt(effectivePort);
            lastError = ErrorCode::None;
            lastMessage = QStringLiteral("Capture helper enabled (mode=%1, capture port=%2)")
                              .arg(CaptureMode::modeKey(mode))
                              .arg(effectivePort);
            setState(State::Active);
            helperStatus.known = true;
            helperStatus.dirty = false;
            helperStatus.state = State::Active;
            helperStatus.mode = mode;
            helperStatus.capturePort = effectivePort;
            helperStatus.backend = backend;
            helperStatus.diagnostic.clear();
            emit q->helperStatusChanged();
            emit q->modeChanged(static_cast<int>(mode));
            startHeartbeat();
            emit q->enableFinished(pendingId, static_cast<int>(mode), 0, QString());
            return;
        }

        stopHeartbeat();
        setState(State::Failed);
        const QString errorText = lastMessage.isEmpty() ? message : lastMessage;
        if (!errorText.isEmpty())
            lastMessage = errorText;
        if (lastError == ErrorCode::RollbackFailed) {
            helperStatus.dirty = true;
            helperStatus.state = State::Failed;
        }
        helperStatus.diagnostic = lastMessage;
        emit q->helperStatusChanged();
        emit q->enableFinished(pendingId, static_cast<int>(mode),
                               static_cast<int>(lastError), lastMessage);
        // An error response from a live helper is surfaced through enableFinished
        // with its stable error code; do not also emit helperUnavailable.
    }

    void finishDisable(bool ok, const QString &message)
    {
        stopHeartbeat();
        backend = Backend::None;
        effectivePort = 0;
        if (ok) {
            mode = Mode::LocalOnly;
            lastError = ErrorCode::None;
            lastMessage =
                QStringLiteral("Capture helper disabled; capture rules rolled back");
            setState(State::Disconnected);
            helperStatus.known = true;
            helperStatus.dirty = false;
            helperStatus.state = State::Disconnected;
            helperStatus.mode = Mode::LocalOnly;
            helperStatus.capturePort = 0;
            helperStatus.backend = Backend::None;
            helperStatus.diagnostic.clear();
            emit q->helperStatusChanged();
            emit q->modeChanged(static_cast<int>(Mode::LocalOnly));
            emit q->disableFinished(pendingId, 0, QString());
        } else {
            setState(State::Failed);
            const QString errorText = lastMessage.isEmpty() ? message : lastMessage;
            if (!errorText.isEmpty())
                lastMessage = errorText;
            if (lastError == ErrorCode::RollbackFailed) {
                helperStatus.dirty = true;
                helperStatus.state = State::Failed;
            }
            helperStatus.diagnostic = lastMessage;
            emit q->helperStatusChanged();
            emit q->disableFinished(pendingId, static_cast<int>(lastError), lastMessage);
        }
    }

    void finishCleanup(bool ok, const QJsonObject &response, const QString &message)
    {
        const bool cleaned = response.value(QStringLiteral("cleaned")).toBool();
        if (ok) {
            backend = Backend::None;
            effectivePort = 0;
            mode = Mode::LocalOnly;
            lastError = ErrorCode::None;
            lastMessage = cleaned
                              ? QStringLiteral("Capture cleanup completed; residual rules removed")
                              : QStringLiteral("Capture cleanup completed; no residual rules found");
            setState(State::Disconnected);
            helperStatus.known = true;
            helperStatus.dirty = false;
            helperStatus.state = State::Disconnected;
            helperStatus.mode = Mode::LocalOnly;
            helperStatus.capturePort = 0;
            helperStatus.backend = Backend::None;
            helperStatus.diagnostic.clear();
            emit q->helperStatusChanged();
            emit q->cleanupFinished(pendingId, cleaned, 0, QString());
        } else {
            const QString errorText = lastMessage.isEmpty() ? message : lastMessage;
            if (!errorText.isEmpty())
                lastMessage = errorText;
            if (lastError == ErrorCode::RollbackFailed) {
                helperStatus.dirty = true;
                helperStatus.state = State::Failed;
            }
            helperStatus.diagnostic = lastMessage;
            emit q->helperStatusChanged();
            emit q->cleanupFinished(pendingId, cleaned, static_cast<int>(lastError),
                                    lastMessage);
        }
    }

    void onSocketError(QLocalSocket::LocalSocketError socketError)
    {
        if (closingIntentionally || shutdownInProgress || !socket)
            return;
        if (socketFailureReported && pending == Pending::None)
            return;
        socketFailureReported = true;
        stopHeartbeat();
        const QString detail = socket->errorString();
        const QString lower = detail.toLower();
        const QString path = socketPath();
        const bool permissionDenied =
            socketError == QLocalSocket::SocketAccessError
            || lower.contains(QStringLiteral("permission denied"))
            || lower.contains(QStringLiteral("operation not permitted"));
        ErrorCode code = ErrorCode::HelperUnavailable;
        QString message;
        if (permissionDenied) {
            code = ErrorCode::PeerRejected;
            message = QStringLiteral(
                "Capture helper permission denied for %1 (%2). Ensure the current user is in "
                "the wheel group and the socket is root:wheel 0660; log out and back in after "
                "adding the group.")
                          .arg(path, detail);
        } else {
            const SocketNodeLookup node = lookupSocketNode(path);
            const CaptureMode::ListenerState listener = unixListenerState(path);
            if (node == SocketNodeLookup::AccessDenied) {
                code = ErrorCode::PeerRejected;
                message = QStringLiteral(
                    "Permission denied while accessing capture helper socket %1. Ensure the "
                    "current user is in the wheel group and the socket is root:wheel 0660.")
                              .arg(path);
            } else if (node == SocketNodeLookup::NotSocket) {
                code = ErrorCode::HelperUnavailable;
                message = QStringLiteral(
                    "Capture helper path %1 exists but is not a usable Unix socket. "
                    "Restart xraya-captured.socket or reinstall xraya.")
                              .arg(path);
            } else if (node == SocketNodeLookup::Missing
                       && listener == CaptureMode::ListenerState::Listening) {
                code = ErrorCode::HelperUnavailable;
                message = QStringLiteral(
                    "Capture helper listener is active, but socket node %1 is missing. "
                    "Restart xraya-captured.socket so the pathname is recreated.")
                              .arg(path);
            } else if (node == SocketNodeLookup::Missing) {
                code = ErrorCode::HelperMissing;
                message = QStringLiteral(
                    "Capture helper socket is missing at %1. Install xraya-capture-helper "
                    "and enable xraya-captured.socket; if a kernel or package update just "
                    "occurred, reboot or restart the service.")
                              .arg(path);
            } else if (socketError == QLocalSocket::ConnectionRefusedError
                       || socketError == QLocalSocket::ServerNotFoundError) {
                code = ErrorCode::HelperUnavailable;
                message = QStringLiteral(
                    "Capture helper is not accepting connections at %1 (%2). "
                    "Start or restart xraya-captured.socket; if a package update was just "
                    "installed, reboot or restart the service.")
                              .arg(path, detail);
            } else {
                message = QStringLiteral("Capture helper connection failed: %1").arg(detail);
            }
        }
        closeSocket();
        helperStatus.known = false;
        helperStatus.diagnostic = message;
        failPending(code, message);
        emit q->helperUnavailable(message);
    }

    void onDisconnected()
    {
        helloPending = false;
        helloVerified = false;
        helloId = 0;
        pendingConnectedCallback = nullptr;
        // Read a final error frame the helper flushed before closing (e.g. peer
        // rejected or busy responses with id=0) before degrading to a generic error.
        if (socket && socket->bytesAvailable() > 0)
            onReadyRead();
        if (shutdownInProgress) {
            stopHeartbeat();
            emit q->helperStatusChanged();
            return;
        }
        if (pending == Pending::None) {
            stopHeartbeat();
            if (state == State::Active) {
                lastError = ErrorCode::HelperUnavailable;
                lastMessage = QStringLiteral("Capture helper disconnected; capture state is "
                                             "unknown (restart the app to clean up residual rules)");
                backend = Backend::None;
                effectivePort = 0;
                mode = Mode::LocalOnly;
                helperStatus.known = false;
                helperStatus.dirty = true;
                helperStatus.state = State::Failed;
                helperStatus.mode = Mode::LocalOnly;
                helperStatus.capturePort = 0;
                helperStatus.backend = Backend::None;
                helperStatus.diagnostic = lastMessage;
                emit q->helperStatusChanged();
                setState(State::Failed);
                emit q->modeChanged(static_cast<int>(Mode::LocalOnly));
                emit q->helperUnavailable(lastMessage);
                emit q->coreExited(-1);
            } else {
                helperStatus.known = false;
                emit q->helperStatusChanged();
            }
            return;
        }
        const QString detail = socket != nullptr ? socket->errorString()
                                                 : QStringLiteral("connection closed");
        socketFailureReported = true;
        stopHeartbeat();
        helperStatus.known = false;
        failPending(ErrorCode::HelperUnavailable,
                    QStringLiteral("Capture helper connection lost: %1").arg(detail));
        emit q->helperUnavailable(lastMessage);
    }

    static Backend backendFromKey(const QString &key)
    {
        if (key == QLatin1String("nft"))
            return Backend::Nftables;
        if (key == QLatin1String("iptables"))
            return Backend::Iptables;
        return Backend::None;
    }

    std::function<void()> pendingConnectedCallback;
};

// ---------------------------------------------------------------------------
// Construction / singleton
// ---------------------------------------------------------------------------

CaptureMode::CaptureMode(QObject *parent)
    : QObject(parent)
    , d(new Private(this))
{
    d->requestTimer = new QTimer(this);
    d->requestTimer->setSingleShot(true);
    connect(d->requestTimer, &QTimer::timeout, this, [this]() {
        if (d->pending == Private::Pending::None)
            return;
        const Private::Pending failed = d->pending;
        const bool handshakeTimedOut = d->helloPending;
        d->pending = Private::Pending::None;
        d->lastError = ErrorCode::Timeout;
        d->lastMessage =
            handshakeTimedOut
                ? QStringLiteral("Capture helper handshake timed out before completing "
                                 "protocol/version negotiation")
                : QStringLiteral("Capture helper request timed out");
        d->helperStatus.known = false;
        d->helperStatus.diagnostic = d->lastMessage;
        d->socketFailureReported = true;
        d->closeSocket();
        d->stopHeartbeat();
        emit helperStatusChanged();
        switch (failed) {
        case Private::Pending::Enable:
            d->setState(State::Failed);
            emit enableFinished(d->pendingId, static_cast<int>(d->mode),
                                static_cast<int>(ErrorCode::Timeout), d->lastMessage);
            break;
        case Private::Pending::Disable:
            d->setState(State::Failed);
            emit disableFinished(d->pendingId, static_cast<int>(ErrorCode::Timeout),
                                 d->lastMessage);
            break;
        case Private::Pending::Cleanup:
            emit cleanupFinished(d->pendingId, false, static_cast<int>(ErrorCode::Timeout),
                                 d->lastMessage);
            break;
        case Private::Pending::Shutdown:
            d->shutdownInProgress = false;
            break;
        case Private::Pending::None:
            break;
        }
        emit helperUnavailable(d->lastMessage);
    });

    d->heartbeatTimer = new QTimer(this);
    connect(d->heartbeatTimer, &QTimer::timeout, this, [this]() { d->onHeartbeatTick(); });
}

CaptureMode::~CaptureMode()
{
    if (d)
        d->closeSocket();
    delete d;
}

CaptureMode *CaptureMode::instance()
{
    static CaptureMode *singleton = new CaptureMode();
    return singleton;
}

// ---------------------------------------------------------------------------
// Read-only state
// ---------------------------------------------------------------------------

CaptureMode::Mode CaptureMode::mode() const
{
    return d->mode;
}

CaptureMode::State CaptureMode::state() const
{
    return d->state;
}

int CaptureMode::effectiveCapturePort() const
{
    return d->effectivePort;
}

CaptureMode::Backend CaptureMode::backend() const
{
    return d->backend;
}

CaptureMode::ErrorCode CaptureMode::lastErrorCode() const
{
    return d->lastError;
}

QString CaptureMode::lastErrorMessage() const
{
    return d->lastMessage;
}

quint64 CaptureMode::lastRequestId() const
{
    return d->lastRequestId;
}

CaptureMode::HelperStatus CaptureMode::helperStatus() const
{
    return d->helperStatus;
}

bool CaptureMode::helperDirty() const
{
    return d->helperStatus.dirty;
}

QString CaptureMode::helperVersion() const
{
    return d->helperStatus.helperVersion;
}

// ---------------------------------------------------------------------------
// Capability probing: stat / PATH lookup only, never spawn processes
// ---------------------------------------------------------------------------

CaptureMode::Capabilities CaptureMode::probe()
{
    if (capabilitiesOverridden())
        return capabilitiesOverride();

    Capabilities caps;
    caps.linuxPlatform = isLinuxPlatform();
    caps.helperInstalled = !helperPath().isEmpty();
    const SocketNodeLookup node = lookupSocketNode(socketPath());
    caps.helperSocket = node == SocketNodeLookup::PresentSocket;
    caps.helperSocketAccessDenied = node == SocketNodeLookup::AccessDenied;
    caps.helperListener = unixListenerState(socketPath());
    caps.tunDevice = hasTunDevice();
    caps.nft = hasNft();
    caps.iptables = hasIptables();
    caps.ipv6 = ipv6Enabled();
    caps.inWheelGroup = currentUserInWheel();
    caps.nftTproxy = nftTproxyState();
    caps.iptablesTproxy = iptablesTproxyState();
    const bool nftUsable =
        caps.nft && caps.nftTproxy != KernelSupport::Missing;
    const bool iptablesUsable =
        caps.iptables && caps.iptablesTproxy != KernelSupport::Missing;
    if (nftUsable)
        caps.backend = Backend::Nftables;
    else if (iptablesUsable)
        caps.backend = Backend::Iptables;
    else if (caps.nft)
        caps.backend = Backend::Nftables;
    else if (caps.iptables)
        caps.backend = Backend::Iptables;
    else
        caps.backend = Backend::None;
    return caps;
}

bool CaptureMode::isLinuxPlatform()
{
#ifdef Q_OS_LINUX
    return true;
#else
    return false;
#endif
}

bool CaptureMode::hasTunDevice()
{
    return QFileInfo::exists(QString::fromLatin1(kTunDevicePath));
}

bool CaptureMode::hasNft()
{
    return !QStandardPaths::findExecutable(QStringLiteral("nft")).isEmpty();
}

bool CaptureMode::hasIptables()
{
    return !QStandardPaths::findExecutable(QStringLiteral("iptables")).isEmpty()
           && !QStandardPaths::findExecutable(QStringLiteral("ip6tables")).isEmpty();
}

bool CaptureMode::isPrivileged()
{
#ifdef Q_OS_LINUX
    return ::geteuid() == 0;
#else
    return false;
#endif
}

bool CaptureMode::tunDeviceNameValid(const QString &name)
{
    if (name.isEmpty() || name.size() > 15)
        return false;
    if (name == QLatin1String(".") || name == QLatin1String(".."))
        return false;
    // Kernel interface names reject '/', whitespace, ':', '@' and anything
    // interpretable by a shell or iproute.
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9_.-]{1,15}\\z"));
    return pattern.match(name).hasMatch();
}

bool CaptureMode::isSupported(Mode mode)
{
    const Capabilities caps = probe();
    if (!caps.linuxPlatform)
        return false;
    switch (mode) {
    case Mode::LocalOnly:
    case Mode::SystemProxy:
        return true;
    case Mode::Tun:
        return helperUnavailableReason(caps).isEmpty() && caps.tunDevice
               && caps.inWheelGroup;
    case Mode::Tproxy:
        return helperUnavailableReason(caps).isEmpty() && tproxyBackendUsable(caps)
               && caps.inWheelGroup;
    case Mode::Redirect:
        return helperUnavailableReason(caps).isEmpty() && caps.backend != Backend::None
               && caps.inWheelGroup;
    }
    return false;
}

bool CaptureMode::isSupported(int mode)
{
    if (mode < static_cast<int>(Mode::LocalOnly) || mode > static_cast<int>(Mode::Redirect))
        return false;
    return isSupported(static_cast<Mode>(mode));
}

QString CaptureMode::unsupportedReason(Mode mode)
{
    const Capabilities caps = probe();
    if (!caps.linuxPlatform)
        return QStringLiteral("仅 Linux 支持该接管模式");
    switch (mode) {
    case Mode::LocalOnly:
    case Mode::SystemProxy:
        return QString();
    case Mode::Tun:
        if (!helperUnavailableReason(caps).isEmpty())
            return helperUnavailableReason(caps);
        if (!caps.tunDevice)
            return QStringLiteral(
                "缺少 /dev/net/tun（tun 内核模块未加载；更新内核后请重启系统，"
                "或执行 modprobe tun）");
        if (!caps.inWheelGroup)
            return QStringLiteral("当前用户不在 wheel 组，无法使用 TUN 接管");
        return QString();
    case Mode::Tproxy:
        if (!helperUnavailableReason(caps).isEmpty())
            return helperUnavailableReason(caps);
        if (caps.backend == Backend::None)
            return QStringLiteral("nft 与 iptables 都不可用");
        if (!tproxyBackendUsable(caps)) {
            if (caps.backend == Backend::Nftables
                && caps.nftTproxy == KernelSupport::Missing) {
                return QStringLiteral(
                    "nft 缺少 nft_tproxy 内核模块（更新内核后请重启系统，"
                    "或执行 modprobe nft_tproxy）");
            }
            if (caps.backend == Backend::Iptables
                && caps.iptablesTproxy == KernelSupport::Missing) {
                return QStringLiteral(
                    "iptables 缺少 xt_TPROXY 内核模块（更新内核后请重启系统，"
                    "或执行 modprobe xt_TPROXY）");
            }
            return QStringLiteral("透明代理所需的 nft_tproxy/xt_TPROXY 内核模块不可用");
        }
        if (!caps.inWheelGroup)
            return QStringLiteral("当前用户不在 wheel 组，无法使用透明代理");
        return QString();
    case Mode::Redirect:
        if (!helperUnavailableReason(caps).isEmpty())
            return helperUnavailableReason(caps);
        if (caps.backend == Backend::None)
            return QStringLiteral("nft 与 iptables 都不可用");
        if (!caps.inWheelGroup)
            return QStringLiteral("当前用户不在 wheel 组，无法使用透明代理");
        return QString();
    }
    return QString();
}

// ---------------------------------------------------------------------------
// Pure functions: validation and derivation
// ---------------------------------------------------------------------------

int CaptureMode::effectiveCapturePort(const Options &options)
{
    if (portInRange(options.capturePort))
        return options.capturePort;
    return autoCapturePort(options);
}

CaptureMode::ErrorCode CaptureMode::validateOptions(Mode mode, const Options &options,
                                                    QString *error)
{
    return validateOptions(static_cast<int>(mode), options, error);
}

CaptureMode::ErrorCode CaptureMode::validateOptions(int modeValue, const Options &options,
                                                    QString *error)
{
    auto fail = [error](ErrorCode code, const QString &message) {
        if (error)
            *error = message;
        return code;
    };

    if (modeValue < static_cast<int>(Mode::LocalOnly)
        || modeValue > static_cast<int>(Mode::Redirect)) {
        return fail(ErrorCode::InvalidMode,
                    QStringLiteral("Capture mode out of range: %1 (allowed 0..4)")
                        .arg(modeValue));
    }
    const Mode mode = static_cast<Mode>(modeValue);

    if (options.socksPort < 1 || options.socksPort > kMaxPortValue
        || options.httpPort < 1 || options.httpPort > kMaxPortValue
        || options.apiPort < 1 || options.apiPort > kMaxPortValue) {
        return fail(ErrorCode::InvalidPort,
                    QStringLiteral("Local ports must be in 1..65535"));
    }

    if (options.capturePort != 0 && !portInRange(options.capturePort)) {
        return fail(ErrorCode::InvalidPort,
                    QStringLiteral("capturePort out of range: %1 "
                                   "(0 means automatic, otherwise 1..65535)")
                        .arg(options.capturePort));
    }

    if (mode == Mode::Tproxy || mode == Mode::Redirect) {
        const int port = effectiveCapturePort(options);
        if (!portInRange(port)) {
            return fail(ErrorCode::InvalidPort,
                        QStringLiteral("Unable to determine capture port (capturePort=%1)")
                            .arg(options.capturePort));
        }
        if (port == options.socksPort || port == options.httpPort || port == options.apiPort) {
            return fail(ErrorCode::PortConflict,
                        QStringLiteral("Capture port %1 conflicts with local ports "
                                       "(socks=%2 http=%3 api=%4)")
                            .arg(port)
                            .arg(options.socksPort)
                            .arg(options.httpPort)
                            .arg(options.apiPort));
        }
    }

    if (options.mark < 1 || options.mark > 0x7fffffff) {
        return fail(ErrorCode::InvalidOptions,
                    QStringLiteral("mark must be in 1..0x7fffffff, got %1")
                        .arg(options.mark));
    }
    if (options.tproxyMark < 1 || options.tproxyMark > 0x7fffffff) {
        return fail(ErrorCode::InvalidOptions,
                    QStringLiteral("tproxyMark must be in 1..0x7fffffff, got %1")
                        .arg(options.tproxyMark));
    }
    if (options.mark == options.tproxyMark) {
        return fail(ErrorCode::InvalidOptions,
                    QStringLiteral("mark and tproxyMark must differ (otherwise xray "
                                   "outbound traffic loops back into the transparent "
                                   "inbound via policy routing)"));
    }
    // Contract §2.6 says 1..252, but §0 and kDefaultRouteTable lock the default
    // to 7994, so both cannot hold at once. Implement the contract intent
    // (avoid kernel-reserved tables 253=default / 254=main / 255=local) while
    // keeping the narrow 1..252 range and numeric tables 256..0x7fffffff so the
    // locked default 7994 remains usable.
    const bool lowRange = options.routeTable >= 1 && options.routeTable <= 252;
    const bool numericRange = options.routeTable >= 256
                              && options.routeTable <= 0x7fffffff;
    if (!lowRange && !numericRange) {
        return fail(ErrorCode::InvalidOptions,
                    QStringLiteral("Invalid routeTable %1 (must be 1..252 or "
                                   "256..0x7fffffff; 253/254/255 are reserved tables "
                                   "default/main/local)")
                        .arg(options.routeTable));
    }

    if (mode == Mode::Tun) {
        if (!tunDeviceNameValid(options.tunDevice)) {
            return fail(ErrorCode::InvalidOptions,
                        QStringLiteral("Invalid TUN interface name %1 (only 1..15 "
                                       "[A-Za-z0-9_.-] characters allowed)")
                            .arg(options.tunDevice));
        }
        if (options.tunMtu < 576 || options.tunMtu > 9000) {
            return fail(ErrorCode::InvalidOptions,
                        QStringLiteral("Invalid TUN MTU %1 (must be 576..9000)")
                            .arg(options.tunMtu));
        }
        if (!CaptureRules::cidrValid(options.tunGateway)) {
            return fail(ErrorCode::InvalidOptions,
                        QStringLiteral("TUN gateway is not a valid CIDR: %1")
                            .arg(options.tunGateway));
        }
        if (options.tunAutoSystemRoutingTable.isEmpty()) {
            return fail(ErrorCode::InvalidOptions,
                        QStringLiteral("TUN autoSystemRoutingTable must not be empty"));
        }
        for (const QString &cidr : options.tunAutoSystemRoutingTable) {
            if (!CaptureRules::cidrValid(cidr)) {
                return fail(ErrorCode::InvalidOptions,
                            QStringLiteral("TUN autoSystemRoutingTable contains invalid CIDR: %1")
                                .arg(cidr));
            }
        }
        static const QRegularExpression interfacePattern(
            QStringLiteral("\\A[A-Za-z0-9_.-]{1,15}\\z"));
        if (options.tunOutboundsInterface != QLatin1String("auto")
            && !interfacePattern.match(options.tunOutboundsInterface).hasMatch()) {
            return fail(ErrorCode::InvalidOptions,
                        QStringLiteral("Invalid TUN autoOutboundsInterface: %1")
                            .arg(options.tunOutboundsInterface));
        }
    }

    for (const QString &cidr : options.excludeCidrs) {
        if (!CaptureRules::cidrValid(cidr)) {
            return fail(ErrorCode::InvalidOptions,
                        QStringLiteral("excludeCidrs contains invalid CIDR: %1").arg(cidr));
        }
    }

    if (mode == Mode::Tun || mode == Mode::Tproxy || mode == Mode::Redirect) {
        if (options.xrayPath.trimmed().isEmpty()) {
            return fail(ErrorCode::InvalidOptions,
                        QStringLiteral("xrayPath is not set (modes 2/3/4 require the helper "
                                       "to host xray)"));
        }
        QString pathError;
        const QString pathCode = CaptureIpc::validateXrayPathString(options.xrayPath, &pathError);
        if (!pathCode.isEmpty())
            return fail(ErrorCode::InvalidOptions, pathError);
    }

    if (options.backend == Backend::None) {
        return fail(ErrorCode::InvalidOptions,
                    QStringLiteral("backend cannot be explicitly set to none"));
    }

    return ErrorCode::None;
}

QString CaptureMode::modeKey(Mode mode)
{
    switch (mode) {
    case Mode::LocalOnly:
        return QStringLiteral("local");
    case Mode::SystemProxy:
        return QStringLiteral("system-proxy");
    case Mode::Tun:
        return QStringLiteral("tun");
    case Mode::Tproxy:
        return QStringLiteral("tproxy");
    case Mode::Redirect:
        return QStringLiteral("redirect");
    }
    return QStringLiteral("local");
}

CaptureMode::Mode CaptureMode::modeFromKey(const QString &key)
{
    if (key == QLatin1String("system-proxy"))
        return Mode::SystemProxy;
    if (key == QLatin1String("tun"))
        return Mode::Tun;
    if (key == QLatin1String("tproxy"))
        return Mode::Tproxy;
    if (key == QLatin1String("redirect"))
        return Mode::Redirect;
    return Mode::LocalOnly;
}

CaptureMode::Mode CaptureMode::modeFromInt(int value)
{
    if (value < static_cast<int>(Mode::LocalOnly) || value > static_cast<int>(Mode::Redirect))
        return Mode::LocalOnly;
    return static_cast<Mode>(value);
}

QString CaptureMode::errorCodeKey(ErrorCode code)
{
    // §7.3: prefer the XE-CAPTURE-* runtime codes defined by the contract
    // (passed straight through by GUI logs and fail()); other codes fall back
    // to a kebab key (see the header §7.1 comment).
    const QString xe = xeCodeFor(code);
    return xe.isEmpty() ? kebabCodeFor(code) : xe;
}

QString CaptureMode::stateKey(State state)
{
    switch (state) {
    case State::Disconnected:
        return QStringLiteral("disconnected");
    case State::Preparing:
        return QStringLiteral("preparing");
    case State::Active:
        return QStringLiteral("active");
    case State::Stopping:
        return QStringLiteral("stopping");
    case State::Failed:
        return QStringLiteral("failed");
    }
    return QStringLiteral("disconnected");
}

QString CaptureMode::backendKey(Backend backend)
{
    switch (backend) {
    case Backend::Auto:
        return QStringLiteral("auto");
    case Backend::Nftables:
        return QStringLiteral("nft");
    case Backend::Iptables:
        return QStringLiteral("iptables");
    case Backend::None:
        break;
    }
    return QStringLiteral("none");
}

// ---------------------------------------------------------------------------
// Pure functions: rule generators (delegated to CaptureRules to avoid a second ruleset copy)
// ---------------------------------------------------------------------------

QString CaptureMode::nftRulesetText(Mode mode, const Options &options)
{
    return CaptureRules::nftRuleset(mode, options);
}

QList<CaptureMode::Command> CaptureMode::nftInstallCommands(Mode mode, const Options &options)
{
    return CaptureRules::nftInstall(mode, options);
}

QList<CaptureMode::Command> CaptureMode::nftUninstallCommands(Mode mode, const Options &options)
{
    return CaptureRules::nftUninstall(mode, options);
}

QList<CaptureMode::Command> CaptureMode::iptablesInstallCommands(Mode mode,
                                                                 const Options &options)
{
    return CaptureRules::iptablesInstall(mode, options);
}

QList<CaptureMode::Command> CaptureMode::iptablesUninstallCommands(Mode mode,
                                                                   const Options &options)
{
    return CaptureRules::iptablesUninstall(mode, options);
}

QList<CaptureMode::Command> CaptureMode::policyRoutingInstallCommands(const Options &options)
{
    return CaptureRules::policyRoutingInstall(options);
}

QList<CaptureMode::Command> CaptureMode::policyRoutingUninstallCommands(const Options &options)
{
    return CaptureRules::policyRoutingUninstall(options);
}

QList<CaptureMode::Command> CaptureMode::installCommands(Mode mode, const Options &options,
                                                         Backend backend)
{
    return CaptureRules::install(mode, options, backend);
}

QList<CaptureMode::Command> CaptureMode::uninstallCommands(Mode mode, const Options &options,
                                                           Backend backend)
{
    return CaptureRules::uninstall(mode, options, backend);
}

QStringList CaptureMode::installedObjects(Mode mode, Backend backend)
{
    return CaptureRules::installedObjects(mode, backend);
}

// ---------------------------------------------------------------------------
// Pure functions: IPC payloads
// ---------------------------------------------------------------------------

QJsonObject CaptureMode::buildEnableRequest(quint64 id, Mode mode, const Options &options,
                                            const QJsonObject &xrayConfig)
{
    return CaptureIpc::buildEnableRequest(id, mode, options, xrayConfig);
}

QJsonObject CaptureMode::buildSimpleRequest(quint64 id, const QString &op)
{
    return CaptureIpc::buildSimpleRequest(id, op);
}

bool CaptureMode::parseResponse(const QByteArray &line, QJsonObject *response, QString *error)
{
    return CaptureIpc::parseResponse(line, response, error);
}

// ---------------------------------------------------------------------------
// Async lifecycle
// ---------------------------------------------------------------------------

void CaptureMode::enableAsync(Mode mode, const Options &options, const QJsonObject &xrayConfig)
{
    const quint64 id = d->nextRequestId++;
    d->lastRequestId = id;

    auto reject = [this, id, mode](ErrorCode code, const QString &message) {
        d->lastError = code;
        d->lastMessage = message;
        d->setState(State::Failed);
        emit enableFinished(id, static_cast<int>(mode), static_cast<int>(code), message);
    };

    if (d->pending != Private::Pending::None || d->state == State::Preparing
        || d->state == State::Stopping) {
        reject(ErrorCode::Busy,
               QStringLiteral("A capture request is already in progress; try again later"));
        return;
    }

    if (mode != Mode::Tun && mode != Mode::Tproxy && mode != Mode::Redirect) {
        reject(ErrorCode::InvalidMode,
               QStringLiteral("Mode %1 does not need the capture helper (0/1 handled locally)")
                   .arg(static_cast<int>(mode)));
        return;
    }

    if (!isLinuxPlatform()) {
        reject(ErrorCode::UnsupportedPlatform,
               QStringLiteral("Only Linux supports this capture mode"));
        return;
    }

    if (options.xrayPath.trimmed().isEmpty()) {
        reject(ErrorCode::CoreFailed,
               QStringLiteral("xray executable path is not set; cannot host the core "
                              "(required for modes 2/3/4)"));
        return;
    }

    QString validationError;
    const ErrorCode code = validateOptions(mode, options, &validationError);
    if (code != ErrorCode::None) {
        reject(code, validationError);
        return;
    }

    d->options = options;
    d->mode = mode;
    d->effectivePort = (mode == Mode::Tun) ? 0 : effectiveCapturePort(options);
    d->lastError = ErrorCode::None;
    d->lastMessage.clear();
    d->backend = options.backend == Backend::Auto ? Backend::None : options.backend;

    d->setState(State::Preparing);

    const QJsonObject request = CaptureIpc::buildEnableRequest(id, mode, options, xrayConfig);
    d->pending = Private::Pending::Enable;
    d->pendingId = id;
    d->socketFailureReported = false;
    const bool connecting = d->connectToHelper([this, request]() { d->send(request); });
    if (!connecting) {
        d->pending = Private::Pending::None;
        d->setState(State::Failed);
        emit enableFinished(id, static_cast<int>(mode),
                            static_cast<int>(d->lastError), d->lastMessage);
        return;
    }
    d->armRequestTimer(CaptureMode::kEnableTimeoutMs);
}

void CaptureMode::disableAsync()
{
    const quint64 id = d->nextRequestId++;
    d->lastRequestId = id;

    if (d->pending != Private::Pending::None) {
        d->lastError = ErrorCode::Busy;
        d->lastMessage =
            QStringLiteral("A capture request is already in progress; try again later");
        emit disableFinished(id, static_cast<int>(ErrorCode::Busy), d->lastMessage);
        return;
    }

    if (d->state == State::Disconnected && d->backend == Backend::None) {
        emit disableFinished(id, 0, QString());
        return;
    }

    d->setState(State::Stopping);
    d->pending = Private::Pending::Disable;
    d->pendingId = id;
    d->socketFailureReported = false;
    const QJsonObject request = CaptureIpc::buildSimpleRequest(id, QString::fromLatin1(
                                                                         CaptureIpc::kOpDisable));
    const bool connecting = d->connectToHelper([this, request]() { d->send(request); });
    if (!connecting) {
        d->pending = Private::Pending::None;
        d->stopHeartbeat();
        d->setState(State::Failed);
        emit disableFinished(id, static_cast<int>(d->lastError), d->lastMessage);
        return;
    }
    d->armRequestTimer(CaptureMode::kRequestTimeoutMs);
}

void CaptureMode::cleanupResidualAsync()
{
    const quint64 id = d->nextRequestId++;
    d->lastRequestId = id;

    if (d->pending != Private::Pending::None) {
        emit cleanupFinished(id, false, static_cast<int>(ErrorCode::Busy),
                             QStringLiteral("A capture request is already in progress"));
        return;
    }

    // §6.3 step 1: no socket node, state file, or kernel listener means no residue;
    // do not start the root service.
    const bool socketPresent = QFileInfo::exists(socketPath());
    const bool statePresent = QFileInfo::exists(statePath());
    const bool listenerPresent =
        unixListenerState(socketPath()) == ListenerState::Listening;
    if (!socketPresent && !statePresent && !listenerPresent) {
        emit cleanupFinished(id, false, 0, QString());
        return;
    }

    d->pending = Private::Pending::Cleanup;
    d->pendingId = id;
    d->socketFailureReported = false;
    const QJsonObject request = CaptureIpc::buildSimpleRequest(id, QString::fromLatin1(
                                                                         CaptureIpc::kOpCleanup));
    const bool connecting = d->connectToHelper([this, request]() { d->send(request); });
    if (!connecting) {
        d->pending = Private::Pending::None;
        emit cleanupFinished(id, false, static_cast<int>(d->lastError), d->lastMessage);
        return;
    }
    d->armRequestTimer(CaptureMode::kRequestTimeoutMs);
}

void CaptureMode::shutdown()
{
    // Exit path: bounded waits for hello (1.5 s), disable (2.5 s), and bye
    // (0.5 s). After a timeout, close the socket; the helper rolls back on
    // EOF/heartbeat loss.
    if (d->pending != Private::Pending::None) {
        d->shutdownInProgress = true;
        d->stopTimers();
        d->stopHeartbeat();
        d->closeSocket();
        d->shutdownInProgress = false;
        d->pending = Private::Pending::None;
        d->helperStatus.known = false;
        emit helperStatusChanged();
        return;
    }
    if (!d->socket || d->socket->state() != QLocalSocket::ConnectedState
        || !d->helloVerified) {
        if (d->state == State::Disconnected)
            return;
        if (!(d->socket && d->socket->state() == QLocalSocket::ConnectedState
              && d->helloPending)) {
            if (!d->connectToHelper(nullptr))
                return;
        }
        if (!d->helloVerified) {
            d->shutdownInProgress = true;
            QEventLoop helloLoop;
            QTimer helloTimer;
            helloTimer.setSingleShot(true);
            QObject::connect(this, &CaptureMode::helperStatusChanged, &helloLoop,
                             &QEventLoop::quit, Qt::UniqueConnection);
            QObject::connect(&helloTimer, &QTimer::timeout, &helloLoop, &QEventLoop::quit);
            helloTimer.start(1500);
            if (!d->helloVerified)
                helloLoop.exec();
            d->shutdownInProgress = false;
        }
        if (!d->helloVerified || !d->socket
            || d->socket->state() != QLocalSocket::ConnectedState) {
            d->stopTimers();
            d->closeSocket();
            return;
        }
    }

    d->shutdownInProgress = true;
    bool disableUnconfirmed = false;
    // Never send disable/bye concurrently with an in-flight request: just close
    // the socket and let the helper's EOF rollback path clean up, avoiding
    // interleaved frames or bypassing the single-request model.
    if (d->pending == Private::Pending::None
        && (d->state == State::Active || d->state == State::Preparing
            || d->state == State::Stopping)) {
        const quint64 id = d->nextRequestId++;
        d->lastRequestId = id;
        d->pending = Private::Pending::Disable;
        d->pendingId = id;
        d->send(CaptureIpc::buildSimpleRequest(id,
                                               QString::fromLatin1(CaptureIpc::kOpDisable)));

        QEventLoop disableLoop;
        QTimer disableTimer;
        disableTimer.setSingleShot(true);
        QObject::connect(this, &CaptureMode::disableFinished, &disableLoop, &QEventLoop::quit,
                         Qt::UniqueConnection);
        QObject::connect(&disableTimer, &QTimer::timeout, &disableLoop, &QEventLoop::quit);
        disableTimer.start(2500);
        disableLoop.exec();
        d->stopTimers();
        if (d->pending == Private::Pending::Disable) {
            d->pending = Private::Pending::None;
            disableUnconfirmed = true;
        }
    }

    if (!disableUnconfirmed && d->pending == Private::Pending::None && d->socket
        && d->socket->state() == QLocalSocket::ConnectedState) {
        const quint64 byeId = d->nextRequestId++;
        d->lastRequestId = byeId;
        d->send(CaptureIpc::buildSimpleRequest(
            byeId, QString::fromLatin1(CaptureIpc::kOpBye)));
        QEventLoop byeLoop;
        QTimer byeTimer;
        byeTimer.setSingleShot(true);
        QObject::connect(d->socket, &QLocalSocket::disconnected, &byeLoop,
                         &QEventLoop::quit, Qt::UniqueConnection);
        QObject::connect(&byeTimer, &QTimer::timeout, &byeLoop, &QEventLoop::quit);
        byeTimer.start(500);
        byeLoop.exec();
    }

    d->shutdownInProgress = false;
    d->stopHeartbeat();
    d->closeSocket();
    d->pending = Private::Pending::None;
    d->helperStatus.known = false;
    emit helperStatusChanged();
}

// ---------------------------------------------------------------------------
// Test injection
// ---------------------------------------------------------------------------

void CaptureMode::setSocketPathForTesting(const QString &path)
{
    socketPathOverride() = path;
}

void CaptureMode::setCapabilitiesForTesting(const Capabilities &caps)
{
    capabilitiesOverride() = caps;
    capabilitiesOverridden() = true;
}

void CaptureMode::setHeartbeatIntervalForTesting(int intervalMs)
{
    heartbeatIntervalOverrideMs() = intervalMs;
}

void CaptureMode::clearTestingOverrides()
{
    socketPathOverride().clear();
    capabilitiesOverride() = Capabilities{};
    capabilitiesOverridden() = false;
    heartbeatIntervalOverrideMs() = 0;
}
