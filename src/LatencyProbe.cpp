#include "LatencyProbe.h"

#include <QHostAddress>
#include <QHostInfo>
#include <QTcpSocket>
#include <QTimer>

LatencyProbe::LatencyProbe(QObject *parent)
    : QObject(parent)
{
    // 超时定时器懒创建（probe() 里），每次尝试重启。
}

LatencyProbe::~LatencyProbe()
{
    // 一定要收尾：否则一个还在 connecting 的 socket 会在析构过程中发信号
    // 到一个正在销毁的对象。
    teardownSocket();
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
    // 幂等：上一次没收敛就重来。连点两下不该产生两个并发测量
    // （那会让结果互相覆盖，最终显示哪个取决于竞速，不可复现）。
    cancel();

    if (host.trimmed().isEmpty() || port < 1 || port > 65535) {
        // 参数不成立时直接失败，而不是发一个注定超时的探测让用户白等。
        emit failed(QStringLiteral("节点地址或端口无效"));
        return;
    }

    m_host = host.trimmed();
    m_port = port;
    m_busy = true;
    m_lastFamily = Family::Unknown;
    m_candidates.clear();
    m_attemptIndex = 0;
    m_timedOut = false;

    // 解析走**异步** lookupHost。两个理由，都实测过：
    //   ① 同步 QHostInfo::fromName 首次调用会偶发返回 HostNotFoundError
    //      （同一域名紧接着再调就成功）—— 那是它内部线程池初始化的竞态。
    //      用同步版会让"第一次点测延迟"莫名失败，第二次就好了，最难查的那种；
    //   ② 在 UI 线程里同步解析，遇到慢 resolver 会整个界面卡住 ——
    //      QA 的验收判据里明确要验"探针跑的同时界面还能操作"。
    //
    // 计时从**发起解析**开始：这正是用户点完之后开始等的那一刻。
    m_clock.start();

    // 测试缝：有注入候选就跳过 DNS，直接按它们逐个试。
    if (!m_testCandidates.isEmpty()) {
        m_candidates = m_testCandidates;
        startBudgetTimer();
        startAttempt();
        return;
    }

    m_budgetClock.start();
    ++m_lookupCounter;
    m_lookupId = m_lookupCounter;
    const int thisId = m_lookupId;
    QHostInfo::lookupHost(m_host, this, [this, thisId](const QHostInfo &info) {
        // 令牌校验：解析回来时若已经不是当前这次测量（用户又点了一次、
        // 或换了节点），直接丢弃 —— 否则旧结果会覆盖新结果。
        if (!m_busy || thisId != m_lookupId)
            return;
        onResolved(info);
    });
}

QList<QHostAddress> LatencyProbe::preferIpv6(const QList<QHostAddress> &in)
{
    // IPv6 优先排序（用户要求"有 ipv6 就用 ipv6"）。
    // 语义是 prefer 而非 only：只有 A 记录时照样用 v4，否则大量只有 A 的
    // 机场节点会直接测不出结果。
    QList<QHostAddress> v6;
    QList<QHostAddress> v4;
    for (const QHostAddress &a : in) {
        if (a.protocol() == QAbstractSocket::IPv6Protocol)
            v6.append(a);
        else if (a.protocol() == QAbstractSocket::IPv4Protocol)
            v4.append(a);
        // 其它协议（理论上不存在于 QHostInfo 结果里）直接忽略，
        // 而不是塞进 v4 列表 —— 否则会在 connectToHost 时炸掉。
    }
    return v6 + v4;
}

void LatencyProbe::onResolved(const QHostInfo &info)
{
    if (!m_busy)
        return;

    if (info.error() != QHostInfo::NoError || info.addresses().isEmpty()) {
        failWith(QStringLiteral("无法解析域名：%1").arg(m_host));
        return;
    }

    m_candidates = preferIpv6(info.addresses());

    if (m_candidates.isEmpty()) {
        failWith(QStringLiteral("域名没有可用地址"));
        return;
    }

    startAttempt();
}

void LatencyProbe::startBudgetTimer()
{
    // 全局预算：到点无论还剩多少候选都强制收敛，避免"正在测…"挂几十秒。
    if (m_budgetTimer == nullptr) {
        m_budgetTimer = new QTimer(this);
        m_budgetTimer->setSingleShot(true);
        connect(m_budgetTimer, &QTimer::timeout, this, [this] {
            if (!m_busy)
                return;
            if (m_candidates.isEmpty()) {
                failWith(QStringLiteral("超时（域名解析超过 %1 秒）")
                             .arg(kTotalBudgetMs / 1000.0, 0, 'g', 2));
                return;
            }
            const int tried = qMin(m_attemptIndex + 1, int(m_candidates.size()));
            failWith(QStringLiteral("超时（已试 %1/%2 个地址）")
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
            // 超时是一条明确的失败路径。此时若还有其他候选地址（典型是
            // "有 AAAA 但本机没有 v6 出口"），继续试下一个，而不是直接判死。
            //
            // ⚠️ 必须显式标记 m_timedOut：定时器触发时 socket 的 error()
            //    往往还是 NoError（连接还在 SYN 重传中，网络栈没放弃），
            //    于是分类会落到 default 分支报"连接失败"——把"等满超时
            //    没人应答"说成"连接失败"，诊断信息就丢了。
            m_timedOut = true;
            onSocketError();
        });
    }
    // v6 用更短的试探窗口：用户要的是"优先试 v6"，不是"必须等满"。
    // 详见 kIpv6ProbeTimeoutMs 的注释（实测双栈域名白等 3 秒才退回 v4）。
    const bool isV6 = target.protocol() == QAbstractSocket::IPv6Protocol;
    m_timeout->start(isV6 ? kIpv6ProbeTimeoutMs : kTimeoutMs);

    // 直接连已解析的地址：地址族是我们自己挑的，不让 QTcpSocket 再解析一遍
    // （否则它可能选回 v4，用户要求的优先级就失效了）。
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

    // 我们的定时器先到（m_timedOut）时以超时为准；否则看 socket 自己的错误码。
    const QAbstractSocket::SocketError code =
        m_timedOut ? QAbstractSocket::SocketTimeoutError
                   : (m_socket != nullptr ? m_socket->error()
                                          : QAbstractSocket::SocketTimeoutError);
    m_timedOut = false;

    teardownSocket();

    // ---- 还有别的候选地址就继续试 ----
    //
    // 最典型的场景：域名有 AAAA，但本机没有 IPv6 出口 —— 连 v6 必然失败，
    // 若就此判死，用户会看到"节点超时"，而实际上 v4 是通的。
    if (m_attemptIndex + 1 < m_candidates.size()) {
        ++m_attemptIndex;
        startAttempt();
        return;
    }

    // 所有候选都试过了，才报失败。**分类而不是一律"超时"** ——
    // 拒绝连接（毫秒级返回，端口没人听）和超时（等满 3 秒，不可达）
    // 对用户的含义完全不同，合并成一个就把诊断信息扔了。
    QString reason;
    switch (code) {
    case QAbstractSocket::HostNotFoundError:
        reason = QStringLiteral("无法解析域名");
        break;
    case QAbstractSocket::ConnectionRefusedError:
        reason = QStringLiteral("端口拒绝连接");
        break;
    case QAbstractSocket::NetworkError:
        reason = QStringLiteral("网络不可达");
        break;
    case QAbstractSocket::SocketTimeoutError:
        reason = QStringLiteral("超时（%1 秒内无应答）")
                     .arg(kTimeoutMs / 1000.0, 0, 'g', 2);
        break;
    default:
        reason = QStringLiteral("连接失败");
        break;
    }

    // 双栈域名全部失败时，补一句"已试过哪些地址族"，否则用户无从判断
    // 是不是自己的 v6 出口在捣鬼。
    if (m_candidates.size() > 1) {
        reason += QStringLiteral("（已试遍 IPv6 / IPv4）");
    }
    failWith(reason);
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

void LatencyProbe::failWith(const QString &reason)
{
    if (!m_busy)
        return;
    if (m_budgetTimer != nullptr)
        m_budgetTimer->stop();
    teardownSocket();
    m_busy = false;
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
}

void LatencyProbe::teardownSocket()
{
    // ⚠️ 这里**只停本次尝试的定时器**，不能停全局预算定时器。
    //
    // 踩过的坑：teardownSocket() 在每次尝试之间都会被调用（换下一个候选
    // 地址时），如果它把 m_budgetTimer 也停掉，那预算就永远不会触发 ——
    // 实测 8 个候选仍然耗时 24.5 秒，和加预算之前一模一样。
    // 预算的生命周期是"整次 probe()"，所以在 finishWith/failWith/cancel
    // 那三个真正的收敛点停它。
    if (m_timeout != nullptr)
        m_timeout->stop();
    if (m_socket != nullptr) {
        // 先断信号再删：abort()/deleteLater() 期间可能再发一次 errorOccurred，
        // 那会让已经收敛的这次测量被二次处理（表现为一次点击弹两条结果）。
        m_socket->disconnect(this);
        m_socket->abort();
        m_socket->deleteLater();
        m_socket = nullptr;
    }
}
