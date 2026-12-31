
#include "ClashSubset.h"
#include "Profile.h"
#include "SingBoxSubset.h"
#include "SubscriptionDecoder.h"
#include "UriParser.h"
#include "YamlLite.h"

#include "test_registry.h"
#include "test_support.h"

#include <QtTest>

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace {

using XrayaTestSupport::dataFile;
using XrayaTestSupport::readText;

const UriParser::LineResult *findByName(const UriParser::ParsedSubscription &parsed,
                                        const QString &name)
{
    for (const auto &node : parsed.nodes) {
        if (node.outcome.profile.name == name) {
            return &node;
        }
    }
    return nullptr;
}

QStringList allNames(const UriParser::ParsedSubscription &parsed)
{
    QStringList names;
    for (const auto &node : parsed.nodes) {
        names << node.outcome.profile.name;
    }
    return names;
}

QString vmessUri(const QJsonObject &object)
{
    return QStringLiteral("vmess://")
           + QString::fromLatin1(
               QJsonDocument(object).toJson(QJsonDocument::Compact).toBase64());
}

} // namespace

class YamlLiteTest : public QObject
{
    Q_OBJECT

private slots:
    void basicNesting()
    {
        const QString yaml = QStringLiteral(
            "top:\n"
            "  a: 1\n"
            "  b:\n"
            "    c: hello\n"
            "  a: 2\n");
        const auto doc = YamlLite::parse(yaml);
        QVERIFY2(doc.ok, qPrintable(doc.errorDetail));
        QVERIFY(doc.root.isMap());
        const auto *top = doc.root.find(QStringLiteral("top"));
        QVERIFY(top != nullptr);
        QVERIFY(top->isMap());
        QCOMPARE(top->find(QStringLiteral("a"))->asString(), QStringLiteral("2"));
        QCOMPARE(top->find(QStringLiteral("b"))->find(QStringLiteral("c"))->asString(),
                 QStringLiteral("hello"));
    }

    void sequenceWithInlineMap()
    {
        const QString yaml = QStringLiteral(
            "proxies:\n"
            "  - name: a\n"
            "    port: 1\n"
            "  - name: b\n"
            "    port: 2\n");
        const auto doc = YamlLite::parse(yaml);
        QVERIFY2(doc.ok, qPrintable(doc.errorDetail));
        const auto *proxies = doc.root.find(QStringLiteral("proxies"));
        QVERIFY(proxies != nullptr);
        QVERIFY(proxies->isSeq());
        QCOMPARE(proxies->items().size(), 2);
        QCOMPARE(proxies->items().at(0).find(QStringLiteral("name"))->asString(),
                 QStringLiteral("a"));
        QCOMPARE(proxies->items().at(0).find(QStringLiteral("port"))->asString(),
                 QStringLiteral("1"));
        QCOMPARE(proxies->items().at(1).find(QStringLiteral("name"))->asString(),
                 QStringLiteral("b"));
    }

    void flowCollections()
    {
        const QString yaml = QStringLiteral(
            "alpn: [h2, http/1.1]\n"
            "opts: {path: /x, host: a.com}\n"
            "multi: [a,\n"
            "        b,\n"
            "        c]\n");
        const auto doc = YamlLite::parse(yaml);
        QVERIFY2(doc.ok, qPrintable(doc.errorDetail));

        const auto *alpn = doc.root.find(QStringLiteral("alpn"));
        QVERIFY(alpn->isSeq());
        QCOMPARE(alpn->items().size(), 2);
        QCOMPARE(alpn->items().at(1).asString(), QStringLiteral("http/1.1"));

        const auto *opts = doc.root.find(QStringLiteral("opts"));
        QVERIFY(opts->isMap());
        QCOMPARE(opts->find(QStringLiteral("path"))->asString(), QStringLiteral("/x"));

        const auto *multi = doc.root.find(QStringLiteral("multi"));
        QVERIFY(multi->isSeq());
        QCOMPARE(multi->items().size(), 3);
        QCOMPARE(multi->items().at(2).asString(), QStringLiteral("c"));
    }

    void quotingAndComments()
    {
        const QString yaml = QStringLiteral(
            "a: 'it''s # not comment'\n"
            "b: \"line1\\nline2\"\n"
            "c: value # real comment\n"
            "d: a#b\n");
        const auto doc = YamlLite::parse(yaml);
        QVERIFY2(doc.ok, qPrintable(doc.errorDetail));
        QCOMPARE(doc.root.find(QStringLiteral("a"))->asString(),
                 QStringLiteral("it's # not comment"));
        QCOMPARE(doc.root.find(QStringLiteral("b"))->asString(),
                 QStringLiteral("line1\nline2"));
        QCOMPARE(doc.root.find(QStringLiteral("c"))->asString(), QStringLiteral("value"));
        QCOMPARE(doc.root.find(QStringLiteral("d"))->asString(), QStringLiteral("a#b"));
    }

    void numbersStayStrings()
    {
        const QString yaml = QStringLiteral("port: 443\npassword: 0123\nzero: 0\n");
        const auto doc = YamlLite::parse(yaml);
        QVERIFY2(doc.ok, qPrintable(doc.errorDetail));
        QVERIFY(doc.root.find(QStringLiteral("port"))->isString());
        QCOMPARE(doc.root.find(QStringLiteral("password"))->asString(), QStringLiteral("0123"));
        int port = 0;
        QVERIFY(doc.root.find(QStringLiteral("port"))->asInt(&port));
        QCOMPARE(port, 443);
    }

    void unsupportedSyntaxFailsLoudly()
    {
        const auto anchors = YamlLite::parse(QStringLiteral("a: &x 1\nb: *x\n"));
        QVERIFY(!anchors.ok);
        QVERIFY(!anchors.errorDetail.isEmpty());

        const auto merge = YamlLite::parse(QStringLiteral("base: {a: 1}\nchild:\n  <<: *base\n"));
        QVERIFY(!merge.ok);

        const auto blockScalar = YamlLite::parse(QStringLiteral("a: |\n  text\n"));
        QVERIFY(!blockScalar.ok);
    }

    void badIndentReportsLine()
    {
        const QString yaml = QStringLiteral(
            "a: 1\n"
            "   b: 2\n");
        const auto doc = YamlLite::parse(yaml);
        QVERIFY(!doc.ok);
        QVERIFY(doc.errorLine > 0);
    }

    void unclosedFlowFails()
    {
        const auto doc = YamlLite::parse(QStringLiteral("a: [1, 2\nb: 3\n"));
        QVERIFY(!doc.ok);
    }

    void tabIndentRejected()
    {
        const auto doc = YamlLite::parse(QStringLiteral("a:\n\tb: 1\n"));
        QVERIFY(!doc.ok);
    }
};

class ClashSubscriptionTest : public QObject
{
    Q_OBJECT

private:
    UriParser::ParsedSubscription m_parsed;
    QString m_decodeError;
    QString m_decodeDetail;

private slots:
    void initTestCase()
    {
        const QString body = readText(dataFile(QStringLiteral("sub_clash_mixed.yaml")));
        QVERIFY2(!body.isEmpty(), "缺少 tests/data/sub_clash_mixed.yaml");
        m_parsed = UriParser::parseLines(body, &m_decodeError, &m_decodeDetail);
    }

    void subscriptionIsRecognized()
    {
        QVERIFY2(m_decodeError.isEmpty(),
                 qPrintable(QStringLiteral("Clash 订阅被判成格式错误：%1 %2")
                                .arg(m_decodeError, m_decodeDetail)));
        QCOMPARE(m_parsed.sourceFormat, UriParser::ParsedSubscription::SourceFormat::ClashYaml);
        QVERIFY(m_parsed.nodes.size() >= 9);
    }

    void vlessRealityGrpc()
    {
        const auto *node = findByName(m_parsed, QStringLiteral("🇭🇰 香港-REALITY-grpc"));
        QVERIFY2(node != nullptr, qPrintable(allNames(m_parsed).join(QStringLiteral(" | "))));
        const Profile &p = node->outcome.profile;
        QCOMPARE(p.protocol, Protocol::Vless);
        QCOMPARE(p.server, QStringLiteral("hk1.example.com"));
        QCOMPARE(p.port, 443);
        QCOMPARE(p.credentialId, QStringLiteral("11111111-2222-4333-8444-555555555555"));
        QCOMPARE(p.transport, Transport::Grpc);
        QCOMPARE(p.grpcServiceName, QStringLiteral("mygrpc"));
        QCOMPARE(p.security, Security::Reality);
        QCOMPARE(p.publicKey, QStringLiteral("nvHo50Qb3yfop-E4H215Lh6YMvPgX7yAxh-GRGMGmBc"));
        QCOMPARE(p.shortId, QStringLiteral("a1b2c3d4"));
        QCOMPARE(p.fingerprint, QStringLiteral("chrome"));
        QCOMPARE(p.flow, QStringLiteral("xtls-rprx-vision"));
        QVERIFY(p.supported);
    }

    void vlessTlsWs()
    {
        const auto *node = findByName(m_parsed, QStringLiteral("日本-TLS-ws"));
        QVERIFY(node != nullptr);
        const Profile &p = node->outcome.profile;
        QCOMPARE(p.transport, Transport::Ws);
        QCOMPARE(p.wsPath, QStringLiteral("/ws/path"));
        QCOMPARE(p.wsHost, QStringLiteral("cdn.example.com"));
        QCOMPARE(p.sni, QStringLiteral("jp2.example.com"));
        QCOMPARE(p.security, Security::Tls);
        QCOMPARE(p.alpn, QStringList({QStringLiteral("h2"), QStringLiteral("http/1.1")}));
        QVERIFY(p.supported);
    }

    void vmessAlterIdDowngraded()
    {
        const auto *node = findByName(m_parsed, QStringLiteral("新加坡-vmess-ws"));
        QVERIFY(node != nullptr);
        const Profile &p = node->outcome.profile;
        QCOMPARE(p.protocol, Protocol::Vmess);
        QCOMPARE(p.alterId, 0);
        QCOMPARE(p.encryption, QStringLiteral("auto"));
        QCOMPARE(p.transport, Transport::Ws);
        QVERIFY(!node->outcome.warnings.isEmpty());
    }

    void trojanPasswordKeptVerbatim()
    {
        const auto *node = findByName(m_parsed, QStringLiteral("台湾-trojan-ws"));
        QVERIFY(node != nullptr);
        const Profile &p = node->outcome.profile;
        QCOMPARE(p.protocol, Protocol::Trojan);
        QCOMPARE(p.credentialPw, QStringLiteral("trojan#pass\"word"));
        QCOMPARE(p.security, Security::Tls);
        QCOMPARE(p.transport, Transport::Ws);
        bool sawDeprecated = false;
        for (const QString &warning : node->outcome.warnings) {
            if (warning.contains(QStringLiteral("allowInsecure"))) {
                sawDeprecated = true;
            }
        }
        QVERIFY2(sawDeprecated, "skip-cert-verify 应产生 allowInsecure 弃用提示");
    }

    void shadowsocksSupportedCipher()
    {
        const auto *node = findByName(m_parsed, QStringLiteral("韩国-ss-gcm"));
        QVERIFY(node != nullptr);
        const Profile &p = node->outcome.profile;
        QCOMPARE(p.protocol, Protocol::Shadowsocks);
        QCOMPARE(p.ssMethod, QStringLiteral("aes-256-gcm"));
        QCOMPARE(p.credentialPw, QStringLiteral("ss-password-123"));
        QCOMPARE(p.transport, Transport::Tcp);
        QCOMPARE(p.security, Security::None);
        QVERIFY(p.supported);
    }

    void shadowsocksLegacyCipherSkipped()
    {
        QVERIFY(findByName(m_parsed, QStringLiteral("美国-ss-legacy-cipher")) == nullptr);
        bool sawSkip = false;
        for (const auto &skipped : m_parsed.skipped) {
            if (skipped.outcome.error.field == QStringLiteral("cipher")) {
                sawSkip = true;
                QCOMPARE(skipped.outcome.error.code, QStringLiteral("XE-NODE-VALUE-012"));
            }
        }
        QVERIFY2(sawSkip, "rc4-md5 应计入 skipped 并给 VALUE-012");
    }

    void hysteria2AndAlias()
    {
        for (const QString &name : {QStringLiteral("德国-hysteria2"),
                                    QStringLiteral("法国-hy2-alias")}) {
            const auto *node = findByName(m_parsed, name);
            QVERIFY2(node != nullptr, qPrintable(name));
            const Profile &p = node->outcome.profile;
            QCOMPARE(p.protocol, Protocol::Hysteria2);
            QCOMPARE(p.transport, Transport::Hysteria);
            QCOMPARE(p.security, Security::Tls);
            QVERIFY(!p.credentialPw.isEmpty());
            QVERIFY(p.supported);
        }
    }

    void tuicVisibleButUnsupported()
    {
        const auto *node = findByName(m_parsed, QStringLiteral("荷兰-tuic"));
        QVERIFY(node != nullptr);
        const Profile &p = node->outcome.profile;
        QCOMPARE(p.protocol, Protocol::Tuic);
        QCOMPARE(p.unsupportedScheme, QStringLiteral("tuic"));
        QVERIFY(!p.supported);
        QVERIFY(!isKernelSupported(p.protocol));
    }

    void unknownTypeVisibleButUnsupported()
    {
        const auto *node = findByName(m_parsed, QStringLiteral("加拿大-anytls"));
        QVERIFY2(node != nullptr, "认不出的 type 不能静默丢弃");
        const Profile &p = node->outcome.profile;
        QCOMPARE(p.protocol, Protocol::Unsupported);
        QCOMPARE(p.unsupportedScheme, QStringLiteral("anytls"));
        QVERIFY(!p.supported);
    }

    void h2MigratesToXhttp()
    {
        const auto *node = findByName(m_parsed, QStringLiteral("澳洲-h2-migrated"));
        QVERIFY(node != nullptr);
        const Profile &p = node->outcome.profile;
        QCOMPARE(p.transport, Transport::Xhttp);
        QVERIFY2(p.h2Migrated, "h2 必须打 h2Migrated 标记，不能静默迁移");
        QCOMPARE(p.xhttpPath, QStringLiteral("/h2path"));
        QCOMPARE(p.xhttpHost, QStringLiteral("h2.example.com"));
    }

    void subscriptionUserInfoScanned()
    {
        QVERIFY(m_parsed.meta.hasUserInfo);
        QCOMPARE(m_parsed.meta.upload, Q_INT64_C(1073741824));
        QCOMPARE(m_parsed.meta.download, Q_INT64_C(2147483648));
        QCOMPARE(m_parsed.meta.total, Q_INT64_C(107374182400));
        QVERIFY(m_parsed.meta.expire.isValid());
    }

    void everyNodeIsStructurallySound()
    {
        for (const auto &node : m_parsed.nodes) {
            const Profile &p = node.outcome.profile;
            QVERIFY2(!p.name.trimmed().isEmpty(), "节点名不能为空");
            QVERIFY(p.port >= 1 && p.port <= 65535);
            QVERIFY(!p.server.isEmpty());
        }
    }
};

class SingBoxSubscriptionTest : public QObject
{
    Q_OBJECT

private:
    UriParser::ParsedSubscription m_parsed;
    QString m_decodeError;
    QString m_decodeDetail;

private slots:
    void initTestCase()
    {
        const QString body = readText(dataFile(QStringLiteral("sub_singbox_mixed.json")));
        QVERIFY2(!body.isEmpty(), "缺少 tests/data/sub_singbox_mixed.json");
        m_parsed = UriParser::parseLines(body, &m_decodeError, &m_decodeDetail);
    }

    void subscriptionIsRecognized()
    {
        QVERIFY2(m_decodeError.isEmpty(),
                 qPrintable(QStringLiteral("sing-box 订阅被判成格式错误：%1 %2")
                                .arg(m_decodeError, m_decodeDetail)));
        QCOMPARE(m_parsed.sourceFormat, UriParser::ParsedSubscription::SourceFormat::SingBoxJson);
        QVERIFY(m_parsed.nodes.size() >= 7);
    }

    void httpAndSocksOutboundsAreNodes()
    {
        const auto result = UriParser::parseLines(QStringLiteral(R"({"outbounds":[
          {"type":"socks","tag":"local-socks","server":"127.0.0.1","server_port":33100,
           "version":"5","username":"user","password":" test "},
          {"type":"http","tag":"local-http","server":"127.0.0.1","server_port":33101,
           "tls":{"enabled":true,"server_name":"tls.invalid"}},
          {"type":"socks","version":"4a","server":"127.0.0.1","server_port":33102},
          {"type":"direct","tag":"direct"}]})"));
        QCOMPARE(result.nodes.size(), 2);
        QCOMPARE(result.skipped.size(), 1);
        QCOMPARE(result.skipped.first().outcome.error.field, QStringLiteral("version"));
        const auto &socks = result.nodes.first().outcome.profile;
        QCOMPARE(socks.protocol, Protocol::Socks);
        QCOMPARE(socks.credentialId, QStringLiteral("user"));
        QVERIFY(socks.credentialPw == QStringLiteral(" test "));
        const auto &http = result.nodes.last().outcome.profile;
        QCOMPARE(http.protocol, Protocol::Http);
        QCOMPARE(http.security, Security::Tls);
        QCOMPARE(http.sni, QStringLiteral("tls.invalid"));
    }

    void routingSkeletonIsNotSkipped()
    {
        QCOMPARE(m_parsed.skipped.size(), 1);
        QCOMPARE(m_parsed.skipped.first().outcome.error.field, QStringLiteral("method"));
        QVERIFY(findByName(m_parsed, QStringLiteral("proxy")) == nullptr);
        QVERIFY(findByName(m_parsed, QStringLiteral("direct")) == nullptr);
        QVERIFY(findByName(m_parsed, QStringLiteral("block")) == nullptr);
        QVERIFY(findByName(m_parsed, QStringLiteral("dns-out")) == nullptr);
    }

    void vlessReality()
    {
        const auto *node = findByName(m_parsed, QStringLiteral("香港-vless-reality"));
        QVERIFY(node != nullptr);
        const Profile &p = node->outcome.profile;
        QCOMPARE(p.protocol, Protocol::Vless);
        QCOMPARE(p.security, Security::Reality);
        QCOMPARE(p.publicKey, QStringLiteral("nvHo50Qb3yfop-E4H215Lh6YMvPgX7yAxh-GRGMGmBc"));
        QCOMPARE(p.shortId, QStringLiteral("deadbeef"));
        QCOMPARE(p.sni, QStringLiteral("www.example.com"));
        QCOMPARE(p.fingerprint, QStringLiteral("chrome"));
        QCOMPARE(p.transport, Transport::Grpc);
        QCOMPARE(p.grpcServiceName, QStringLiteral("singgrpc"));
    }

    void vlessWsAlpn()
    {
        const auto *node = findByName(m_parsed, QStringLiteral("日本-vless-ws"));
        QVERIFY(node != nullptr);
        const Profile &p = node->outcome.profile;
        QCOMPARE(p.transport, Transport::Ws);
        QCOMPARE(p.wsPath, QStringLiteral("/sbws"));
        QCOMPARE(p.wsHost, QStringLiteral("cdn.example.com"));
        QCOMPARE(p.alpn, QStringList({QStringLiteral("h2"), QStringLiteral("http/1.1")}));
    }

    void trojanHttpUpgrade()
    {
        const auto *node = findByName(m_parsed, QStringLiteral("台湾-trojan"));
        QVERIFY(node != nullptr);
        const Profile &p = node->outcome.profile;
        QCOMPARE(p.protocol, Protocol::Trojan);
        QCOMPARE(p.security, Security::Tls);
        QCOMPARE(p.transport, Transport::HttpUpgrade);
        QCOMPARE(p.httpupgradePath, QStringLiteral("/tjh"));
        bool sawDeprecated = false;
        for (const QString &warning : node->outcome.warnings) {
            if (warning.contains(QStringLiteral("allowInsecure"))) {
                sawDeprecated = true;
            }
        }
        QVERIFY2(sawDeprecated, "tls.insecure 应产生 allowInsecure 弃用提示");
    }

    void shadowsocksWhitelist()
    {
        QVERIFY(findByName(m_parsed, QStringLiteral("韩国-ss")) != nullptr);
        QVERIFY(findByName(m_parsed, QStringLiteral("美国-ss-old")) == nullptr);
        bool sawSkip = false;
        for (const auto &skipped : m_parsed.skipped) {
            if (skipped.outcome.error.field == QStringLiteral("method")) {
                sawSkip = true;
            }
        }
        QVERIFY(sawSkip);
    }

    void hysteria2AndTuic()
    {
        const auto *hy2 = findByName(m_parsed, QStringLiteral("德国-hysteria2"));
        QVERIFY(hy2 != nullptr);
        QCOMPARE(hy2->outcome.profile.transport, Transport::Hysteria);
        QCOMPARE(hy2->outcome.profile.security, Security::Tls);

        const auto *tuic = findByName(m_parsed, QStringLiteral("荷兰-tuic"));
        QVERIFY(tuic != nullptr);
        QCOMPARE(tuic->outcome.profile.protocol, Protocol::Tuic);
        QVERIFY(!tuic->outcome.profile.supported);
    }
};

class SubscriptionFormatSniffTest : public QObject
{
    Q_OBJECT

private slots:
    void shareLinksNotMistakenForConfig()
    {
        const QString body = QStringLiteral(
            "vless://00000000-0000-4000-8000-000000000000@a.example.com:443"
            "?security=tls&type=ws&path=%2Fws#node-a\n"
            "trojan://pw@b.example.com:443#node-b\n");
        QString code;
        QString detail;
        const auto parsed = UriParser::parseLines(body, &code, &detail);
        QVERIFY2(code.isEmpty(), qPrintable(code + detail));
        QCOMPARE(parsed.sourceFormat, UriParser::ParsedSubscription::SourceFormat::ShareLinks);
        QCOMPARE(parsed.nodes.size(), 2);
    }

    void realShareLinkFixtureUnaffected()
    {
        const QString body = readText(dataFile(QStringLiteral("sub_real_120_plain.txt")));
        QVERIFY(!body.isEmpty());
        QString code;
        QString detail;
        const auto parsed = UriParser::parseLines(body, &code, &detail);
        QVERIFY2(code.isEmpty(), qPrintable(code + detail));
        QCOMPARE(parsed.sourceFormat, UriParser::ParsedSubscription::SourceFormat::ShareLinks);
        QCOMPARE(parsed.nodes.size(), 120);
        QCOMPARE(parsed.skipped.size(), 0);
    }

    void base64WrappedClashYaml()
    {
        const QString yaml = readText(dataFile(QStringLiteral("sub_clash_mixed.yaml")));
        QVERIFY(!yaml.isEmpty());
        const QString encoded = QString::fromLatin1(
            QByteArray(yaml.toUtf8().toBase64()));
        QString code;
        QString detail;
        const auto parsed = UriParser::parseLines(encoded, &code, &detail);
        QVERIFY2(code.isEmpty(), qPrintable(code + detail));
        QCOMPARE(parsed.sourceFormat, UriParser::ParsedSubscription::SourceFormat::ClashYaml);
        QVERIFY(parsed.nodes.size() >= 9);
    }

    void brokenClashYamlReportsFormatError()
    {
        const QString body = QStringLiteral(
            "proxies:\n"
            "  - name: a\n"
            "     type: vless\n");
        QString code;
        QString detail;
        const auto parsed = UriParser::parseLines(body, &code, &detail);
        QVERIFY(!code.isEmpty());
        QVERIFY(parsed.nodes.isEmpty());
        QVERIFY2(detail.contains(QStringLiteral("Clash")), qPrintable(detail));
    }

    void brokenSingBoxJsonReportsFormatError()
    {
        const QString body = QStringLiteral(
            "{\"outbounds\": [{\"type\": \"vless\",,}], \"log\": {}}");
        QString code;
        QString detail;
        const auto parsed = UriParser::parseLines(body, &code, &detail);
        QVERIFY(!code.isEmpty());
        QVERIFY(parsed.nodes.isEmpty());
    }

    void emptyClashProxiesIsNotEmptyFormatError()
    {
        const QString body = QStringLiteral("proxies:\n");
        QString code;
        QString detail;
        const auto parsed = UriParser::parseLines(body, &code, &detail);
        QVERIFY2(code.isEmpty(), qPrintable(code + detail));
        QVERIFY(parsed.nodes.isEmpty());
        QCOMPARE(parsed.sourceFormat, UriParser::ParsedSubscription::SourceFormat::ClashYaml);
    }

    void selfLoopRejected()
    {
        const QString yaml = QStringLiteral(
            "proxies:\n"
            "  - name: loop\n"
            "    type: trojan\n"
            "    server: 127.0.0.1\n"
            "    port: 10808\n"
            "    password: pw\n");
        const auto result = ClashSubset::parse(yaml);
        QVERIFY2(result.ok, qPrintable(result.errorDetail));
        QVERIFY(result.nodes.isEmpty());
        QCOMPARE(result.skipped.size(), 1);
        QCOMPARE(result.skipped.first().outcome.error.code,
                 QStringLiteral("XE-NODE-VALUE-012"));
    }

    void decoderAgreesWithParserOnPlaintextClash()
    {
        const QString yaml = readText(dataFile(QStringLiteral("sub_clash_mixed.yaml")));
        QVERIFY(!yaml.isEmpty());

        const auto decoded = SubscriptionDecoder::decode(yaml);
        QString code;
        const auto parsed = UriParser::parseLines(yaml, &code, nullptr);

        QVERIFY2(!parsed.nodes.isEmpty(), "前置条件：这份 fixture 本身要能解析出节点");
        QVERIFY2(decoded.ok,
                 qPrintable(QStringLiteral("decode() 说不是订阅（%1），但 parseLines() "
                                           "解出了 %2 个节点 —— 两者判据已经分叉")
                                .arg(decoded.errorCode)
                                .arg(parsed.nodes.size())));
        QVERIFY(!decoded.wasBase64);
    }

    void minimalSingBoxWithOnlyOutboundsIsAccepted()
    {
        const QString json = QStringLiteral(
            "{\"outbounds\":[{\"type\":\"vless\",\"tag\":\"n1\","
            "\"server\":\"a.example.com\",\"server_port\":443,"
            "\"uuid\":\"11111111-2222-4333-8444-555555555555\"}]}");
        QString code;
        QString detail;
        const auto parsed = UriParser::parseLines(json, &code, &detail);
        QVERIFY2(code.isEmpty(), qPrintable(code + detail));
        QCOMPARE(parsed.nodes.size(), 1);
        QCOMPARE(parsed.sourceFormat, UriParser::ParsedSubscription::SourceFormat::SingBoxJson);
    }

    void jsonWithoutTypedOutboundsIsNotSingBox()
    {
        const QString json = QStringLiteral("{\"outbounds\":[{\"server\":\"a.example.com\"}]}");
        QVERIFY(!SingBoxSubset::looksLikeSingBox(json));
        QVERIFY(!SingBoxSubset::looksLikeSingBox(QStringLiteral("{\"a\": 1}")));
    }
};

class XhttpSubsetParsingTest : public QObject
{
    Q_OBJECT

private slots:
    void clashXhttpModeAndExtraPreserved()
    {
        const QString yaml = QStringLiteral(
            "proxies:\n"
            "  - name: clash-xhttp\n"
            "    type: vless\n"
            "    server: cx.example.com\n"
            "    port: 443\n"
            "    uuid: 11111111-2222-4333-8444-555555555555\n"
            "    tls: true\n"
            "    network: xhttp\n"
            "    xhttp-opts:\n"
            "      path: /cx\n"
            "      host: cx.example.com\n"
            "      mode: stream-one\n"
            "      extra:\n"
            "        xPaddingBytes: 100-200\n"
            "        xPaddingObfsMode: true\n"
            "        xmux:\n"
            "          maxConnections: 4\n");
        const auto result = ClashSubset::parse(yaml);
        QVERIFY2(result.ok, qPrintable(result.errorDetail));
        QCOMPARE(result.nodes.size(), 1);
        const Profile &p = result.nodes.first().outcome.profile;
        QCOMPARE(p.transport, Transport::Xhttp);
        QCOMPARE(p.xhttpMode, QStringLiteral("stream-one"));
        QCOMPARE(p.xhttpPath, QStringLiteral("/cx"));
        QCOMPARE(p.xhttpHost, QStringLiteral("cx.example.com"));
        QCOMPARE(p.xhttpExtra.value(QStringLiteral("xPaddingBytes")).toString(),
                 QStringLiteral("100-200"));
        QCOMPARE(p.xhttpExtra.value(QStringLiteral("xPaddingObfsMode")).toBool(), true);
        QCOMPARE(p.xhttpExtra.value(QStringLiteral("xmux")).toObject()
                     .value(QStringLiteral("maxConnections")).toString(),
                 QStringLiteral("4"));
    }

    void clashXhttpTopLevelModeFallbackAndJsonExtra()
    {
        const QString yaml = QStringLiteral(
            "proxies:\n"
            "  - name: clash-xhttp-json-extra\n"
            "    type: vless\n"
            "    server: cx2.example.com\n"
            "    port: 443\n"
            "    uuid: 11111111-2222-4333-8444-666666666666\n"
            "    tls: true\n"
            "    network: xhttp\n"
            "    xhttp-mode: packet-up\n"
            "    xhttp-opts:\n"
            "      path: /cx2\n"
            "      extra: '{\"xPaddingBytes\":100,\"xPaddingObfsMode\":true}'\n");
        const auto result = ClashSubset::parse(yaml);
        QVERIFY2(result.ok, qPrintable(result.errorDetail));
        QCOMPARE(result.nodes.size(), 1);
        const Profile &p = result.nodes.first().outcome.profile;
        QCOMPARE(p.xhttpMode, QStringLiteral("packet-up"));
        QCOMPARE(p.xhttpPath, QStringLiteral("/cx2"));
        QVERIFY(p.xhttpExtra.value(QStringLiteral("xPaddingBytes")).isDouble());
        QCOMPARE(p.xhttpExtra.value(QStringLiteral("xPaddingBytes")).toInt(), 100);
        QCOMPARE(p.xhttpExtra.value(QStringLiteral("xPaddingObfsMode")).toBool(), true);
    }

    void singBoxXhttpModeAndExtraPreserved()
    {
        const QString json = QStringLiteral(
            "{\"outbounds\":[{"
            "\"type\":\"vless\",\"tag\":\"sb-xhttp\","
            "\"server\":\"sb.example.com\",\"server_port\":443,"
            "\"uuid\":\"11111111-2222-4333-8444-555555555555\","
            "\"transport\":{\"type\":\"xhttp\",\"path\":\"/sb\","
            "\"host\":\"sb.example.com\",\"mode\":\"stream-up\","
            "\"extra\":{\"xPaddingBytes\":120,\"xPaddingObfsMode\":true}}"
            "}]}");
        const auto result = SingBoxSubset::parse(json);
        QVERIFY2(result.ok, qPrintable(result.errorDetail));
        QCOMPARE(result.nodes.size(), 1);
        const Profile &p = result.nodes.first().outcome.profile;
        QCOMPARE(p.transport, Transport::Xhttp);
        QCOMPARE(p.xhttpMode, QStringLiteral("stream-up"));
        QCOMPARE(p.xhttpPath, QStringLiteral("/sb"));
        QCOMPARE(p.xhttpHost, QStringLiteral("sb.example.com"));
        QCOMPARE(p.xhttpExtra.value(QStringLiteral("xPaddingBytes")).toInt(), 120);
        QCOMPARE(p.xhttpExtra.value(QStringLiteral("xPaddingObfsMode")).toBool(), true);
    }

    void vmessXhttpModeAndExtraPreserved()
    {
        QJsonObject object;
        object.insert(QStringLiteral("v"), QStringLiteral("2"));
        object.insert(QStringLiteral("ps"), QStringLiteral("vmess-xhttp"));
        object.insert(QStringLiteral("add"), QStringLiteral("vm.example.com"));
        object.insert(QStringLiteral("port"), QStringLiteral("443"));
        object.insert(QStringLiteral("id"), QStringLiteral("11111111-2222-4333-8444-555555555555"));
        object.insert(QStringLiteral("aid"), QStringLiteral("0"));
        object.insert(QStringLiteral("net"), QStringLiteral("xhttp"));
        object.insert(QStringLiteral("host"), QStringLiteral("vm.example.com"));
        object.insert(QStringLiteral("path"), QStringLiteral("/vm"));
        object.insert(QStringLiteral("tls"), QStringLiteral("tls"));
        object.insert(QStringLiteral("mode"), QStringLiteral("stream-one"));
        QJsonObject extra;
        extra.insert(QStringLiteral("xPaddingBytes"), 100);
        object.insert(QStringLiteral("extra"), extra);

        const auto outcome = UriParser::parse(vmessUri(object));
        QVERIFY2(outcome.ok, qPrintable(outcome.error.detail));
        const Profile &p = outcome.profile;
        QCOMPARE(p.transport, Transport::Xhttp);
        QCOMPARE(p.xhttpMode, QStringLiteral("stream-one"));
        QCOMPARE(p.xhttpPath, QStringLiteral("/vm"));
        QCOMPARE(p.xhttpHost, QStringLiteral("vm.example.com"));
        QCOMPARE(p.xhttpExtra.value(QStringLiteral("xPaddingBytes")).toInt(), 100);
    }

    void vmessXhttpOptsObjectIsRead()
    {
        QJsonObject extra;
        extra.insert(QStringLiteral("xPaddingObfsMode"), true);
        QJsonObject opts;
        opts.insert(QStringLiteral("mode"), QStringLiteral("packet-up"));
        opts.insert(QStringLiteral("extra"), extra);

        QJsonObject object;
        object.insert(QStringLiteral("v"), QStringLiteral("2"));
        object.insert(QStringLiteral("ps"), QStringLiteral("vmess-xhttp-opts"));
        object.insert(QStringLiteral("add"), QStringLiteral("vm2.example.com"));
        object.insert(QStringLiteral("port"), QStringLiteral("443"));
        object.insert(QStringLiteral("id"), QStringLiteral("11111111-2222-4333-8444-666666666666"));
        object.insert(QStringLiteral("aid"), QStringLiteral("0"));
        object.insert(QStringLiteral("net"), QStringLiteral("xhttp"));
        object.insert(QStringLiteral("path"), QStringLiteral("/vm2"));
        object.insert(QStringLiteral("tls"), QStringLiteral("tls"));
        object.insert(QStringLiteral("xhttp-opts"), opts);

        const auto outcome = UriParser::parse(vmessUri(object));
        QVERIFY2(outcome.ok, qPrintable(outcome.error.detail));
        const Profile &p = outcome.profile;
        QCOMPARE(p.xhttpMode, QStringLiteral("packet-up"));
        QCOMPARE(p.xhttpExtra.value(QStringLiteral("xPaddingObfsMode")).toBool(), true);
    }
};

XRAYA_REGISTER_TEST(YamlLiteTest)
XRAYA_REGISTER_TEST(ClashSubscriptionTest)
XRAYA_REGISTER_TEST(SingBoxSubscriptionTest)
XRAYA_REGISTER_TEST(SubscriptionFormatSniffTest)
XRAYA_REGISTER_TEST(XhttpSubsetParsingTest)

#include "test_clash_singbox.moc"
