#pragma once
//
// ConnectionController.h —— 连接状态机的唯一执行者（T12；CONTRACT.md §7）
//
// ============================================================================
// 职责边界（这条线不要模糊）
// ============================================================================
//   本类**只做执行**：把"用户点了连接/断开"翻译成一串确定的动作，
//   并在每一步失败时给出**可读的中文原因 + SPEC 词表里的码**。
//
//   SPEC 定义的五个状态、五种状态的文案、按钮的可用性，都由 SPEC 与 UI 层
//   各自负责；UI **只**连 stateChanged 改文案（契约 I1），不允许自己在
//   按钮回调里再判断一次"现在能不能连" —— 否则两处判断迟早会打架。
//
// ============================================================================
// 编排顺序（CONTRACT §7 逐字，顺序不可调换）
// ============================================================================
//   ① 参数校验（内核路径 / 节点可连性 / 本地端口范围）
//   ② ConfigBuilder::pickPortPair    —— 挑两个互不相同的空闲端口
//   ③ ConfigBuilder::build           —— 生成配置（含端口第二道断言）
//   ④ JsonStore：旧 config.json → config.json.bak（只保 1 份）→ 原子写新文件
//   ⑤ XrayProcess::start             —— 单实例锁 → 孤儿清理 → `-test` 闸门 → 真启动
//   ⑥ 等 XrayProcess::ready()        —— 进程活着 + socks 端口在听
//   ⑦ → Connected
//
//   任一步失败 → Failed +（code, 可读原因）。**绝不**把失败吞掉只留一句"连接失败"。
//
// ============================================================================
// ⚠️ Connected 的含义（别夸大）
// ============================================================================
//   Connected = "本地代理端口已经可以接受连接"。
//   它**不**代表"节点能上网"：`{}` 这种空配置都能通过 `-test`（CONTRACT §5.9）。
//   真正的可用性判据是真实握手（generate_204 期望 204），那是 T16 的验收项。
//   本类在 README/日志里都按这个口径说话，不制造"已连上所以一定通"的错觉。
//
// ============================================================================
// 幂等（SPEC §边界 · 幂等）
// ============================================================================
//   · Connecting / Connected / Disconnecting 期间再调 connect() → 拒绝（BUSY），
//     **不启动第二个进程、不重写配置**。
//   · Disconnected 下重复调 disconnect() → 无操作，只留一行 info，
//     **不弹错、不产生第二条 Failed**。
//

#include "Profile.h"
#include "Settings.h"

#include <QObject>
#include <QString>

class XrayProcess;

class ConnectionController : public QObject
{
    Q_OBJECT

public:
    // 与 SPEC §连接状态机 一一对应
    enum class State { Disconnected, Connecting, Connected, Disconnecting, Failed };
    Q_ENUM(State)

    explicit ConnectionController(QObject *parent = nullptr);
    ~ConnectionController() override;

    // 连接。**异步**：返回时通常还在 Connecting，最终结果看 stateChanged。
    // 被拒绝（参数不合法 / 忙）时立即 → Failed 并 emit errorOccurred。
    void connect(const Profile &p, const Settings &s);

    // 断开。幂等：非连接态下调它不会产生第二条 Failed。
    void disconnect();

    // 窗口关闭前调用：返回后保证无残留内核进程（SPEC B12）。
    void shutdownForExit();

    State state() const { return m_state; }
    // 当前实际生效的本地端口（UI 要显示"实际端口"，见 SPEC §设置项 · 端口显示）
    int socksPort() const { return m_socksPort; }
    int httpPort() const { return m_httpPort; }

    QString lastErrorCode() const { return m_lastErrorCode; }
    QString lastErrorDetail() const { return m_lastErrorDetail; }

    // 当前连接的节点 id（连接期间固定，用户改选中项不影响本次连接）
    QString activeProfileId() const { return m_activeProfileId; }

    static QString stateName(State s);

signals:
    void stateChanged(State s);
    void logLine(const QString &line);
    void errorOccurred(const QString &message, const QString &code);
    // 连接成功后告诉 UI 实际端口（可能因为占用而与设置值不同）
    void localPortsChanged(int socksPort, int httpPort);

private slots:
    void onCoreStateChanged(int state);
    void onCoreReady();
    void onCoreStopped(int exitCode);
    void onCoreError(const QString &message, const QString &code);
    void onCoreLog(const QString &line);

private:
    void setState(State s);
    void fail(const QString &code, const QString &detail);
    void appendLog(const QString &line);
    // 把配置原子落盘到 Paths::configFile()，旧的先 rename 成 .bak（只保 1 份）。
    bool persistConfigFile(const QJsonObject &config);

    XrayProcess *m_core = nullptr;
    State m_state = State::Disconnected;
    QString m_activeProfileId;
    int m_socksPort = 0;
    int m_httpPort = 0;
    QString m_lastErrorCode;
    QString m_lastErrorDetail;
    // connect() → ready() 之间不允许第二次 connect，靠 m_state 就够了；
    // 但"配置已写、进程还没起"的窗口期需要单独标记，否则 disconnect 会漏掉收尾。
    bool m_configWritten = false;
};
