#pragma once
//
// Redact —— 脱敏的唯一实现（CONTRACT §10、SPEC B9）
//
// 硬规则：凡是要进入「日志 / 磁盘上的 rawUri / UI 上的跳过原因」的文本，
// **必须**先过这里。XrayProcess、AppLog、MainWindow::appendLog 三处只许调它。
//
// 每一条字符串都是真实泄露案例来的：
//   · 节点列表里的 `rawUri` 会被用户截图发到群里 —— userinfo 里的 uuid/密码必须掩掉；
//   · 订阅 URL 里的 token 等同于账号密码 —— 只留 host；
//   · vmess 的凭据藏在 base64 里，肉眼看不出来，所以**必须解码后再掩**，
//     直接对 base64 做正则等于没掩（这是最容易漏的一条）。
//
// 设计取舍：脱敏是"宁多勿少"。掩多了顶多难排查，掩少了就是安全事故。
//

#include <QString>

namespace Redact {

// —— 任务书 T03 指定的两个主入口 ——

// 对一条分享链接脱敏，保留"能看出是什么协议、连哪台机器"的结构：
//   vless://3980…@us1.example.com:443?security=tls#🇺🇸 美国 → vless://***@us1.example.com:443?security=tls#🇺🇸 美国
// 具体处理：
//   · vmess://<base64>  → 解码 JSON 后掩 id，再原样编码回去（否则等于没掩）
//   · userinfo          → 整体替换成 ***
//   · 敏感 query 键     → 值替换成 ***（password / pbk / sid / token / psk …）
//   · 任何位置的 UUID   → 1111****5555 形态
QString uri(const QString &uri);

// 对任意自由文本脱敏（日志行、错误消息、跳过原因）：
//   · 文本里出现的分享链接按 uri() 逐个处理；
//   · 散落的 36 位 UUID → 1111****5555；
//   · key=value 形态的敏感键 → ***。
QString text(const QString &raw);

// —— CONTRACT §10 规定的细分函数（内部复用上面两个）——

QString uuid(const QString &v);              // 1111****5555；长度 < 8 → ****
QString password(const QString &);           // 恒 ****（不看入参，避免"空密码时漏掩"）
QString publicKey(const QString &v);         // 前 6 + …
QString subscriptionUrl(const QString &url); // https://host/…（路径与 query 全隐）
QString logLine(const QString &line);        // 兜底正则；等价于 text()

} // namespace Redact
