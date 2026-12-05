#include "ConnectionController.h"

#include "AppLog.h"
#include "ConfigBuilder.h"
#include "JsonStore.h"
#include "RoutingRule.h"
#include "Paths.h"
#include "XrayProcess.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>

namespace {

constexpr char kCodeNoPath020[] = "XE-CORE-NOPATH-020";
constexpr char kCodePort024[] = "XE-CORE-PORT-024";
constexpr char kCodeBusy031[] = "XE-CONN-BUSY-031";
constexpr char kCodeNodeGone032[] = "XE-CONN-NODE-GONE-032";
constexpr char kCodeNodeDisabled033[] = "XE-CONN-NODE-DISABLED-033";
constexpr char kCodeWrite050[] = "XE-CFG-WRITE-050";

} // namespace

ConnectionController::ConnectionController(QObject *parent)
    : QObject(parent)
    , m_core(new XrayProcess(this))
{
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
    if (m_core != nullptr) {
        m_core->shutdownForExit();
    }
}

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

int ConnectionController::processId() const
{
    return m_core != nullptr ? m_core->processId() : 0;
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

void ConnectionController::disconnect()
{
    if (m_state == State::Disconnected) {
        appendLog(QStringLiteral("[信息] 已处于停止状态"));
        return;
    }

    if (m_state == State::Failed) {
        m_activeProfileId.clear();
        m_configWritten = false;
        setState(State::Disconnected);
        return;
    }

    setState(State::Disconnecting);
    m_configWritten = false;
    m_core->stop();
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

bool ConnectionController::persistConfigFile(const QJsonObject &config)
{
    const QString target = Paths::configFile();
    const QString backup = Paths::configBackupFile();

    QDir().mkpath(QFileInfo(target).absolutePath());

    if (QFile::exists(target)) {
        JsonStore::backup(target);
    }

    auto saved = JsonStore::writeObject(target, config);
    if (!saved) {
        fail(QString::fromLatin1(kCodeWrite050),
             QStringLiteral("配置文件写入失败：%1").arg(saved.error()));
        return false;
    }

    if (!QFile::setPermissions(target, QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        const QString warn = QStringLiteral("[提示] 无法把配置权限收紧到 0600：%1").arg(target);
        AppLog::instance().warn(warn);
        emit logLine(warn);
    }

    m_configWritten = true;
    Q_UNUSED(backup)
    return true;
}

void ConnectionController::connect(const Profile &p, const Settings &s)
{
    if (m_state == State::Connecting || m_state == State::Connected
        || m_state == State::Disconnecting) {
        const QString detail =
            QStringLiteral("连接正在进行中（当前状态：%1）").arg(stateName(m_state));
        const QString line = QStringLiteral("[忽略] %1 %2")
                                 .arg(QString::fromLatin1(kCodeBusy031), detail);
        AppLog::instance().warn(line);
        emit logLine(line);
        m_lastErrorCode = QString::fromLatin1(kCodeBusy031);
        m_lastErrorDetail = detail;
        emit errorOccurred(detail, QString::fromLatin1(kCodeBusy031));
        return;
    }

    const QString corePath = s.corePath();
    if (corePath.trimmed().isEmpty()) {
        fail(QString::fromLatin1(kCodeNoPath020),
             QStringLiteral("尚未设置 Xray 内核：请点『内核』选择可执行文件"));
        return;
    }

    if (p.id.trimmed().isEmpty() && p.server.trimmed().isEmpty()) {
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

    m_lastErrorCode.clear();
    m_lastErrorDetail.clear();
    m_activeProfileId = p.id;
    setState(State::Connecting);
    appendLog(QStringLiteral("[连接] 准备连接节点：%1（%2）")
                  .arg(p.name, protocolDisplayName(p.protocol)));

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

    BuildOptions options;
    options.socksPort = socksPort;
    options.httpPort = httpPort;
    options.apiPort = s.apiPort();
    options.statsEnabled = s.statsEnabled();
    options.routingMode = s.routingMode();
    options.allowLan = s.allowLan();
    options.dnsEnabled = s.dnsEnabled();
    options.dnsRemote = s.dnsRemote();
    options.dnsDirect = s.dnsDirect();
    options.muxEnabled = s.muxEnabled();
    options.allowInsecure = s.allowInsecure();
    options.customRules = RoutingRuleStore::shared().rules();
    options.adBlockEnabled = s.adBlockEnabled();
    options.dnsStrategy = s.dnsStrategy();
    options.geoAssetsAvailable =
        QFile::exists(Paths::dataDir() + QStringLiteral("/geoip.dat"))
        && QFile::exists(Paths::dataDir() + QStringLiteral("/geosite.dat"));

    const BuildResult built = ConfigBuilder::build(p, options);
    if (!built.ok) {
        fail(built.errorCode.isEmpty() ? QString::fromLatin1(kCodeWrite050) : built.errorCode,
             built.errorDetail);
        return;
    }
    for (const QString &warning : built.warnings) {
        appendLog(QStringLiteral("[提示] ") + warning);
    }

    if (!persistConfigFile(built.config)) {
        return;
    }
    emit localPortsChanged(m_socksPort, m_httpPort);

    m_core->setSocksPortHint(m_socksPort);
    m_core->start(corePath, built.config);
}

void ConnectionController::onCoreStateChanged(int state)
{
    const auto coreState = static_cast<XrayProcess::State>(state);
    if (coreState == XrayProcess::State::Idle && m_state == State::Disconnecting) {
        setState(State::Disconnected);
    }
}

void ConnectionController::onCoreReady()
{
    if (m_state != State::Connecting) {
        return;
    }
    appendLog(QStringLiteral("[连接] 内核已就绪（本地 socks 端口 %1 可连接）").arg(m_socksPort));
    setState(State::Connected);
}

void ConnectionController::onCoreStopped(int exitCode)
{
    if (m_state == State::Disconnecting) {
        appendLog(QStringLiteral("[连接] 内核已停止（exit=%1）").arg(exitCode));
        m_activeProfileId.clear();
        m_configWritten = false;
        setState(State::Disconnected);
        return;
    }
    if (m_state == State::Connected || m_state == State::Connecting) {
        m_activeProfileId.clear();
        m_configWritten = false;
        setState(State::Disconnected);
    }
}

void ConnectionController::onCoreError(const QString &message, const QString &code)
{
    fail(code.isEmpty() ? QString::fromLatin1(kCodeWrite050) : code, message);
}

void ConnectionController::onCoreLog(const QString &line)
{
    emit logLine(line);
}
