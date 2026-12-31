
#include "Base64.h"
#include "Profile.h"
#include "SubscriptionDecoder.h"
#include "UriParser.h"
#include "XhttpExtra.h"

#include "test_registry.h"
#include "test_support.h"

#include <QtTest>

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace {

using XrayaTestSupport::dataFile;
using XrayaTestSupport::readAll;
using XrayaTestSupport::readText;

constexpr const char *kRealisticVless =
    "vless://00000000-0000-4000-8000-000000000000@www.hkt.com:443"
    "?security=tls&type=xhttp&mode=stream-one"
    "&extra=%7B%22xPaddingObfsMode%22%3Atrue%2C%22xPaddingMethod%22%3A%22tokenish%22"
    "%2C%22xPaddingPlacement%22%3A%22queryInHeader%22%2C%22xPaddingHeader%22%3A%22REDACTED%22"
    "%2C%22xPaddingKey%22%3A%22REDACTED%22%2C%22xmux%22%3A%7B%22maxConnections%22%3A4%7D%7D"
    "&ech=cloudflare-ech.com%2Bhttps%3A%2F%2Fdns.alidns.com%2Fdns-query"
    "&host=rbrx.dpdns.org&fp=firefox&sni=rbrx.dpdns.org&path=%2Fajax&encryption=none"
    "#%F0%9F%87%AD%F0%9F%87%B0_%E9%A6%99%E6%B8%AF_HKT%E5%AE%98%E7%BD%91";

} // namespace

class SubscriptionDecodeFormsTest : public QObject
{
    Q_OBJECT

private slots:
    void standardBase64()
    {
        const QByteArray plain = QByteArray(kRealisticVless) + "\n";
        const QByteArray b64 = plain.toBase64();
        QVERIFY(b64.contains('='));

        const auto d = SubscriptionDecoder::decode(b64);
        QVERIFY2(d.ok, qPrintable(d.errorDetail));
        QVERIFY2(d.wasBase64, "标准 base64 必须被识别并解码");
        QCOMPARE(d.text.trimmed(), QString::fromUtf8(plain).trimmed());
    }

    void base64UrlWithoutPadding()
    {
        QByteArray plain = QByteArray(kRealisticVless) + "\n";
        QByteArray b64 = plain.toBase64(QByteArray::Base64UrlEncoding
                                        | QByteArray::OmitTrailingEquals);
        QVERIFY(!b64.contains('='));

        const auto d = SubscriptionDecoder::decode(b64);
        QVERIFY2(d.ok, qPrintable(d.errorDetail));
        QVERIFY(d.wasBase64);
        QCOMPARE(d.text.trimmed(), QString::fromUtf8(plain).trimmed());
    }

    void wrappedBase64WithNewlines()
    {
        const QByteArray plain = QByteArray(kRealisticVless) + "\n";
        QByteArray b64 = plain.toBase64();
        QByteArray wrapped;
        for (qsizetype i = 0; i < b64.size(); i += 76) {
            wrapped += b64.mid(i, 76) + "\r\n";
        }

        const auto d = SubscriptionDecoder::decode(wrapped);
        QVERIFY2(d.ok, qPrintable(d.errorDetail));
        QVERIFY2(d.wasBase64, "折行的 base64 仍然是 base64，不能被当成明文");
    }

    void crlfAndLfAreEquivalent()
    {
        const QString line = QString::fromUtf8(kRealisticVless);
        const QString lf = line + QLatin1Char('\n') + line;
        const QString crlf = line + QStringLiteral("\r\n") + line;

        const auto fromLf = UriParser::parseLines(lf);
        const auto fromCrlf = UriParser::parseLines(crlf);
        QCOMPARE(fromLf.nodes.size(), 2);
        QCOMPARE(fromCrlf.nodes.size(), 2);
        QCOMPARE(fromLf.skipped.size(), 0);
        QCOMPARE(fromCrlf.skipped.size(), 0);
    }
};

class SubscriptionDecodePlainTest : public QObject
{
    Q_OBJECT

private slots:
    void plainTextIsNotDecoded()
    {
        const QString plain = QString::fromUtf8(kRealisticVless);
        const auto d = SubscriptionDecoder::decode(plain);
        QVERIFY(d.ok);
        QVERIFY2(!d.wasBase64, "明文输入不能被当成 base64 解码");
        QCOMPARE(d.text, plain);
    }

    void decodableButNotAShareListFallsBack()
    {
        const QString tricky = QStringLiteral("aGVsbG8gd29ybGQ=");
        QByteArray decoded;
        QVERIFY2(Base64::decode(tricky, &decoded),
                 "前提失效：本样本必须确实能被 base64 解码，测试才有意义");
        QCOMPARE(QString::fromUtf8(decoded), QStringLiteral("hello world"));

        const auto d = SubscriptionDecoder::decode(tricky);
        QVERIFY2(!d.ok, "解出的内容不是分享链接时不得当作订阅正文");
        QCOMPARE(d.errorCode, QStringLiteral("XE-SUB-FMT-004"));
        QVERIFY2(!d.wasBase64, "没被采用的解码不得谎报 wasBase64");
    }

    void plainWithSchemeIsAlwaysPlain()
    {
        const QString plain = QString::fromUtf8(kRealisticVless);
        QVERIFY2(plain.contains(QLatin1Char(':')), "前提：分享链接必然含 ':'");

        const auto d = SubscriptionDecoder::decode(plain);
        QVERIFY(d.ok);
        QVERIFY2(!d.wasBase64, "分享链接绝不能被当成 base64 解码");
        QCOMPARE(d.text, plain);
    }
};

class SubscriptionDecodeBoundaryTest : public QObject
{
    Q_OBJECT

private slots:
    void emptyContent()
    {
        const auto d = SubscriptionDecoder::decode(QByteArray());
        QVERIFY(!d.ok);
        QCOMPARE(d.errorCode, QStringLiteral("XE-SUB-EMPTY-005"));
    }

    void whitespaceOnly()
    {
        const auto d = SubscriptionDecoder::decode(QByteArray("\r\n \t  \n\n"));
        QVERIFY(!d.ok);
        QCOMPARE(d.errorCode, QStringLiteral("XE-SUB-EMPTY-005"));
    }

    void invalidUtf8BytesDoNotKillTheWholeBody()
    {
        QByteArray raw = QByteArray(kRealisticVless) + QByteArray("\n");
        raw.append("\xFF\xFE");
        raw.append(kRealisticVless);
        raw.append("\n");

        const auto d = SubscriptionDecoder::decode(raw);
        QVERIFY2(d.ok, "非 UTF-8 字节不得导致整份失败");
        QVERIFY2(!d.wasBase64, "这不是 base64，应走明文路径");

        const auto parsed = UriParser::parseLines(d.text);
        QCOMPARE(parsed.nodes.size(), 2);
    }

    void veryLongContentIsHandled()
    {
        QString body;
        const QString one = QString::fromUtf8(kRealisticVless) + QLatin1Char('\n');
        body.reserve(one.size() * 4000);
        for (int i = 0; i < 4000; ++i) {
            body += one;
        }
        QVERIFY(body.size() > 1000000);

        QElapsedTimer timer;
        timer.start();
        const auto parsed = UriParser::parseLines(body);
        const qint64 elapsed = timer.elapsed();

        QCOMPARE(parsed.nodes.size(), 4000);
        QVERIFY2(elapsed < 20000,
                 qPrintable(QStringLiteral("10 万行级输入解析耗时 %1 ms，疑似有二次方行为")
                                .arg(elapsed)));
    }

    void commentsOnly()
    {
        const QString body = QStringLiteral(
                                 "#profile-title: 我的机场\n"
                                 "#subscription-userinfo: upload=1; download=2; total=3; expire=0\n"
                                 "// 这是一行注释\n");
        const auto d = SubscriptionDecoder::decode(body);
        QVERIFY2(d.ok, "只有注释也算可识别内容（不是 JSON/HTML 垃圾）");

        const auto parsed = UriParser::parseLines(body);
        QCOMPARE(parsed.nodes.size(), 0);
        QCOMPARE(parsed.skipped.size(), 0);
        QVERIFY(parsed.meta.hasUserInfo);
    }
};

class SubscriptionNoDoubleDecodeTest : public QObject
{
    Q_OBJECT

private slots:
    void decodedResultIsNotDecodedAgain()
    {
        const QByteArray plain = QByteArray(kRealisticVless) + "\n";
        const QByteArray b64 = plain.toBase64();

        const auto once = SubscriptionDecoder::decode(b64);
        QVERIFY(once.ok);
        QVERIFY(once.wasBase64);

        const auto twice = SubscriptionDecoder::decode(once.text);
        QVERIFY2(twice.ok, "明文结果必须仍可用");
        QVERIFY2(!twice.wasBase64, "已解码的明文绝不能再次被 base64 解码");
        QCOMPARE(twice.text, once.text);
    }
};

class RealSubscriptionIntegrationTest : public QObject
{
    Q_OBJECT

private slots:
    void realBase64SubscriptionYields120Nodes()
    {
        const QByteArray raw = readAll(dataFile(QStringLiteral("sub_real_120_b64.txt")));
        QVERIFY2(!raw.isEmpty(), "fixture sub_real_120_b64.txt 缺失");

        QString code;
        QString detail;
        const auto parsed = UriParser::parseLines(QString::fromUtf8(raw), &code, &detail);

        QVERIFY2(code.isEmpty(), qPrintable(QStringLiteral("解码不应失败，却返回 %1").arg(code)));
        QVERIFY2(parsed.decodedFromBase64, "真实订阅是 base64 形态，必须走解码路径");
        QCOMPARE(parsed.nodes.size(), 120);
        QCOMPARE(parsed.skipped.size(), 0);
    }

    void realPlainSubscriptionMatchesBase64()
    {
        const QByteArray rawPlain = readAll(dataFile(QStringLiteral("sub_real_120_plain.txt")));
        const QByteArray rawB64 = readAll(dataFile(QStringLiteral("sub_real_120_b64.txt")));
        QVERIFY(!rawPlain.isEmpty());
        QVERIFY(!rawB64.isEmpty());

        const auto fromPlain = UriParser::parseLines(QString::fromUtf8(rawPlain));
        const auto fromB64 = UriParser::parseLines(QString::fromUtf8(rawB64));

        QVERIFY2(!fromPlain.decodedFromBase64, "明文本不该被当 base64");
        QVERIFY2(fromB64.decodedFromBase64, "base64 本必须被解码");

        QCOMPARE(fromPlain.nodes.size(), fromB64.nodes.size());
        QCOMPARE(fromPlain.skipped.size(), fromB64.skipped.size());
        for (int i = 0; i < fromPlain.nodes.size(); ++i) {
            const Profile &a = fromPlain.nodes.at(i).outcome.profile;
            const Profile &b = fromB64.nodes.at(i).outcome.profile;
            QCOMPARE(a.name, b.name);
            QCOMPARE(a.server, b.server);
            QCOMPARE(a.port, b.port);
            QCOMPARE(a.protocol, b.protocol);
            QCOMPARE(a.transport, b.transport);
            QCOMPARE(a.security, b.security);
        }
    }

    void realSubscriptionNodeFieldsAreParsed()
    {
        const QByteArray raw = readAll(dataFile(QStringLiteral("sub_real_120_b64.txt")));
        const auto parsed = UriParser::parseLines(QString::fromUtf8(raw));
        QVERIFY(!parsed.nodes.isEmpty());

        const Profile &p = parsed.nodes.first().outcome.profile;
        QCOMPARE(p.protocol, Protocol::Vless);
        QCOMPARE(p.transport, Transport::Xhttp);
        QCOMPARE(p.security, Security::Tls);
        QCOMPARE(p.server, QStringLiteral("www.hkt.com"));
        QCOMPARE(p.port, 443);
        QCOMPARE(p.xhttpMode, QStringLiteral("stream-one"));
        QCOMPARE(p.xhttpPath, QStringLiteral("/ajax"));
        QCOMPARE(p.sni, QStringLiteral("rbrx.dpdns.org"));
        QCOMPARE(p.fingerprint, QStringLiteral("firefox"));
        QVERIFY2(p.supported, "vless+xhttp+tls 是内核支持的组合");
        QVERIFY2(!p.name.isEmpty(), "节点名必须解出来");
        QVERIFY2(p.name.contains(QStringLiteral("香港")), "节点名里的中文必须正确解码");

        QCOMPARE(p.credentialId, QStringLiteral("00000000-0000-4000-8000-000000000000"));
    }

    void rawBase64WithoutDecodingWouldYieldNothing()
    {
        const QByteArray raw = readAll(dataFile(QStringLiteral("sub_real_120_b64.txt")));
        QByteArray firstLine = raw.left(raw.indexOf('\n'));
        QVERIFY2(!firstLine.contains("://"), "base64 正文本身不可能含 ://（这正是 bug 成因）");
    }
};

class XhttpExtraTest : public QObject
{
    Q_OBJECT

private slots:
    void extraIsParsedAsJsonObject()
    {
        const auto parsed = UriParser::parseLines(QString::fromUtf8(kRealisticVless));
        QCOMPARE(parsed.nodes.size(), 1);

        const Profile &p = parsed.nodes.first().outcome.profile;
        Q_UNUSED(p);
        QStringList warnings;
        const auto extra = UriParser::detail::parseXhttpExtra(
            QStringLiteral("extra=%7B%22xPaddingObfsMode%22%3Atrue%7D"), &warnings);
        QVERIFY(extra.present);
        QVERIFY(extra.usable);
        QVERIFY2(extra.json.value(QStringLiteral("xPaddingObfsMode")).isBool(),
                 "extra 必须以 JSON 对象交出，且值是 bool");
    }

    void realExtraKeepsAllKeys()
    {
        const QString line = QString::fromUtf8(kRealisticVless);
        const qsizetype q = line.indexOf(QLatin1Char('?'));
        const qsizetype h = line.indexOf(QLatin1Char('#'));
        const QString query = line.mid(q + 1, h - q - 1);

        QStringList warnings;
        const auto extra = UriParser::detail::parseXhttpExtra(query, &warnings);
        QVERIFY(extra.present);
        QVERIFY2(extra.usable, qPrintable(warnings.join(QStringLiteral("; "))));
        QVERIFY2(warnings.isEmpty(),
                 qPrintable(QStringLiteral("真实订阅的 extra 不该产生降级，却有：%1")
                                .arg(warnings.join(QStringLiteral("; ")))));

        QVERIFY(extra.json.value(QStringLiteral("xPaddingObfsMode")).isBool());
        QCOMPARE(extra.json.value(QStringLiteral("xPaddingMethod")).toString(),
                 QStringLiteral("tokenish"));
        QCOMPARE(extra.json.value(QStringLiteral("xPaddingPlacement")).toString(),
                 QStringLiteral("queryInHeader"));
        QVERIFY(extra.json.value(QStringLiteral("xPaddingHeader")).isString());
        QVERIFY(extra.json.value(QStringLiteral("xPaddingKey")).isString());
        QVERIFY2(extra.json.value(QStringLiteral("xmux")).isObject(),
                 "xmux 必须是对象，不能是字符串");
        QCOMPARE(extra.json.value(QStringLiteral("xmux")).toObject()
                     .value(QStringLiteral("maxConnections")).toInt(), 4);
    }

    void brokenExtraIsIgnoredWithWarning()
    {
        QStringList warnings;
        const auto extra = UriParser::detail::parseXhttpExtra(
            QStringLiteral("extra=%7B%22a%22%3A"), &warnings);   // '{"a":'
        QVERIFY(extra.present);
        QVERIFY2(!extra.usable, "坏 JSON 不得下发给内核");
        QCOMPARE(warnings.size(), 1);
        QVERIFY(warnings.first().contains(QStringLiteral("extra")));
    }

    void wrongTypedKeyIsDroppedOthersKept()
    {
        const QString extraJson = QStringLiteral(
            "{\"xPaddingObfsMode\":\"true\",\"xPaddingMethod\":\"tokenish\",\"myOwnKey\":123}");
        const QString query = QStringLiteral("extra=%1")
            .arg(QString::fromUtf8(QUrl::toPercentEncoding(extraJson)));

        QStringList warnings;
        const auto extra = UriParser::detail::parseXhttpExtra(query, &warnings);
        QVERIFY(extra.usable);
        QVERIFY2(!extra.json.contains(QStringLiteral("xPaddingObfsMode")),
                 "类型不对的键必须被剔除，否则内核起不来");
        QCOMPARE(extra.json.value(QStringLiteral("xPaddingMethod")).toString(),
                 QStringLiteral("tokenish"));
        QVERIFY2(extra.json.contains(QStringLiteral("myOwnKey")),
                 "不认识的键必须原样保留（内核会忽略，丢掉会在升级后缺功能）");
        QCOMPARE(warnings.size(), 1);
    }

    void numericXPaddingBytesIsAccepted()
    {
        QStringList warnings;
        const auto extra = UriParser::detail::parseXhttpExtra(
            QStringLiteral("extra=%7B%22xPaddingBytes%22%3A100%7D"), &warnings);
        QVERIFY(extra.present);
        QVERIFY2(extra.usable, qPrintable(warnings.join(QStringLiteral("; "))));
        QVERIFY2(warnings.isEmpty(), "numeric xPaddingBytes must not warn");
        QVERIFY2(extra.json.value(QStringLiteral("xPaddingBytes")).isDouble(),
                 "numeric xPaddingBytes must be preserved as a JSON number");
        QCOMPARE(extra.json.value(QStringLiteral("xPaddingBytes")).toInt(), 100);
    }

    void stringXPaddingBytesIsStillAccepted()
    {
        QStringList warnings;
        const auto extra = UriParser::detail::parseXhttpExtra(
            QStringLiteral("extra=%7B%22xPaddingBytes%22%3A%22100-200%22%7D"), &warnings);
        QVERIFY(extra.usable);
        QVERIFY(warnings.isEmpty());
        QCOMPARE(extra.json.value(QStringLiteral("xPaddingBytes")).toString(),
                 QStringLiteral("100-200"));
    }

    void invalidXPaddingBytesTypeIsDropped()
    {
        QStringList warnings;
        const auto extra = UriParser::detail::parseXhttpExtra(
            QStringLiteral("extra=%7B%22xPaddingBytes%22%3Atrue%2C"
                           "%22xPaddingMethod%22%3A%22tokenish%22%7D"),
            &warnings);
        QVERIFY(extra.usable);
        QVERIFY2(!extra.json.contains(QStringLiteral("xPaddingBytes")),
                 "boolean xPaddingBytes must still be rejected");
        QCOMPARE(extra.json.value(QStringLiteral("xPaddingMethod")).toString(),
                 QStringLiteral("tokenish"));
        QCOMPARE(warnings.size(), 1);
    }

    void missingExtraIsSilent()
    {
        QStringList warnings;
        const auto extra = UriParser::detail::parseXhttpExtra(
            QStringLiteral("type=xhttp&mode=auto"), &warnings);
        QVERIFY(!extra.present);
        QVERIFY(warnings.isEmpty());
    }

    void echMapsToConfigList()
    {
        QStringList warnings;
        const auto ech = UriParser::detail::parseEch(
            QStringLiteral("ech=cloudflare-ech.com%2Bhttps%3A%2F%2Fdns.alidns.com%2Fdns-query"),
            &warnings);
        QVERIFY(ech.present);
        QVERIFY2(ech.supported, qPrintable(warnings.join(QStringLiteral("; "))));
        QCOMPARE(ech.configList,
                 QStringLiteral("cloudflare-ech.com+https://dns.alidns.com/dns-query"));
    }

    void garbageEchIsIgnoredWithWarning()
    {
        QStringList warnings;
        const auto ech = UriParser::detail::parseEch(QStringLiteral("ech=%23%23%23"), &warnings);
        QVERIFY(ech.present);
        QVERIFY(!ech.supported);
        QVERIFY(ech.configList.isEmpty());
        QCOMPARE(warnings.size(), 1);
    }

    void extraAndEchNeverBreakNodeParsing()
    {
        const QByteArray body = QByteArray(kRealisticVless) + "\n";
        const auto parsed = UriParser::parseLines(QString::fromUtf8(body));
        QCOMPARE(parsed.nodes.size(), 1);
        QCOMPARE(parsed.skipped.size(), 0);
        QVERIFY(parsed.nodes.first().outcome.ok);
    }
};

XRAYA_REGISTER_TEST(SubscriptionDecodeFormsTest)
XRAYA_REGISTER_TEST(SubscriptionDecodePlainTest)
XRAYA_REGISTER_TEST(SubscriptionDecodeBoundaryTest)
XRAYA_REGISTER_TEST(SubscriptionNoDoubleDecodeTest)
XRAYA_REGISTER_TEST(RealSubscriptionIntegrationTest)
XRAYA_REGISTER_TEST(XhttpExtraTest)

#include "test_subscription_decoder.moc"
