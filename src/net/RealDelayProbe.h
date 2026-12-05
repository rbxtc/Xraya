#pragma once
//
// HTTP latency probe performed through the active proxy tunnel.

#include "Profile.h"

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

    static bool statusIsUsable(int httpStatus);

    static constexpr int kStartupTimeoutMs = 7000;

signals:
    void finished(int rttMs);
    void failed(const QString &reason);

private:
    void startCore();
    void pollPort();
    void sendRequest();
    void fail(const QString &reason);
    void cleanup();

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
    bool m_done = false;
};
