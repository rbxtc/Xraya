#pragma once
//
// XhttpExtra.h —— 订阅链接里的 `extra=` / `ech=` 参数解析（实测驱动，见 .cpp 头注释）
//
// 为什么单独一个文件：
//   这两个参数**不在** CONTRACT §4.5 的映射表里（那份表写于它们出现之前），
//   处理它们属于 T11 订阅管道的新增事实。单独成文件可以让"哪些是新参数、
//   内核到底认哪个键名"集中在一处，而不是散进 applyStreamQuery 的 200 行里。
//
// 本文件**不做 IO、不读写 Profile**：产出的是"可以直接塞进 config 的 JSON 片段"，
// 由调用方决定落到哪一层。原因见 .cpp 里对 extra 归属层的实测结论。
//

#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace UriParser::detail {

// `extra=` 的解析结果。
struct XhttpExtra {
    bool        present = false;  // 链接里出现过 extra=
    bool        usable = false;   // true = json 是合法对象，可以下发给内核
    QJsonObject json;             // usable 时有效：规范化后的 extra 对象
};

// 解析 URL query 里的 `extra=`（值是 percent-encoded 的 JSON 对象）。
//
// 容错口径（**任何一条都不许让整条节点解析失败**）：
//   · 没有 extra=            → present=false，不产生 warning
//   · 不是合法 JSON / 不是对象 → present=true, usable=false + 一条中文 warning
//   · 合法对象但个别键类型不对 → 仍然 usable=true，剔掉那个键 + 一条 warning
//     （机场偶尔会写 "xPaddingObfsMode":"true" 这种字符串；整条丢掉会害用户
//       少一个能用的节点，剔掉一个混淆开关只是少一层伪装）
//   · 对象里含本客户端不认识的键 → 原样保留（**不要**过滤）：
//     Xray 26.x 对未知键是忽略而不是报错（实测），而丢掉未知键会在
//     内核新增参数时让配置悄悄退化。保留是最安全的一侧。
XhttpExtra parseXhttpExtra(const QString &queryRaw, QStringList *warnings);

// `ech=` 的解析结果。
struct EchSetting {
    bool    present = false;
    QString configList;  // 可直接写进 tlsSettings.echConfigList 的值
    bool    supported = false; // 见 .cpp：只有 "域名+DoH URL" 形态被认为可用
};

// 解析 URL query 里的 `ech=`。
//
// 【实测结论，2026-11-28】Xray 26.11.9 的 tlsSettings 里**没有** `ech` 这个键：
//   写 "ech": "任意内容"（字符串 / 数字 / 对象）都能通过 -test，说明它被当成
//   未知键忽略了；真正的键名是 **`echConfigList`**，而 `ech` 参数的值
//   "cloudflare-ech.com+https://dns.alidns.com/dns-query" 恰好就是
//   echConfigList 支持的内联语法（域名+DoH 服务器，运行期查 ECHConfigList）。
//   运行日志可证：Trying to query ECH config for domain: cloudflare-ech.com
//   with ECH server: https://dns.alidns.com/dns-query → Get ECH config: AEX+…
//   ⇒ 所以映射方向是 `ech` → `echConfigList`，而不是原样写 `ech`。
EchSetting parseEch(const QString &queryRaw, QStringList *warnings);

} // namespace UriParser::detail
