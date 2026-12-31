#pragma once
//
// Asynchronous HTTP tunnel probe performed through a local SOCKS5 proxy.

#include <QElapsedTimer>
#include <QObject>
#include <QString>

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

class TunnelProbe : public QObject
{
    Q_OBJECT

public:
    explicit TunnelProbe(QObject *parent = nullptr);
    ~TunnelProbe() override;

    void probe(const QString &socksHost, quint16 socksPort, const QString &url,
               int timeoutMs, const QString &probeToken = {});
    void abort();
    bool isRunning() const;

    static constexpr int kDefaultTimeoutMs = 6000;

signals:
    void finished(int rttMs, int httpStatus);
    void failed(const QString &reason);

private:
    void handleReply(QNetworkReply *reply, bool tooLarge);
    void fail(const QString &reason);
    void cleanup();

    QNetworkAccessManager *m_net = nullptr;
    QNetworkReply *m_reply = nullptr;
    QTimer *m_timeoutTimer = nullptr;
    QElapsedTimer m_elapsed;
    QString m_lastNetworkError;
    bool m_running = false;
    quint64 m_generation = 0;
};
