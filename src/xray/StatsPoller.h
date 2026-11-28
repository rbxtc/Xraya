#pragma once
//
// StatsPoller.h —— 从 Xray 统计 API 采样流量计数器
//
// ============================================================================
// ⚠️ 先说清楚它**不是**什么（2026-11-28，三人独立实测确认）
// ============================================================================
//   它**不能**给出实时速率。Xray 的 traffic 计数器不是实时累加的，
//   要等这条 TCP 连接**关闭**才结算一次：
//
//     60 MB 限速 2 MB/s 下载，24 秒传输期间 downlink 只涨 12 字节；
//     连接关闭那一刻整块到账 55,990,304 字节。
//
//   后果：用户下载大文件 / 看视频的**整段时间**里，本类算出的速率恒为 0，
//   传完那一下跳出一个巨大尖峰。这不是实现 bug，是数据源的结算语义。
//
//   ⇒ 因此调用方**绝不能**把这个 0 当成"测定为零"显示出来。
//     `MainWindow` 的做法是：0 一律显示 `—`，非零才显示数字。
//     详见 MainWindow.cpp 里"显示层防线"那段。
//
//   曾试过并已排除的数据源（**都实测过，别再走一遍**）：
//     · `outbound>>>*` 口径        —— 同样是关闭才结算；
//     · `/proc/<pid>/io` rchar/wchar —— 零拷贝不走 read/write syscall，
//                                        60 MB 只记 400 字节；
//     · `statsonline` / `statsgetallonlineusers` —— 只给会话数，
//                                        且要求 per-user email，本配置无此维度；
//     · `/proc/net/dev` 的 `lo`（回环）—— **确实实时**，但不可用，两条实测：
//         (a) **没有方向**。回环上每个包同时计入 rx 和 tx。单向发送 5 MB
//             （接收方只收不回任何数据）实测：lo_rx +5,009,792、lo_tx +5,009,792，
//             两者各自 1.00 倍。所以"rx=上行 / tx=下行"的推断**不成立**，
//             与拓扑无关（我曾错以为按跳数拆分，已用单向测试证伪）。
//         (b) **量的是"整机回环总流量"，且倍数随部署形态变化 —— 三种都已实测**：
//
//               ① 直连本机 HTTP（1 段）              : 1.00×
//               ② 经代理到本机 HTTP（2 段）          : 2.00×
//               ③ 经代理到**远端**服务端（真实部署） : **1.01×**（两次：1.013 / 1.01）
//
//             ② 是 2× 的原因：经代理时数据在 lo 上走**两段**（浏览器→内核、
//             内核→服务端），每段每包又同时计入 rx 与 tx。
//             ③ 是真实用户场景（机场在远端，出站走物理网卡），lo 上只有
//             浏览器→内核这一段，所以≈1×；多出的 1% 是 TLS/HTTP 头开销。
//             ⇒ 系数在 **1.0 ~ 2.0 之间随部署形态变化**，代码里无从判断，
//                **绝不能写死** `/1` 或 `/2`。
//
//             ⚠️ 保留一条反例：早期注释曾写"4.5 倍"，那是同机有别人遗留的
//             `http.server` 在跑造成的污染值，**不是 lo 的属性**。测这类
//             全机计数器之前，必须先杀掉同机所有相关服务并单独量一次空转基线。
//             记录它比删掉它有用 —— 它正是"实验排除了真实环境变量"的活标本。
//
//             ⚠️ 方法学：`lo` 是**全机共享**计数器，同一实验只能**一个人**跑。
//             今天四个人并行跑同一实验、互相污染，得出了 4.5× / 2.0× / 1.01×
//             三个不同结果。这类指标被并行测量时，错的是方法不是人。
//
//        ⇒ 综合 (a)(b)：它量的是"整机所有回环流量总和"，语义与"当前节点速度"
//          不同，不是精度问题。将来若要做**独立命名**的"整机回环流量"指标，
//          这个源够格；但**不得**用它顶替"当前连接速度"。
//
// ============================================================================
// 为什么是"调子进程"而不是直连 gRPC
// ============================================================================
//   Xray 的统计 API 走的是 **gRPC over HTTP/2**（我用裸 socket 发 h2 preface 复核过：
//   服务端确实回 SETTINGS 帧，不是普通 HTTP）。在 Qt 里要直连，只有两条路：
//     · 引 grpc + protobuf：要把 xray.app.stats.command 的 proto 拉进来，
//       构建链多两步生成、多一堆系统依赖 —— 违反 SPEC 开篇"不新增第三方库、
//       不引入构建步骤"的硬约束，而用户画像恰恰是最怕环境折腾的那类人；
//     · 手写 HTTP/2 分帧 + protobuf 编码：为了一格速率数字写一个 h2 客户端，
//       维护成本与风险都不划算。
//
//   第三条路是**调 `xray api statsquery` 子进程**（就是官方 CLI 自己做的那件事）：
//   零新依赖，实测单次 23ms，1 秒一次完全够用，而且用的就是用户已经装好的那个
//   xray 二进制 —— 内核与查询工具版本天然一致，不会出现"客户端协议对不上"。
//   ⇒ 本文件选这条路，并在文档里写清代价：每次查询 fork 一个进程。
//
// ============================================================================
// 三条必须守住的语义（对应验收口径）
// ============================================================================
//   ① **"查不到" ≠ "速率是 0"，"还没结算"也 ≠ "速率是 0"**
//      API 没起、内核刚启动还没就绪、查询失败……这些一律报 `ok=false`；
//      而"连接还开着、计数器还没结算"会报出一个**不可信**的 0。
//      两者 UI 都必须显示 `—`。用户看到 `0 B/s` 会以为"测过了，确实没流量"，
//      而真相可能是"根本没测成"或"还没到结算时刻"。
//   ② 速率是**两次累计值的差 ÷ 时间间隔**，不是累计值本身。
//      内核给的 `value` 是累计字节数；直接显示它会把"已用总量"当成"当前速度"。
//   ③ 断开连接时必须 `stop()` 并清掉基线 —— 否则下次连接的第一帧会拿
//      "上一次会话的累计值"做差，吐出一个巨大且虚假的速率尖峰。
//

#include <QElapsedTimer>
#include <QObject>
#include <QString>

class QProcess;
class QTimer;

class StatsPoller : public QObject
{
    Q_OBJECT

public:
    explicit StatsPoller(QObject *parent = nullptr);
    ~StatsPoller() override;

    // 查询间隔（默认 1000ms）。改这个必须同时改 UI 的采样窗口含义
    // （SpeedSparkline 默认 40 个样本 → 40 秒）。
    static constexpr int kDefaultIntervalMs = 1000;

    // 单次查询的超时。CLI 正常 23ms 返回；给 2 秒已经极宽松。
    // 超时即杀进程并报 ok=false —— 卡住的查询绝不许拖住后续轮询。
    static constexpr int kQueryTimeoutMs = 2000;

    // 开始轮询。apiPort 来自 Settings::apiPort()（与 ConfigBuilder 写进
    // config.json 的 api 段是同一个值）。
    // corePath 是用户选的内核路径 —— 用同一个二进制查自己的 stats，
    // 不假定 PATH 里有 xray。
    void start(const QString &corePath, int apiPort);
    void stop();
    bool isRunning() const;

    // 只在测试里用：直接喂一段 CLI 输出，验证解析而不必真起内核。
    // 返回 true 表示这段输出里找到了可用的统计（**不包括**速率计算）。
    static bool parseStatsJson(const QByteArray &json, qint64 *uplink, qint64 *downlink);

signals:
    // 一次成功的采样。
    //   upBps / downBps —— **字节/秒**，已按两次采样的时间差归一化；
    //   firstSample 为 true 表示这是连接后的第一次成功采样：
    //   此时**没有**上一次基线，速率无法计算，两个值都是 0 且 **不可信**。
    //   UI 应当忽略 firstSample 的速率（只用来建立基线），否则会看到 0 闪一下。
    void sampled(qint64 upBps, qint64 downBps, bool firstSample);

    // 查询失败（API 未就绪 / 进程失败 / 超时 / 输出无法解析）。
    // **UI 必须据此显示 `—`**，不许退化成 0。
    void unavailable(const QString &reason);

private:
    void tick();
    void onProcessFinished();
    void failWith(const QString &reason);

    QTimer  *m_timer = nullptr;
    QProcess *m_process = nullptr;
    QString  m_corePath;
    int      m_apiPort = 0;

    // 上一次成功的累计值（字节）
    qint64   m_lastUplink = 0;
    qint64   m_lastDownlink = 0;
    bool     m_hasBaseline = false;
    QElapsedTimer m_sinceLastSample;

    // 单次查询的看门狗（与 m_timer 分离：查询超时不该等下一个 tick）
    QTimer  *m_watchdog = nullptr;
    bool     m_inFlight = false;
};
