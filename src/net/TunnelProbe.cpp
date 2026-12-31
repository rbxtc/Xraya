#include "TunnelProbe.h"

#include "ProbeHttp.h"

#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

namespace {

constexpr char kUserAgent[] = "Xraya/0.1.0";

} // namespace

TunnelProbe::TunnelProbe(QObject *parent)
    : QObject(parent)
{
}

TunnelProbe::~TunnelProbe()
{
    abort();
}

bool TunnelProbe::isRunning() const
{
    return m_running;
}

void TunnelProbe::probe(const QString &socksHost, quint16 socksPort, const QString &url,
                        int timeoutMs, const QString &probeToken)
{
    abort();

    const quint64 generation = ++m_generation;
    m_lastNetworkError.clear();
    const QString host = socksHost.trimmed();
    const QString target = url.trimmed();
    const int effectiveTimeout =
        timeoutMs > 0 ? qBound(1, timeoutMs, 60000) : kDefaultTimeoutMs;

    if (host.isEmpty() || socksPort == 0) {
        m_running = true;
        QTimer::singleShot(0, this, [this, generation]() {
            if (!m_running || generation != m_generation) {
                return;
            }
            fail(QStringLiteral("Invalid local SOCKS5 proxy endpoint"));
        });
        return;
    }

    const QUrl targetUrl(target);
    if (!targetUrl.isValid()
        || (targetUrl.scheme() != QLatin1String("http")
            && targetUrl.scheme() != QLatin1String("https"))
        || targetUrl.host().isEmpty()) {
        m_running = true;
        QTimer::singleShot(0, this, [this, generation, target]() {
            if (!m_running || generation != m_generation) {
                return;
            }
            fail(QStringLiteral("Invalid tunnel probe URL: %1").arg(target));
        });
        return;
    }

    m_running = true;
    m_net = new QNetworkAccessManager(this);
    QNetworkProxy proxy(QNetworkProxy::Socks5Proxy, host, socksPort);
    if (!probeToken.isEmpty()) {
        proxy.setUser(QStringLiteral("health"));
        proxy.setPassword(probeToken);
    }
    m_net->setProxy(proxy);
    m_net->setTransferTimeout(effectiveTimeout + 1000);

    m_timeoutTimer = new QTimer(this);
    m_timeoutTimer->setSingleShot(true);
    connect(m_timeoutTimer, &QTimer::timeout, this, [this, generation, effectiveTimeout]() {
        if (!m_running || generation != m_generation) {
            return;
        }
        QString underlying = m_lastNetworkError.trimmed();
        if (m_reply != nullptr) {
            if (m_reply->error() != QNetworkReply::NoError) {
                const QString errorText = m_reply->errorString().trimmed();
                if (!errorText.isEmpty()) {
                    underlying = errorText.left(512);
                }
            } else if (underlying.isEmpty()) {
                const QString errorText = m_reply->errorString().trimmed();
                if (!errorText.isEmpty()
                    && errorText.compare(QStringLiteral("Unknown error"),
                                         Qt::CaseInsensitive) != 0) {
                    underlying = errorText.left(512);
                }
            }
        }
        QString detail =
            QStringLiteral("Tunnel probe timed out after %1 ms").arg(effectiveTimeout);
        if (!underlying.isEmpty()) {
            detail += QStringLiteral(": %1").arg(underlying);
        } else {
            detail += QStringLiteral(
                " (no network error reported; proxy or upstream did not respond)");
        }
        fail(detail);
    });

    QNetworkRequest request(targetUrl);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, QString::fromLatin1(kUserAgent));

    m_elapsed.start();
    QNetworkReply *reply = m_net->get(request);
    m_reply = reply;
    auto *body = new ProbeHttp::Body(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation, body]() {
        if (!m_running || generation != m_generation || m_reply != reply) {
            return;
        }
        handleReply(reply, body->drainExceedsLimit(reply));
    });
    connect(reply, &QNetworkReply::errorOccurred, this,
            [this, reply, generation](QNetworkReply::NetworkError error) {
                if (!m_running || generation != m_generation || m_reply != reply
                    || error == QNetworkReply::NoError) {
                    return;
                }
                const QString errorText = reply->errorString().trimmed();
                if (!errorText.isEmpty()) {
                    m_lastNetworkError = errorText.left(512);
                }
            });
    m_timeoutTimer->start(effectiveTimeout);
}

void TunnelProbe::handleReply(QNetworkReply *reply, bool tooLarge)
{
    m_reply = nullptr;
    if (m_timeoutTimer != nullptr) {
        m_timeoutTimer->stop();
    }

    const int httpStatus =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QNetworkReply::NetworkError networkError = reply->error();
    const QString networkErrorText = reply->errorString();
    const int rttMs = static_cast<int>(m_elapsed.elapsed());

    QObject::disconnect(reply, nullptr, this, nullptr);
    reply->deleteLater();

    if (tooLarge) {
        fail(QStringLiteral("Tunnel probe response exceeds 2 MiB"));
        return;
    }
    if (ProbeHttp::usableStatus(httpStatus) && !ProbeHttp::transportFailed(httpStatus, networkError)) {
        m_running = false;
        cleanup();
        emit finished(rttMs, httpStatus);
        return;
    }

    if (networkError != QNetworkReply::NoError) {
        const QString detail = networkErrorText.trimmed().isEmpty()
                                   ? QStringLiteral("unknown network error")
                                   : networkErrorText.trimmed().left(512);
        fail(QStringLiteral("Proxy request failed: %1").arg(detail));
        return;
    }

    if (httpStatus <= 0) {
        fail(QStringLiteral("Proxy request returned no HTTP status"));
        return;
    }

    fail(QStringLiteral("Proxy request returned invalid HTTP status: %1").arg(httpStatus));
}

void TunnelProbe::fail(const QString &reason)
{
    if (!m_running) {
        return;
    }
    m_running = false;
    cleanup();
    emit failed(reason);
}

void TunnelProbe::abort()
{
    if (!m_running && m_net == nullptr && m_reply == nullptr && m_timeoutTimer == nullptr) {
        return;
    }
    m_running = false;
    ++m_generation;
    cleanup();
}

void TunnelProbe::cleanup()
{
    if (m_timeoutTimer != nullptr) {
        m_timeoutTimer->stop();
        m_timeoutTimer->deleteLater();
        m_timeoutTimer = nullptr;
    }
    if (m_reply != nullptr) {
        QNetworkReply *reply = m_reply;
        m_reply = nullptr;
        QObject::disconnect(reply, nullptr, this, nullptr);
        reply->abort();
        reply->deleteLater();
    }
    if (m_net != nullptr) {
        m_net->deleteLater();
        m_net = nullptr;
    }
}
