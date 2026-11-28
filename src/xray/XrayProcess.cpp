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

// —— 错误码（SPEC §错误码表；集中定义防拼写漂移，**不新增码**）——
constexpr char kCodeMissing021[] = "XE-CORE-MISSING-021";
constexpr char kCodeStart023[] = "XE-CORE-START-023";
[[maybe_unused]] constexpr char kCodePort024[] = "XE-CORE-PORT-024";
constexpr char kCodeBusy031[] = "XE-CONN-BUSY-031";

// 就绪关键字（§6.3 第 5 步）：loglevel=warning 下内核仍会打
// `[Warning] core: Xray <ver> started`（【实测】），所以这个判据成立。
constexpr char kStartedKeyword[] = "started";

// §5.7 要求校验输出逐行带 `[校验] ` 前缀
// 注意：这个字面量是 **UTF-8 字节**，转 QString 必须 QString::fromUtf8()。
// 用 fromLatin1() 会把三个汉字拆成乱码，日志页与错误弹窗里都会显示问号。
constexpr char kTestPrefix[] = "[校验] ";

// 端口探活间隔（就绪判定的第二条路径）
constexpr int kPortProbeIntervalMs = 150;

} // namespace

// ============================================================================
// 构造 / 析构
// ============================================================================

XrayProcess::XrayProcess(QObject *parent)
    : QObject(parent)
    , m_lock(new QLockFile(Paths::lockFile()))
{
    // staleLockTime = 0：让 QLockFile 按 pid 是否存活判断"锁是不是僵的"。
    // 默认 30s 太保守 —— 崩过一次后用户要等半分钟才能再连，纯属折磨。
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
    // 析构必须保证子进程死掉：否则那个残留会在下次启动时变成"抢流量"的元凶
    // （SO_REUSEPORT，§6.3.2）。这里不复用 stop()：它要 emit 信号、还要等事件循环，
    // 析构期都不合适。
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

// ============================================================================
// 状态与查询
// ============================================================================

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

// ============================================================================
// 失败路径
// ============================================================================

void XrayProcess::fail(const QString &code, const QString &detail)
{
    m_lastErrorCode = code;
    m_lastErrorDetail = detail;

    const QString line = QStringLiteral("[错误] %1 %2").arg(code, detail);
    AppLog::instance().error(line);
    emit logLine(line);

    // 失败时一定把进程停干净：不留残留是 §6.3.2 的硬要求。
    if (m_proc != nullptr && m_proc->state() != QProcess::NotRunning) {
        m_stopRequested = true;  // 这次退出是预期的，别再报"意外退出"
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

// ============================================================================
// 日志行处理（只 emit **完整行**）
//
// QProcess 的 readyRead 给的是任意切片的字节流：半行、一行半、几行都可能。
// 直接逐次 emit 会把一行日志拆成两条，UI 上看起来像"日志乱码"。
// 所以用 m_partial 缓冲，只在遇到 '\n' 时才吐出一行。
// ============================================================================

// 把原始输出（**未脱敏**）留一份给 §6.3.1 映射表做子串匹配。
// 为什么不能用脱敏后的文本：映射表要匹配 `invalid "password"` 这类原文片段，
// 而 Redact::logLine() 会把 keys=value 形态的值掩掉，匹配就会失效。
// 缓冲上限 32 KiB —— 内核出错时几十行就够定位，再长也没有额外信息量。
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
        line.remove(QLatin1Char('\r'));  // 兼容 CRLF
        appendDiagnosticText(line, collect);
        if (!line.trimmed().isEmpty()) {
            m_lastLogLine = line;
            ++m_logLineCounter;
            // 每一行都过脱敏：配置里可能有节点域名/凭据出现在内核回显中
            const QString safe = Redact::logLine(line);
            const QString out = prefix.isEmpty() ? safe : prefix + safe;
            AppLog::instance().info(out);
            emit logLine(out);
        }
        newlineIndex = m_partial.indexOf(QLatin1Char('\n'));
    }
    // 保护：若内核长时间不吐换行（极端情况），避免 m_partial 无限增长
    constexpr int kMaxPartial = 64 * 1024;
    if (m_partial.size() > kMaxPartial) {
        appendDiagnosticText(m_partial, collect);
        const QString safe = Redact::logLine(m_partial);
        AppLog::instance().info(safe);
        emit logLine(safe);
        m_partial.clear();
    }
}

// ============================================================================
// ① 单实例锁（§6.3 第 0 步）
//
// 只防"用户开了两个 Xraya"。防不住"上次崩溃残留的 xray 子进程" ——
// 那是下一步 reapOrphanCore() 的事，两者缺一不可。
// ============================================================================

bool XrayProcess::acquireSingleInstanceLock()
{
    if (m_lock == nullptr) {
        m_lock = new QLockFile(Paths::lockFile());
        m_lock->setStaleLockTime(0);
    }
    // tryLock(0)：立刻返回，绝不阻塞 UI。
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

// ============================================================================
// ② 孤儿内核清理（§6.3 第 0b 步）
//
// 【实测】残留的 xray 不会自愈：它带着 SO_REUSEPORT 与新进程**共享**端口，
// 各分走一半连接（两个进程都在工作，10 次请求 5:5）。
// 用户表现是「有时能上网、有时不能」，进程/日志/端口全都正常 —— 最难查的一类。
//
// 【实测】`xray run` **不 fork 任何子进程** ⇒ 不存在"父死子活"，
// 按 pid 文件里的 PID 精确清理即可（不用 pgrep 广域扫，避免误杀用户别的 xray）。
// ============================================================================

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
        // pid 文件坏了 / 指向自己（不可能，但绝不自杀）
        QFile::remove(pidPath);
        return;
    }

#ifdef Q_OS_UNIX
    auto isAlive = [pid]() { return ::kill(static_cast<pid_t>(pid), 0) == 0; };

    if (!isAlive()) {
        QFile::remove(pidPath);
        return;
    }

    // 确认它确实是内核：防 pid 被复用时误杀无关进程
    bool looksLikeCore = true;  // /proc 不可用时的保守默认（pid 文件是我们自己写的）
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

// ============================================================================
// ③ 校验 corePath（§6.3 第 1 步）
// ============================================================================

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

// ============================================================================
// 配置落盘（runtimeDir()/config.json，chmod 600）
//
// 配置里有节点凭据（uuid / 密码 / reality 公钥），必须 0600。
// 用 QSaveFile：内部就是 tmp → fsync → rename，断电不会留 0 字节文件。
// ============================================================================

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
    // 权限收紧失败不阻断（某些文件系统不支持权限位），但必须留痕。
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
    // 优先用调用方显式给的提示（ConnectionController 更清楚实际生效的端口）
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

// ============================================================================
// ④ 第一段：`-test` 校验闸门（§6.3 第 3 步、§5.7）
//
// **判定只认退出码**：0 通过；其余一律失败。
// 禁止 grep "Configuration OK"（locale / loglevel / 文案变更都会让它失效）。
// 校验期间状态保持 Idle —— 否则 UI 会闪一下"连接中"。
// ============================================================================

void XrayProcess::runConfigTest()
{
    m_collectedTestOutput.clear();
    m_partial.clear();

    m_testProc = new QProcess(this);
    // 【实测】xray 全部输出走 stdout，stderr 恒空。
    // MergedChannels 让 stderr 也汇入 stdout 通道，一个 readAllStandardOutput 全拿到。
    m_testProc->setProcessChannelMode(QProcess::MergedChannels);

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
                // 把残留输出读干（最后一行常常没有换行符）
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

                // ——— 唯一判据：退出码 ———
                if (exitCode == 0) {
                    launchCore();  // 通过 → 第二段真启动
                    return;
                }
                // 失败：原文（已脱敏）交给 §6.3.1 映射表翻成中文
                fail(QString::fromLatin1(kCodeStart023),
                     translateCoreMessage(m_collectedTestOutput, m_realityContext,
                                          m_hysteriaContext));
            });

    QStringList args;
    args << QStringLiteral("run") << QStringLiteral("-c") << m_configPath
         << QStringLiteral("-test");
    m_testProc->start(m_corePath, args);
    if (!m_testProc->waitForStarted(kTestTimeoutMs)) {
        // waitForStarted 失败时 errorOccurred(FailedToStart) 也会来，
        // 这里只在确实没有报错的情况下兜底。
        if (m_lastErrorCode.isEmpty()) {
            fail(QString::fromLatin1(kCodeStart023),
                 QStringLiteral("配置校验失败：内核无法启动（%1 内未起来）").arg(kTestTimeoutMs));
        }
        return;
    }

    // 超时兜底：8s 还没结束就直接杀掉（§5.7）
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

// ============================================================================
// ⑤ 第二段：真启动（§6.3 第 4 步）
// ============================================================================

void XrayProcess::launchCore()
{
    setState(State::Starting);

    m_partial.clear();
    m_stopRequested = false;
    m_proc = new QProcess(this);
    // 同上：合并通道 + **只连 stdout**
    m_proc->setProcessChannelMode(QProcess::MergedChannels);

    connect(m_proc, &QProcess::readyReadStandardOutput, this, [this]() {
        if (m_proc == nullptr) {
            return;
        }
        const QString text = QString::fromUtf8(m_proc->readAllStandardOutput());
        const int before = m_logLineCounter;
        emitOutputLines(text, QString(), false);
        // 就绪判定的第一条路径：stdout 里出现 "started" 关键字（§6.3 第 5 步）。
        // 【实测】loglevel=warning 下内核仍会打
        //   `[Warning] core: Xray <ver> started`
        // 所以这个判据在 warning 级别下同样成立（§5.5）。
        // 注意：这里用 "刚处理过的行" 判断，而不是拿整段 text 判断 ——
        // text 可能同时含半行，直接用 text 会把一行拆成两半时误判。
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

    // 记 pid 供下次启动的孤儿清理（§6.3 第 0b 步靠它）
    writePidFile(m_proc->processId());

    startReadyTimer();
}

// ============================================================================
// ⑥ 就绪判定（§6.3 第 5 步）：stdout 出现 "started" | socks 端口可连，先到先得
//
// ⚠️ 这一步只证明"进程活了 + 端口在听"，**不是"能上网"**（§5.9）。
//     `{}` 这种空配置也能过 -test 并通过这里的判定。
//     真正的可用性判据是真实握手（generate_204 期望 204），属 T16。
// ============================================================================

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
        return;  // 上一轮还没结束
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

// 就绪判定路径①：内核 stdout 出现 "started" 关键字。
// 独立成函数便于两条路径（关键字 / 端口探活）最后都收敛到 checkReady()。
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

    // 主动 stop() / fail() 期间的退出属预期，由那两处负责后续状态
    if (m_stopRequested) {
        m_lastExitCode = exitCode;
        return;
    }

    // —— 意外退出 = 崩溃检测（§6.4）——
    m_lastExitCode = exitCode;
    const bool crashed = (status == QProcess::CrashExit);

    // 判据：**只判 != 0 为失败，不枚举具体码**（§6.4.1 实现纪律）
    QString detail;
    if (crashed) {
        detail = QStringLiteral("内核意外退出（exit=%1，崩溃）").arg(exitCode);
    } else if (exitCode != 0) {
        detail = QStringLiteral("内核意外退出（exit=%1）").arg(exitCode);
    } else {
        // exit 0 但状态是 Running/Starting：同样不正常（内核不该自己退）
        detail = QStringLiteral("内核意外退出（exit=0，但进程不该自行结束）");
    }
    // 附带内核最后说的话，用户才有线索
    const QString translated = translateCoreMessage(m_lastCoreOutput, m_realityContext,
                                                     m_hysteriaContext);
    if (!translated.isEmpty()) {
        detail += QStringLiteral("；") + translated;
    }
    fail(QString::fromLatin1(kCodeStart023), detail);
}

// ============================================================================
// pid 文件
// ============================================================================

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

// ============================================================================
// 公共入口：start
// ============================================================================

void XrayProcess::start(const QString &corePath, const QJsonObject &config)
{
    // —— 前置：不允许在非终态重复 start（防"双击连接"起两个进程）——
    if (m_state == State::Starting || m_state == State::Running
        || m_state == State::Stopping) {
        const QString line = QStringLiteral("[忽略] 内核已在 %1 状态，忽略重复启动请求")
                                 .arg(stateName(m_state));
        AppLog::instance().info(line);
        emit logLine(line);
        return;
    }

    // —— 清理上一次的残留状态 ——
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

    // 从 config 里推上下文，供 §6.3.1 的报错映射用（不需要调用方额外传 Profile）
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

    // —— 第 0 步：单实例锁 ——
    if (!acquireSingleInstanceLock()) {
        return;
    }

    // —— 第 0b 步：孤儿内核清理 ——
    reapOrphanCore();

    // —— 第 1 步：校验 corePath ——
    if (!validateCorePath(corePath)) {
        return;
    }

    // —— 第 2 步：配置落盘（chmod 600）——
    if (!persistConfig(config)) {
        return;
    }

    // —— 第 3 步：-test 闸门（异步，通过后自动进入第 4 步）——
    // 注意状态此时**仍是 Idle**，UI 不会闪"连接中"（§6.3）。
    runConfigTest();
}

// ============================================================================
// 公共入口：stop（幂等）
// ============================================================================

void XrayProcess::stop()
{
    // 幂等：Idle 下调 stop() = 无操作，只留一行 info，**不 emit failed**（§6.4）
    if (m_state == State::Idle) {
        const QString line = QStringLiteral("[信息] 已处于停止状态");
        AppLog::instance().info(line);
        emit logLine(line);
        emit stopped(0);
        return;
    }

    // Failed 状态下 stop() = 把状态复位到 Idle（用户点了"断开"就该回到可连接）
    if (m_state == State::Failed) {
        m_state = State::Failed;  // 显式写一次，方便读代码时确认意图
        setState(State::Idle);
        emit stopped(0);
        return;
    }

    setState(State::Stopping);
    m_stopRequested = true;

    int exitCode = 0;
    if (m_proc != nullptr && m_proc->state() != QProcess::NotRunning) {
        // SIGTERM（【实测】优雅退出、退出码 0、1–3ms，几乎不会走到 kill 分支）
        m_proc->terminate();
        if (!m_proc->waitForFinished(kTerminateWaitMs)) {
            m_proc->kill();
            if (!m_proc->waitForFinished(kKillWaitMs)) {
                // kill 之后还活着：这是真的停不下来了（SPEC B12 要求取消退出）
                // 注意：这里**不能**把 pid 文件删掉 —— 那个进程还在跑，
                // 下次启动的孤儿清理要靠它。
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
    // closeEvent 路径：不管当前什么状态，回到"无残留进程"。
    if (m_state == State::Idle) {
        return;
    }
    stop();
}

// ============================================================================
// §6.3.1 内核报错 → 用户可读中文（**必做**，否则用户会被误导）
//
// 内核的错误信息是写给"配置作者"的，不是写给用户的。
// 直接甩原文会让用户查错方向 —— 最典型的是 reality 公钥：
// 内核内部把公钥存在 password 字段里，报错写 `invalid "password"`，
// 用户会以为是节点密码错了，去改密码，怎么改都没用。
//
// 匹配规则：**不区分大小写的子串匹配，从上到下，命中即停**。
// 原文永远进日志页（[校验] 前缀），这里只负责弹窗/状态条的文案 —— 两者都要有。
// ============================================================================

QString XrayProcess::translateCoreMessage(const QString &rawOutput, bool realityContext,
                                          bool hysteriaContext)
{
    const QString raw = rawOutput.trimmed();
    const QString lower = raw.toLower();

    // —— 按 §6.3.1 表格的顺序匹配（顺序即优先级，命中即停）——
    // ⚠️ 顺序不能随手调：`invalid "password"` 必须排在 "Failed to build REALITY config"
    //    **之前** —— 真实内核的 reality 报错往往同时包含这两段，
    //    先命中前者才能告诉用户"是公钥不对"（后者只会说"构建失败"，指向性差一档）。
    //
    // ① invalid / empty "password"：reality 语境下指的是**公钥**，不是密码（§16-18）
    if (lower.contains(QLatin1String("invalid \"password\""))
        || lower.contains(QLatin1String("empty \"password\""))) {
        if (realityContext) {
            return QStringLiteral("REALITY 公钥格式不正确（publicKey 无效），请重新导入该节点");
        }
        return QStringLiteral("凭据格式不正确（password 无效）");
    }
    // ② REALITY 构建失败：字段名/取值问题（§16-18）
    if (lower.contains(QLatin1String("failed to build reality config"))) {
        return QStringLiteral("REALITY 配置无法构建：请检查 publicKey / shortId / serverName 是否与节点一致");
    }
    // ③ allowInsecure：老数据残留（§4.5-D）
    if (lower.contains(QLatin1String("allowinsecure"))
        && lower.contains(QLatin1String("has been removed"))) {
        return QStringLiteral("配置里出现了已移除的参数（allowInsecure），请重新导入该订阅以自动清理");
    }
    // ④ reality × 非法传输（§5.4）
    if (lower.contains(QLatin1String("reality only supports"))) {
        return QStringLiteral("REALITY 仅支持 tcp/grpc/xhttp 传输，该节点的传输方式不被内核支持");
    }
    // ⑤ 协议/传输不被内核认识（tuic、h2、quic 都会命中）
    if (lower.contains(QLatin1String("unknown config id"))
        || lower.contains(QLatin1String("unknown transport protocol"))) {
        return QStringLiteral("内核不认识该配置项（协议或传输方式不受支持），该节点可能无法使用");
    }
    // ⑥ hysteria 传输绑死（§1.4）
    if (lower.contains(QLatin1String("not hysteria transport"))) {
        return QStringLiteral("hysteria2 的传输方式必须是 hysteria，当前配置不被内核接受");
    }
    // ⑦ 端口被占用：真启动时才会出现（-test 不绑端口）
    if (lower.contains(QLatin1String("address already in use"))
        || lower.contains(QLatin1String("bind: "))) {
        return QStringLiteral("本地端口被占用，请在设置里更换端口（XE-CORE-PORT-024）");
    }
    // ⑧ vless 缺 encryption（最容易被漏的必填项，§2.8）
    if (lower.contains(QLatin1String("please add/set \"encryption\""))) {
        return QStringLiteral("vless 用户缺少 encryption:\"none\"（这是内核必填项）");
    }
    // ⑨ vless/trojan 无 TLS 却连公网地址（本轮新实测，见 ConfigBuilder.cpp 注释）
    if (lower.contains(QLatin1String("without tls")) && lower.contains(QLatin1String("prohibited"))) {
        return QStringLiteral("该节点的协议在无 TLS 时不允许连接公网地址："
                              "请确认订阅里的 security 参数是否被漏掉（应为本节点开启 tls 或 reality）");
    }

    // —— 兜底：原文首 2 行（脱敏后）+ `[校验] ` 前缀 ——
    // 不能让用户看不到任何原因。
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
