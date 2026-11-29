#pragma once
//
// SpeedSparkline.h —— 抽屉折叠态那一小条速度折线图
//
// ============================================================================
// 它画的是什么
// ============================================================================
//   数据源（2026-11-28 起）：`xray api statsquery` 子进程，由
//   `src/xray/StatsPoller` 每秒采一次，`MainWindow` 转成
//   `BottomSheet::pushSpeedSample()`。见 StatsPoller.h 的说明。
//
//   控件自身仍然保持两种状态：
//     · 没有任何样本 → 画一条**平的底纹线**（未连接、或查询还没成功过）；
//     · 有样本       → 画真实折线，纵轴按窗口内峰值归一化。
//
//   为什么保留"没数据"状态而不是隐藏控件：用户明确要求折叠态是
//   `|当前节点|协议|当前速度(小折线图)|连接按钮|`。位置必须稳定，
//   否则连接前后那行布局会跳一下。而**绝不伪造曲线** —— 画一条假的
//   上坡下坡比不画更糟，用户会以为那是自己真实的流量。
//
//   ⚠️ 关于这个数据源的一个**重要限制**（2026-11-28，三人独立实测确认）：
//   `statsquery` 的 traffic 计数器**不是实时累加的**，它要等 TCP 连接
//   **关闭**才结算一次。实测：60 MB 限速 2 MB/s 下载，24 秒传输期间
//   downlink 只涨了 12 字节，连接关闭那一刻整块到账 55,990,304 字节。
//
//   也就是说：**传输期间的读数是旧值 0，不是"真的没流量"**。
//   所以调用方绝不能把 0 当成可信的"零速率"显示出来 ——
//   `MainWindow` 现在的做法是 0 一律显示 `—`（见 MainWindow.cpp 接线处那段「显示层防线」注释）。
//
//   （更正一条曾经的错误认知：我先前把这个现象解释成"约 300ms 的 flush
//   延迟"。那是在本机 40 MB 瞬间下完、采样时点恰好落在关闭之后造成的
//   误判。限速把连接拉长到 24 秒后才看得出真相 —— 实验设计不对，
//   数据再真也会误导。）
//
// ============================================================================
// 为什么是自绘（不走 QSS）
// ============================================================================
//   它是连续折线，不是方块控件，QSS 表达不了。配色沿用 MapView 的做法：
//   由外部灌强调色（`setAccentColor`），派生规则与地图标记一致，
//   保证"换色之后这里也跟着变"。凡是不走 QSS 的地方都必须自己跟色，
//   否则用户换完成翠绿会看到一条紫色的线（F7 踩过的坑）。
//

#include <QColor>
#include <QVector>
#include <QWidget>

class SpeedSparkline : public QWidget
{
    Q_OBJECT

public:
    explicit SpeedSparkline(QWidget *parent = nullptr);

    // 强调色：由 MainWindow::setAccentColor() 灌入（与地图标记同一条派生命令）。
    void setAccentColor(const QColor &color);
    QColor accentColor() const { return m_accentColor; }

    // 连接态：未连接时整条线压到很低的存在感（它是"连接中的速度"，
    // 没连接时那里本来就没有速度可言，但不该整块消失 —— 否则折叠态
    // 的排布会在连接前后跳一下）。
    void setRunning(bool running);
    bool isRunning() const { return m_running; }

    // 喂一个样本（字节/秒）。数据源接好之后，调用点只有这一行。
    // 负数按 0 处理：上游算错不该让折线画到框外面去。
    void pushSample(double bytesPerSecond);

    // 清空样本（断开连接时用）。清空后回到"平底纹"状态。
    void clearSamples();

    // 保留的样本数（默认 40：按 1 秒一个点算，是最近 40 秒）。
    void setSampleCapacity(int samples);
    int sampleCount() const { return m_samples.size(); }

    // 是否已经有真实数据 —— 供测试与外部判断"这条线是不是真的"。
    bool hasData() const { return !m_samples.isEmpty(); }

    // 曲线在"零速度线"上的绘制高度（像素）。给无数据状态用。
    // 抽成 public 是因为 GUI 测试要按它取像素：断言"没数据时只有一条平线"。
    QColor baselineColor() const;

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QVector<double> m_samples;
    QColor m_accentColor{0x4c, 0x8d, 0xf6};   // 与 Theme::defaultAccent() 同值
    bool m_running = false;
    int m_capacity = 40;
};
