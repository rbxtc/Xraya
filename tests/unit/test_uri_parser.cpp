
#include "Base64.h"
#include "Profile.h"
#include "UriParser.h"

#include "test_registry.h"
#include "test_support.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

#include <QString>
#include <QStringList>

namespace {

using XrayaTestSupport::dataFile;
using XrayaTestSupport::readText;

constexpr const char *kLineVmess =
    "vmess://eyJ2IjogIjIiLCAicHMiOiAiXHVkODNjXHVkZGVmXHVkODNjXHVkZGY1IFx1NjVlNVx1NjcyY1x1NGUxY1x1NGVhYyAwMSIsICJhZGQiOiAianAxLmV4YW1wbGUuY29tIiwgInBvcnQiOiAiNDQzIiwgImlkIjogIjM5ODAxZDI2LTA1NTYtNDU1ZS1iZDEzLWUwZTAzZTk2ZmI0ZSIsICJhaWQiOiAiMCIsICJzY3kiOiAiYXV0byIsICJuZXQiOiAid3MiLCAidHlwZSI6ICJub25lIiwgImhvc3QiOiAianAxLmV4YW1wbGUuY29tIiwgInBhdGgiOiAiL3JheSIsICJ0bHMiOiAidGxzIiwgInNuaSI6ICJqcDEuZXhhbXBsZS5jb20ifQ==";

constexpr const char *kLineVless =
    "vless://39801d26-0556-455e-bd13-e0e03e96fb4e@us1.example.com:443"
    "?encryption=none&security=reality&pbk=abc123&fp=chrome&sni=www.microsoft.com&sid=6ba85179&type=tcp"
    "#\xF0\x9F\x87\xBA\xF0\x9F\x87\xB8 \xE7\xBE\x8E\xE5\x9B\xBD\xE6\xB4\x9B\xE6\x9D\x89\xE7\x9F\xB6 02";

constexpr const char *kLineTrojan =
    "trojan://mypassword@hk1.example.com:443?security=tls&sni=hk1.example.com&type=ws&path=/trojan"
    "#\xF0\x9F\x87\xAD\xF0\x9F\x87\xB0 \xE9\xA6\x99\xE6\xB8\xAF 03";

constexpr const char *kLineSs =
    "ss://YWVzLTI1Ni1nY206cGFzczEyMw@sg1.example.com:8388"
    "#\xF0\x9F\x87\xB8\xF0\x9F\x87\xAC \xE6\x96\xB0\xE5\x8A\xA0\xE5\x9D\xA1 04";

constexpr const char *kLineHysteria2 =
    "hysteria2://pass@hy.example.com:443?sni=hy.example.com"
    "#\xF0\x9F\x87\xB0\xF0\x9F\x87\xB7 \xE9\x9F\xA9\xE5\x9B\xBD 05";

const QString kNameVmess = QString::fromUtf8("\xF0\x9F\x87\xAF\xF0\x9F\x87\xB5 \xE6\x97\xA5\xE6\x9C\xAC\xE4\xB8\x9C\xE4\xBA\xAC 01");
const QString kNameVless = QString::fromUtf8("\xF0\x9F\x87\xBA\xF0\x9F\x87\xB8 \xE7\xBE\x8E\xE5\x9B\xBD\xE6\xB4\x9B\xE6\x9D\x89\xE7\x9F\xB6 02");
const QString kNameTrojan = QString::fromUtf8("\xF0\x9F\x87\xAD\xF0\x9F\x87\xB0 \xE9\xA6\x99\xE6\xB8\xAF 03");
const QString kNameSs = QString::fromUtf8("\xF0\x9F\x87\xB8\xF0\x9F\x87\xAC \xE6\x96\xB0\xE5\x8A\xA0\xE5\x9D\xA1 04");
const QString kNameHysteria2 = QString::fromUtf8("\xF0\x9F\x87\xB0\xF0\x9F\x87\xB7 \xE9\x9F\xA9\xE5\x9B\xBD 05");

const QString kAllowInsecureWarning =
    QStringLiteral("该节点使用了已移除的 allowInsecure 参数，已自动忽略"
                   "（如需跳过证书校验请改用 pinnedPeerCertSha256）");

} // namespace

class Base64DecodeTest : public QObject
{
    Q_OBJECT

private slots:
    void standardBase64DecodesSubscription()
    {
        const QString encoded = readText(dataFile(QStringLiteral("sub_b64.txt"))).trimmed();
        QVERIFY2(!encoded.isEmpty(), "sub_b64.txt 读取失败或为空，测试数据缺失");

        QByteArray raw;
        QVERIFY2(Base64::decode(encoded, &raw), "标准 base64 必须能解码");
        QVERIFY2(raw.contains("://"), "解码结果必须包含 ://");
        QVERIFY2(QString::fromUtf8(raw).contains(QStringLiteral("vless://")),
                 "解码结果必须包含 vless:// 行");
    }

    void missingPaddingIsTolerated()
    {
        const QString noPadding = readText(dataFile(QStringLiteral("sub_no_padding.txt"))).trimmed();
        QVERIFY2(!noPadding.isEmpty(), "sub_no_padding.txt 缺失");
        QVERIFY2(!noPadding.endsWith(QLatin1Char('=')),
                 "该 fixture 必须是真的无 padding（末尾不得有 =）");
        QVERIFY2(noPadding.size() % 4 != 0,
                 "该 fixture 长度必须不是 4 的倍数，否则测不到补齐逻辑");

        QByteArray raw;
        QVERIFY2(Base64::decode(noPadding, &raw), "缺 padding 的 base64 必须能解码");
        QVERIFY2(raw.contains("://"), "补齐后解码结果必须包含 ://");
    }

    void base64UrlAlphabetIsTolerated()
    {
        const QString urlSafe = readText(dataFile(QStringLiteral("sub_b64url.txt"))).trimmed();
        QVERIFY2(!urlSafe.isEmpty(), "sub_b64url.txt 缺失");
        QVERIFY2(urlSafe.contains(QLatin1Char('-')) || urlSafe.contains(QLatin1Char('_')),
                 "该 fixture 必须真的含 base64url 专有字符，否则测不到字母表转换");

        QByteArray raw;
        QVERIFY2(Base64::decode(urlSafe, &raw), "base64url 必须能解码");
        QVERIFY2(raw.contains("://"), "base64url 解码结果必须包含 ://");

        QByteArray fromStandard;
        QVERIFY(Base64::decode(readText(dataFile(QStringLiteral("sub_b64.txt"))).trimmed(),
                               &fromStandard));
        QCOMPARE(raw, fromStandard);
    }

    void plainTextIsNotTreatedAsBase64()
    {
        const QString plain = readText(dataFile(QStringLiteral("sub_plain.txt"))).trimmed();
        QVERIFY2(!plain.isEmpty(), "sub_plain.txt 缺失");

        QByteArray raw;
        QVERIFY2(!Base64::decode(plain, &raw),
                 "明文订阅不得被当成 base64 成功解码（否则会二次解码把节点解坏）");
    }

    void impossibleBase64LengthIsRejected()
    {
        const QString bad = QStringLiteral("YWJjZ");
        QCOMPARE(bad.size() % 4, 1);

        QByteArray raw;
        QVERIFY2(!Base64::decode(bad, &raw), "长度 %4==1 的输入必须判为非法 base64");
    }

    void illegalCharactersAreRejected()
    {
        QByteArray raw;
        QVERIFY2(!Base64::decode(QStringLiteral("YWJj$$ZGU="), &raw),
                 "含非法字符的输入必须判为非法 base64");
    }

    void encodeUrlSafeProducesNoPadding()
    {
        const QString out = Base64::encodeUrlSafe(QByteArray("aes-256-gcm:pass123"));
        QVERIFY2(!out.isEmpty(), "encodeUrlSafe 不得返回空");
        QVERIFY2(!out.contains(QLatin1Char('=')), "URL-safe 编码必须不带 padding");
        QVERIFY2(!out.contains(QLatin1Char('+')) && !out.contains(QLatin1Char('/')),
                 "URL-safe 编码不得含 + 与 /");
    }
};

class UriParseProtocolTest : public QObject
{
    Q_OBJECT

private slots:
    void parsesVmess()
    {
        const auto r = UriParser::parse(QString::fromUtf8(kLineVmess));
        QVERIFY2(r.ok, qPrintable(QStringLiteral("vmess 解析失败：%1").arg(r.error.code)));
        QCOMPARE(r.profile.protocol, Protocol::Vmess);
        QCOMPARE(r.profile.server, QStringLiteral("jp1.example.com"));
        QCOMPARE(r.profile.port, 443);
        QCOMPARE(r.profile.credentialId, QStringLiteral("39801d26-0556-455e-bd13-e0e03e96fb4e"));
        QCOMPARE(r.profile.transport, Transport::Ws);
        QCOMPARE(r.profile.security, Security::Tls);
        QCOMPARE(r.profile.wsPath, QStringLiteral("/ray"));
        QCOMPARE(r.profile.wsHost, QStringLiteral("jp1.example.com"));
        QCOMPARE(r.profile.sni, QStringLiteral("jp1.example.com"));
        QCOMPARE(r.profile.alterId, 0);
        QCOMPARE(r.profile.name, kNameVmess);
    }

    void parsesVlessReality()
    {
        const auto r = UriParser::parse(QString::fromUtf8(kLineVless));
        QVERIFY2(r.ok, qPrintable(QStringLiteral("vless 解析失败：%1").arg(r.error.code)));
        QCOMPARE(r.profile.protocol, Protocol::Vless);
        QCOMPARE(r.profile.server, QStringLiteral("us1.example.com"));
        QCOMPARE(r.profile.port, 443);
        QCOMPARE(r.profile.credentialId, QStringLiteral("39801d26-0556-455e-bd13-e0e03e96fb4e"));
        QCOMPARE(r.profile.security, Security::Reality);
        QCOMPARE(r.profile.publicKey, QStringLiteral("abc123"));   // pbk
        QCOMPARE(r.profile.shortId, QStringLiteral("6ba85179"));    // sid
        QCOMPARE(r.profile.fingerprint, QStringLiteral("chrome"));  // fp
        QCOMPARE(r.profile.sni, QStringLiteral("www.microsoft.com"));
        QCOMPARE(r.profile.transport, Transport::Tcp);
    }

    void parsesTrojan()
    {
        const auto r = UriParser::parse(QString::fromUtf8(kLineTrojan));
        QVERIFY2(r.ok, qPrintable(QStringLiteral("trojan 解析失败：%1").arg(r.error.code)));
        QCOMPARE(r.profile.protocol, Protocol::Trojan);
        QCOMPARE(r.profile.server, QStringLiteral("hk1.example.com"));
        QCOMPARE(r.profile.port, 443);
        QCOMPARE(r.profile.credentialPw, QStringLiteral("mypassword"));
        QCOMPARE(r.profile.security, Security::Tls);
        QCOMPARE(r.profile.transport, Transport::Ws);
        QCOMPARE(r.profile.wsPath, QStringLiteral("/trojan"));
    }

    void parsesShadowsocksSip002()
    {
        const auto r = UriParser::parse(QString::fromUtf8(kLineSs));
        QVERIFY2(r.ok, qPrintable(QStringLiteral("ss 解析失败：%1").arg(r.error.code)));
        QCOMPARE(r.profile.protocol, Protocol::Shadowsocks);
        QCOMPARE(r.profile.server, QStringLiteral("sg1.example.com"));
        QCOMPARE(r.profile.port, 8388);
        QCOMPARE(r.profile.ssMethod, QStringLiteral("aes-256-gcm"));
        QCOMPARE(r.profile.credentialPw, QStringLiteral("pass123"));
        QCOMPARE(r.profile.transport, Transport::Tcp);
        QCOMPARE(r.profile.security, Security::None);
    }

    void acceptsPercentEncodedShadowsocksPadding()
    {
        const auto r = UriParser::parse(
            QStringLiteral("ss://YWVzLTEyOC1nY206cGFzczE%3D@ss.example.com:8388#n"));
        QVERIFY2(r.ok, qPrintable(r.error.detail));
        QCOMPARE(r.profile.protocol, Protocol::Shadowsocks);
        QCOMPARE(r.profile.ssMethod, QStringLiteral("aes-128-gcm"));
        QCOMPARE(r.profile.credentialPw, QStringLiteral("pass1"));
    }

    void rejectsUnknownTransport()
    {
        const auto r = UriParser::parse(
            QStringLiteral("vless://39801d26-0556-455e-bd13-e0e03e96fb4e@h.example.com:443"
                           "?security=tls&sni=h.example.com&type=quic#n"));
        QVERIFY2(!r.ok, "Unknown transport must be rejected instead of falling back to TCP");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-VALUE-012"));
        QCOMPARE(r.error.field, QStringLiteral("transport"));
    }

    void rejectsUnknownVmessNetwork()
    {
        QJsonObject object;
        object.insert(QStringLiteral("v"), QStringLiteral("2"));
        object.insert(QStringLiteral("add"), QStringLiteral("h.example.com"));
        object.insert(QStringLiteral("port"), QStringLiteral("443"));
        object.insert(QStringLiteral("id"),
                      QStringLiteral("39801d26-0556-455e-bd13-e0e03e96fb4e"));
        object.insert(QStringLiteral("net"), QStringLiteral("quic"));
        object.insert(QStringLiteral("tls"), QStringLiteral("tls"));
        const QByteArray json = QJsonDocument(object).toJson(QJsonDocument::Compact);
        const QString uri =
            QStringLiteral("vmess://%1").arg(QString::fromLatin1(json.toBase64()));

        const auto r = UriParser::parse(uri);
        QVERIFY2(!r.ok, "Unknown VMess network must be rejected");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-VALUE-012"));
        QCOMPARE(r.error.field, QStringLiteral("transport"));
    }

    void parsesHysteria2()
    {
        const auto r = UriParser::parse(QString::fromUtf8(kLineHysteria2));
        QVERIFY2(r.ok, qPrintable(QStringLiteral("hysteria2 解析失败：%1").arg(r.error.code)));
        QCOMPARE(r.profile.protocol, Protocol::Hysteria2);
        QCOMPARE(r.profile.server, QStringLiteral("hy.example.com"));
        QCOMPARE(r.profile.port, 443);
        QCOMPARE(r.profile.credentialPw, QStringLiteral("pass"));
        QCOMPARE(r.profile.sni, QStringLiteral("hy.example.com"));
        QCOMPARE(r.profile.transport, Transport::Hysteria);
        QCOMPARE(r.profile.security, Security::Tls);
    }

    void hy2AliasIsEquivalent()
    {
        const auto a = UriParser::parse(QString::fromUtf8(kLineHysteria2));
        const auto b = UriParser::parse(QStringLiteral("hy2://pass@hy.example.com:443?sni=hy.example.com"));
        QVERIFY2(a.ok && b.ok, "hysteria2:// 与 hy2:// 都必须解析成功");
        QCOMPARE(b.profile.protocol, Protocol::Hysteria2);
        QCOMPARE(b.profile.server, a.profile.server);
        QCOMPARE(b.profile.port, a.profile.port);
        QCOMPARE(b.profile.credentialPw, a.profile.credentialPw);
    }

    void supportedProtocolsAreKernelSupported()
    {
        QVERIFY(isKernelSupported(Protocol::Vmess));
        QVERIFY(isKernelSupported(Protocol::Vless));
        QVERIFY(isKernelSupported(Protocol::Trojan));
        QVERIFY(isKernelSupported(Protocol::Shadowsocks));
        QVERIFY(isKernelSupported(Protocol::Hysteria2));
    }

    void unsupportedProtocolsAreNotKernelSupported()
    {
        QVERIFY(!isKernelSupported(Protocol::Tuic));
        QVERIFY(!isKernelSupported(Protocol::Unsupported));
    }
};

class FragmentDecodeTest : public QObject
{
    Q_OBJECT

private slots:
    void emojiInFragmentSurvives()
    {
        const auto r = UriParser::parse(QString::fromUtf8(kLineVmess));
        QVERIFY(r.ok);
        QCOMPARE(r.profile.name, kNameVmess);
        QVERIFY2(!r.profile.name.contains(QChar(0xFFFD)), "名称里不得出现替换字符 U+FFFD");
    }

    void percentEncodedSpaceIsDecoded()
    {
        const auto r = UriParser::parse(
            QStringLiteral("trojan://pw@h.example.com:443#Hello%20World%2001"));
        QVERIFY2(r.ok, "带 %20 的 fragment 必须解析成功");
        QCOMPARE(r.profile.name, QStringLiteral("Hello World 01"));
        QVERIFY2(!r.profile.name.contains(QStringLiteral("%20")),
                 "名称里不得残留未解码的 %20");
    }

    void emptyFragmentFallsBackToDefaultName()
    {
        const auto r = UriParser::parse(QStringLiteral("trojan://pw@h2.example.com:443"));
        QVERIFY2(r.ok, "无 fragment 的合法链接必须解析成功");
        QVERIFY2(!r.profile.name.trimmed().isEmpty(), "名称不得为空，必须有缺省命名");
    }

    void overlongNameIsTruncatedNotRejected()
    {
        const QString longName(120, QLatin1Char('a'));
        const auto r = UriParser::parse(
            QStringLiteral("trojan://pw@h3.example.com:443#%1").arg(longName));
        QVERIFY2(r.ok, "超长名称只截断，不得拒绝");
        QVERIFY2(r.profile.name.size() <= 64,
                 qPrintable(QStringLiteral("名称必须截断到 ≤64，实际 %1").arg(r.profile.name.size())));
        QVERIFY2(!r.profile.name.isEmpty(), "截断后不得为空");
    }
};

class UnsupportedSchemeTest : public QObject
{
    Q_OBJECT

private slots:
    void tuicParsesButIsMarkedUnsupported()
    {
        const auto r = UriParser::parse(
            QStringLiteral("tuic://39801d26-0556-455e-bd13-e0e03e96fb4e:pw@tuic.example.com:443"
                           "#%E6%9F%90%E4%B8%8D%E6%94%AF%E6%8C%81%E8%8A%82%E7%82%B9"));
        QVERIFY2(r.ok, "tuic 必须被识别（ok=true），而不是整行丢弃");
        QCOMPARE(r.profile.protocol, Protocol::Tuic);
        QVERIFY2(!isKernelSupported(r.profile.protocol), "tuic 必须判为内核不支持");
        QVERIFY2(!r.profile.unsupportedReason.isEmpty(),
                 "不支持协议必须带上人话原因（供 UI tooltip 用）");
    }

    void unknownSchemeIsSkippedNotCrashed()
    {
        const auto r = UriParser::parse(QStringLiteral("totally-unknown://abc@x.example.com:1#n"));
        QVERIFY2(!r.ok, "未知协议必须返回 ok=false，而不是崩溃或半成品");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-PROTO-010"));
        QVERIFY(r.profile.server.isEmpty() || r.profile.port == 0);
    }

    void nonUriLineIsRejectedWithFormatCode()
    {
        const auto r = UriParser::parse(QStringLiteral("this line is not a uri at all"));
        QVERIFY2(!r.ok, "非 URI 行必须失败");
        QCOMPARE(r.error.code, QStringLiteral("XE-SUB-FMT-004"));
    }

    void emptyLineIsRejected()
    {
        const auto r = UriParser::parse(QString());
        QVERIFY2(!r.ok, "空串必须失败而不是崩溃");
        QVERIFY2(!r.error.code.isEmpty(), "失败必须带拒绝码");
    }

    void unknownSchemeDoesNotPoisonOtherLines()
    {
        const QString text =
            QString::fromUtf8(kLineTrojan) + QLatin1Char('\n')
            + QStringLiteral("weirdproto://a@b.example.com:1#x") + QLatin1Char('\n')
            + QString::fromUtf8(kLineSs);
        const auto sub = UriParser::parseLines(text);
        QCOMPARE(sub.nodes.size(), 2);
        QCOMPARE(sub.skipped.size(), 1);
        QCOMPARE(sub.skipped.first().outcome.error.code, QStringLiteral("XE-NODE-PROTO-010"));
    }
};

class AllowInsecureDowngradeTest : public QObject
{
    Q_OBJECT

private slots:
    void allowInsecureIsDroppedWithWarning()
    {
        const auto r = UriParser::parse(
            QStringLiteral("vless://39801d26-0556-455e-bd13-e0e03e96fb4e@a.example.com:443"
                           "?security=tls&sni=a.example.com&allowInsecure=1#n"));
        QVERIFY2(r.ok, "带 allowInsecure=1 的链接必须仍然解析成功（只是忽略该参数）");
        QVERIFY2(r.warnings.contains(kAllowInsecureWarning),
                 qPrintable(QStringLiteral("必须留下逐字 warning，实际：%1")
                                .arg(r.warnings.join(QStringLiteral(" | ")))));
    }

    void insecureAliasIsAlsoDropped()
    {
        const auto r = UriParser::parse(
            QStringLiteral("vless://39801d26-0556-455e-bd13-e0e03e96fb4e@b.example.com:443"
                           "?security=tls&sni=b.example.com&insecure=1#n"));
        QVERIFY2(r.ok, "带 insecure=1 的链接必须仍然解析成功");
        QVERIFY2(r.warnings.contains(kAllowInsecureWarning), "insecure 别名必须走同一条 warning");
    }

    void allowInsecureVariantsAreCaseInsensitive()
    {
        const QStringList variants = {
            QStringLiteral("allowinsecure=1"),
            QStringLiteral("ALLOWINSECURE=1"),
            QStringLiteral("skip-cert-verify=true"),
            QStringLiteral("verify_cert=0"),
        };
        for (const QString &variant : variants) {
            const auto r = UriParser::parse(
                QStringLiteral("vless://39801d26-0556-455e-bd13-e0e03e96fb4e@c.example.com:443"
                               "?security=tls&sni=c.example.com&%1#n").arg(variant));
            QVERIFY2(r.ok, qPrintable(QStringLiteral("%1 必须仍能解析成功").arg(variant)));
            QVERIFY2(r.warnings.contains(kAllowInsecureWarning),
                     qPrintable(QStringLiteral("%1 必须触发 allowInsecure warning").arg(variant)));
        }
    }

    void normalLinkHasNoAllowInsecureWarning()
    {
        const auto r = UriParser::parse(QString::fromUtf8(kLineTrojan));
        QVERIFY(r.ok);
        QVERIFY2(!r.warnings.contains(kAllowInsecureWarning),
                 "没有 allowInsecure 参数的链接不得误报该 warning");
    }
};

class SubscriptionMetaTest : public QObject
{
    Q_OBJECT

private slots:
    void userInfoLineIsParsed()
    {
        const QString text = readText(dataFile(QStringLiteral("sub_meta.txt")));
        QVERIFY2(!text.isEmpty(), "sub_meta.txt 缺失");

        const auto sub = UriParser::parseLines(text);
        QVERIFY2(sub.meta.hasUserInfo, "必须识别出 #subscription-userinfo 行");
        QCOMPARE(sub.meta.upload, Q_INT64_C(1234));
        QCOMPARE(sub.meta.download, Q_INT64_C(5678));
        QCOMPARE(sub.meta.total, Q_INT64_C(99999));
        QVERIFY2(sub.meta.expire.isValid(), "expire=1735689600 必须转成有效时间");
        QCOMPARE(sub.meta.expire.toSecsSinceEpoch(), Q_INT64_C(1735689600));
    }

    void metaAndCommentLinesAreNotNodes()
    {
        const QString text = readText(dataFile(QStringLiteral("sub_meta.txt")));
        const auto sub = UriParser::parseLines(text);

        QCOMPARE(sub.nodes.size(), 5);
        QCOMPARE(sub.skipped.size(), 0);
        for (const auto &node : sub.nodes) {
            QVERIFY2(!node.outcome.profile.name.startsWith(QLatin1Char('#')),
                     "节点名不得以 # 开头（说明把注释行当成了节点）");
        }
        QCOMPARE(sub.nodes.first().lineNo, 7);
    }

    void titleAndUpdateIntervalAreParsed()
    {
        const QString text = readText(dataFile(QStringLiteral("sub_meta.txt")));
        const auto sub = UriParser::parseLines(text);
        QCOMPARE(sub.meta.title, QStringLiteral("我的机场"));
        QCOMPARE(sub.meta.updateIntervalHours, 12);
    }

    void malformedNumbersFallBackToZero()
    {
        const QString text =
            QStringLiteral("#subscription-userinfo: upload=abc; download=5678; total=; expire=xyz\n")
            + QString::fromUtf8(kLineSs);
        const auto sub = UriParser::parseLines(text);
        QCOMPARE(sub.meta.upload, Q_INT64_C(0));
        QCOMPARE(sub.meta.download, Q_INT64_C(5678));
        QCOMPARE(sub.meta.total, Q_INT64_C(0));
        QVERIFY2(!sub.meta.expire.isValid(), "expire=xyz 必须视为无效时间");
        QCOMPARE(sub.nodes.size(), 1);
    }

    void zeroExpireMeansNeverExpires()
    {
        const QString text =
            QStringLiteral("#subscription-userinfo: upload=0; download=0; total=0; expire=0\n")
            + QString::fromUtf8(kLineSs);
        const auto sub = UriParser::parseLines(text);
        QVERIFY2(!sub.meta.expire.isValid(), "expire=0 必须置为无效时间（不过期）");
    }

    void userInfoKeyIsCaseInsensitive()
    {
        const QString text =
            QStringLiteral("#Subscription-Userinfo: upload=11; download=22; total=33; expire=0\n")
            + QString::fromUtf8(kLineSs);
        const auto sub = UriParser::parseLines(text);
        QVERIFY2(sub.meta.hasUserInfo, "键名大小写不同也必须识别");
        QCOMPARE(sub.meta.upload, Q_INT64_C(11));
        QCOMPARE(sub.meta.total, Q_INT64_C(33));
    }
};

class ParserBoundaryTest : public QObject
{
    Q_OBJECT

private slots:
    void vlessMissingUuidIsRejected()
    {
        const auto r = UriParser::parse(QStringLiteral("vless://@d.example.com:443?security=tls#n"));
        QVERIFY2(!r.ok, "缺 uuid 必须拒绝");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-FIELD-011"));
        QCOMPARE(r.error.field, QStringLiteral("id"));
        QVERIFY2(r.error.detail.isEmpty() || !r.error.detail.contains(QStringLiteral("@")),
                 "error.detail 不得回显原始链接");
    }

    void realityMissingPublicKeyIsRejected()
    {
        const auto r = UriParser::parse(
            QStringLiteral("vless://39801d26-0556-455e-bd13-e0e03e96fb4e@e.example.com:443"
                           "?security=reality&sni=e.example.com&type=tcp#n"));
        QVERIFY2(!r.ok, "reality 缺 pbk 必须拒绝");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-FIELD-011"));
        QCOMPARE(r.error.field, QStringLiteral("pbk"));
    }

    void trojanMissingPasswordIsRejected()
    {
        const auto r = UriParser::parse(QStringLiteral("trojan://@f.example.com:443?security=tls#n"));
        QVERIFY2(!r.ok, "trojan 缺密码必须拒绝");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-FIELD-011"));
        QCOMPARE(r.error.field, QStringLiteral("password"));
    }

    void outOfRangePortIsRejected()
    {
        const auto r = UriParser::parse(
            QStringLiteral("trojan://pw@g.example.com:70000?security=tls#n"));
        QVERIFY2(!r.ok, "端口 70000 必须拒绝");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-VALUE-012"));
        QCOMPARE(r.error.field, QStringLiteral("port"));
    }

    void zeroPortIsRejected()
    {
        const auto r = UriParser::parse(QStringLiteral("trojan://pw@h.example.com:0?security=tls#n"));
        QVERIFY2(!r.ok, "端口 0 必须拒绝");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-VALUE-012"));
    }

    void selfLoopToLocalInboundPortIsRejected()
    {
        const auto r = UriParser::parse(
            QStringLiteral("vless://39801d26-0556-455e-bd13-e0e03e96fb4e@127.0.0.1:10808"
                           "?security=tls&sni=a.example.com#n"));
        QVERIFY2(!r.ok, "指向本机 10808 的自环节点必须跳过");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-VALUE-012"));
    }

    void shadowsocksWithPluginIsSkipped()
    {
        const auto r = UriParser::parse(
            QStringLiteral("ss://YWVzLTI1Ni1nY206cGFzczEyMw@i.example.com:8388"
                           "?plugin=obfs-local%3Bobfs%3Dhttp#n"));
        QVERIFY2(!r.ok, "带 plugin 的 ss 必须跳过");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-PROTO-010"));
    }

    void shadowsocksUnknownMethodIsRejected()
    {
        const auto r = UriParser::parse(
            QStringLiteral("ss://cmM0LW1kNTpwYXNzMTIz@j.example.com:8388#n"));
        QVERIFY2(!r.ok, "白名单外的加密方式必须拒绝");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-VALUE-012"));
        QCOMPARE(r.error.field, QStringLiteral("method"));
    }

    void parserNeverThrows()
    {
        const QStringList nasty = {
            QStringLiteral("://"),
            QStringLiteral("vmess://"),
            QStringLiteral("vmess://!!!!notbase64!!!!"),
            QStringLiteral("ss://@:0#"),
            QStringLiteral("vless://@@@:443?"),
            QString(),
        };
        for (const QString &input : nasty) {
            bool threw = false;
            try {
                const auto r = UriParser::parse(input);
                Q_UNUSED(r);
            } catch (...) {
                threw = true;
            }
            QVERIFY2(!threw, qPrintable(QStringLiteral("解析 \"%1\" 时抛出了异常").arg(input)));
        }
    }

    void mixedSubscriptionSplitsNodesAndSkips()
    {
        const QString text =
            QString::fromUtf8(kLineVmess) + QLatin1Char('\n')
            + QString::fromUtf8(kLineVless) + QLatin1Char('\n')
            + QStringLiteral("trojan://@broken.example.com:443#no-password") + QLatin1Char('\n')
            + QString::fromUtf8(kLineSs) + QLatin1Char('\n')
            + QString::fromUtf8(kLineHysteria2);

        const auto sub = UriParser::parseLines(text);
        QCOMPARE(sub.nodes.size(), 4);
        QCOMPARE(sub.skipped.size(), 1);
        QCOMPARE(sub.skipped.first().lineNo, 3);
        QCOMPARE(sub.skipped.first().outcome.error.code, QStringLiteral("XE-NODE-FIELD-011"));
        QVERIFY2(sub.skipped.first().maskedHead.size() <= 16,
                 "maskedHead 必须截断到 16 字符以内");
    }

    void plainAndBase64ProduceSameNodes()
    {
        const QString plain = readText(dataFile(QStringLiteral("sub_plain.txt")));
        const QString encoded = readText(dataFile(QStringLiteral("sub_b64.txt")));

        QByteArray decoded;
        QVERIFY(Base64::decode(encoded.trimmed(), &decoded));
        const auto fromPlain = UriParser::parseLines(plain);
        const auto fromDecoded = UriParser::parseLines(QString::fromUtf8(decoded));

        QCOMPARE(fromPlain.nodes.size(), fromDecoded.nodes.size());
        QCOMPARE(fromPlain.skipped.size(), fromDecoded.skipped.size());
        for (int i = 0; i < fromPlain.nodes.size() && i < fromDecoded.nodes.size(); ++i) {
            QCOMPARE(fromPlain.nodes.at(i).outcome.profile.name,
                     fromDecoded.nodes.at(i).outcome.profile.name);
            QCOMPARE(fromPlain.nodes.at(i).outcome.profile.protocol,
                     fromDecoded.nodes.at(i).outcome.profile.protocol);
            QCOMPARE(fromPlain.nodes.at(i).outcome.profile.server,
                     fromDecoded.nodes.at(i).outcome.profile.server);
        }
    }
};

XRAYA_REGISTER_TEST(Base64DecodeTest)
XRAYA_REGISTER_TEST(UriParseProtocolTest)
XRAYA_REGISTER_TEST(FragmentDecodeTest)
XRAYA_REGISTER_TEST(UnsupportedSchemeTest)
XRAYA_REGISTER_TEST(AllowInsecureDowngradeTest)
XRAYA_REGISTER_TEST(SubscriptionMetaTest)
XRAYA_REGISTER_TEST(ParserBoundaryTest)

#include "test_uri_parser.moc"
