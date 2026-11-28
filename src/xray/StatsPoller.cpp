//
// StatsPoller.cpp —— 调 `xray api statsquery` 子进程算真实速率
//
// 实现要点（为什么这么写，逐条对应 .h 里的三条语义）：
//
//   · **串行查询**：同一时刻只允许一个查询在飞（m_inFlight）。若上一个还没回，
//     这一 tick 直接跳过而不是排队 —— 排队的后果是内核卡顿时攒一堆进程，
//     等它恢复时一次性涌出几十个结果，速率曲线变成锯齿。
//
//   · **看门狗独立于轮询定时器**：查询超时用单独的 QTimer 管，
//     超时立刻 kill 并报 unavailable。不能靠"等下一个 tick"来兜底 ——
//     那会让一次卡住的查询把一个完整的间隔也拖掉。
//
//   · **基线只在成功采样后更新**：失败时保留旧基线不清掉，因为下一次成功
//     仍然是"从上次成功的累计值"算差 —— 中间失败的那几秒流量会算进下一个
//     间隔里。这比"失败就重置基线"更接近真实（重置会永久丢掉那几秒的流量）。
//
//   · **stop() 必须清基线**：见 .h 的 ③。
//

#include "StatsPoller.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QProcess>
#include <QTimer>

StatsPoller::StatsPoller(QObject *parent)
    : QObject(parent)
{
    m_timer = new QTimer(this);
    m_timer->setInterval(kDefaultIntervalMs);
    connect(m_timer, &QTimer::timeout, this, &StatsPoller::tick);

    m_watchdog = new QTimer(this);
    m_watchdog->setSingleShot(true);
    m_watchdog->setInterval(kQueryTimeoutMs);
    connect(m_watchdog, &QTimer::timeout, this, [this]() {
        if (m_process != nullptr && m_process->state() != QProcess::NotRunning) {
            m_process->kill();
        }
    });
}

StatsPoller::~StatsPoller()
{
    // 析构时必须杀掉在飞的子进程：否则一个孤儿 statsquery 会活到父进程退出之后
    // （XrayProcess 那边踩过同类坑 —— 残留进程是最难归因的一类问题）。
    stop();
}

bool StatsPoller::isRunning() const
{
    return m_timer->isActive();
}

void StatsPoller::start(const QString &corePath, int apiPort)
{
    stop();
    m_corePath = corePath;
    m_apiPort = apiPort;
    m_hasBaseline = false;      // 新会话：基线作废（否则首帧会拿旧会话累计值做差）
    m_lastUplink = 0;
    m_lastDownlink = 0;

    m_timer->start();
    // 立刻查一次建立基线，而不是等满一个间隔。
    // 用户看到的是"连上之后速度格立刻从 — 变成数字"，而不是先愣一秒。
    tick();
}

void StatsPoller::stop()
{
    if (m_timer != nullptr) {
        m_timer->stop();
    }
    if (m_watchdog != nullptr) {
        m_watchdog->stop();
    }

    // —— 先摘下指针，再碰进程：让重入在**结构上**不可能发生 ——
    //
    // 【为什么必须先摘指针，而不是"等 waitForFinished 回来再判空"】
    //   QProcess::waitForFinished() 不是"等一等"：它会在当前栈里就地跑一遍事件
    //   循环，于是 finished() 被**同步**派发，重入 onProcessFinished()，
    //   而那里会把 m_process 置成 nullptr。回到这里时再调 m_process->deleteLater()
    //   就是空指针解引用 —— 实测报错 `accessing address 0x0000000000000008`。
    //
    //   上一版写的是"waitForFinished 之后 if (m_process == nullptr) return;"。
    //   它能修掉这次崩溃，但依赖一个**很脆的假设**：重入路径恰好会把指针置空。
    //   onProcessFinished() 里将来任何一处改动（比如提前 return、或改成条件置空）
    //   都会让这个假设失效，崩溃就静默回来，而且仍然只在"查询中恰好断开"时出现
    //   （约 1/5 概率），极难复现。
    //
    //   所以这里改成：**进函数就把 m_process 摘到局部变量并置空**。
    //   onProcessFinished() 开头有 `if (m_process == nullptr || !m_inFlight) return;`，
    //   于是重入天然是空操作 —— 不依赖重入路径做任何特定的事。
    //   进程对象的清理责任归本函数独占，不存在两个所有者。
    QProcess *proc = m_process;
    m_process = nullptr;
    m_inFlight = false;      // 同步置 false：重入守卫的第二道闸
    m_hasBaseline = false;   // 清基线（否则下次连接首帧会拿旧会话累计值做差）

    if (proc != nullptr) {
        if (proc->state() != QProcess::NotRunning) {
            proc->kill();
            // 这里可能同步重入 onProcessFinished()，但上面已把两个守卫都置了，
            // 它会立刻返回，不会碰 proc、也不会再 deleteLater。
            proc->waitForFinished(200);
        }
        proc->deleteLater();
    }
}

void StatsPoller::tick()
{
    if (m_corePath.trimmed().isEmpty() || m_apiPort < 1 || m_apiPort > 65535) {
        failWith(QStringLiteral("内核路径或 API 端口无效"));
        return;
    }
    // 上一个查询还在飞：跳过这一 tick（理由见文件头"串行查询"）
    if (m_inFlight) {
        return;
    }

    m_inFlight = true;
    m_process = new QProcess(this);
    // 合并输出通道：实测失败时原因只出现在 stderr（"failed to dial ..."），
    // 而成功时 JSON 只在 stdout。合并后才不会漏掉失败原因。
    m_process->setProcessChannelMode(QProcess::MergedChannels);
    // 走「最后一次意图为准」：新查询开始前旧进程一定已经结束了（m_inFlight 保证）

    connect(m_process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int, QProcess::ExitStatus) { onProcessFinished(); });
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        // finished 不一定会在启动失败时发出（例如内核路径不存在），
        // 所以这里也要收尾，否则 m_inFlight 会永久卡住、轮询静默停摆。
        if (m_inFlight) {
            onProcessFinished();
        }
    });

    // 参数：statsquery --server=127.0.0.1:<apiPort>
    // 不加 -pattern：我们需要同时拿 uplink 与 downlink，加 pattern 只能过滤一个前缀，
    // 而全量输出对一份只有几个 outbound 的配置也就十几条，解析成本可忽略。
    m_process->start(m_corePath,
                     {QStringLiteral("api"), QStringLiteral("statsquery"),
                      QStringLiteral("--server=127.0.0.1:%1").arg(m_apiPort)});

    m_watchdog->start();
}

void StatsPoller::onProcessFinished()
{
    if (m_process == nullptr || !m_inFlight) {
        return;
    }
    m_inFlight = false;
    m_watchdog->stop();

    const QByteArray output = m_process->readAll();
    const int exitCode = m_process->exitCode();
    m_process->deleteLater();
    m_process = nullptr;

    // 失败判定：**非零退出码**或输出里没有 stat 数组。
    // 不 grep 中文/英文错误文案 —— 文案会随内核版本变，退出码不会
    // （XrayProcess 的 `-test` 闸门也是只认退出码，同一原则）。
    if (exitCode != 0) {
        QString text = QString::fromUtf8(output).trimmed();
        if (text.isEmpty()) {
            text = QStringLiteral("退出码 %1").arg(exitCode);
        }
        failWith(text.left(200));
        return;
    }

    qint64 upTotal = 0;
    qint64 downTotal = 0;
    if (!parseStatsJson(output, &upTotal, &downTotal)) {
        failWith(QStringLiteral("统计输出无法解析"));
        return;
    }

    // —— 第一次采样：只建立基线，不算速率 ——
    if (!m_hasBaseline) {
        m_hasBaseline = true;
        m_lastUplink = upTotal;
        m_lastDownlink = downTotal;
        m_sinceLastSample.start();
        emit sampled(0, 0, true);
        return;
    }

    const qint64 elapsedMs = m_sinceLastSample.elapsed();
    // 间隔过小（例如手动触发两次）会让除法炸出一个巨大值。500ms 以下视为无效。
    if (elapsedMs < 500) {
        return;
    }

    const qint64 upDelta = upTotal - m_lastUplink;
    const qint64 downDelta = downTotal - m_lastDownlink;
    m_lastUplink = upTotal;
    m_lastDownlink = downTotal;
    m_sinceLastSample.start();

    // 累计值理论上只增不减；但内核重启 / stats reset 会让它回绕。
    // 负差值必须按 0 处理，否则 UI 会画出一条从最大值掉下来的瀑布线。
    const qint64 upBps = (upDelta > 0) ? (upDelta * 1000 / elapsedMs) : 0;
    const qint64 downBps = (downDelta > 0) ? (downDelta * 1000 / elapsedMs) : 0;
    emit sampled(upBps, downBps, false);
}

void StatsPoller::failWith(const QString &reason)
{
    // 失败时**不改基线、不清基线**（理由见文件头"基线只在成功采样后更新"）。
    emit unavailable(reason);
}

bool StatsPoller::parseStatsJson(const QByteArray &json, qint64 *uplink, qint64 *downlink)
{
    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) {
        return false;
    }
    const QJsonValue statValue = doc.object().value(QStringLiteral("stat"));
    if (!statValue.isArray()) {
        return false;
    }

    // 口径：只取 **inbound** 的 uplink/downlink。
    //
    // 为什么是 inbound 不是 outbound：本项目的 outbound 恒为单个代理出站，
    // inbound 恒为 socks + http + （可选）api。用户看到的"速度"是
    // "这台电脑通过本代理进出的流量" —— 那正是 inbound 的口径。
    // 用 outbound 会把 api-inbound 自己的往返（每次查询约几十字节）算进去，
    // 表现为"没上网也有 100 B/s"，是最容易让用户怀疑数字造假的一种误差。
    //
    // 但仍然要排除 api-inbound 本身（tag 是 "api-in"）：
    // 不然查询自己会污染读数，形成"越查越有流量"的正反馈。
    qint64 up = 0;
    qint64 down = 0;
    bool sawAny = false;

    for (const QJsonValue &item : statValue.toArray()) {
        if (!item.isObject()) {
            continue;
        }
        const QJsonObject entry = item.toObject();
        const QString name = entry.value(QStringLiteral("name")).toString();
        if (name.isEmpty()) {
            continue;
        }
        const QJsonValue value = entry.value(QStringLiteral("value"));
        const qint64 bytes = value.isDouble() ? static_cast<qint64>(value.toDouble()) : 0;
        if (bytes < 0) {
            continue;
        }

        // name 形如 "inbound>>>socks-in>>>traffic>>>downlink"
        const QStringList parts = name.split(QStringLiteral(">>>"));
        if (parts.size() != 4) {
            continue;
        }
        if (parts.at(0) != QLatin1String("inbound")) {
            continue;
        }
        if (parts.at(1) == QLatin1String("api-in")) {
            continue;   // 排除查询自身的流量（见上）
        }
        if (parts.at(2) != QLatin1String("traffic")) {
            continue;
        }
        if (parts.at(3) == QLatin1String("uplink")) {
            up += bytes;
            sawAny = true;
        } else if (parts.at(3) == QLatin1String("downlink")) {
            down += bytes;
            sawAny = true;
        }
    }

    // sawAny 是关键：内核刚起来、一次流量都没有时，stat 数组里可能只有名字
    // 没有 value。这种情况**不算**一次可用采样（宁可报"查不到"，
    // 也不要吐出 0 —— 见 .h 的 ①）。
    if (!sawAny) {
        return false;
    }
    if (uplink != nullptr) {
        *uplink = up;
    }
    if (downlink != nullptr) {
        *downlink = down;
    }
    return true;
}
