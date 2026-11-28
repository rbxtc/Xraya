#pragma once
//
// XrayProcess.h —— 内核进程生命周期（T09；CONTRACT.md §6 全节）
//
// ============================================================================
// 为什么这个类值得单独存在（而不是"start/stop 两个函数"）
// ============================================================================
//   内核有两个**静默**失败模式，qa 实测把它们归为"最难查的 bug 类型"：
//
//   ① 日志流向搞错：xray 的全部输出走 **stdout**，stderr **恒空**
//      （81 条矩阵 + 62 条字段反证里 stderr 全是空字符串）。
//      只连 readyReadStandardError 的实现在 UI 上永远是空白日志页，
//      但进程、端口、连接全都"正常" —— 排查方向会被彻底带偏。
//      ⇒ 本类强制 setProcessChannelMode(MergedChannels) + **只连 stdout**。
//
//   ② SO_REUSEPORT：两个 xray 可以**同时监听同一端口并且都在工作**，
//      内核按四元组哈希把新连接随机分给其中一个（实测 10 次请求 5:5）。
//      上次崩溃残留的旧内核不会被新进程排斥，而是**抢走约一半连接**。
//      用户看到「有时能上网、有时不能」，进程/日志/端口全都正常。
//      ⇒ 本类强制单实例锁（QLockFile）+ 启动前孤儿清理 + 退出确认。
//
// ============================================================================
// 状态机
// ============================================================================
//   Idle ──start()──> （-test 闸门，状态仍 Idle，UI 不闪"连接中"）
//                        │ 通过
//                        ↓
//                     Starting ──就绪──> Running ──stop()──> Stopping ──> Idle
//                        │                  │
//                        └── 失败/崩溃 ─────┴──> Failed
//
// ============================================================================
// 判定纪律（【实测】退出码全集见 CONTRACT §6.4.1）
// ============================================================================
//   · `-test` 好配置 = 0；坏配置 = 23；真启动端口被**非 xray** 占用 = 255；
//     api statsquery 连不上 = 1；SIGTERM = 0；SIGKILL = 137。
//   · **判断成功只认 exitCode()==0；判断失败只用 !=0，绝不枚举具体码**
//     （未来版本可能新增码，枚举等于给自己埋雷）。
//   · 需要区分文案的地方（配置错 / 端口冲突）靠**输出内容**判，不靠码值 ——
//     这样未来码变了文案仍然对。
//   · **禁止 grep "Configuration OK"** 判 -test 成功（locale 与文案都会变）。
//
// ============================================================================
// ⚠️ 就绪 ≠ 可用（CONTRACT §5.9）
// ============================================================================
//   ready() 只代表"进程活着 + 端口在听"。`{}` 这种空配置都能过 -test。
//   "能不能真上网"必须靠真实握手（curl 走 socks 拿 generate_204 = 204），
//   那是 T16 的事，不是本类能给的能力边界。
//

#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QString>

class QLockFile;
class QTcpSocket;
class QTimer;

class XrayProcess : public QObject
{
    Q_OBJECT

public:
    // 与 CONTRACT §6.1 逐字一致
    enum class State { Idle, Starting, Running, Stopping, Failed };
    Q_ENUM(State)

    // —— 超时（SPEC §连接状态机 / §6.3、§6.4 规定值）——
    static constexpr int kTestTimeoutMs = 8000;    // -test 校验闸门
    static constexpr int kReadyTimeoutMs = 10000;  // 真启动后等就绪
    static constexpr int kTerminateWaitMs = 2000;  // SIGTERM 后等这么久
    static constexpr int kKillWaitMs = 1000;       // SIGKILL 后等这么久
    static constexpr int kOrphanWaitMs = 1000;     // 孤儿内核 SIGTERM 后等这么久

    explicit XrayProcess(QObject *parent = nullptr);
    ~XrayProcess() override;

    // 启动：单实例锁 → 孤儿清理 → 校验 corePath → 落盘配置 → `-test` 闸门 → 真启动。
    // config 直接传 QJsonObject：本类负责写 runtimeDir()/config.json 并 chmod 600。
    // 两段式是异步的：返回时可能还在校验，最终结果看 stateChanged / started / stopped。
    void start(const QString &corePath, const QJsonObject &config);

    // 覆盖 socks 端口的推断结果（就绪判定用）。
    // 不调用也行：start() 会自己从 config 的 inbounds 里找 socks 的端口。
    void setSocksPortHint(int port);

    // 停止：terminate → 等 kTerminateWaitMs → kill → 等 kKillWaitMs。
    // **幂等**：Idle 下调它只 emit 一行 info + stopped(0)，**不 emit failed**（§6.4）。
    void stop();

    // 退出前调用：返回后保证无残留子进程（closeEvent 用）。
    void shutdownForExit();

    State state() const { return m_state; }
    bool isRunning() const;
    int processId() const;

    // 最近一次失败的码与文案（失败后 UI 直接取，不必自己拼）。
    QString lastErrorCode() const { return m_lastErrorCode; }
    QString lastErrorDetail() const { return m_lastErrorDetail; }

    // 把内核报错原文翻成用户能懂的中文（§6.3.1 映射表）。
    // 独立成 static 是为了**可单测** —— 不需要真内核就能逐个验证映射分支。
    //   realityContext : 当前节点是否为 reality（决定 invalid "password" 的含义）
    //   hysteriaContext: 当前节点是否为 hysteria2（兜底文案追加"内核可能不支持"）
    static QString translateCoreMessage(const QString &rawOutput, bool realityContext,
                                        bool hysteriaContext);

    static QString stateName(State s);

signals:
    void stateChanged(State s);
    void logLine(const QString &line);  // 内核 stdout 的一行（**已脱敏**）
    void errorOccurred(const QString &message, const QString &code);
    void started();
    void stopped(int exitCode);
    // 就绪（进程活着 + 端口在听）。注意：**不等于能上网**（§5.9）。
    void ready();

private:
    // —— 启动流程的分步实现 ——
    bool acquireSingleInstanceLock();
    void releaseSingleInstanceLock();
    void reapOrphanCore();
    bool validateCorePath(const QString &corePath);
    bool persistConfig(const QJsonObject &config);
    void runConfigTest();
    void launchCore();
    void startReadyTimer();
    void probeSocksPort();
    void checkStartedKeyword();
    void checkReady();

    // —— 事件处理 ——
    void onFinished(int exitCode, QProcess::ExitStatus status);
    void emitOutputLines(const QString &text, const QString &prefix, bool collect);
    void appendDiagnosticText(const QString &line, bool isTestPhase);
    void fail(const QString &code, const QString &detail);
    void setState(State s);

    // —— 杂项 ——
    void writePidFile(qint64 pid);
    void removePidFile();
    int socksPortFromConfig(const QJsonObject &config) const;
    void teardownProcessesSilently();

    QProcess *m_proc = nullptr;      // 第二段：真跑的内核
    QProcess *m_testProc = nullptr;  // 第一段：-test 校验（一次性）
    QLockFile *m_lock = nullptr;     // 单实例锁（Paths::lockFile()）
    QTimer *m_readyTimer = nullptr;  // 就绪超时
    QTimer *m_probeTimer = nullptr;  // socks 端口轮询
    QTcpSocket *m_probeSocket = nullptr;

    State m_state = State::Idle;
    QString m_corePath;
    QString m_configPath;
    QJsonObject m_config;
    QString m_partial;        // stdout 半行缓冲：**只 emit 完整行**
    QString m_lastCoreOutput; // 真启动阶段的输出（崩溃时附进 detail）
    QString m_lastLogLine;    // 最近一条完整日志行（就绪关键字判定用）
    int m_logLineCounter = 0; // 已 emit 的行数（用于判断这一批是否产出了新行）
    QString m_collectedTestOutput;  // -test 阶段全文（供映射表匹配）
    int m_socksPortHint = 0;
    int m_socksPort = 0;
    int m_lastExitCode = 0;
    QString m_lastErrorCode;
    QString m_lastErrorDetail;
    bool m_stopRequested = false;  // 主动 stop() 期间收到 finished 属预期
    bool m_realityContext = false;
    bool m_hysteriaContext = false;
};
