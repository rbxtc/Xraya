#include "RouteProbe.h"

#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>

namespace {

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

QString RouteProbe::defaultRouteInterface()
{
    const auto scan = [](bool requireGateway) {
        QFile route(QStringLiteral("/proc/net/route"));
        if (!route.open(QIODevice::ReadOnly | QIODevice::Text))
            return QString();

        QString best;
        int bestMetric = 0x7fffffff;
        while (!route.atEnd()) {
            const QList<QByteArray> fields = route.readLine().trimmed().split('\t');
            if (fields.size() < 8)
                continue;
            if (fields.at(1) != QByteArrayLiteral("00000000"))
                continue;
            if (requireGateway && fields.at(2) == QByteArrayLiteral("00000000"))
                continue;
            bool okFlags = false;
            const uint flags = fields.at(3).toUInt(&okFlags, 16);
            if (!okFlags || (flags & 0x1u) == 0)
                continue;
            bool okMetric = false;
            const int metric = fields.at(6).toInt(&okMetric);
            if (!okMetric)
                continue;
            const QString iface = QString::fromLocal8Bit(fields.at(0));
            if (iface.isEmpty() || iface == QLatin1String("lo"))
                continue;
            // Never pick the capture TUN/TAP device itself as the bypass
            // interface; TUN devices expose tun_flags in sysfs.
            if (iface.startsWith(QLatin1String("xraya-tun"))
                || QFileInfo::exists(QStringLiteral("/sys/class/net/%1/tun_flags").arg(iface))) {
                continue;
            }
            if (metric < bestMetric) {
                bestMetric = metric;
                best = iface;
            }
        }
        return best;
    };

    // A physical default route normally has a non-zero gateway; TUN routes
    // are device routes with gateway 0.0.0.0. Fall back to a gateway-less
    // route only when no gateway route exists (e.g. point-to-point links).
    QString iface = scan(true);
    if (iface.isEmpty()) {
        iface = scan(false);
    }
    return iface;
}

void RouteProbe::start(const QString &host, const QString &interfaceName)
{
    cancel();

    m_toolName.clear();
    m_toolPath.clear();

    const QString target = host.trimmed();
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
        const QString iface = interfaceName.trimmed();
        if (!iface.isEmpty())
            args << QStringLiteral("-i") << iface;
        args << QStringLiteral("-n") << QStringLiteral("-q") << QStringLiteral("1")
             << QStringLiteral("-w") << QStringLiteral("2")
             << QStringLiteral("-m") << QStringLiteral("30") << target;
    } else {
        args << QStringLiteral("-n") << target;
    }

    m_process = new QProcess(this);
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
    if (!m_busy)
        return;

    if (m_process != nullptr)
        m_buffer += m_process->readAllStandardOutput();

    const QVector<Hop> hops = parseCurrentOutput();
    const QString output = QString::fromLocal8Bit(m_buffer);

    if (exitStatus == QProcess::NormalExit && exitCode == 0) {
        finishWith(hops, false);
        return;
    }

    if (!hops.isEmpty()) {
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
}

void RouteProbe::onTimeout()
{
    if (!m_busy)
        return;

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
    process->disconnect(this);
    if (process->state() != QProcess::NotRunning) {
        process->kill();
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

    static const QRegularExpression lineRe(QStringLiteral(R"(^\s*(\d+)\s+(.*)$)"));

    const QStringList lines = output.split(QLatin1Char('\n'));
    for (QString line : lines) {
        if (line.endsWith(QLatin1Char('\r')))
            line.chop(1);

        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty())
            continue;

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
            hops.append(hop);
            continue;
        }

        hop.address = firstAddressToken(rest);
        if (hop.address.isEmpty())
            continue;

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
        if (rest.startsWith(QLatin1Char('[')))
            continue;

        Hop hop;
        hop.ttl = ttl;

        if (lowerRest.startsWith(QStringLiteral("no reply"))
            || rest.startsWith(QLatin1Char('*'))) {
        } else {
            hop.address = firstAddressToken(rest);
            if (hop.address.isEmpty())
                continue;

            hop.rttMs = firstRttMs(rest);
            hop.hasReply = true;
        }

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
