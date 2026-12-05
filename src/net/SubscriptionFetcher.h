#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QUrl>

class QNetworkAccessManager;
class QNetworkReply;

class SubscriptionFetcher : public QObject
{
    Q_OBJECT

public:
    struct Result {
        bool     ok = false;
        QByteArray body;
        QString  errorCode;     // XE-SUB-URL-001 / XE-SUB-NET-002 / XE-SUB-SIZE-003
        QString  errorDetail;
        int      httpStatus = 0;
        QUrl     finalUrl;
    };

    explicit SubscriptionFetcher(QObject *parent = nullptr);
    ~SubscriptionFetcher() override;

    static constexpr int kTimeoutMs        = 15000;              // 15s
    static constexpr qint64 kMaxBodyBytes  = 2 * 1024 * 1024;    // 2 MiB
    static constexpr int kMaxRedirects     = 5;
    static constexpr const char *kUserAgent = "Xraya/0.1.0";

    void fetch(const QUrl &url);

    void abort();

    bool isRunning() const;

signals:
    void finished(const SubscriptionFetcher::Result &result);

private:
    void finishWith(const Result &result);

    void onReplyFinished();
    void onReadyRead();

    QNetworkAccessManager *m_net = nullptr;
    QNetworkReply         *m_reply = nullptr;
    QByteArray             m_buffer;
    QUrl                   m_requestedUrl;
    QUrl                   m_finalUrl;
    int                    m_redirects = 0;
    bool                   m_abortedByCaller = false;
    bool                   m_finishing = false;
};
