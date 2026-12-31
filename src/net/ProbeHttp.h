#pragma once

#include <QNetworkReply>

namespace ProbeHttp {

inline bool usableStatus(int status)
{
    return status >= 100 && status <= 599;
}

// Qt maps complete HTTP error responses to content and server errors. A status
// line must never mask a transport, redirect or framing failure.
inline bool transportFailed(int status, QNetworkReply::NetworkError error)
{
    if (error == QNetworkReply::NoError)
        return false;
    const bool httpError = (error >= QNetworkReply::ContentAccessDenied
                            && error <= QNetworkReply::UnknownContentError)
        || (error >= QNetworkReply::InternalServerError && error <= QNetworkReply::UnknownServerError);
    return !usableStatus(status) || status < 400 || !httpError;
}

// The reply owns its counter. Neither a retry nor a second probe can reuse it.
class Body final : public QObject
{
public:
    static constexpr qint64 kMaxBytes = 2 * 1024 * 1024;

    explicit Body(QNetworkReply *reply)
        : QObject(reply)
    {
        connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
            if (drainExceedsLimit(reply))
                abortOversized(reply);
        });
        connect(reply, &QNetworkReply::downloadProgress, this,
                [this, reply](qint64 received, qint64 total) {
                    if (received > kMaxBytes || total > kMaxBytes)
                        abortOversized(reply);
                });
    }

    bool drainExceedsLimit(QNetworkReply *reply)
    {
        if (reply->isOpen())
            m_received += reply->readAll().size();
        return m_aborted || m_received > kMaxBytes;
    }

private:
    void abortOversized(QNetworkReply *reply)
    {
        if (m_aborted)
            return;
        m_aborted = true;
        if (reply->isRunning())
            reply->abort();
    }

    qint64 m_received = 0;
    bool m_aborted = false;
};

} // namespace ProbeHttp
