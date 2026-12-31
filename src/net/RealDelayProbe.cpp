#include "RealDelayProbe.h"

#include "ConfigBuilder.h"
#include "JsonStore.h"
#include "Paths.h"
#include "ProbeHttp.h"
#include "Settings.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QMutex>
#include <QMutexLocker>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QProcess>
#include <QSet>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QThread>
#include <QUrl>
#include <QUuid>

#ifdef Q_OS_UNIX
#include <signal.h>
#include <sys/types.h>
#include <unistd.h>
#endif
#ifdef Q_OS_LINUX
#include <sys/prctl.h>
#endif

namespace {

constexpr char kPortAllocationError[] = "XE-CORE-PORT-024";
constexpr qsizetype kMaxCoreOutputBytes = 16 * 1024;
constexpr int kMaxFailureOutputChars = 2048;

QString makeProbeConfigPath()
{
    return Paths::runtimeDir() + QStringLiteral("/real-delay-%1.json")
                                    .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
}

QMutex &portReservationMutex()
{
    static QMutex mutex;
    return mutex;
}

QSet<int> &reservedProbePorts()
{
    static QSet<int> ports;
    return ports;
}

bool probePortAvailable(int port)
{
    QTcpServer probe;
    if (!probe.listen(QHostAddress::LocalHost, static_cast<quint16>(port)))
        return false;
    probe.close();
    return true;
}

bool reserveProbePortPair(int socksBase, int httpBase, int *socksPort, int *httpPort,
                          QString *errorCode)
{
    if (socksPort == nullptr || httpPort == nullptr) {
        if (errorCode != nullptr)
            *errorCode = QString::fromLatin1(kPortAllocationError);
        return false;
    }
    if (socksBase < 1 || socksBase > ConfigBuilder::kMaxLocalPort
        || httpBase < 1 || httpBase > ConfigBuilder::kMaxLocalPort) {
        if (errorCode != nullptr)
            *errorCode = QString::fromLatin1(kPortAllocationError);
        return false;
    }

    QMutexLocker locker(&portReservationMutex());
    QSet<int> &reserved = reservedProbePorts();

    // Retiring probes still own their leases. Do not count those against
    // the budget for trying ports that may be occupied by other processes.
    const int scanLimit = ConfigBuilder::kMaxPortTries + reserved.size();
    int socks = -1;
    for (int offset = 0; offset < scanLimit; ++offset) {
        const int candidate = socksBase + offset;
        if (candidate > ConfigBuilder::kMaxLocalPort)
            break;
        if (reserved.contains(candidate))
            continue;
        if (probePortAvailable(candidate)) {
            socks = candidate;
            break;
        }
    }
    if (socks < 0) {
        if (errorCode != nullptr)
            *errorCode = QString::fromLatin1(kPortAllocationError);
        return false;
    }

    int http = -1;
    for (int offset = 0; offset < scanLimit; ++offset) {
        const int candidate = httpBase + offset;
        if (candidate > ConfigBuilder::kMaxLocalPort)
            break;
        if (candidate == socks || reserved.contains(candidate))
            continue;
        if (probePortAvailable(candidate)) {
            http = candidate;
            break;
        }
    }
    if (http < 0) {
        if (errorCode != nullptr)
            *errorCode = QString::fromLatin1(kPortAllocationError);
        return false;
    }

    reserved.insert(socks);
    reserved.insert(http);
    *socksPort = socks;
    *httpPort = http;
    if (errorCode != nullptr)
        errorCode->clear();
    return true;
}

void releaseProbePortPair(int socksPort, int httpPort)
{
    if (socksPort <= 0 && httpPort <= 0)
        return;
    QMutexLocker locker(&portReservationMutex());
    QSet<int> &reserved = reservedProbePorts();
    if (socksPort > 0)
        reserved.remove(socksPort);
    if (httpPort > 0)
        reserved.remove(httpPort);
}

} // namespace

RealDelayProbe::RealDelayProbe(QObject *parent)
    : QObject(parent)
{
}

RealDelayProbe::~RealDelayProbe()
{
    abort();
}

bool RealDelayProbe::statusIsUsable(int httpStatus)
{
    return ProbeHttp::usableStatus(httpStatus);
}

void RealDelayProbe::probe(const QString &corePath, const Profile &profile,
                           const QString &testUrl, int timeoutMs)
{
    abort();
    m_done = false;
    m_failure = ProbeFailure::None;
    const quint64 generation = ++m_generation;
    m_corePath = corePath.trimmed();
    m_profile = profile;
    m_testUrl = testUrl.trimmed();
    m_timeoutMs = qBound(1000, timeoutMs, 60000);
    m_socksPort = 0;
    m_httpPort = 0;
    m_configPath.clear();
    m_coreOutput.clear();
    m_pollSocketElapsed.invalidate();

    if (m_corePath.isEmpty() || !QFileInfo::exists(m_corePath)
        || !QFileInfo(m_corePath).isExecutable()) {
        fail(ProbeFailure::Core, QStringLiteral("未找到可执行的 Xray 内核，无法进行真代理测速"));
        return;
    }
    const QUrl url(m_testUrl);
    if (!url.isValid()
        || (url.scheme() != QLatin1String("http") && url.scheme() != QLatin1String("https"))
        || url.host().isEmpty()) {
        fail(ProbeFailure::Configuration, QStringLiteral("测速 URL 无效：%1").arg(m_testUrl));
        return;
    }

    QString portError;
    if (!reserveProbePortPair(23000, 24000, &m_socksPort, &m_httpPort, &portError)) {
        fail(ProbeFailure::Core, QStringLiteral("无法为测速内核分配本地端口：%1").arg(portError));
        return;
    }

    BuildOptions options;
    options.socksPort = m_socksPort;
    options.httpPort = m_httpPort;
    options.statsEnabled = false;
    options.routingMode = 1;
    options.allowLan = false;
    options.muxEnabled = false;
    options.geoAssetsAvailable = false;
    // Use Xray's own DNS client with the configured direct upstream (routed
    // directly by ConfigBuilder) so a temporary probe core does not wait on a
    // slow or unavailable systemd-resolved path and never recurses through
    // its own proxy outbound.
    options.dnsEnabled = true;
    options.dnsRemote.clear();
    const QString configuredDns = Settings::instance().dnsDirect().trimmed();
    QHostAddress dnsAddress;
    options.dnsDirect =
        dnsAddress.setAddress(configuredDns) && !dnsAddress.isNull()
                && !dnsAddress.isLoopback()
            ? configuredDns
            : QStringLiteral("223.5.5.5");

    const BuildResult built = ConfigBuilder::build(m_profile, options);
    if (!built.ok) {
        fail(ProbeFailure::Configuration, QStringLiteral("测速配置生成失败：%1 %2").arg(built.errorCode, built.errorDetail));
        return;
    }

    m_configPath = makeProbeConfigPath();
    if (auto saved = JsonStore::writeObject(m_configPath, built.config); !saved) {
        fail(ProbeFailure::Configuration, QStringLiteral("测速配置写入失败：%1").arg(saved.error()));
        return;
    }

    m_startupTimer = new QTimer(this);
    m_startupTimer->setSingleShot(true);
    connect(m_startupTimer, &QTimer::timeout, this, [this, generation] {
        if (m_done || generation != m_generation)
            return;
        fail(ProbeFailure::Core, QStringLiteral("临时内核启动超时（%1 ms 内本地端口未监听）").arg(kStartupTimeoutMs));
    });

    m_pollTimer = new QTimer(this);
    m_pollTimer->setInterval(120);
    connect(m_pollTimer, &QTimer::timeout, this, [this, generation] {
        if (m_done || generation != m_generation)
            return;
        pollPort();
    });

    auto *process = new QProcess(this);
    m_proc = process;
    QPointer<QProcess> processGuard(process);
    process->setProcessChannelMode(QProcess::MergedChannels);
    connect(process, &QProcess::readyRead, this, [this, process, processGuard, generation] {
        if (!processGuard || m_proc != process || m_done || generation != m_generation)
            return;
        drainCoreOutput();
    });
    connect(process, &QProcess::errorOccurred, this,
            [this, process, processGuard, generation](QProcess::ProcessError error) {
                if (!processGuard || m_proc != process || m_done
                    || generation != m_generation) {
                    return;
                }
                if (error == QProcess::Crashed)
                    return;
                drainCoreOutput();
                fail(ProbeFailure::Core, QStringLiteral("临时内核启动失败：%1").arg(process->errorString()));
            });
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process, processGuard, generation](int exitCode, QProcess::ExitStatus) {
                if (!processGuard || m_proc != process || m_done
                    || generation != m_generation) {
                    return;
                }
                drainCoreOutput();
                fail(ProbeFailure::Core, QStringLiteral("临时内核提前退出（退出码 %1），节点可能不可用").arg(exitCode));
            });

#ifdef Q_OS_LINUX
    const pid_t parentPid = static_cast<pid_t>(QCoreApplication::applicationPid());
    process->setChildProcessModifier([parentPid]() {
        ::prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (::getppid() != parentPid)
            ::_exit(127);
    });
#endif

    process->start(m_corePath, {QStringLiteral("-c"), m_configPath});
    if (m_done || generation != m_generation)
        return;
    m_startupTimer->start(kStartupTimeoutMs);
    m_pollTimer->start();
}

void RealDelayProbe::pollPort()
{
    if (m_done || !m_proc || m_proc->state() != QProcess::Running)
        return;
    if (m_socket) {
        if (m_socket->state() == QAbstractSocket::ConnectedState)
            return;
        if (m_socket->state() == QAbstractSocket::ConnectingState
            && m_pollSocketElapsed.isValid() && m_pollSocketElapsed.elapsed() < 400) {
            return;
        }
        QTcpSocket *stale = m_socket;
        m_socket = nullptr;
        QObject::disconnect(stale, nullptr, this, nullptr);
        stale->abort();
        stale->deleteLater();
    }

    const quint64 generation = m_generation;
    auto *socket = new QTcpSocket(this);
    m_socket = socket;
    QPointer<QTcpSocket> socketGuard(socket);
    m_pollSocketElapsed.start();
    connect(socket, &QTcpSocket::connected, this, [this, socket, socketGuard, generation] {
        if (!socketGuard || m_socket != socket)
            return;
        m_socket = nullptr;
        QObject::disconnect(socket, nullptr, this, nullptr);
        socket->abort();
        socket->deleteLater();
        if (m_done || generation != m_generation || m_reply != nullptr)
            return;
        if (m_pollTimer)
            m_pollTimer->stop();
        sendRequest();
    });
    connect(socket, &QTcpSocket::errorOccurred, this,
            [this, socket, socketGuard](QAbstractSocket::SocketError) {
                if (!socketGuard || m_socket != socket)
                    return;
                m_socket = nullptr;
                QObject::disconnect(socket, nullptr, this, nullptr);
                socket->deleteLater();
            });
    socket->connectToHost(QHostAddress::LocalHost, static_cast<quint16>(m_socksPort));
}

void RealDelayProbe::sendRequest()
{
    if (m_done || m_reply != nullptr)
        return;
    if (m_startupTimer)
        m_startupTimer->stop();

    m_net = new QNetworkAccessManager(this);
    m_net->setProxy(QNetworkProxy(QNetworkProxy::Socks5Proxy, QStringLiteral("127.0.0.1"),
                                  static_cast<quint16>(m_socksPort)));
    // A transfer inactivity timeout alone cannot bound a trickling response.
    QTimer::singleShot(m_timeoutMs, this, [this, generation = m_generation] {
        if (m_done || generation != m_generation || !m_reply)
            return;
        if (m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).isValid())
            fail(ProbeFailure::Network, QStringLiteral("Incomplete proxy response"));
        else
            fail(ProbeFailure::Timeout, QStringLiteral("Proxy request timed out"));
    });

    QNetworkRequest request{QUrl(m_testUrl)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Xraya/0.1.0"));

    const quint64 generation = m_generation;
    m_elapsed.start();
    QNetworkReply *reply = m_net->get(request);
    m_reply = reply;
    QPointer<QNetworkReply> replyGuard(reply);
    auto *body = new ProbeHttp::Body(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, replyGuard, generation, body] {
        if (!replyGuard || m_done || generation != m_generation || m_reply != reply)
            return;
        m_reply = nullptr;
        QObject::disconnect(reply, nullptr, this, nullptr);
        const bool tooLarge = body->drainExceedsLimit(reply);
        const QNetworkReply::NetworkError networkError = reply->error();
        const QString networkErrorText = reply->errorString();
        const int status =
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();
        if (tooLarge) {
            fail(ProbeFailure::Network, QStringLiteral("代理响应体超过 2 MiB 限制"));
            return;
        }
        if (ProbeHttp::transportFailed(status, networkError)) {
            ProbeFailure failure = ProbeFailure::Network;
            if (networkError == QNetworkReply::TimeoutError)
                failure = ProbeFailure::Timeout;
            else if (networkError == QNetworkReply::HostNotFoundError)
                failure = ProbeFailure::Resolution;
            else if (networkError == QNetworkReply::ConnectionRefusedError)
                failure = ProbeFailure::Refused;
            fail(failure, QStringLiteral("代理请求失败：%1").arg(networkErrorText));
            return;
        }
        if (!statusIsUsable(status)) {
            fail(ProbeFailure::Network, QStringLiteral("代理请求返回异常 HTTP 状态：%1").arg(status));
            return;
        }
        const int rttMs = static_cast<int>(m_elapsed.elapsed());
        m_done = true;
        ++m_generation;
        cleanup();
        emit finished(rttMs);
    });
}

void RealDelayProbe::drainCoreOutput()
{
    if (!m_proc)
        return;
    appendCoreOutput(m_proc->readAll());
}

void RealDelayProbe::appendCoreOutput(const QByteArray &bytes)
{
    if (bytes.isEmpty())
        return;
    m_coreOutput.append(bytes);
    if (m_coreOutput.size() > kMaxCoreOutputBytes)
        m_coreOutput = m_coreOutput.right(kMaxCoreOutputBytes);
}

QString RealDelayProbe::failureReasonWithOutput(const QString &reason) const
{
    QString output = QString::fromUtf8(m_coreOutput).simplified();
    if (output.isEmpty())
        return reason;
    if (output.size() > kMaxFailureOutputChars)
        output = output.right(kMaxFailureOutputChars);
    return QStringLiteral("%1\n%2").arg(reason, output);
}

void RealDelayProbe::fail(ProbeFailure failure, const QString &reason)
{
    if (m_done)
        return;
    m_done = true;
    m_failure = failure;
    drainCoreOutput();
    const QString detailedReason = failureReasonWithOutput(reason);
    ++m_generation;
    cleanup();
    emit failed(detailedReason);
}

void RealDelayProbe::abort()
{
    const bool hasResources =
        m_proc != nullptr || m_reply != nullptr || m_socket != nullptr || m_net != nullptr
        || m_startupTimer != nullptr || m_pollTimer != nullptr || !m_configPath.isEmpty()
        || m_socksPort != 0 || m_httpPort != 0;
    if (m_done && !hasResources)
        return;
    m_done = true;
    ++m_generation;
    cleanup();
}

void RealDelayProbe::cleanup()
{
    if (m_startupTimer) {
        m_startupTimer->stop();
        m_startupTimer->disconnect(this);
        m_startupTimer->deleteLater();
        m_startupTimer = nullptr;
    }
    if (m_pollTimer) {
        m_pollTimer->stop();
        m_pollTimer->disconnect(this);
        m_pollTimer->deleteLater();
        m_pollTimer = nullptr;
    }

    if (m_reply) {
        QNetworkReply *reply = m_reply;
        m_reply = nullptr;
        QObject::disconnect(reply, nullptr, this, nullptr);
        reply->abort();
        reply->deleteLater();
    }
    if (m_net) {
        m_net->deleteLater();
        m_net = nullptr;
    }
    if (m_socket) {
        QTcpSocket *socket = m_socket;
        m_socket = nullptr;
        QObject::disconnect(socket, nullptr, this, nullptr);
        socket->abort();
        socket->deleteLater();
    }
    if (m_proc) {
        QProcess *process = m_proc;
        m_proc = nullptr;
        QObject::disconnect(process, nullptr, this, nullptr);
        if (process->state() == QProcess::NotRunning) {
            process->deleteLater();
        } else {
            // A disposable probe has no persistent state to flush. Keep the
            // port lease alive until Qt reaps the child, even if the probe or
            // window has already been destroyed. Never wait on the UI thread.
            auto *app = QCoreApplication::instance();
            process->setParent(app && app->thread() == process->thread() ? app : nullptr);
            process->setObjectName(QStringLiteral("retiringLatencyCore"));
            connect(process, &QProcess::stateChanged, process,
                    [process, socks = m_socksPort, http = m_httpPort](QProcess::ProcessState state) {
                if (state == QProcess::NotRunning) {
                    releaseProbePortPair(socks, http);
                    process->deleteLater();
                }
            });
            m_socksPort = m_httpPort = 0;
            if (process->state() == QProcess::Starting)
                connect(process, &QProcess::started, process, &QProcess::kill);
            process->kill();
        }
    }
    if (!m_configPath.isEmpty()) {
        QFile::remove(m_configPath);
        m_configPath.clear();
    }
    releaseProbePortPair(m_socksPort, m_httpPort);
    m_socksPort = 0;
    m_httpPort = 0;
    m_coreOutput.clear();
    m_pollSocketElapsed.invalidate();
}
