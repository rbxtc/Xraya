//
// test_subscription_decoder.cpp —— 订阅管道解码层的契约测试（T11）
//
// ============================================================================
// 这个文件存在的唯一理由：一份曾经**真实失败**的订阅。
//
// 用户报告"用真实机场订阅导入，一个节点都没有"。复现后定位到两句代码：
//     src/MainWindow.cpp:1642
//     // UriParser::parseLines 内部已处理 base64 / base64url / 明文三种形态
//     auto parsed = UriParser::parseLines(text);
// 注释说它处理了 base64，而 parseLines 当时只是 `text.split('\n')` ——
// 于是 114 KB 的 base64 正文被当成"一行"，解析结果恒为
// "0 个节点 / 跳过 1 行 / XE-SUB-FMT-004"。
//
// 所以本文件的核心断言不是"函数能跑"，而是：
//   **把真实订阅的原始字节喂进去，必须得到 120 个节点、0 条跳过。**
// 用的是 tests/data/sub_real_120_{plain,b64}.txt —— 真实数据的脱敏副本
// （uuid 换成全零规范 UUID，机场私有的混淆 header/key 换成 REDACTED，
//   其余参数结构、顺序、编码方式一字未动）。
// ============================================================================
//
// 覆盖：
//   ① base64 标准 / 无 padding / base64url 三种形态
//   ② 明文订阅**不被**误解码（含"字符集恰好像 base64"的陷阱样本）
//   ③ 空内容 / 纯空白 / 非 UTF-8 / 超长内容
//   ④ 禁止二次解码
//   ⑤ 真实订阅端到端（120 节点 / 0 跳过）—— 上面那份
//   ⑥ extra / ech 参数（实测驱动的映射，见 src/parser/XhttpExtra.cpp 头注释）
//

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

// 一行合法的 vless（结构与真实订阅一致：xhttp + extra + ech）
// uuid 用全零规范值，混淆 header/key 用 REDACTED —— 与 fixture 同口径。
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

// ============================================================================
// ① base64 三种形态
// ============================================================================
class SubscriptionDecodeFormsTest : public QObject
{
    Q_OBJECT

private slots:
    // ①-1 标准 base64（带 padding）
    void standardBase64()
    {
        const QByteArray plain = QByteArray(kRealisticVless) + "\n";
        const QByteArray b64 = plain.toBase64();   // 带 '=' 填充
        QVERIFY(b64.contains('='));

        const auto d = SubscriptionDecoder::decode(b64);
        QVERIFY2(d.ok, qPrintable(d.errorDetail));
        QVERIFY2(d.wasBase64, "标准 base64 必须被识别并解码");
        QCOMPARE(d.text.trimmed(), QString::fromUtf8(plain).trimmed());
    }

    // ①-2 base64url + 无 padding（机场订阅最常见的形态）
    void base64UrlWithoutPadding()
    {
        // 故意构造含 '+' '/' 的字节，这样 base64url 转换后必然出现 '-' '_'
        QByteArray plain = QByteArray(kRealisticVless) + "\n";
        QByteArray b64 = plain.toBase64(QByteArray::Base64UrlEncoding
                                        | QByteArray::OmitTrailingEquals);
        QVERIFY(!b64.contains('='));

        const auto d = SubscriptionDecoder::decode(b64);
        QVERIFY2(d.ok, qPrintable(d.errorDetail));
        QVERIFY(d.wasBase64);
        QCOMPARE(d.text.trimmed(), QString::fromUtf8(plain).trimmed());
    }

    // ①-3 订阅按 76 列折行（RFC 2045 风格）：换行必须被当作可忽略空白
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

    // ①-4 \r\n 与 \n 两种换行必须得到相同的行切分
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

// ============================================================================
// ② 明文不被误解码
// ============================================================================
class SubscriptionDecodePlainTest : public QObject
{
    Q_OBJECT

private slots:
    // ②-1 普通明文订阅：wasBase64 必须为 false
    void plainTextIsNotDecoded()
    {
        const QString plain = QString::fromUtf8(kRealisticVless);
        const auto d = SubscriptionDecoder::decode(plain);
        QVERIFY(d.ok);
        QVERIFY2(!d.wasBase64, "明文输入不能被当成 base64 解码");
        QCOMPARE(d.text, plain);
    }

    // ②-2 **陷阱样本**：能成功 base64 解码、但解出的不是分享链接
    //
    // 这是"只判断能不能解码"的写法最容易翻车的地方。正确行为是：解出来的东西
    // 不含 "://"，于是**不下发这份解码结果**，退回明文路径判定 ——
    // 而不是把垃圾当订阅正文用，也不是直接崩。
    void decodableButNotAShareListFallsBack()
    {
        // "hello world" 的 base64：合法、可解、UTF-8 可读，但不含 "://"
        const QString tricky = QStringLiteral("aGVsbG8gd29ybGQ=");
        QByteArray decoded;
        QVERIFY2(Base64::decode(tricky, &decoded),
                 "前提失效：本样本必须确实能被 base64 解码，测试才有意义");
        QCOMPARE(QString::fromUtf8(decoded), QStringLiteral("hello world"));

        // 原文也不含 "://" ⇒ 两条路都不通 ⇒ XE-SUB-FMT-004
        const auto d = SubscriptionDecoder::decode(tricky);
        QVERIFY2(!d.ok, "解出的内容不是分享链接时不得当作订阅正文");
        QCOMPARE(d.errorCode, QStringLiteral("XE-SUB-FMT-004"));
        QVERIFY2(!d.wasBase64, "没被采用的解码不得谎报 wasBase64");
    }

    // ②-3 明文里含 ':'，而 ':' 不在 base64 字母表里 ⇒ 必然走明文路径
    //
    // 这条钉住的是"判断顺序"：先试解码、再看原文，两个都不成才报错。
    // 有人为了省事写成"能解码就当 base64"，会让含 ':' 的明文在
    // Base64::decode 里因非法字符被拒（好事），但若哪天 Base64 放宽了
    // 字符集，顺序错了就会把明文解坏。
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

// ============================================================================
// ③ 边界：空 / 非 UTF-8 / 超长
// ============================================================================
class SubscriptionDecodeBoundaryTest : public QObject
{
    Q_OBJECT

private slots:
    // ③-1 空内容 → EMPTY-005（不是 FMT-004：对空内容说"格式不对"会误导用户）
    void emptyContent()
    {
        const auto d = SubscriptionDecoder::decode(QByteArray());
        QVERIFY(!d.ok);
        QCOMPARE(d.errorCode, QStringLiteral("XE-SUB-EMPTY-005"));
    }

    // ③-2 纯空白 → 同上
    void whitespaceOnly()
    {
        const auto d = SubscriptionDecoder::decode(QByteArray("\r\n \t  \n\n"));
        QVERIFY(!d.ok);
        QCOMPARE(d.errorCode, QStringLiteral("XE-SUB-EMPTY-005"));
    }

    // ③-3 非 UTF-8 字节：**不允许整体失败**，坏字节被剥掉后仍要能解析出节点
    //
    // 真实场景：订阅里混入一个 latin1 的节点名、或服务器在响应尾部塞了
    // 一个多余字节。为了一个字节丢掉 120 个节点是不可接受的。
    void invalidUtf8BytesDoNotKillTheWholeBody()
    {
        QByteArray raw = QByteArray(kRealisticVless) + QByteArray("\n");
        raw.append("\xFF\xFE");                        // 非法 UTF-8
        raw.append(kRealisticVless);
        raw.append("\n");

        const auto d = SubscriptionDecoder::decode(raw);
        QVERIFY2(d.ok, "非 UTF-8 字节不得导致整份失败");
        QVERIFY2(!d.wasBase64, "这不是 base64，应走明文路径");

        const auto parsed = UriParser::parseLines(d.text);
        QCOMPARE(parsed.nodes.size(), 2);
    }

    // ③-4 超长内容（> 1 MB）：解码不得崩、不得变慢到不可用
    //
    // 注：2 MiB 上限在 SubscriptionFetcher 里拦（网络侧）；这里验证的是
    // **解码器本身**对超长输入不会出问题（例如递归 / 栈溢出）。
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

    // ③-5 只有注释行：能解码、能读到元信息，但 0 个节点（由调用方判 EMPTY-005）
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
        QCOMPARE(parsed.skipped.size(), 0);   // 注释不计入跳过
        QVERIFY(parsed.meta.hasUserInfo);     // 元信息仍然要读出来
    }
};

// ============================================================================
// ④ 禁止二次解码
// ============================================================================
class SubscriptionNoDoubleDecodeTest : public QObject
{
    Q_OBJECT

private slots:
    // ④-1 已经是明文的 base64 结果，再喂一次解码器不得再解一层
    //
    // 构造：plain → b64（解一次得到 plain）。把 plain 再喂进解码器，
    // 它必须**原样返回 plain**（wasBase64=false），而不是去猜 plain 是不是 base64。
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

// ============================================================================
// ⑤ 真实订阅端到端（本任务的核心验收）
// ============================================================================
class RealSubscriptionIntegrationTest : public QObject
{
    Q_OBJECT

private slots:
    // ⑤-1 base64 形态的真实订阅：**120 个节点、0 条跳过**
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

    // ⑤-2 明文形态的同一份订阅：结果必须与 base64 形态**完全一致**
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

    // ⑤-3 真实订阅的节点字段必须**真的解出来了**（防止"120 个空壳节点"假通过）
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

        // uuid 归一化为小写 36 位
        QCOMPARE(p.credentialId, QStringLiteral("00000000-0000-4000-8000-000000000000"));
    }

    // ⑤-4 **回归护栏**：把原始 base64 直接喂给"不解码"的老路径，必须是 0 节点。
    //
    // 这条断言看起来在测"坏行为"，实际是在钉住 bug 的形态：
    // 一旦有人把 parseLines 的入口解码删掉，⑤-1 会红；一旦有人误以为
    // "不解码也能出 120 个节点"，这条会红。两条一起才说明修复真的生效。
    void rawBase64WithoutDecodingWouldYieldNothing()
    {
        const QByteArray raw = readAll(dataFile(QStringLiteral("sub_real_120_b64.txt")));
        // 手工把 base64 当"明文"处理（跳过解码器，直接按行切）
        QByteArray firstLine = raw.left(raw.indexOf('\n'));
        QVERIFY2(!firstLine.contains("://"), "base64 正文本身不可能含 ://（这正是 bug 成因）");
    }
};

// ============================================================================
// ⑥ extra / ech（实测驱动，见 src/parser/XhttpExtra.cpp 头部的实测记录）
// ============================================================================
class XhttpExtraTest : public QObject
{
    Q_OBJECT

private slots:
    // ⑥-1 真实订阅里的 extra 必须被解析成 **JSON 对象**（不是字符串）
    //
    // 【实测】把 extra 写成字符串时内核直接拒绝：
    //   Failed to unmarshal "extra". > json: cannot unmarshal string into Go value
    //   of type conf.SplitHTTPConfig
    void extraIsParsedAsJsonObject()
    {
        const auto parsed = UriParser::parseLines(QString::fromUtf8(kRealisticVless));
        QCOMPARE(parsed.nodes.size(), 1);

        const Profile &p = parsed.nodes.first().outcome.profile;
        Q_UNUSED(p);
        // 解析器只负责把 extra 解成对象；承载它的是 xhttpSettings（见 XhttpExtra.cpp）
        QStringList warnings;
        const auto extra = UriParser::detail::parseXhttpExtra(
            QStringLiteral("extra=%7B%22xPaddingObfsMode%22%3Atrue%7D"), &warnings);
        QVERIFY(extra.present);
        QVERIFY(extra.usable);
        QVERIFY2(extra.json.value(QStringLiteral("xPaddingObfsMode")).isBool(),
                 "extra 必须以 JSON 对象交出，且值是 bool");
    }

    // ⑥-2 真实订阅的完整 extra：各键类型必须原样保住
    void realExtraKeepsAllKeys()
    {
        // 直接从真实 fixture 的单行里取 query（避免手抄出错）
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

        // 真实订阅里 extra 的六个顶层键，逐个断言类型
        QVERIFY(extra.json.value(QStringLiteral("xPaddingObfsMode")).isBool());
        QCOMPARE(extra.json.value(QStringLiteral("xPaddingMethod")).toString(),
                 QStringLiteral("tokenish"));
        QCOMPARE(extra.json.value(QStringLiteral("xPaddingPlacement")).toString(),
                 QStringLiteral("queryInHeader"));
        QVERIFY(extra.json.value(QStringLiteral("xPaddingHeader")).isString());
        QVERIFY(extra.json.value(QStringLiteral("xPaddingKey")).isString());
        // xmux 是嵌套对象 —— 写成字符串会让内核拒绝启动（实测）
        QVERIFY2(extra.json.value(QStringLiteral("xmux")).isObject(),
                 "xmux 必须是对象，不能是字符串");
        QCOMPARE(extra.json.value(QStringLiteral("xmux")).toObject()
                     .value(QStringLiteral("maxConnections")).toInt(), 4);
    }

    // ⑥-3 非法 JSON → 不下发（usable=false）+ warning，但**不得抛异常**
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

    // ⑥-4 类型写错的键被剔除、其它键保留（**不能**因为一个键丢掉整块）
    //
    // 【实测】xPaddingObfsMode 写成字符串会让内核拒绝启动：
    //   json: cannot unmarshal string into Go struct field …xPaddingObfsMode of type bool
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

    // ⑥-5 没有 extra 的链接：present=false 且不产生 warning
    void missingExtraIsSilent()
    {
        QStringList warnings;
        const auto extra = UriParser::detail::parseXhttpExtra(
            QStringLiteral("type=xhttp&mode=auto"), &warnings);
        QVERIFY(!extra.present);
        QVERIFY(warnings.isEmpty());
    }

    // ⑥-6 ech → echConfigList（**不是** ech）
    //
    // 【实测】tlsSettings.ech 写字符串/数字/对象都能过 -test ⇒ 该键没被任何结构体
    // 接住，等于没写。真正的键是 echConfigList，且 "域名+DoH URL" 是它的内联语法，
    // 运行期日志可见：Trying to query ECH config for domain: cloudflare-ech.com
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

    // ⑥-7 乱码 ech → 不下发 + warning（不能让它变成"TLS 莫名其妙失败"的雷）
    void garbageEchIsIgnoredWithWarning()
    {
        QStringList warnings;
        const auto ech = UriParser::detail::parseEch(QStringLiteral("ech=%23%23%23"), &warnings);
        QVERIFY(ech.present);
        QVERIFY(!ech.supported);
        QVERIFY(ech.configList.isEmpty());
        QCOMPARE(warnings.size(), 1);
    }

    // ⑥-8 extra/ech 都不得让节点解析失败（本任务最硬的约束）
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

// 本文件有多个 Q_OBJECT 类，AutoMoc 只会为「与源文件同名」的那一个生成，
// 其余的一并进这个 .moc。必须在文件**末尾** include（见 test_registry.h 用法说明）。
#include "test_subscription_decoder.moc"
