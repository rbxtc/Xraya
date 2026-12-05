
#include "ShareUri.h"
#include "UriParser.h"

#include "test_registry.h"

#include <QtTest>

class ShareUriTest : public QObject
{
    Q_OBJECT

private slots:
    void vlessRealityRoundTrip();
    void trojanGrpcRoundTrip();
    void shadowsocksRoundTrip();
    void hysteria2RoundTrip();
    void vmessRoundTrip();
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
