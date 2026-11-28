#pragma once
//
// SubscriptionDecoder.h —— 订阅正文解码（SPEC R3；订阅管道第一道闸门）
//
// 为什么需要这一层，而不是让调用方直接 QString::fromUtf8(body) 后 parseLines：
//
//   【真实事故，2026-11-28 复现】用户导入真实机场订阅
//   https://rbrx.dpdns.org/sub?token=… 时**一个节点都没有**。原因是该订阅正文
//   是**整份 base64**（114 KB，解出 120 行 vless://）。调用方把它当纯文本，
//   parseLines 看到的是一整行 11 万个 base64 字符，自然既不是 xxx:// 也解析不出
//   任何节点，于是"整份订阅 = 跳过 1 行"。用户看到的就是"导入失败"。
//
//   同一件事在代码里还留了一句**假注释**（"parseLines 内部已处理 base64"）。
//   本文件就是把那句话变成事实的地方。
//
// 分层说明（容易被 review 质疑，先写清）：
//   · 本文件放在 src/net/ 下，只是为了与 SubscriptionFetcher 同属"订阅管道"，
//     **它不含任何网络代码**，只依赖 QtCore（QByteArray / QString）；
//   · 因此 src/parser/UriParser.cpp 反向 include 它**不构成** parser → 网络 的
//     依赖倒挂：真正的依赖边是 parser → (纯函数) 解码器，无环。
//

#include <QByteArray>
#include <QString>

namespace SubscriptionDecoder {

// 解码结果。
//
// 为什么把 errorCode 也放进来（而不是只给一句 errorDetail）：
//   UI 与 ImportReport 都以 SPEC 的拒绝码为准（XE-SUB-FMT-004 / XE-SUB-EMPTY-005），
//   让调用方去"从中文文案反推错误码"是典型的错误设计。
struct Decoded {
    bool    ok = false;        // true 表示 text 可用（哪怕它是明文形态）
    QString text;              // 解码后的明文（多行分享链接，换行已归一化为 '\n'）
    bool    wasBase64 = false; // true = 本条确实做过一次 base64 解码
    QString errorCode;         // ok==false 时有效：XE-SUB-FMT-004 / XE-SUB-EMPTY-005
    QString errorDetail;       // ok==false 时有效：中文可读原因（不含原始内容）
};

// 智能解码：先判断"整串是不是 base64"，是就解，不是就原样返回。
//
// 判定顺序**逐字**照 SPEC R3（顺序本身就是契约，乱序会导致"明文被误当 base64"）：
//   ① trim 去首尾空白
//   ② 若"整串是合法 base64"（标准 / URL-safe / 无 padding 三种都试，允许内嵌换行）
//      **且**解码结果含 "://" → 用解码结果（wasBase64 = true）
//   ③ 否则若原文含 "://" → 用原文（wasBase64 = false）
//   ④ 否则 → XE-SUB-FMT-004
//
// 为什么②一定要附加"解码结果含 ://"这个条件：
//   有些订阅是**明文**，但字符集恰好也落在 base64 字母表里（不含 ':' '/' 之外的
//   符号时就会）。只看"能不能解"会把明文解成一堆二进制垃圾，然后误报 FMT-004 ——
//   这是把"能用的订阅"判死的经典写法。加上 "://" 这个语义锚点后，
//   "解出来不是分享链接"就退回明文路径，宁可视为明文也不误杀。
//
// **禁止二次解码**（SPEC R3 末句）：本函数最多解码一次，绝不循环。
//   二次解码会把已经解开的明文再"解"一遍，产出看似成功实则损坏的节点。
Decoded decode(const QByteArray &raw);

// 便捷重载：调用方手上已经有 QString（例如用户粘贴的文本）时用。
Decoded decode(const QString &raw);

} // namespace SubscriptionDecoder
