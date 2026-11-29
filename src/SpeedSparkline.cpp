#include "SpeedSparkline.h"

#include "Theme.h"

#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>

namespace {

// 折线区的垂直内边距：上下各留 3px，避免峰值贴边被裁掉。
constexpr int kVPad = 3;

} // namespace

SpeedSparkline::SpeedSparkline(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("speedSparkline"));
    // 它是示意性的小图，不需要焦点，也不该吃掉抽屉拖动带里的鼠标事件。
    setFocusPolicy(Qt::NoFocus);
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
}

QSize SpeedSparkline::sizeHint() const
{
    // 折叠态里它是"一格"：60×18 足够看出有起伏，又不跟节点名抢宽度。
    return QSize(60, 18);
}

void SpeedSparkline::setAccentColor(const QColor &color)
{
    if (!color.isValid())
        return;   // 无效色不覆盖当前值 —— 绝不让它画成黑色/透明线
    if (m_accentColor == color)
        return;
    m_accentColor = color;
    update();
}

void SpeedSparkline::setRunning(bool running)
{
    if (m_running == running)
        return;
    m_running = running;
    update();
}

void SpeedSparkline::pushSample(double bytesPerSecond)
{
    m_samples.append(qMax(0.0, bytesPerSecond));
    while (m_samples.size() > m_capacity)
        m_samples.removeFirst();
    update();
}

void SpeedSparkline::clearSamples()
{
    if (m_samples.isEmpty())
        return;
    m_samples.clear();
    update();
}

void SpeedSparkline::setSampleCapacity(int samples)
{
    m_capacity = qMax(2, samples);
    while (m_samples.size() > m_capacity)
        m_samples.removeFirst();
    update();
}

QColor SpeedSparkline::baselineColor() const
{
    // 平底纹跟随主题：深色下是中灰，浅色下是浅灰；连接态比未连接态清晰一档。
    QColor color = Theme::palette().textTertiary;
    color.setAlpha(m_running ? 170 : 120);
    return color;
}

void SpeedSparkline::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF r = QRectF(rect()).adjusted(0.5, kVPad, -0.5, -kVPad);
    if (r.width() <= 1.0 || r.height() <= 1.0)
        return;

    // ---- 无样本：一条平底纹 ----
    //
    // 这是**当前唯一会走到的分支**（还没有数据源）。刻意画成一条直线，
    // 而不是画个假的起伏：假曲线比空着更糟，用户会把它读成真实速率。
    if (m_samples.isEmpty()) {
        painter.setPen(QPen(baselineColor(), 1.0, Qt::SolidLine, Qt::RoundCap));
        const qreal y = r.center().y();
        painter.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
        return;
    }

    // ---- 有样本：真实折线 ----
    //
    // 纵轴按"本窗口内的峰值"归一化（不是按绝对上限）：机场带宽差别极大，
    // 钉一个绝对上限会让慢节点的线永远贴底、快节点的线永远顶格。
    double peak = 0.0;
    for (double v : m_samples)
        peak = qMax(peak, v);
    if (peak <= 0.0)
        peak = 1.0;   // 全零样本：画一条贴底直线，不是除零

    const qsizetype n = m_samples.size();
    const qreal stepX = n > 1 ? r.width() / static_cast<qreal>(n - 1) : 0.0;

    QPainterPath path;
    for (qsizetype i = 0; i < n; ++i) {
        const qreal x = r.left() + stepX * static_cast<qreal>(i);
        const qreal norm = m_samples[i] / peak;             // 0..1
        const qreal y = r.bottom() - norm * r.height();
        if (i == 0)
            path.moveTo(x, y);
        else
            path.lineTo(x, y);
    }

    // 曲线下方铺一层同色低 alpha 的填充：让"面积感"出来，
    // 又不至于喧宾夺主（它旁边就是节点名和连接按钮）。
    QPainterPath filled = path;
    filled.lineTo(r.right(), r.bottom());
    filled.lineTo(r.left(), r.bottom());
    filled.closeSubpath();
    QColor fill = m_accentColor;
    fill.setAlpha(m_running ? 46 : 22);
    painter.setPen(Qt::NoPen);
    painter.setBrush(fill);
    painter.drawPath(filled);

    QColor line = m_accentColor;
    line.setAlpha(m_running ? 235 : 110);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(line, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPath(path);
}
