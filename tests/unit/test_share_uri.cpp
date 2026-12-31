
#include "ShareUri.h"
#include "UriParser.h"

#include "test_registry.h"

#include <QByteArray>
#include <QJsonObject>
#include <QUrl>

#include <QtTest>

class ShareUriTest : public QObject
{
    Q_OBJECT

private slots:
    void vlessRealityRoundTrip();
    void vlessTcpRealityRoundTrip();
    void trojanGrpcRoundTrip();
    void shadowsocksRoundTrip();
    void shadowsocksPaddedBase64RoundTrip();
    void shadowsocksPercentEncodedBase64Imports();
    void hysteria2RoundTrip();
    void vmessRoundTrip();
    void vmessGrpcMultiModeRoundTrip();
    void vmessLegacyQueryStreamRoundTrip();
    void vmessLegacyAliasesRoundTrip();
    void vlessXhttpRoundTrip();
    void vmessXhttpRoundTrip();
    void proxyStreamRoundTrip_data();
    void proxyStreamRoundTrip();
    void proxyRejectsSelfLoop();
    void socksRoundTrip();
    void unsupportedReturnsEmpty();
};

void ShareUriTest::vlessRealityRoundTrip()
{
    Profile p;
    p.name = QStringLiteral("东京 · REALITY");
    p.protocol = Protocol::Vless;
    p.server = QStringLiteral("jp.example.com");
    p.port = 443;
    p.credentialId = QStringLiteral("11111111-2222-3333-4444-555555555555");
    p.transport = Transport::Ws;
    p.security = Security::Reality;
    p.wsPath = QStringLiteral("/ws");
    p.wsHost = QStringLiteral("cdn.example.com");
    p.sni = QStringLiteral("www.example.com");
    p.fingerprint = QStringLiteral("chrome");
    p.publicKey = QStringLiteral("PUBKEY_ABC");
    p.shortId = QStringLiteral("0123abcd");
    p.spiderX = QStringLiteral("/spx");
    p.flow = QStringLiteral("xtls-rprx-vision");
    p.alpn = {QStringLiteral("h2"), QStringLiteral("http/1.1")};

    const QString uri = ShareUri::build(p);
    QVERIFY(uri.startsWith(QStringLiteral("vless://")));
    const UriParser::ParseOutcome outcome = UriParser::parse(uri);
    QVERIFY2(outcome.ok, qPrintable(outcome.error.detail));
    const Profile &q = outcome.profile;
    QCOMPARE(q.protocol, Protocol::Vless);
    QCOMPARE(q.server, p.server);
    QCOMPARE(q.port, p.port);
    QCOMPARE(q.credentialId, p.credentialId);
    QCOMPARE(q.transport, Transport::Ws);
    QCOMPARE(q.security, Security::Reality);
    QCOMPARE(q.wsPath, p.wsPath);
    QCOMPARE(q.wsHost, p.wsHost);
    QCOMPARE(q.sni, p.sni);
    QCOMPARE(q.publicKey, p.publicKey);
    QCOMPARE(q.shortId, p.shortId);
    QCOMPARE(q.spiderX, p.spiderX);
    QCOMPARE(q.flow, p.flow);
    QCOMPARE(q.alpn, p.alpn);
    QCOMPARE(q.name, p.name);
    QVERIFY2(!q.supported,
             "WS + REALITY must remain marked unsupported after round-trip");
    QVERIFY2(!q.unsupportedReason.isEmpty(),
             "Unsupported WS + REALITY must carry a reason");
}

void ShareUriTest::vlessTcpRealityRoundTrip()
{
    Profile p;
    p.name = QStringLiteral("TCP REALITY");
    p.protocol = Protocol::Vless;
    p.server = QStringLiteral("jp.example.com");
    p.port = 443;
    p.credentialId = QStringLiteral("11111111-2222-3333-4444-555555555555");
    p.transport = Transport::Tcp;
    p.security = Security::Reality;
    p.sni = QStringLiteral("www.example.com");
    p.fingerprint = QStringLiteral("chrome");
    p.publicKey = QStringLiteral("PUBKEY_ABC");
    p.shortId = QStringLiteral("0123abcd");
    p.spiderX = QStringLiteral("/spx");

    const UriParser::ParseOutcome outcome = UriParser::parse(ShareUri::build(p));
    QVERIFY2(outcome.ok, qPrintable(outcome.error.detail));
    const Profile &q = outcome.profile;
    QCOMPARE(q.transport, Transport::Tcp);
    QCOMPARE(q.security, Security::Reality);
    QCOMPARE(q.publicKey, p.publicKey);
    QVERIFY2(q.supported, "TCP + REALITY is a supported combination");
}

void ShareUriTest::trojanGrpcRoundTrip()
{
    Profile p;
    p.name = QStringLiteral("Trojan gRPC");
    p.protocol = Protocol::Trojan;
    p.server = QStringLiteral("tr.example.com");
    p.port = 8443;
    p.credentialPw = QStringLiteral("p@ss word");
    p.transport = Transport::Grpc;
    p.security = Security::Tls;
    p.grpcServiceName = QStringLiteral("GunService");
    p.grpcMultiMode = true;
    p.sni = QStringLiteral("tr.example.com");

    const UriParser::ParseOutcome outcome = UriParser::parse(ShareUri::build(p));
    QVERIFY2(outcome.ok, qPrintable(outcome.error.detail));
    const Profile &q = outcome.profile;
    QCOMPARE(q.protocol, Protocol::Trojan);
    QCOMPARE(q.credentialPw, p.credentialPw);
    QCOMPARE(q.transport, Transport::Grpc);
    QCOMPARE(q.grpcServiceName, p.grpcServiceName);
    QCOMPARE(q.grpcMultiMode, true);
    QCOMPARE(q.name, p.name);
}

void ShareUriTest::shadowsocksRoundTrip()
{
    Profile p;
    p.name = QStringLiteral("SS");
    p.protocol = Protocol::Shadowsocks;
    p.server = QStringLiteral("ss.example.com");
    p.port = 8388;
    p.ssMethod = QStringLiteral("aes-128-gcm");
    p.credentialPw = QStringLiteral("secret+/=");

    const UriParser::ParseOutcome outcome = UriParser::parse(ShareUri::build(p));
    QVERIFY2(outcome.ok, qPrintable(outcome.error.detail));
    QCOMPARE(outcome.profile.protocol, Protocol::Shadowsocks);
    QCOMPARE(outcome.profile.ssMethod, p.ssMethod);
    QCOMPARE(outcome.profile.credentialPw, p.credentialPw);
    QCOMPARE(outcome.profile.name, p.name);
}

void ShareUriTest::shadowsocksPaddedBase64RoundTrip()
{
    Profile p;
    p.name = QStringLiteral("SS padded");
    p.protocol = Protocol::Shadowsocks;
    p.server = QStringLiteral("ss.example.com");
    p.port = 8388;
    p.ssMethod = QStringLiteral("aes-128-gcm");
    p.credentialPw = QStringLiteral("pass1");

    const QString uri = ShareUri::build(p);
    QVERIFY2(!uri.contains(QStringLiteral("%3D")),
             "URL-safe SS export must not emit percent-encoded padding");
    const UriParser::ParseOutcome outcome = UriParser::parse(uri);
    QVERIFY2(outcome.ok, qPrintable(outcome.error.detail));
    QCOMPARE(outcome.profile.protocol, Protocol::Shadowsocks);
    QCOMPARE(outcome.profile.ssMethod, p.ssMethod);
    QCOMPARE(outcome.profile.credentialPw, p.credentialPw);
}

void ShareUriTest::shadowsocksPercentEncodedBase64Imports()
{
    const QByteArray standard =
        QByteArray("aes-128-gcm:pass1").toBase64(QByteArray::Base64Encoding);
    QVERIFY2(standard.endsWith('='), "Fixture password must produce Base64 padding");
    const QString encoded =
        QString::fromLatin1(QUrl::toPercentEncoding(QString::fromLatin1(standard)));
    const QString uri =
        QStringLiteral("ss://%1@ss.example.com:8388#Legacy padded").arg(encoded);
    QVERIFY2(uri.contains(QStringLiteral("%3D")),
             "Legacy SS URI must contain percent-encoded padding");

    const UriParser::ParseOutcome outcome = UriParser::parse(uri);
    QVERIFY2(outcome.ok, qPrintable(outcome.error.detail));
    QCOMPARE(outcome.profile.ssMethod, QStringLiteral("aes-128-gcm"));
    QCOMPARE(outcome.profile.credentialPw, QStringLiteral("pass1"));
}

void ShareUriTest::hysteria2RoundTrip()
{
    Profile p;
    p.name = QStringLiteral("HY2");
    p.protocol = Protocol::Hysteria2;
    p.server = QStringLiteral("hy.example.com");
    p.port = 443;
    p.credentialPw = QStringLiteral("hy-pass");
    p.sni = QStringLiteral("hy.example.com");

    const UriParser::ParseOutcome outcome = UriParser::parse(ShareUri::build(p));
    QVERIFY2(outcome.ok, qPrintable(outcome.error.detail));
    QCOMPARE(outcome.profile.protocol, Protocol::Hysteria2);
    QCOMPARE(outcome.profile.credentialPw, p.credentialPw);
    QCOMPARE(outcome.profile.name, p.name);
}

void ShareUriTest::vmessRoundTrip()
{
    Profile p;
    p.name = QStringLiteral("VMess TLS");
    p.protocol = Protocol::Vmess;
    p.server = QStringLiteral("vm.example.com");
    p.port = 443;
    p.credentialId = QStringLiteral("11111111-2222-3333-4444-555555555555");
    p.encryption = QStringLiteral("auto");
    p.transport = Transport::Ws;
    p.security = Security::Tls;
    p.wsPath = QStringLiteral("/ray");
    p.wsHost = QStringLiteral("vm.example.com");
    p.alpn = {QStringLiteral("h2")};

    const UriParser::ParseOutcome outcome = UriParser::parse(ShareUri::build(p));
    QVERIFY2(outcome.ok, qPrintable(outcome.error.detail));
    QCOMPARE(outcome.profile.protocol, Protocol::Vmess);
    QCOMPARE(outcome.profile.credentialId, p.credentialId);
    QCOMPARE(outcome.profile.transport, Transport::Ws);
    QCOMPARE(outcome.profile.security, Security::Tls);
    QCOMPARE(outcome.profile.wsPath, p.wsPath);
    QCOMPARE(outcome.profile.name, p.name);
}

void ShareUriTest::vmessGrpcMultiModeRoundTrip()
{
    Profile p;
    p.name = QStringLiteral("VMess gRPC multi");
    p.protocol = Protocol::Vmess;
    p.server = QStringLiteral("vm.example.com");
    p.port = 443;
    p.credentialId = QStringLiteral("11111111-2222-3333-4444-555555555555");
    p.encryption = QStringLiteral("auto");
    p.transport = Transport::Grpc;
    p.security = Security::Tls;
    p.grpcServiceName = QStringLiteral("GunService");
    p.grpcMultiMode = true;
    p.sni = QStringLiteral("vm.example.com");

    const UriParser::ParseOutcome outcome = UriParser::parse(ShareUri::build(p));
    QVERIFY2(outcome.ok, qPrintable(outcome.error.detail));
    const Profile &q = outcome.profile;
    QCOMPARE(q.transport, Transport::Grpc);
    QCOMPARE(q.grpcServiceName, p.grpcServiceName);
    QVERIFY2(q.grpcMultiMode, "VMess gRPC multiMode must survive share URI round-trip");
}

void ShareUriTest::vmessLegacyQueryStreamRoundTrip()
{
    const QByteArray credential("auto:11111111-2222-3333-4444-555555555555");
    const QString uri = QStringLiteral(
        "vmess://%1@vm.example.com:443"
        "?type=grpc&security=tls&serviceName=LegacySvc&mode=multi&sni=vm.example.com#Legacy")
        .arg(QString::fromLatin1(credential.toBase64()));
    const UriParser::ParseOutcome outcome = UriParser::parse(uri);
    QVERIFY2(outcome.ok, qPrintable(outcome.error.detail));
    const Profile &q = outcome.profile;
    QCOMPARE(q.transport, Transport::Grpc);
    QCOMPARE(q.security, Security::Tls);
    QCOMPARE(q.grpcServiceName, QStringLiteral("LegacySvc"));
    QVERIFY2(q.grpcMultiMode, "Legacy VMess query mode=multi must be retained");
    QCOMPARE(q.sni, QStringLiteral("vm.example.com"));
}

void ShareUriTest::vmessLegacyAliasesRoundTrip()
{
    const QByteArray credential("auto:11111111-2222-3333-4444-555555555555");
    const QString uri = QStringLiteral(
        "vmess://%1@vm.example.com:443"
        "?obfs=websocket&tls=1&peer=edge.example.com&obfsParam=cdn.example.com"
        "&path=/legacy#LegacyAlias")
        .arg(QString::fromLatin1(credential.toBase64()));
    const UriParser::ParseOutcome outcome = UriParser::parse(uri);
    QVERIFY2(outcome.ok, qPrintable(outcome.error.detail));
    const Profile &q = outcome.profile;
    QCOMPARE(q.transport, Transport::Ws);
    QCOMPARE(q.security, Security::Tls);
    QCOMPARE(q.wsPath, QStringLiteral("/legacy"));
    QCOMPARE(q.wsHost, QStringLiteral("cdn.example.com"));
    QCOMPARE(q.sni, QStringLiteral("edge.example.com"));
}

void ShareUriTest::vlessXhttpRoundTrip()
{
    Profile p;
    p.name = QStringLiteral("VLESS XHTTP");
    p.protocol = Protocol::Vless;
    p.server = QStringLiteral("x.example.com");
    p.port = 443;
    p.credentialId = QStringLiteral("11111111-2222-3333-4444-555555555555");
    p.transport = Transport::Xhttp;
    p.security = Security::Tls;
    p.sni = QStringLiteral("x.example.com");
    p.xhttpMode = QStringLiteral("stream-one");
    p.xhttpPath = QStringLiteral("/x");
    p.xhttpHost = QStringLiteral("edge.example.com");
    QJsonObject xmux;
    xmux.insert(QStringLiteral("maxConnections"), 4);
    p.xhttpExtra.insert(QStringLiteral("xPaddingBytes"), 100);
    p.xhttpExtra.insert(QStringLiteral("xPaddingObfsMode"), true);
    p.xhttpExtra.insert(QStringLiteral("xPaddingMethod"), QStringLiteral("tokenish"));
    p.xhttpExtra.insert(QStringLiteral("xmux"), xmux);

    const QString uri = ShareUri::build(p);
    QVERIFY2(uri.contains(QStringLiteral("extra=")), "XHTTP share URI must export extra");
    const UriParser::ParseOutcome outcome = UriParser::parse(uri);
    QVERIFY2(outcome.ok, qPrintable(outcome.error.detail));
    const Profile &q = outcome.profile;
    QCOMPARE(q.transport, Transport::Xhttp);
    QCOMPARE(q.xhttpMode, p.xhttpMode);
    QCOMPARE(q.xhttpPath, p.xhttpPath);
    QCOMPARE(q.xhttpHost, p.xhttpHost);
    QCOMPARE(q.xhttpExtra.value(QStringLiteral("xPaddingBytes")).toInt(), 100);
    QCOMPARE(q.xhttpExtra.value(QStringLiteral("xPaddingObfsMode")).toBool(), true);
    QCOMPARE(q.xhttpExtra.value(QStringLiteral("xPaddingMethod")).toString(),
             QStringLiteral("tokenish"));
    QCOMPARE(q.xhttpExtra.value(QStringLiteral("xmux")).toObject()
                 .value(QStringLiteral("maxConnections")).toInt(),
             4);
}

void ShareUriTest::vmessXhttpRoundTrip()
{
    Profile p;
    p.name = QStringLiteral("VMess XHTTP");
    p.protocol = Protocol::Vmess;
    p.server = QStringLiteral("vx.example.com");
    p.port = 443;
    p.credentialId = QStringLiteral("11111111-2222-3333-4444-555555555555");
    p.encryption = QStringLiteral("auto");
    p.transport = Transport::Xhttp;
    p.security = Security::Tls;
    p.sni = QStringLiteral("vx.example.com");
    p.xhttpMode = QStringLiteral("packet-up");
    p.xhttpPath = QStringLiteral("/vx");
    p.xhttpHost = QStringLiteral("vx.example.com");
    p.xhttpExtra.insert(QStringLiteral("xPaddingBytes"), 64);

    const UriParser::ParseOutcome outcome = UriParser::parse(ShareUri::build(p));
    QVERIFY2(outcome.ok, qPrintable(outcome.error.detail));
    const Profile &q = outcome.profile;
    QCOMPARE(q.transport, Transport::Xhttp);
    QCOMPARE(q.xhttpMode, p.xhttpMode);
    QCOMPARE(q.xhttpPath, p.xhttpPath);
    QCOMPARE(q.xhttpHost, p.xhttpHost);
    QCOMPARE(q.xhttpExtra.value(QStringLiteral("xPaddingBytes")).toInt(), 64);
}

void ShareUriTest::proxyStreamRoundTrip_data()
{
    QTest::addColumn<int>("protocol");
    QTest::newRow("ss") << int(Protocol::Shadowsocks);
    QTest::newRow("http") << int(Protocol::Http);
    QTest::newRow("socks") << int(Protocol::Socks);
}

void ShareUriTest::proxyStreamRoundTrip()
{
    QFETCH(int, protocol);
    Profile p;
    p.name = QStringLiteral("Test #1");
    p.protocol = static_cast<Protocol>(protocol);
    p.server = QStringLiteral("2001:db8::10");
    p.port = 8443;
    if (p.protocol == Protocol::Shadowsocks)
        p.ssMethod = QStringLiteral("aes-128-gcm");
    else
        p.credentialId = QStringLiteral("unit:name@1");
    p.credentialPw = QStringLiteral("test+/=:1%23");
    p.transport = Transport::Ws;
    p.security = Security::Tls;
    p.wsPath = QStringLiteral("/unit%2Ftest?q=1&b=two");
    p.wsHost = QStringLiteral("ws.invalid");
    p.sni = QStringLiteral("tls.invalid");
    const auto outcome = UriParser::parse(ShareUri::build(p));
    QVERIFY2(outcome.ok, qPrintable(outcome.error.detail));
    const auto &node = outcome.profile;
    QCOMPARE(node.protocol, p.protocol);
    QCOMPARE(node.server, p.server);
    QCOMPARE(node.transport, p.transport);
    QCOMPARE(node.security, p.security);
    QCOMPARE(node.wsPath, p.wsPath);
    QCOMPARE(node.wsHost, p.wsHost);
    QCOMPARE(node.sni, p.sni);
    QCOMPARE(node.name, p.name);
    QVERIFY(node.credentialId == p.credentialId && node.credentialPw == p.credentialPw);
}

void ShareUriTest::proxyRejectsSelfLoop()
{
    for (const auto &uri : {QStringLiteral("socks://127.0.0.1:10808"),
                            QStringLiteral("http://[::1]:10809")}) {
        const auto result = UriParser::parse(uri);
        QVERIFY(!result.ok);
        QCOMPARE(result.error.field, QStringLiteral("server"));
    }
}

void ShareUriTest::socksRoundTrip()
{
    Profile p;
    p.name = QStringLiteral("SOCKS");
    p.protocol = Protocol::Socks;
    p.server = QStringLiteral("127.0.0.1");
    p.port = 1080;
    p.credentialId = QStringLiteral("user");
    p.credentialPw = QStringLiteral("pass");

    const UriParser::ParseOutcome outcome = UriParser::parse(ShareUri::build(p));
    QVERIFY2(outcome.ok, qPrintable(outcome.error.detail));
    QCOMPARE(outcome.profile.protocol, Protocol::Socks);
    QCOMPARE(outcome.profile.server, p.server);
    QCOMPARE(outcome.profile.port, p.port);
    QCOMPARE(outcome.profile.credentialId, p.credentialId);
    QCOMPARE(outcome.profile.credentialPw, p.credentialPw);
}

void ShareUriTest::unsupportedReturnsEmpty()
{
    Profile p;
    p.protocol = Protocol::Tuic;
    p.server = QStringLiteral("t.example.com");
    p.port = 443;
    QVERIFY(ShareUri::build(p).isEmpty());
}

XRAYA_REGISTER_TEST(ShareUriTest)
#include "test_share_uri.moc"
