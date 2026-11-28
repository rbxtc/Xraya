#pragma once
//
// SubscriptionFetcher.h —— 订阅正文的网络拉取（SPEC R2；订阅管道第二道闸门）
//
// 职责边界（刻意画得很窄）：
//   · 只负责"把一个 URL 变成一段字节 + 一个明确的失败原因"；
//   · **不认识** base64，不解析节点，不碰 ProfileStore，不弹 UI；
//   · 解析交给 SubscriptionDecoder / UriParser，落库交给 MainWindow → ProfileStore。
//
// 为什么单独抽出来，而不是继续用 MainWindow 里的裸 QNetworkAccessManager：
//   原来的写法把五条护栏（超时 / 上限 / 重定向 / UA / 空体）全散在 UI 槽函数里，
//   任何一处漏写都只表现为"用户说导不进来"。抽成类之后这几条能在单测里
//   逐条断言（见 tests/unit/test_subscription_decoder.cpp 里对常量的约束）。
//
// 【已实测 2026-11-28】真实机场订阅：HTTP 200 / 114092 字节 / base64。
//   2 MiB 上限对它绰绰有余，但它存在的意义是防恶意与防误配（有人贴了个
//   200 MB 的混淆列表进来，不该让 GUI 卡死）。
//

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
    // 结果。**无论成功失败都会 emit finished(Result)**，调用方不需要另接 error 信号
    // （两个信号一定会有一路缺失的坑，本工程在 XrayProcess 那边已经踩过）。
    struct Result {
        bool     ok = false;
        QByteArray body;        // 原始响应体（**未解码**，交给 SubscriptionDecoder）
        QString  errorCode;     // XE-SUB-URL-001 / XE-SUB-NET-002 / XE-SUB-SIZE-003
        QString  errorDetail;   // 中文可读原因（如 "超时（15s）"、"HTTP 404"）
        int      httpStatus = 0;
        QUrl     finalUrl;      // 302 之后的最终地址（失败时可能是最后一个跳到一半的地址）
    };

    explicit SubscriptionFetcher(QObject *parent = nullptr);
    ~SubscriptionFetcher() override;

    // —— 护栏常量（SPEC R2 逐字；改动必须同步改 SPEC，不许就地调）——
    static constexpr int kTimeoutMs        = 15000;              // 15s
    static constexpr qint64 kMaxBodyBytes  = 2 * 1024 * 1024;    // 2 MiB
    static constexpr int kMaxRedirects     = 5;                  // 最多 5 跳
    static constexpr const char *kUserAgent = "Xraya/0.1.0";

    // 发起一次 GET。**异步**：函数立刻返回，结果通过 finished 送达。
    //
    // 重复调用会先中止上一次请求（"最后一次意图为准"）：
    //   用户连点两次「导入」时，晚到的那份响应把界面刷成旧订阅的内容，
    //   是比"什么都不发生"更糟的结果。
    void fetch(const QUrl &url);

    // 主动中止。已发出的请求会被 abort，随后仍会 emit finished(ok=false)。
    // 中止不视为"用户可见的错误"，errorCode 留空由调用方决定怎么处理。
    void abort();

    bool isRunning() const;

signals:
    void finished(const SubscriptionFetcher::Result &result);

private:
    // 一轮请求的收尾（只允许走一次，见 .cpp 里的 m_finishedEmitted）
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
    // 体积超限 / 重定向超限这两种失败是在**信号回调链**里判定的，
    // 判完必须主动 abort()，而 QNetworkReply 随后还会再发一次 finished。
    // 用这个标志保证 finished(Result) 只 emit 一次 —— 否则调用方会收到
    // "先失败后成功"两条结果，进而重复落库。
    bool                   m_finishing = false;
};
