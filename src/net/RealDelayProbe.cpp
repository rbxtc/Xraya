#include "RealDelayProbe.h"

#include "ConfigBuilder.h"
#include "JsonStore.h"
#include "Paths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>

namespace {

QString makeProbeConfigPath()
{
    static int counter = 0;
    return Paths::runtimeDir()
           + QStringLiteral("/real-delay-%1-%2.json")
                 .arg(QCoreApplication::applicationPid())
                 .arg(++counter);
}

} // namespace

RealDelayProbe::RealDelayProbe(QObject *parent)
    : QObject(parent)
{
    m_startupTimer = new QTimer(this);
    m_startupTimer->setSingleShot(true);
    connect(m_startupTimer, &QTimer::timeout, this, [this] {
        fail(QStringLiteral("临时内核启动超时（%1 ms 内本地端口未监听）")
                 .arg(kStartupTimeoutMs));
    });

    m_pollTimer = new QTimer(this);
    m_pollTimer->setInterval(120);
    connect(m_pollTimer, &QTimer::timeout, this, &RealDelayProbe::pollPort);
}

RealDelayProbe::~RealDelayProbe()
{
    abort();
}

bool RealDelayProbe::statusIsUsable(int httpStatus)
{
    return httpStatus >= 100 && httpStatus <= 599;
}

void RealDelayProbe::probe(const QString &corePath, const Profile &profile,
                           const QString &testUrl, int timeoutMs)
{
    abort();
    m_done = false;
    m_corePath = corePath.trimmed();
    m_profile = profile;
    m_testUrl = testUrl.trimmed();
    m_timeoutMs = qBound(1000, timeoutMs, 60000);

    if (m_corePath.isEmpty() || !QFileInfo::exists(m_corePath)
        || !QFileInfo(m_corePath).isExecutable()) {
        fail(QStringLiteral("未找到可执行的 Xray 内核，无法进行真代理测速"));
        return;
    }
    const QUrl url(m_testUrl);
    if (!url.isValid()
        || (url.scheme() != QLatin1String("http") && url.scheme() != QLatin1String("https"))) {
        fail(QStringLiteral("测速 URL 无效：%1").arg(m_testUrl));
        return;
    }

    QString portError;
    if (!ConfigBuilder::pickPortPair(23000, 24000, &m_socksPort, &m_httpPort, &portError)) {
        fail(QStringLiteral("无法为测速内核分配本地端口：%1").arg(portError));
        return;
    }

    BuildOptions options;
    options.socksPort = m_socksPort;
    options.httpPort = m_httpPort;
    options.statsEnabled = false;
    options.routingMode = 1;
    options.allowLan = false;
    options.muxEnabled = false;
    options.geoAssetsAvailable = false;

    const BuildResult built = ConfigBuilder::build(m_profile, options);
    if (!built.ok) {
        fail(QStringLiteral("测速配置生成失败：%1 %2").arg(built.errorCode, built.errorDetail));
        return;
    }

    m_configPath = makeProbeConfigPath();
    if (auto saved = JsonStore::writeObject(m_configPath, built.config); !saved) {
        fail(QStringLiteral("测速配置写入失败：%1").arg(saved.error()));
        return;
    }

    m_proc = new QProcess(this);
    m_proc->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_proc, &QProcess::readyRead, this, [this] {
        if (m_proc)
            m_proc->readAll();
    });
    connect(m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (m_done || error == QProcess::Crashed)
            return;
        fail(QStringLiteral("临时内核启动失败：%1")
                 .arg(m_proc ? m_proc->errorString() : QString()));
    });
    connect(m_proc, &QProcess::finished, this,
            [this](int exitCode, QProcess::ExitStatus) {
                if (m_done)
                    return;
                fail(QStringLiteral("临时内核提前退出（退出码 %1），节点可能不可用").arg(exitCode));
            });

    m_proc->start(m_corePath, {QStringLiteral("-c"), m_configPath});
    m_startupTimer->start(kStartupTimeoutMs);
    m_pollTimer->start();
}

void RealDelayProbe::pollPort()
{
    if (m_done || !m_proc || m_proc->state() != QProcess::Running)
        return;
    auto *socket = new QTcpSocket(this);
    m_socket = socket;
    connect(socket, &QTcpSocket::connected, this, [this, socket] {
        socket->abort();
        socket->deleteLater();
        if (m_done || m_reply != nullptr)
            return;
        m_pollTimer->stop();
        sendRequest();
    });
    connect(socket, &QTcpSocket::errorOccurred, this, [socket](QAbstractSocket::SocketError) {
        socket->deleteLater();
    });
    socket->connectToHost(QHostAddress::LocalHost, static_cast<quint16>(m_socksPort));
}

void RealDelayProbe::sendRequest()
{
    if (m_done || m_reply != nullptr)
        return;
    m_startupTimer->stop();

    m_net = new QNetworkAccessManager(this);
    m_net->setProxy(QNetworkProxy(QNetworkProxy::Socks5Proxy, QStringLiteral("127.0.0.1"),
                                  static_cast<quint16>(m_socksPort)));
    m_net->setTransferTimeout(m_timeoutMs);

    QNetworkRequest request{QUrl(m_testUrl)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Xraya/0.1.0"));

    m_elapsed.start();
    m_reply = m_net->get(request);
    connect(m_reply, &QNetworkReply::finished, this, [this] {
        if (m_done)
            return;
        QNetworkReply *reply = m_reply;
        m_reply = nullptr;
        if (!reply)
            return;
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            fail(QStringLiteral("代理请求失败：%1").arg(reply->errorString()));
            return;
        }
        const int status =
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (!statusIsUsable(status)) {
            fail(QStringLiteral("代理请求返回异常 HTTP 状态：%1").arg(status));
            return;
        }
        const int rttMs = static_cast<int>(m_elapsed.elapsed());
        m_done = true;
        cleanup();
        emit finished(rttMs);
    });
}

void RealDelayProbe::fail(const QString &reason)
{
    if (m_done)
        return;
    m_done = true;
    cleanup();
    emit failed(reason);
}

void RealDelayProbe::abort()
{
    if (m_done && m_proc == nullptr && m_reply == nullptr)
        return;
    m_done = true;
    cleanup();
}

void RealDelayProbe::cleanup()
{
    if (m_startupTimer)
        m_startupTimer->stop();
    if (m_pollTimer)
        m_pollTimer->stop();

    if (m_reply) {
        QNetworkReply *reply = m_reply;
        m_reply = nullptr;
        QObject::disconnect(reply, nullptr, this, nullptr);
        reply->abort();
        reply->deleteLater();
    }
    if (m_net) {
        m_net->deleteLater();
        m_net = nullptr;
    }
    if (m_socket) {
        m_socket->abort();
        m_socket->deleteLater();
        m_socket = nullptr;
    }
    if (m_proc) {
        QProcess *process = m_proc;
        m_proc = nullptr;
        QObject::disconnect(process, nullptr, this, nullptr);
        if (process->state() != QProcess::NotRunning) {
            process->terminate();
            if (!process->waitForFinished(1200)) {
                process->kill();
                process->waitForFinished(500);
            }
        }
        process->deleteLater();
    }
    if (!m_configPath.isEmpty()) {
        QFile::remove(m_configPath);
        m_configPath.clear();
    }
}
