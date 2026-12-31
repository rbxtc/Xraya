
#include "SubscriptionFetcher.h"

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>

namespace {

const QString kSubUrl   = QStringLiteral("XE-SUB-URL-001");
const QString kSubNet   = QStringLiteral("XE-SUB-NET-002");
const QString kSubSize  = QStringLiteral("XE-SUB-SIZE-003");
const QString kSubEmpty = QStringLiteral("XE-SUB-EMPTY-005");

} // namespace

SubscriptionFetcher::SubscriptionFetcher(QObject *parent)
    : QObject(parent)
{
}

SubscriptionFetcher::~SubscriptionFetcher()
{
    abort();
}

bool SubscriptionFetcher::isRunning() const
{
    return m_reply != nullptr;
}

void SubscriptionFetcher::fetch(const QUrl &url)
{
    if (m_reply != nullptr) {
        QNetworkReply *old = m_reply;
        m_reply = nullptr;
        old->disconnect(this);
        old->abort();
        old->deleteLater();
    }

    m_buffer.clear();
    m_redirects = 0;
    m_abortedByCaller = false;
    m_finishing = false;
    m_requestedUrl = url;
    m_finalUrl = url;

    Result result;

    const QString scheme = url.scheme().toLower();
    if (!url.isValid() || (scheme != QLatin1String("http") && scheme != QLatin1String("https"))
        || url.host().isEmpty()) {
        result.ok = false;
        result.errorCode = kSubUrl;
        result.errorDetail = QStringLiteral("订阅链接无效：请粘贴 http:// 或 https:// 开头的链接");
        finishWith(result);
        return;
    }

    if (m_net == nullptr) {
        m_net = new QNetworkAccessManager(this);
    }

    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QString::fromLatin1(kUserAgent));
    request.setTransferTimeout(kTimeoutMs);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);

    m_reply = m_net->get(request);

    connect(m_reply, &QNetworkReply::readyRead, this, &SubscriptionFetcher::onReadyRead);
    connect(m_reply, &QNetworkReply::finished, this, &SubscriptionFetcher::onReplyFinished);
}

void SubscriptionFetcher::abort()
{
    if (m_reply == nullptr) {
        return;
    }
    m_abortedByCaller = true;
    m_reply->abort();
}

void SubscriptionFetcher::onReadyRead()
{
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (reply == nullptr || reply != m_reply || m_finishing) {
        return;
    }
    m_buffer.append(reply->readAll());

    if (m_buffer.size() > kMaxBodyBytes) {
        Result result;
        result.ok = false;
        result.errorCode = kSubSize;
        result.errorDetail = QStringLiteral("订阅内容超过 2 MiB 上限，已中止");
        result.httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        result.finalUrl = m_finalUrl;
        m_finishing = true;
        m_reply = nullptr;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
        finishWith(result);
    }
}

void SubscriptionFetcher::onReplyFinished()
{
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (reply == nullptr) {
        return;
    }
    if (reply != m_reply) {
        reply->deleteLater();
        return;
    }
    if (m_finishing) {
        m_reply = nullptr;
        reply->deleteLater();
        return;
    }

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

    if (status >= 300 && status < 400) {
        const QByteArray location = reply->rawHeader("Location");
        if (!location.isEmpty()) {
            ++m_redirects;
            if (m_redirects > kMaxRedirects) {
                Result result;
                result.ok = false;
                result.errorCode = kSubNet;
                result.errorDetail = QStringLiteral("订阅拉取失败：重定向超过 %1 跳")
                                         .arg(kMaxRedirects);
                result.httpStatus = status;
                m_reply = nullptr;
                reply->deleteLater();
                finishWith(result);
                return;
            }

            const QUrl next = m_finalUrl.resolved(QUrl(QString::fromUtf8(location)));
            m_reply = nullptr;
            reply->deleteLater();

            QNetworkRequest request(next);
            request.setHeader(QNetworkRequest::UserAgentHeader,
                              QString::fromLatin1(kUserAgent));
            request.setTransferTimeout(kTimeoutMs);
            request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                                 QNetworkRequest::ManualRedirectPolicy);
            m_finalUrl = next;
            m_reply = m_net->get(request);
            connect(m_reply, &QNetworkReply::readyRead, this, &SubscriptionFetcher::onReadyRead);
            connect(m_reply, &QNetworkReply::finished, this, &SubscriptionFetcher::onReplyFinished);
            return;
        }
    }

    const QNetworkReply::NetworkError error = reply->error();
    if (error != QNetworkReply::NoError) {
        Result result;
        result.ok = false;
        result.httpStatus = status;
        result.finalUrl = m_finalUrl;

        if (m_abortedByCaller) {
            result.errorCode = QString();
            result.errorDetail = QStringLiteral("已取消");
        } else if (error == QNetworkReply::TimeoutError
                   || error == QNetworkReply::OperationCanceledError) {
            result.errorCode = kSubNet;
            result.errorDetail = QStringLiteral("订阅拉取失败：超时（15s）");
        } else if (error == QNetworkReply::HostNotFoundError) {
            result.errorCode = kSubNet;
            result.errorDetail = QStringLiteral("订阅拉取失败：DNS 解析失败（域名找不到）");
        } else {
            result.errorCode = kSubNet;
            result.errorDetail = QStringLiteral("订阅拉取失败：%1").arg(reply->errorString());
        }
        reply->deleteLater();
        m_reply = nullptr;
        finishWith(result);
        return;
    }

    if (status < 200 || status >= 300) {
        Result result;
        result.ok = false;
        result.errorCode = kSubNet;
        result.errorDetail = QStringLiteral("订阅拉取失败：HTTP %1").arg(status);
        result.httpStatus = status;
        result.finalUrl = m_finalUrl;
        reply->deleteLater();
        m_reply = nullptr;
        finishWith(result);
        return;
    }

    m_buffer.append(reply->readAll());
    reply->deleteLater();
    m_reply = nullptr;

    Result result;
    result.ok = true;
    result.httpStatus = status;
    result.finalUrl = m_finalUrl;
    result.body = m_buffer;

    if (m_buffer.isEmpty()) {
        result.ok = false;
        result.errorCode = kSubEmpty;
        result.errorDetail = QStringLiteral("订阅内容为空（服务器返回 0 字节）");
        result.body.clear();
    } else if (m_buffer.size() > kMaxBodyBytes) {
        result.ok = false;
        result.errorCode = kSubSize;
        result.errorDetail = QStringLiteral("订阅内容超过 2 MiB 上限，已中止");
        result.body.clear();
    }

    finishWith(result);
}

void SubscriptionFetcher::finishWith(const Result &result)
{
    m_finishing = true;
    emit finished(result);
}
