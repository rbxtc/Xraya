#pragma once
//
// Polls the xray-core stats API and emits uplink/downlink rates.

#include <QElapsedTimer>
#include <QObject>
#include <QString>

class QProcess;
class QTimer;

// Periodically queries the Xray stats API and converts cumulative counters
// into bytes-per-second rates.
class StatsPoller : public QObject
{
    Q_OBJECT

public:
    explicit StatsPoller(QObject *parent = nullptr);
    ~StatsPoller() override;

    static constexpr int kDefaultIntervalMs = 1000;

    static constexpr int kQueryTimeoutMs = 2000;

    void start(const QString &corePath, int apiPort);
    void stop();
    bool isRunning() const;

    // Parses `xray api statsquery` output. Missing counters are treated as 0.
    static bool parseStatsJson(const QByteArray &json, qint64 *uplink, qint64 *downlink);

signals:
    // Rates are valid only from the second sample onwards; firstSample marks
    // the baseline sample used to compute deltas.
    void sampled(qint64 upBps, qint64 downBps, bool firstSample);

    // Emitted when the stats API is disabled, fails or times out.
    void unavailable(const QString &reason);

private:
    void tick();
    void onProcessFinished();
    void failWith(const QString &reason);

    QTimer  *m_timer = nullptr;
    QProcess *m_process = nullptr;
    QString  m_corePath;
    int      m_apiPort = 0;

    qint64   m_lastUplink = 0;
    qint64   m_lastDownlink = 0;
    bool     m_hasBaseline = false;
    QElapsedTimer m_sinceLastSample;

    QTimer  *m_watchdog = nullptr;
    bool     m_inFlight = false;
};
