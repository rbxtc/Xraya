#pragma once
//
// SingBoxSubset.h —— sing-box 配置 JSON 订阅正文 → Profile
//
// 与 ClashSubset.h 同一件事的第二个入口，只是正文形态是 JSON。
// 两者的**判据完全共用**（传输映射 mapTransport、指纹归一 normalizeFingerprint、
// UUID 校验 normalizeUuid、端口校验 parsePortText），所以两份实现里没有第二套映射表。
//
// sing-box 的 outbound 结构与 Xray 配置高度相似，差异集中在三处：
//   ① 传输挂在 `transport: {type: ws|grpc|http|httpupgrade, ...}`，不是 streamSettings；
//   ② TLS 挂在 `tls: {enabled, server_name, utls:{fingerprint}, reality:{...}}`；
//   ③ reality 的 serverName 在 `tls.reality.handshake.server` 里，
//      公钥在 `tls.reality.public_key`、短 id 在 `tls.reality.short_id`。
//
// 只认 `type` 为 vless / vmess / trojan / shadowsocks / hysteria2 的 outbound；
// selector / urltest / direct / block / dns 这些**不是节点**，必须跳过且不计入
// "跳过"（否则用户会看到"跳过 6 行"却不知道为什么）。
//

#include "Profile.h"
#include "UriParser.h"

#include <QString>
#include <QStringList>
#include <QVector>

namespace SingBoxSubset {

struct Result {
    bool ok = false;
    QString errorDetail;
    QVector<UriParser::LineResult> nodes;
    QVector<UriParser::LineResult> skipped;
    QString title;          // sing-box 里没有订阅标题字段，恒为空（留给调用方兜底）
    QStringList warnings;   // 整份级别的人话提示
    // 不是节点、但被识别出来的 outbound 数量（selector/urltest/direct/block/dns）。
    // 单独记：它们**不该**出现在"跳过 M 条"里，否则文案会误导用户以为节点丢了。
    int nonNodeOutbounds = 0;
};

Result parse(const QString &jsonText);

// 判断"这份正文像不像 sing-box 配置"（不做完整解析）。
// 判据：顶层 JSON 对象里同时有 `outbounds` 数组（且非空）与 `log`/`dns`/`inbounds`
// 三者之一 —— 只有 `outbounds` 时可能是巧合，加上任一骨架键才认。
bool looksLikeSingBox(const QString &text);

} // namespace SingBoxSubset
