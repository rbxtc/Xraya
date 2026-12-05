#include "XrayProcess.h"

#include "AppLog.h"
#include "ConfigBuilder.h"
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
#include <QTcpSocket>
#include <QThread>
#include <QTimer>

#ifdef Q_OS_UNIX
#  include <signal.h>
#  include <sys/types.h>
#  include <unistd.h>
#endif

namespace {

constexpr char kCodeMissing021[] = "XE-CORE-MISSING-021";
constexpr char kCodeStart023[] = "XE-CORE-START-023";
[[maybe_unused]] constexpr char kCodePort024[] = "XE-CORE-PORT-024";
constexpr char kCodeBusy031[] = "XE-CONN-BUSY-031";

constexpr char kStartedKeyword[] = "started";

constexpr char kTestPrefix[] = "[校验] ";

constexpr int kPortProbeIntervalMs = 150;

void applyAssetEnvironment(QProcess *process)
{
    const QString dir = Paths::dataDir();
    if (QFile::exists(dir + QStringLiteral("/geoip.dat"))
        && QFile::exists(dir + QStringLiteral("/geosite.dat"))) {
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("XRAY_LOCATION_ASSET"), dir);
        process->setProcessEnvironment(env);
    }
}

} // namespace

XrayProcess::XrayProcess(QObject *parent)
    : QObject(parent)
    , m_lock(new QLockFile(Paths::lockFile()))
{
    m_lock->setStaleLockTime(0);

    m_readyTimer = new QTimer(this);
    m_readyTimer->setSingleShot(true);
    m_readyTimer->setInterval(kReadyTimeoutMs);
    connect(m_readyTimer, &QTimer::timeout, this, [this]() {
        if (m_state != State::Starting) {
            return;
        }
        fail(QString::fromLatin1(kCodeStart023),
             QStringLiteral("内核启动超时（%1 秒内既没有 started 日志，本地端口也无法连接）")
                 .arg(kReadyTimeoutMs / 1000));
    });

    m_probeTimer = new QTimer(this);
    m_probeTimer->setInterval(kPortProbeIntervalMs);
    connect(m_probeTimer, &QTimer::timeout, this, &XrayProcess::probeSocksPort);
}

XrayProcess::~XrayProcess()
{
    teardownProcessesSilently();
    removePidFile();
    releaseSingleInstanceLock();
}

void XrayProcess::teardownProcessesSilently()
{
    if (m_testProc != nullptr) {
        m_testProc->disconnect(this);
        if (m_testProc->state() != QProcess::NotRunning) {
            m_testProc->kill();
            m_testProc->waitForFinished(kKillWaitMs);
        }
        delete m_testProc;
        m_testProc = nullptr;
    }
    if (m_proc != nullptr) {
        m_proc->disconnect(this);
        if (m_proc->state() != QProcess::NotRunning) {
            m_proc->terminate();
            if (!m_proc->waitForFinished(kTerminateWaitMs)) {
                m_proc->kill();
                m_proc->waitForFinished(kKillWaitMs);
            }
        }
        delete m_proc;
        m_proc = nullptr;
    }
    if (m_probeSocket != nullptr) {
        m_probeSocket->disconnect(this);
        m_probeSocket->abort();
        delete m_probeSocket;
        m_probeSocket = nullptr;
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
           && m_proc->state() != QProcess::NotRunning;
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

void XrayProcess::fail(const QString &code, const QString &detail)
{
    m_lastErrorCode = code;
    m_lastErrorDetail = detail;

    const QString line = QStringLiteral("[错误] %1 %2").arg(code, detail);
    AppLog::instance().error(line);
    emit logLine(line);

    if (m_proc != nullptr && m_proc->state() != QProcess::NotRunning) {
        m_stopRequested = true;
        m_proc->terminate();
        if (!m_proc->waitForFinished(kTerminateWaitMs)) {
            m_proc->kill();
            m_proc->waitForFinished(kKillWaitMs);
        }
    }
    if (m_readyTimer->isActive()) {
        m_readyTimer->stop();
    }
    if (m_probeTimer->isActive()) {
        m_probeTimer->stop();
    }
    removePidFile();
    releaseSingleInstanceLock();

    setState(State::Failed);
    emit errorOccurred(detail, code);
}

void XrayProcess::appendDiagnosticText(const QString &line, bool isTestPhase)
{
    QString &sink = isTestPhase ? m_collectedTestOutput : m_lastCoreOutput;
    constexpr int kMaxDiagnostic = 32 * 1024;
    if (sink.size() >= kMaxDiagnostic) {
        return;
    }
    sink += line;
    sink += QLatin1Char('\n');
}

void XrayProcess::emitOutputLines(const QString &text, const QString &prefix, bool collect)
{
    m_partial += text;
    int newlineIndex = m_partial.indexOf(QLatin1Char('\n'));
    while (newlineIndex >= 0) {
        QString line = m_partial.left(newlineIndex);
        m_partial.remove(0, newlineIndex + 1);
        line.remove(QLatin1Char('\r'));
        appendDiagnosticText(line, collect);
        if (!line.trimmed().isEmpty()) {
            m_lastLogLine = line;
            ++m_logLineCounter;
            const QString safe = Redact::logLine(line);
            const QString out = prefix.isEmpty() ? safe : prefix + safe;
            AppLog::instance().info(out);
            emit logLine(out);
        }
        newlineIndex = m_partial.indexOf(QLatin1Char('\n'));
    }
    constexpr int kMaxPartial = 64 * 1024;
    if (m_partial.size() > kMaxPartial) {
        appendDiagnosticText(m_partial, collect);
        const QString safe = Redact::logLine(m_partial);
        AppLog::instance().info(safe);
        emit logLine(safe);
        m_partial.clear();
    }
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
             QStringLiteral("另一个 Xraya 实例正在运行（pid=%1，主机 %2）").arg(pid).arg(host));
    } else {
        fail(QString::fromLatin1(kCodeBusy031),
             QStringLiteral("另一个 Xraya 实例正在运行（单实例锁被占用）"));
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
    auto isAlive = [pid]() { return ::kill(static_cast<pid_t>(pid), 0) == 0; };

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
        AppLog::instance().warn(
            QStringLiteral("残留 pid 文件指向的进程（pid=%1）不是内核，只清理 pid 文件").arg(pid));
        QFile::remove(pidPath);
        return;
    }

    const QString note =
        QStringLiteral("[清理] 发现上次残留的内核进程（pid=%1），先终止再启动").arg(pid);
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
            QStringLiteral("[清理] 残留内核 %1 ms 内未退出，改用 SIGKILL").arg(kOrphanWaitMs);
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
             QStringLiteral("尚未设置 Xray 内核：请点『内核』选择可执行文件"));
        return false;
    }
    const QFileInfo info(corePath);
    if (!info.exists() || !info.isFile() || !info.isExecutable()) {
        fail(QString::fromLatin1(kCodeMissing021),
             QStringLiteral("内核文件不可用：%1（不存在或无执行权限）").arg(corePath));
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
             QStringLiteral("配置文件写入失败：%1").arg(file.errorString()));
        return false;
    }
    file.write(QJsonDocument(config).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        fail(QStringLiteral("XE-CFG-WRITE-050"),
             QStringLiteral("配置文件写入失败：%1").arg(file.errorString()));
        return false;
    }
    if (!QFile::setPermissions(m_configPath,
                               QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        const QString warn =
            QStringLiteral("[提示] 无法把配置权限收紧到 0600：%1").arg(m_configPath);
        AppLog::instance().warn(warn);
        emit logLine(warn);
    }
    return true;
}

int XrayProcess::socksPortFromConfig(const QJsonObject &config) const
{
    if (m_socksPortHint > 0) {
        return m_socksPortHint;
    }
    for (const QJsonValue &v : config.value(QStringLiteral("inbounds")).toArray()) {
        const QJsonObject in = v.toObject();
        if (in.value(QStringLiteral("protocol")).toString() == QLatin1String("socks")) {
            return in.value(QStringLiteral("port")).toInt();
        }
    }
    return 0;
}

void XrayProcess::runConfigTest()
{
    m_collectedTestOutput.clear();
    m_partial.clear();

    m_testProc = new QProcess(this);
    m_testProc->setProcessChannelMode(QProcess::MergedChannels);
    applyAssetEnvironment(m_testProc);

    connect(m_testProc, &QProcess::readyReadStandardOutput, this, [this]() {
        if (m_testProc == nullptr) {
            return;
        }
        const QString text = QString::fromUtf8(m_testProc->readAllStandardOutput());
        emitOutputLines(text, QString::fromUtf8(kTestPrefix), true);
    });

    connect(m_testProc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        if (err != QProcess::FailedToStart || m_testProc == nullptr) {
            return;
        }
        m_testProc->deleteLater();
        m_testProc = nullptr;
        fail(QString::fromLatin1(kCodeMissing021),
             QStringLiteral("内核无法执行：%1（可能是架构不符或缺少运行库）").arg(m_corePath));
    });

    connect(m_testProc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this](int exitCode, QProcess::ExitStatus status) {
                if (m_testProc == nullptr) {
                    return;
                }
                const QString tail = QString::fromUtf8(m_testProc->readAllStandardOutput());
                if (!tail.isEmpty()) {
                    emitOutputLines(tail, QString::fromUtf8(kTestPrefix), true);
                }
                m_testProc->deleteLater();
                m_testProc = nullptr;

                if (status != QProcess::NormalExit) {
                    fail(QString::fromLatin1(kCodeStart023),
                         QStringLiteral("配置校验失败：校验进程异常终止（可能是内核崩溃）"));
                    return;
                }

                if (exitCode == 0) {
                    launchCore();
                    return;
                }
                fail(QString::fromLatin1(kCodeStart023),
                     translateCoreMessage(m_collectedTestOutput, m_realityContext,
                                          m_hysteriaContext));
            });

    QStringList args;
    args << QStringLiteral("run") << QStringLiteral("-c") << m_configPath
         << QStringLiteral("-test");
    m_testProc->start(m_corePath, args);
    if (!m_testProc->waitForStarted(kTestTimeoutMs)) {
        if (m_lastErrorCode.isEmpty()) {
            fail(QString::fromLatin1(kCodeStart023),
                 QStringLiteral("配置校验失败：内核无法启动（%1 内未起来）").arg(kTestTimeoutMs));
        }
        return;
    }

    QTimer::singleShot(kTestTimeoutMs, this, [this]() {
        if (m_testProc == nullptr) {
            return;
        }
        if (m_testProc->state() == QProcess::NotRunning) {
            return;
        }
        m_testProc->kill();
        m_testProc->waitForFinished(kKillWaitMs);
        m_testProc->deleteLater();
        m_testProc = nullptr;
        fail(QString::fromLatin1(kCodeStart023),
             QStringLiteral("配置校验超时（%1 秒）：内核在 -test 阶段卡住")
                 .arg(kTestTimeoutMs / 1000));
    });
}

void XrayProcess::launchCore()
{
    setState(State::Starting);

    m_partial.clear();
    m_stopRequested = false;
    m_proc = new QProcess(this);
    m_proc->setProcessChannelMode(QProcess::MergedChannels);
    applyAssetEnvironment(m_proc);

    connect(m_proc, &QProcess::readyReadStandardOutput, this, [this]() {
        if (m_proc == nullptr) {
            return;
        }
        const QString text = QString::fromUtf8(m_proc->readAllStandardOutput());
        const int before = m_logLineCounter;
        emitOutputLines(text, QString(), false);
        if (m_logLineCounter != before) {
            checkStartedKeyword();
        }
    });

    connect(m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        if (err == QProcess::FailedToStart) {
            fail(QString::fromLatin1(kCodeMissing021),
                 QStringLiteral("内核无法执行：%1（可能是架构不符或缺少运行库）").arg(m_corePath));
        }
    });

    connect(m_proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this](int exitCode, QProcess::ExitStatus status) { onFinished(exitCode, status); });

    m_proc->start(m_corePath,
                  {QStringLiteral("run"), QStringLiteral("-c"), m_configPath});
    if (!m_proc->waitForStarted(kReadyTimeoutMs)) {
        if (m_lastErrorCode.isEmpty()) {
            fail(QString::fromLatin1(kCodeStart023),
                 QStringLiteral("内核启动失败：进程无法拉起（%1 内未起来）").arg(kReadyTimeoutMs));
        }
        return;
    }

    writePidFile(m_proc->processId());

    startReadyTimer();
}

void XrayProcess::startReadyTimer()
{
    m_readyTimer->start(kReadyTimeoutMs);
    if (m_socksPort > 0) {
        m_probeTimer->start(kPortProbeIntervalMs);
    }
}

void XrayProcess::probeSocksPort()
{
    if (m_state != State::Starting || m_socksPort <= 0) {
        m_probeTimer->stop();
        return;
    }
    if (m_probeSocket != nullptr) {
        return;
    }
    auto *socket = new QTcpSocket(this);
    m_probeSocket = socket;
    connect(socket, &QTcpSocket::connected, this, [this, socket]() {
        if (m_probeSocket == socket) {
            m_probeSocket = nullptr;
        }
        socket->abort();
        socket->deleteLater();
        checkReady();
    });
    connect(socket, &QTcpSocket::errorOccurred, this, [this, socket]() {
        if (m_probeSocket == socket) {
            m_probeSocket = nullptr;
        }
        socket->deleteLater();
    });
    socket->connectToHost(QHostAddress::LocalHost, static_cast<quint16>(m_socksPort));
}

void XrayProcess::checkStartedKeyword()
{
    if (m_state != State::Starting) {
        return;
    }
    if (!m_lastLogLine.contains(QLatin1String(kStartedKeyword), Qt::CaseInsensitive)) {
        return;
    }
    checkReady();
}

void XrayProcess::checkReady()
{
    if (m_state != State::Starting) {
        return;
    }
    m_readyTimer->stop();
    if (m_probeTimer->isActive()) {
        m_probeTimer->stop();
    }
    setState(State::Running);
    emit ready();
    emit started();
}

void XrayProcess::onFinished(int exitCode, QProcess::ExitStatus status)
{
    if (m_proc != nullptr) {
        const QString tail = QString::fromUtf8(m_proc->readAllStandardOutput());
        if (!tail.isEmpty()) {
            emitOutputLines(tail, QString(), false);
        }
    }

    removePidFile();
    if (m_probeTimer->isActive()) {
        m_probeTimer->stop();
    }

    if (m_stopRequested) {
        m_lastExitCode = exitCode;
        return;
    }

    m_lastExitCode = exitCode;
    const bool crashed = (status == QProcess::CrashExit);

    QString detail;
    if (crashed) {
        detail = QStringLiteral("内核意外退出（exit=%1，崩溃）").arg(exitCode);
    } else if (exitCode != 0) {
        detail = QStringLiteral("内核意外退出（exit=%1）").arg(exitCode);
    } else {
        detail = QStringLiteral("内核意外退出（exit=0，但进程不该自行结束）");
    }
    const QString translated = translateCoreMessage(m_lastCoreOutput, m_realityContext,
                                                     m_hysteriaContext);
    if (!translated.isEmpty()) {
        detail += QStringLiteral("；") + translated;
    }
    fail(QString::fromLatin1(kCodeStart023), detail);
}

void XrayProcess::writePidFile(qint64 pid)
{
    const QString path = Paths::corePidFile();
    QDir().mkpath(Paths::runtimeDir());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return;
    }
    f.write(QByteArray::number(pid));
    f.close();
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
        const QString line = QStringLiteral("[忽略] 内核已在 %1 状态，忽略重复启动请求")
                                 .arg(stateName(m_state));
        AppLog::instance().info(line);
        emit logLine(line);
        return;
    }

    if (m_proc != nullptr) {
        m_proc->disconnect(this);
        if (m_proc->state() != QProcess::NotRunning) {
            m_proc->kill();
            m_proc->waitForFinished(kKillWaitMs);
        }
        m_proc->deleteLater();
        m_proc = nullptr;
    }
    m_lastErrorCode.clear();
    m_lastErrorDetail.clear();
    m_lastCoreOutput.clear();
    m_stopRequested = false;

    m_corePath = corePath;
    m_config = config;
    m_configPath.clear();

    m_realityContext = false;
    m_hysteriaContext = false;
    const QJsonArray outbounds = config.value(QStringLiteral("outbounds")).toArray();
    if (!outbounds.isEmpty()) {
        const QJsonObject out = outbounds.first().toObject();
        const QString protocol = out.value(QStringLiteral("protocol")).toString();
        const QString security = out.value(QStringLiteral("streamSettings"))
                                     .toObject()
                                     .value(QStringLiteral("security"))
                                     .toString();
        m_hysteriaContext = (protocol == QLatin1String("hysteria"));
        m_realityContext = (security == QLatin1String("reality"));
    }
    m_socksPort = socksPortFromConfig(config);

    if (!acquireSingleInstanceLock()) {
        return;
    }

    reapOrphanCore();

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
        const QString line = QStringLiteral("[信息] 已处于停止状态");
        AppLog::instance().info(line);
        emit logLine(line);
        emit stopped(0);
        return;
    }

    if (m_state == State::Failed) {
        m_state = State::Failed;
        setState(State::Idle);
        emit stopped(0);
        return;
    }

    setState(State::Stopping);
    m_stopRequested = true;

    int exitCode = 0;
    if (m_proc != nullptr && m_proc->state() != QProcess::NotRunning) {
        m_proc->terminate();
        if (!m_proc->waitForFinished(kTerminateWaitMs)) {
            m_proc->kill();
            if (!m_proc->waitForFinished(kKillWaitMs)) {
                fail(QString::fromLatin1(kCodeStart023),
                     QStringLiteral("内核无法终止（SIGKILL 后仍未退出，pid=%1）")
                         .arg(m_proc->processId()));
                return;
            }
            exitCode = m_proc->exitCode();
        } else {
            exitCode = m_proc->exitCode();
        }
    }

    if (m_probeTimer->isActive()) {
        m_probeTimer->stop();
    }
    if (m_readyTimer->isActive()) {
        m_readyTimer->stop();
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
    if (lower.contains(QLatin1String("without tls")) && lower.contains(QLatin1String("prohibited"))) {
        return QStringLiteral("该节点的协议在无 TLS 时不允许连接公网地址："
                              "请确认订阅里的 security 参数是否被漏掉（应为本节点开启 tls 或 reality）");
    }

    QStringList lines;
    for (const QString &line : raw.split(QLatin1Char('\n'))) {
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty()) {
            continue;
        }
        lines << trimmed;
        if (lines.size() >= 2) {
            break;
        }
    }
    if (lines.isEmpty()) {
        return QStringLiteral("内核没有给出任何错误信息（退出码非 0）");
    }
    QString detail = QStringLiteral("%1 %2")
                         .arg(QString::fromUtf8(kTestPrefix),
                              Redact::logLine(lines.join(QStringLiteral(" | "))));
    if (hysteriaContext) {
        detail += QStringLiteral("；当前内核可能不支持 hysteria2，请升级 Xray");
    }
    return detail;
}
