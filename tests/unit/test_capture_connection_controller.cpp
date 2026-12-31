
#include "AppLog.h"
#include "CaptureIpc.h"
#include "CaptureMode.h"
#include "ConfigBuilder.h"
#include "ConnectionController.h"
#include "Paths.h"
#include "Profile.h"
#include "Settings.h"

#include "test_registry.h"

#include <QtTest>

#include <QByteArray>
#include <QHash>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QList>
#include <QLocalServer>
#include <QLocalSocket>
#include <QSignalSpy>
#include <QString>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QVariant>

#include <functional>

namespace {

class ScopedDataRoot
{
public:
    ScopedDataRoot()
    {
        Paths::setOverrideRoot(m_dir.path());
        AppLog::instance().setFileLoggingEnabled(false);
        AppLog::instance().clear();
        CaptureMode::clearTestingOverrides();
        Settings::instance().resetToDefaults();
    }

    ~ScopedDataRoot()
    {
        CaptureMode::clearTestingOverrides();
        Settings::instance().resetToDefaults();
        Paths::setOverrideRoot(QString());
        AppLog::instance().setFileLoggingEnabled(true);
    }

    bool isValid() const { return m_dir.isValid(); }

private:
    QTemporaryDir m_dir;
};

Profile trojanProfile()
{
    Profile p;
    p.id = QStringLiteral("11111111-2222-3333-4444-555555555555");
    p.subscriptionId = QStringLiteral("test-sub");
    p.name = QStringLiteral("test node");
    p.protocol = Protocol::Trojan;
    p.server = QStringLiteral("node.example.com");
    p.port = 443;
    p.credentialPw = QStringLiteral("mypassword");
    p.transport = Transport::Tcp;
    p.security = Security::Tls;
    p.sni = QStringLiteral("node.example.com");
    p.supported = true;
    return p;
}

// Minimal SOCKS5 + HTTP 204 stub so TunnelProbe succeeds without real network.
class FakeSocks5Proxy : public QObject
{
public:
    FakeSocks5Proxy()
    {
        QObject::connect(&m_server, &QTcpServer::newConnection, this,
                         [this]() { acceptPending(); });
        m_listening = m_server.listen(QHostAddress::LocalHost, 0);
    }

    bool isListening() const { return m_listening; }
    quint16 port() const { return m_server.serverPort(); }

    // Rebind the stub to the exact SOCKS port selected by the controller.
    // The controller probes the configured port before starting; if the stub
    // were already listening on that port, pickPortPair() would move to the
    // next free port and the probe would target a socket nobody serves.
    bool listenOn(quint16 port, const QByteArray &token)
    {
        m_token = token;
        if (m_server.isListening() && m_server.serverPort() == port) {
            return true;
        }
        const auto sockets = m_states.keys();
        for (QTcpSocket *socket : sockets) {
            socket->abort();
            socket->deleteLater();
        }
        m_states.clear();
        m_buffers.clear();
        m_server.close();
        m_listening = m_server.listen(QHostAddress::LocalHost, port);
        return m_listening;
    }

private:
    void acceptPending()
    {
        while (m_server.hasPendingConnections()) {
            QTcpSocket *socket = m_server.nextPendingConnection();
            m_states.insert(socket, 0);
            m_buffers.insert(socket, QByteArray());
            QObject::connect(socket, &QTcpSocket::readyRead, this,
                             [this, socket]() { onData(socket); });
            QObject::connect(socket, &QTcpSocket::disconnected, this, [this, socket]() {
                m_states.remove(socket);
                m_buffers.remove(socket);
                socket->deleteLater();
            });
        }
    }

    void onData(QTcpSocket *socket)
    {
        if (!m_states.contains(socket))
            return;
        QByteArray &buffer = m_buffers[socket];
        int &state = m_states[socket];
        buffer.append(socket->readAll());

        if (state == 0) {
            if (buffer.size() < 2)
                return;
            const int methods = static_cast<unsigned char>(buffer.at(1));
            if (buffer.size() < 2 + methods)
                return;
            const char method = m_token.isEmpty() ? 0 : 2;
            if (buffer.at(0) != 5 || !buffer.mid(2, methods).contains(method)) {
                socket->abort();
                return;
            }
            buffer.remove(0, 2 + methods);
            socket->write(QByteArray(1, 5) + method);
            state = method == 2 ? 4 : 1;
        }
        if (state == 4) {
            if (buffer.size() < 2)
                return;
            const int nameSize = static_cast<unsigned char>(buffer.at(1));
            if (buffer.size() < 3 + nameSize)
                return;
            const int tokenSize = static_cast<unsigned char>(buffer.at(2 + nameSize));
            if (buffer.size() < 3 + nameSize + tokenSize)
                return;
            if (buffer.at(0) != 1 || buffer.mid(2, nameSize) != "health"
                || buffer.mid(3 + nameSize, tokenSize) != m_token) {
                socket->abort();
                return;
            }
            buffer.remove(0, 3 + nameSize + tokenSize);
            socket->write(QByteArray::fromHex("0100"));
            state = 1;
        }
        if (state == 1) {
            if (buffer.size() < 5)
                return;
            const unsigned char addressType = static_cast<unsigned char>(buffer.at(3));
            int need = 0;
            if (addressType == 1) {
                need = 10;
            } else if (addressType == 3) {
                need = 5 + static_cast<unsigned char>(buffer.at(4)) + 2;
            } else if (addressType == 4) {
                need = 22;
            } else {
                socket->abort();
                return;
            }
            if (buffer.size() < need)
                return;
            buffer.remove(0, need);
            socket->write(QByteArray::fromHex("05000001000000000000"));
            socket->flush();
            state = 2;
        }
        if (state == 2) {
            if (!buffer.contains("\r\n\r\n"))
                return;
            buffer.clear();
            socket->write("HTTP/1.1 204 No Content\r\n"
                          "Content-Length: 0\r\n"
                          "Connection: close\r\n\r\n");
            socket->flush();
            socket->disconnectFromHost();
            state = 3;
        }
    }

    QByteArray m_token;
    QTcpServer m_server;
    QHash<QTcpSocket *, int> m_states;
    QHash<QTcpSocket *, QByteArray> m_buffers;
    bool m_listening = false;
};

FakeSocks5Proxy &testTunnelProxy()
{
    static FakeSocks5Proxy proxy;
    return proxy;
}

void configureCaptureSettings(Settings &s, int captureMode, int socksPort, int httpPort)
{
    s.resetToDefaults();
    s.setCorePath(QStringLiteral("/usr/bin/xray"));
    // Keep the configured port free: ConnectionController runs pickPortPair()
    // during connect, so the fake proxy must bind only after the enable
    // request has selected this exact port.
    s.setSocksPort(socksPort);
    s.setHttpPort(httpPort);
    s.setCaptureMode(captureMode);
    s.setStatsEnabled(false);
    s.setRealDelayUrl(QStringLiteral("http://probe.invalid/generate_204"));
    s.setRealDelayTimeoutMs(2000);
}

class FakeHelper : public QObject
{
public:
    explicit FakeHelper(const QString &path)
        : m_path(path)
    {
        QObject::connect(&m_server, &QLocalServer::newConnection, this,
                         [this]() { acceptPending(); });
        m_listening = m_server.listen(m_path);
    }

    ~FakeHelper() override
    {
        if (m_client != nullptr) {
            m_client->abort();
            m_client = nullptr;
        }
        m_server.close();
    }

    bool isListening() const { return m_listening; }
    QString errorString() const { return m_server.errorString(); }
    QString path() const { return m_path; }

    int countOp(const QString &op) const { return static_cast<int>(ops.count(op)); }

    QList<QJsonObject> requestsForOp(const QString &op) const
    {
        QList<QJsonObject> matching;
        for (const QJsonObject &request : requests) {
            if (request.value(QStringLiteral("op")).toString() == op)
                matching.append(request);
        }
        return matching;
    }

    QJsonObject firstRequestForOp(const QString &op) const
    {
        const QList<QJsonObject> matching = requestsForOp(op);
        return matching.isEmpty() ? QJsonObject() : matching.first();
    }

    QStringList opsExcluding(const QString &op) const
    {
        QStringList filtered;
        for (const QString &entry : ops) {
            if (entry != op)
                filtered.append(entry);
        }
        return filtered;
    }

    void completeDeferredDisable()
    {
        if (m_deferredDisableId < 0)
            return;
        QJsonObject reply;
        reply.insert(QStringLiteral("id"), m_deferredDisableId);
        reply.insert(QStringLiteral("ok"), true);
        m_deferredDisableId = -1;
        sendReplies({ reply });
    }

    void completeDeferredPing(qint64 id)
    {
        const int index = m_deferredPingIds.indexOf(id);
        if (index < 0)
            return;
        m_deferredPingIds.removeAt(index);
        QJsonObject reply;
        reply.insert(QStringLiteral("id"), id);
        reply.insert(QStringLiteral("ok"), true);
        sendReplies({ reply });
    }

    qint64 lastPingId() const { return m_lastPingId; }

    void sendFrame(const QJsonObject &frame) { sendReplies({ frame }); }

    QList<QJsonObject> requests;
    QStringList ops;
    std::function<QList<QJsonObject>(const QJsonObject &)> enableResponder;
    std::function<QList<QJsonObject>(const QJsonObject &)> disableResponder;
    bool deferDisable = false;
    bool deferPing = false;
    bool closeAfterReply = false;

private:
    void acceptPending()
    {
        while (m_server.hasPendingConnections()) {
            QLocalSocket *socket = m_server.nextPendingConnection();
            if (m_client != nullptr) {
                QObject::disconnect(m_client, nullptr, this, nullptr);
                m_client->abort();
                m_client->deleteLater();
            }
            m_client = socket;
            m_buffer.clear();
            QObject::connect(socket, &QLocalSocket::readyRead, this,
                             [this, socket]() { onReadyRead(socket); });
            QObject::connect(socket, &QLocalSocket::disconnected, this,
                             [this, socket]() {
                                 if (m_client == socket)
                                     m_client = nullptr;
                                 socket->deleteLater();
                             });
        }
    }

    void onReadyRead(QLocalSocket *socket)
    {
        if (socket != m_client) {
            socket->readAll();
            return;
        }
        m_buffer.append(socket->readAll());
        int newline = m_buffer.indexOf('\n');
        while (newline >= 0) {
            const QByteArray line = m_buffer.left(newline);
            m_buffer.remove(0, newline + 1);
            QJsonParseError parseError{};
            const QJsonDocument document = QJsonDocument::fromJson(line, &parseError);
            if (parseError.error == QJsonParseError::NoError && document.isObject())
                handleRequest(document.object());
            newline = m_buffer.indexOf('\n');
        }
    }

    void handleRequest(const QJsonObject &request)
    {
        requests.append(request);
        const QString op = request.value(QStringLiteral("op")).toString();
        ops.append(op);
        const qint64 id = static_cast<qint64>(request.value(QStringLiteral("id")).toDouble());

        if (op == QLatin1String("hello")) {
            QJsonObject reply;
            reply.insert(QStringLiteral("id"), id);
            reply.insert(QStringLiteral("ok"), true);
            reply.insert(QStringLiteral("v"), CaptureMode::kProtocolVersion);
            reply.insert(QStringLiteral("helperVersion"), QStringLiteral(XRAYA_VERSION));
            reply.insert(QStringLiteral("dirty"), false);
            reply.insert(QStringLiteral("active"), false);
            reply.insert(QStringLiteral("state"), QStringLiteral("disconnected"));
            sendReplies({ reply }, false);
            return;
        }

        if (op == QLatin1String("ping")) {
            m_lastPingId = id;
            if (deferPing) {
                m_deferredPingIds.append(id);
                return;
            }
            QJsonObject ok;
            ok.insert(QStringLiteral("id"), id);
            ok.insert(QStringLiteral("ok"), true);
            sendReplies({ ok });
            return;
        }

        if (op == QLatin1String("enable")) {
            QList<QJsonObject> replies;
            if (enableResponder) {
                replies = enableResponder(request);
            } else {
                QJsonObject ok;
                ok.insert(QStringLiteral("id"), id);
                ok.insert(QStringLiteral("ok"), true);
                ok.insert(QStringLiteral("backend"), QStringLiteral("nft"));
                ok.insert(QStringLiteral("capturePort"),
                          request.value(QStringLiteral("capturePort")));
                QJsonObject ready;
                ready.insert(QStringLiteral("id"), 0);
                ready.insert(QStringLiteral("event"), QStringLiteral("ready"));
                ready.insert(QStringLiteral("capturePort"),
                             request.value(QStringLiteral("capturePort")));
                replies << ok << ready;
            }
            QByteArray token;
            int socksPort = request.value(QStringLiteral("socksPort")).toInt();
            const auto inbounds = request.value(QStringLiteral("config")).toObject()
                                      .value(QStringLiteral("inbounds")).toArray();
            for (const auto &value : inbounds) {
                const auto inbound = value.toObject();
                if (inbound.value(QStringLiteral("tag")).toString() == QLatin1String("health-in")) {
                    socksPort = inbound.value(QStringLiteral("port")).toInt();
                    const auto settings = inbound.value(QStringLiteral("settings")).toObject();
                    const auto accounts = settings.value(QStringLiteral("accounts")).toArray();
                    token = accounts.at(0).toObject().value(QStringLiteral("pass")).toString().toUtf8();
                }
            }
            bool enableSucceeded = false;
            for (const QJsonObject &reply : replies) {
                if (reply.value(QStringLiteral("ok")).toBool()) {
                    enableSucceeded = true;
                    break;
                }
            }
            if (enableSucceeded && socksPort > 0 && socksPort <= 65535
                && !testTunnelProxy().listenOn(static_cast<quint16>(socksPort), token)) {
                qWarning("FakeSocks5Proxy failed to listen on port %d", socksPort);
            }
            sendReplies(replies);
            return;
        }

        if (op == QLatin1String("disable")) {
            if (disableResponder) {
                sendReplies(disableResponder(request));
                return;
            }
            if (deferDisable && m_deferredDisableId < 0) {
                m_deferredDisableId = id;
                return;
            }
            QJsonObject ok;
            ok.insert(QStringLiteral("id"), id);
            ok.insert(QStringLiteral("ok"), true);
            sendReplies({ ok });
            return;
        }

        QJsonObject ok;
        ok.insert(QStringLiteral("id"), id);
        ok.insert(QStringLiteral("ok"), true);
        sendReplies({ ok });
        if (op == QLatin1String("bye") && m_client != nullptr)
            m_client->disconnectFromServer();
    }

    void sendReplies(const QList<QJsonObject> &replies, bool allowClose = true)
    {
        if (m_client == nullptr)
            return;
        for (const QJsonObject &reply : replies) {
            QByteArray line = QJsonDocument(reply).toJson(QJsonDocument::Compact);
            line.append('\n');
            m_client->write(line);
        }
        m_client->flush();
        if (allowClose && closeAfterReply) {
            closeAfterReply = false;
            m_client->disconnectFromServer();
        }
    }

    QString m_path;
    QLocalServer m_server;
    QLocalSocket *m_client = nullptr;
    QByteArray m_buffer;
    bool m_listening = false;
    qint64 m_deferredDisableId = -1;
    QList<qint64> m_deferredPingIds;
    qint64 m_lastPingId = -1;
};

QList<QJsonObject> errorResponse(const QJsonObject &request, const QString &code,
                                 const QString &message)
{
    QJsonObject error;
    error.insert(QStringLiteral("code"), code);
    error.insert(QStringLiteral("message"), message);
    QJsonObject reply;
    reply.insert(QStringLiteral("id"), request.value(QStringLiteral("id")));
    reply.insert(QStringLiteral("ok"), false);
    reply.insert(QStringLiteral("error"), error);
    return { reply };
}

} // namespace

class CaptureConnectionControllerTest : public QObject
{
    Q_OBJECT

private slots:
    void enableFailureNeverReportsConnected()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &settings = Settings::instance();
        configureCaptureSettings(settings, Settings::kCaptureModeTproxy, 32108, 32109);

        QTemporaryDir socketDir;
        QVERIFY(socketDir.isValid());
        FakeHelper helper(socketDir.filePath(QStringLiteral("capture.sock")));
        QVERIFY2(helper.isListening(), qPrintable(helper.errorString()));
        CaptureMode::setSocketPathForTesting(helper.path());

        helper.enableResponder = [](const QJsonObject &request) {
            return errorResponse(request, QStringLiteral("E-CORE"),
                                 QStringLiteral("simulated core validation failure"));
        };

        ConnectionController controller;
        QSignalSpy stateSpy(&controller, &ConnectionController::stateChanged);
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);
        QSignalSpy logSpy(&controller, &ConnectionController::logLine);

        controller.connect(trojanProfile(), settings);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Failed, 5000);

        QCOMPARE(helper.countOp(QStringLiteral("enable")), 1);
        QCOMPARE(errorSpy.count(), 1);
        QCOMPARE(errorSpy.at(0).at(1).toString(), QStringLiteral("XE-CAPTURE-CORE-066"));
        QCOMPARE(controller.lastErrorCode(), QStringLiteral("XE-CAPTURE-CORE-066"));

        bool sawConnected = false;
        for (const QList<QVariant> &args : stateSpy) {
            if (args.at(0).toInt()
                == static_cast<int>(ConnectionController::State::Connected)) {
                sawConnected = true;
            }
        }
        QVERIFY2(!sawConnected, "capture failure path must never report Connected");

        bool logHasCode = false;
        for (const QList<QVariant> &args : logSpy) {
            if (args.at(0).toString().contains(QStringLiteral("XE-CAPTURE-CORE-066")))
                logHasCode = true;
        }
        QVERIFY2(logHasCode, "failure log must contain XE-CAPTURE-CORE-066");

        // A failure must request rollback; CaptureMode returns to Disconnected after helper confirmation.
        QTRY_VERIFY_WITH_TIMEOUT(helper.countOp(QStringLiteral("disable")) >= 1, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(CaptureMode::instance()->state(),
                                  CaptureMode::State::Disconnected, 5000);
        QCOMPARE(controller.state(), ConnectionController::State::Failed);

        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  5000);
    }

    void tunConnectReportsZeroCapturePort()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &settings = Settings::instance();
        configureCaptureSettings(settings, Settings::kCaptureModeTun, 32208, 32209);

        QTemporaryDir socketDir;
        QVERIFY(socketDir.isValid());
        FakeHelper helper(socketDir.filePath(QStringLiteral("capture.sock")));
        QVERIFY2(helper.isListening(), qPrintable(helper.errorString()));
        CaptureMode::setSocketPathForTesting(helper.path());

        helper.enableResponder = [](const QJsonObject &request) {
            QJsonObject ok;
            ok.insert(QStringLiteral("id"), request.value(QStringLiteral("id")));
            ok.insert(QStringLiteral("ok"), true);
            ok.insert(QStringLiteral("backend"), QStringLiteral("none"));
            ok.insert(QStringLiteral("capturePort"), 10810);
            QJsonObject ready;
            ready.insert(QStringLiteral("id"), 0);
            ready.insert(QStringLiteral("event"), QStringLiteral("ready"));
            ready.insert(QStringLiteral("capturePort"), 10810);
            return QList<QJsonObject>{ ok, ready };
        };

        ConnectionController controller;
        QSignalSpy portSpy(&controller, &ConnectionController::capturePortChanged);

        Profile ipProfile = trojanProfile();
        ipProfile.server = QStringLiteral("203.0.113.9");
        controller.connect(ipProfile, settings);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 5000);
        QCOMPARE(controller.captureMode(), Settings::kCaptureModeTun);
        QCOMPARE(controller.capturePort(), 0);

        QVERIFY2(!portSpy.isEmpty(), "connect flow must report the effective port (0 for TUN)");
        for (const QList<QVariant> &args : portSpy) {
            QCOMPARE(args.at(0).toInt(), 0);
        }

        QCOMPARE(helper.countOp(QStringLiteral("enable")), 1);
        const QJsonObject enableRequest =
            helper.firstRequestForOp(QStringLiteral("enable"));
        QVERIFY2(!enableRequest.isEmpty(), "expected one enable request");
        QCOMPARE(enableRequest.value(QStringLiteral("mode")).toInt(),
                 static_cast<int>(CaptureMode::Mode::Tun));
        QCOMPARE(enableRequest.value(QStringLiteral("capturePort")).toInt(), 0);
        QVERIFY2(enableRequest.value(QStringLiteral("excludeCidrs")).toArray().contains(
                     QStringLiteral("203.0.113.9/32")),
                 "literal proxy server IP must be excluded from capture rules");
        const QJsonObject config = enableRequest.value(QStringLiteral("config")).toObject();
        bool sawTunInbound = false;
        for (const QJsonValue &value :
             config.value(QStringLiteral("inbounds")).toArray()) {
            if (value.toObject().value(QStringLiteral("protocol")).toString()
                == QLatin1String("tun")) {
                sawTunInbound = true;
            }
        }
        QVERIFY2(sawTunInbound, "TUN enable request must carry the tun inbound config");
        QVERIFY2(CaptureIpc::collectSockoptMarks(config).isEmpty(),
                 "TUN config must not contain any sockopt.mark");

        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  5000);
        QTRY_COMPARE(CaptureMode::instance()->state(), CaptureMode::State::Disconnected);
    }

    void modeSwitchDisablesOldCaptureBeforeNewTarget()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &settings = Settings::instance();
        configureCaptureSettings(settings, Settings::kCaptureModeTproxy, 32308, 32309);

        QTemporaryDir socketDir;
        QVERIFY(socketDir.isValid());
        FakeHelper helper(socketDir.filePath(QStringLiteral("capture.sock")));
        QVERIFY2(helper.isListening(), qPrintable(helper.errorString()));
        CaptureMode::setSocketPathForTesting(helper.path());
        helper.deferDisable = true;

        helper.enableResponder = [](const QJsonObject &request) -> QList<QJsonObject> {
            const int mode = request.value(QStringLiteral("mode")).toInt();
            if (mode == static_cast<int>(CaptureMode::Mode::Tproxy)) {
                return errorResponse(request, QStringLiteral("E-APPLY"),
                                     QStringLiteral("simulated rule apply failure"));
            }
            QJsonObject ok;
            ok.insert(QStringLiteral("id"), request.value(QStringLiteral("id")));
            ok.insert(QStringLiteral("ok"), true);
            ok.insert(QStringLiteral("backend"), QStringLiteral("nft"));
            ok.insert(QStringLiteral("capturePort"),
                      request.value(QStringLiteral("capturePort")));
            QJsonObject ready;
            ready.insert(QStringLiteral("id"), 0);
            ready.insert(QStringLiteral("event"), QStringLiteral("ready"));
            ready.insert(QStringLiteral("capturePort"),
                         request.value(QStringLiteral("capturePort")));
            return QList<QJsonObject>{ ok, ready };
        };

        ConnectionController controller;
        controller.connect(trojanProfile(), settings);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Failed, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(helper.countOp(QStringLiteral("disable")) >= 1, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(CaptureMode::instance()->state(),
                                  CaptureMode::State::Stopping, 5000);

        // Switching to REDIRECT while old capture is still rolling back: must wait
        // for disable to finish before issuing a new enable.
        settings.setCaptureMode(Settings::kCaptureModeRedirect);
        controller.connect(trojanProfile(), settings);
        QCOMPARE(controller.state(), ConnectionController::State::Connecting);
        QTest::qWait(150);
        QCOMPARE(helper.countOp(QStringLiteral("enable")), 1);
        QCOMPARE(helper.countOp(QStringLiteral("disable")), 1);

        helper.completeDeferredDisable();
        QTRY_VERIFY_WITH_TIMEOUT(helper.countOp(QStringLiteral("enable")) >= 2, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 5000);

        QCOMPARE(helper.opsExcluding(QStringLiteral("hello")).mid(0, 3),
                 QStringList({ QStringLiteral("enable"), QStringLiteral("disable"),
                               QStringLiteral("enable") }));
        const QList<QJsonObject> enableRequests =
            helper.requestsForOp(QStringLiteral("enable"));
        QVERIFY2(enableRequests.size() >= 2, "expected two enable requests");
        QCOMPARE(enableRequests.at(0).value(QStringLiteral("mode")).toInt(),
                 static_cast<int>(CaptureMode::Mode::Tproxy));
        QCOMPARE(enableRequests.at(1).value(QStringLiteral("mode")).toInt(),
                 static_cast<int>(CaptureMode::Mode::Redirect));
        BuildOptions builderOptions;
        builderOptions.socksPort = controller.socksPort();
        builderOptions.httpPort = controller.httpPort();
        builderOptions.apiPort = settings.apiPort();
        builderOptions.capturePort = 0;
        const int expectedCapturePort = ConfigBuilder::effectiveCapturePort(builderOptions);
        QVERIFY(expectedCapturePort > 0);
        QCOMPARE(enableRequests.at(1).value(QStringLiteral("capturePort")).toInt(),
                 expectedCapturePort);
        QCOMPARE(controller.captureMode(), Settings::kCaptureModeRedirect);
        QCOMPARE(controller.capturePort(), expectedCapturePort);

        helper.deferDisable = false;
        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  5000);
        QTRY_COMPARE(CaptureMode::instance()->state(), CaptureMode::State::Disconnected);
    }

    void shutdownSendsDisableBeforeBye()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &settings = Settings::instance();
        configureCaptureSettings(settings, Settings::kCaptureModeTproxy, 32308, 32309);

        QTemporaryDir socketDir;
        QVERIFY(socketDir.isValid());
        FakeHelper helper(socketDir.filePath(QStringLiteral("capture.sock")));
        QVERIFY2(helper.isListening(), qPrintable(helper.errorString()));
        CaptureMode::setSocketPathForTesting(helper.path());

        ConnectionController controller;
        controller.connect(trojanProfile(), settings);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 5000);
        QCOMPARE(helper.countOp(QStringLiteral("enable")), 1);

        CaptureMode *capture = CaptureMode::instance();
        capture->shutdown();

        QVERIFY2(helper.ops.contains(QStringLiteral("disable")),
                 "shutdown must send disable first");
        QVERIFY2(helper.ops.contains(QStringLiteral("bye")), "shutdown must send bye");
        QVERIFY2(helper.ops.indexOf(QStringLiteral("disable"))
                     < helper.ops.indexOf(QStringLiteral("bye")),
                 "disable must be sent before bye");
        QCOMPARE(capture->state(), CaptureMode::State::Disconnected);
    }

    void shutdownForExitRetainsDirtyRollbackState()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &settings = Settings::instance();
        configureCaptureSettings(settings, Settings::kCaptureModeTproxy, 34108, 34109);

        QTemporaryDir socketDir;
        QVERIFY(socketDir.isValid());
        FakeHelper helper(socketDir.filePath(QStringLiteral("capture.sock")));
        QVERIFY2(helper.isListening(), qPrintable(helper.errorString()));
        CaptureMode::setSocketPathForTesting(helper.path());
        helper.disableResponder = [](const QJsonObject &request) {
            return errorResponse(request, QStringLiteral("E-ROLLBACK"),
                                 QStringLiteral("simulated rollback failure"));
        };

        ConnectionController controller;
        QSignalSpy retainedSpy(&controller,
                               &ConnectionController::captureResidualStateRetained);
        controller.connect(trojanProfile(), settings);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected,
                                  5000);

        controller.shutdownForExit();

        QCOMPARE(controller.state(), ConnectionController::State::Disconnected);
        QVERIFY2(helper.countOp(QStringLiteral("disable")) >= 1,
                 "Shutdown must attempt capture rollback before retaining dirty state");
        QVERIFY2(controller.hasDirtyCaptureState(),
                 "Failed rollback during shutdown must retain dirty capture state");
        QVERIFY2(controller.captureState() != static_cast<int>(CaptureMode::State::Disconnected),
                 "Dirty shutdown must not hide the capture failure state");
        QVERIFY2(!controller.exitCaptureWarning().isEmpty(),
                 "Failed rollback during shutdown must expose a warning");
        QCOMPARE(retainedSpy.count(), 1);
        const QString retained = retainedSpy.at(0).at(0).toString();
        QVERIFY2(!retained.trimmed().isEmpty(), "Residual-state signal must carry a reason");
        QVERIFY2(controller.exitCaptureWarning().contains(QStringLiteral("rollback")),
                 qPrintable(controller.exitCaptureWarning()));

        helper.disableResponder = {};
        controller.cleanupCaptureResidualAsync();
        QTRY_VERIFY_WITH_TIMEOUT(!controller.hasDirtyCaptureState(), 5000);
        QVERIFY2(controller.exitCaptureWarning().isEmpty(),
                 "Successful residual cleanup must clear the shutdown warning");
    }

    void shutdownForExitClearsConfirmedRollbackState()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &settings = Settings::instance();
        configureCaptureSettings(settings, Settings::kCaptureModeTproxy, 34208, 34209);

        QTemporaryDir socketDir;
        QVERIFY(socketDir.isValid());
        FakeHelper helper(socketDir.filePath(QStringLiteral("capture.sock")));
        QVERIFY2(helper.isListening(), qPrintable(helper.errorString()));
        CaptureMode::setSocketPathForTesting(helper.path());

        ConnectionController controller;
        QSignalSpy retainedSpy(&controller,
                               &ConnectionController::captureResidualStateRetained);
        controller.connect(trojanProfile(), settings);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected,
                                  5000);

        controller.shutdownForExit();

        QCOMPARE(controller.state(), ConnectionController::State::Disconnected);
        QVERIFY2(!controller.hasDirtyCaptureState(),
                 qPrintable(QStringLiteral("Confirmed rollback must clear the dirty capture "
                                           "flag (captureState=%1 captureLastError=%2 "
                                           "warning=%3)")
                                .arg(controller.captureState())
                                .arg(static_cast<int>(
                                    CaptureMode::instance()->lastErrorCode()))
                                .arg(controller.exitCaptureWarning())));
        QVERIFY(controller.exitCaptureWarning().isEmpty());
        QCOMPARE(retainedSpy.count(), 0);
        QVERIFY2(helper.countOp(QStringLiteral("disable")) >= 1,
                 "Shutdown must request capture rollback");
    }

    void emptyCorePathFailsLocallyWithoutIpc()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &settings = Settings::instance();
        configureCaptureSettings(settings, Settings::kCaptureModeTproxy, 32408, 32409);
        settings.setCorePath(QString());

        QTemporaryDir socketDir;
        QVERIFY(socketDir.isValid());
        FakeHelper helper(socketDir.filePath(QStringLiteral("capture.sock")));
        QVERIFY2(helper.isListening(), qPrintable(helper.errorString()));
        CaptureMode::setSocketPathForTesting(helper.path());
        const CaptureMode::State stateBefore = CaptureMode::instance()->state();

        ConnectionController controller;
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);
        controller.connect(trojanProfile(), settings);
        QCOMPARE(controller.state(), ConnectionController::State::Failed);
        QCOMPARE(controller.lastErrorCode(), QStringLiteral("XE-CORE-NOPATH-020"));
        QCOMPARE(errorSpy.count(), 1);

        QTest::qWait(100);
        QVERIFY2(helper.requests.isEmpty(), "missing xrayPath must not open IPC or send requests");
        QCOMPARE(CaptureMode::instance()->state(), stateBefore);
    }

    void missingCorePathFailsLocallyWithoutIpc()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &settings = Settings::instance();
        configureCaptureSettings(settings, Settings::kCaptureModeTproxy, 32508, 32509);
        settings.setCorePath(QStringLiteral("/usr/bin/xraya-test-missing-core"));

        QTemporaryDir socketDir;
        QVERIFY(socketDir.isValid());
        FakeHelper helper(socketDir.filePath(QStringLiteral("capture.sock")));
        QVERIFY2(helper.isListening(), qPrintable(helper.errorString()));
        CaptureMode::setSocketPathForTesting(helper.path());
        const CaptureMode::State stateBefore = CaptureMode::instance()->state();

        ConnectionController controller;
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);
        controller.connect(trojanProfile(), settings);
        QCOMPARE(controller.state(), ConnectionController::State::Failed);
        QCOMPARE(controller.lastErrorCode(), QStringLiteral("XE-CORE-MISSING-021"));
        QCOMPARE(errorSpy.count(), 1);

        QTest::qWait(100);
        QVERIFY2(helper.requests.isEmpty(),
                 "missing xray core must fail locally without opening IPC");
        QCOMPARE(CaptureMode::instance()->state(), stateBefore);
    }

    void oversizedFrameCompletesPendingWithProtocolError()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());
        QTemporaryDir socketDir;
        QVERIFY(socketDir.isValid());

        QLocalServer server;
        const QString socketPath = socketDir.filePath(QStringLiteral("capture.sock"));
        QVERIFY2(server.listen(socketPath), qPrintable(server.errorString()));
        QObject::connect(&server, &QLocalServer::newConnection, &server, [&]() {
            while (server.hasPendingConnections()) {
                QLocalSocket *accepted = server.nextPendingConnection();
                accepted->write(QByteArray(70 * 1024, 'x'));
                accepted->flush();
                accepted->disconnectFromServer();
                accepted->deleteLater();
            }
        });
        CaptureMode::setSocketPathForTesting(socketPath);

        Profile profile = trojanProfile();
        BuildOptions builderOptions;
        builderOptions.socksPort = 10808;
        builderOptions.httpPort = 10809;
        builderOptions.apiPort = 10085;
        builderOptions.captureMode = ConfigBuilder::kCaptureModeTproxy;
        builderOptions.capturePort = 0;
        const BuildResult built = ConfigBuilder::build(profile, builderOptions);
        QVERIFY2(built.ok, qPrintable(built.errorCode + QStringLiteral(": ")
                                          + built.errorDetail));

        CaptureMode::Options options;
        options.socksPort = 10808;
        options.httpPort = 10809;
        options.apiPort = 10085;
        options.capturePort = 0;
        options.xrayPath = QStringLiteral("/usr/bin/xray");

        CaptureMode *capture = CaptureMode::instance();
        QSignalSpy finished(capture, &CaptureMode::enableFinished);
        capture->enableAsync(CaptureMode::Mode::Tproxy, options, built.config);
        QTRY_COMPARE_WITH_TIMEOUT(capture->state(), CaptureMode::State::Failed, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
        QCOMPARE(finished.at(0).at(2).toInt(),
                 static_cast<int>(CaptureMode::ErrorCode::ProtocolError));
        QCOMPARE(capture->lastErrorCode(), CaptureMode::ErrorCode::ProtocolError);
        server.close();
    }

    void idZeroErrorsAreSurfaced_data()
    {
        QTest::addColumn<QString>("errorCode");
        QTest::addColumn<QString>("message");
        QTest::addColumn<QString>("expectedControllerCode");
        QTest::addColumn<int>("expectedCaptureCode");
        QTest::newRow("peer rejected")
            << QStringLiteral("E-PEER") << QStringLiteral("peer rejected for test")
            << QStringLiteral("XE-CAPTURE-PEER-060")
            << static_cast<int>(CaptureMode::ErrorCode::PeerRejected);
        QTest::newRow("busy")
            << QStringLiteral("E-BUSY") << QStringLiteral("helper busy for test")
            << QStringLiteral("XE-CAPTURE-BUSY-065")
            << static_cast<int>(CaptureMode::ErrorCode::Busy);
    }

    void idZeroErrorsAreSurfaced()
    {
        QFETCH(QString, errorCode);
        QFETCH(QString, message);
        QFETCH(QString, expectedControllerCode);
        QFETCH(int, expectedCaptureCode);

        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &settings = Settings::instance();
        configureCaptureSettings(settings, Settings::kCaptureModeTproxy, 32508, 32509);

        QTemporaryDir socketDir;
        QVERIFY(socketDir.isValid());
        FakeHelper helper(socketDir.filePath(QStringLiteral("capture.sock")));
        QVERIFY2(helper.isListening(), qPrintable(helper.errorString()));
        CaptureMode::setSocketPathForTesting(helper.path());
        helper.closeAfterReply = true;
        helper.deferDisable = true;

        helper.enableResponder = [errorCode, message](const QJsonObject &) {
            QJsonObject error;
            error.insert(QStringLiteral("code"), errorCode);
            error.insert(QStringLiteral("message"), message);
            error.insert(QStringLiteral("detail"), QStringLiteral("raw detail"));
            QJsonObject reply;
            reply.insert(QStringLiteral("id"), 0);
            reply.insert(QStringLiteral("ok"), false);
            reply.insert(QStringLiteral("error"), error);
            return QList<QJsonObject>{ reply };
        };

        ConnectionController controller;
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);
        QSignalSpy unavailableSpy(CaptureMode::instance(), &CaptureMode::helperUnavailable);
        QSignalSpy logSpy(CaptureMode::instance(), &CaptureMode::logLine);

        controller.connect(trojanProfile(), settings);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Failed, 5000);
        QCOMPARE(controller.lastErrorCode(), expectedControllerCode);
        QCOMPARE(errorSpy.count(), 1);
        const QString detail = errorSpy.at(0).at(0).toString();
        QVERIFY2(detail.contains(message), qPrintable(detail));
        QVERIFY2(detail.contains(QStringLiteral("raw detail")), qPrintable(detail));
        QCOMPARE(CaptureMode::instance()->lastErrorCode(),
                 static_cast<CaptureMode::ErrorCode>(expectedCaptureCode));
        QVERIFY(CaptureMode::instance()->lastErrorMessage().contains(message));
        QCOMPARE(unavailableSpy.count(), 0);

        auto sawIgnoredResponse = [&logSpy]() {
            for (const QList<QVariant> &args : logSpy) {
                if (args.at(0).toString().contains(QStringLiteral("Ignoring response")))
                    return true;
            }
            return false;
        };
        QVERIFY2(!sawIgnoredResponse(),
                 "id=0 error must not be logged as an ignored response");

        QTRY_VERIFY_WITH_TIMEOUT(helper.countOp(QStringLiteral("disable")) >= 1, 2000);
        helper.completeDeferredDisable();
        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  5000);
    }

    void pingResponsesAreSilentAndDoNotDisturbPendingRequest()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &settings = Settings::instance();
        configureCaptureSettings(settings, Settings::kCaptureModeTproxy, 32608, 32609);

        QTemporaryDir socketDir;
        QVERIFY(socketDir.isValid());
        FakeHelper helper(socketDir.filePath(QStringLiteral("capture.sock")));
        QVERIFY2(helper.isListening(), qPrintable(helper.errorString()));
        CaptureMode::setSocketPathForTesting(helper.path());
        CaptureMode::setHeartbeatIntervalForTesting(80);

        ConnectionController controller;
        QSignalSpy captureUnavailableSpy(CaptureMode::instance(),
                                         &CaptureMode::helperUnavailable);
        QSignalSpy captureLogSpy(CaptureMode::instance(), &CaptureMode::logLine);
        QSignalSpy disableSpy(CaptureMode::instance(), &CaptureMode::disableFinished);

        controller.connect(trojanProfile(), settings);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 5000);
        const int pingsBefore = helper.countOp(QStringLiteral("ping"));
        helper.deferPing = true;
        QTRY_VERIFY_WITH_TIMEOUT(helper.countOp(QStringLiteral("ping")) > pingsBefore, 2000);
        const qint64 pingId = helper.lastPingId();
        QVERIFY(pingId > 0);
        QCOMPARE(CaptureMode::instance()->state(), CaptureMode::State::Active);
        QCOMPARE(captureUnavailableSpy.count(), 0);

        // Keep the disable request pending, then complete the older ping. Its
        // response must be handled silently and must not finish the disable.
        helper.deferDisable = true;
        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(CaptureMode::instance()->state(),
                                  CaptureMode::State::Stopping, 2000);
        QTRY_COMPARE_WITH_TIMEOUT(helper.countOp(QStringLiteral("disable")), 1, 2000);

        helper.completeDeferredPing(pingId);
        QTest::qWait(120);
        QCOMPARE(CaptureMode::instance()->state(), CaptureMode::State::Stopping);
        QCOMPARE(disableSpy.count(), 0);
        QCOMPARE(controller.state(), ConnectionController::State::Disconnecting);

        helper.completeDeferredDisable();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  5000);
        QCOMPARE(disableSpy.count(), 1);

        auto sawIgnoredResponse = [&captureLogSpy]() {
            for (const QList<QVariant> &args : captureLogSpy) {
                if (args.at(0).toString().contains(QStringLiteral("Ignoring response")))
                    return true;
            }
            return false;
        };
        QVERIFY2(!sawIgnoredResponse(), "ping response must not produce spurious log lines");
        QCOMPARE(captureUnavailableSpy.count(), 0);
    }

    void unansweredPingsSurfaceTimeout()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &settings = Settings::instance();
        configureCaptureSettings(settings, Settings::kCaptureModeTproxy, 32708, 32709);

        QTemporaryDir socketDir;
        QVERIFY(socketDir.isValid());
        FakeHelper helper(socketDir.filePath(QStringLiteral("capture.sock")));
        QVERIFY2(helper.isListening(), qPrintable(helper.errorString()));
        CaptureMode::setSocketPathForTesting(helper.path());
        CaptureMode::setHeartbeatIntervalForTesting(30);

        ConnectionController controller;
        QSignalSpy unavailableSpy(CaptureMode::instance(), &CaptureMode::helperUnavailable);

        controller.connect(trojanProfile(), settings);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 5000);
        const int acknowledged = helper.countOp(QStringLiteral("ping"));
        helper.deferPing = true;
        QTRY_VERIFY_WITH_TIMEOUT(helper.countOp(QStringLiteral("ping")) >= acknowledged + 2, 2000);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Failed, 5000);
        QCOMPARE(controller.lastErrorCode(), QStringLiteral("XE-CAPTURE-TIMEOUT-062"));
        QTRY_VERIFY_WITH_TIMEOUT(unavailableSpy.count() >= 1, 1000);
        bool heartbeatReason = false;
        for (const QList<QVariant> &args : unavailableSpy) {
            if (args.at(0).toString().contains(QStringLiteral("heartbeat")))
                heartbeatReason = true;
        }
        QVERIFY2(heartbeatReason, "heartbeat timeout must surface through helperUnavailable");

        helper.deferPing = false;
        QTRY_COMPARE_WITH_TIMEOUT(CaptureMode::instance()->state(),
                                  CaptureMode::State::Disconnected, 5000);
        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  5000);
    }

    void coreExitedTailIsSurfacedInLastMessageAndLog()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &settings = Settings::instance();
        configureCaptureSettings(settings, Settings::kCaptureModeTproxy, 32808, 32809);

        QTemporaryDir socketDir;
        QVERIFY(socketDir.isValid());
        FakeHelper helper(socketDir.filePath(QStringLiteral("capture.sock")));
        QVERIFY2(helper.isListening(), qPrintable(helper.errorString()));
        CaptureMode::setSocketPathForTesting(helper.path());

        ConnectionController controller;
        QSignalSpy errorSpy(&controller, &ConnectionController::errorOccurred);
        QSignalSpy captureLogSpy(CaptureMode::instance(), &CaptureMode::logLine);
        QSignalSpy coreExitedSpy(CaptureMode::instance(), &CaptureMode::coreExited);
        QString failedLastMessage;
        int failedLastError = static_cast<int>(CaptureMode::ErrorCode::None);
        QObject::connect(CaptureMode::instance(), &CaptureMode::stateChanged, &controller,
                         [&](CaptureMode::State state) {
                             if (state == CaptureMode::State::Failed
                                 && failedLastMessage.isEmpty()) {
                                 failedLastMessage =
                                     CaptureMode::instance()->lastErrorMessage();
                                 failedLastError =
                                     static_cast<int>(CaptureMode::instance()->lastErrorCode());
                             }
                         });

        controller.connect(trojanProfile(), settings);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 5000);

        helper.sendFrame(CaptureIpc::buildEvent(
            QStringLiteral("log"),
            QJsonObject{ { QStringLiteral("message"),
                           QStringLiteral("helper log line gamma") } }));
        auto sawLog = [&captureLogSpy](const QString &needle) {
            for (const QList<QVariant> &args : captureLogSpy) {
                if (args.at(0).toString().contains(needle))
                    return true;
            }
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(sawLog(QStringLiteral("helper log line gamma")), 2000);
        QCOMPARE(CaptureMode::instance()->state(), CaptureMode::State::Active);
        QCOMPARE(controller.state(), ConnectionController::State::Connected);

        QJsonObject exited;
        exited.insert(QStringLiteral("id"), 0);
        exited.insert(QStringLiteral("event"), QStringLiteral("coreExited"));
        exited.insert(QStringLiteral("exitCode"), 9);
        exited.insert(QStringLiteral("rollbackOk"), true);
        exited.insert(QStringLiteral("tail"),
                      QStringLiteral("xray line alpha\nxray line beta"));
        helper.sendFrame(exited);

        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Failed, 5000);
        QCOMPARE(failedLastError, static_cast<int>(CaptureMode::ErrorCode::CoreFailed));
        QVERIFY2(failedLastMessage.contains(QStringLiteral("xray line alpha")),
                 qPrintable(failedLastMessage));
        QVERIFY2(failedLastMessage.contains(QStringLiteral("xray line beta")),
                 qPrintable(failedLastMessage));
        QVERIFY2(errorSpy.count() >= 1, "controller must report the core exit");
        const QString controllerDetail = errorSpy.at(0).at(0).toString();
        QVERIFY2(controllerDetail.contains(QStringLiteral("xray line alpha")),
                 qPrintable(controllerDetail));
        QTRY_VERIFY_WITH_TIMEOUT(coreExitedSpy.count() >= 1, 2000);
        QCOMPARE(coreExitedSpy.at(0).at(0).toInt(), 9);
        QVERIFY2(sawLog(QStringLiteral("xray line alpha")),
                 "coreExited tail must be emitted through logLine");

        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  5000);
    }

    void coreExitedMissingRollbackOkIsRollbackFailure()
    {
        ScopedDataRoot root;
        QVERIFY(root.isValid());

        Settings &settings = Settings::instance();
        configureCaptureSettings(settings, Settings::kCaptureModeTproxy, 32608, 32609);

        QTemporaryDir socketDir;
        QVERIFY(socketDir.isValid());
        FakeHelper helper(socketDir.filePath(QStringLiteral("capture.sock")));
        QVERIFY2(helper.isListening(), qPrintable(helper.errorString()));
        CaptureMode::setSocketPathForTesting(helper.path());

        ConnectionController controller;
        int failedLastError = static_cast<int>(CaptureMode::ErrorCode::None);
        QObject::connect(CaptureMode::instance(), &CaptureMode::stateChanged, &controller,
                         [&](CaptureMode::State state) {
                             if (state == CaptureMode::State::Failed
                                 && failedLastError
                                        == static_cast<int>(CaptureMode::ErrorCode::None)) {
                                 failedLastError = static_cast<int>(
                                     CaptureMode::instance()->lastErrorCode());
                             }
                         });
        controller.connect(trojanProfile(), settings);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Connected, 5000);

        QJsonObject exited;
        exited.insert(QStringLiteral("id"), 0);
        exited.insert(QStringLiteral("event"), QStringLiteral("coreExited"));
        exited.insert(QStringLiteral("exitCode"), 9);
        helper.sendFrame(exited);

        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Failed, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(failedLastError,
                                  static_cast<int>(CaptureMode::ErrorCode::RollbackFailed), 5000);

        controller.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ConnectionController::State::Disconnected,
                                  5000);
    }
};

XRAYA_REGISTER_TEST(CaptureConnectionControllerTest)

#include "test_capture_connection_controller.moc"
