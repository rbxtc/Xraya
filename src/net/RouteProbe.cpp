#include "RouteProbe.h"

#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>

namespace {

// 一行里'地址'的取法：
//   · `*` 开头表示没有应答，直接返回空；
//   · 带括号的 `gateway (192.168.1.1)` 取括号里的地址 —— 那才是真正的跳点，
//     前面的主机名只是工具顺手打印的名字；
//   · 其余情况取第一个空白分隔 token（traceroute -n / tracepath -n 下
//     第一列就是 IPv4 或 IPv6 地址）。
QString firstAddressToken(const QString &rest)
{
    const QString text = rest.trimmed();
    if (text.isEmpty() || text.startsWith(QLatin1Char('*')))
        return QString();

    static const QRegularExpression parenRe(QStringLiteral(R"(\(([^)\s]+)\))"));
    const QRegularExpressionMatch pm = parenRe.match(text);
    if (pm.hasMatch())
        return pm.captured(1);

    static const QRegularExpression wsRe(QStringLiteral("\\s+"));
    const QString first = text.split(wsRe, Qt::SkipEmptyParts).value(0);
    return first.startsWith(QLatin1Char('*')) ? QString() : first;
}

// 一行里第一个 RTT 的取法：
//   · 支持 `1.234 ms`、`1.234ms`、`12 ms`；
//   · 一行有多个 RTT（traceroute 默认 q=3）时取**第一个**，与我们的
//     `-q 1` 口径一致，也避免"最小值"在解析层引入额外的排序语义；
//   · 没有 RTT 时返回 -1，绝不猜成 0。
int firstRttMs(const QString &rest)
{
    static const QRegularExpression rttRe(QStringLiteral(R"((\d+(?:\.\d+)?)\s*ms)"));
    const QRegularExpressionMatch m = rttRe.match(rest);
    if (!m.hasMatch())
        return -1;

    bool ok = false;
    const double ms = m.captured(1).toDouble(&ok);
    if (!ok)
        return -1;
    return static_cast<int>(qRound(ms));
}

} // namespace

RouteProbe::RouteProbe(QObject *parent)
    : QObject(parent)
{
    m_timeout = new QTimer(this);
    m_timeout->setSingleShot(true);
    connect(m_timeout, &QTimer::timeout, this, &RouteProbe::onTimeout);
}

RouteProbe::~RouteProbe()
{
    // 一定要收尾：否则一个仍在运行的 QProcess 会在析构时发出信号，
    // 甚至出现 "Destroyed while process is still running" 的警告。
    teardownProcess();
}

QString RouteProbe::findToolExecutable(const QStringList &candidates)
{
    for (const QString &name : candidates) {
        if (name.trimmed().isEmpty())
            continue;
        const QString path = QStandardPaths::findExecutable(name);
        if (!path.isEmpty())
            return path;
    }
    return QString();
}

void RouteProbe::start(const QString &host)
{
    // 幂等：上一次没收敛就先收掉，避免并发探测互相覆盖结果。
    cancel();

    // 每次探测重新确定工具；本次没找到时 toolName() 不应残留上一次的值。
    m_toolName.clear();
    m_toolPath.clear();

    const QString target = host.trimmed();
    // 以 '-' 开头的目标会被工具当成选项（虽然 QProcess 用参数列表已经
    // 杜绝了 shell 注入，但语义上仍然不是合法 host）。
    if (target.isEmpty() || target.startsWith(QLatin1Char('-'))) {
        emit failed(QStringLiteral("跳点检测目标无效"));
        return;
    }

    static const QStringList candidates = { QStringLiteral("traceroute"),
                                            QStringLiteral("tracepath") };
    const QString path = findToolExecutable(candidates);
    if (path.isEmpty()) {
        emit failed(QStringLiteral("当前环境不支持跳点检测（未找到 traceroute / tracepath）"));
        return;
    }

    m_toolPath = path;
    m_toolName = QFileInfo(path).fileName().contains(QStringLiteral("tracepath"))
                     ? QStringLiteral("tracepath")
                     : QStringLiteral("traceroute");

    QStringList args;
    if (m_toolName == QStringLiteral("traceroute")) {
        // -n 不反解域名；-q 1 每跳只探测一次；-w 2 每跳最多等 2 秒；
        // -m 30 最多 30 跳。这组参数在 Linux / macOS 上通用。
        args << QStringLiteral("-n") << QStringLiteral("-q") << QStringLiteral("1")
             << QStringLiteral("-w") << QStringLiteral("2")
             << QStringLiteral("-m") << QStringLiteral("30") << target;
    } else {
        // tracepath 的 -n 同样是不做反解。
        args << QStringLiteral("-n") << target;
    }

    // 每次探测新建一个 QProcess：旧进程被 kill 后其 finished 信号可能还会
    // 晚到，复用同一个对象会让"旧进程的收尾"被误当成"新进程结束"。
    m_process = new QProcess(this);
    // 合并 stderr：traceroute 的 warning、tracepath 的提示都可能混在错误流里，
    // 解析器要能看到全部输出才能跳过噪声并给出可读的失败原因。
    m_process->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_process, &QProcess::readyReadStandardOutput, this, &RouteProbe::onReadyRead);
    connect(m_process, &QProcess::finished, this, &RouteProbe::onProcessFinished);
    connect(m_process, &QProcess::errorOccurred, this, &RouteProbe::onProcessError);

    m_buffer.clear();
    m_busy = true;
    m_timeout->start(kTimeoutMs);
    m_process->start(path, args);
}

void RouteProbe::cancel()
{
    if (m_timeout != nullptr)
        m_timeout->stop();
    m_busy = false;
    teardownProcess();
    m_buffer.clear();
}

void RouteProbe::onReadyRead()
{
    if (m_process == nullptr)
        return;
    m_buffer += m_process->readAllStandardOutput();
}

void RouteProbe::onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
    // cancel() / 超时收尾已经走过，这里不能再发第二条结果。
    if (!m_busy)
        return;

    if (m_process != nullptr)
        m_buffer += m_process->readAllStandardOutput();

    const QVector<Hop> hops = parseCurrentOutput();
    const QString output = QString::fromLocal8Bit(m_buffer);

    if (exitStatus == QProcess::NormalExit && exitCode == 0) {
        // 正常结束：即使没有解析到跳点也按"成功但为空"交付，
        // 由调用方决定怎么展示（例如目标就是本机时可能只有 1 跳）。
        finishWith(hops, false);
        return;
    }

    if (!hops.isEmpty()) {
        // 工具退出码非零但已经打印了真实跳点（常见的如某一跳 ICMP 受限），
        // 这些跳点是真实存在的，照常交付；异常退出标记为不完整。
        finishWith(hops, exitStatus != QProcess::NormalExit);
        return;
    }

    failWith(failureReason(m_toolName, exitCode, output));
}

void RouteProbe::onProcessError(QProcess::ProcessError error)
{
    if (!m_busy)
        return;

    if (error == QProcess::FailedToStart) {
        const QString name = m_toolName.isEmpty() ? QStringLiteral("探测工具") : m_toolName;
        failWith(QStringLiteral("无法启动跳点探测工具（%1）").arg(name));
        return;
    }
    // 其它错误（Crashed / ReadError …）之后 QProcess 仍会发 finished，
    // 交给 onProcessFinished 统一收尾，避免同一次探测发两条结果。
}

void RouteProbe::onTimeout()
{
    if (!m_busy)
        return;

    // 先收走已到手的输出，再 kill；这样超时也能交付"部分线路"而不是全丢。
    if (m_process != nullptr)
        m_buffer += m_process->readAllStandardOutput();

    const QVector<Hop> hops = parseCurrentOutput();
    if (!hops.isEmpty())
        finishWith(hops, true);
    else
        failWith(QStringLiteral("线路测试超时（无跳点返回）"));
}

QVector<RouteProbe::Hop> RouteProbe::parseCurrentOutput() const
{
    const QString output = QString::fromLocal8Bit(m_buffer);
    if (m_toolName == QStringLiteral("tracepath"))
        return parseTracepath(output);
    if (m_toolName == QStringLiteral("traceroute"))
        return parseTraceroute(output);
    return {};
}

void RouteProbe::finishWith(const QVector<Hop> &hops, bool truncated)
{
    if (m_timeout != nullptr)
        m_timeout->stop();
    m_busy = false;
    teardownProcess();
    emit finished(hops, truncated);
}

void RouteProbe::failWith(const QString &reason)
{
    if (m_timeout != nullptr)
        m_timeout->stop();
    m_busy = false;
    teardownProcess();
    emit failed(reason);
}

void RouteProbe::teardownProcess()
{
    if (m_process == nullptr)
        return;

    QProcess *process = m_process;
    m_process = nullptr;
    // 先断开：kill() / waitForFinished() 期间可能再发 finished / errorOccurred，
    // 那会让已经收尾的这次探测被二次处理。
    process->disconnect(this);
    if (process->state() != QProcess::NotRunning) {
        process->kill();
        // 等它真正退出再销毁，避免 "Destroyed while process is still running"。
        // kill 是 SIGKILL，正常在毫秒级返回。
        process->waitForFinished(500);
    }
    process->deleteLater();
}

QString RouteProbe::failureReason(const QString &tool, int exitCode, const QString &output)
{
    const QString lower = output.toLower();
    const QString name = tool.isEmpty() ? QStringLiteral("探测工具") : tool;

    if (lower.contains(QStringLiteral("operation not permitted"))
        || lower.contains(QStringLiteral("permission denied"))
        || lower.contains(QStringLiteral("not permitted"))) {
        return QStringLiteral("跳点检测无权限（%1）").arg(name);
    }

    if (lower.contains(QStringLiteral("name or service not known"))
        || lower.contains(QStringLiteral("unknown host"))
        || lower.contains(QStringLiteral("cannot handle"))
        || lower.contains(QStringLiteral("bad address"))
        || lower.contains(QStringLiteral("network is unreachable"))) {
        return QStringLiteral("无法解析或不可达目标地址");
    }

    if (lower.contains(QStringLiteral("command not found"))
        || lower.contains(QStringLiteral("no such file or directory"))) {
        return QStringLiteral("跳点检测工具不可用（%1）").arg(name);
    }

    return QStringLiteral("跳点检测失败（%1 退出码 %2）").arg(name).arg(exitCode);
}

QVector<RouteProbe::Hop> RouteProbe::parseTraceroute(const QString &output)
{
    QVector<Hop> hops;

    // 跳点行形如 ` 1  192.168.1.1  1.234 ms  1.100 ms`；
    // 行首的 TTL 是我们唯一可信的序号来源。
    static const QRegularExpression lineRe(QStringLiteral(R"(^\s*(\d+)\s+(.*)$)"));

    const QStringList lines = output.split(QLatin1Char('\n'));
    for (QString line : lines) {
        if (line.endsWith(QLatin1Char('\r')))
            line.chop(1);

        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty())
            continue;

        // 表头 / warning / 工具自身的提示：它们不是跳点，跳过。
        const QString lower = trimmed.toLower();
        if (lower.startsWith(QStringLiteral("traceroute"))
            || lower.startsWith(QStringLiteral("tracepath"))
            || lower.contains(QStringLiteral("warning"))) {
            continue;
        }

        const QRegularExpressionMatch m = lineRe.match(line);
        if (!m.hasMatch())
            continue;

        bool ok = false;
        const int ttl = m.captured(1).toInt(&ok);
        if (!ok)
            continue;

        const QString rest = m.captured(2).trimmed();
        if (rest.isEmpty())
            continue;

        Hop hop;
        hop.ttl = ttl;

        if (rest.startsWith(QLatin1Char('*'))) {
            // `* * *`：没有应答。保持默认（address 空 / rtt -1 / hasReply false）。
            hops.append(hop);
            continue;
        }

        hop.address = firstAddressToken(rest);
        if (hop.address.isEmpty())
            continue;   // 既没有 `*` 也没有地址的行不是跳点

        hop.rttMs = firstRttMs(rest);
        hop.hasReply = true;
        hops.append(hop);
    }

    return hops;
}

QVector<RouteProbe::Hop> RouteProbe::parseTracepath(const QString &output)
{
    QVector<Hop> hops;
    QHash<int, int> indexByTtl;

    // 跳点行形如 ` 2:  10.0.0.1   1.234ms`；
    // `1?: [LOCALHOST] pmtu 1500` 是 tracepath 的本地占位行（带 ?），
    // 不是真实的一跳，必须跳过。
    static const QRegularExpression lineRe(QStringLiteral(R"(^\s*(\d+)(\?)?:\s*(.*)$)"));

    const QStringList lines = output.split(QLatin1Char('\n'));
    for (QString line : lines) {
        if (line.endsWith(QLatin1Char('\r')))
            line.chop(1);

        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty())
            continue;

        const QString lower = trimmed.toLower();
        if (lower.startsWith(QStringLiteral("tracepath"))
            || lower.contains(QStringLiteral("warning"))) {
            continue;
        }

        const QRegularExpressionMatch m = lineRe.match(line);
        if (!m.hasMatch())
            continue;

        // `1?:` 的本地占位行没有真实对端，跳过。
        if (!m.captured(2).isEmpty())
            continue;

        bool ok = false;
        const int ttl = m.captured(1).toInt(&ok);
        if (!ok)
            continue;

        const QString rest = m.captured(3).trimmed();
        if (rest.isEmpty())
            continue;

        const QString lowerRest = rest.toLower();
        if (rest.startsWith(QLatin1Char('[')))   // 例如 [LOCALHOST]
            continue;

        Hop hop;
        hop.ttl = ttl;

        if (lowerRest.startsWith(QStringLiteral("no reply"))
            || rest.startsWith(QLatin1Char('*'))) {
            // 无应答：保持默认值。
        } else {
            hop.address = firstAddressToken(rest);
            if (hop.address.isEmpty())
                continue;   // 例如 "pmtu 1500" 这类提示行

            hop.rttMs = firstRttMs(rest);
            hop.hasReply = true;
        }

        // tracepath 默认会为同一 TTL 打印多次探测结果（同 TTL 多行）。
        // 按"跳点"语义每个 TTL 只保留一条：首次出现的位置即真实顺序；
        // 若首条无应答而后续探测有应答，用有应答的那条升级。
        const auto it = indexByTtl.constFind(ttl);
        if (it == indexByTtl.constEnd()) {
            indexByTtl.insert(ttl, hops.size());
            hops.append(hop);
        } else if (!hops.at(it.value()).hasReply && hop.hasReply) {
            hops[it.value()] = hop;
        }
    }

    return hops;
}
