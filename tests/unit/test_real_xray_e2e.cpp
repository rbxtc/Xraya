#include "AppLog.h"
#include "ConnectionController.h"
#include "Paths.h"
#include "Profile.h"
#include "RealDelayProbe.h"
#include "RoutingRule.h"
#include <QScopeGuard>
#include "Settings.h"

#include "test_registry.h"
#include "test_support.h"

#include <QtTest>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>

#include <array>
#include <functional>
#include <memory>

namespace {

constexpr char kTestUuid[] = "11111111-2222-3333-4444-555555555555";
constexpr char kUpstreamMarker[] = "REAL_XRAY_E2E_UPSTREAM_OK";
constexpr int kOversizedResponseBytes = 3 * 1024 * 1024;

class ScopedDataRoot
{
public:
    ScopedDataRoot()
    {
        Paths::setOverrideRoot(m_dir.path());
        AppLog::instance().setFileLoggingEnabled(false);
        AppLog::instance().clear();
        Settings::instance().resetToDefaults();
    }

    ~ScopedDataRoot()
    {
        Settings::instance().resetToDefaults();
        Paths::setOverrideRoot(QString());
        AppLog::instance().setFileLoggingEnabled(true);
    }

    bool isValid() const { return m_dir.isValid(); }

private:
    QTemporaryDir m_dir;
};

class MockHttpUpstream : public QObject
{
public:
    enum class Mode { Normal, Oversized, HoldOpen, Forbidden, Truncated, TruncatedForbidden };

    explicit MockHttpUpstream(Mode mode = Mode::Normal, QObject *parent = nullptr)
        : QObject(parent)
        , m_mode(mode)
    {
        QObject::connect(&m_server, &QTcpServer::newConnection, this,
                         [this]() { acceptPending(); });
    }

    ~MockHttpUpstream() override
    {
        const QList<QTcpSocket *> sockets =
            m_server.findChildren<QTcpSocket *>(QString(), Qt::FindDirectChildrenOnly);
        for (QTcpSocket *socket : sockets)
            QObject::disconnect(socket, nullptr, this, nullptr);
    }

    bool listen()
    {
        return m_server.listen(QHostAddress::LocalHost, 0);
    }

    quint16 port() const { return m_server.serverPort(); }
    int requestCount() const { return m_requestCount; }

private:
    void acceptPending()
    {
        while (m_server.hasPendingConnections()) {
            QTcpSocket *socket = m_server.nextPendingConnection();
            m_buffers.insert(socket, QByteArray());
            QObject::connect(socket, &QTcpSocket::readyRead, this,
                             [this, socket]() { onReadyRead(socket); });
            QObject::connect(socket, &QTcpSocket::disconnected, this, [this, socket]() {
                m_buffers.remove(socket);
                socket->deleteLater();
            });
        }
    }

    void onReadyRead(QTcpSocket *socket)
    {
        QByteArray &buffer = m_buffers[socket];
        buffer.append(socket->readAll());
        if (!buffer.contains("\r\n\r\n"))
            return;

        buffer.clear();
        ++m_requestCount;
        if (m_mode == Mode::HoldOpen)
            return;

        const QByteArray body = m_mode == Mode::Oversized
                                    ? QByteArray(kOversizedResponseBytes, 'x')
                                    : QByteArray(kUpstreamMarker);
        const bool forbidden = m_mode == Mode::Forbidden || m_mode == Mode::TruncatedForbidden;
        const bool truncated = m_mode == Mode::Truncated || m_mode == Mode::TruncatedForbidden;
        const QByteArray status = forbidden ? "HTTP/1.1 403 Forbidden\r\n" : "HTTP/1.1 200 OK\r\n";
        const auto declared = body.size() + (truncated ? 16 : 0);
        const QByteArray response = status +
            "Content-Type: text/plain\r\n"
            "Content-Length: " + QByteArray::number(declared) + "\r\n"
            "Connection: close\r\n"
            "\r\n"
            + body;
        socket->write(response);
        socket->flush();
        socket->disconnectFromHost();
    }

    Mode m_mode = Mode::Normal;
    int m_requestCount = 0;
    QTcpServer m_server;
    QHash<QTcpSocket *, QByteArray> m_buffers;
};

bool waitForListening(quint16 port, int timeoutMs = 8000)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        QTcpSocket socket;
        socket.connectToHost(QHostAddress::LocalHost, port);
        QElapsedTimer attempt;
        attempt.start();
        while (socket.state() != QAbstractSocket::ConnectedState
               && socket.state() != QAbstractSocket::UnconnectedState
               && attempt.elapsed() < 150) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        }
        if (socket.state() == QAbstractSocket::ConnectedState) {
            socket.abort();
            return true;
        }
        socket.abort();
        QThread::msleep(50);
    }
    return false;
}

QByteArray readUntilMarker(QTcpSocket &socket, const QByteArray &marker, int timeoutMs)
{
    QByteArray response;
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        if (socket.bytesAvailable() > 0)
            response.append(socket.readAll());
        if (response.contains(marker))
            return response;
        if (socket.state() == QAbstractSocket::UnconnectedState)
            break;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    }
    response.append(socket.readAll());
    return response;
}

bool socksHttpGet(quint16 proxyPort, quint16 targetPort, const QByteArray &request,
                  QByteArray *response, QString *error)
{
    QTcpSocket socket;
    socket.connectToHost(QHostAddress::LocalHost, proxyPort);
    QElapsedTimer connectTimer;
    connectTimer.start();
    while (socket.state() != QAbstractSocket::ConnectedState
           && socket.state() != QAbstractSocket::UnconnectedState
           && connectTimer.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    if (socket.state() != QAbstractSocket::ConnectedState) {
        *error = QStringLiteral("SOCKS5 connect failed: %1").arg(socket.errorString());
        return false;
    }

    socket.write(QByteArray::fromHex("050100"));
    socket.flush();
        QByteArray greeting;
        QElapsedTimer greetingTimer;
        greetingTimer.start();
        while (greeting.size() < 2 && greetingTimer.elapsed() < 5000) {
            if (socket.bytesAvailable() > 0)
                greeting.append(socket.readAll());
            if (greeting.size() < 2)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        }
    if (greeting != QByteArray::fromHex("0500")) {
            *error = QStringLiteral("SOCKS5 greeting was rejected: %1")
                         .arg(QString::fromLatin1(greeting.toHex()));
        return false;
    }

    QByteArray connectRequest;
    connectRequest.append(char(0x05));
    connectRequest.append(char(0x01));
    connectRequest.append(char(0x00));
    connectRequest.append(char(0x01));
    connectRequest.append(QByteArray::fromHex("7f000001"));
    connectRequest.append(char((targetPort >> 8) & 0xff));
    connectRequest.append(char(targetPort & 0xff));
    socket.write(connectRequest);
    socket.flush();

    QByteArray reply;
    QElapsedTimer timer;
    timer.start();
    while (reply.size() < 10 && timer.elapsed() < 5000) {
        if (socket.bytesAvailable() > 0)
            reply.append(socket.readAll());
        if (reply.size() < 10)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    if (reply.size() < 2 || reply.at(0) != char(0x05) || reply.at(1) != char(0x00)) {
        *error = QStringLiteral("SOCKS5 connect was rejected: %1")
                     .arg(QString::fromLatin1(reply.toHex()));
        return false;
    }

    socket.write(request);
    socket.flush();
    *response = readUntilMarker(socket, QByteArray(kUpstreamMarker), 8000);
    if (!response->contains(kUpstreamMarker)) {
        *error = QStringLiteral("SOCKS5 response did not contain the upstream marker; "
                                "bytes=%1 response=%2")
                     .arg(response->size())
                     .arg(QString::fromUtf8(*response));
        return false;
    }
    return true;
}

bool httpProxyGet(quint16 proxyPort, quint16 targetPort, QByteArray *response, QString *error)
{
    QTcpSocket socket;
    socket.connectToHost(QHostAddress::LocalHost, proxyPort);
    QElapsedTimer connectTimer;
    connectTimer.start();
    while (socket.state() != QAbstractSocket::ConnectedState
           && socket.state() != QAbstractSocket::UnconnectedState
           && connectTimer.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    if (socket.state() != QAbstractSocket::ConnectedState) {
        *error = QStringLiteral("HTTP proxy connect failed: %1").arg(socket.errorString());
        return false;
    }

    const QByteArray request =
        "GET http://127.0.0.1:" + QByteArray::number(targetPort)
        + "/probe-http HTTP/1.1\r\n"
          "Host: 127.0.0.1:"
        + QByteArray::number(targetPort)
        + "\r\nConnection: close\r\n\r\n";
    socket.write(request);
    socket.flush();
    *response = readUntilMarker(socket, QByteArray(kUpstreamMarker), 8000);
    if (!response->contains(kUpstreamMarker)) {
        *error = QStringLiteral("HTTP proxy response did not contain the upstream marker");
        return false;
    }
    return true;
}

void stopProcess(QProcess &process)
{
    if (process.state() == QProcess::NotRunning)
        return;
    process.terminate();
    if (!process.waitForFinished(3000)) {
        process.kill();
        process.waitForFinished(3000);
    }
}

struct ProcessStopGuard
{
    explicit ProcessStopGuard(QProcess *process)
        : process(process)
    {
    }

    ~ProcessStopGuard()
    {
        if (process != nullptr)
            stopProcess(*process);
    }

    ProcessStopGuard(const ProcessStopGuard &) = delete;
    ProcessStopGuard &operator=(const ProcessStopGuard &) = delete;

    QProcess *process;
};

QJsonObject makeServerConfig(int port)
{
    QJsonObject settings;
    settings.insert(QStringLiteral("clients"),
                    QJsonArray{QJsonObject{
                        { QStringLiteral("id"), QString::fromLatin1(kTestUuid) } }});
    settings.insert(QStringLiteral("decryption"), QStringLiteral("none"));

    QJsonObject xhttp;
    xhttp.insert(QStringLiteral("path"), QStringLiteral("/team"));
    xhttp.insert(QStringLiteral("mode"), QStringLiteral("auto"));
    QJsonObject stream;
    stream.insert(QStringLiteral("network"), QStringLiteral("xhttp"));
    stream.insert(QStringLiteral("security"), QStringLiteral("none"));
    stream.insert(QStringLiteral("xhttpSettings"), xhttp);

    QJsonObject inbound;
    inbound.insert(QStringLiteral("tag"), QStringLiteral("vless-in"));
    inbound.insert(QStringLiteral("listen"), QStringLiteral("127.0.0.1"));
    inbound.insert(QStringLiteral("port"), port);
    inbound.insert(QStringLiteral("protocol"), QStringLiteral("vless"));
    inbound.insert(QStringLiteral("settings"), settings);
    inbound.insert(QStringLiteral("streamSettings"), stream);

    QJsonObject directSettings;
    directSettings.insert(QStringLiteral("finalRules"),
                          QJsonArray{QJsonObject{{ QStringLiteral("action"),
                                                   QStringLiteral("allow") }}});
    QJsonObject direct;
    direct.insert(QStringLiteral("tag"), QStringLiteral("direct"));
    direct.insert(QStringLiteral("protocol"), QStringLiteral("freedom"));
    direct.insert(QStringLiteral("settings"), directSettings);

    QJsonObject log;
    log.insert(QStringLiteral("loglevel"), QStringLiteral("warning"));

    QJsonObject config;
    config.insert(QStringLiteral("log"), log);
    config.insert(QStringLiteral("inbounds"), QJsonArray{inbound});
    config.insert(QStringLiteral("outbounds"), QJsonArray{direct});
    return config;
}

bool writeServerConfig(const QString &path, int port)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    const QByteArray payload = QJsonDocument(makeServerConfig(port)).toJson();
    return file.write(payload) == payload.size();
}

bool startRealXrayServer(QProcess &server, const QString &configPath, quint16 port,
                         QString *error)
{
    server.setProcessChannelMode(QProcess::MergedChannels);
    server.start(XrayaTestSupport::xrayBinary(),
                 {QStringLiteral("run"), QStringLiteral("-c"), configPath});
    if (!server.waitForStarted(5000)) {
        if (error != nullptr)
            *error = server.errorString();
        return false;
    }
    if (!waitForListening(port)) {
        if (error != nullptr)
            *error = QString::fromUtf8(server.readAll());
        return false;
    }
    return true;
}

Profile makeClientProfile(int serverPort)
{
    Profile profile;
    profile.id = QString::fromLatin1(kTestUuid);
    profile.subscriptionId = QStringLiteral("test-sub");
    profile.name = QStringLiteral("real-xray-e2e");
    profile.protocol = Protocol::Vless;
    profile.server = QStringLiteral("127.0.0.1");
    profile.port = serverPort;
    profile.credentialId = QString::fromLatin1(kTestUuid);
    profile.transport = Transport::Xhttp;
    profile.security = Security::None;
    profile.xhttpMode = QStringLiteral("auto");
    profile.xhttpPath = QStringLiteral("/team");
    profile.supported = true;
    return profile;
}

quint16 freeLocalPort()
{
    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0))
        return 0;
    const quint16 port = server.serverPort();
    server.close();
    return port;
}

bool stateHistoryContains(const QSignalSpy &spy, ConnectionController::State state)
{
    for (const QList<QVariant> &args : spy) {
        if (args.at(0).toInt() == static_cast<int>(state))
            return true;
    }
    return false;
}

QString joinedLogLines(const QSignalSpy &spy)
{
    QStringList lines;
    for (const QList<QVariant> &args : spy)
        lines << args.at(0).toString();
    return lines.join(QLatin1Char('\n'));
}

QStringList runtimeDelayConfigs()
{
    const QDir runtimeDir(Paths::runtimeDir());
    return runtimeDir.entryList({QStringLiteral("real-delay-*.json")}, QDir::Files);
}

QStringList processesUsingPath(const QString &needle)
{
    QStringList matches;
#ifdef Q_OS_LINUX
    if (needle.isEmpty())
        return matches;
    const QByteArray target = needle.toUtf8();
    const QDir procRoot(QStringLiteral("/proc"));
    const QStringList entries = procRoot.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &entry : entries) {
        bool numeric = false;
        (void)entry.toInt(&numeric);
        if (!numeric)
            continue;
        QFile cmdline(QStringLiteral("/proc/%1/cmdline").arg(entry));
        if (!cmdline.open(QIODevice::ReadOnly))
            continue;
        if (cmdline.readAll().contains(target))
            matches.append(entry);
    }
#else
    Q_UNUSED(needle)
#endif
    return matches;
}

bool waitUntil(const std::function<bool()> &predicate, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        if (predicate())
            return true;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
        QThread::msleep(20);
    }
    return predicate();
}

} // namespace

class RealXrayE2ETest : public QObject
{
    Q_OBJECT

private slots:
    void healthCheckIgnoresTrafficRules_data()
    {
        QTest::addColumn<int>("mode");
        QTest::addColumn<bool>("reachable");
        QTest::addColumn<bool>("block");
        QTest::addColumn<bool>("expected");
        QTest::newRow("rules-dead-private") << 0 << false << false << false;
        QTest::newRow("custom-dead-direct") << 3 << false << false << false;
        QTest::newRow("custom-live-direct") << 3 << true << false << true;
        QTest::newRow("custom-live-block") << 3 << true << true << true;
        QTest::newRow("proxy-dead") << 1 << false << false << false;
        QTest::newRow("global-direct") << 2 << false << true << true;
    }

    void healthCheckIgnoresTrafficRules()
    {
        QFETCH(int, mode);
        QFETCH(bool, reachable);
        QFETCH(bool, block);
        QFETCH(bool, expected);
        if (!QFileInfo::exists(XrayaTestSupport::xrayBinary()))
            QSKIP("The real Xray core is unavailable");
        ScopedDataRoot root;
        QVERIFY(root.isValid());
        MockHttpUpstream upstream;
        QVERIFY(upstream.listen());
        const quint16 port = freeLocalPort();
        QVERIFY(port);
        QProcess server;
        ProcessStopGuard guard(&server);
        if (reachable) {
            const QString path = Paths::dataDir() + QStringLiteral("/server.json");
            QVERIFY(writeServerConfig(path, port));
            QString error;
            QVERIFY2(startRealXrayServer(server, path, port, &error), qPrintable(error));
        }
        auto &rules = RoutingRuleStore::shared();
        const auto previous = rules.rules();
        const auto restore = qScopeGuard([&] { rules.replaceAll(previous); });
        RoutingRule rule;
        rule.kind = RoutingRuleKind::Port;
        rule.value = QString::number(upstream.port());
        rule.target = block ? RoutingRuleTarget::Block : RoutingRuleTarget::Direct;
        QVERIFY(rules.replaceAll({rule}));
        auto &settings = Settings::instance();
        settings.setCorePath(XrayaTestSupport::xrayBinary());
        settings.setRoutingMode(mode);
        settings.setDnsEnabled(false);
        settings.setRealDelayUrl(QStringLiteral("http://127.0.0.1:%1/health").arg(upstream.port()));
        settings.setRealDelayTimeoutMs(3000);
        using State = ConnectionController::State;
        ConnectionController controller;
        QSignalSpy transitions(&controller, &ConnectionController::stateChanged);
        controller.connect(makeClientProfile(port), settings);
        QTRY_VERIFY_WITH_TIMEOUT(controller.state() == State::Connected
                                 || controller.state() == State::Failed, 10000);
        QCOMPARE(stateHistoryContains(transitions, State::Connected), expected);
        QCOMPARE(controller.state(), expected ? State::Connected : State::Failed);
        if (!expected) {
            QCOMPARE(upstream.requestCount(), 0);
            QCOMPARE(controller.lastErrorCode(), QStringLiteral("XE-CONN-TUNNEL-034"));
            return;
        }
        QVERIFY(upstream.requestCount() > 0);
        QVERIFY(controller.processId() > 0);
        const int before = upstream.requestCount();
        QByteArray response;
        QString error;
        const bool ok = httpProxyGet(controller.httpPort(), upstream.port(), &response, &error);
        if (block && mode == 3) {
            QVERIFY(!response.contains(kUpstreamMarker));
            QCOMPARE(upstream.requestCount(), before);
        } else {
            QVERIFY2(ok, qPrintable(error));
            QVERIFY(response.contains(kUpstreamMarker));
            QVERIFY(upstream.requestCount() > before);
        }
        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), State::Disconnected, 5000);
    }

    void healthCheckRequiresCompleteResponse_data()
    {
        QTest::addColumn<int>("mode");
        QTest::addColumn<bool>("expected");
        using Mode = MockHttpUpstream::Mode;
        QTest::newRow("complete-forbidden") << int(Mode::Forbidden) << true;
        QTest::newRow("truncated") << int(Mode::Truncated) << false;
        QTest::newRow("truncated-forbidden") << int(Mode::TruncatedForbidden) << false;
        QTest::newRow("oversized") << int(Mode::Oversized) << false;
    }

    void healthCheckRequiresCompleteResponse()
    {
        QFETCH(int, mode);
        QFETCH(bool, expected);
        if (!QFileInfo::exists(XrayaTestSupport::xrayBinary()))
            QSKIP("The real Xray core is unavailable");
        ScopedDataRoot root;
        QVERIFY(root.isValid());
        MockHttpUpstream upstream(static_cast<MockHttpUpstream::Mode>(mode));
        QVERIFY(upstream.listen());
        const quint16 port = freeLocalPort();
        QVERIFY(port);
        const QString path = Paths::dataDir() + QStringLiteral("/server.json");
        QVERIFY(writeServerConfig(path, port));
        QProcess server;
        ProcessStopGuard guard(&server);
        QString error;
        QVERIFY2(startRealXrayServer(server, path, port, &error), qPrintable(error));
        auto &settings = Settings::instance();
        settings.setCorePath(XrayaTestSupport::xrayBinary());
        settings.setRoutingMode(1);
        settings.setDnsEnabled(false);
        settings.setRealDelayUrl(QStringLiteral("http://127.0.0.1:%1/health").arg(upstream.port()));
        settings.setRealDelayTimeoutMs(3000);
        using State = ConnectionController::State;
        ConnectionController controller;
        QSignalSpy transitions(&controller, &ConnectionController::stateChanged);
        controller.connect(makeClientProfile(port), settings);
        QTRY_VERIFY_WITH_TIMEOUT(controller.state() == State::Connected
                                 || controller.state() == State::Failed, 10000);
        QVERIFY(upstream.requestCount() > 0);
        QCOMPARE(stateHistoryContains(transitions, State::Connected), expected);
        QCOMPARE(controller.state(), expected ? State::Connected : State::Failed);
        if (expected) {
            QVERIFY(controller.processId() > 0);
            controller.disconnect();
            QTRY_COMPARE_WITH_TIMEOUT(controller.state(), State::Disconnected, 5000);
        } else {
            QCOMPARE(controller.lastErrorCode(), QStringLiteral("XE-CONN-TUNNEL-034"));
            QTRY_VERIFY_WITH_TIMEOUT(controller.processId() <= 0, 5000);
        }
    }

    void realXrayForwardsSocksAndHttpTrafficAndCapturesLogs()
    {
        if (!QFileInfo::exists(XrayaTestSupport::xrayBinary())) {
            QSKIP("No /usr/bin/xray in this environment");
        }

        ScopedDataRoot root;
        QVERIFY(root.isValid());

        MockHttpUpstream upstream;
        QVERIFY2(upstream.listen(), "mock upstream must listen");

        const quint16 serverPort = freeLocalPort();
        const quint16 socksPort = freeLocalPort();
        const quint16 httpPort = freeLocalPort();
        QVERIFY(serverPort > 0);
        QVERIFY(socksPort > 0);
        QVERIFY(httpPort > 0);

        QTemporaryDir serverDir;
        QVERIFY(serverDir.isValid());
        const QString serverConfigPath = serverDir.filePath(QStringLiteral("server.json"));
        QFile serverConfigFile(serverConfigPath);
        QVERIFY(serverConfigFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
        serverConfigFile.write(QJsonDocument(makeServerConfig(serverPort)).toJson());
        serverConfigFile.close();

        QProcess server;
        server.setProcessChannelMode(QProcess::MergedChannels);
        server.start(XrayaTestSupport::xrayBinary(),
                     { QStringLiteral("run"), QStringLiteral("-c"), serverConfigPath });
        QVERIFY2(server.waitForStarted(5000), qPrintable(server.errorString()));
        QVERIFY2(waitForListening(serverPort),
                 qPrintable(QString::fromUtf8(server.readAll())));

        Settings &settings = Settings::instance();
        settings.setCorePath(XrayaTestSupport::xrayBinary());
        settings.setSocksPort(socksPort);
        settings.setHttpPort(httpPort);
        settings.setStatsEnabled(false);
        settings.setRoutingMode(1);
        settings.setDnsEnabled(false);
        settings.setAdBlockEnabled(false);
        settings.setMuxEnabled(false);
        settings.setAllowLan(false);
        settings.setRealDelayUrl(
            QStringLiteral("http://127.0.0.1:%1/generate_204").arg(upstream.port()));
        settings.setRealDelayTimeoutMs(4000);

        ConnectionController controller;
        QSignalSpy stateSpy(&controller, &ConnectionController::stateChanged);
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);
        QSignalSpy logSpy(&controller, &ConnectionController::logLine);

        QCOMPARE(controller.state(), ConnectionController::State::Disconnected);
        controller.connect(makeClientProfile(serverPort), settings);
        QCOMPARE(controller.state(), ConnectionController::State::Connecting);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(),
                                  ConnectionController::State::Connected, 20000);
        QCOMPARE(errorSpy.count(), 0);
        QVERIFY2(stateHistoryContains(stateSpy, ConnectionController::State::Connecting),
                 "state machine must pass through Connecting");
        QVERIFY2(stateHistoryContains(stateSpy, ConnectionController::State::Connected),
                 "state machine must reach Connected");
        QVERIFY(controller.processId() > 0);

        const QString logs = joinedLogLines(logSpy);
        QVERIFY2(!logs.trimmed().isEmpty(), "real core logs must reach the log model");
        QVERIFY2(logs.contains(QStringLiteral("started")), qPrintable(logs));
        const QString appLogs = AppLog::instance().recentLines().join(QLatin1Char('\n'));
        QVERIFY2(appLogs.contains(QStringLiteral("started")), qPrintable(appLogs));

        QByteArray socksResponse;
        QString error;
        const QByteArray socksRequest =
            "GET /probe-socks HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
        QVERIFY2(socksHttpGet(static_cast<quint16>(controller.socksPort()), upstream.port(),
                              socksRequest, &socksResponse, &error),
                 qPrintable(error + QStringLiteral(" response=")
                            + QString::fromUtf8(socksResponse)));
        QVERIFY2(socksResponse.contains(kUpstreamMarker), qPrintable(socksResponse));

        QByteArray httpResponse;
        QVERIFY2(httpProxyGet(static_cast<quint16>(controller.httpPort()), upstream.port(),
                              &httpResponse, &error),
                 qPrintable(error));
        QVERIFY2(httpResponse.contains(kUpstreamMarker), qPrintable(httpResponse));

        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(),
                                  ConnectionController::State::Disconnected, 10000);
        QVERIFY2(stateHistoryContains(stateSpy, ConnectionController::State::Disconnected),
                 "disconnect must return to Disconnected");

        stopProcess(server);
    }

    void realDelayProbeReturnsRttThroughVlessXhttpLoopback()
    {
        if (!QFileInfo::exists(XrayaTestSupport::xrayBinary()))
            QSKIP("No /usr/bin/xray in this environment");

        ScopedDataRoot root;
        QVERIFY(root.isValid());

        MockHttpUpstream upstream;
        QVERIFY2(upstream.listen(), "mock upstream must listen");

        const quint16 serverPort = freeLocalPort();
        QVERIFY(serverPort > 0);
        QTemporaryDir serverDir;
        QVERIFY(serverDir.isValid());
        const QString serverConfigPath = serverDir.filePath(QStringLiteral("server.json"));
        QVERIFY(writeServerConfig(serverConfigPath, serverPort));

        QProcess server;
        ProcessStopGuard serverGuard{&server};
        QString serverError;
        QVERIFY2(startRealXrayServer(server, serverConfigPath, serverPort, &serverError),
                 qPrintable(serverError));

        RealDelayProbe probe;
        QSignalSpy finishedSpy(&probe, &RealDelayProbe::finished);
        QSignalSpy failedSpy(&probe, &RealDelayProbe::failed);
        probe.probe(XrayaTestSupport::xrayBinary(), makeClientProfile(serverPort),
                    QStringLiteral("http://127.0.0.1:%1/generate_204").arg(upstream.port()),
                    8000);

        QTRY_VERIFY_WITH_TIMEOUT(failedSpy.count() > 0 || finishedSpy.count() >= 1, 20000);
        QVERIFY2(failedSpy.count() == 0,
                 qPrintable(failedSpy.count() > 0 ? failedSpy.first().first().toString()
                                                  : QStringLiteral("probe did not fail")));
        QCOMPARE(finishedSpy.count(), 1);
        const int rttMs = finishedSpy.first().first().toInt();
        QVERIFY2(rttMs >= 0, qPrintable(QStringLiteral("negative RTT: %1").arg(rttMs)));
        QVERIFY2(rttMs < 20000, qPrintable(QStringLiteral("unexpected RTT: %1").arg(rttMs)));
        QVERIFY(upstream.requestCount() >= 1);
        QVERIFY(runtimeDelayConfigs().isEmpty());
        QVERIFY2(waitUntil([] { return processesUsingPath(Paths::runtimeDir()).isEmpty(); }, 3000),
                 qPrintable(QStringLiteral("temporary probe core still alive: %1")
                                .arg(processesUsingPath(Paths::runtimeDir())
                                         .join(QLatin1Char(',')))));
    }

    void realDelayClassifiesIncompleteHttpResponses_data()
    {
        QTest::addColumn<int>("mode");
        QTest::addColumn<int>("failure");
        using Mode = MockHttpUpstream::Mode;
        QTest::newRow("timeout") << int(Mode::HoldOpen) << int(ProbeFailure::Timeout);
        QTest::newRow("complete-forbidden") << int(Mode::Forbidden) << int(ProbeFailure::None);
        QTest::newRow("truncated") << int(Mode::Truncated) << int(ProbeFailure::Network);
        QTest::newRow("truncated-forbidden") << int(Mode::TruncatedForbidden) << int(ProbeFailure::Network);
    }

    void realDelayClassifiesIncompleteHttpResponses()
    {
        QFETCH(int, mode);
        QFETCH(int, failure);
        if (!QFileInfo::exists(XrayaTestSupport::xrayBinary()))
            QSKIP("No Xray binary in this environment");
        ScopedDataRoot root;
        QVERIFY(root.isValid());
        MockHttpUpstream upstream(static_cast<MockHttpUpstream::Mode>(mode));
        QVERIFY(upstream.listen());
        const quint16 serverPort = freeLocalPort();
        QVERIFY(serverPort > 0);
        QTemporaryDir serverDir;
        QVERIFY(serverDir.isValid());
        const QString path = serverDir.filePath(QStringLiteral("server.json"));
        QVERIFY(writeServerConfig(path, serverPort));
        QProcess server;
        ProcessStopGuard guard{&server};
        QString error;
        QVERIFY2(startRealXrayServer(server, path, serverPort, &error), qPrintable(error));
        RealDelayProbe probe;
        QSignalSpy done(&probe, &RealDelayProbe::finished);
        QSignalSpy failed(&probe, &RealDelayProbe::failed);
        probe.probe(XrayaTestSupport::xrayBinary(), makeClientProfile(serverPort),
                    QStringLiteral("http://127.0.0.1:%1/check").arg(upstream.port()), 1500);
        QTRY_COMPARE_WITH_TIMEOUT(done.size() + failed.size(), 1, 15000);
        QVERIFY(upstream.requestCount() > 0);
        QCOMPARE(int(probe.lastFailure()), failure);
        QCOMPARE(done.size(), failure == int(ProbeFailure::None) ? 1 : 0);
        QVERIFY(runtimeDelayConfigs().isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(processesUsingPath(Paths::runtimeDir()).isEmpty(), 3000);
    }

    void realDelayProbeHandlesRepeatedAndConcurrentRequests()
    {
        if (!QFileInfo::exists(XrayaTestSupport::xrayBinary()))
            QSKIP("No /usr/bin/xray in this environment");

        ScopedDataRoot root;
        QVERIFY(root.isValid());

        MockHttpUpstream upstream;
        QVERIFY2(upstream.listen(), "mock upstream must listen");

        const quint16 serverPort = freeLocalPort();
        QVERIFY(serverPort > 0);
        QTemporaryDir serverDir;
        QVERIFY(serverDir.isValid());
        const QString serverConfigPath = serverDir.filePath(QStringLiteral("server.json"));
        QVERIFY(writeServerConfig(serverConfigPath, serverPort));

        QProcess server;
        ProcessStopGuard serverGuard{&server};
        QString serverError;
        QVERIFY2(startRealXrayServer(server, serverConfigPath, serverPort, &serverError),
                 qPrintable(serverError));

        const Profile profile = makeClientProfile(serverPort);
        const QString testUrl =
            QStringLiteral("http://127.0.0.1:%1/generate_204").arg(upstream.port());

        RealDelayProbe repeated;
        QSignalSpy repeatedFinished(&repeated, &RealDelayProbe::finished);
        QSignalSpy repeatedFailed(&repeated, &RealDelayProbe::failed);
        for (int round = 0; round < 2; ++round) {
            repeatedFinished.clear();
            repeatedFailed.clear();
            repeated.probe(XrayaTestSupport::xrayBinary(), profile, testUrl, 8000);
            QTRY_VERIFY_WITH_TIMEOUT(
                repeatedFailed.count() > 0 || repeatedFinished.count() >= 1, 20000);
            QVERIFY2(repeatedFailed.count() == 0,
                     qPrintable(repeatedFailed.count() > 0
                                    ? repeatedFailed.first().first().toString()
                                    : QStringLiteral("repeated probe did not fail")));
            QCOMPARE(repeatedFinished.count(), 1);
            QVERIFY(repeatedFinished.first().first().toInt() >= 0);
            QVERIFY(runtimeDelayConfigs().isEmpty());
        }
        QVERIFY2(waitUntil([] { return processesUsingPath(Paths::runtimeDir()).isEmpty(); }, 3000),
                 qPrintable(QStringLiteral("repeated probe core still alive: %1")
                                .arg(processesUsingPath(Paths::runtimeDir())
                                         .join(QLatin1Char(',')))));

        constexpr int kProbeCount = 3;
        QObject owner;
        std::array<RealDelayProbe *, kProbeCount> probes{};
        std::array<std::unique_ptr<QSignalSpy>, kProbeCount> finishedSpies;
        std::array<std::unique_ptr<QSignalSpy>, kProbeCount> failedSpies;
        for (int index = 0; index < kProbeCount; ++index) {
            probes[index] = new RealDelayProbe(&owner);
            finishedSpies[index] =
                std::make_unique<QSignalSpy>(probes[index], &RealDelayProbe::finished);
            failedSpies[index] =
                std::make_unique<QSignalSpy>(probes[index], &RealDelayProbe::failed);
            probes[index]->probe(XrayaTestSupport::xrayBinary(), profile, testUrl, 8000);
        }

        const auto allSettled = [&]() {
            for (int index = 0; index < kProbeCount; ++index) {
                if (finishedSpies[index]->count() + failedSpies[index]->count() < 1)
                    return false;
            }
            return true;
        };
        QTRY_VERIFY_WITH_TIMEOUT(allSettled(), 20000);
        for (int index = 0; index < kProbeCount; ++index) {
            QVERIFY2(failedSpies[index]->count() == 0,
                     qPrintable(failedSpies[index]->count() > 0
                                    ? failedSpies[index]->first().first().toString()
                                    : QStringLiteral("no failure recorded")));
            QCOMPARE(finishedSpies[index]->count(), 1);
            QVERIFY(finishedSpies[index]->first().first().toInt() >= 0);
        }
        QVERIFY(runtimeDelayConfigs().isEmpty());
        QVERIFY2(waitUntil([] { return processesUsingPath(Paths::runtimeDir()).isEmpty(); }, 3000),
                 qPrintable(QStringLiteral("concurrent probe core still alive: %1")
                                .arg(processesUsingPath(Paths::runtimeDir())
                                         .join(QLatin1Char(',')))));
    }

    void realDelayProbeCancellationStopsCoreAndReleasesPorts()
    {
        if (!QFileInfo::exists(XrayaTestSupport::xrayBinary()))
            QSKIP("No /usr/bin/xray in this environment");

        ScopedDataRoot root;
        QVERIFY(root.isValid());

        MockHttpUpstream heldUpstream(MockHttpUpstream::Mode::HoldOpen);
        MockHttpUpstream normalUpstream;
        QVERIFY2(heldUpstream.listen(), "held upstream must listen");
        QVERIFY2(normalUpstream.listen(), "normal upstream must listen");

        const quint16 serverPort = freeLocalPort();
        QVERIFY(serverPort > 0);
        QTemporaryDir serverDir;
        QVERIFY(serverDir.isValid());
        const QString serverConfigPath = serverDir.filePath(QStringLiteral("server.json"));
        QVERIFY(writeServerConfig(serverConfigPath, serverPort));

        QProcess server;
        ProcessStopGuard serverGuard{&server};
        QString serverError;
        QVERIFY2(startRealXrayServer(server, serverConfigPath, serverPort, &serverError),
                 qPrintable(serverError));

        const Profile profile = makeClientProfile(serverPort);
        RealDelayProbe probe;
        QSignalSpy finishedSpy(&probe, &RealDelayProbe::finished);
        QSignalSpy failedSpy(&probe, &RealDelayProbe::failed);
        probe.probe(XrayaTestSupport::xrayBinary(), profile,
                    QStringLiteral("http://127.0.0.1:%1/held").arg(heldUpstream.port()),
                    60000);

        QTRY_VERIFY_WITH_TIMEOUT(failedSpy.count() > 0 || heldUpstream.requestCount() >= 1,
                                 15000);
        QVERIFY2(failedSpy.count() == 0,
                 qPrintable(failedSpy.count() > 0 ? failedSpy.first().first().toString()
                                                  : QStringLiteral("probe did not fail")));
        QVERIFY(heldUpstream.requestCount() >= 1);
        QVERIFY(!runtimeDelayConfigs().isEmpty());

        probe.abort();
        QCOMPARE(finishedSpy.count(), 0);
        QCOMPARE(failedSpy.count(), 0);
        QVERIFY(runtimeDelayConfigs().isEmpty());
        QVERIFY2(waitUntil([] { return processesUsingPath(Paths::runtimeDir()).isEmpty(); }, 3000),
                 qPrintable(QStringLiteral("cancelled probe core still alive: %1")
                                .arg(processesUsingPath(Paths::runtimeDir())
                                         .join(QLatin1Char(',')))));

        RealDelayProbe replacement;
        QSignalSpy replacementFinished(&replacement, &RealDelayProbe::finished);
        QSignalSpy replacementFailed(&replacement, &RealDelayProbe::failed);
        replacement.probe(XrayaTestSupport::xrayBinary(), profile,
                          QStringLiteral("http://127.0.0.1:%1/ok").arg(normalUpstream.port()),
                          8000);
        QTRY_VERIFY_WITH_TIMEOUT(
            replacementFailed.count() > 0 || replacementFinished.count() >= 1, 20000);
        QVERIFY2(replacementFailed.count() == 0,
                 qPrintable(replacementFailed.count() > 0
                                ? replacementFailed.first().first().toString()
                                : QStringLiteral("replacement probe did not fail")));
        QCOMPARE(replacementFinished.count(), 1);
        QVERIFY(replacementFinished.first().first().toInt() >= 0);
        QVERIFY(normalUpstream.requestCount() >= 1);
        QVERIFY(runtimeDelayConfigs().isEmpty());
        QVERIFY2(waitUntil([] { return processesUsingPath(Paths::runtimeDir()).isEmpty(); }, 3000),
                 qPrintable(QStringLiteral("replacement probe core still alive: %1")
                                .arg(processesUsingPath(Paths::runtimeDir())
                                         .join(QLatin1Char(',')))));
    }

    void realDelayProbeRejectsOversizedResponse()
    {
        if (!QFileInfo::exists(XrayaTestSupport::xrayBinary()))
            QSKIP("No /usr/bin/xray in this environment");

        ScopedDataRoot root;
        QVERIFY(root.isValid());

        MockHttpUpstream oversized(MockHttpUpstream::Mode::Oversized);
        QVERIFY2(oversized.listen(), "oversized upstream must listen");

        const quint16 serverPort = freeLocalPort();
        QVERIFY(serverPort > 0);
        QTemporaryDir serverDir;
        QVERIFY(serverDir.isValid());
        const QString serverConfigPath = serverDir.filePath(QStringLiteral("server.json"));
        QVERIFY(writeServerConfig(serverConfigPath, serverPort));

        QProcess server;
        ProcessStopGuard serverGuard{&server};
        QString serverError;
        QVERIFY2(startRealXrayServer(server, serverConfigPath, serverPort, &serverError),
                 qPrintable(serverError));

        RealDelayProbe probe;
        QSignalSpy finishedSpy(&probe, &RealDelayProbe::finished);
        QSignalSpy failedSpy(&probe, &RealDelayProbe::failed);
        probe.probe(XrayaTestSupport::xrayBinary(), makeClientProfile(serverPort),
                    QStringLiteral("http://127.0.0.1:%1/huge").arg(oversized.port()), 8000);

        QTRY_VERIFY_WITH_TIMEOUT(failedSpy.count() >= 1 || finishedSpy.count() > 0, 20000);
        QCOMPARE(finishedSpy.count(), 0);
        QCOMPARE(failedSpy.count(), 1);
        const QString reason = failedSpy.first().first().toString();
        QVERIFY2(reason.contains(QStringLiteral("2 MiB")), qPrintable(reason));
        QVERIFY(oversized.requestCount() >= 1);
        QVERIFY(runtimeDelayConfigs().isEmpty());
        QVERIFY2(waitUntil([] { return processesUsingPath(Paths::runtimeDir()).isEmpty(); }, 3000),
                 qPrintable(QStringLiteral("oversized-response probe core still alive: %1")
                                .arg(processesUsingPath(Paths::runtimeDir())
                                         .join(QLatin1Char(',')))));
    }

    void invalidConfigNeverReportsConnected()
    {
        if (!QFileInfo::exists(XrayaTestSupport::xrayBinary())) {
            QSKIP("No /usr/bin/xray in this environment");
        }

        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &settings = Settings::instance();
        settings.setCorePath(XrayaTestSupport::xrayBinary());
        settings.setSocksPort(32808);
        settings.setHttpPort(32809);
        settings.setStatsEnabled(false);
        settings.setRoutingMode(1);
        settings.setRealDelayUrl(QStringLiteral("http://127.0.0.1:1/generate_204"));

        Profile profile = makeClientProfile(1);
        profile.protocol = Protocol::Unsupported;

        ConnectionController controller;
        QSignalSpy stateSpy(&controller, &ConnectionController::stateChanged);
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);
        QSignalSpy logSpy(&controller, &ConnectionController::logLine);

        controller.connect(profile, settings);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Failed, 5000);
        QVERIFY2(!stateHistoryContains(stateSpy, ConnectionController::State::Connected),
                 "invalid config must never report Connected");
        QVERIFY2(errorSpy.count() >= 1, "invalid config must emit an error");
        QVERIFY2(!errorSpy.at(0).at(0).toString().trimmed().isEmpty(),
                 "invalid config error must be non-empty");
        QVERIFY2(joinedLogLines(logSpy).contains(QStringLiteral("XE-")),
                 "invalid config failure must be logged");
    }

    void unreachableUpstreamNeverReportsConnected()
    {
        if (!QFileInfo::exists(XrayaTestSupport::xrayBinary())) {
            QSKIP("No /usr/bin/xray in this environment");
        }

        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &settings = Settings::instance();
        settings.setCorePath(XrayaTestSupport::xrayBinary());
        settings.setSocksPort(32908);
        settings.setHttpPort(32909);
        settings.setStatsEnabled(false);
        settings.setRoutingMode(1);
        settings.setRealDelayUrl(QStringLiteral("http://127.0.0.1:1/generate_204"));
        settings.setRealDelayTimeoutMs(3000);

        ConnectionController controller;
        QSignalSpy stateSpy(&controller, &ConnectionController::stateChanged);
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);
        QSignalSpy logSpy(&controller, &ConnectionController::logLine);

        controller.connect(makeClientProfile(1), settings);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Failed, 20000);
        QVERIFY2(!stateHistoryContains(stateSpy, ConnectionController::State::Connected),
                 "unreachable upstream must never report Connected");
        QVERIFY2(errorSpy.count() >= 1, "unreachable upstream must emit an error");
        QVERIFY2(!errorSpy.at(0).at(0).toString().trimmed().isEmpty(),
                 "unreachable upstream error must be non-empty");
        QVERIFY2(joinedLogLines(logSpy).contains(QStringLiteral("XE-")),
                 "unreachable upstream failure must be logged");

        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(),
                                  ConnectionController::State::Disconnected, 10000);
    }
};

XRAYA_REGISTER_TEST(RealXrayE2ETest)

#include "test_real_xray_e2e.moc"
