//
// test_clash_singbox.cpp —— Clash YAML / sing-box JSON 订阅解析的契约测试
//
// ============================================================================
// 这个文件存在的理由（与 test_subscription_decoder.cpp 同源）：
//
// 用户要求"加入 sin box clash 链接支持"。这两类订阅正文**不是** `xxx://` 行列表，
// 在旧实现下会被判成"整份无法识别（XE-SUB-FMT-004）" —— 用户看到的就是
// "我的订阅导不进来"。所以这里的核心断言不是"函数能跑"，而是：
//   **把一份真实形态的 Clash / sing-box 配置喂进 UriParser::parseLines
//     （注意是那条 UI 真正调用的入口），必须得到节点、且不报格式错。**
//
// 断言口径：
//   · 走**公开入口** parseLines —— 只测 ClashSubset::parse 会漏掉"接线没接"这类
//     最致命的问题（历史上正是"parseLines 内部已处理 base64"这句假注释导致了
//     真实订阅 0 节点）。
//   · 走**真实形态的 fixture**（tests/data/sub_clash_mixed.yaml / sub_singbox_mixed.json），
//     而不是在测试里拼一个最小串 —— 缩进、引号、行内注释、流式 alpn 这些
//     恰恰是自写 YAML 最容易错的地方，只测最小串等于不测。
// ============================================================================
//
// 覆盖映射：
//   ① Clash：vless+reality+grpc / vless+tls+ws / vmess / trojan+ws / ss / hy2
//   ② Clash：不支持的 type（anytls）必须**可见地**落库灰显，不消失
//   ③ Clash：tuic 与分享链接路径同口径（protocol=tuic + supported=false）
//   ④ Clash：ss 白名单外的 cipher 必须跳过（rc4-md5）
//   ⑤ Clash：network: h2 → xhttp 迁移 + h2Migrated 标记
//   ⑥ Clash：skip-cert-verify 识别并丢弃（allowInsecure 家族）
//   ⑦ sing-box：outbounds 里的 selector/direct/block/dns **不算**跳过
//   ⑧ sing-box：reality 三件套在 tls.reality 下的字段名
//   ⑨ 格式嗅探：分享链接列表不会被误判成 YAML / JSON
//   ⑩ 坏输入：缩进错乱 / 未闭合流式集合 / 坏 JSON 必须报格式错而不是静默 0 节点
//   ⑪ 整份 base64 包着的 Clash YAML 也要认（真实机场出现过这种形态）
//

#include "ClashSubset.h"
#include "Profile.h"
#include "SingBoxSubset.h"
#include "SubscriptionDecoder.h"
#include "UriParser.h"
#include "YamlLite.h"

#include "test_registry.h"
#include "test_support.h"

#include <QtTest>

#include <QString>
#include <QStringList>

namespace {

using XrayaTestSupport::dataFile;
using XrayaTestSupport::readText;

// 找一条指定名字的节点（名称在 fixture 里是唯一标识）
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

} // namespace

// ============================================================================
// ① YAML 子集解析器本身的契约
// ============================================================================
class YamlLiteTest : public QObject
{
    Q_OBJECT

private slots:
    // 缩进决定结构；同名键后者覆盖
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

    // 序列；序列项内联首个键 + 后续同缩进键属于同一项（Clash 的核心形态）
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

    // 流式序列 / 流式映射 / 跨行的流式序列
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

    // 引号语义：单引号内 '' 转义；双引号内 \n 转义；引号内 '#' 不是注释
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
        // '#' 前面不是空白 → 是值的一部分（YAML 规则）
        QCOMPARE(doc.root.find(QStringLiteral("d"))->asString(), QStringLiteral("a#b"));
    }

    // 隐式类型只允许 null/true/false：**纯数字必须保持字符串**
    // （否则 `password: 0123` 会变成八进制 83，节点"能解析、连不上"）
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

    // 明确不支持的语法必须报错，不能"尽力解析"出一个错树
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

    // 缩进错乱要报出行号（用户要能定位到"第 N 行"）
    void badIndentReportsLine()
    {
        const QString yaml = QStringLiteral(
            "a: 1\n"
            "   b: 2\n");
        const auto doc = YamlLite::parse(yaml);
        QVERIFY(!doc.ok);
        QVERIFY(doc.errorLine > 0);
    }

    // 未闭合的流式集合
    void unclosedFlowFails()
    {
        const auto doc = YamlLite::parse(QStringLiteral("a: [1, 2\nb: 3\n"));
        QVERIFY(!doc.ok);
    }

    // 制动表
    void tabIndentRejected()
    {
        const auto doc = YamlLite::parse(QStringLiteral("a:\n\tb: 1\n"));
        QVERIFY(!doc.ok);
    }
};

// ============================================================================
// ② Clash 订阅（真实形态 fixture）
// ============================================================================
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

    // 整份能被识别（这一条是本次需求的验收核心）
    void subscriptionIsRecognized()
    {
        QVERIFY2(m_decodeError.isEmpty(),
                 qPrintable(QStringLiteral("Clash 订阅被判成格式错误：%1 %2")
                                .arg(m_decodeError, m_decodeDetail)));
        QCOMPARE(m_parsed.sourceFormat, UriParser::ParsedSubscription::SourceFormat::ClashYaml);
        QVERIFY(m_parsed.nodes.size() >= 9);
    }

    // vless + reality + grpc：传输/安全/公钥/短 id 都要落对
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

    // vless + tls + ws：path / Host / alpn（流式数组）/ servername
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

    // vmess：alterId>0 必须降级为 0 并留 warning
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

    // trojan：密码里的 '#' 和 '"' 必须原样保住；security 恒 tls
    void trojanPasswordKeptVerbatim()
    {
        const auto *node = findByName(m_parsed, QStringLiteral("台湾-trojan-ws"));
        QVERIFY(node != nullptr);
        const Profile &p = node->outcome.profile;
        QCOMPARE(p.protocol, Protocol::Trojan);
        QCOMPARE(p.credentialPw, QStringLiteral("trojan#pass\"word"));
        QCOMPARE(p.security, Security::Tls);
        QCOMPARE(p.transport, Transport::Ws);
        // skip-cert-verify 必须留下 allowInsecure 家族的逐字 warning
        bool sawDeprecated = false;
        for (const QString &warning : node->outcome.warnings) {
            if (warning.contains(QStringLiteral("allowInsecure"))) {
                sawDeprecated = true;
            }
        }
        QVERIFY2(sawDeprecated, "skip-cert-verify 应产生 allowInsecure 弃用提示");
    }

    // ss：cipher 在白名单内可连接；带数值端口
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

    // ss：白名单外 cipher 必须跳过（不是"入库连不上"）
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

    // hysteria2 + hy2 别名都要认，且 transport 恒 hysteria、security 恒 tls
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

    // tuic：与分享链接路径完全同口径（落库 + supported=false + 原 scheme）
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

    // 认不出的 type：可见地不支持（不消失）
    void unknownTypeVisibleButUnsupported()
    {
        const auto *node = findByName(m_parsed, QStringLiteral("加拿大-anytls"));
        QVERIFY2(node != nullptr, "认不出的 type 不能静默丢弃");
        const Profile &p = node->outcome.profile;
        QCOMPARE(p.protocol, Protocol::Unsupported);
        QCOMPARE(p.unsupportedScheme, QStringLiteral("anytls"));
        QVERIFY(!p.supported);
    }

    // network: h2 → xhttp 迁移 + h2Migrated 标记（SPEC B23）
    void h2MigratesToXhttp()
    {
        const auto *node = findByName(m_parsed, QStringLiteral("澳洲-h2-migrated"));
        QVERIFY(node != nullptr);
        const Profile &p = node->outcome.profile;
        QCOMPARE(p.transport, Transport::Xhttp);
        QVERIFY2(p.h2Migrated, "h2 必须打 h2Migrated 标记，不能静默迁移");
        QCOMPARE(p.xhttpPath, QStringLiteral("/h2path"));
        // h2-opts.host 是数组，取第一个
        QCOMPARE(p.xhttpHost, QStringLiteral("h2.example.com"));
    }

    // 注释里的 subscription-userinfo 也要能读到（流量条依赖它）
    void subscriptionUserInfoScanned()
    {
        QVERIFY(m_parsed.meta.hasUserInfo);
        QCOMPARE(m_parsed.meta.upload, Q_INT64_C(1073741824));
        QCOMPARE(m_parsed.meta.download, Q_INT64_C(2147483648));
        QCOMPARE(m_parsed.meta.total, Q_INT64_C(107374182400));
        QVERIFY(m_parsed.meta.expire.isValid());
    }

    // 每个节点都必须有名字、端口合法（结构性自检）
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

// ============================================================================
// ③ sing-box 订阅（真实形态 fixture）
// ============================================================================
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

    // selector / direct / block / dns 不是节点，**也不能算跳过**
    void routingSkeletonIsNotSkipped()
    {
        // fixture 里唯一该被跳过的是 `美国-ss-old`（aes-256-cfb 不在白名单）。
        // 所以断言口径是"跳过清单里只有它"，而不是"跳过为空" ——
        // 后者会把"白名单真的生效了"这个正向能力一起测掉。
        QCOMPARE(m_parsed.skipped.size(), 1);
        QCOMPARE(m_parsed.skipped.first().outcome.error.field, QStringLiteral("method"));
        QVERIFY(findByName(m_parsed, QStringLiteral("proxy")) == nullptr);
        QVERIFY(findByName(m_parsed, QStringLiteral("direct")) == nullptr);
        QVERIFY(findByName(m_parsed, QStringLiteral("block")) == nullptr);
        QVERIFY(findByName(m_parsed, QStringLiteral("dns-out")) == nullptr);
    }

    // vless + reality：私钥名在 tls.reality.public_key / short_id / handshake.server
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

    // vless + ws + alpn 数组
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

    // trojan + httpupgrade + insecure（allowInsecure 家族）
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

    // ss 白名单外 method → skipped；白名单内 → 可用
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

// ============================================================================
// ④ 格式嗅探与坏输入
// ============================================================================
class SubscriptionFormatSniffTest : public QObject
{
    Q_OBJECT

private slots:
    // 普通分享链接列表不能被误判成 YAML / JSON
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

    // 真实分享链接 fixture（120 节点）在加了嗅探之后必须**完全不受影响**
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

    // 整份 base64 包着的 Clash YAML 也要认（真实机场出现过）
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

    // 锚点像 Clash 但 YAML 坏了：必须报格式错，**不能**退化成"跳过 N 行"
    void brokenClashYamlReportsFormatError()
    {
        const QString body = QStringLiteral(
            "proxies:\n"
            "  - name: a\n"
            "     type: vless\n");   // 多缩进一格
        QString code;
        QString detail;
        const auto parsed = UriParser::parseLines(body, &code, &detail);
        QVERIFY(!code.isEmpty());
        QVERIFY(parsed.nodes.isEmpty());
        QVERIFY2(detail.contains(QStringLiteral("Clash")), qPrintable(detail));
    }

    // 坏 JSON 同样要报格式错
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

    // 只有 proxies: 而没有任何节点的合法 Clash 配置 → 0 节点但**不报格式错**
    // （下游按 XE-SUB-EMPTY-005 报"没有可用节点"，与分享链接路径口径一致）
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

    // 自环节点必须被挡（与分享链接路径同一判据）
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

    // ========================================================================
    // 以下两条是 QA 独立验收报出来的缺陷的回归（2026-11-28）
    // ========================================================================

    // 【③】SubscriptionDecoder::decode() 与 parseLines() 对"明文 Clash"必须同向。
    //
    // 缺陷原样：decode() 的明文分支只认 "://"，于是同一份明文 Clash YAML
    //   decode()     → ok=0  XE-SUB-FMT-004
    //   parseLines() → nodes=10
    // 今天没人受害只因为 MainWindow 只调 parseLines。但契约已经分叉：
    // 将来任何一处信了 `decode().ok`，就会把能导入的订阅报成格式错。
    // 不变量：**decode 认得的 ⊇ parseLines 认得的**。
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

    // 【④】sing-box 嗅探不能过严：只含 outbounds 的最小合法配置也要认。
    //
    // 缺陷原样：早期判据除 outbounds 外还要求 log/dns/inbounds/route 之一。
    //   只含 outbounds 的最小配置 → 0 节点 + FMT-004
    //   同一份 + 一个无关的 "log" 键 → 立刻解析出 1 节点
    // "多一个无关键就能导入"说明判据锚错了地方。正确锚点是 outbounds 元素自身带 type。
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

    // 但"防巧合"不能因此丢掉：一份元素里**没有 type** 的 JSON 不该被当成配置。
    void jsonWithoutTypedOutboundsIsNotSingBox()
    {
        const QString json = QStringLiteral("{\"outbounds\":[{\"server\":\"a.example.com\"}]}");
        QVERIFY(!SingBoxSubset::looksLikeSingBox(json));
        // 以及一份普通 JSON 对象（没 outbounds）也不认
        QVERIFY(!SingBoxSubset::looksLikeSingBox(QStringLiteral("{\"a\": 1}")));
    }
};

XRAYA_REGISTER_TEST(YamlLiteTest)
XRAYA_REGISTER_TEST(ClashSubscriptionTest)
XRAYA_REGISTER_TEST(SingBoxSubscriptionTest)
XRAYA_REGISTER_TEST(SubscriptionFormatSniffTest)

// 一个 .cpp 里多个 Q_OBJECT 类：AutoMoc 只为与文件同名的那一个生成，
// 其余的一并进这个 .moc。必须在文件末尾 include（见 test_registry.h）。
#include "test_clash_singbox.moc"
