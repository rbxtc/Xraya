#include "SubscriptionFetcher.h"

#include "test_registry.h"

#include <QEventLoop>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QtTest>

namespace {

class LocalHttpServer : public QObject
{
public:
    explicit LocalHttpServer(QObject *parent = nullptr)
        : QObject(parent)
    {
        connect(&m_server, &QTcpServer::newConnection, this, [this]() {
            while (m_server.hasPendingConnections()) {
                QTcpSocket *socket = m_server.nextPendingConnection();
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket]() {
                    const QByteArray request = socket->readAll();
                    if (!request.contains("\r\n\r\n"))
                        return;
                    QByteArray body = m_body;
                    QByteArray header =
                        "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n"
                        "Connection: close\r\nContent-Length: "
                        + QByteArray::number(body.size()) + "\r\n\r\n";
                    socket->write(header + body);
                    socket->flush();
                    socket->disconnectFromHost();
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }

    bool listen()
    {
        return m_server.listen(QHostAddress::LocalHost, 0);
    }

    quint16 port() const { return m_server.serverPort(); }
    QUrl url(const QString &path = QStringLiteral("/sub")) const
    {
        return QUrl(QStringLiteral("http://127.0.0.1:%1%2").arg(port()).arg(path));
    }
    void setBody(const QByteArray &body) { m_body = body; }

private:
    QTcpServer m_server;
    QByteArray m_body;
};

SubscriptionFetcher::Result fetchOnce(SubscriptionFetcher &fetcher, const QUrl &url)
{
    SubscriptionFetcher::Result captured;
    QEventLoop loop;
    QObject::connect(&fetcher, &SubscriptionFetcher::finished, &loop,
                     [&](const SubscriptionFetcher::Result &result) {
                         captured = result;
                         loop.quit();
                     });
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    fetcher.fetch(url);
    loop.exec();
    return captured;
}

} // namespace

class SubscriptionFetcherTest : public QObject
{
    Q_OBJECT

private slots:
    void oversizedResponseCanBeFetchedAgain();
};

void SubscriptionFetcherTest::oversizedResponseCanBeFetchedAgain()
{
    LocalHttpServer server;
    QVERIFY(server.listen());
    server.setBody(QByteArray(SubscriptionFetcher::kMaxBodyBytes + 4096, 'A'));

    SubscriptionFetcher fetcher;
    const SubscriptionFetcher::Result oversized = fetchOnce(fetcher, server.url());
    QVERIFY(!oversized.ok);
    QCOMPARE(oversized.errorCode, QStringLiteral("XE-SUB-SIZE-003"));
    QVERIFY(!fetcher.isRunning());

    server.setBody(QByteArrayLiteral("dmxlc3M6Ly9leGFtcGxlLmNvbTo0NDM="));
    const SubscriptionFetcher::Result retried = fetchOnce(fetcher, server.url());
    QVERIFY2(retried.ok, qPrintable(retried.errorDetail));
    QVERIFY(!retried.body.isEmpty());
    QVERIFY(!fetcher.isRunning());
}

XRAYA_REGISTER_TEST(SubscriptionFetcherTest)

#include "test_subscription_fetcher.moc"
