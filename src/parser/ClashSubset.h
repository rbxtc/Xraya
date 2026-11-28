#pragma once
//
// ClashSubset.h —— Clash / Mihomo YAML 订阅正文 → Profile
//
// 【为什么需要它】
//   用户明确要求："加入 sin box clash 链接支持"。现实里机场给的订阅**未必**是
//   `xxx://` 分享链接列表，还有两种常见形态：
//     · Clash / Mihomo YAML：`proxies:` 下每个节点是一个映射（本文件）；
//     · sing-box JSON：`outbounds` 数组（见 SingBoxSubset.h）。
//   这两种正文用原来的 UriParser::parseLines 去读，结果是
//   "整份无法识别（XE-SUB-FMT-004）" —— 也就是用户眼里的"我的订阅导不进来"。
//
// 【职责边界】
//   · 只做格式转换：Clash 节点映射 → Profile。不联网、不落库、不碰 UI。
//   · **不新增错误码**：复用 SPEC 词表里的 XE-NODE-FIELD-011 / VALUE-012 / PROTO-010。
//   · 转换不了的节点**不静默丢弃**：与"tuic 可见地不支持"同一口径 ——
//     能填多少填多少，`supported=false` + 人话原因，让它出现在列表里可删除。
//   · 只支持下载下来的**静态** YAML。`proxy-providers` 需要再去拉一次，不在本轮
//     范围内（见到就记 warning，让用户知道少了什么，而不是悄悄少节点）。
//
// 【与分享链接路径共用同一套判据】
//   传输映射用 UriParser::detail::mapTransport、指纹归一用 normalizeFingerprint、
//   UUID 校验用 normalizeUuid、端口校验用 parsePortText —— 绝不在这里另写一份。
//   两份映射是"同一个字段在不同入口被解释成两个值"的根源，
//   最终表现为"订阅里有节点，就是连不上"。
//

#include "Profile.h"
#include "UriParser.h"
#include "YamlLite.h"

#include <QString>
#include <QVector>

namespace ClashSubset {

// 转换一份 Clash 配置正文。
//
// 返回结构与 UriParser::parseLines 对齐（nodes 含"识别但不支持"的条目，
// skipped 含结构性残缺的条目），这样 MainWindow 的两条导入路径可以共用同一段
// 汇总与落库逻辑，不必为 YAML 再写一遍"导入 N 条 / 跳过 M 条"。
struct Result {
    bool ok = false;                              // false = 整份不是可用的 Clash 配置
    QString errorDetail;                          // ok==false 时的人话原因（不含原文内容）
    int errorLine = 0;
    QVector<UriParser::LineResult> nodes;
    QVector<UriParser::LineResult> skipped;
    QString title;                                // Clash 里没有标准订阅标题，能取到才填
    QStringList warnings;                         // 整份级别的人话提示（如"含 proxy-providers"）
};

// 解析整份 YAML。**不抛异常**：所有失败都走 Result。
Result parse(const QString &yamlText);

// 单个 `proxies:` 条目 → Profile。供 parse() 与单测直接使用。
// `lineNo` 会写进 LineResult，让"第 N 个节点有问题"能指回原文顺序。
UriParser::LineResult convertOne(const YamlLite::Value &entry, int sequenceNo);

} // namespace ClashSubset
