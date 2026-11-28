//
// SubscriptionFetcher.cpp —— 订阅拉取实现（SPEC R2）
//
// 一次 fetch 的完整生命周期：
//   fetch(url) → startRequest(url)
//     → readyRead           累加响应体（每块都查 2 MiB 上限）
//     → finished
//         ├ 3xx + Location  自己数跳数（手动跟随，见 m_redirects）
//         ├ 网络错误        超时 / DNS / 取消 / 其它 → XE-SUB-NET-002
//         ├ 非 2xx          → XE-SUB-NET-002（文案带状态码）
//         └ 2xx             体为空 → XE-SUB-EMPTY-005，否则 ok=true
//
// 为什么自己跟随重定向，而不是用 QNetworkRequest::NoLessSafeRedirectPolicy：
//   Qt 的自动跟随**数不到跳数**（没有回调告诉我们跟了几跳），而 SPEC R2 要求
//   "最多 5 跳，超出按 XE-SUB-NET-002"。机场常用 3~4 跳做线路选择，
//   但不是没有拿重定向做环的情况 —— 手动跟随才能给出确定性行为与明确错误码。
//

#include "SubscriptionFetcher.h"

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>

namespace {

// SPEC 词表（值必须逐字一致）
const QString kSubUrl   = QStringLiteral("XE-SUB-URL-001");
const QString kSubNet   = QStringLiteral("XE-SUB-NET-002");
const QString kSubSize  = QStringLiteral("XE-SUB-SIZE-003");
const QString kSubEmpty = QStringLiteral("XE-SUB-EMPTY-005");

} // namespace

SubscriptionFetcher::SubscriptionFetcher(QObject *parent)
    : QObject(parent)
{
}

SubscriptionFetcher::~SubscriptionFetcher() = default;

bool SubscriptionFetcher::isRunning() const
{
    return m_reply != nullptr;
}

void SubscriptionFetcher::fetch(const QUrl &url)
{
    // 重复调用：上一次请求作废（"最后一次意图为准"）
    if (m_reply != nullptr) {
        abort();
    }

    m_buffer.clear();
    m_redirects = 0;
    m_abortedByCaller = false;
    m_finishing = false;
    m_requestedUrl = url;
    m_finalUrl = url;

    Result result;

    // —— 入口校验（SPEC R1）：只允许 http / https ——
    // 空串与 ftp://、file:// 都归 URL-001；**不**去猜用户是不是贴错了协议，
    // 猜错的表现是"去 PATH 里找文件"，比明确报错危险得多。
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
    // 15s：从"发出请求"到"收到完整响应"的整体上限（SPEC R2）。
    // 它同时兜住两类卡死：连接建立不了、以及连上了但服务器一直不回数据。
    request.setTransferTimeout(kTimeoutMs);
    // 手动跟随：跳数要自己数（见文件头）
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);

    m_reply = m_net->get(request);

    // readyRead 而不是"只等 finished"：体积超限必须在**下载过程中**发现并中止，
    // 否则 2 MiB 上限形同虚设（真的等 200 MB 落进内存就没救了）。
    connect(m_reply, &QNetworkReply::readyRead, this, &SubscriptionFetcher::onReadyRead);
    connect(m_reply, &QNetworkReply::finished, this, &SubscriptionFetcher::onReplyFinished);
}

void SubscriptionFetcher::abort()
{
    if (m_reply == nullptr) {
        return;
    }
    m_abortedByCaller = true;
    // abort() 之后 Qt 仍会发 finished；onReplyFinished 会把它收尾成一条
    // ok=false 的结果（errorCode 留空，由调用方决定是否提示）。
    m_reply->abort();
}

void SubscriptionFetcher::onReadyRead()
{
    if (m_reply == nullptr || m_finishing) {
        return;
    }
    m_buffer.append(m_reply->readAll());

    if (m_buffer.size() > kMaxBodyBytes) {
        Result result;
        result.ok = false;
        result.errorCode = kSubSize;
        result.errorDetail = QStringLiteral("订阅内容超过 2 MiB 上限，已中止");
        result.httpStatus = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        result.finalUrl = m_finalUrl;
        // 先置 m_finishing 再 abort：abort 同步触发的 finished 会被这里挡掉，
        // 保证调用方只收到"超体积"这一条结果。
        m_finishing = true;
        m_reply->abort();
        finishWith(result);
    }
}

void SubscriptionFetcher::onReplyFinished()
{
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (reply == nullptr) {
        return;
    }
    if (m_finishing) {
        // 已经在 readyRead / 重定向分支里收过尾（abort 引发的二次 finished）
        reply->deleteLater();
        return;
    }

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

    // —— ① 重定向：自己跟随，自己数跳数 ——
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
                reply->deleteLater();
                m_reply = nullptr;
                finishWith(result);
                return;
            }

            // Location 允许是相对路径（RFC 7231），必须相对**当前**地址解析，
            // 相对最初地址解析会把 "/sub2" 拼到错误的 host 上。
            const QUrl next = m_finalUrl.resolved(QUrl(QString::fromUtf8(location)));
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
        // 3xx 但没给 Location：按非 2xx 处理（下面统一报 HTTP <code>）
    }

    // —— ② 网络层错误 ——
    const QNetworkReply::NetworkError error = reply->error();
    if (error != QNetworkReply::NoError) {
        Result result;
        result.ok = false;
        result.httpStatus = status;
        result.finalUrl = m_finalUrl;

        if (m_abortedByCaller) {
            // 用户主动取消：不是"错误"，不打拒绝码（调用方据此决定静默）。
            result.errorCode = QString();
            result.errorDetail = QStringLiteral("已取消");
        } else if (error == QNetworkReply::TimeoutError
                   || error == QNetworkReply::OperationCanceledError) {
            // 【易混】transferTimeout 到期时 Qt 报的是 OperationCanceledError 而不是
            // TimeoutError —— 实测 2026-11-28。两者合并成一句"超时（15s）"，
            // 否则用户会看到"操作已取消"，误以为是自己点了取消。
            result.errorCode = kSubNet;
            result.errorDetail = QStringLiteral("订阅拉取失败：超时（15s）");
        } else if (error == QNetworkReply::HostNotFoundError) {
            result.errorCode = kSubNet;
            result.errorDetail = QStringLiteral("订阅拉取失败：DNS 解析失败（域名找不到）");
        } else {
            result.errorCode = kSubNet;
            // errorString() 是 Qt 的英文原文（如 "Connection refused"），
            // 保留它 + 中文前缀：只写中文会丢掉排障最关键的细节。
            result.errorDetail = QStringLiteral("订阅拉取失败：%1").arg(reply->errorString());
        }
        reply->deleteLater();
        m_reply = nullptr;
        finishWith(result);
        return;
    }

    // —— ③ 非 2xx ——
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

    // —— ④ 收尾：把剩余字节读干净（readyRead 可能漏最后一次）——
    m_buffer.append(reply->readAll());
    reply->deleteLater();
    m_reply = nullptr;

    Result result;
    result.ok = true;
    result.httpStatus = status;
    result.finalUrl = m_finalUrl;
    result.body = m_buffer;

    if (m_buffer.isEmpty()) {
        // 空响应体：不算"拉取成功"。归 EMPTY-005（与解码器对空内容的判定同一码），
        // 因为"服务器返回 0 字节"在用户视角就是"这个订阅没有内容"。
        result.ok = false;
        result.errorCode = kSubEmpty;
        result.errorDetail = QStringLiteral("订阅内容为空（服务器返回 0 字节）");
        result.body.clear();
    } else if (m_buffer.size() > kMaxBodyBytes) {
        // 兜底：理论上 readyRead 已经拦了，但"一次性小到刚好越过上限"的响应
        // 可能一次 readyRead 都没触发就 finished 了。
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
