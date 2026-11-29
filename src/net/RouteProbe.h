#pragma once
//
// RouteProbe.h —— 线路跳点探测（调用系统 traceroute / tracepath 并解析输出）
//
// ============================================================================
// 这个模块做什么、不做什么
// ============================================================================
//   做：找到一个系统自带的跳点探测工具，把用户填的 host 交给它，然后
//       把工具**实际打印出来的**每一跳解析成 Hop 列表。
//
//   不做（这是硬边界，别为了"功能看起来更完整"越过去）：
//     · 不自建 raw socket、不自己发 ICMP/UDP 探测包 —— 那需要 root，
//       且等于在本项目里重写一个 traceroute，行为不可预期；
//     · 不伪造跳点、不猜测归属地：工具没打印的 TTL 绝不补造，
//       `* * *` 就是没有应答；
//     · 不解析域名（traceroute 用 -n，tracepath 用 -n），避免把 DNS
//       耗时和不确定性混进线路结果。
//
//   为什么站外工具而不是原生实现：
//     需求是"看线路经过哪些跳"，而不是"实现一个 traceroute"。
//     系统工具的参数、权限、ICMP 类型差异都由平台维护，我们只做解析层。
//
// ============================================================================
// 输出口径
// ============================================================================
//   · Hop.ttl 来自工具输出行首的 TTL，保持输出中的真实顺序；
//   · 没有应答的行 hasReply=false、address 为空、rttMs=-1；
//   · 一行出现多个 RTT 时取**第一个**（与 `-q 1` 的单次探测口径一致）；
//   · 工具输出可能夹带 warning / 表头，解析时统一跳过。
//

#include <QByteArray>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QVector>

class QTimer;

class RouteProbe : public QObject
{
    Q_OBJECT

public:
    // 一跳。字段默认值刻意选成"没有应答"的形态：
    // 若解析漏了某一行，它至少不会冒充一个 0ms 的有效跳点。
    struct Hop
    {
        int ttl = 0;            // 来自工具输出的 TTL
        QString address;        // IPv4 / IPv6 / 工具打印的主机名（无应答时为空）
        int rttMs = -1;         // 毫秒；一行有多个 RTT 时取第一个，无应答为 -1
        bool hasReply = false;  // 该跳是否有应答
    };

    explicit RouteProbe(QObject *parent = nullptr);
    ~RouteProbe() override;

    // 总超时约 50 秒：30 跳 × 每跳最多 2 秒（-w 2）已经接近 60 秒，
    // 但真实线路通常几跳之后就开始密集返回；50 秒足以覆盖跨境线路，
    // 又不会让用户觉得界面挂死。到点 kill 进程并交回已解析到的结果。
    static constexpr int kTimeoutMs = 50000;

    // 开始一次探测。幂等：会先取消上一次未完成的探测（用户连点不会并发）。
    void start(const QString &host);

    // 主动取消。不发 finished / failed —— 用户已经不要这次结果了。
    void cancel();

    bool isBusy() const { return m_busy; }

    // 本次使用的工具名："traceroute" / "tracepath"；尚未探测或未找到时为空。
    QString toolName() const { return m_toolName; }

    // ---- 测试缝 ----
    //
    // 按候选名依次在 PATH 中查找，返回第一个绝对路径；都没有则返回空串。
    // 产品路径只传 {"traceroute", "tracepath"}；单测可以传一个不存在的名字，
    // 验证"缺工具"分支而不依赖运行环境真的装没装 traceroute。
    static QString findToolExecutable(const QStringList &candidates);

    // ---- 可单测的纯函数（不碰进程、不碰网络）----
    //
    // 解析逻辑与进程管理分开，才能用固定字符串把格式覆盖钉住：
    // IPv4 / IPv6 / `* * *` / 小数 RTT / 表头与 warning 都要有回归。
    static QVector<Hop> parseTraceroute(const QString &output);
    static QVector<Hop> parseTracepath(const QString &output);

signals:
    // 探测结束。truncated=true 表示因超时/异常提前收尾，结果可能不完整。
    void finished(const QVector<RouteProbe::Hop> &hops, bool truncated);

    // 失败：reason 是面向用户的中文，可直接显示。
    // 注意：失败**不发 finished(空列表)**，两者语义不同，调用方不会混淆。
    void failed(const QString &reason);

private:
    void onReadyRead();
    void onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void onProcessError(QProcess::ProcessError error);
    void onTimeout();

    QVector<Hop> parseCurrentOutput() const;
    void finishWith(const QVector<Hop> &hops, bool truncated);
    void failWith(const QString &reason);
    void teardownProcess();
    static QString failureReason(const QString &tool, int exitCode, const QString &output);

    QProcess *m_process = nullptr;
    QTimer *m_timeout = nullptr;
    QByteArray m_buffer;        // 合并 stdout/stderr 后的原始输出
    QString m_toolName;         // "traceroute" / "tracepath" / 空
    QString m_toolPath;         // 实际可执行文件路径
    bool m_busy = false;
};
