//
// XhttpExtra.cpp —— `extra=` / `ech=` 的参数规范化（全部结论来自实测，逐条注明）
//
// ============================================================================
// 一、实测方法与结果（Xray 26.11.9 / 2026-11-28，命令与输出见 T11 交付说明）
// ============================================================================
//
// A. `extra` 应该写在哪一层？
//    · `xhttpSettings.extra = <对象>`          → Configuration OK  ✅
//    · `xhttpSettings` 顶层直接摊平各键        → Configuration OK  （也接受，但不是订阅链接的语义）
//    · `xhttpSettings.extra = "<JSON 字符串>"` → **失败**：
//        Failed to unmarshal "extra". > json: cannot unmarshal string into Go value of type conf.SplitHTTPConfig
//      ⇒ extra 必须是 **JSON 对象**，不能是它的字符串形式。
//      订阅链接里的值是 percent-encoded 的 JSON 文本，所以本文件解析后
//      **必须**以 QJsonObject 交付，绝不能把原字符串透传下去（那样 -test 会炸）。
//
// B. extra 里的键内核认不认？
//    · `extra.xPaddingMethod = "BOGUS"`  → unsupported padding method: BOGUS   （认，且校验值）
//    · `extra.xPaddingPlacement="BOGUS"` → unsupported padding placement: BOGUS（认）
//    · `extra.xmux.maxConnections="x"`  → cannot unmarshal string …            （认，且校验类型）
//    · `extra.bogusKey=123`             → OK（未知键被忽略，不报错）
//    ⇒ 这些键在 extra 里是**真被解析**的，不是死键。所以类型写错必须拦下来，
//      否则用户拿到的是"能导入但内核起不来"的节点（比导入失败更难查）。
//
// C. extra 到底影响连通性吗（**这条最关键，决定要不要做这件事**）：
//    用真实订阅第 1 行的参数（www.hkt.com:443 / xhttp stream-one / TLS+firefox）
//    起两个本地 socks 出站，各跑 4 轮 curl https://www.cloudflare.com：
//      · 不带 extra               → 0/4 成功（全部超时 / TLS 层就断）
//      · 只带 extra               → 4/4 成功
//      · 只带 ech（→echConfigList）→ 0/4 成功
//    ⇒ **extra 是这条节点的连通必需项**，不是"可有可无的伪装增强"。
//      这也解释了用户的原始症状里"导不进来"之后紧接着就是"连不上"：
//      两件事同源 —— 这批节点必须把 extra 下发到 config 才连得上。
//
// D. `ech` 的正确键名：
//    · `tlsSettings.ech = <任意值>` → 三种类型（string/number/object）**全部 OK**
//      ⇒ 它没被任何结构体接住 = 未知键被忽略 = **写 ech 等于没写**。
//    · `tlsSettings.echConfigList = "AAA="` → OK；写数字/对象 → 反序列化失败
//      ⇒ echConfigList 是 string 类型、被真正解析。
//    · `tlsSettings.echConfigList = "" 订阅里的那种值""` → OK，且**运行期日志**：
//        Trying to query ECH config for domain: cloudflare-ech.com
//        with ECH server: https://dns.alidns.com/dns-query
//        Get ECH config: AEX+DQBBxgAgACCsoXC9kpPkYuSV5eo9wTBZ5uldQhHIvoi7usvCRXy3QQAEAAEAAQASY2xvdWRmbGFyZS1lY2guY29tAAA=
//      ⇒ `域名+DoH URL` 是 echConfigList 支持的内联语法，运行期真的去查了 ECH 配置。
//    ⇒ 映射方向：`ech` → `tlsSettings.echConfigList`（**不是** `ech`）。
//
// ============================================================================
// 二、为什么"不认识就忽略但要留 warning"
// ============================================================================
// 这两个参数都是**机场侧新增**的，内核每年都在加新键（xPadding* 就是 26.x 才有的）。
// 本客户端不可能穷举。所以口径是：
//   · 能识别的键 → 规范化后下发（类型不对就剔掉该键，不剔整个 extra）
//   · 不认识的键 → **原样保留**（内核会忽略，保留才不会在内核升级后丢功能）
//   · 整块坏掉（非 JSON / 非对象）→ 不下发 + 一条中文 warning，**节点照常导入**
// 绝不允许"一个混淆参数写坏了"导致用户少一个节点。
//

#include "XhttpExtra.h"

#include "parse_internal.h"   // percentDecode / queryValue

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QRegularExpression>
#include <QUrl>

namespace {

// 取一个 query 值。
// 注意：queryValue 内部**已经**做过一次 percent-decode（见 UriParser.cpp），
// 这里绝不能再解一次 —— 双重解码会把 "extra=%7B%22a%22%3A1%7D" 这类
// 正确输入里的 %XX 再解一层，得到被改坏的 JSON。
QString decodeValue(const QString &queryRaw, const QString &key)
{
    return UriParser::detail::queryValue(queryRaw, key);
}

// extra 里**类型必须严格**的键 —— 实测 B 段给了反例（写错类型 → 内核拒绝启动）。
//   键名 → 期望的 JSON 类型（本表只列布尔/数字/字符串/对象四种，够用）
enum class ExpectType { Bool, Number, String, Object };

struct KeyRule {
    const char *key;
    ExpectType  type;
};

// 只列**实测过**的键。没实测过的键一律不校验（原样保留）——
// 猜一个类型规则去拦它，比不拦更危险（会剔掉内核本来认的键）。
constexpr KeyRule kStrictKeys[] = {
    {"xPaddingObfsMode", ExpectType::Bool},
    {"xPaddingMethod", ExpectType::String},
    {"xPaddingPlacement", ExpectType::String},
    {"xPaddingHeader", ExpectType::String},
    {"xPaddingKey", ExpectType::String},
    {"xPaddingBytes", ExpectType::String},   // 形如 "100-1000"，是**字符串**不是数字
    {"xmux", ExpectType::Object},
};

bool matchesType(const QJsonValue &value, ExpectType type)
{
    switch (type) {
    case ExpectType::Bool:
        return value.isBool();
    case ExpectType::Number:
        return value.isDouble();
    case ExpectType::String:
        return value.isString();
    case ExpectType::Object:
        return value.isObject();
    }
    return false;
}

// 剔掉类型不对的键，并留一条 warning（**只提键名，不回显值**：
// 值里可能带伪装用的 header 名，但更主要的是"错误文案里塞原文"是本工程的禁忌）。
QJsonObject sanitizeStrictKeys(const QJsonObject &in, QStringList *warnings)
{
    QJsonObject out = in;
    for (const KeyRule &rule : kStrictKeys) {
        const QString key = QString::fromLatin1(rule.key);
        if (!out.contains(key)) {
            continue;
        }
        if (!matchesType(out.value(key), rule.type)) {
            out.remove(key);
            if (warnings != nullptr) {
                warnings->append(
                    QStringLiteral("[降级] xhttp 混淆参数 %1 类型不合法，已忽略该项").arg(key));
            }
        }
    }
    return out;
}

} // namespace

namespace UriParser::detail {

XhttpExtra parseXhttpExtra(const QString &queryRaw, QStringList *warnings)
{
    XhttpExtra result;

    // 只在**真的是 xhttp 传输**时才处理：别的传输类型下 extra 没有意义，
    // 写了也是内核忽略。这里仍然解析（为了 present 标志准确），但调用方
    // 应只在 transport==Xhttp 时把它下发。
    const QString rawValue = decodeValue(queryRaw, QStringLiteral("extra"));
    if (rawValue.trimmed().isEmpty()) {
        return result;   // present = false
    }
    result.present = true;

    QJsonParseError parseError{};
    const QJsonDocument document =
        QJsonDocument::fromJson(rawValue.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        // 非 JSON / 是数组 / 是裸字符串 → 不下发。节点仍然导入（见文件头 §二）。
        if (warnings != nullptr) {
            warnings->append(
                QStringLiteral("[降级] xhttp 混淆参数 extra 不是合法的 JSON 对象，已忽略"));
        }
        return result;
    }

    result.json = sanitizeStrictKeys(document.object(), warnings);
    result.usable = true;
    return result;
}

EchSetting parseEch(const QString &queryRaw, QStringList *warnings)
{
    EchSetting result;

    const QString value = decodeValue(queryRaw, QStringLiteral("ech")).trimmed();
    if (value.isEmpty()) {
        return result;   // present = false
    }
    result.present = true;

    // —— 合法性判定：只认 echConfigList 的**内联语法** ——
    //
    // echConfigList 接受两种形态（官方文档 + 实测）：
    //   ① 一段 base64 的 ECHConfigList（服务端给你的二进制配置）
    //   ② "域名+DoH URL" —— 运行期去查（订阅链接里出现的都是这种）
    //
    // 判据刻意宽松但**有锚点**：必须含 "+" 且前半段像域名、后半段是 https URL。
    // 为什么要有锚点而不是"非空就下发"：echConfigList 是 string 类型，写什么都能过
    // -test（实测），一个乱码值会被原样带进真实握手，然后表现为"TLS 莫名其妙失败"——
    // 这种错误没有任何日志指向 ech，是典型的"埋雷"。宁可不下发。
    const qsizetype plus = value.indexOf(QLatin1Char('+'));
    const bool looksInline = plus > 0
        && value.mid(plus + 1).startsWith(QLatin1String("https://"), Qt::CaseInsensitive)
        && value.left(plus).contains(QLatin1Char('.'));

    if (looksInline) {
        result.configList = value;
        result.supported = true;
        return result;
    }

    // 形态②：长度像 base64 的 ECHConfigList。这里只做"像不像"的粗判，
    // 真正能不能用由内核在握手时决定 —— 我们不做 ECH 解析（那是密码学库的活）。
    static const QRegularExpression kBase64ish(QStringLiteral("^[A-Za-z0-9+/=_-]{16,}$"));
    if (kBase64ish.match(value).hasMatch()) {
        result.configList = value;
        result.supported = true;
        return result;
    }

    // 其它形态：不下发 + warning。**不阻断**该节点。
    if (warnings != nullptr) {
        warnings->append(
            QStringLiteral("[降级] ech 参数格式无法识别，已忽略（不影响该节点连接）"));
    }
    return result;
}

} // namespace UriParser::detail
