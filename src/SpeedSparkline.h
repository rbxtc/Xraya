#pragma once
//
// SpeedSparkline.h —— 抽屉折叠态那一小条速度折线图
//
// ============================================================================
// 先说清楚它现在画的是什么（不要把它当"实时速率"看）
// ============================================================================
//   本项目**目前没有真实速率数据源**：`↓ 0 B/s ↑ 0 B/s` 是 MainWindow 里
//   的固定字符串（README「已知限制」第 1 条）。要拿到真实字节数得走
//   `xray api statsquery`（gRPC + 配置里的 stats/api 段，`statsEnabled`
//   默认关），那是另一个 Task。
//
//   所以这个控件的行为被明确定义成两种状态：
//     · 没有任何样本（现在就是这一种）→ 画一条**平的底纹线**，并保持安静；
//     · 有样本（`pushSample()` 被真实数据喂进来）→ 画真实折线。
//
//   为什么要留一个存在"没数据"状态的控件，而不是直接不画：
//   用户明确要求折叠态是 `|当前节点|协议|当前速度(小折线图)|连接按钮|`。
//   位置留着、但**绝不伪造曲线** —— 画一条假的上坡下坡比不画更糟，
//   用户会以为那是自己真实的流量。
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
    QColor m_accentColor{0x7a, 0x6c, 0xff};   // 与 app.qss 的默认紫罗兰同一个值
    bool m_running = false;
    int m_capacity = 40;
};
