#pragma once
//
// LatencyProbe.h —— 对节点做一次"连接耗时"测量（用户说的"测延迟"）
//
// ============================================================================
// 这个数字是什么、不是什么（先看这段，避免误导用户）
// ============================================================================
//   量的是：**从调用到 TCP 连接建立完成**的墙钟时间，包含
//     · DNS 解析（域名 → 地址）
//     · 地址族选择（见下面的 IPv6 优先）
//     · TCP 三次握手（SYN → SYN-ACK）
//
//   **不是**：
//     · 不是内核连通性 —— 握手成功只证明"那个 host:port 有人应答"，
//       不证明这条节点能上网（可能配置错、被限速、机场已欠费）；
//     · 不是应用层往返 —— 没发任何应用层数据，所以不含 TLS 握手。
//
//   为什么含 DNS 解析（一次口径决策，别改回去）：
//     用户点完在等的那段时间里，解析本来就是其中一段；内核起节点时也要走
//     同样的解析流程。报一个"不含解析"的漂亮数字，等于把用户真正会遇到的
//     等待藏起来。代价必须承认：本机 resolver 慢会冤枉节点，同一个节点换个
//     DNS 就显示不同数字 —— 所以界面文案写的是"含解析"，不是"延迟"。
//
// ============================================================================
// IPv6 优先（用户 2026-11-28 明确要求："如果有 ipv6 就用 ipv6"）
// ============================================================================
//   语义是 **prefer IPv6, fall back to IPv4**，不是 "IPv6 only"：
//     · 域名同时有 AAAA 与 A  → 用 AAAA；
//     · 只有 A                → 用 A（大量机场节点域名如此，强制 v6 会直接失败）；
//     · AAAA 存在但连不上     → 退回 A 再试一次（本机没有 v6 出口时
//                                这是常态，不退回就等于节点测不出延迟）。
//
//   ⚠️ 解析用**异步** QHostInfo::lookupHost，不用同步 fromName：
//     实测同步版首次调用会偶发返回 HostNotFound（同一域名紧接着再调就成功），
//     那是 QHostInfo 内部线程池初始化的竞态。在 UI 线程里同步解析既会卡界面，
//     又带着这个不稳定 —— 两样都不能接受。
//
//   为什么要自己解析而不能直接 connectToHost(hostname)：
//     交给 QTcpSocket 解析时，它按系统 getaddrinfo 的顺序挑地址 —— 通常是
//     按 RFC 6724 排序的，但**不保证** IPv6 优先，也**不会**在 v6 失败后
//     自动退回我们想要的地址。用户明确要求了优先级，就得自己控制。
//
//   ⚠️ 由此带来一条必须如实说明的口径：测出来的数字是**实际会连的那个
//   地址族**的耗时。若节点域名双栈而本机走 v6，这个数字不代表 v4 的表现。
//   所以结果里带回 addressFamily()，界面据此标注（如 "28 ms (v6)"）。
//

#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QString>

class QHostInfo;

class QTcpSocket;
class QTimer;
class QHostAddress;

class LatencyProbe : public QObject
{
    Q_OBJECT

public:
    explicit LatencyProbe(QObject *parent = nullptr);
    ~LatencyProbe() override;

    // 单次尝试的超时。3 秒的取舍：
    //   · 用户点完在等，超过 3 秒他就开始怀疑"是不是没反应"；
    //   · 跨境节点握手 1~2 秒是常态，设 1 秒会误杀大量正常节点。
    static constexpr int kTimeoutMs = 3000;

    // ⚠️ v6 的试探窗口要比 v4 短。
    //
    // 用户要求是"有 ipv6 就用 ipv6"，语义是**优先试**，不是"必须等满"。
    // 实测（QA 2026-11-28）：双栈域名 www.qq.com:443 成功但耗时 3195ms ——
    // 因为先试 AAAA、等满 3 秒超时才退回 v4。机场节点里"域名有 AAAA 但
    // 那个地址不通"并不少见，每次都白等 3 秒，用户体感是"测延迟特别慢"。
    //
    // 1.5 秒足够给真正的 v6 节点完成握手（国内 v6 RTT 通常 10~60ms，
    // 跨境 v6 也很少超过 1 秒），又不会让"v6 不通"的常见情况白等太久。
    static constexpr int kIpv6ProbeTimeoutMs = 1500;

    // **全局截止**：从发起解析算起的总时长上限。
    //
    // 这条是补一个真 bug（QA 实测 23803ms）。原来的实现按候选地址逐个试、
    // 每个各给 kTimeoutMs，而候选数量是解析出来的**全部地址** —— 一个域名
    // 有 8 条 A 记录就是 8 × 3 = 24 秒。注释写的是"总上限约 6 秒"（按
    // "最多一个 v6 + 一个 v4"推的），代码是 N 次，两者对不上。
    //
    // UI 是异步的不卡，但"正在测…"挂 24 秒，用户会以为死了。
    // 加全局截止后，无论多少候选，到点就报"超时（已试 N/M 个地址）"。
    static constexpr int kTotalBudgetMs = 6000;

    // 开始测量。会先取消上一次未完成的（幂等，用户连点两下不会产生并发）。
    void probe(const QString &host, int port);

    void cancel();
    bool isBusy() const { return m_busy; }

    // ---- 测试缝（仅测试用，产品路径不调用）----
    //
    // 为什么要开这个口子（@后端 2026-11-28 提的具体请求）：
    //   "预算在换候选后仍会触发"这个坑，**没有它就没法测**。
    //   原因是候选来自真实 DNS，而拒绝连接是毫秒级返回 —— 走不到预算路径。
    //   要触发预算，必须有**多个都会挂住**的候选，而这只能靠注入。
    //
    // 只注入候选、不替换 socket：替换 socket 要引入工厂接口、改动面大；
    // 而"多候选"这一件事就足够复现那个坑。注入 TEST-NET 地址
    // （192.0.2.1/2/3，RFC 5737 保证不可路由）即可让每个候选都挂住。
    //
    // 语义：设置后 probe() **跳过 DNS**，直接用这份候选。
    void setCandidatesForTest(const QList<QHostAddress> &candidates);
    void clearCandidatesForTest();

    // ---- 可单测的纯函数（不碰网络）----
    //
    // 把"IPv6 优先排序"抽成静态纯函数，是为了让这条**用户明确要求的
    // 语义**能被单测钉住 —— 否则只能靠起真 socket 验证，而那样每个用例
    // 都会依赖本机网络环境（今天已经因为"环境不同"返工过三次）。
    //
    // 语义是 prefer 而非 only：v6 在前、v4 在后，**绝不丢弃** v4 ——
    // 大量机场节点域名只有 A 记录，丢弃 v4 等于让它们永远测不出来。
    static QList<QHostAddress> preferIpv6(const QList<QHostAddress> &in);

    // 上一次成功测量用的是哪个地址族（供界面标注）。未测过时无效。
    enum class Family { Unknown, IPv4, IPv6 };
    Family lastFamily() const { return m_lastFamily; }
    static QString familyLabel(Family f);   // "v6" / "v4" / ""

signals:
    // 成功：rttMs = 毫秒（含解析），family = 实际连上的地址族。
    void finished(int rttMs, LatencyProbe::Family family);

    // 失败：reason 是**面向用户的中文**，可直接显示。
    // ⚠️ 失败**不发 finished(0)** —— 0 会被读成"零延迟"。这是本项目反复
    //    强调的"查不到 ≠ 0"，在速度格上已经栽过一次，这里不重犯。
    void failed(const QString &reason);

private:
    void onResolved(const QHostInfo &info);
    void startBudgetTimer();
    void startAttempt();
    void onConnected();
    void onSocketError();
    void finishWith(int rttMs);
    void failWith(const QString &reason);
    void teardownSocket();

    QTcpSocket *m_socket = nullptr;
    QTimer *m_timeout = nullptr;
    QElapsedTimer m_clock;
    // 全局预算计时（从 probe() 发起算起），到点强制收敛。
    QElapsedTimer m_budgetClock;
    QTimer *m_budgetTimer = nullptr;
    bool m_busy = false;

    // 本次测量解析出的候选地址（已按"IPv6 优先"排好序）。
    QList<QHostAddress> m_candidates;
    int m_attemptIndex = 0;
    QString m_host;
    int m_port = 0;
    Family m_lastFamily = Family::Unknown;
    // 测试用候选（非空时 probe() 跳过 DNS）。见 setCandidatesForTest()。
    QList<QHostAddress> m_testCandidates;

    // 异步解析的令牌：解析回来时若已经不是当前这次测量，直接丢弃结果。
    // 用单调递增计数而不是布尔量 —— 连点三次也能区分"哪个回调是最后一次的"。
    int m_lookupId = -1;
    static inline int m_lookupCounter = 0;
    // 是我们的定时器先到（而不是 socket 报错）时为 true —— 用于把
    // "等满超时"和"端口拒绝"区分开，见 onSocketError()。
    bool m_timedOut = false;
};
