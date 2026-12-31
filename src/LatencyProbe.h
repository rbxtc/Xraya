#pragma once
//
// TCP connect latency probe used for node latency badges.

#include "ProbeFailure.h"

#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QString>

class QHostInfo;

class QTcpSocket;
class QTimer;
class QHostAddress;

class LatencyProbe : public QObject
{
    Q_OBJECT

public:
    explicit LatencyProbe(QObject *parent = nullptr);
    ~LatencyProbe() override;

    static constexpr int kTimeoutMs = 3000;

    static constexpr int kIpv6ProbeTimeoutMs = 1500;

    static constexpr int kTotalBudgetMs = 6000;

    void probe(const QString &host, int port);

    void cancel();
    ProbeFailure lastFailure() const { return m_failure; }
    bool isBusy() const { return m_busy; }

    void setCandidatesForTest(const QList<QHostAddress> &candidates);
    void clearCandidatesForTest();

    static QList<QHostAddress> preferIpv6(const QList<QHostAddress> &in);

    enum class Family { Unknown, IPv4, IPv6 };
    Family lastFamily() const { return m_lastFamily; }
    static QString familyLabel(Family f);   // "v6" / "v4" / ""

signals:
    void finished(int rttMs, LatencyProbe::Family family);

    void failed(const QString &reason);

private:
    void onResolved(const QHostInfo &info);
    void startBudgetTimer();
    void startAttempt();
    void onConnected();
    void onSocketError();
    void finishWith(int rttMs);
    void failWith(ProbeFailure failure, const QString &reason);
    void cancelLookup();
    void teardownSocket();

    QTcpSocket *m_socket = nullptr;
    QTimer *m_timeout = nullptr;
    QElapsedTimer m_clock;
    QTimer *m_budgetTimer = nullptr;
    bool m_busy = false;

    QList<QHostAddress> m_candidates;
    int m_attemptIndex = 0;
    QString m_host;
    int m_port = 0;
    Family m_lastFamily = Family::Unknown;
    QList<QHostAddress> m_testCandidates;

    int m_lookupId = -1;
    ProbeFailure m_failure = ProbeFailure::None;
    bool m_timedOut = false;
};
