#include "ConnectionController.h"

#include "AppLog.h"
#include "ConfigBuilder.h"
#include "JsonStore.h"
#include "Paths.h"
#include "Redact.h"
#include "RoutingRule.h"
#include "TunnelProbe.h"
#include "XrayProcess.h"
#include "support/CaptureIpc.h"
#include "support/CaptureMode.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QStringList>
#include <QTcpServer>
#include <QTimer>
#include <QUuid>

#include <exception>
#include <utility>

namespace {

constexpr char kCodeNoPath020[] = "XE-CORE-NOPATH-020";
constexpr char kCodeMissing021[] = "XE-CORE-MISSING-021";
constexpr char kCodeStart023[] = "XE-CORE-START-023";
constexpr char kCodePort024[] = "XE-CORE-PORT-024";
constexpr char kCodeBusy031[] = "XE-CONN-BUSY-031";
constexpr char kCodeNodeGone032[] = "XE-CONN-NODE-GONE-032";
constexpr char kCodeNodeDisabled033[] = "XE-CONN-NODE-DISABLED-033";
constexpr char kCodeTunnel034[] = "XE-CONN-TUNNEL-034";
constexpr char kCodeSysProxy035[] = "XE-CONN-SYSPROXY-035";
constexpr char kCodeWrite050[] = "XE-CFG-WRITE-050";
constexpr char kCodeCapture026[] = "XE-CORE-CAPTURE-026";
constexpr char kCodeCaptureCore066[] = "XE-CAPTURE-CORE-066";

bool isCaptureMode(int mode)
{
    return mode == CaptureMode::Tun || mode == CaptureMode::Tproxy
        || mode == CaptureMode::Redirect;
}

bool isAsciiLogSafe(const QString &text)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        return false;
    }
    for (const QChar ch : trimmed) {
        const ushort code = ch.unicode();
        if (code < 0x20 || code > 0x7e) {
            return false;
        }
    }
    return true;
}

QString englishStateKey(ConnectionController::State state)
{
    using State = ConnectionController::State;
    switch (state) {
    case State::Disconnected:  return QStringLiteral("Disconnected");
    case State::Connecting:    return QStringLiteral("Connecting");
    case State::Connected:     return QStringLiteral("Connected");
    case State::Disconnecting: return QStringLiteral("Disconnecting");
    case State::Failed:        return QStringLiteral("Failed");
    }
    return QStringLiteral("Unknown");
}

QString defaultFailureLogDetail(const QString &code)
{
    if (code == QLatin1String(kCodeNoPath020)) {
        return QStringLiteral("Xray core path is not configured");
    }
    if (code == QLatin1String(kCodeMissing021)) {
        return QStringLiteral("Xray core executable is missing or invalid");
    }
    if (code == QLatin1String(kCodeStart023)) {
        return QStringLiteral("Xray core failed to start or exited unexpectedly");
    }
    if (code == QLatin1String(kCodePort024)) {
        return QStringLiteral("No available local port pair");
    }
    if (code == QLatin1String(kCodeBusy031)) {
        return QStringLiteral("Another connection operation is already in progress");
    }
    if (code == QLatin1String(kCodeNodeGone032)) {
        return QStringLiteral("Selected profile is no longer available");
    }
    if (code == QLatin1String(kCodeNodeDisabled033)) {
        return QStringLiteral("Selected profile is not supported by the current core");
    }
    if (code == QLatin1String(kCodeTunnel034)) {
        return QStringLiteral("Tunnel probe failed");
    }
    if (code == QLatin1String(kCodeSysProxy035)) {
        return QStringLiteral("System proxy pre-connect gate failed");
    }
    if (code == QLatin1String(kCodeWrite050)) {
        return QStringLiteral("Failed to write configuration");
    }
    if (code == QLatin1String(kCodeCapture026)) {
        return QStringLiteral("Invalid capture mode options");
    }
    if (code == QLatin1String(kCodeCaptureCore066)) {
        return QStringLiteral("Capture core operation failed");
    }
    if (code.startsWith(QLatin1String("XE-CAPTURE-"))) {
        return QStringLiteral("Capture helper operation failed");
    }
    return QStringLiteral("Connection operation failed");
}

QString resolveFailureLogDetail(const QString &code, const QString &detail,
                                const QString &logDetail)
{
    if (isAsciiLogSafe(logDetail)) {
        return logDetail.trimmed();
    }
    if (isAsciiLogSafe(detail)) {
        return detail.trimmed();
    }
    return defaultFailureLogDetail(code);
}

QString englishConfigWarning(const QString &warning)
{
    if (warning.contains(QStringLiteral("allowInsecure"), Qt::CaseInsensitive)) {
        return QStringLiteral(
            "[warn] Unsupported setting: allowInsecure is ignored by the current Xray core");
    }
    if (warning.contains(QStringLiteral("alterId"), Qt::CaseInsensitive)) {
        return QStringLiteral(
            "[warn] Legacy VMess alterId>0 was downgraded to AEAD (alterId=0)");
    }
    if (warning.contains(QStringLiteral("SNI"), Qt::CaseInsensitive)
        || warning.contains(QStringLiteral("serverName"), Qt::CaseInsensitive)) {
        return QStringLiteral(
            "[warn] Profile SNI is missing; using the server name for SNI");
    }
    if (warning.contains(QStringLiteral("hysteria2"), Qt::CaseInsensitive)) {
        return QStringLiteral(
            "[warn] Hysteria2 transport was corrected to hysteria");
    }
    if (warning.contains(QStringLiteral("TLS"), Qt::CaseInsensitive)) {
        return QStringLiteral(
            "[warn] Xray core may reject a non-TLS public server address");
    }
    return QStringLiteral("[warn] Config builder produced a warning");
}

bool looksLikeOutboundFailure(const QString &line)
{
    const QString lower = line.toLower();
    // Normal per-connection logs and local shutdowns are written at [Info]
    // level and must never be surfaced as "node connection abnormal" popups.
    static const QStringList kBenign = {
        QStringLiteral("proxy/tun: connection reset"),
        QStringLiteral("use of closed network connection"),
        QStringLiteral("context canceled"),
        QStringLiteral("failed to read http request"),
        QStringLiteral("likely health check connection"),
    };
    for (const QString &pattern : kBenign) {
        if (lower.contains(pattern)) {
            return false;
        }
    }
    static const QStringList kPatterns = {
        QStringLiteral("failed to process outbound traffic"),
        QStringLiteral("failed to dial"),
        QStringLiteral("tls handshake error"),
        QStringLiteral("i/o timeout"),
        QStringLiteral("dial tcp"),
        QStringLiteral("dial udp"),
        QStringLiteral("connection refused"),
        QStringLiteral("network is unreachable"),
        QStringLiteral("no route to host"),
        QStringLiteral("certificate verify failed"),
        QStringLiteral("x509:"),
        QStringLiteral("proxy failed"),
        QStringLiteral("proxy error"),
        QStringLiteral("proxy request failed"),
        QStringLiteral("failed to connect to proxy"),
        QStringLiteral("outbound connection failed"),
    };
    for (const QString &pattern : kPatterns) {
        if (lower.contains(pattern)) {
            return true;
        }
    }
    return false;
}

QString captureStatusLogDetail(const QString &prefix, const QString &code, int errorCode,
                               const QString &message)
{
    const QString key = CaptureMode::errorCodeKey(
        static_cast<CaptureMode::ErrorCode>(errorCode));
    if (isAsciiLogSafe(message)) {
        return QStringLiteral("%1: %2 %3 %4")
            .arg(prefix, code, key, message.trimmed());
    }
    return QStringLiteral("%1: %2 %3").arg(prefix, code, key);
}

} // namespace

ConnectionController::ConnectionController(QObject *parent)
    : QObject(parent)
    , m_core(new XrayProcess(this))
    , m_capture(CaptureMode::instance())
    , m_tunnelProbe(new TunnelProbe(this))
    , m_captureTimer(new QTimer(this))
{
    m_captureTimer->setSingleShot(true);
    m_outboundIssueTimer.invalidate();

    bindLifecycleSignals();
}

void ConnectionController::bindLifecycleSignals()
{
    QObject::connect(m_core, &XrayProcess::stateChanged, this, [this](XrayProcess::State s) {
        onCoreStateChanged(static_cast<int>(s));
    });
    QObject::connect(m_core, &XrayProcess::ready, this, &ConnectionController::onCoreReady);
    QObject::connect(m_core, &XrayProcess::stopped, this, &ConnectionController::onCoreStopped);
    QObject::connect(m_core, &XrayProcess::errorOccurred, this,
                     &ConnectionController::onCoreError);
    QObject::connect(m_core, &XrayProcess::logLine, this, &ConnectionController::onCoreLog);

    QObject::connect(m_tunnelProbe, &TunnelProbe::finished, this,
                     &ConnectionController::onTunnelProbeFinished);
    QObject::connect(m_tunnelProbe, &TunnelProbe::failed, this,
                     &ConnectionController::onTunnelProbeFailed);

    // Capture helper: fully asynchronous, results arrive only through signals.
    QObject::connect(m_capture, &CaptureMode::enableFinished, this,
                     &ConnectionController::onCaptureEnableFinished);
    QObject::connect(m_capture, &CaptureMode::disableFinished, this,
                     &ConnectionController::onCaptureDisableFinished);
    QObject::connect(m_capture, &CaptureMode::coreReady, this,
                     &ConnectionController::onCaptureCoreReady);
    QObject::connect(m_capture, &CaptureMode::coreExited, this,
                     &ConnectionController::onCaptureCoreExited);
    QObject::connect(m_capture, &CaptureMode::helperUnavailable, this,
                     &ConnectionController::onCaptureHelperUnavailable);
    QObject::connect(m_capture, &CaptureMode::logLine, this, &ConnectionController::onCaptureLog);
    QObject::connect(m_capture, &CaptureMode::stateChanged, this,
                     [this](CaptureMode::State s) {
                         onCaptureStateChanged(static_cast<int>(s));
                     });
    QObject::connect(m_capture, &CaptureMode::cleanupFinished, this,
                     &ConnectionController::onCaptureCleanupFinished);
    QObject::connect(m_captureTimer, &QTimer::timeout, this,
                     &ConnectionController::onCaptureTimeout);
}

ConnectionController::~ConnectionController()
{
    // QObject children may be destroyed after the owning window is partially
    // torn down. Disconnect callbacks first so no dangling UI signal fires.
    QObject::disconnect(m_tunnelProbe, nullptr, this, nullptr);
    QObject::disconnect(m_capture, nullptr, this, nullptr);
    QObject::disconnect(m_core, nullptr, this, nullptr);
    QObject::disconnect(m_captureTimer, nullptr, this, nullptr);
    if (m_tunnelProbe != nullptr) {
        m_tunnelProbe->abort();
    }
    stopCaptureTimer();
    if (m_shutdownStarted)
        return;
    if (m_capture != nullptr) {
        m_capture->shutdown();
    }
    if (m_core != nullptr) {
        m_core->shutdownForExit();
    }
}

void ConnectionController::setPreConnectGate(PreConnectGate gate)
{
    m_preConnectGate = std::move(gate);
}

void ConnectionController::setState(State s)
{
    if (m_state == s) {
        return;
    }
    m_state = s;
    if (s == State::Failed || s == State::Disconnected)
        m_activeProfile = {};
    emit stateChanged(s);
}

QString ConnectionController::stateName(State s)
{
    switch (s) {
    case State::Disconnected:  return QStringLiteral("已断开");
    case State::Connecting:    return QStringLiteral("连接中");
    case State::Connected:     return QStringLiteral("已连接");
    case State::Disconnecting: return QStringLiteral("断开中");
    case State::Failed:        return QStringLiteral("失败");
    }
    return QStringLiteral("未知");
}

int ConnectionController::processId() const
{
    return m_core != nullptr ? m_core->processId() : 0;
}

int ConnectionController::captureMode() const
{
    if (m_state == State::Disconnected) {
        return qBound(Settings::kCaptureModeLocalOnly, Settings::instance().captureMode(),
                      Settings::kCaptureModeRedirect);
    }
    return m_captureMode;
}

int ConnectionController::capturePort() const
{
    if (m_captureMode != Settings::kCaptureModeTproxy
        && m_captureMode != Settings::kCaptureModeRedirect) {
        return 0;
    }
    if (m_state == State::Disconnected) {
        return 0;
    }
    return m_capturePort;
}

int ConnectionController::captureState() const
{
    if (m_capture == nullptr) {
        return static_cast<int>(CaptureMode::State::Disconnected);
    }
    if (m_state == State::Disconnected
        && m_capture->state() == CaptureMode::State::Failed
        && !m_rollbackFailed) {
        // A stale Failed marker is not an active capture once fully disconnected.
        return static_cast<int>(CaptureMode::State::Disconnected);
    }
    return static_cast<int>(m_capture->state());
}

int ConnectionController::captureBackend() const
{
    if (m_capture == nullptr) {
        return static_cast<int>(CaptureMode::Backend::None);
    }
    return static_cast<int>(m_capture->backend());
}

void ConnectionController::appendLog(const QString &line)
{
    AppLog::Level level = AppLog::Level::Info;
    if (line.contains(QStringLiteral("[error]"), Qt::CaseInsensitive)) {
        level = AppLog::Level::Error;
    } else if (line.contains(QStringLiteral("[warn]"), Qt::CaseInsensitive)) {
        level = AppLog::Level::Warn;
    }
    AppLog::instance().log(level, line);
    emit logLine(line);
}

void ConnectionController::fail(const QString &code, const QString &detail,
                                const QString &logDetail)
{
    // Preserve the primary failure code when a rollback or secondary error occurs.
    if (m_state == State::Failed && !m_lastErrorCode.isEmpty()) {
        if (!code.isEmpty() && code != m_lastErrorCode) {
            const QString line =
                QStringLiteral("[error] %1 %2")
                    .arg(code, resolveFailureLogDetail(code, detail, logDetail));
            AppLog::instance().error(line);
            emit logLine(line);
        }
        return;
    }

    abortTunnelProbe();
    m_lastErrorCode = code;
    m_lastErrorDetail = detail;

    const QString line =
        QStringLiteral("[error] %1 %2")
            .arg(code, resolveFailureLogDetail(code, detail, logDetail));
    AppLog::instance().error(line);
    emit logLine(line);

    setState(State::Failed);
    emit errorOccurred(detail, code);
}

void ConnectionController::adoptCoreFailure(const QString &detail, const QString &code)
{
    if (m_state == State::Failed && !m_lastErrorCode.isEmpty()) {
        return;
    }

    abortTunnelProbe();
    const QString resolvedCode =
        code.isEmpty() ? QString::fromLatin1(kCodeWrite050) : code;
    m_lastErrorCode = resolvedCode;
    m_lastErrorDetail = detail;

    // XrayProcess already wrote AppLog and emitted logLine for this failure.
    setState(State::Failed);
    emit errorOccurred(detail, resolvedCode);
}

void ConnectionController::armCaptureTimer(int timeoutMs)
{
    if (m_captureTimer == nullptr) {
        return;
    }
    m_captureTimer->start(timeoutMs);
}

void ConnectionController::stopCaptureTimer()
{
    if (m_captureTimer != nullptr) {
        m_captureTimer->stop();
    }
}

void ConnectionController::rollbackAfterFailure()
{
    if (m_capture == nullptr || !isCaptureMode(m_captureMode)) {
        return;
    }
    if (m_state != State::Failed) {
        return;
    }
    if (m_enableInFlight || m_disableInFlight) {
        return;
    }
    if (m_capture->state() == CaptureMode::State::Disconnected) {
        return;
    }
    m_pendingStartAfterDisable = false;
    m_pendingDisableAfterEnable = false;
    m_disableInFlight = true;
    m_capture->disableAsync();
}

void ConnectionController::cleanupAfterReadinessFailure()
{
    if (m_state != State::Failed) {
        return;
    }
    if (isCaptureMode(m_captureMode)) {
        m_captureEnabled = false;
        m_captureReady = false;
        if (!m_enableInFlight && !m_disableInFlight) {
            rollbackAfterFailure();
        }
        return;
    }
    if (m_core != nullptr
        && m_core->state() != XrayProcess::State::Idle
        && m_core->state() != XrayProcess::State::Failed) {
        m_core->stop();
    }
}

void ConnectionController::abortTunnelProbe()
{
    if (m_tunnelProbe != nullptr) {
        m_tunnelProbe->abort();
    }
    m_probeInFlight = false;
}

void ConnectionController::maybeStartTunnelProbe()
{
    if (m_state != State::Connecting || m_probeStarted || m_probeInFlight) {
        return;
    }

    if (isCaptureMode(m_captureMode)) {
        if (!m_captureEnabled || !m_captureReady) {
            return;
        }
    } else if (m_core == nullptr || !m_core->isRunning()) {
        return;
    }

    m_probeStarted = true;
    m_probeInFlight = true;
    appendLog(QStringLiteral(
        "[connect] Local readiness confirmed; probing tunnel through SOCKS port %1")
                  .arg(m_probePort));
    m_tunnelProbe->probe(QStringLiteral("127.0.0.1"),
                         static_cast<quint16>(m_probePort), m_probeUrl,
                         m_probeTimeoutMs, m_probeToken);
}

void ConnectionController::maybeReportOutboundIssue(const QString &line)
{
    if ((m_state != State::Connected && m_state != State::Connecting)
        || !looksLikeOutboundFailure(line)) {
        return;
    }
    const QString issue = Redact::logLine(line).trimmed().left(512);
    if (issue.isEmpty()) {
        return;
    }
    if (m_state == State::Connecting) {
        m_lastConnectingOutboundIssue = issue;
    }
    constexpr qint64 kOutboundIssueRateLimitMs = 2000;
    if (m_outboundIssueTimer.isValid()
        && m_outboundIssueTimer.elapsed() < kOutboundIssueRateLimitMs) {
        return;
    }
    m_outboundIssueTimer.restart();
    emit outboundIssue(QStringLiteral("Outbound traffic failure detected: %1").arg(issue));
}

QString ConnectionController::captureErrorCodeString(int errorCode)
{
    switch (static_cast<CaptureMode::ErrorCode>(errorCode)) {
    case CaptureMode::ErrorCode::None:
        return QString();
    case CaptureMode::ErrorCode::PeerRejected:
        return QStringLiteral("XE-CAPTURE-PEER-060");
    case CaptureMode::ErrorCode::HelperMissing:
    case CaptureMode::ErrorCode::HelperUnavailable:
    case CaptureMode::ErrorCode::UnsupportedPlatform:
        return QStringLiteral("XE-CAPTURE-HELPER-061");
    case CaptureMode::ErrorCode::Timeout:
        return QStringLiteral("XE-CAPTURE-TIMEOUT-062");
    case CaptureMode::ErrorCode::RulesRejected:
    case CaptureMode::ErrorCode::ApplyFailed:
    case CaptureMode::ErrorCode::ToolMissing:
        return QStringLiteral("XE-CAPTURE-APPLY-063");
    case CaptureMode::ErrorCode::RollbackFailed:
        return QStringLiteral("XE-CAPTURE-ROLLBACK-064");
    case CaptureMode::ErrorCode::Busy:
        return QStringLiteral("XE-CAPTURE-BUSY-065");
    case CaptureMode::ErrorCode::CoreFailed:
    case CaptureMode::ErrorCode::StateFailed:
    case CaptureMode::ErrorCode::Internal:
        return QString::fromLatin1(kCodeCaptureCore066);
    case CaptureMode::ErrorCode::Denied:
        return QStringLiteral("XE-CAPTURE-DENIED-067");
    case CaptureMode::ErrorCode::ProtocolError:
        return QStringLiteral("XE-CAPTURE-HELPER-061");
    case CaptureMode::ErrorCode::InvalidMode:
    case CaptureMode::ErrorCode::InvalidPort:
    case CaptureMode::ErrorCode::PortConflict:
    case CaptureMode::ErrorCode::InvalidOptions:
        return QString::fromLatin1(kCodeCapture026);
    }
    return QString::fromLatin1(kCodeCaptureCore066);
}

void ConnectionController::cleanupCaptureResidualAsync()
{
    if (m_capture == nullptr) {
        return;
    }
    m_capture->cleanupResidualAsync();
}

void ConnectionController::onCaptureCleanupFinished(quint64, bool cleaned, int code,
                                                    const QString &message)
{
    if (code == 0) {
        const bool cleanupConfirmed =
            cleaned
            || (m_capture != nullptr
                && m_capture->state() == CaptureMode::State::Disconnected
                && m_capture->lastErrorCode() == CaptureMode::ErrorCode::None);
        if (cleanupConfirmed) {
            m_rollbackFailed = false;
            m_captureMayHaveRules = false;
            m_exitCaptureWarning.clear();
        }
    }
    if (cleaned) {
        appendLog(QStringLiteral(
            "Cleaned residual capture rules left by a previous session"));
    } else if (code != 0) {
        const QString detail =
            isAsciiLogSafe(message) ? message.trimmed()
                                    : captureErrorCodeString(code);
        appendLog(QStringLiteral("Failed to clean residual capture rules: %1")
                      .arg(detail));
    }
}

void ConnectionController::disconnect()
{
    abortTunnelProbe();
    m_probeStarted = false;

    if (m_state == State::Disconnected) {
        appendLog(QStringLiteral("[info] Already disconnected"));
        return;
    }

    if (m_state == State::Failed) {
        const int capState =
            m_capture != nullptr
                ? static_cast<int>(m_capture->state())
                : static_cast<int>(CaptureMode::State::Disconnected);
        const bool captureResidual =
            m_capture != nullptr
            && (m_rollbackFailed || m_captureMayHaveRules
                || m_enableInFlight || m_disableInFlight
                || m_captureEnabled || m_captureReady
                || capState == static_cast<int>(CaptureMode::State::Preparing)
                || capState == static_cast<int>(CaptureMode::State::Active)
                || capState == static_cast<int>(CaptureMode::State::Stopping));
        m_activeProfile = {};
        m_configWritten = false;
        m_captureEnabled = false;
        m_captureReady = false;
        if (captureResidual) {
            // Rules may remain: retry rollback before reporting Disconnected.
            setState(State::Disconnecting);
            if (m_enableInFlight) {
                m_pendingStartAfterDisable = false;
                m_pendingDisableAfterEnable = true;
                appendLog(QStringLiteral(
                    "[capture] Waiting for the in-flight enable request before rollback"));
                return;
            }
            if (m_disableInFlight) {
                appendLog(QStringLiteral("[capture] Waiting for the in-flight rollback to finish"));
                return;
            }
            appendLog(QStringLiteral(
                "[capture] Retrying capture rollback after an unconfirmed previous rollback"));
            m_disableInFlight = true;
            m_capture->disableAsync();
            return;
        }
        m_pendingDisableAfterEnable = false;
        m_pendingStartAfterDisable = false;
        setState(State::Disconnected);
        return;
    }

    setState(State::Disconnecting);
    m_configWritten = false;

    const int capState = m_capture != nullptr
        ? static_cast<int>(m_capture->state())
        : static_cast<int>(CaptureMode::State::Disconnected);
    const bool captureInvolved = isCaptureMode(m_captureMode)
        || m_captureEnabled || m_enableInFlight || m_disableInFlight || m_captureReady
        || m_rollbackFailed || m_captureMayHaveRules
        || capState == static_cast<int>(CaptureMode::State::Preparing)
        || capState == static_cast<int>(CaptureMode::State::Active)
        || capState == static_cast<int>(CaptureMode::State::Stopping);

    if (!captureInvolved) {
        m_core->stop();
        return;
    }

    // Revert capture completely before reporting Disconnected.
    if (m_enableInFlight) {
        m_pendingStartAfterDisable = false;
        m_pendingDisableAfterEnable = true;
        appendLog(QStringLiteral("[capture] Cancelling the in-flight enable request"));
        return;
    }
    if (m_disableInFlight) {
        return;
    }

    m_disableInFlight = true;
    appendLog(QStringLiteral("[capture] Reverting capture rules for mode %1")
                  .arg(CaptureMode::modeKey(
                      static_cast<CaptureMode::Mode>(m_captureMode))));
    m_capture->disableAsync();
}

void ConnectionController::shutdownForExit()
{
    // This can be called by closeEvent, the exit action and the destructor.
    // Preserve the first rollback result and avoid reconnecting to a dead peer.
    if (m_shutdownStarted)
        return;
    m_shutdownStarted = true;
    abortTunnelProbe();
    m_probeStarted = false;
    m_probeInFlight = false;
    m_lastConnectingOutboundIssue.clear();
    stopCaptureTimer();
    m_exitCaptureWarning.clear();

    const int captureStateBefore =
        m_capture != nullptr
            ? static_cast<int>(m_capture->state())
            : static_cast<int>(CaptureMode::State::Disconnected);
    const bool captureActiveBefore =
        m_captureEnabled || m_captureReady
        || captureStateBefore == static_cast<int>(CaptureMode::State::Preparing)
        || captureStateBefore == static_cast<int>(CaptureMode::State::Active)
        || captureStateBefore == static_cast<int>(CaptureMode::State::Stopping);
    const bool residualRiskBefore = m_rollbackFailed || m_captureMayHaveRules;

    // Shutdown is intentional: detach callbacks before stopping children so
    // their synchronous state/stopped signals cannot enter the failure path.
    QObject::disconnect(m_capture, nullptr, this, nullptr);
    QObject::disconnect(m_core, nullptr, this, nullptr);
    QObject::connect(m_capture, &CaptureMode::cleanupFinished, this,
                     &ConnectionController::onCaptureCleanupFinished);

    // Stop capture first (including helper-managed xray and all rules), then
    // stop the local core process.
    if (m_capture != nullptr) {
        m_capture->shutdown();
    }
    if (m_core != nullptr) {
        m_core->shutdownForExit();
    }

    bool captureDirty = residualRiskBefore;
    if (m_capture != nullptr) {
        const bool cleanAfterShutdown =
            m_capture->state() == CaptureMode::State::Disconnected
            && m_capture->lastErrorCode() == CaptureMode::ErrorCode::None;
        const bool rollbackConfirmed = captureActiveBefore && cleanAfterShutdown;
        captureDirty = residualRiskBefore || captureActiveBefore;
        if (rollbackConfirmed) {
            captureDirty = false;
        }
    }

    m_captureEnabled = false;
    m_captureReady = false;
    m_enableInFlight = false;
    m_disableInFlight = false;
    m_pendingDisableAfterEnable = false;
    m_pendingStartAfterDisable = false;
    m_rollbackFailed = captureDirty;
    m_captureMayHaveRules = captureDirty;
    m_activeProfile = {};
    m_configWritten = false;
    m_pendingConfig = QJsonObject();
    m_outboundIssueTimer.invalidate();

    if (captureDirty) {
        QString detail =
            m_capture != nullptr ? m_capture->lastErrorMessage().trimmed() : QString();
        if (detail.isEmpty()) {
            detail = QStringLiteral(
                "Capture rollback was not confirmed during shutdown; capture rules may remain");
        }
        m_exitCaptureWarning = detail;
        const QString logDetail =
            isAsciiLogSafe(detail)
                ? detail.left(512)
                : QStringLiteral("Capture rollback was not confirmed during shutdown");
        const QString line =
            QStringLiteral("[warn] Capture shutdown retained dirty state: %1").arg(logDetail);
        AppLog::instance().warn(line);
        emit logLine(line);
        emit captureResidualStateRetained(detail);
    } else {
        m_captureTail.clear();
    }
    setState(State::Disconnected);
}

bool ConnectionController::persistConfigFile(const QJsonObject &config)
{
    const QString target = Paths::configFile();
    const auto saved = JsonStore::saveWithBackup(target, QJsonDocument(config));
    if (!saved) {
        fail(QString::fromLatin1(kCodeWrite050),
             QStringLiteral("配置文件写入失败：%1").arg(saved.error()),
             QStringLiteral("Failed to persist Xray configuration file"));
        return false;
    }

    m_configWritten = true;
    return true;
}

void ConnectionController::connect(const Profile &p, const Settings &s)
{
    if (m_state == State::Connecting || m_state == State::Connected
        || m_state == State::Disconnecting) {
        const QString detail =
            QStringLiteral("连接正在进行中（当前状态：%1）").arg(stateName(m_state));
        const QString line =
            QStringLiteral("[warn] %1 Connection request ignored in state %2")
                .arg(QString::fromLatin1(kCodeBusy031), englishStateKey(m_state));
        AppLog::instance().warn(line);
        emit logLine(line);
        m_lastErrorCode = QString::fromLatin1(kCodeBusy031);
        m_lastErrorDetail = detail;
        emit errorOccurred(detail, QString::fromLatin1(kCodeBusy031));
        return;
    }

    if (m_shutdownStarted) {
        // A desktop proxy restoration failure can keep the window open.
        // Restore normal callbacks before a subsequent connection attempt.
        QObject::disconnect(m_core, nullptr, this, nullptr);
        QObject::disconnect(m_capture, nullptr, this, nullptr);
        QObject::disconnect(m_tunnelProbe, nullptr, this, nullptr);
        QObject::disconnect(m_captureTimer, nullptr, this, nullptr);
        bindLifecycleSignals();
        m_shutdownStarted = false;
    }
    abortTunnelProbe();
    m_probeStarted = false;
    m_probeInFlight = false;
    m_outboundIssueTimer.invalidate();
    m_captureTail.clear();
    m_lastConnectingOutboundIssue.clear();
    m_exitCaptureWarning.clear();

    m_lastErrorCode.clear();
    m_lastErrorDetail.clear();

    // Snapshot probe settings at connect time.
    m_probeUrl = s.realDelayUrl();
    m_probeTimeoutMs = qBound(3000, s.realDelayTimeoutMs(), 15000);
    m_captureMode = qBound(Settings::kCaptureModeLocalOnly, s.captureMode(),
                           Settings::kCaptureModeRedirect);
    m_capturePort = 0;
    m_captureExcludeCidrs.clear();

    const QString corePath = s.corePath();
    if (corePath.trimmed().isEmpty()) {
        fail(QString::fromLatin1(kCodeNoPath020),
             QStringLiteral("尚未设置 Xray 内核：请点『内核』选择可执行文件"),
             QStringLiteral("Xray core path is not configured"));
        return;
    }

    if (p.id.trimmed().isEmpty() && p.server.trimmed().isEmpty()) {
        fail(QString::fromLatin1(kCodeNodeGone032),
             QStringLiteral("所选节点已不存在，请重新选择"),
             QStringLiteral("Selected profile is no longer available"));
        return;
    }
    QHostAddress serverAddress;
    const QString serverLiteral = p.server.trimmed();
    if (serverAddress.setAddress(serverLiteral)) {
        m_captureExcludeCidrs << serverLiteral
                                      + (serverAddress.protocol() == QAbstractSocket::IPv6Protocol
                                             ? QStringLiteral("/128")
                                             : QStringLiteral("/32"));
    }
    const bool profileSupported =
        p.supported && p.unsupportedReason.trimmed().isEmpty()
        && isKernelSupported(p.protocol);
    if (!profileSupported) {
        fail(QString::fromLatin1(kCodeNodeDisabled033),
             QStringLiteral("该节点当前内核不支持，无法连接（%1）")
                 .arg(p.unsupportedReason.isEmpty() ? protocolDisplayName(p.protocol)
                                                    : p.unsupportedReason),
             QStringLiteral("Selected profile is not supported by the current core"));
        return;
    }
    if (isCaptureMode(m_captureMode)) {
        // In capture modes the helper only hosts an xray binary in a whitelisted
        // directory. Fail locally before writing config or sending IPC.
        const QFileInfo coreInfo(corePath);
        const QString canonical = coreInfo.canonicalFilePath();
        if (canonical.isEmpty()) {
            fail(QString::fromLatin1(kCodeMissing021),
                 QStringLiteral("Xray 可执行文件不存在或无法解析：%1").arg(corePath),
                 QStringLiteral("Xray core executable is missing or cannot be resolved"));
            return;
        }
        QString pathError;
        if (!CaptureIpc::validateXrayPathString(canonical, &pathError).isEmpty()) {
            fail(QString::fromLatin1(kCodeCapture026), pathError,
                 QStringLiteral("Capture helper rejected the Xray core path"));
            return;
        }
    }

    m_pendingStartAfterDisable = false;
    m_pendingDisableAfterEnable = false;
    m_activeProfile = p;
    m_activeRoutingMode = s.routingMode();
    setState(State::Connecting);
    const QString profileIdForLog =
        isAsciiLogSafe(p.id) ? p.id.trimmed() : QStringLiteral("unspecified");
    appendLog(QStringLiteral("[connect] Preparing profile %1 (%2)")
                  .arg(profileIdForLog, protocolDisplayName(p.protocol)));

    int socksPort = 0;
    int httpPort = 0;
    QString portError;
    const bool transparentMode = ConfigBuilder::isTransparentCaptureMode(m_captureMode);
    const int reservedCapturePort = transparentMode ? s.capturePort() : 0;
    if (!ConfigBuilder::pickPortPair(s.socksPort(), s.httpPort(), &socksPort, &httpPort,
                                     &portError, s.apiPort(), reservedCapturePort)) {
        fail(QString::fromLatin1(kCodePort024),
             QStringLiteral("本地端口 %1–%2 与 %3–%4 范围内没有可用端口，"
                            "请释放端口或在设置里改端口")
                 .arg(s.socksPort())
                 .arg(s.socksPort() + ConfigBuilder::kMaxPortTries - 1)
                 .arg(s.httpPort())
                 .arg(s.httpPort() + ConfigBuilder::kMaxPortTries - 1),
             QStringLiteral("No available local SOCKS/HTTP port pair"));
        return;
    }
    m_socksPort = socksPort;
    m_httpPort = httpPort;
    appendLog(QStringLiteral("[connect] Local ports: socks=%1, http=%2")
                  .arg(socksPort)
                  .arg(httpPort));

    m_capturePort = reservedCapturePort;
    m_redirectRejectAllUdp = s.redirectRejectAllUdp();
    m_apiPort = s.apiPort();

    BuildOptions options;
    options.socksPort = socksPort;
    options.httpPort = httpPort;
    options.apiPort = s.apiPort();
    // The live speed display relies on the Xray stats API. Older settings
    // files may persist statsEnabled=false, so the connection never honors it.
    options.statsEnabled = true;
    options.routingMode = m_activeRoutingMode;
    options.allowLan = s.allowLan();
    options.dnsEnabled = s.dnsEnabled();
    options.dnsRemote = s.dnsRemote();
    options.dnsDirect = s.dnsDirect();
    options.muxEnabled = s.muxEnabled();
    options.allowInsecure = s.allowInsecure();
    options.customRules = RoutingRuleStore::shared().rules();
    options.adBlockEnabled = s.adBlockEnabled();
    options.dnsStrategy = s.dnsStrategy();
    options.geoAssetsAvailable = !XrayProcess::geoAssetDirectory(corePath).isEmpty();
    options.captureMode = m_captureMode;
    options.capturePort = transparentMode ? m_capturePort : 0;

    m_probePort = m_socksPort;
    m_probeToken.clear();
    if (m_activeRoutingMode != 2) {
        const int capturePort = transparentMode ? ConfigBuilder::effectiveCapturePort(options) : 0;
        for (int attempt = 0; attempt < ConfigBuilder::kMaxPortTries; ++attempt) {
            QTcpServer candidate;
            if (!candidate.listen(QHostAddress::LocalHost))
                break;
            const int port = candidate.serverPort();
            if (port != m_socksPort && port != m_httpPort && port != m_apiPort && port != capturePort) {
                options.probePort = port;
                break;
            }
        }
        if (options.probePort == 0) {
            fail(QString::fromLatin1(kCodePort024),
                 QStringLiteral("No free port for the local proxy health check"));
            return;
        }
        m_probePort = options.probePort;
        m_probeToken = QUuid::createUuid().toString(QUuid::WithoutBraces);
        options.probeToken = m_probeToken;
    }
    const BuildResult built = ConfigBuilder::build(p, options);
    if (!built.ok) {
        const QString code =
            built.errorCode.isEmpty() ? QString::fromLatin1(kCodeWrite050) : built.errorCode;
        fail(code, built.errorDetail,
             QStringLiteral("Config build failed (%1)").arg(code));
        return;
    }
    for (const QString &warning : built.warnings) {
        appendLog(englishConfigWarning(warning));
    }

    // Store the effective ports (not the raw zero) in CaptureMode::Options.
    if (transparentMode) {
        m_capturePort = built.capturePort;
        appendLog(QStringLiteral("[capture] Mode %1 (%2), transparent port %3")
                      .arg(CaptureMode::modeKey(
                          static_cast<CaptureMode::Mode>(m_captureMode)))
                      .arg(m_captureMode)
                      .arg(m_capturePort));
    } else if (m_captureMode == Settings::kCaptureModeTun) {
        m_capturePort = 0;
        appendLog(QStringLiteral("[capture] Mode %1 (%2), TUN has no transparent port")
                      .arg(CaptureMode::modeKey(
                          static_cast<CaptureMode::Mode>(m_captureMode)))
                      .arg(m_captureMode));
    } else {
        m_capturePort = 0;
    }
    emit capturePortChanged(m_capturePort);

    if (!persistConfigFile(built.config)) {
        return;
    }
    emit localPortsChanged(m_socksPort, m_httpPort);

    const QString canonical = QFileInfo(corePath).canonicalFilePath();
    m_corePath = canonical.isEmpty() ? QFileInfo(corePath).absoluteFilePath() : canonical;
    m_pendingConfig = built.config;

    prepareTarget();
}

void ConnectionController::prepareTarget()
{
    // Mode switches must fully remove old capture rules before enabling new ones.
    const int capState = m_capture != nullptr
        ? static_cast<int>(m_capture->state())
        : static_cast<int>(CaptureMode::State::Disconnected);
    const bool residue = m_captureEnabled || m_enableInFlight || m_captureReady
        || m_disableInFlight || m_rollbackFailed || m_captureMayHaveRules
        || capState == static_cast<int>(CaptureMode::State::Preparing)
        || capState == static_cast<int>(CaptureMode::State::Active)
        || capState == static_cast<int>(CaptureMode::State::Stopping);

    if (!residue) {
        startTarget();
        return;
    }

    appendLog(QStringLiteral(
        "[capture] Reverting previous capture before enabling the new mode"));
    m_pendingStartAfterDisable = true;
    m_captureEnabled = false;
    m_captureReady = false;

    if (m_enableInFlight) {
        m_pendingDisableAfterEnable = true;
        return;
    }
    if (m_disableInFlight) {
        return;
    }
    m_disableInFlight = true;
    m_capture->disableAsync();
}

void ConnectionController::startTarget()
{
    m_pendingStartAfterDisable = false;
    m_captureMayHaveRules = false;

    if (!isCaptureMode(m_captureMode)) {
        // Modes 0/1 run the local XrayProcess directly.
        m_core->setSocksPortHint(m_socksPort);
        m_core->start(m_corePath, m_pendingConfig);
        return;
    }

    // Modes 2/3/4 use the root helper to host xray and capture rules.
    CaptureMode::Options options;
    options.capturePort = (m_captureMode == Settings::kCaptureModeTproxy
                           || m_captureMode == Settings::kCaptureModeRedirect)
        ? m_capturePort
        : 0;
    options.socksPort = m_socksPort;
    options.httpPort = m_httpPort;
    options.apiPort = m_apiPort;
    options.xrayPath = m_corePath;
    options.mark = CaptureMode::kDefaultMark;
    options.tproxyMark = CaptureMode::kDefaultTproxyMark;
    options.routeTable = CaptureMode::kDefaultRouteTable;
    options.redirectRejectAllUdp = m_redirectRejectAllUdp;
    options.excludeCidrs = m_captureExcludeCidrs;
    options.backend = CaptureMode::Backend::Auto;

    const CaptureMode::Mode mode = static_cast<CaptureMode::Mode>(m_captureMode);
    QString error;
    const CaptureMode::ErrorCode code = CaptureMode::validateOptions(mode, options, &error);
    if (code != CaptureMode::ErrorCode::None) {
        fail(captureErrorCodeString(static_cast<int>(code)),
             error.isEmpty() ? QStringLiteral("接管参数非法") : error,
             QStringLiteral("Invalid capture options (%1)")
                 .arg(CaptureMode::errorCodeKey(code)));
        return;
    }

    m_enableInFlight = true;
    m_captureEnabled = false;
    m_captureReady = false;
    appendLog(QStringLiteral("[capture] Requesting helper enable for mode %1")
                  .arg(CaptureMode::modeKey(mode)));
    m_capture->enableAsync(mode, options, m_pendingConfig);
}

void ConnectionController::finishDisconnect()
{
    stopCaptureTimer();
    abortTunnelProbe();
    m_probeStarted = false;
    m_probeInFlight = false;
    m_lastConnectingOutboundIssue.clear();
    m_captureEnabled = false;
    m_captureReady = false;
    m_enableInFlight = false;
    m_disableInFlight = false;
    m_pendingDisableAfterEnable = false;
    m_pendingStartAfterDisable = false;
    m_rollbackFailed = false;
    m_captureMayHaveRules = false;
    m_activeProfile = {};
    m_configWritten = false;
    m_captureTail.clear();
    m_captureExcludeCidrs.clear();
    m_outboundIssueTimer.invalidate();
    setState(State::Disconnected);
}

// ---- Local core callbacks ----

void ConnectionController::onCoreStateChanged(int state)
{
    const auto coreState = static_cast<XrayProcess::State>(state);
    if (coreState == XrayProcess::State::Idle && m_state == State::Disconnecting) {
        finishDisconnect();
    }
}

void ConnectionController::onCoreReady()
{
    if (m_state != State::Connecting) {
        return;
    }
    appendLog(QStringLiteral(
        "[connect] Local core is ready (socks=%1, http=%2)")
                  .arg(m_socksPort)
                  .arg(m_httpPort));
    maybeStartTunnelProbe();
}

void ConnectionController::onCoreStopped(int exitCode)
{
    if (m_state == State::Disconnecting) {
        appendLog(QStringLiteral("[connect] Core stopped (exit=%1)").arg(exitCode));
        finishDisconnect();
        return;
    }
    if (m_state == State::Connected || m_state == State::Connecting) {
        fail(QString::fromLatin1(kCodeStart023),
             QStringLiteral("内核意外退出（exit=%1）").arg(exitCode),
             QStringLiteral("Core stopped unexpectedly (exit=%1)").arg(exitCode));
    }
}

void ConnectionController::onCoreError(const QString &message, const QString &code)
{
    const QString resolvedCode =
        code.isEmpty() ? QString::fromLatin1(kCodeWrite050) : code;
    adoptCoreFailure(message, resolvedCode);
}

void ConnectionController::onCoreLog(const QString &line)
{
    // XrayProcess already wrote AppLog for this line.
    emit logLine(line);
    maybeReportOutboundIssue(line);
}

// ---- Tunnel probe callbacks ----

void ConnectionController::onTunnelProbeFinished(int rttMs, int httpStatus)
{
    if (m_state != State::Connecting || !m_probeInFlight) {
        return;
    }
    m_probeInFlight = false;
    appendLog(QStringLiteral(
        "[connect] Tunnel probe succeeded (HTTP %1, RTT %2 ms)")
                  .arg(httpStatus)
                  .arg(rttMs));

    if (m_preConnectGate) {
        QString gateError;
        bool gateOk = false;
        try {
            gateOk = m_preConnectGate(&gateError);
        } catch (const std::exception &error) {
            gateOk = false;
            if (gateError.trimmed().isEmpty()) {
                gateError = QString::fromUtf8(error.what());
            }
        } catch (...) {
            gateOk = false;
            if (gateError.trimmed().isEmpty()) {
                gateError = QStringLiteral("Unknown pre-connect gate error");
            }
        }

        if (m_state != State::Connecting) {
            return;
        }
        if (!gateOk) {
            QString detail = gateError.trimmed();
            if (detail.isEmpty()) {
                detail = QStringLiteral(
                    "System proxy pre-connect gate rejected the connection");
            }
            const QString logDetail =
                isAsciiLogSafe(gateError)
                    ? gateError.trimmed()
                    : QStringLiteral(
                          "System proxy pre-connect gate rejected the connection");
            fail(QString::fromLatin1(kCodeSysProxy035), detail, logDetail);
            cleanupAfterReadinessFailure();
            return;
        }
    }

    if (m_state != State::Connecting) {
        return;
    }

    // Re-check local readiness after the (possibly event-processing) gate so
    // Connected is never reported for a core/capture that has already failed.
    if (isCaptureMode(m_captureMode)) {
        if (!m_captureEnabled || !m_captureReady) {
            fail(QString::fromLatin1(kCodeCaptureCore066),
                 QStringLiteral("接管内核在连接完成前已失效"),
                 QStringLiteral("Capture core became unavailable before connection completed"));
            cleanupAfterReadinessFailure();
            return;
        }
    } else if (m_core == nullptr || !m_core->isRunning()) {
        fail(QString::fromLatin1(kCodeStart023),
             QStringLiteral("内核在连接完成前已退出"),
             QStringLiteral("Core became unavailable before connection completed"));
        cleanupAfterReadinessFailure();
        return;
    }

    appendLog(QStringLiteral(
        "[connect] Pre-connect checks passed; connection established"));
    m_lastConnectingOutboundIssue.clear();
    setState(State::Connected);
}

void ConnectionController::onTunnelProbeFailed(const QString &reason)
{
    if (m_state != State::Connecting || !m_probeInFlight) {
        return;
    }
    m_probeInFlight = false;
    QString detail = reason.trimmed();
    if (detail.isEmpty()) {
        detail = QStringLiteral("Tunnel probe failed");
    }
    if (!m_lastConnectingOutboundIssue.isEmpty()
        && !detail.contains(m_lastConnectingOutboundIssue, Qt::CaseInsensitive)) {
        detail += QStringLiteral("; last outbound error: %1")
                      .arg(m_lastConnectingOutboundIssue.left(512));
    }
    fail(QString::fromLatin1(kCodeTunnel034), detail);
    cleanupAfterReadinessFailure();
}

// ---- Capture helper callbacks (all asynchronous) ----

void ConnectionController::onCaptureEnableFinished(quint64 requestId, int mode,
                                                   int errorCode, const QString &message)
{
    Q_UNUSED(requestId)
    if (!m_enableInFlight) {
        return;   // Stale callback after a timeout.
    }
    m_enableInFlight = false;
    stopCaptureTimer();

    if (errorCode != 0) {
        m_captureEnabled = false;
        m_captureReady = false;
        const QString code = captureErrorCodeString(errorCode);
        const auto captureError = static_cast<CaptureMode::ErrorCode>(errorCode);
        const bool localPreflight =
            captureError == CaptureMode::ErrorCode::InvalidMode
            || captureError == CaptureMode::ErrorCode::InvalidPort
            || captureError == CaptureMode::ErrorCode::PortConflict
            || captureError == CaptureMode::ErrorCode::InvalidOptions
            || captureError == CaptureMode::ErrorCode::UnsupportedPlatform
            || captureError == CaptureMode::ErrorCode::HelperMissing
            || captureError == CaptureMode::ErrorCode::Busy;
        // Any request that may have reached the helper could have partially
        // installed rules, so assume residue and roll back idempotently.
        m_captureMayHaveRules = m_captureMayHaveRules || !localPreflight;
        if (m_state != State::Disconnecting) {
            fail(code,
                 message.isEmpty() ? QStringLiteral("接管失败") : message,
                 captureStatusLogDetail(
                     QStringLiteral("Capture helper enable failed"), code, errorCode,
                     message));
        }
        // Failure must roll back so no capture rules remain.
        if (!m_disableInFlight) {
            m_disableInFlight = true;
            m_capture->disableAsync();
        }
        return;
    }

    m_captureEnabled = true;
    m_captureMayHaveRules = true;
    appendLog(QStringLiteral("[capture] Helper confirmed capture enable (mode %1)")
                  .arg(CaptureMode::modeKey(static_cast<CaptureMode::Mode>(mode))));

    if (m_state == State::Failed) {
        // Enable landed after another failure: preserve the primary error and roll back.
        m_captureReady = false;
        m_pendingStartAfterDisable = false;
        if (!m_disableInFlight) {
            m_disableInFlight = true;
            m_capture->disableAsync();
        }
        return;
    }

    if (m_pendingDisableAfterEnable || m_state == State::Disconnecting) {
        m_pendingDisableAfterEnable = false;
        if (!m_disableInFlight) {
            m_disableInFlight = true;
            m_capture->disableAsync();
        }
        return;
    }

    if (m_captureReady) {
        if (m_state == State::Connecting) {
            stopCaptureTimer();
            maybeStartTunnelProbe();
        }
        return;
    }
    appendLog(QStringLiteral("[capture] Waiting for the capture core to report ready"));
    armCaptureTimer(CaptureMode::kEnableTimeoutMs);
}

void ConnectionController::onCaptureDisableFinished(quint64 requestId, int errorCode,
                                                    const QString &message)
{
    Q_UNUSED(requestId)
    if (!m_disableInFlight) {
        return;
    }
    m_disableInFlight = false;
    stopCaptureTimer();
    m_captureEnabled = false;
    m_captureReady = false;

    if (errorCode != 0) {
        appendLog(captureStatusLogDetail(
            QStringLiteral("[capture] Disable failed; state file marked dirty"),
            captureErrorCodeString(errorCode), errorCode, message));
        if (static_cast<CaptureMode::ErrorCode>(errorCode)
            == CaptureMode::ErrorCode::RollbackFailed) {
            m_captureMayHaveRules = true;
        }
        m_rollbackFailed = m_captureMayHaveRules;
        if (!m_captureMayHaveRules) {
            if (m_state == State::Failed) {
                m_pendingDisableAfterEnable = false;
                m_pendingStartAfterDisable = false;
                return;
            }
            if (m_state == State::Disconnecting) {
                finishDisconnect();
                return;
            }
            if (m_state == State::Connecting) {
                startTarget();
                return;
            }
            return;
        }
        if (m_state == State::Failed) {
            m_pendingDisableAfterEnable = false;
            m_pendingStartAfterDisable = false;
            return;
        }
        if (m_state == State::Connecting || m_state == State::Connected) {
            m_pendingDisableAfterEnable = false;
            m_pendingStartAfterDisable = false;
            fail(QStringLiteral("XE-CAPTURE-ROLLBACK-064"),
                 message.isEmpty() ? QStringLiteral("撤销接管失败，规则可能残留") : message,
                 captureStatusLogDetail(
                     QStringLiteral("Capture rollback failed"),
                     QStringLiteral("XE-CAPTURE-ROLLBACK-064"), errorCode, message));
            return;
        }
        if (m_state == State::Disconnecting) {
            // Never report a fake disconnect while capture rules may remain.
            m_activeProfile = {};
            m_configWritten = false;
            m_pendingDisableAfterEnable = false;
            m_pendingStartAfterDisable = false;
            const QString detail =
                message.isEmpty()
                    ? QStringLiteral("撤销接管失败，规则可能残留；重启应用会自动清理")
                    : QStringLiteral("撤销接管失败，规则可能残留：%1").arg(message);
            if (!m_lastErrorCode.isEmpty()) {
                // Primary error was already reported; keep its code and avoid
                // emitting errorOccurred a second time.
                m_lastErrorDetail = detail;
                setState(State::Failed);
            } else {
                fail(QStringLiteral("XE-CAPTURE-ROLLBACK-064"), detail,
                     captureStatusLogDetail(
                         QStringLiteral("Capture rollback failed"),
                         QStringLiteral("XE-CAPTURE-ROLLBACK-064"), errorCode, message));
            }
        }
        return;
    }

    m_rollbackFailed = false;
    m_captureMayHaveRules = false;
    m_pendingDisableAfterEnable = false;

    if (m_state == State::Failed) {
        m_pendingStartAfterDisable = false;
        return;
    }
    if (m_pendingStartAfterDisable && m_state == State::Connecting) {
        // Mode switch: old capture is clean, now enable the new mode.
        startTarget();
        return;
    }
    if (m_state == State::Disconnecting) {
        finishDisconnect();
    }
}

void ConnectionController::onCaptureCoreReady(int capturePort)
{
    if (!isCaptureMode(m_captureMode)) {
        return;
    }
    m_captureMayHaveRules = true;
    if (m_captureMode == Settings::kCaptureModeTproxy
        || m_captureMode == Settings::kCaptureModeRedirect) {
        if (capturePort > 0 && capturePort != m_capturePort) {
            m_capturePort = capturePort;
            emit capturePortChanged(capturePort);
        }
        appendLog(QStringLiteral("[capture] Capture core is ready (transparent port %1)")
                      .arg(m_capturePort));
    } else {
        // TUN has no transparent port; report zero even if the helper supplied one.
        m_capturePort = 0;
        appendLog(QStringLiteral("[capture] Capture core is ready (TUN has no transparent port)"));
    }

    m_captureReady = true;
    if (m_state == State::Connecting && m_captureEnabled
        && !m_disableInFlight && !m_pendingDisableAfterEnable
        && !m_pendingStartAfterDisable) {
        stopCaptureTimer();
        maybeStartTunnelProbe();
    }
}

void ConnectionController::onCaptureCoreExited(int exitCode)
{
    if (!isCaptureMode(m_captureMode)) {
        return;
    }
    if (m_state != State::Connected && m_state != State::Connecting) {
        return;
    }
    if (!m_enableInFlight) {
        stopCaptureTimer();
    }
    m_captureEnabled = false;
    m_captureReady = false;

    // CaptureMode::lastErrorMessage() already carries the helper's core tail
    // (when the helper supplied one). Keep it verbatim so diagnostics are not
    // duplicated or lost.
    QString detail = m_capture != nullptr ? m_capture->lastErrorMessage().trimmed()
                                          : QString();
    if (detail.isEmpty()) {
        detail = QStringLiteral("接管内核已退出（exit=%1），接管规则已由助手回滚").arg(exitCode);
    } else if (!detail.contains(QStringLiteral("exit=%1").arg(exitCode))) {
        detail = QStringLiteral("接管内核已退出（exit=%1）；%2").arg(exitCode).arg(detail);
    }
    const QString logDetail =
        isAsciiLogSafe(detail)
            ? detail
            : QStringLiteral("Capture core exited (exit=%1)").arg(exitCode);
    fail(QString::fromLatin1(kCodeCaptureCore066), detail, logDetail);
    if (!m_enableInFlight && !m_disableInFlight) {
        QTimer::singleShot(0, this, &ConnectionController::rollbackAfterFailure);
    }
}

void ConnectionController::onCaptureHelperUnavailable(const QString &reason)
{
    if (reason.isEmpty()) {
        return;
    }
    if (!isCaptureMode(m_captureMode)) {
        appendLog(QStringLiteral("[capture] Helper unavailable: %1")
                      .arg(isAsciiLogSafe(reason)
                               ? reason.trimmed()
                               : QStringLiteral("reason unavailable")));
        return;
    }
    if (m_state != State::Connected && m_state != State::Connecting) {
        return;
    }
    if ((!m_captureEnabled && !m_captureReady) || m_enableInFlight || m_disableInFlight) {
        return;
    }

    stopCaptureTimer();
    m_captureEnabled = false;
    m_captureReady = false;
    fail(QStringLiteral("XE-CAPTURE-HELPER-061"), reason,
         QStringLiteral("Capture helper became unavailable"));
    if (m_state == State::Failed) {
        QTimer::singleShot(0, this, &ConnectionController::rollbackAfterFailure);
    }
}

void ConnectionController::onCaptureLog(const QString &line)
{
    AppLog::Level level = AppLog::Level::Info;
    if (line.contains(QStringLiteral("[Error]"), Qt::CaseInsensitive)) {
        level = AppLog::Level::Error;
    } else if (line.contains(QStringLiteral("[Warning]"), Qt::CaseInsensitive)) {
        level = AppLog::Level::Warn;
    } else if (line.contains(QStringLiteral("[Info]"), Qt::CaseInsensitive)) {
        level = AppLog::Level::Info;
    }
    AppLog::instance().log(level, line);
    emit logLine(line);
    if (!line.trimmed().isEmpty()) {
        m_captureTail = Redact::logLine(line).right(512);
    }
    maybeReportOutboundIssue(line);
}

void ConnectionController::onCaptureStateChanged(int state)
{
    const auto captureState = static_cast<CaptureMode::State>(state);
    if (captureState != CaptureMode::State::Failed) {
        // Do not clear m_disableInFlight here: CaptureMode emits
        // stateChanged(Disconnected) before disableFinished.
        return;
    }
    if (m_enableInFlight || m_disableInFlight) {
        // The corresponding finished callback will carry the error code.
        return;
    }
    if (!isCaptureMode(m_captureMode)) {
        return;
    }
    if (m_state != State::Connected && m_state != State::Connecting) {
        return;
    }
    if (!m_captureEnabled && !m_captureReady) {
        return;
    }

    stopCaptureTimer();
    m_captureEnabled = false;
    m_captureReady = false;
    int errorCode = m_capture != nullptr
        ? static_cast<int>(m_capture->lastErrorCode())
        : static_cast<int>(CaptureMode::ErrorCode::Internal);
    if (errorCode == static_cast<int>(CaptureMode::ErrorCode::None)) {
        errorCode = static_cast<int>(CaptureMode::ErrorCode::HelperUnavailable);
    }
    QString code = captureErrorCodeString(errorCode);
    if (code.isEmpty()) {
        code = QString::fromLatin1(kCodeCaptureCore066);
    }
    QString detail = m_capture != nullptr ? m_capture->lastErrorMessage() : QString();
    if (detail.isEmpty()) {
        detail = QStringLiteral("接管助手异常，接管状态已失效");
    }
    fail(code, detail,
         captureStatusLogDetail(
             QStringLiteral("Capture state became failed"), code, errorCode,
             QString()));
    if (m_state == State::Failed && !m_enableInFlight && !m_disableInFlight) {
        QTimer::singleShot(0, this, &ConnectionController::rollbackAfterFailure);
    }
}

void ConnectionController::onCaptureTimeout()
{
    if (m_enableInFlight) {
        m_enableInFlight = false;
        m_captureEnabled = false;
        m_captureReady = false;
        m_captureMayHaveRules = true;
        const QString logDetail =
            QStringLiteral("Capture helper enable timed out after %1 ms")
                .arg(CaptureMode::kEnableTimeoutMs);
        if (m_state != State::Disconnecting && m_state != State::Failed) {
            fail(QStringLiteral("XE-CAPTURE-TIMEOUT-062"),
                 QStringLiteral("接管助手启用超时，已请求回滚"), logDetail);
        } else {
            appendLog(QStringLiteral("[capture] %1; rolling back").arg(logDetail));
        }
        if (!m_disableInFlight) {
            m_disableInFlight = true;
            m_capture->disableAsync();
        }
        return;
    }
    if (m_disableInFlight) {
        m_disableInFlight = false;
        m_captureEnabled = false;
        m_captureReady = false;
        appendLog(QStringLiteral(
            "[capture] Disable timed out; the helper heartbeat will roll back rules"));
        if (m_pendingStartAfterDisable && m_state == State::Connecting) {
            m_pendingStartAfterDisable = false;
            m_pendingDisableAfterEnable = false;
            m_rollbackFailed = m_captureMayHaveRules;
            fail(QStringLiteral("XE-CAPTURE-TIMEOUT-062"),
                 QStringLiteral("撤销旧接管超时，已中止切换以避免规则叠加"),
                 QStringLiteral("Capture disable timed out; mode switch aborted"));
            return;
        }
        if (m_state == State::Disconnecting) {
            m_rollbackFailed = m_captureMayHaveRules;
            m_activeProfile = {};
            m_configWritten = false;
            m_pendingDisableAfterEnable = false;
            m_pendingStartAfterDisable = false;
            const QString detail =
                QStringLiteral("撤销接管超时，规则可能残留；重启应用会自动清理");
            if (!m_lastErrorCode.isEmpty()) {
                m_lastErrorDetail = detail;
                setState(State::Failed);
            } else {
                fail(QStringLiteral("XE-CAPTURE-TIMEOUT-062"), detail,
                     QStringLiteral("Capture disable timed out; rules may remain"));
            }
        } else if (m_state == State::Failed) {
            m_rollbackFailed = m_captureMayHaveRules;
        }
        return;
    }
    // Capture core readiness timeout: fail and roll back.
    if (m_state == State::Connecting && m_captureEnabled && !m_captureReady) {
        m_captureEnabled = false;
        fail(QString::fromLatin1(kCodeCaptureCore066),
             QStringLiteral("接管内核在 %1s 内未就绪")
                 .arg(CaptureMode::kEnableTimeoutMs / 1000),
             QStringLiteral("Capture core did not become ready within %1 ms")
                 .arg(CaptureMode::kEnableTimeoutMs));
        if (!m_disableInFlight) {
            m_disableInFlight = true;
            m_capture->disableAsync();
        }
    }
}
