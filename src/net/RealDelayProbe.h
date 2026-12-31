#pragma once
//
// HTTP latency probe performed through the active proxy tunnel.

#include "Profile.h"
#include "ProbeFailure.h"
#include "ProbeHttp.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QObject>
#include <QString>

class QNetworkAccessManager;
class QNetworkReply;
class QProcess;
class QTcpSocket;
class QTimer;

class RealDelayProbe : public QObject
{
    Q_OBJECT

public:
    explicit RealDelayProbe(QObject *parent = nullptr);
    ~RealDelayProbe() override;

    void probe(const QString &corePath, const Profile &profile, const QString &testUrl,
               int timeoutMs);
    void abort();
    ProbeFailure lastFailure() const { return m_failure; }

    static bool statusIsUsable(int httpStatus);

    static constexpr int kStartupTimeoutMs = 7000;
    static constexpr qint64 kMaxResponseBytes = ProbeHttp::Body::kMaxBytes;

signals:
    void finished(int rttMs);
    void failed(const QString &reason);

private:
    void pollPort();
    void sendRequest();
    void fail(ProbeFailure failure, const QString &reason);
    void cleanup();
    void drainCoreOutput();
    void appendCoreOutput(const QByteArray &bytes);
    QString failureReasonWithOutput(const QString &reason) const;

    QString m_corePath;
    Profile m_profile;
    QString m_testUrl;
    int m_timeoutMs = 8000;
    int m_socksPort = 0;
    int m_httpPort = 0;
    QString m_configPath;

    QProcess *m_proc = nullptr;
    QTcpSocket *m_socket = nullptr;
    QNetworkAccessManager *m_net = nullptr;
    QNetworkReply *m_reply = nullptr;
    QTimer *m_startupTimer = nullptr;
    QTimer *m_pollTimer = nullptr;
    QElapsedTimer m_elapsed;
    QElapsedTimer m_pollSocketElapsed;
    QByteArray m_coreOutput;
    quint64 m_generation = 0;
    ProbeFailure m_failure = ProbeFailure::None;
    bool m_done = false;
};
