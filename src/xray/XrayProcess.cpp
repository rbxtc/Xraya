#include "XrayProcess.h"

#include "AppLog.h"
#include "Paths.h"
#include "Redact.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QProcess>
#include <QSaveFile>
#include <QStringList>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>

#ifdef Q_OS_UNIX
#  include <signal.h>
#  include <sys/types.h>
#  include <unistd.h>
#endif
#ifdef Q_OS_LINUX
#  include <sys/prctl.h>
#endif

namespace {

constexpr char kCodeMissing021[] = "XE-CORE-MISSING-021";
constexpr char kCodeStart023[] = "XE-CORE-START-023";
[[maybe_unused]] constexpr char kCodePort024[] = "XE-CORE-PORT-024";
constexpr char kCodeBusy031[] = "XE-CONN-BUSY-031";

constexpr char kTestPrefix[] = "[test] ";
constexpr int kMaxDiagnostic = 32 * 1024;
constexpr int kMaxBufferedBytes = 64 * 1024;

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

QString defaultFailureLogDetail(const QString &code)
{
    if (code == QLatin1String(kCodeMissing021)) {
        return QStringLiteral("Xray core executable is unavailable");
    }
    if (code == QLatin1String(kCodeStart023)) {
        return QStringLiteral("Xray core failed to start or exited unexpectedly");
    }
    if (code == QLatin1String(kCodeBusy031)) {
        return QStringLiteral("Another Xraya instance is already running");
    }
    if (code == QLatin1String(kCodePort024)) {
        return QStringLiteral("Local inbound port is unavailable");
    }
    return QStringLiteral("Xray core operation failed");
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

QString stateKey(XrayProcess::State state)
{
    switch (state) {
    case XrayProcess::State::Idle:     return QStringLiteral("Idle");
    case XrayProcess::State::Starting: return QStringLiteral("Starting");
    case XrayProcess::State::Running:  return QStringLiteral("Running");
    case XrayProcess::State::Stopping: return QStringLiteral("Stopping");
    case XrayProcess::State::Failed:   return QStringLiteral("Failed");
    }
    return QStringLiteral("Unknown");
}

void configureChildForParentDeath(QProcess *process)
{
#ifdef Q_OS_LINUX
    if (process == nullptr) {
        return;
    }
    const qint64 parentPid = QCoreApplication::applicationPid();
    process->setChildProcessModifier([parentPid]() {
        ::prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (parentPid > 0 && ::getppid() != static_cast<pid_t>(parentPid)) {
            ::_exit(127);
        }
    });
#else
    Q_UNUSED(process);
#endif
}

void applyAssetEnvironment(QProcess *process, const QString &corePath)
{
    if (process == nullptr) {
        return;
    }
    const QString dir = XrayProcess::geoAssetDirectory(corePath);
    if (dir.isEmpty()) {
        return;
    }
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("XRAY_LOCATION_ASSET"), dir);
    process->setProcessEnvironment(env);
}

} // namespace

XrayProcess::XrayProcess(QObject *parent)
    : QObject(parent)
    , m_lock(new QLockFile(Paths::lockFile()))
{
    m_lock->setStaleLockTime(0);

    m_readyTimer = new QTimer(this);
    m_readyTimer->setSingleShot(true);
    m_readyTimer->setInterval(m_readyTimeoutMs);
    connect(m_readyTimer, &QTimer::timeout, this, &XrayProcess::onReadyTimeout);

    m_probeTimer = new QTimer(this);
    m_probeTimer->setInterval(m_probeIntervalMs);
    connect(m_probeTimer, &QTimer::timeout, this, &XrayProcess::probePorts);

    m_probeCycleTimer = new QTimer(this);
    m_probeCycleTimer->setSingleShot(true);
    m_probeCycleTimer->setInterval(m_probeCycleTimeoutMs);
    connect(m_probeCycleTimer, &QTimer::timeout, this, [this]() {
        if (m_state == State::Starting && m_probeCycleInFlight) {
            finishProbeCycle(false);
        }
    });

    m_testTimer = new QTimer(this);
    m_testTimer->setSingleShot(true);
    m_testTimer->setInterval(m_testTimeoutMs);
    connect(m_testTimer, &QTimer::timeout, this, [this]() {
        onTestTimeout(m_generation);
    });
}

XrayProcess::~XrayProcess()
{
    teardownProcessesSilently();
    removePidFile();
    releaseSingleInstanceLock();
    delete m_lock;
    m_lock = nullptr;
}

void XrayProcess::setReadyTimeoutMsForTesting(int timeoutMs)
{
    m_readyTimeoutMs = qMax(100, timeoutMs);
    if (m_readyTimer != nullptr) {
        m_readyTimer->setInterval(m_readyTimeoutMs);
    }
}

void XrayProcess::stopRuntimeTimers()
{
    if (m_readyTimer != nullptr) {
        m_readyTimer->stop();
    }
    if (m_probeTimer != nullptr) {
        m_probeTimer->stop();
    }
    if (m_probeCycleTimer != nullptr) {
        m_probeCycleTimer->stop();
    }
}

void XrayProcess::stopAllTimers()
{
    stopRuntimeTimers();
    if (m_testTimer != nullptr) {
        m_testTimer->stop();
    }
}

void XrayProcess::destroyProcess(QProcess *&process, bool graceful)
{
    if (process == nullptr) {
        return;
    }
    QProcess *target = process;
    process = nullptr;
    QObject::disconnect(target, nullptr, this, nullptr);
    if (target->state() != QProcess::NotRunning) {
        if (graceful) {
            target->terminate();
            if (!target->waitForFinished(kTerminateWaitMs)) {
                target->kill();
                target->waitForFinished(kKillWaitMs);
            }
        } else {
            target->kill();
            target->waitForFinished(kKillWaitMs);
        }
    }
    target->deleteLater();
}

void XrayProcess::teardownProcessesSilently()
{
    stopAllTimers();
    abortProbeCycle();
    clearProbeSockets();

    if (m_testProc != nullptr) {
        QProcess *proc = m_testProc;
        m_testProc = nullptr;
        QObject::disconnect(proc, nullptr, this, nullptr);
        if (proc->state() != QProcess::NotRunning) {
            proc->kill();
            proc->waitForFinished(kKillWaitMs);
        }
        delete proc;
    }
    if (m_proc != nullptr) {
        QProcess *proc = m_proc;
        m_proc = nullptr;
        QObject::disconnect(proc, nullptr, this, nullptr);
        if (proc->state() != QProcess::NotRunning) {
            proc->terminate();
            if (!proc->waitForFinished(kTerminateWaitMs)) {
                proc->kill();
                proc->waitForFinished(kKillWaitMs);
            }
        }
        delete proc;
    }
}

void XrayProcess::setState(State s)
{
    if (m_state == s) {
        return;
    }
    m_state = s;
    emit stateChanged(s);
}

QString XrayProcess::stateName(State s)
{
    switch (s) {
    case State::Idle:     return QStringLiteral("空闲");
    case State::Starting: return QStringLiteral("启动中");
    case State::Running:  return QStringLiteral("运行中");
    case State::Stopping: return QStringLiteral("停止中");
    case State::Failed:   return QStringLiteral("失败");
    }
    return QStringLiteral("未知");
}

bool XrayProcess::isRunning() const
{
    return m_state == State::Running && m_proc != nullptr
           && m_proc->state() == QProcess::Running;
}

int XrayProcess::processId() const
{
    if (m_proc == nullptr || m_proc->state() == QProcess::NotRunning) {
        return 0;
    }
    return static_cast<int>(m_proc->processId());
}

void XrayProcess::setSocksPortHint(int port)
{
    m_socksPortHint = port;
}

QString XrayProcess::geoAssetDirectory(const QString &corePath)
{
    QStringList candidates;
    const QString envDir = qEnvironmentVariable("XRAY_LOCATION_ASSET").trimmed();
    if (!envDir.isEmpty()) {
        candidates << envDir;
    }
    candidates << Paths::dataDir();
    if (!corePath.trimmed().isEmpty()) {
        candidates << QFileInfo(corePath).absolutePath();
    }
    candidates << QStringLiteral("/usr/share/xray")
               << QStringLiteral("/usr/local/share/xray")
               << QStringLiteral("/usr/share/v2ray")
               << QStringLiteral("/usr/local/share/v2ray")
               << QStringLiteral("/opt/share/xray")
               << QStringLiteral("/opt/share/v2ray");

    for (const QString &candidate : candidates) {
        if (candidate.trimmed().isEmpty()) {
            continue;
        }
        const QDir dir(candidate);
        if (QFileInfo(dir.filePath(QStringLiteral("geoip.dat"))).isFile()
            && QFileInfo(dir.filePath(QStringLiteral("geosite.dat"))).isFile()) {
            return dir.absolutePath();
        }
    }
    return QString();
}

void XrayProcess::detectCoreContext(const QJsonObject &config, bool *reality,
                                    bool *hysteria)
{
    if (reality != nullptr) {
        *reality = false;
    }
    if (hysteria != nullptr) {
        *hysteria = false;
    }
    const QJsonArray outbounds = config.value(QStringLiteral("outbounds")).toArray();
    for (const QJsonValue &value : outbounds) {
        const QJsonObject outbound = value.toObject();
        const QString protocol = outbound.value(QStringLiteral("protocol")).toString();
        const QString security = outbound.value(QStringLiteral("streamSettings"))
                                     .toObject()
                                     .value(QStringLiteral("security"))
                                     .toString();
        if (hysteria != nullptr && protocol == QLatin1String("hysteria")) {
            *hysteria = true;
        }
        if (reality != nullptr && security == QLatin1String("reality")) {
            *reality = true;
        }
    }
}

void XrayProcess::fail(const QString &code, const QString &detail,
                       const QString &logDetail)
{
    if (m_state == State::Failed && !m_lastErrorCode.isEmpty()) {
        return;
    }

    m_lastErrorCode = code;
    m_lastErrorDetail = detail;
    m_stopRequested = true;
    ++m_generation;

    stopAllTimers();
    abortProbeCycle();
    clearProbeSockets();
    destroyProcess(m_testProc, false);
    destroyProcess(m_proc, true);
    removePidFile();
    releaseSingleInstanceLock();

    const QString resolvedLogDetail = resolveFailureLogDetail(code, detail, logDetail);
    const QString line = QStringLiteral("[error] %1 %2").arg(code, resolvedLogDetail);
    AppLog::instance().error(line);
    emit logLine(line);

    setState(State::Failed);
    emit errorOccurred(detail, code);
}

void XrayProcess::appendDiagnosticText(const QString &line, bool isTestPhase)
{
    if (line.isEmpty()) {
        return;
    }
    QString &sink = isTestPhase ? m_collectedTestOutput : m_lastCoreOutput;
    if (sink.size() >= kMaxDiagnostic) {
        return;
    }
    sink += line;
    sink += QLatin1Char('\n');
}

void XrayProcess::emitOutputLine(const QString &line, const QString &prefix, bool collect)
{
    appendDiagnosticText(line, collect);
    if (line.trimmed().isEmpty()) {
        return;
    }

    AppLog::Level level = AppLog::Level::Info;
    if (line.contains(QStringLiteral("[Error]"), Qt::CaseInsensitive)) {
        level = AppLog::Level::Error;
    } else if (line.contains(QStringLiteral("[Warning]"), Qt::CaseInsensitive)) {
        level = AppLog::Level::Warn;
    }

    const QString safe = Redact::logLine(line);
    const QString out = prefix.isEmpty() ? safe : prefix + safe;
    AppLog::instance().log(level, out);
    emit logLine(out);
}

void XrayProcess::emitOutputBytes(const QByteArray &bytes, const QString &prefix, bool collect)
{
    m_partialBytes.append(bytes);
    int newlineIndex = m_partialBytes.indexOf('\n');
    while (newlineIndex >= 0) {
        QByteArray raw = m_partialBytes.left(newlineIndex);
        m_partialBytes.remove(0, newlineIndex + 1);
        if (raw.endsWith('\r')) {
            raw.chop(1);
        }
        emitOutputLine(QString::fromUtf8(raw), prefix, collect);
        newlineIndex = m_partialBytes.indexOf('\n');
    }

    if (m_partialBytes.size() > kMaxBufferedBytes) {
        QByteArray raw = m_partialBytes;
        m_partialBytes.clear();
        if (raw.endsWith('\r')) {
            raw.chop(1);
        }
        emitOutputLine(QString::fromUtf8(raw), prefix, collect);
    }
}

void XrayProcess::flushPartialBytes(const QString &prefix, bool collect)
{
    if (m_partialBytes.isEmpty()) {
        return;
    }
    QByteArray raw = m_partialBytes;
    m_partialBytes.clear();
    if (raw.endsWith('\r')) {
        raw.chop(1);
    }
    emitOutputLine(QString::fromUtf8(raw), prefix, collect);
}

void XrayProcess::drainOutput(QProcess *process, const QString &prefix, bool collect)
{
    if (process == nullptr) {
        return;
    }
    const QByteArray remaining = process->readAllStandardOutput();
    if (!remaining.isEmpty()) {
        emitOutputBytes(remaining, prefix, collect);
    }
    flushPartialBytes(prefix, collect);
}

bool XrayProcess::acquireSingleInstanceLock()
{
    if (m_lock == nullptr) {
        m_lock = new QLockFile(Paths::lockFile());
        m_lock->setStaleLockTime(0);
    }
    if (m_lock->tryLock(0)) {
        return true;
    }
    qint64 pid = 0;
    QString host;
    QString appName;
    if (m_lock->getLockInfo(&pid, &host, &appName) && pid > 0) {
        fail(QString::fromLatin1(kCodeBusy031),
             QStringLiteral("另一个 Xraya 实例正在运行（pid=%1，主机 %2）").arg(pid).arg(host),
             QStringLiteral("Another Xraya instance holds the single-instance lock (pid=%1)")
                 .arg(pid));
    } else {
        fail(QString::fromLatin1(kCodeBusy031),
             QStringLiteral("另一个 Xraya 实例正在运行（单实例锁被占用）"),
             QStringLiteral("Another Xraya instance holds the single-instance lock"));
    }
    return false;
}

void XrayProcess::releaseSingleInstanceLock()
{
    if (m_lock != nullptr && m_lock->isLocked()) {
        m_lock->unlock();
    }
}

void XrayProcess::reapOrphanCore()
{
    const QString pidPath = Paths::corePidFile();
    QFile pidFile(pidPath);
    if (!pidFile.exists()) {
        return;
    }
    if (!pidFile.open(QIODevice::ReadOnly)) {
        return;
    }
    const QString text = QString::fromLatin1(pidFile.readAll()).trimmed();
    pidFile.close();

    bool ok = false;
    const qint64 pid = text.toLongLong(&ok);
    if (!ok || pid <= 1 || pid == QCoreApplication::applicationPid()) {
        QFile::remove(pidPath);
        return;
    }

#ifdef Q_OS_UNIX
    auto isAlive = [pid]() {
        if (::kill(static_cast<pid_t>(pid), 0) != 0) {
            return false;
        }
        QFile statFile(QStringLiteral("/proc/%1/stat").arg(pid));
        if (statFile.open(QIODevice::ReadOnly)) {
            const QByteArray stat = statFile.readAll();
            const qsizetype closeParen = stat.lastIndexOf(')');
            if (closeParen >= 0 && closeParen + 2 < stat.size()) {
                const char state = stat.at(closeParen + 2);
                if (state == 'Z' || state == 'X') {
                    return false;
                }
            }
        }
        return true;
    };

    if (!isAlive()) {
        QFile::remove(pidPath);
        return;
    }

    bool looksLikeCore = true;
    QFile cmdline(QStringLiteral("/proc/%1/cmdline").arg(pid));
    if (cmdline.open(QIODevice::ReadOnly)) {
        const QString raw = QString::fromLatin1(cmdline.readAll())
                                .replace(QLatin1Char('\0'), QLatin1Char(' '));
        cmdline.close();
        looksLikeCore = raw.contains(QLatin1String("xray"), Qt::CaseInsensitive)
                        || raw.contains(QLatin1String("config.json"), Qt::CaseInsensitive)
                        || (!m_corePath.isEmpty() && raw.contains(m_corePath));
    }

    if (!looksLikeCore) {
        const QString line = QStringLiteral(
            "[warn] Stale pid file points to a non-core process (pid=%1); "
            "removing pid file only").arg(pid);
        AppLog::instance().warn(line);
        emit logLine(line);
        QFile::remove(pidPath);
        return;
    }
    const QString note =
        QStringLiteral("[cleanup] Found stale core process (pid=%1); terminating before start")
            .arg(pid);
    AppLog::instance().warn(note);
    emit logLine(note);

    ::kill(static_cast<pid_t>(pid), SIGTERM);
    constexpr int kStepMs = 50;
    for (int waited = 0; waited < kOrphanWaitMs; waited += kStepMs) {
        if (!isAlive()) {
            break;
        }
        QThread::msleep(kStepMs);
    }
    if (isAlive()) {
        const QString killNote =
            QStringLiteral("[cleanup] Stale core process %1 did not exit within %2 ms; "
                           "sending SIGKILL").arg(pid).arg(kOrphanWaitMs);
        AppLog::instance().warn(killNote);
        emit logLine(killNote);
        ::kill(static_cast<pid_t>(pid), SIGKILL);
        for (int waited = 0; waited < kKillWaitMs; waited += kStepMs) {
            if (!isAlive()) {
                break;
            }
            QThread::msleep(kStepMs);
        }
    }
#endif

    QFile::remove(pidPath);
}

bool XrayProcess::validateCorePath(const QString &corePath)
{
    if (corePath.trimmed().isEmpty()) {
        fail(QString::fromLatin1(kCodeMissing021),
             QStringLiteral("尚未设置 Xray 内核：请点『内核』选择可执行文件"),
             QStringLiteral("Xray core executable path is not configured"));
        return false;
    }
    const QFileInfo info(corePath);
    if (!info.exists() || !info.isFile() || !info.isExecutable()) {
        fail(QString::fromLatin1(kCodeMissing021),
             QStringLiteral("内核文件不可用：%1（不存在或无执行权限）").arg(corePath),
             QStringLiteral("Xray core executable is missing or not executable"));
        return false;
    }
    return true;
}

bool XrayProcess::persistConfig(const QJsonObject &config)
{
    m_configPath = QDir(Paths::runtimeDir()).filePath(QStringLiteral("config.json"));

    QSaveFile file(m_configPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        fail(QStringLiteral("XE-CFG-WRITE-050"),
             QStringLiteral("配置文件写入失败：%1").arg(file.errorString()),
             QStringLiteral("Failed to write Xray configuration file"));
        return false;
    }
    file.write(QJsonDocument(config).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        fail(QStringLiteral("XE-CFG-WRITE-050"),
             QStringLiteral("配置文件写入失败：%1").arg(file.errorString()),
             QStringLiteral("Failed to write Xray configuration file"));
        return false;
    }
    if (!QFile::setPermissions(m_configPath,
                               QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        const QString warn =
            QStringLiteral("[warn] Could not tighten Xray config permissions to 0600");
        AppLog::instance().warn(warn);
        emit logLine(warn);
    }
    return true;
}

void XrayProcess::parseInboundPorts(const QJsonObject &config)
{
    m_socksPort = 0;
    m_httpPort = 0;
    m_apiPort = 0;

    for (const QJsonValue &value : config.value(QStringLiteral("inbounds")).toArray()) {
        const QJsonObject inbound = value.toObject();
        const int port = inbound.value(QStringLiteral("port")).toInt(0);
        if (port < 1 || port > 65535) {
            continue;
        }
        const QString protocol = inbound.value(QStringLiteral("protocol")).toString();
        const QString tag = inbound.value(QStringLiteral("tag")).toString();
        if (protocol == QLatin1String("socks") && m_socksPort <= 0) {
            m_socksPort = port;
        } else if (protocol == QLatin1String("http") && m_httpPort <= 0) {
            m_httpPort = port;
        } else if ((tag == QLatin1String("api-in")
                    || (protocol == QLatin1String("dokodemo-door")
                        && tag.contains(QLatin1String("api"))))
                   && m_apiPort <= 0) {
            m_apiPort = port;
        }
    }

    if (m_socksPort <= 0 && m_socksPortHint > 0) {
        m_socksPort = m_socksPortHint;
    }
}

void XrayProcess::runConfigTest()
{
    m_collectedTestOutput.clear();
    m_partialBytes.clear();

    QProcess *process = new QProcess(this);
    m_testProc = process;
    const quint64 generation = m_generation;
    process->setProcessChannelMode(QProcess::MergedChannels);
    configureChildForParentDeath(process);
    applyAssetEnvironment(process, m_corePath);

    connect(process, &QProcess::readyRead, this, [this, process, generation]() {
        if (m_testProc != process || generation != m_generation) {
            return;
        }
        const QByteArray bytes = process->readAllStandardOutput();
        if (!bytes.isEmpty()) {
            emitOutputBytes(bytes, QString::fromLatin1(kTestPrefix), true);
        }
    });

    connect(process, &QProcess::errorOccurred, this,
            [this, process, generation](QProcess::ProcessError error) {
                if (m_testProc != process || generation != m_generation) {
                    return;
                }
                if (error != QProcess::FailedToStart) {
                    return;
                }
                m_testProc = nullptr;
                m_testTimer->stop();
                process->disconnect(this);
                process->deleteLater();
                fail(QString::fromLatin1(kCodeMissing021),
                     QStringLiteral("内核无法执行：%1（可能是架构不符或缺少运行库）")
                         .arg(m_corePath),
                     QStringLiteral("Xray core test process failed to start"));
            });

    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process, generation](int exitCode, QProcess::ExitStatus status) {
                if (m_testProc != process || generation != m_generation) {
                    return;
                }
                onTestFinished(process, generation, exitCode, status);
            });

    m_testTimer->start(m_testTimeoutMs);
    process->start(m_corePath,
                   {QStringLiteral("run"), QStringLiteral("-c"), m_configPath,
                    QStringLiteral("-test")});
}

void XrayProcess::onTestFinished(QProcess *process, quint64 generation, int exitCode,
                                 QProcess::ExitStatus status)
{
    if (m_testProc != process || generation != m_generation) {
        return;
    }
    m_testProc = nullptr;
    m_testTimer->stop();
    process->disconnect(this);
    drainOutput(process, QString::fromLatin1(kTestPrefix), true);
    process->deleteLater();

    if (m_stopRequested || generation != m_generation || m_state != State::Starting) {
        return;
    }

    if (status != QProcess::NormalExit) {
        fail(QString::fromLatin1(kCodeStart023),
             QStringLiteral("配置校验失败：校验进程异常终止（可能是内核崩溃）"),
             QStringLiteral("Configuration test process terminated abnormally"));
        return;
    }

    if (exitCode == 0) {
        launchCore();
        return;
    }

    fail(QString::fromLatin1(kCodeStart023),
         translateCoreMessage(m_collectedTestOutput, m_realityContext, m_hysteriaContext),
         QStringLiteral("Configuration test failed (exit=%1)").arg(exitCode));
}

void XrayProcess::onTestTimeout(quint64 generation)
{
    if (m_state != State::Starting || generation != m_generation || m_testProc == nullptr) {
        return;
    }

    QProcess *process = m_testProc;
    m_testProc = nullptr;
    process->disconnect(this);
    drainOutput(process, QString::fromLatin1(kTestPrefix), true);
    if (process->state() != QProcess::NotRunning) {
        process->kill();
        process->waitForFinished(kKillWaitMs);
    }
    process->deleteLater();

    fail(QString::fromLatin1(kCodeStart023),
         QStringLiteral("配置校验超时（%1 秒）：内核在 -test 阶段卡住")
             .arg(m_testTimeoutMs / 1000),
         QStringLiteral("Configuration test timed out after %1 ms").arg(m_testTimeoutMs));
}

void XrayProcess::launchCore()
{
    if (m_socksPort <= 0 || m_httpPort <= 0) {
        fail(QString::fromLatin1(kCodeStart023),
             QStringLiteral("内核配置缺少本地 socks/http 入站端口"),
             QStringLiteral("Core configuration does not define both socks and http ports"));
        return;
    }

    m_partialBytes.clear();
    m_consecutiveProbeSuccesses = 0;

    QProcess *process = new QProcess(this);
    m_proc = process;
    const quint64 generation = m_generation;
    process->setProcessChannelMode(QProcess::MergedChannels);
    configureChildForParentDeath(process);
    applyAssetEnvironment(process, m_corePath);

    connect(process, &QProcess::readyRead, this, [this, process, generation]() {
        if (m_proc != process || generation != m_generation) {
            return;
        }
        const QByteArray bytes = process->readAllStandardOutput();
        if (!bytes.isEmpty()) {
            emitOutputBytes(bytes, QString(), false);
        }
    });

    connect(process, &QProcess::started, this, [this, process, generation]() {
        if (m_proc != process || generation != m_generation) {
            return;
        }
        onCoreStarted(process, generation);
    });

    connect(process, &QProcess::errorOccurred, this,
            [this, process, generation](QProcess::ProcessError error) {
                if (m_proc != process || generation != m_generation) {
                    return;
                }
                onCoreError(process, generation, error);
            });

    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process, generation](int exitCode, QProcess::ExitStatus status) {
                if (m_proc != process || generation != m_generation) {
                    return;
                }
                onCoreFinished(process, generation, exitCode, status);
            });

    m_readyTimer->start(m_readyTimeoutMs);
    process->start(m_corePath,
                   {QStringLiteral("run"), QStringLiteral("-c"), m_configPath});
}

void XrayProcess::onCoreStarted(QProcess *process, quint64 generation)
{
    if (m_proc != process || generation != m_generation || m_state != State::Starting) {
        return;
    }
    writePidFile(process->processId());
    m_consecutiveProbeSuccesses = 0;
    m_probeTimer->start(m_probeIntervalMs);
}

void XrayProcess::onCoreError(QProcess *process, quint64 generation,
                              QProcess::ProcessError error)
{
    if (m_proc != process || generation != m_generation) {
        return;
    }
    if (error != QProcess::FailedToStart) {
        return;
    }

    m_proc = nullptr;
    stopRuntimeTimers();
    process->disconnect(this);
    process->deleteLater();
    fail(QString::fromLatin1(kCodeMissing021),
         QStringLiteral("内核无法执行：%1（可能是架构不符或缺少运行库）").arg(m_corePath),
         QStringLiteral("Failed to start Xray core process"));
}

void XrayProcess::onCoreFinished(QProcess *process, quint64 generation, int exitCode,
                                 QProcess::ExitStatus status)
{
    if (m_proc != process || generation != m_generation) {
        return;
    }

    m_proc = nullptr;
    process->disconnect(this);
    drainOutput(process, QString(), false);
    process->deleteLater();

    stopRuntimeTimers();
    abortProbeCycle();
    removePidFile();
    m_lastExitCode = exitCode;

    if (m_stopRequested) {
        return;
    }

    const bool crashed = (status == QProcess::CrashExit);
    QString detail;
    if (crashed) {
        detail = QStringLiteral("内核意外退出（exit=%1，崩溃）").arg(exitCode);
    } else if (exitCode != 0) {
        detail = QStringLiteral("内核意外退出（exit=%1）").arg(exitCode);
    } else {
        detail = QStringLiteral("内核意外退出（exit=0，但进程不该自行结束）");
    }
    const QString translated =
        translateCoreMessage(m_lastCoreOutput, m_realityContext, m_hysteriaContext);
    if (!translated.isEmpty()) {
        detail += QStringLiteral("；") + translated;
    }

    const QString logDetail =
        QStringLiteral("Xray core exited unexpectedly (exit=%1, status=%2)")
            .arg(exitCode)
            .arg(crashed ? QStringLiteral("crashed") : QStringLiteral("normal"));
    fail(QString::fromLatin1(kCodeStart023), detail, logDetail);
}

void XrayProcess::onReadyTimeout()
{
    if (m_state != State::Starting) {
        return;
    }
    if (m_proc != nullptr) {
        drainOutput(m_proc, QString(), false);
    }
    fail(QString::fromLatin1(kCodeStart023),
         QStringLiteral("内核启动超时（本地 socks/http 端口在 %1 ms 内未就绪）")
             .arg(m_readyTimeoutMs),
         QStringLiteral("Core readiness timeout after %1 ms (socks=%2, http=%3)")
             .arg(m_readyTimeoutMs)
             .arg(m_socksPort)
             .arg(m_httpPort));
}

void XrayProcess::clearProbeSockets()
{
    if (m_socksProbeSocket != nullptr) {
        QTcpSocket *socket = m_socksProbeSocket;
        m_socksProbeSocket = nullptr;
        QObject::disconnect(socket, nullptr, this, nullptr);
        socket->abort();
        socket->deleteLater();
    }
    if (m_httpProbeSocket != nullptr) {
        QTcpSocket *socket = m_httpProbeSocket;
        m_httpProbeSocket = nullptr;
        QObject::disconnect(socket, nullptr, this, nullptr);
        socket->abort();
        socket->deleteLater();
    }
}

void XrayProcess::abortProbeCycle()
{
    ++m_probeCycleId;
    m_probeCycleInFlight = false;
    m_probeSocksOk = false;
    m_probeHttpOk = false;
    if (m_probeCycleTimer != nullptr) {
        m_probeCycleTimer->stop();
    }
    clearProbeSockets();
}

void XrayProcess::probePorts()
{
    if (m_state != State::Starting) {
        if (m_probeTimer != nullptr) {
            m_probeTimer->stop();
        }
        return;
    }
    if (m_proc == nullptr || m_proc->state() != QProcess::Running
        || m_socksPort <= 0 || m_httpPort <= 0 || m_probeCycleInFlight) {
        return;
    }

    const quint64 cycleId = ++m_probeCycleId;
    m_probeCycleInFlight = true;
    m_probeSocksOk = false;
    m_probeHttpOk = false;

    auto *socks = new QTcpSocket(this);
    auto *http = new QTcpSocket(this);
    m_socksProbeSocket = socks;
    m_httpProbeSocket = http;

    auto wireSocket = [this, cycleId](QTcpSocket *socket, bool isSocks) {
        connect(socket, &QTcpSocket::connected, this,
                [this, socket, isSocks, cycleId]() {
                    QTcpSocket *&slot =
                        isSocks ? m_socksProbeSocket : m_httpProbeSocket;
                    if (slot != socket) {
                        return;
                    }
                    slot = nullptr;
                    socket->disconnect(this);
                    socket->abort();
                    socket->deleteLater();
                    handleProbeSocketResult(isSocks, true, cycleId);
                });
        connect(socket, &QTcpSocket::errorOccurred, this,
                [this, socket, isSocks, cycleId](QAbstractSocket::SocketError) {
                    QTcpSocket *&slot =
                        isSocks ? m_socksProbeSocket : m_httpProbeSocket;
                    if (slot != socket) {
                        return;
                    }
                    slot = nullptr;
                    socket->disconnect(this);
                    socket->deleteLater();
                    handleProbeSocketResult(isSocks, false, cycleId);
                });
    };

    wireSocket(socks, true);
    wireSocket(http, false);
    m_probeCycleTimer->start(m_probeCycleTimeoutMs);
    socks->connectToHost(QHostAddress::LocalHost, static_cast<quint16>(m_socksPort));
    http->connectToHost(QHostAddress::LocalHost, static_cast<quint16>(m_httpPort));
}

void XrayProcess::handleProbeSocketResult(bool socks, bool connected, quint64 cycleId)
{
    if (m_state != State::Starting || cycleId != m_probeCycleId
        || !m_probeCycleInFlight) {
        return;
    }
    if (!connected) {
        finishProbeCycle(false);
        return;
    }
    if (socks) {
        m_probeSocksOk = true;
    } else {
        m_probeHttpOk = true;
    }
    if (m_probeSocksOk && m_probeHttpOk) {
        finishProbeCycle(true);
    }
}

void XrayProcess::finishProbeCycle(bool success)
{
    if (!m_probeCycleInFlight) {
        return;
    }
    m_probeCycleInFlight = false;
    ++m_probeCycleId;
    if (m_probeCycleTimer != nullptr) {
        m_probeCycleTimer->stop();
    }
    clearProbeSockets();

    if (success) {
        ++m_consecutiveProbeSuccesses;
        if (m_consecutiveProbeSuccesses >= m_requiredProbeSuccesses) {
            checkReady();
        }
    } else {
        m_consecutiveProbeSuccesses = 0;
    }
}

void XrayProcess::checkReady()
{
    if (m_state != State::Starting || m_proc == nullptr
        || m_proc->state() != QProcess::Running || m_proc->processId() <= 0
        || m_socksPort <= 0 || m_httpPort <= 0
        || m_consecutiveProbeSuccesses < m_requiredProbeSuccesses) {
        return;
    }
    stopRuntimeTimers();
    abortProbeCycle();
    setState(State::Running);
    emit ready();
    emit started();
}

void XrayProcess::writePidFile(qint64 pid)
{
    const QString path = Paths::corePidFile();
    QDir().mkpath(Paths::runtimeDir());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return;
    }
    file.write(QByteArray::number(pid));
    file.close();
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
}

void XrayProcess::removePidFile()
{
    const QString path = Paths::corePidFile();
    if (QFile::exists(path)) {
        QFile::remove(path);
    }
}

void XrayProcess::start(const QString &corePath, const QJsonObject &config)
{
    if (m_state == State::Starting || m_state == State::Running
        || m_state == State::Stopping) {
        const QString line =
            QStringLiteral("[info] Core is already %1; ignoring start request")
                .arg(stateKey(m_state));
        AppLog::instance().info(line);
        emit logLine(line);
        return;
    }

    stopAllTimers();
    abortProbeCycle();
    clearProbeSockets();
    destroyProcess(m_testProc, false);
    destroyProcess(m_proc, false);
    releaseSingleInstanceLock();

    m_lastErrorCode.clear();
    m_lastErrorDetail.clear();
    m_lastCoreOutput.clear();
    m_collectedTestOutput.clear();
    m_partialBytes.clear();
    m_lastExitCode = 0;
    m_stopRequested = false;
    m_consecutiveProbeSuccesses = 0;
    m_probeCycleInFlight = false;
    m_corePath = corePath;
    m_config = config;
    m_configPath.clear();

    bool realityContext = false;
    bool hysteriaContext = false;
    detectCoreContext(config, &realityContext, &hysteriaContext);
    m_realityContext = realityContext;
    m_hysteriaContext = hysteriaContext;
    parseInboundPorts(config);

    ++m_generation;
    setState(State::Starting);

    if (!acquireSingleInstanceLock()) {
        return;
    }

    // Reap the stale pid before removing the pid file: removePidFile() would
    // erase the only record of the previous core and turn this into a no-op.
    reapOrphanCore();
    removePidFile();

    if (!validateCorePath(corePath)) {
        return;
    }

    if (!persistConfig(config)) {
        return;
    }

    runConfigTest();
}

void XrayProcess::stop()
{
    if (m_state == State::Idle) {
        const QString line = QStringLiteral("[info] Already stopped");
        AppLog::instance().info(line);
        emit logLine(line);
        emit stopped(0);
        return;
    }

    if (m_state == State::Failed) {
        stopAllTimers();
        abortProbeCycle();
        clearProbeSockets();
        destroyProcess(m_testProc, false);
        destroyProcess(m_proc, false);
        removePidFile();
        releaseSingleInstanceLock();
        setState(State::Idle);
        emit stopped(0);
        return;
    }

    setState(State::Stopping);
    m_stopRequested = true;
    ++m_generation;
    stopAllTimers();
    abortProbeCycle();
    clearProbeSockets();

    destroyProcess(m_testProc, false);

    int exitCode = 0;
    if (m_proc != nullptr) {
        QProcess *process = m_proc;
        m_proc = nullptr;
        QObject::disconnect(process, nullptr, this, nullptr);
        const qint64 pid = process->processId();
        if (process->state() != QProcess::NotRunning) {
            process->terminate();
            bool finished = process->waitForFinished(kTerminateWaitMs);
            if (!finished) {
                process->kill();
                finished = process->waitForFinished(kKillWaitMs);
            }
            if (!finished) {
                process->deleteLater();
                removePidFile();
                releaseSingleInstanceLock();
                fail(QString::fromLatin1(kCodeStart023),
                     QStringLiteral("内核无法终止（SIGKILL 后仍未退出，pid=%1）").arg(pid),
                     QStringLiteral("Xray core did not exit after SIGKILL (pid=%1)").arg(pid));
                return;
            }
            exitCode = process->exitCode();
        }
        process->deleteLater();
    }

    removePidFile();
    releaseSingleInstanceLock();
    setState(State::Idle);
    emit stopped(exitCode);
}

void XrayProcess::shutdownForExit()
{
    if (m_state == State::Idle) {
        return;
    }
    stop();
}

QString XrayProcess::translateCoreMessage(const QString &rawOutput, bool realityContext,
                                          bool hysteriaContext)
{
    const QString raw = rawOutput.trimmed();
    const QString lower = raw.toLower();

    if (lower.contains(QLatin1String("invalid \"password\""))
        || lower.contains(QLatin1String("empty \"password\""))) {
        if (realityContext) {
            return QStringLiteral("REALITY 公钥格式不正确（publicKey 无效），请重新导入该节点");
        }
        return QStringLiteral("凭据格式不正确（password 无效）");
    }
    if (lower.contains(QLatin1String("failed to build reality config"))) {
        return QStringLiteral("REALITY 配置无法构建：请检查 publicKey / shortId / serverName 是否与节点一致");
    }
    if (lower.contains(QLatin1String("allowinsecure"))
        && lower.contains(QLatin1String("has been removed"))) {
        return QStringLiteral("配置里出现了已移除的参数（allowInsecure），请重新导入该订阅以自动清理");
    }
    if (lower.contains(QLatin1String("reality only supports"))) {
        return QStringLiteral("REALITY 仅支持 tcp/grpc/xhttp 传输，该节点的传输方式不被内核支持");
    }
    if (lower.contains(QLatin1String("unknown config id"))
        || lower.contains(QLatin1String("unknown transport protocol"))) {
        return QStringLiteral("内核不认识该配置项（协议或传输方式不受支持），该节点可能无法使用");
    }
    if (lower.contains(QLatin1String("not hysteria transport"))) {
        return QStringLiteral("hysteria2 的传输方式必须是 hysteria，当前配置不被内核接受");
    }
    if (lower.contains(QLatin1String("address already in use"))
        || lower.contains(QLatin1String("bind: "))) {
        return QStringLiteral("本地端口被占用，请在设置里更换端口（XE-CORE-PORT-024）");
    }
    if (lower.contains(QLatin1String("please add/set \"encryption\""))) {
        return QStringLiteral("vless 用户缺少 encryption:\"none\"（这是内核必填项）");
    }
    if (lower.contains(QLatin1String("without tls"))
        && lower.contains(QLatin1String("prohibited"))) {
        return QStringLiteral("该节点的协议在无 TLS 时不允许连接公网地址："
                              "请确认订阅里的 security 参数是否被漏掉（应为本节点开启 tls 或 reality）");
    }

    QStringList lines;
    for (const QString &line : raw.split(QLatin1Char('\n'))) {
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith(QLatin1String("Xray "))
            || trimmed.startsWith(QLatin1String("A unified platform"))
            || trimmed.contains(QLatin1String("infra/conf/serial: Reading config:")))
            continue;
        lines << trimmed;
        if (lines.size() >= 2) {
            break;
        }
    }
    if (lines.isEmpty()) {
        return QStringLiteral("内核没有给出任何错误信息（退出码非 0）");
    }
    QString detail = QStringLiteral("%1 %2")
                         .arg(QString::fromLatin1(kTestPrefix),
                              Redact::logLine(lines.join(QStringLiteral(" | "))));
    if (hysteriaContext) {
        detail += QStringLiteral("；当前内核可能不支持 hysteria2，请升级 Xray");
    }
    return detail;
}
