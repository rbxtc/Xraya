//
// test_uri_parser.cpp —— 订阅正文 / 分享链接解析的契约测试（TDD 先写红）
//
// ============================================================================
// 本文件在实现者交付以下头文件之前**无法编译**，这是预期的 TDD 红状态：
//
//     src/core/Profile.h          —— Profile / Protocol / Transport / Security
//                                    isKernelSupported(Protocol) / protocolDisplayName(Protocol)
//     src/parser/UriParser.h      —— UriParser::parse / parseLines / isSupportedScheme
//                                    / unsupportedReason，以及 ParseOutcome / ParseError
//                                    / ParsedSubscription / LineResult / SubscriptionMeta
//     src/parser/Base64.h         —— Base64::decode / Base64::encodeUrlSafe
//
// 以上接口的权威定义见 team/<run>/CONTRACT.md §3.1、§4.1、§4.3、§4.9。
// 实现者请照着 CONTRACT 实现，不要照本文件改契约；本文件只断言**外部可见行为**。
// ============================================================================
//
// 覆盖映射（对应任务书的 ①–⑥）：
//   ① Base64 订阅解码（标准 / 缺 padding / base64url / 明文）
//   ② 各协议 URI 解析（vmess / vless+reality / trojan / ss / hysteria2）
//   ③ 节点名 fragment URL 解码（emoji / %20）
//   ④ 不支持协议的标记（tuic 识别但不支持；未知协议跳过而不崩溃）
//   ⑤ allowInsecure 降级（识别、丢弃、留中文 warning）
//   ⑥ 元信息行解析（#subscription-userinfo 等，不算节点也不算跳过）
//   另加：§边界族的负向断言（字段缺失 / 取值越界 / 自环 / 非 URI 行）
//
// 证据口径：本文件只断言"解析结果的数据结构"，不涉及 UI、网络、磁盘。
//           凡是实现尚未落地而必须跳过的，一律 QSKIP 并留下原因，绝不"假通过"。
//

#include "Base64.h"        // 期望：src/parser/Base64.h
#include "Profile.h"       // 期望：src/core/Profile.h
#include "UriParser.h"     // 期望：src/parser/UriParser.h

#include "test_registry.h"
#include "test_support.h"

#include <QtTest>

#include <QString>
#include <QStringList>

namespace {

using XrayaTestSupport::dataFile;
using XrayaTestSupport::readText;

// 任务书给的真实样本（tests/data/sub_plain.txt）里的五行，逐字复制为常量，
// 这样即便 fixture 文件被误改，契约测试仍然独立成立。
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

// 节点名（vmess 的 ps 字段解码后的期望值）
const QString kNameVmess = QString::fromUtf8("\xF0\x9F\x87\xAF\xF0\x9F\x87\xB5 \xE6\x97\xA5\xE6\x9C\xAC\xE4\xB8\x9C\xE4\xBA\xAC 01");
const QString kNameVless = QString::fromUtf8("\xF0\x9F\x87\xBA\xF0\x9F\x87\xB8 \xE7\xBE\x8E\xE5\x9B\xBD\xE6\xB4\x9B\xE6\x9D\x89\xE7\x9F\xB6 02");
const QString kNameTrojan = QString::fromUtf8("\xF0\x9F\x87\xAD\xF0\x9F\x87\xB0 \xE9\xA6\x99\xE6\xB8\xAF 03");
const QString kNameSs = QString::fromUtf8("\xF0\x9F\x87\xB8\xF0\x9F\x87\xAC \xE6\x96\xB0\xE5\x8A\xA0\xE5\x9D\xA1 04");
const QString kNameHysteria2 = QString::fromUtf8("\xF0\x9F\x87\xB0\xF0\x9F\x87\xB7 \xE9\x9F\xA9\xE5\x9B\xBD 05");

// CONTRACT §4.5-D 指定的逐字文案（UI 原样展示，故测试逐字断言）
const QString kAllowInsecureWarning =
    QStringLiteral("该节点使用了已移除的 allowInsecure 参数，已自动忽略"
                   "（如需跳过证书校验请改用 pinnedPeerCertSha256）");

} // namespace

// ============================================================================
// ① Base64 订阅解码
// ============================================================================
class Base64DecodeTest : public QObject
{
    Q_OBJECT

private slots:
    // ①-1 标准 base64：整份订阅能解出可读文本且含 ://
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

    // ①-2 缺少 padding 必须能自动补齐。
    //      实测备注（2026-11-28，Qt 6.12.1）：QByteArray::fromBase64 对"缺 padding"
    //      其实**是容忍**的（长度 %4==2/3 时静默补齐），真正被拒绝的是长度 %4==1
    //      与含非法字符的输入。因此本用例不写"Qt 会失败"这种伪前提，
    //      只断言契约行为：无论是否带 padding，Base64::decode 都必须成功。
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

    // ①-3 base64url（- 和 _ 字母表）必须能解。
    //      实测备注：Qt 的默认解码器**不认** - 与 _，会解出错乱字节；
    //      必须先把 -→+、_→/ 再解。本用例就是钉住这一转换。
    void base64UrlAlphabetIsTolerated()
    {
        const QString urlSafe = readText(dataFile(QStringLiteral("sub_b64url.txt"))).trimmed();
        QVERIFY2(!urlSafe.isEmpty(), "sub_b64url.txt 缺失");
        QVERIFY2(urlSafe.contains(QLatin1Char('-')) || urlSafe.contains(QLatin1Char('_')),
                 "该 fixture 必须真的含 base64url 专有字符，否则测不到字母表转换");

        QByteArray raw;
        QVERIFY2(Base64::decode(urlSafe, &raw), "base64url 必须能解码");
        QVERIFY2(raw.contains("://"), "base64url 解码结果必须包含 ://");

        // 负向：base64url 解出的内容必须与标准 base64 解出的完全一致
        QByteArray fromStandard;
        QVERIFY(Base64::decode(readText(dataFile(QStringLiteral("sub_b64.txt"))).trimmed(),
                               &fromStandard));
        QCOMPARE(raw, fromStandard);
    }

    // ①-4 负向：明文订阅不是 base64，decode 必须返回 false（而不是解出垃圾）
    void plainTextIsNotTreatedAsBase64()
    {
        const QString plain = readText(dataFile(QStringLiteral("sub_plain.txt"))).trimmed();
        QVERIFY2(!plain.isEmpty(), "sub_plain.txt 缺失");

        QByteArray raw;
        QVERIFY2(!Base64::decode(plain, &raw),
                 "明文订阅不得被当成 base64 成功解码（否则会二次解码把节点解坏，见 SPEC R3）");
    }

    // ①-5 负向：长度 %4==1 在 base64 里是不可能合法的，必须拒绝
    void impossibleBase64LengthIsRejected()
    {
        const QString bad = QStringLiteral("YWJjZ"); // 5 字符，%4==1
        QCOMPARE(bad.size() % 4, 1);

        QByteArray raw;
        QVERIFY2(!Base64::decode(bad, &raw), "长度 %4==1 的输入必须判为非法 base64");
    }

    // ①-6 负向：含非字母表字符必须拒绝（Qt 默认解码器会静默丢字符，必须显式挡）
    void illegalCharactersAreRejected()
    {
        QByteArray raw;
        QVERIFY2(!Base64::decode(QStringLiteral("YWJj$$ZGU="), &raw),
                 "含非法字符的输入必须判为非法 base64");
    }

    // ①-7 encodeUrlSafe 是无 padding 的 URL-safe 编码（SIP002 用例要复用它造数据）
    void encodeUrlSafeProducesNoPadding()
    {
        const QString out = Base64::encodeUrlSafe(QByteArray("aes-256-gcm:pass123"));
        QVERIFY2(!out.isEmpty(), "encodeUrlSafe 不得返回空");
        QVERIFY2(!out.contains(QLatin1Char('=')), "URL-safe 编码必须不带 padding");
        QVERIFY2(!out.contains(QLatin1Char('+')) && !out.contains(QLatin1Char('/')),
                 "URL-safe 编码不得含 + 与 /");
    }
};

// ============================================================================
// ② 各协议 URI 解析（用 tests/data/sub_plain.txt 里的真实行）
// ============================================================================
class UriParseProtocolTest : public QObject
{
    Q_OBJECT

private slots:
    // ②-1 vmess://（base64 JSON）→ 协议 / 服务器 / 端口 / uuid / 传输 / TLS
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
        // §4.4：vmess 的 aid 只记录，写配置恒 0
        QCOMPARE(r.profile.alterId, 0);
        // ③ 顺带覆盖：vmess 的节点名在 JSON 的 ps 里，也必须还原 emoji
        QCOMPARE(r.profile.name, kNameVmess);
    }

    // ②-2 vless://（query 参数）→ 含 reality 的 pbk / sid / fp / sni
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

    // ②-3 trojan:// → protocol=trojan，密码正确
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

    // ②-4 ss://（SIP002）→ protocol=shadowsocks，method / password 正确
    void parsesShadowsocksSip002()
    {
        const auto r = UriParser::parse(QString::fromUtf8(kLineSs));
        QVERIFY2(r.ok, qPrintable(QStringLiteral("ss 解析失败：%1").arg(r.error.code)));
        QCOMPARE(r.profile.protocol, Protocol::Shadowsocks);
        QCOMPARE(r.profile.server, QStringLiteral("sg1.example.com"));
        QCOMPARE(r.profile.port, 8388);
        QCOMPARE(r.profile.ssMethod, QStringLiteral("aes-256-gcm"));
        QCOMPARE(r.profile.credentialPw, QStringLiteral("pass123"));
        // §4.6：ss 恒 tcp + 无 TLS
        QCOMPARE(r.profile.transport, Transport::Tcp);
        QCOMPARE(r.profile.security, Security::None);
    }

    // ②-5 hysteria2:// → protocol=hysteria2（注意：xray 配置里才叫 hysteria）
    void parsesHysteria2()
    {
        const auto r = UriParser::parse(QString::fromUtf8(kLineHysteria2));
        QVERIFY2(r.ok, qPrintable(QStringLiteral("hysteria2 解析失败：%1").arg(r.error.code)));
        // 落库协议名是 hysteria2（不是 hysteria）；hysteria 只出现在 config.json 里
        QCOMPARE(r.profile.protocol, Protocol::Hysteria2);
        QCOMPARE(r.profile.server, QStringLiteral("hy.example.com"));
        QCOMPARE(r.profile.port, 443);
        QCOMPARE(r.profile.credentialPw, QStringLiteral("pass"));
        QCOMPARE(r.profile.sni, QStringLiteral("hy.example.com"));
        // §4.7：传输恒 Hysteria、安全恒 Tls
        QCOMPARE(r.profile.transport, Transport::Hysteria);
        QCOMPARE(r.profile.security, Security::Tls);
    }

    // ②-6 hy2:// 是 hysteria2:// 的等价别名，必须解析成同一结果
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

    // ②-7 每个已支持协议都必须被 isKernelSupported 判为可连（防止解析成功但被 UI 灰掉）
    void supportedProtocolsAreKernelSupported()
    {
        QVERIFY(isKernelSupported(Protocol::Vmess));
        QVERIFY(isKernelSupported(Protocol::Vless));
        QVERIFY(isKernelSupported(Protocol::Trojan));
        QVERIFY(isKernelSupported(Protocol::Shadowsocks));
        QVERIFY(isKernelSupported(Protocol::Hysteria2));
    }

    // ②-8 负向：这些协议内核明确跑不了，必须判为不可支持
    void unsupportedProtocolsAreNotKernelSupported()
    {
        QVERIFY(!isKernelSupported(Protocol::Tuic));
        QVERIFY(!isKernelSupported(Protocol::Unsupported));
    }
};

// ============================================================================
// ③ 节点名（fragment）URL 解码
// ============================================================================
class FragmentDecodeTest : public QObject
{
    Q_OBJECT

private slots:
    // ③-1 名字含 emoji（🇯🇵 日本东京 01）必须原样还原
    void emojiInFragmentSurvives()
    {
        const auto r = UriParser::parse(QString::fromUtf8(kLineVmess));
        QVERIFY(r.ok);
        QCOMPARE(r.profile.name, kNameVmess);
        // 明确断言不是 latin1 误解码的产物
        QVERIFY2(!r.profile.name.contains(QChar(0xFFFD)), "名称里不得出现替换字符 U+FFFD");
    }

    // ③-2 名字里的 %20 必须解码成空格
    void percentEncodedSpaceIsDecoded()
    {
        const auto r = UriParser::parse(
            QStringLiteral("trojan://pw@h.example.com:443#Hello%20World%2001"));
        QVERIFY2(r.ok, "带 %20 的 fragment 必须解析成功");
        QCOMPARE(r.profile.name, QStringLiteral("Hello World 01"));
        QVERIFY2(!r.profile.name.contains(QStringLiteral("%20")),
                 "名称里不得残留未解码的 %20");
    }

    // ③-3 负向边界：fragment 为空时按协议缺省命名，绝不留空名
    void emptyFragmentFallsBackToDefaultName()
    {
        const auto r = UriParser::parse(QStringLiteral("trojan://pw@h2.example.com:443"));
        QVERIFY2(r.ok, "无 fragment 的合法链接必须解析成功");
        QVERIFY2(!r.profile.name.trimmed().isEmpty(), "名称不得为空，必须有缺省命名");
    }

    // ③-4 负向：超长名称截断到 64 字符（截断不拒绝，SPEC §节点数据模型）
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

// ============================================================================
// ④ 不支持协议的标记
// ============================================================================
class UnsupportedSchemeTest : public QObject
{
    Q_OBJECT

private slots:
    // ④-1 tuic:// → 解析成功（能在列表里看见），但 supported=false（不可连接）
    void tuicParsesButIsMarkedUnsupported()
    {
        const auto r = UriParser::parse(
            QStringLiteral("tuic://39801d26-0556-455e-bd13-e0e03e96fb4e:pw@tuic.example.com:443"
                           "#%E6%9F%90%E4%B8%8D%E6%94%AF%E6%8C%81%E8%8A%82%E7%82%B9"));
        QVERIFY2(r.ok, "tuic 必须被识别（ok=true），而不是整行丢弃");
        QCOMPARE(r.profile.protocol, Protocol::Tuic);
        // "supported=false" 在本项目里的唯一投影就是 isKernelSupported
        QVERIFY2(!isKernelSupported(r.profile.protocol), "tuic 必须判为内核不支持");
        QVERIFY2(!r.profile.unsupportedReason.isEmpty(),
                 "不支持协议必须带上人话原因（供 UI tooltip 用）");
    }

    // ④-2 未知协议 → 返回失败并给拒绝码，绝不崩溃
    void unknownSchemeIsSkippedNotCrashed()
    {
        const auto r = UriParser::parse(QStringLiteral("totally-unknown://abc@x.example.com:1#n"));
        QVERIFY2(!r.ok, "未知协议必须返回 ok=false，而不是崩溃或半成品");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-PROTO-010"));
        QVERIFY(r.profile.server.isEmpty() || r.profile.port == 0);
    }

    // ④-3 负向：完全不是 URI 的行 → XE-SUB-FMT-004
    void nonUriLineIsRejectedWithFormatCode()
    {
        const auto r = UriParser::parse(QStringLiteral("this line is not a uri at all"));
        QVERIFY2(!r.ok, "非 URI 行必须失败");
        QCOMPARE(r.error.code, QStringLiteral("XE-SUB-FMT-004"));
    }

    // ④-4 负向：空串不得崩溃
    void emptyLineIsRejected()
    {
        const auto r = UriParser::parse(QString());
        QVERIFY2(!r.ok, "空串必须失败而不是崩溃");
        QVERIFY2(!r.error.code.isEmpty(), "失败必须带拒绝码");
    }

    // ④-5 未知协议混在订阅里 → 只进 skipped，不影响其它行（每行独立）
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

// ============================================================================
// ⑤ allowInsecure 降级
// ============================================================================
class AllowInsecureDowngradeTest : public QObject
{
    Q_OBJECT

private slots:
    // ⑤-1 vless 里带 allowInsecure=1 → 解析成功，但记 warning（字段被丢弃）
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

    // ⑤-2 insecure=1 同样必须被识别并丢弃
    void insecureAliasIsAlsoDropped()
    {
        const auto r = UriParser::parse(
            QStringLiteral("vless://39801d26-0556-455e-bd13-e0e03e96fb4e@b.example.com:443"
                           "?security=tls&sni=b.example.com&insecure=1#n"));
        QVERIFY2(r.ok, "带 insecure=1 的链接必须仍然解析成功");
        QVERIFY2(r.warnings.contains(kAllowInsecureWarning), "insecure 别名必须走同一条 warning");
    }

    // ⑤-3 负向：大小写混写也必须识别（真实订阅里有 allowinsecure / skip-cert-verify 等写法）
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

    // ⑤-4 负向：不带该参数的正常链接**不得**出现这条 warning（防误报）
    void normalLinkHasNoAllowInsecureWarning()
    {
        const auto r = UriParser::parse(QString::fromUtf8(kLineTrojan));
        QVERIFY(r.ok);
        QVERIFY2(!r.warnings.contains(kAllowInsecureWarning),
                 "没有 allowInsecure 参数的链接不得误报该 warning");
    }
};

// ============================================================================
// ⑥ 元信息行解析
// ============================================================================
class SubscriptionMetaTest : public QObject
{
    Q_OBJECT

private slots:
    // ⑥-1 #subscription-userinfo 的流量 / 到期必须解析出来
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

    // ⑥-2 以 # 开头的行不得被当成节点，也不得计入"跳过"
    void metaAndCommentLinesAreNotNodes()
    {
        const QString text = readText(dataFile(QStringLiteral("sub_meta.txt")));
        const auto sub = UriParser::parseLines(text);

        // fixture 里共 5 行节点（vmess/vless/trojan/ss/hysteria2）
        QCOMPARE(sub.nodes.size(), 5);
        // 注释行与元信息行既不进 nodes 也不进 skipped
        QCOMPARE(sub.skipped.size(), 0);
        for (const auto &node : sub.nodes) {
            QVERIFY2(!node.outcome.profile.name.startsWith(QLatin1Char('#')),
                     "节点名不得以 # 开头（说明把注释行当成了节点）");
        }
        // 行号必须指向真实节点行（fixture 前 6 行是元信息/注释/空行）
        QCOMPARE(sub.nodes.first().lineNo, 7);
    }

    // ⑥-3 元信息里的其它字段（标题 / 更新间隔）也要能取到
    void titleAndUpdateIntervalAreParsed()
    {
        const QString text = readText(dataFile(QStringLiteral("sub_meta.txt")));
        const auto sub = UriParser::parseLines(text);
        QCOMPARE(sub.meta.title, QStringLiteral("我的机场"));
        QCOMPARE(sub.meta.updateIntervalHours, 12);
    }

    // ⑥-4 负向：数字非法时该项按 0，不失败（真实机场会写坏）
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
        QCOMPARE(sub.nodes.size(), 1); // 元信息坏掉不影响节点解析
    }

    // ⑥-5 负向：expire=0 视为"不过期" → expire 无效
    void zeroExpireMeansNeverExpires()
    {
        const QString text =
            QStringLiteral("#subscription-userinfo: upload=0; download=0; total=0; expire=0\n")
            + QString::fromUtf8(kLineSs);
        const auto sub = UriParser::parseLines(text);
        QVERIFY2(!sub.meta.expire.isValid(), "expire=0 必须置为无效时间（不过期）");
    }

    // ⑥-6 负向：键名大小写不敏感（真实订阅里存在 #Subscription-Userinfo:）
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

// ============================================================================
// 边界族的负向断言（SPEC §4.2 十族里与解析器直接相关的部分）
// ============================================================================
class ParserBoundaryTest : public QObject
{
    Q_OBJECT

private slots:
    // B-1 必填字段缺失：vless 缺 uuid → XE-NODE-FIELD-011（不许自动生成 uuid）
    void vlessMissingUuidIsRejected()
    {
        const auto r = UriParser::parse(QStringLiteral("vless://@d.example.com:443?security=tls#n"));
        QVERIFY2(!r.ok, "缺 uuid 必须拒绝");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-FIELD-011"));
        QCOMPARE(r.error.field, QStringLiteral("id"));
        QVERIFY2(r.error.detail.isEmpty() || !r.error.detail.contains(QStringLiteral("@")),
                 "error.detail 不得回显原始链接");
    }

    // B-2 必填字段缺失：reality 缺 pbk → XE-NODE-FIELD-011
    void realityMissingPublicKeyIsRejected()
    {
        const auto r = UriParser::parse(
            QStringLiteral("vless://39801d26-0556-455e-bd13-e0e03e96fb4e@e.example.com:443"
                           "?security=reality&sni=e.example.com&type=tcp#n"));
        QVERIFY2(!r.ok, "reality 缺 pbk 必须拒绝");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-FIELD-011"));
        QCOMPARE(r.error.field, QStringLiteral("pbk"));
    }

    // B-3 必填字段缺失：trojan 无密码 → XE-NODE-FIELD-011
    void trojanMissingPasswordIsRejected()
    {
        const auto r = UriParser::parse(QStringLiteral("trojan://@f.example.com:443?security=tls#n"));
        QVERIFY2(!r.ok, "trojan 缺密码必须拒绝");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-FIELD-011"));
        QCOMPARE(r.error.field, QStringLiteral("password"));
    }

    // B-4 取值越界：端口 70000 → XE-NODE-VALUE-012
    void outOfRangePortIsRejected()
    {
        const auto r = UriParser::parse(
            QStringLiteral("trojan://pw@g.example.com:70000?security=tls#n"));
        QVERIFY2(!r.ok, "端口 70000 必须拒绝");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-VALUE-012"));
        QCOMPARE(r.error.field, QStringLiteral("port"));
    }

    // B-5 取值越界：端口 0 → XE-NODE-VALUE-012
    void zeroPortIsRejected()
    {
        const auto r = UriParser::parse(QStringLiteral("trojan://pw@h.example.com:0?security=tls#n"));
        QVERIFY2(!r.ok, "端口 0 必须拒绝");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-VALUE-012"));
    }

    // B-6 自反关系（§4.2 自反族）：server 指向本机 inbound 端口必须跳过，防流量打回自己
    void selfLoopToLocalInboundPortIsRejected()
    {
        const auto r = UriParser::parse(
            QStringLiteral("vless://39801d26-0556-455e-bd13-e0e03e96fb4e@127.0.0.1:10808"
                           "?security=tls&sni=a.example.com#n"));
        QVERIFY2(!r.ok, "指向本机 10808 的自环节点必须跳过");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-VALUE-012"));
    }

    // B-7 ss 带 plugin → 跳过并给 PROTO-010（Xray 侧需额外插件）
    void shadowsocksWithPluginIsSkipped()
    {
        const auto r = UriParser::parse(
            QStringLiteral("ss://YWVzLTI1Ni1nY206cGFzczEyMw@i.example.com:8388"
                           "?plugin=obfs-local%3Bobfs%3Dhttp#n"));
        QVERIFY2(!r.ok, "带 plugin 的 ss 必须跳过");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-PROTO-010"));
    }

    // B-8 ss method 不在白名单 → XE-NODE-VALUE-012
    void shadowsocksUnknownMethodIsRejected()
    {
        // rc4-md5:pass123 的 base64
        const auto r = UriParser::parse(
            QStringLiteral("ss://cmM0LW1kNTpwYXNzMTIz@j.example.com:8388#n"));
        QVERIFY2(!r.ok, "白名单外的加密方式必须拒绝");
        QCOMPARE(r.error.code, QStringLiteral("XE-NODE-VALUE-012"));
        QCOMPARE(r.error.field, QStringLiteral("method"));
    }

    // B-9 解析器绝不允许抛异常穿出去（契约 §4.10：永不 throw）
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

    // B-10 整份订阅：成功行与跳过行必须分别归位，且行号可定位（B3 要求文案带行号）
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
        // maskedHead 用于 UI 提示，必须已脱敏（不得是完整链接）
        QVERIFY2(sub.skipped.first().maskedHead.size() <= 16,
                 "maskedHead 必须截断到 16 字符以内");
    }

    // B-11 明文订阅与 base64 订阅必须得到完全一样的结果（A2 的解析层保证）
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
