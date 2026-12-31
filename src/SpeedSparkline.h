#pragma once

#include <QColor>
#include <QVector>
#include <QWidget>

// Lightweight dual-series sparkline used by the bottom sheet.
//
// The widget never invents data: with no samples it draws either a subtle
// baseline or only the grid, depending on mode. The vertical scale is
// normalized to the peak within the current window, which keeps slow and fast
// links equally readable.
class SpeedSparkline : public QWidget
{
    Q_OBJECT

public:
    explicit SpeedSparkline(QWidget *parent = nullptr);

    void setAccentColor(const QColor &color);
    QColor accentColor() const { return m_accentColor; }

    void setRunning(bool running);
    bool isRunning() const { return m_running; }

    // Single-series convenience wrapper (downlink only).
    void pushSample(double bytesPerSecond);
    // Appends one downlink and one uplink sample.
    void pushSamples(double downBytesPerSecond, double upBytesPerSecond);

    void clearSamples();

    // Rolling window length. The default matches 40 one-second samples.
    void setSampleCapacity(int samples);
    int sampleCount() const { return m_downSamples.size(); }
    int upSampleCount() const { return m_upSamples.size(); }

    bool hasData() const { return !m_downSamples.isEmpty() || !m_upSamples.isEmpty(); }
    bool hasUplinkData() const;

    // Draw an uplink series in a contrasting color.
    void setDualSeries(bool dual);
    bool dualSeries() const { return m_dualSeries; }
    // Draw a light reference grid behind the traces.
    void setGridVisible(bool visible);
    bool gridVisible() const { return m_gridVisible; }

    QColor baselineColor() const;

    QSize sizeHint() const override;

protected:
    void changeEvent(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    QVector<double> m_downSamples;
    QVector<double> m_upSamples;
    QColor m_accentColor;
    bool m_running = false;
    bool m_dualSeries = false;
    bool m_gridVisible = false;
    int m_capacity = 40;
};
