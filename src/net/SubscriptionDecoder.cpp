//
// SubscriptionDecoder.cpp —— 订阅正文解码实现（SPEC R3）
//
// 实现顺序与 SPEC R3 的 ①→④ 一一对应，方便对照 review。
//

#include "SubscriptionDecoder.h"

#include "Base64.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QStringDecoder>
#include <QStringList>

namespace {

// SPEC 词表里的两个码（值必须逐字一致，不能在这里"顺手"造新码）
const QString kSubFormat = QStringLiteral("XE-SUB-FMT-004");
const QString kSubEmpty  = QStringLiteral("XE-SUB-EMPTY-005");

// 分享链接的语义锚点。base64 字母表里**没有** ':'，所以一旦解出 '://'，
// 几乎不可能是巧合 —— 这正是 SPEC R3② 用来区分"base64 订阅"与
// "恰好长得像 base64 的明文"的判据。
const QString kSchemeMarker = QStringLiteral("://");

// 换行归一化：\r\n → \n，单独的 \r → \n，然后整串 trim。
//
// 为什么要归一化 \r 而不只是把 \r 删掉：
//   机场订阅里三种换行都出现过（Unix / Windows / 老式 Mac）。若只删 '\r'，
//   一份纯 '\r' 分隔的正文会连成一行，parseLines 又变成"跳过 1 行"——
//   与本次事故一模一样的症状，只是换了个换行符。
QString normalizeNewlines(const QString &in)
{
    QString out;
    out.reserve(in.size());
    for (qsizetype i = 0; i < in.size(); ++i) {
        const QChar c = in.at(i);
        if (c == QLatin1Char('\r')) {
            // 把 "\r\n" 与单独的 "\r" 都压成单个 '\n'
            if (i + 1 < in.size() && in.at(i + 1) == QLatin1Char('\n')) {
                ++i;
            }
            out.append(QLatin1Char('\n'));
        } else {
            out.append(c);
        }
    }
    return out.trimmed();
}

// 字节 → QString。
//
// 为什么用 QStringDecoder 而不是 QString::fromUtf8：
//   两者都是"非法序列替换成 U+FFFD"，行为一致；这里显式用解码器只是为了
//   把"我们**允许**非 UTF-8 字节进来（替换后继续解析）"这个决定写在代码里。
//   绝不能在遇到非法字节时整体失败：真实订阅里偶尔混入单个坏字节，
//   为了一个字节丢掉 120 个节点是不可接受的。
QString toText(const QByteArray &raw)
{
    QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::ConvertInvalidToNull);
    // ConvertInvalidToNull 会把非法字节变成 U+0000；订阅正文里不可能有 NUL，
    // 所以随后统一剥掉 —— 这样"坏字节"不会污染行切分，也不会让 Base64::decode
    // 因为"含 NUL"而误判成二进制垃圾（见 Base64.cpp 的 isHumanReadable ②）。
    QString text = decoder.decode(raw);
    text.remove(QChar(u'\0'));
    return text;
}

// 整串是否"只由注释 / 元信息行组成"（每行都以 '#' 或 '//' 开头，空行忽略）。
//
// 为什么要单独认这种正文（SPEC R3 的必要补充）：
//   SPEC B2 明确规定"导入只含注释的响应 → 提示 XE-SUB-EMPTY-005"。
//   但注释行里通常没有 "://"（如 `#profile-title: 我的机场`），
//   若严格按 R3④"既不 base64 也不含 :// 就 FMT-004"，这类正文在解码阶段
//   就会被判成"格式错"，永远走不到 EMPTY-005 —— B2 的验收无法成立。
//   所以这里把"纯注释正文"视为**可识别的订阅内容**（它是空订阅，不是坏数据），
//   让下游按 R6 报 EMPTY-005（"该订阅没有可用节点"），语义也更准确：
//   用户看到"没有可用节点"会去检查订阅；看到"格式无法识别"只会以为链接错了。
bool onlyCommentLines(const QString &text)
{
    const QStringList lines = text.split(QLatin1Char('\n'));
    bool sawAny = false;
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty()) {
            continue;
        }
        sawAny = true;
        if (!line.startsWith(QLatin1Char('#')) && !line.startsWith(QStringLiteral("//"))) {
            return false;
        }
    }
    return sawAny;
}

// 解出来的文本"算不算订阅正文"。
//
// 三个强锚点（理由见 decode() 里 ② 的注释）：分享链接 / Clash YAML / sing-box JSON。
// 这里的判据刻意比 UriParser 里的嗅探更宽松一点（只判"疑似"）：
//   · 解码层只负责"要不要采用解码结果"，采用之后由 parser 精确判定形态；
//   · 若这里判错成"不是订阅"，用户得到的是 FMT-004（完全无从下手）；
//     若这里判宽了，最坏结果只是把一份不像订阅的 base64 交给 parser，
//     而 parser 会给出准确的"Clash 配置第 N 行……"之类的原因。
//   两种错法的代价不对称，所以这里选**宽松**。
bool looksLikeSubscriptionBody(const QString &text)
{
    if (text.contains(kSchemeMarker)) {
        return true;
    }
    // Clash YAML：顶格（或两格内）出现 `proxies:`
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.startsWith(QLatin1String("proxies:"))) {
            return true;
        }
    }
    // sing-box JSON：顶层对象里 `outbounds` 是数组，且至少一项带 type
    // （判据必须与 SingBoxSubset::looksLikeSingBox 一致 —— 两处判据分叉的
    //   症状就是"解码器认了、解析器不认"或反之，最终表现为 0 节点）
    const QString trimmed = text.trimmed();
    if (trimmed.startsWith(QLatin1Char('{')) && trimmed.endsWith(QLatin1Char('}'))) {
        QJsonParseError error{};
        const QJsonDocument doc = QJsonDocument::fromJson(trimmed.toUtf8(), &error);
        if (error.error == QJsonParseError::NoError && doc.isObject()) {
            const QJsonValue outbounds = doc.object().value(QStringLiteral("outbounds"));
            if (outbounds.isArray()) {
                for (const QJsonValue &item : outbounds.toArray()) {
                    if (item.isObject()
                        && item.toObject().value(QStringLiteral("type")).isString()) {
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

} // namespace

namespace SubscriptionDecoder {

Decoded decode(const QString &raw)
{
    Decoded result;

    // —— ① trim（顺便做换行归一化，见 normalizeNewlines 的理由）——
    const QString trimmed = normalizeNewlines(raw);

    // 空内容 / 纯空白：这不是"格式错"，而是"没有任何内容"。
    //
    // 归哪一码？SPEC §6 的 FMT-004 文案是"既不是 base64 也不是分享链接列表"，
    // 对空内容说这句话是误导（用户会以为格式不对，实际是服务器给了空响应）。
    // EMPTY-005 的文案是"该订阅没有可用节点"，对空内容恰好准确。
    // 所以这里返回 EMPTY-005 —— 与 fetcher 的"空响应体"判定口径一致。
    if (trimmed.isEmpty()) {
        result.ok = false;
        result.errorCode = kSubEmpty;
        result.errorDetail = QStringLiteral("订阅内容为空（服务器返回 0 字节或只有空白）");
        return result;
    }

    // —— ② 整串是合法 base64，且解出的内容"像订阅" ——
    //
    // 顺序不能反：必须**先**试解码再看结果，而不是先看原文有没有 "://"。
    // 反过来的话，一份"base64 里恰好含 //"的正文会被当成明文（base64 字母表
    // 里确实有 '/'，且 "//" 在 base64 里非常常见）。
    //
    // 【2026-11-28 扩展：语义锚点不止 "://"】
    //   原来只认"解出来含 ://"，理由是"base64 字母表里没有 ':'，解出 :// 不可能是巧合"。
    //   但用户要求支持 Clash / sing-box 订阅之后，这个判据漏掉了两类真实形态：
    //     · 整份 Clash YAML 被 base64 包一层（机场确实这么干）；
    //     · 整份 sing-box JSON 同理。
    //   它们解出来**一个 "://" 都没有**，于是被下面的 ③ 判成"明文不含 ://"→
    //   FMT-004，用户看到的就是"我的订阅导不进来"。
    //   所以锚点集合扩成三个，且都必须是**强**锚点（宁可漏认、不可误认）：
    //     · "://"                          —— 分享链接列表
    //     · 行首 `proxies:`（顶格或两格内） —— Clash YAML
    //     · 顶层 JSON 且含 "outbounds"      —— sing-box
    //   仍然**只解码一次**，绝不二次解码（SPEC R3 末句）。
    QByteArray decodedBytes;
    if (Base64::decode(trimmed, &decodedBytes)) {
        const QString decodedText = normalizeNewlines(toText(decodedBytes));
        if (looksLikeSubscriptionBody(decodedText)) {
            result.ok = true;
            result.text = decodedText;
            result.wasBase64 = true;
            return result;
        }
        // 解出来但不像订阅正文 → 不是订阅（可能是别的 base64 内容）。
        // **不要**在这里报错：继续走③，让"明文含 ://"的路径去判。
        // 这一条正是"明文恰好像 base64"的兜底。
    }

    // —— ③ 原文"像订阅正文" → 按明文处理 ——
    //
    // 【2026-11-28 修：这里曾经只认 "://"，与 parseLines 的判定分叉】
    //   实测反例（QA 独立复现，我复核过）：同一份**明文 Clash YAML**
    //       decode()     → ok=0  XE-SUB-FMT-004
    //       parseLines() → nodes=10
    //   今天没人受害只是因为 MainWindow 只调 parseLines；但解码器的契约已经和
    //   解析器相反，将来任何一处信了 `decode().ok` 就会把能导入的订阅报成格式错。
    //   契约必须是"decode 认得的 ⊇ parseLines 认得的"，所以这里直接复用同一个判据。
    if (looksLikeSubscriptionBody(trimmed)) {
        result.ok = true;
        result.text = trimmed;
        result.wasBase64 = false;
        return result;
    }

    // —— ③b 纯注释正文 → 按明文处理（下游报 EMPTY-005，见 onlyCommentLines 的理由）——
    if (onlyCommentLines(trimmed)) {
        result.ok = true;
        result.text = trimmed;
        result.wasBase64 = false;
        return result;
    }

    // —— ④ 两条路都不通 → XE-SUB-FMT-004 ——
    // errorDetail 只描述"看起来是什么"，**绝不回显正文内容**（可能含 token / uuid）。
    result.ok = false;
    result.errorCode = kSubFormat;
    result.errorDetail = QStringLiteral("无法识别订阅内容：既不是 base64 也不是分享链接列表");
    return result;
}

Decoded decode(const QByteArray &raw)
{
    return decode(toText(raw));
}

} // namespace SubscriptionDecoder
