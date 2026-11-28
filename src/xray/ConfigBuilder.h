#pragma once
//
// ConfigBuilder.h —— Profile → xray config.json（QJsonObject）的唯一生成点
// （T08；CONTRACT.md §5 全节，逐条对照实现）
//
// ============================================================================
// 这个类的存在意义
// ============================================================================
//   配置 JSON **只允许**在这里拼。UI / ConnectionController / 任何别的地方
//   一旦手写 outbounds，就会出现"同一个坑要修两遍"的局面。这里保持纯函数：
//   输入 Profile + 端口，输出 QJsonObject，**不写文件、不碰进程**（§5.8）。
//
// ============================================================================
// 实测得来的硬规则（全部有 qa 的 fixture / 退出码证据，别"顺手优化"）
// ============================================================================
//   ① network 只输出 tcp / ws / grpc / xhttp / httpupgrade / hysteria。
//      **绝不输出 raw / h2 / http / quic / splithttp**：
//        · raw 是 tcp 的别名，旧版内核不认（§5.4）；
//        · h2 / http / quic 已被 26.x 移除，写了直接 exit 23（§1.6）；
//        · splithttp 是 xhttp 的旧名，统一写 xhttp（§16-24）。
//   ② reality 的约束维度是**传输**不是协议（§7 新问题-1）：
//      无论 vmess/vless/trojan/shadowsocks，reality 只允许 tcp/grpc/xhttp；
//      配 ws / httpupgrade 会报 "REALITY only supports RAW, XHTTP and gRPC"。
//   ③ vless 的 users[].encryption **无条件写 "none"**（小写）：
//      缺了 / 写成 None / NONE → exit 23，**所有 vless 节点全废**（§2.8）。
//   ④ reality 的公钥字段名是 publicKey，不是 pbk / public_key（§2.3）。
//   ⑤ allowInsecure 系列字段**连 false 都不写**——整个键不出现（§4.5-D）。
//   ⑥ hysteria2 四处硬绑定：protocol:"hysteria" + settings.version:2 +
//      streamSettings.network:"hysteria" + hysteriaSettings.version:2（§1.4）。
//      它**不走** §5.4 的通用传输矩阵，写 tcp/ws 一律
//      "not hysteria transport"。
//   ⑦ 端口 1..65535 必须由**我们自己**拦（§5.2.1）：
//      入站越界时内核 `-test` 放行，真跑起来静默监听在 70000 mod 65536 = 4464。
//      三道断言：build() 入口、pickLocalPort() 出口、build() 返回值复核。
//   ⑧ vmess 的 alterId 恒 0（本项目自选约定，内核不校验，只能靠单测断言字面值）。
//   ⑨ vless 的 flow 原样透传（服务端开了 Vision 而客户端不写 = 直连不上，§13-D7）。
//   ⑩ inbound 只绑 127.0.0.1（绑 0.0.0.0 = 给整个局域网开代理）。
//
// ============================================================================
// ⚠️ `-test` 通过 ≠ 节点可用（§5.9，必须记住）
// ============================================================================
//   qa 实测以下"明显残缺"的配置**全部 exit 0**：
//     · `{}` / 根为 null / `{"outbounds":[]}`
//     · ws/grpc/httpupgrade/xhttp 的 path/host/serviceName 全缺
//     · reality 只有 publicKey（没 serverName/shortId/fingerprint）
//     · vmess security:"bogus"、alterId:-1
//     · **入站端口 70000**（真跑时静默监听 4464）
//   ⇒ 凡是 `-test` 拦不住的项，必须由**单测断言生成 JSON 的字面值**；
//     而"能不能真上网"只能靠真实握手（generate_204 期望 204），不归本类管。
//
// ============================================================================
// 接口说明（与 CONTRACT §5.1 一致；另有两处向后兼容的补充）
// ============================================================================
//   · BuildOptions / BuildResult 在**全局作用域**（不在 namespace 里）——
//     测试文件直接写 `BuildOptions opt;`，见 tests/unit/test_config_builder.cpp。
//   · BuildResult 的错误字段命名以测试为准：`errorCode` / `errorDetail`。
//     任务书里写的 `error` 在这里以**方法** `error()` 提供（转发 errorDetail），
//     避免同一条信息存两份真相。
//   · `warnings` 是"能生成但要告诉用户"的降级提示（如 alterId>0），
//     非空**不影响** ok==true。
//

#include "Profile.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <expected>
#include <utility>

// ============================================================================
// 生成选项
// ============================================================================
struct BuildOptions {
    int socksPort = 10808;   // inbound socks 端口（1..65535，越界拒绝生成）
    int httpPort = 10809;    // inbound http 端口（同上）
    int apiPort = 10085;     // stats API 端口（仅 statsEnabled 时使用）
    bool statsEnabled = false;  // 流量统计（P1，M1 默认关）
};

// ============================================================================
// 生成结果
// ============================================================================
struct BuildResult {
    bool ok = false;
    QJsonObject config;        // ok==true 时有效；失败时**必须为空**（不留半成品）
    QString errorCode;         // SPEC 词表里的码（XE-NODE-* / XE-CORE-*）
    QString errorDetail;       // 可读中文原因（含具体值，便于用户自查）
    QStringList warnings;      // 降级提示（不影响 ok）

    // 任务书里用的字段名 `error` —— 以方法形式转发，保证只有一份真相。
    QString error() const { return errorDetail; }
};

// ============================================================================
// 生成接口
// ============================================================================
namespace ConfigBuilder {

// 生成完整配置。失败时 config 为空，errorCode/errorDetail 填好。
//
// 可能的 errorCode：
//   XE-NODE-PROTO-010    内核不支持该协议（tuic/unsupported）
//   XE-NODE-FIELD-011    必填字段缺失（server / uuid / 密码 / method / reality 公钥）
//   XE-NODE-VALUE-012    字段取值非法（服务器端口越界 / reality × 非法传输 / flow 非法）
//   XE-CORE-PORT-024     本地 inbound 端口越界（三道断言之一）
BuildResult build(const Profile &p, const BuildOptions &opt);

// 端口探测：从 preferred 起逐个试绑 127.0.0.1，最多 maxTries 个。
// 成功返回该端口（试完即关闭 socket）；全部失败返回 -1。
// **出口断言**：preferred + i 一旦 > 65535 立即返回 -1（不回绕、不取模）。
int pickLocalPort(int preferred, int maxTries = 20);

// 端口对探测：socks 与 http 各挑一个可用且**互不相同**的端口。
// 这是 CONTRACT §5.1 的形态（bool + 出参 + errorCode），测试用的就是这个。
bool pickPortPair(int socksBase, int httpBase,
                  int *socksPort, int *httpPort, QString *errorCode);

// 同一件事的 std::expected 形态（任务书 §5.1 的写法，便于链式调用）。
// 失败时 error 是错误码（XE-CORE-PORT-024）。
std::expected<std::pair<int, int>, QString> pickPortPair(int socksBase, int httpBase);

// —— 单点常量（§5.4 要求集中定义，不许散落在各分支里）——
inline constexpr int kMaxLocalPort = 65535;
inline constexpr int kMaxPortTries = 20;
inline constexpr char kNetworkTcp[] = "tcp";     // 刻意固定为 tcp，不是 raw
inline constexpr char kRealityPubKeyField[] = "publicKey";  // 不是 pbk/public_key

} // namespace ConfigBuilder
