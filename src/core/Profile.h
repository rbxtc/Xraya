#pragma once
//
// Profile.h —— 节点数据模型（CONTRACT.md §3.1 逐字对齐）
//
// 【谁创建了这份文件】
//   T04（数据模型）原计划由 backend-base2 落盘，但本轮开始实现 T05/T06/T07 时
//   src/core/Profile.h **不存在**，为了让解析器（T05-T07）能编译，这里先落一份
//   字段齐全的版本。若 backend-base2 另有版本，以"字段更全者"为准合并：
//   合并要点写在本次交付的返回说明里。
//
// 【设计约束】
//   · C++ 成员名 = profiles.json 的 JSON 键名（见 CONTRACT §3.3），因此
//     credentialId / credentialPw / ssMethod / publicKey 这些名字看起来"绕"，
//     但**不能改**：落库、ConfigBuilder、单测都已按它们写好。
//   · 任务书里提到的旧名（uuid / password / method / tlsServerName /
//     realityPublicKey …）在文件末尾提供 inline 别名访问器，两种叫法都能用，
//     但**数据只存一份**（别名只是转发，不会产生两套真相）。
//   · `allowInsecure` 系列字段**故意不存在**（CONTRACT §4.5-D）：解析层识别后丢弃。
//
// 【零警告】isKernelSupported / protocolDisplayName 写成 inline，
//   这样任何 TU 单独编译都能拿到定义，不依赖某个 .cpp 是否被链接进来。
//   若后续 T04 要把它们移到 Profile.cpp，请把这里的 inline 实现删掉，不要留两份。
//

#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <expected>
#include <type_traits>

// ============================================================================
// 枚举（CONTRACT §3.1，取值顺序即"优先级"，不要随意调整）
// ============================================================================

// 协议层
enum class Protocol {
    Vmess,        // P0：内核支持 + 首版必做
    Vless,        // P0
    Trojan,       // P0
    Shadowsocks,  // P0
    Hysteria2,    // P1：内核支持（配置里的 protocol 名是 "hysteria" + version:2）
    Socks,        // P2：内核支持
    Http,         // P2：内核支持
    Tuic,         // ❌ 内核不支持：可入库、可显示、禁止连接
    Unsupported   // 其余（ssr / ssh / wireguard / 未知 scheme）：同上
};

// 传输层
enum class Transport {
    Tcp,          // 配置里的 network:"tcp"（raw 是它的别名）
    Ws,
    Grpc,
    Xhttp,        // 配置里的 network:"xhttp"（splithttp 是旧名）
    HttpUpgrade,
    Hysteria      // hysteria2 专用，**唯一例外**：不能套用通用传输组装
};

// 安全层
enum class Security { None, Tls, Reality };

// ============================================================================
// 内核支持矩阵在代码中的唯一投影
// ============================================================================

// UI 灰显 / ConnectionController 拒绝连接 / ProfileStore 落库反推，三者都只读这一处。
inline bool isKernelSupported(Protocol p)
{
    switch (p) {
    case Protocol::Vmess:
    case Protocol::Vless:
    case Protocol::Trojan:
    case Protocol::Shadowsocks:
    case Protocol::Hysteria2:
    case Protocol::Socks:
    case Protocol::Http:
        return true;
    case Protocol::Tuic:
    case Protocol::Unsupported:
        return false;
    }
    // 走到这里说明新增了枚举值却忘了补本函数 —— 保守返回 false（宁可不连，不可错连）
    return false;
}

inline QString protocolDisplayName(Protocol p)
{
    switch (p) {
    case Protocol::Vmess:        return QStringLiteral("VMess");
    case Protocol::Vless:        return QStringLiteral("VLESS");
    case Protocol::Trojan:       return QStringLiteral("Trojan");
    case Protocol::Shadowsocks:  return QStringLiteral("Shadowsocks");
    case Protocol::Hysteria2:    return QStringLiteral("Hysteria2");
    case Protocol::Socks:        return QStringLiteral("Socks");
    case Protocol::Http:         return QStringLiteral("HTTP");
    case Protocol::Tuic:         return QStringLiteral("TUIC");
    case Protocol::Unsupported:  return QStringLiteral("不支持");
    }
    return QStringLiteral("未知");
}

// 传输层的配置层名字（ConfigBuilder §5.4 直接用它，避免各处手写字符串）
// 注意：Hysteria 必须映射成 "hysteria"，写 tcp/ws 等任何一个都会让内核报
//       "not hysteria transport"（CONTRACT §4.7 四个坑之一）。
inline QString transportName(Transport t)
{
    switch (t) {
    case Transport::Tcp:         return QStringLiteral("tcp");
    case Transport::Ws:          return QStringLiteral("ws");
    case Transport::Grpc:        return QStringLiteral("grpc");
    case Transport::Xhttp:       return QStringLiteral("xhttp");
    case Transport::HttpUpgrade: return QStringLiteral("httpupgrade");
    case Transport::Hysteria:    return QStringLiteral("hysteria");
    }
    return QStringLiteral("tcp");
}

inline QString securityName(Security s)
{
    switch (s) {
    case Security::None:    return QStringLiteral("none");
    case Security::Tls:     return QStringLiteral("tls");
    case Security::Reality: return QStringLiteral("reality");
    }
    return QStringLiteral("none");
}

// ============================================================================
// Profile —— 单条节点
// ============================================================================
struct Profile {
    // —— 身份（解析器不填，由 ProfileStore 落库时赋值）——
    QString id;                // uuid v4，本地生成，永不复用
    QString subscriptionId;    // 所属订阅；手工节点 = "manual"

    // —— 显示 ——
    QString name;              // ≤64 chars；超长截断（截断不拒绝），订阅原名禁止改

    // —— 协议层 ——
    Protocol protocol = Protocol::Vmess;
    QString unsupportedScheme; // 仅 supported==false 时填：原文 scheme，如 "tuic" / "ssr"
    QString unsupportedReason; // 人话原因（UI tooltip 原样展示）
    QString server;            // 域名或 IP，原样保存（含 i18n 域名）
    int     port = 0;          // 1..65535
    QString credentialId;      // vmess/vless 的 uuid（规范 36 位小写）
    QString credentialPw;      // trojan / ss / hysteria2 的密码
    QString ssMethod;          // ss 加密方式（白名单见 CONTRACT §4.6）
    int     alterId = 0;       // 仅记录（vmess）；写 config 时恒 0，见 §5.3
    QString encryption;        // vmess 的 scy（auto/aes-128-gcm/…），config 用

    // —— 传输层 ——
    Transport transport = Transport::Tcp;
    Security  security  = Security::None;
    QString   sni;             // tls/reality 的 serverName；空则回落 host → server
    QStringList alpn;
    QString   fingerprint;     // chrome/firefox/safari/random
    QString   publicKey;       // reality pbk（URI 里的 pbk，**不是** public_key）
    QString   shortId;         // reality sid（必须是偶数长度十六进制）
    QString   spiderX;         // reality spx，缺省 "/"
    QString   wsPath;          // ws/xhttp/httpupgrade 共用路径，缺省 "/"
    QString   wsHost;          // 伪装 Host（多值取第一个）
    QString   grpcServiceName; // grpc serviceName
    bool      grpcMultiMode = false; // grpc multiMode（mode=multi）
    QString   xhttpMode;       // auto/packet-up/stream-up/stream-one，缺省 "auto"
    QString   xhttpPath;       // 任务书要求独立留存；与 wsPath 同值
    QString   xhttpHost;       // 同上，与 wsHost 同值
    QString   httpupgradePath; // 任务书要求独立留存；与 wsPath 同值
    QString   httpupgradeHost; // 同上，与 wsHost 同值
    QString   flow;            // vless flow（xtls-rprx-vision / …-udp443）

    // —— xhttp 高级参数（T11 新增；来自分享链接的 `extra=` / `ech=`）——
    //
    // `extra` 是 XHTTP 的混淆/复用配置（26.x 新增），订阅链接里的值是
    // percent-encoded 的 **JSON 对象**，原样落到 `xhttpSettings.extra`。
    //
    // 【实测 2026-11-28，这条字段是"能连上"的前提，不是装饰】
    //   取真实订阅首行（www.hkt.com:443 / xhttp stream-one / TLS+firefox）
    //   起本地 socks 出站，各跑 4 轮 https://www.cloudflare.com：
    //     · 不带 extra → 0/4 成功
    //     · 只带 extra → 4/4 成功
    //   ⇒ 缺了它，120 个节点会全部"导入成功但连不上"。
    //   另注：写成字符串内核直接拒绝（cannot unmarshal string into …SplitHTTPConfig），
    //   所以这里必须是 QJsonObject 而不是 QString。
    //
    // 为空表示"链接里没有 extra="，此时 ConfigBuilder **不写** extra 键
    // （既有节点行为一个字节都不变）。
    QJsonObject xhttpExtra;

    // `ech` → `tlsSettings.echConfigList`。
    //
    // 【实测】tlsSettings 里**没有** `ech` 键：写字符串/数字/对象都能过 -test
    //   ⇒ 它被当成未知键忽略了。真正的键是 echConfigList，且订阅里的
    //   "域名+DoH URL" 正是它支持的内联语法，运行期日志可见
    //   "Trying to query ECH config for domain: cloudflare-ech.com"。
    // 空表示不下发。
    QString   echConfigList;

    // —— 解析溯源 ——
    QString rawUri;            // 原始分享链接（**只用于本地排障，禁止进日志**）
    bool    supported = true;  // 派生自 isKernelSupported(protocol)，落库时反推
    bool    h2Migrated = false; // true = 原链接是 net=h2/http，已迁移到 XHTTP
    // 注意：**没有** allowInsecure 字段（§4.5-D）；解析层识别后直接丢弃。

    // —— 展示与统计（GeoLocator 填）——
    QString  region;           // 国家/城市显示名，空 → "未知"
    QVariant lat;              // 可为 null 的 double
    QVariant lon;              // 可为 null 的 double
    QVariant latencyMs;        // int 或 null
    QString  geoSource;        // "heuristic" | "ip-api" | "geoip" | ""

    // —— 时间（ProfileStore 填）——
    QDateTime createdAt;
    QDateTime updatedAt;

    // ------------------------------------------------------------------
    // 旧名别名（任务书 / 早期文档里用过这些名字；只做转发，不存第二份）
    // ------------------------------------------------------------------
    QString &uuid() { return credentialId; }
    const QString &uuid() const { return credentialId; }
    QString &password() { return credentialPw; }
    const QString &password() const { return credentialPw; }
    QString &method() { return ssMethod; }
    const QString &method() const { return ssMethod; }
    QString &tlsServerName() { return sni; }
    const QString &tlsServerName() const { return sni; }
    QString &realityPublicKey() { return publicKey; }
    const QString &realityPublicKey() const { return publicKey; }
    QString &realityShortId() { return shortId; }
    const QString &realityShortId() const { return shortId; }
    QString &realitySpiderX() { return spiderX; }
    const QString &realitySpiderX() const { return spiderX; }
    Transport &network() { return transport; }
    const Transport &network() const { return transport; }

    // ------------------------------------------------------------------
    // JSON 互转与自检（实现见 src/core/Profile.cpp，T04 数据模型）
    //
    // 只在这里补**声明**，不新增/改动任何字段：字段布局由本文件（权威版本）
    // 决定，跨成员修改字段会撞车。实现在 .cpp 里，理由见该文件头注释。
    // ------------------------------------------------------------------

    // 落库。键名 = C++ 成员名（CONTRACT §3.3）。
    // 注意：**不写 `supported`** —— 它是派生属性，由 protocol 反推。
    QJsonObject toJson() const;

    // 读库。缺字段用默认值，未知字段忽略；supported 由 protocol 反推。
    static Profile fromJson(const QJsonObject &object);

    // 自检：只校验结构性（缺必填 / 越界 / 非法组合），不查网络可达性。
    // ok 时返回空；失败返回一句中文原因（可直接进 warning / tooltip）。
    std::expected<void, QString> validate() const;

    // 各传输实际生效的 path / host。
    // xhttp 与 httpupgrade 有独立字段，为空时回落 wsPath / wsHost ——
    // 真实订阅里三种传输常共用同一个 path，ConfigBuilder 只该读这两个函数。
    QString effectivePath() const;
    QString effectiveHost() const;
};

// ProfileDraft 就是 Profile：约定 id/subscriptionId/createdAt/updatedAt 为空，
// 由 ProfileStore 落库时填。别名只是让契约里的措辞能在代码里直接写。
using ProfileDraft = Profile;
