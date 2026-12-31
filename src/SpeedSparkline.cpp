#include "SpeedSparkline.h"

#include "Theme.h"

#include <QEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>

namespace {

constexpr int kVPad = 3;

} // namespace

SpeedSparkline::SpeedSparkline(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("speedSparkline"));
    setFocusPolicy(Qt::NoFocus);
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    m_accentColor = Theme::palette().primary;
}

QSize SpeedSparkline::sizeHint() const
{
    return QSize(60, 18);
}

void SpeedSparkline::setAccentColor(const QColor &color)
{
    if (!color.isValid())
        return;
    if (m_accentColor == color)
        return;
    m_accentColor = color;
    update();
}

void SpeedSparkline::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::PaletteChange
        || event->type() == QEvent::StyleChange
        || event->type() == QEvent::ApplicationPaletteChange) {
        const QColor primary = Theme::palette().primary;
        if (primary.isValid())
            m_accentColor = primary;
        update();
    }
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
    pushSamples(bytesPerSecond, 0.0);
}

void SpeedSparkline::pushSamples(double downBytesPerSecond, double upBytesPerSecond)
{
    m_downSamples.append(qMax(0.0, downBytesPerSecond));
    m_upSamples.append(qMax(0.0, upBytesPerSecond));
    while (m_downSamples.size() > m_capacity)
        m_downSamples.removeFirst();
    while (m_upSamples.size() > m_capacity)
        m_upSamples.removeFirst();
    update();
}

void SpeedSparkline::clearSamples()
{
    if (m_downSamples.isEmpty() && m_upSamples.isEmpty())
        return;
    m_downSamples.clear();
    m_upSamples.clear();
    update();
}

void SpeedSparkline::setSampleCapacity(int samples)
{
    m_capacity = qMax(2, samples);
    while (m_downSamples.size() > m_capacity)
        m_downSamples.removeFirst();
    while (m_upSamples.size() > m_capacity)
        m_upSamples.removeFirst();
    update();
}

bool SpeedSparkline::hasUplinkData() const
{
    for (double value : m_upSamples) {
        if (value > 0.0)
            return true;
    }
    return false;
}

void SpeedSparkline::setDualSeries(bool dual)
{
    if (m_dualSeries == dual)
        return;
    m_dualSeries = dual;
    update();
}

void SpeedSparkline::setGridVisible(bool visible)
{
    if (m_gridVisible == visible)
        return;
    m_gridVisible = visible;
    update();
}

QColor SpeedSparkline::baselineColor() const
{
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

    // Reference grid: three horizontal bands and four vertical divisions.
    if (m_gridVisible) {
        QColor grid = Theme::palette().outlineVariant;
        grid.setAlpha(Theme::isDark() ? 46 : 60);
        painter.setPen(QPen(grid, 1.0, Qt::SolidLine));
        for (int i = 1; i <= 3; ++i) {
            const qreal y = r.top() + r.height() * i / 4.0;
            painter.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
        }
        for (int i = 1; i <= 4; ++i) {
            const qreal x = r.left() + r.width() * i / 5.0;
            painter.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
        }
    }

    if (m_downSamples.isEmpty() && m_upSamples.isEmpty()) {
        // No samples: a grid is enough. A bright horizontal line reads as a
        // real zero measurement, which the data source cannot guarantee.
        if (!m_gridVisible) {
            painter.setPen(QPen(baselineColor(), 1.0, Qt::SolidLine, Qt::RoundCap));
            const qreal y = r.center().y();
            painter.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
        }
        return;
    }

    const qsizetype n = qMax(m_downSamples.size(), m_upSamples.size());
    if (n <= 0)
        return;

    double peak = 1.0;
    for (double value : m_downSamples)
        peak = qMax(peak, value);
    if (m_dualSeries) {
        for (double value : m_upSamples)
            peak = qMax(peak, value);
    }

    const auto buildPath = [&](const QVector<double> &samples, bool fill) {
        const qsizetype count = samples.size();
        if (count == 0)
            return QPainterPath();
        // Right-align short series inside the rolling window.
        const qreal stepX = r.width() / static_cast<qreal>(qMax(1, m_capacity - 1));
        const qreal leftEdge =
            r.right() - stepX * static_cast<qreal>(qMax<qsizetype>(0, count - 1));
        QPainterPath path;
        for (qsizetype i = 0; i < count; ++i) {
            const qreal x = leftEdge + stepX * static_cast<qreal>(i);
            const qreal norm = samples[i] / peak;
            const qreal y = r.bottom() - norm * r.height();
            if (i == 0)
                path.moveTo(x, y);
            else
                path.lineTo(x, y);
        }
        if (fill && count > 1) {
            path.lineTo(r.right(), r.bottom());
            path.lineTo(leftEdge, r.bottom());
            path.closeSubpath();
        }
        return path;
    };

    // Downlink: filled area plus solid trace.
    const QPainterPath downPath = buildPath(m_downSamples, true);
    QColor fill = m_accentColor;
    fill.setAlpha(m_running ? 46 : 22);
    painter.setPen(Qt::NoPen);
    painter.setBrush(fill);
    painter.drawPath(downPath);

    QPainterPath downLine = buildPath(m_downSamples, false);
    QColor line = m_accentColor;
    line.setAlpha(m_running ? 235 : 110);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(line, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPath(downLine);
    if (m_downSamples.size() == 1) {
        const qreal y = r.bottom() - (m_downSamples.first() / peak) * r.height();
        painter.setPen(QPen(line, 2.2, Qt::SolidLine, Qt::RoundCap));
        painter.drawPoint(QPointF(r.right(), y));
    }

    if (m_dualSeries && !m_upSamples.isEmpty()) {
        const QPainterPath upPath = buildPath(m_upSamples, false);
        QColor upColor = Theme::palette().tertiary;
        upColor.setAlpha(m_running ? 210 : 90);
        painter.setPen(QPen(upColor, 1.1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(upPath);
        if (m_upSamples.size() == 1) {
            const qreal y = r.bottom() - (m_upSamples.first() / peak) * r.height();
            painter.setPen(QPen(upColor, 2.0, Qt::SolidLine, Qt::RoundCap));
            painter.drawPoint(QPointF(r.right(), y));
        }
    }
}
