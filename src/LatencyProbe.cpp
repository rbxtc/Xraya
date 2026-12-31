#include "LatencyProbe.h"

#include <QHostAddress>
#include <QHostInfo>
#include <QTcpSocket>
#include <QTimer>

LatencyProbe::LatencyProbe(QObject *parent)
    : QObject(parent)
{
}

LatencyProbe::~LatencyProbe()
{
    cancel();
}

QString LatencyProbe::familyLabel(Family f)
{
    switch (f) {
    case Family::IPv6: return QStringLiteral("v6");
    case Family::IPv4: return QStringLiteral("v4");
    case Family::Unknown: break;
    }
    return QString();
}

void LatencyProbe::probe(const QString &host, int port)
{
    cancel();
    m_failure = ProbeFailure::None;
    m_lastFamily = Family::Unknown;

    if (host.trimmed().isEmpty() || port < 1 || port > 65535) {
        m_failure = ProbeFailure::Configuration;
        emit failed(QStringLiteral("节点地址或端口无效"));
        return;
    }

    m_host = host.trimmed();
    m_port = port;
    m_busy = true;
    m_candidates.clear();
    m_attemptIndex = 0;
    m_timedOut = false;

    m_clock.start();
    startBudgetTimer();

    if (!m_testCandidates.isEmpty()) {
        m_candidates = m_testCandidates;
        startAttempt();
        return;
    }

    m_lookupId = QHostInfo::lookupHost(m_host, this, [this](const QHostInfo &info) {
        if (!m_busy || info.lookupId() != m_lookupId)
            return;
        m_lookupId = -1;
        onResolved(info);
    });
}

void LatencyProbe::cancelLookup()
{
    if (m_lookupId >= 0) {
        const int lookup = m_lookupId;
        m_lookupId = -1;
        QHostInfo::abortHostLookup(lookup);
    }
}

QList<QHostAddress> LatencyProbe::preferIpv6(const QList<QHostAddress> &in)
{
    QList<QHostAddress> v6;
    QList<QHostAddress> v4;
    for (const QHostAddress &a : in) {
        if (a.protocol() == QAbstractSocket::IPv6Protocol)
            v6.append(a);
        else if (a.protocol() == QAbstractSocket::IPv4Protocol)
            v4.append(a);
    }
    return v6 + v4;
}

void LatencyProbe::onResolved(const QHostInfo &info)
{
    if (!m_busy)
        return;

    if (info.error() != QHostInfo::NoError || info.addresses().isEmpty()) {
        failWith(ProbeFailure::Resolution, QStringLiteral("无法解析域名：%1").arg(m_host));
        return;
    }

    m_candidates = preferIpv6(info.addresses());

    if (m_candidates.isEmpty()) {
        failWith(ProbeFailure::Resolution, QStringLiteral("域名没有可用地址"));
        return;
    }

    startAttempt();
}

void LatencyProbe::startBudgetTimer()
{
    if (m_budgetTimer == nullptr) {
        m_budgetTimer = new QTimer(this);
        m_budgetTimer->setSingleShot(true);
        connect(m_budgetTimer, &QTimer::timeout, this, [this] {
            if (!m_busy)
                return;
            if (m_candidates.isEmpty()) {
                failWith(ProbeFailure::Resolution, QStringLiteral("超时（域名解析超过 %1 秒）")
                             .arg(kTotalBudgetMs / 1000.0, 0, 'g', 2));
                return;
            }
            const int tried = qMin(m_attemptIndex + 1, int(m_candidates.size()));
            failWith(ProbeFailure::Timeout, QStringLiteral("超时（已试 %1/%2 个地址）")
                         .arg(tried)
                         .arg(m_candidates.size()));
        });
    }
    m_budgetTimer->start(kTotalBudgetMs);
}

void LatencyProbe::setCandidatesForTest(const QList<QHostAddress> &candidates)
{
    m_testCandidates = candidates;
}

void LatencyProbe::clearCandidatesForTest()
{
    m_testCandidates.clear();
}

void LatencyProbe::startAttempt()
{
    if (!m_busy || m_attemptIndex >= m_candidates.size())
        return;

    teardownSocket();

    const QHostAddress target = m_candidates.at(m_attemptIndex);
    m_socket = new QTcpSocket(this);
    connect(m_socket, &QTcpSocket::connected, this, &LatencyProbe::onConnected);
    connect(m_socket, &QTcpSocket::errorOccurred, this, &LatencyProbe::onSocketError);

    if (m_timeout == nullptr) {
        m_timeout = new QTimer(this);
        m_timeout->setSingleShot(true);
        connect(m_timeout, &QTimer::timeout, this, [this] {
            m_timedOut = true;
            onSocketError();
        });
    }
    const bool isV6 = target.protocol() == QAbstractSocket::IPv6Protocol;
    m_timeout->start(isV6 ? kIpv6ProbeTimeoutMs : kTimeoutMs);

    m_socket->connectToHost(target, static_cast<quint16>(m_port));
}

void LatencyProbe::onConnected()
{
    if (!m_busy)
        return;

    const int rtt = static_cast<int>(m_clock.elapsed());
    m_lastFamily = (m_candidates.at(m_attemptIndex).protocol() == QAbstractSocket::IPv6Protocol)
                       ? Family::IPv6
                       : Family::IPv4;
    finishWith(rtt);
}

void LatencyProbe::onSocketError()
{
    if (!m_busy)
        return;

    if (m_timeout != nullptr)
        m_timeout->stop();

    const QAbstractSocket::SocketError code =
        m_timedOut ? QAbstractSocket::SocketTimeoutError
                   : (m_socket != nullptr ? m_socket->error()
                                          : QAbstractSocket::SocketTimeoutError);
    m_timedOut = false;

    teardownSocket();

    if (m_attemptIndex + 1 < m_candidates.size()) {
        ++m_attemptIndex;
        startAttempt();
        return;
    }

    QString reason;
    ProbeFailure failure = ProbeFailure::Network;
    switch (code) {
    case QAbstractSocket::HostNotFoundError:
        failure = ProbeFailure::Resolution;
        reason = QStringLiteral("无法解析域名");
        break;
    case QAbstractSocket::ConnectionRefusedError:
        failure = ProbeFailure::Refused;
        reason = QStringLiteral("端口拒绝连接");
        break;
    case QAbstractSocket::NetworkError:
        reason = QStringLiteral("网络不可达");
        break;
    case QAbstractSocket::SocketTimeoutError:
        failure = ProbeFailure::Timeout;
        reason = QStringLiteral("超时（%1 秒内无应答）")
                     .arg(kTimeoutMs / 1000.0, 0, 'g', 2);
        break;
    default:
        reason = QStringLiteral("连接失败");
        break;
    }

    if (m_candidates.size() > 1) {
        reason += QStringLiteral("（已试遍 IPv6 / IPv4）");
    }
    failWith(failure, reason);
}

void LatencyProbe::finishWith(int rttMs)
{
    if (!m_busy)
        return;
    const Family fam = m_lastFamily;
    if (m_budgetTimer != nullptr)
        m_budgetTimer->stop();
    teardownSocket();
    m_busy = false;
    emit finished(rttMs, fam);
}

void LatencyProbe::failWith(ProbeFailure failure, const QString &reason)
{
    if (!m_busy)
        return;
    if (m_budgetTimer != nullptr)
        m_budgetTimer->stop();
    teardownSocket();
    m_busy = false;
    cancelLookup();
    m_failure = failure;
    emit failed(reason);
}

void LatencyProbe::cancel()
{
    if (!m_busy)
        return;
    if (m_budgetTimer != nullptr)
        m_budgetTimer->stop();
    teardownSocket();
    m_busy = false;
    cancelLookup();
}

void LatencyProbe::teardownSocket()
{
    if (m_timeout != nullptr)
        m_timeout->stop();
    if (m_socket != nullptr) {
        m_socket->disconnect(this);
        m_socket->abort();
        m_socket->deleteLater();
        m_socket = nullptr;
    }
}
