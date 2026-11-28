#include "ConnectionController.h"

#include "AppLog.h"
#include "ConfigBuilder.h"
#include "JsonStore.h"
#include "Paths.h"
#include "XrayProcess.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>

namespace {

// —— 错误码（SPEC §错误码表；**不新增码**）——
constexpr char kCodeNoPath020[] = "XE-CORE-NOPATH-020";
constexpr char kCodePort024[] = "XE-CORE-PORT-024";
constexpr char kCodeBusy031[] = "XE-CONN-BUSY-031";
constexpr char kCodeNodeGone032[] = "XE-CONN-NODE-GONE-032";
constexpr char kCodeNodeDisabled033[] = "XE-CONN-NODE-DISABLED-033";
constexpr char kCodeWrite050[] = "XE-CFG-WRITE-050";

} // namespace

// ============================================================================
// 构造 / 析构
// ============================================================================

ConnectionController::ConnectionController(QObject *parent)
    : QObject(parent)
    , m_core(new XrayProcess(this))
{
    // 注意：本类有一个名为 connect() 的业务方法，它**遮蔽**了 QObject::connect。
    // 所以这里必须显式写 QObject::connect，否则编译器会去找
    // "ConnnectionController::connect(sender, signal, receiver, slot)" 而报错。
    QObject::connect(m_core, &XrayProcess::stateChanged, this, [this](XrayProcess::State s) {
        onCoreStateChanged(static_cast<int>(s));
    });
    QObject::connect(m_core, &XrayProcess::ready, this, &ConnectionController::onCoreReady);
    QObject::connect(m_core, &XrayProcess::stopped, this, &ConnectionController::onCoreStopped);
    QObject::connect(m_core, &XrayProcess::errorOccurred, this,
                     &ConnectionController::onCoreError);
    QObject::connect(m_core, &XrayProcess::logLine, this, &ConnectionController::onCoreLog);
}

ConnectionController::~ConnectionController()
{
    // 析构时不能只依赖 XrayProcess 的析构：那个会在事件循环里 wait，
    // 而这里要保证"返回时确实没有残留进程"。
    if (m_core != nullptr) {
        m_core->shutdownForExit();
    }
}

// ============================================================================
// 状态与日志
// ============================================================================

void ConnectionController::setState(State s)
{
    if (m_state == s) {
        return;
    }
    m_state = s;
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

void ConnectionController::appendLog(const QString &line)
{
    AppLog::instance().info(line);
    emit logLine(line);
}

void ConnectionController::fail(const QString &code, const QString &detail)
{
    m_lastErrorCode = code;
    m_lastErrorDetail = detail;

    const QString line = QStringLiteral("[错误] %1 %2").arg(code, detail);
    AppLog::instance().error(line);
    emit logLine(line);

    setState(State::Failed);
    emit errorOccurred(detail, code);
}

// ============================================================================
// 断开
// ============================================================================

void ConnectionController::disconnect()
{
    // 幂等：Disconnected 下点断开 = 无操作，只留一行 info，**不弹错**（SPEC §幂等）
    if (m_state == State::Disconnected) {
        appendLog(QStringLiteral("[信息] 已处于停止状态"));
        return;
    }

    // Failed 状态下点断开：回到 Disconnected（用户"清场"的语义）
    if (m_state == State::Failed) {
        m_activeProfileId.clear();
        m_configWritten = false;
        setState(State::Disconnected);
        return;
    }

    // Connecting 阶段点断开：取消启动。
    // 注意 XrayProcess 此时可能还在 -test 闸门里，stop() 会把它一起收拾掉
    // （幂等 + 强制终止），最终只留一条状态收敛路径（SPEC §并发同键）。
    setState(State::Disconnecting);
    m_configWritten = false;
    m_core->stop();
    // 后续状态由 onCoreStopped / onCoreStateChanged 收敛到 Disconnected
}

void ConnectionController::shutdownForExit()
{
    if (m_core != nullptr) {
        m_core->shutdownForExit();
    }
    m_activeProfileId.clear();
    m_configWritten = false;
    setState(State::Disconnected);
}

// ============================================================================
// 配置落盘（SPEC §配置生成规则 6 / B8）
//
// 顺序很重要：**先备份、再原子写**。
//   · 备份：旧 config.json → config.json.bak（覆盖上一份 .bak，只保 1 份）
//   · 写入：QSaveFile（tmp → fsync → rename），失败自动删临时文件
// 写失败是阻断级：绝不拿半截配置去跑内核。
// ============================================================================

bool ConnectionController::persistConfigFile(const QJsonObject &config)
{
    const QString target = Paths::configFile();
    const QString backup = Paths::configBackupFile();

    QDir().mkpath(QFileInfo(target).absolutePath());

    // ① 备份旧的（只保 1 份：JsonStore::backup 内部是 QFile::copy 覆盖语义）
    if (QFile::exists(target)) {
        JsonStore::backup(target);
    }

    // ② 原子写
    auto saved = JsonStore::writeObject(target, config);
    if (!saved) {
        fail(QString::fromLatin1(kCodeWrite050),
             QStringLiteral("配置文件写入失败：%1").arg(saved.error()));
        return false;
    }

    // ③ 权限 0600（配置里有节点凭据）。失败不阻断，记 warning。
    if (!QFile::setPermissions(target, QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        const QString warn = QStringLiteral("[提示] 无法把配置权限收紧到 0600：%1").arg(target);
        AppLog::instance().warn(warn);
        emit logLine(warn);
    }

    m_configWritten = true;
    Q_UNUSED(backup)
    return true;
}

// ============================================================================
// 连接主流程
// ============================================================================

void ConnectionController::connect(const Profile &p, const Settings &s)
{
    // —— ① 幂等闸门（SPEC §B7）：非终态一律拒绝，绝不启动第二个进程 ——
    if (m_state == State::Connecting || m_state == State::Connected
        || m_state == State::Disconnecting) {
        const QString detail =
            QStringLiteral("连接正在进行中（当前状态：%1）").arg(stateName(m_state));
        // 注意：BUSY 是"幂等忽略"语义，UI 不该把它当成致命错误弹大红框。
        // 这里仍然走 fail() 以统一错误通道，但文案明确写了"正在进行中"。
        const QString line = QStringLiteral("[忽略] %1 %2")
                                 .arg(QString::fromLatin1(kCodeBusy031), detail);
        AppLog::instance().warn(line);
        emit logLine(line);
        m_lastErrorCode = QString::fromLatin1(kCodeBusy031);
        m_lastErrorDetail = detail;
        emit errorOccurred(detail, QString::fromLatin1(kCodeBusy031));
        return;
    }

    // —— ② 内核路径（SPEC §B4）：禁止静默失败，也禁止去 PATH 里瞎找 ——
    const QString corePath = s.corePath();
    if (corePath.trimmed().isEmpty()) {
        fail(QString::fromLatin1(kCodeNoPath020),
             QStringLiteral("尚未设置 Xray 内核：请点『内核』选择可执行文件"));
        return;
    }

    // —— ③ 节点终态与可连性（终态不可变 / 可见但不连接）——
    if (p.id.trimmed().isEmpty() && p.server.trimmed().isEmpty()) {
        // 拿到的是空 Profile：等价于"节点已不存在"
        fail(QString::fromLatin1(kCodeNodeGone032),
             QStringLiteral("所选节点已不存在，请重新选择"));
        return;
    }
    if (!isKernelSupported(p.protocol)) {
        fail(QString::fromLatin1(kCodeNodeDisabled033),
             QStringLiteral("该节点当前内核不支持，无法连接（%1）")
                 .arg(p.unsupportedReason.isEmpty() ? protocolDisplayName(p.protocol)
                                                    : p.unsupportedReason));
        return;
    }

    // —— ④ 进入 Connecting ——
    m_lastErrorCode.clear();
    m_lastErrorDetail.clear();
    m_activeProfileId = p.id;
    setState(State::Connecting);
    appendLog(QStringLiteral("[连接] 准备连接节点：%1（%2）")
                  .arg(p.name, protocolDisplayName(p.protocol)));

    // —— ⑤ 端口探测（SPEC §配置生成规则 1：从设置值起，最多试 20 个）——
    int socksPort = 0;
    int httpPort = 0;
    QString portError;
    if (!ConfigBuilder::pickPortPair(s.socksPort(), s.httpPort(), &socksPort, &httpPort,
                                     &portError)) {
        fail(QString::fromLatin1(kCodePort024),
             QStringLiteral("本地端口 %1–%2 与 %3–%4 范围内没有可用端口，"
                            "请释放端口或在设置里改端口")
                 .arg(s.socksPort())
                 .arg(s.socksPort() + ConfigBuilder::kMaxPortTries - 1)
                 .arg(s.httpPort())
                 .arg(s.httpPort() + ConfigBuilder::kMaxPortTries - 1));
        return;
    }
    m_socksPort = socksPort;
    m_httpPort = httpPort;
    appendLog(QStringLiteral("[连接] 本地端口：socks=%1，http=%2").arg(socksPort).arg(httpPort));

    // —— ⑥ 生成配置（含端口第二道断言 + reality×transport 校验）——
    BuildOptions options;
    options.socksPort = socksPort;
    options.httpPort = httpPort;
    options.apiPort = s.apiPort();
    options.statsEnabled = s.statsEnabled();

    const BuildResult built = ConfigBuilder::build(p, options);
    if (!built.ok) {
        fail(built.errorCode.isEmpty() ? QString::fromLatin1(kCodeWrite050) : built.errorCode,
             built.errorDetail);
        return;
    }
    for (const QString &warning : built.warnings) {
        appendLog(QStringLiteral("[提示] ") + warning);
    }

    // —— ⑦ 落盘（先备份再原子写）——
    if (!persistConfigFile(built.config)) {
        return;  // fail() 已在内部调用
    }
    emit localPortsChanged(m_socksPort, m_httpPort);

    // —— ⑧ 拉起内核（XrayProcess 内部还会再跑一次 `-test` 闸门）——
    m_core->setSocksPortHint(m_socksPort);
    m_core->start(corePath, built.config);
    // 后续全部由 XrayProcess 的信号驱动：
    //   ready()        → Connected
    //   errorOccurred  → Failed
    //   stopped        → Disconnected
}

// ============================================================================
// 内核信号转发
// ============================================================================

void ConnectionController::onCoreStateChanged(int state)
{
    const auto coreState = static_cast<XrayProcess::State>(state);
    // 内核侧的 Idle 在连接流程里没有独立含义（我们自己的状态机才是权威），
    // 所以只把"回到 Idle"翻译成收敛，其余交给 ready/error/stopped 三个信号。
    if (coreState == XrayProcess::State::Idle && m_state == State::Disconnecting) {
        setState(State::Disconnected);
    }
}

void ConnectionController::onCoreReady()
{
    // ready = 进程活着 + socks 端口在听。**不等于能上网**（CONTRACT §5.9）。
    if (m_state != State::Connecting) {
        return;
    }
    appendLog(QStringLiteral("[连接] 内核已就绪（本地 socks 端口 %1 可连接）").arg(m_socksPort));
    setState(State::Connected);
}

void ConnectionController::onCoreStopped(int exitCode)
{
    // 主动断开路径：Disconnecting → Disconnected
    if (m_state == State::Disconnecting) {
        appendLog(QStringLiteral("[连接] 内核已停止（exit=%1）").arg(exitCode));
        m_activeProfileId.clear();
        m_configWritten = false;
        setState(State::Disconnected);
        return;
    }
    // 连接中/已连接却收到 stopped：说明内核自己退了。XrayProcess 会先报 errorOccurred，
    // 这里只做状态收敛，避免重复报错（SPEC §并发同键：只允许一条最终状态）。
    if (m_state == State::Connected || m_state == State::Connecting) {
        m_activeProfileId.clear();
        m_configWritten = false;
        setState(State::Disconnected);
    }
}

void ConnectionController::onCoreError(const QString &message, const QString &code)
{
    // XrayProcess 已经做过 §6.3.1 的中文映射，这里直接沿用（不重复翻译）。
    fail(code.isEmpty() ? QString::fromLatin1(kCodeWrite050) : code, message);
}

void ConnectionController::onCoreLog(const QString &line)
{
    // 内核日志原样转发给 UI / AppLog（已在内核侧脱敏过一遍）
    emit logLine(line);
}
