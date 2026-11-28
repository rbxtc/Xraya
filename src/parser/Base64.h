#pragma once
//
// Base64.h —— 全模块唯一的 base64 实现（CONTRACT.md §4.3）
//
// 为什么不能直接用 QByteArray::fromBase64：
//   【实测 2026-11-28，Qt 6.12.1】
//   · 长度 %4 == 2 / 3（缺 padding）时 Qt **会静默补齐**并解码成功；
//   · 长度 %4 == 1 在 base64 里不可能合法，Qt 返回空；
//   · 含非字母表字符（$、空格等）时 Qt **静默丢字符**继续解 —— 最危险的一种，
//     会把一份坏订阅解成"看似成功"的垃圾，进而二次解码把节点解坏。
//   ⇒ 所以本模块必须自己做的三件事：字母表归一化、补 padding、**非法字符显式拒绝**。
//
// 订阅正文有两种形态都要过这里：
//   · 整份订阅是 base64（标准 / 无 padding / base64url 三种都要能解）；
//   · 单行里的 userinfo 是 base64（ss SIP002、vmess JSON）。
//

#include <QByteArray>
#include <QString>

namespace Base64 {

// 宽容解码（唯一入口）。
//   ① '-'→'+'、'_'→'/'（base64url → 标准字母表）
//   ② 去掉所有空白与换行（机场订阅常按 76 列折行）
//   ③ 去掉已有 '=' 后按 len%4 补 '='；len%4==1 → 直接判非法（不可能合法）
//   ④ 显式校验每个字符都在字母表内（Qt 会静默丢字符，不能指望它）
//   ⑤ QByteArray::fromBase64，解码失败返回 false
//   ⑥ 解出的字节必须能按 UTF-8 严格解码且不含 NUL，否则 false
// 返回 false 表示"不像 base64，或解出的不是人可读文本"。
// 注意：本函数**不做**二次解码；vmess 的兼容形态由 parse_vmess.cpp 自己控制深度。
bool decode(const QString &in, QByteArray *out);

// URL-safe 且无 padding 的编码（SIP002 与测试造数据用）。
QString encodeUrlSafe(const QByteArray &in);

// 是否"看起来是 base64"：字符集合法 + 解码成功 + 解出的内容是人可读文本。
// 判"整串是 base64 订阅"时，还应额外要求解出内容含 "://"（见 CONTRACT §4.3），
// 那一层判断由调用方做，本函数只回答"能不能解"。
bool looksLikeBase64(const QString &s);

} // namespace Base64
