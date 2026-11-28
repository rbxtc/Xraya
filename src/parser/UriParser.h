#pragma once
//
// UriParser.h —— 分享链接 / 订阅正文解析（CONTRACT.md §4.1）
//
// 设计要点：
//   · **无 IO、无网络、无状态**：不读文件、不查 DNS、不生成 id / 时间戳。
//     调用方（ProfileStore）负责落库与补 id。
//   · **永不抛异常**：所有失败都走 ParseOutcome + 错误码，绝不让异常穿到 UI。
//   · **协议分支走注册表**（§4.1.1）：本头 + UriParser.cpp 里没有任何具体协议的
//     if/switch；协议实现分散在 parse_vmess.cpp / parse_vless.cpp / …，
//     各自由 XRAYA_REGISTER_SCHEME 自注册。
//   · 错误码只用 SPEC 词表里已有的：XE-SUB-FMT-004 / XE-NODE-PROTO-010 /
//     XE-NODE-FIELD-011 / XE-NODE-VALUE-012。
//   · **入口做一次整份 base64 解码**（SPEC R3）：parseLines 直接吃"HTTP 响应体原文"
//     也能正确解析 base64 订阅。这个决定见 parseLines 的注释。
//

#include "Profile.h"

#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVector>

namespace UriParser {

// ----------------------------------------------------------------------------
// 错误
// ----------------------------------------------------------------------------

struct ParseError {
    QString code;    // 只用 SPEC 词表里的码
    QString field;   // 出问题的字段名（如 "id"），可空
    QString detail;  // 人能看懂的一句，**不得含字段值**（脱敏；绝不能回显原始链接）
};

// ----------------------------------------------------------------------------
// 解析结果
// ----------------------------------------------------------------------------

struct ParseOutcome {
    bool         ok = false;
    ProfileDraft profile;      // ok==true 时有效
    ParseError   error;        // ok==false 时有效
    QStringList  warnings;     // 如 "[修正] trojan 无 tls 时按 tls 生成"

    // 补充说明（CONTRACT §3.1）：对"内核不支持的协议族"（tuic / ssr / ssh /
    // wireguard / 未知传输 quic-kcp）一律返回 ok=true，让用户**看得见**这条节点，
    // 由 isKernelSupported(profile.protocol) 决定灰显与禁止连接。
    // 只有连 server/port 都缺的残行才 ok=false（进 ImportReport.skipped[]）。
    // 这一分工保证 UI 上不会出现"节点凭空消失"。
};

// ----------------------------------------------------------------------------
// 订阅元信息（CONTRACT §4.9）
// ----------------------------------------------------------------------------

struct SubscriptionMeta {
    bool      hasUserInfo = false;
    qint64    upload = 0;
    qint64    download = 0;
    qint64    total = 0;
    QDateTime expire;                 // 秒级 unix → 本地时间；无效时 isValid()==false
    QString   title;                  // #profile-title
    int       updateIntervalHours = 0; // #profile-update-interval
};

// ----------------------------------------------------------------------------
// 订阅正文解析结果
// ----------------------------------------------------------------------------

struct LineResult {
    int          lineNo = 0;    // 1-based，指向**原始文本**里的真实行号（B3 要求文案带行号）
    ParseOutcome outcome;
    QString      maskedHead;    // 脱敏后的行首（前 12 字符 + "…"），供 UI 提示用
};

struct ParsedSubscription {
    // 订阅正文的**真实形态**（2026-11-28 新增：用户要求支持 Clash / sing-box 订阅）
    //
    // 为什么要把它回传给调用方，而不是让调用方自己猜：
    //   · 日志里"这份订阅是 Clash YAML"能立刻解释"为什么没有 base64 解码"；
    //   · 导入汇总文案要说清来源（用户贴了一份 sing-box 配置进来，得让他确认
    //     程序真的读懂了，而不是碰巧"节点数 0 但没报错"）；
    //   · 将来若要给 Clash 路径加"忽略 proxy-providers"之类的提示，判据在这里，
    //     不必在 UI 层再嗅一遍正文。
    enum class SourceFormat {
        ShareLinks,     // `vmess://` / `vless://` … 行列表（含整份 base64，原路径）
        ClashYaml,      // Clash / Mihomo YAML（`proxies:`）
        SingBoxJson,    // sing-box 配置 JSON（`outbounds`）
    };

    QVector<LineResult> nodes;    // 所有 xxx:// 行（含"识别出但不支持"的 ok=true 结果）
    QVector<LineResult> skipped;  // ok=false 的行
    SubscriptionMeta    meta;     // 从 `#subscription-userinfo:` 等行解析出来的元信息
    SourceFormat        sourceFormat = SourceFormat::ShareLinks;

    // 本次解析是否在**入口处**做过一次整份 base64 解码（SPEC R3②）。
    //
    // 为什么要把这个事实回传给调用方：
    //   · 行号（LineResult::lineNo）指向的是**解码后**文本里的行号。原因很明显：
    //     原始 base64 订阅在磁盘 / HTTP 响应里只有 1 行，拿它做行号毫无意义。
    //     但调用方若把行号展示给用户（"第 37 行跳过"），必须知道这个坐标系换过，
    //     否则 UI 提示的"第 37 行"在原文里根本不存在，用户会以为程序在胡说。
    //   · 排障时"这份订阅到底是不是 base64"是最常见的一个问题，直接读这个字段
    //     比再去猜"为什么 0 个节点"快得多。
    bool decodedFromBase64 = false;
};

// ----------------------------------------------------------------------------
// 接口（一次冻结）
// ----------------------------------------------------------------------------

// 唯一入口：scheme + 全文 → Draft（不生成 id/时间，不查网，不读写文件）
ParseOutcome parse(const QString &uri);

// 订阅正文 → 逐行结果（仍无 IO、无网络）
//
// 【入口会先做一次整份解码（SPEC R3），这是本函数的关键行为】
//   ① trim；② 若整串是合法 base64 且解出的内容含 "://" → 用解码结果；
//   ③ 否则原文含 "://" → 用原文；④ 否则整份失败（nodes / skipped 都为空）。
//
// 为什么把解码放进 parseLines 而不是留给调用方（方案 A，T11 决策）：
//   · 调用方原本有**两处**（MainWindow 的粘贴导入 + URL 导入），以后还会有
//     "刷新订阅"。把这件事外置，等于每加一个入口就多一次"忘记解码"的机会 ——
//     而忘记的后果不是报错，是"0 个节点、跳过 1 行"这种极难归因的静默失败
//     （真实事故就是这样发生的，见 SubscriptionDecoder.h 头部）。
//   · 解码器是**纯函数**（src/net/SubscriptionDecoder.h 只依赖 QtCore，无网络代码），
//     parser → 解码器 不构成"解析层依赖网络层"的倒挂，没有分层问题。
//
// 行级预处理（SPEC R4）：按 '\n' 切 → trim（含 '\r'）→ 丢空行 →
// 以 '#' 或 '//' 开头的行进元信息解析（**不是节点、不计入 skipped**）→
// 其余行进 parse()。
ParsedSubscription parseLines(const QString &text);

// 需要知道"解码失败的具体原因码"时用这个重载（如 XE-SUB-FMT-004 要弹给用户）。
// decodeError 非空时 result.nodes 为空、result.skipped 也为空 —— 因为
// "整份内容无法识别"与"内容能读但某几行有问题"是两种不同的失败，不能混。
ParsedSubscription parseLines(const QString &text, QString *decodeErrorCode,
                              QString *decodeErrorDetail);

// 便于 UI 提前判断"这条我认不认得"。
// **注意**：返回值不代表"能连"，能否连接一律看 isKernelSupported(profile.protocol)。
bool isSupportedScheme(const QString &scheme);

// 人话原因："不支持的协议（Xray 内核不支持）"
QString unsupportedReason(const QString &scheme);

// ----------------------------------------------------------------------------
// 错误码常量（避免各处手写字符串拼错；值必须与 SPEC 词表逐字一致）
// ----------------------------------------------------------------------------

namespace codes {
inline const QString kSubFormat   = QStringLiteral("XE-SUB-FMT-004");
inline const QString kNodeProto   = QStringLiteral("XE-NODE-PROTO-010");
inline const QString kNodeField   = QStringLiteral("XE-NODE-FIELD-011");
inline const QString kNodeValue   = QStringLiteral("XE-NODE-VALUE-012");
} // namespace codes

} // namespace UriParser
