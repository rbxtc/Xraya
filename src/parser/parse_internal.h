#pragma once
//
// parse_internal.h —— 解析器内部契约（CONTRACT.md §4.1.1，一次冻结）
//
// 为什么要有这一层：如果 UriParser.cpp 里用 switch-case 硬编码协议分支，
// 每加一个协议都要回来改同一个文件（返工主因）。改成静态注册表后：
//   · 一个 scheme 一个注册条目；新增协议只**新增**一个 .cpp；
//   · 缺某个 parse_xxx.cpp 时该 scheme 自然落到"未注册 → XE-NODE-PROTO-010"，
//     其它协议的测试仍然全绿。
//
// 规则（违反会被 review 打回）：
//   · parse_xxx.cpp **不得**互相 include，只能 include 本文件与 Base64.h；
//   · 本文件里的函数是"协议无关"的公共工具（切分 URI、查 query、传输映射、
//     组合校验），**不含任何具体协议的判定**。
//

#include "UriParser.h"

#include <QString>
#include <QStringList>

namespace UriParser::detail {

// ----------------------------------------------------------------------------
// 注册表
// ----------------------------------------------------------------------------

struct SchemeRegistrar {
    SchemeRegistrar(const char *scheme, ParseOutcome (*fn)(const QString &));
};

// 注册一个 scheme（由 SchemeRegistrar 与宏调用；scheme 会被小写化）
void registerScheme(const QString &scheme, ParseOutcome (*fn)(const QString &));

// 查表：未注册返回 nullptr（调用方据此返回 XE-NODE-PROTO-010，不崩溃、不抛异常）
ParseOutcome (*lookup(const QString &scheme))(const QString &);

} // namespace UriParser::detail

// 每个 parse_xxx.cpp 末尾用这个宏把实现挂进来（一行）。
// 同一实现可注册多次（hysteria2 + hy2 就是两条注册）。
//
// 为什么用 __LINE__ 而不是拼接 scheme 名：宏参数 scheme 是**字符串字面量**
// （"vmess"），token 拼接 `s_reg_##fn##_##scheme` 会把 string literal 拼进标识符，
// 直接编译错误。用 __LINE__ 保证同文件内唯一即可；跨文件靠 static 的内部链接
// 隔离，不会 ODR 冲突。[[maybe_unused]] 避免 -Wunused-variable。
//
// 为什么需要两级宏：`##` 会**阻止参数展开**，直接把 `__LINE__` 拼成标识符
// `s_reg_scheme___LINE__`，导致同一 TU 内多次注册时重定义（实测报错
// `redefinition of 's_reg_scheme___LINE__'`）。所以必须先用
// XRAYA_REGISTER_SCHEME 让 `__LINE__` 展开成数字，再由 _IMPL 拼接。
#define XRAYA_REGISTER_SCHEME_CAT_IMPL(scheme, fn, tag)                          \
    [[maybe_unused]] static const ::UriParser::detail::SchemeRegistrar          \
        s_reg_scheme_##tag((scheme), (fn))

#define XRAYA_REGISTER_SCHEME_CAT(scheme, fn, tag)                               \
    XRAYA_REGISTER_SCHEME_CAT_IMPL(scheme, fn, tag)

#define XRAYA_REGISTER_SCHEME(scheme, fn)                                        \
    XRAYA_REGISTER_SCHEME_CAT((scheme), (fn), __LINE__)

namespace UriParser::detail {

// ----------------------------------------------------------------------------
// 公共常量
// ----------------------------------------------------------------------------

// allowInsecure 系列参数被丢弃时追加的**逐字**中文（CONTRACT §4.5-D，UI 原样展示）
inline const QString kAllowInsecureWarning = QStringLiteral(
    "该节点使用了已移除的 allowInsecure 参数，已自动忽略"
    "（如需跳过证书校验请改用 pinnedPeerCertSha256）");

// 本机 inbound 端口（Settings 默认值，CONTRACT §9）：命中即判自环，防流量打回自己
inline constexpr int kDefaultSocksPort = 10808;
inline constexpr int kDefaultHttpPort = 10809;

// 节点名上限（SPEC §节点数据模型：超长截断，不拒绝）
inline constexpr int kMaxNameLength = 64;

// ----------------------------------------------------------------------------
// URI 切分（CONTRACT §4.2 的 1–4 步；**禁止**用 QUrl::fromUserInput 一把梭）
// ----------------------------------------------------------------------------

struct UriParts {
    QString scheme;                 // 小写
    QString fragmentRaw;            // '#' 之后的原文（未解码）
    QString queryRaw;               // '?' 之后的原文（未解码）
    QString authorityAndPath;       // 去掉 fragment/query 后的剩余
    QString pathRaw;                // authority 之后以 '/' 开头的部分（含 '/'）
    bool    hasFragment = false;
    bool    hasQuery = false;
};

// 切出 scheme / fragment / query / 剩余部分。失败时填 err 并返回 false。
// 只做"整串层面"的切分；authority（userinfo@host:port）的拆分由 splitHostPort 做。
bool splitUri(const QString &uri, UriParts *out, ParseError *err);

// 把 "userinfo@host:port" 或 "host:port" 拆开。
//   · hasUserInfo=true 时 userinfo 为 '@' **最后一个**之前的部分
//   · host 支持 [IPv6] 形态；端口文本为最后 ':' 之后的部分
//   · 不校验端口数值（交给 parsePortText）
bool splitHostPort(const QString &authority, QString *userinfo, bool *hasUserInfo,
                   QString *host, QString *portText);

// 取 host:port 段（含 '[' ']' 的 IPv6 原样保留，便于落库与展示）
QString stripBrackets(const QString &host);

// 端口校验：非 1..65535 → XE-NODE-VALUE-012(field="port")；空/非数字 → 同码
bool parsePortText(const QString &text, int *port, ParseError *err);

// 自环检测：server 指向本机且端口是本项目 inbound 端口（10808/10809）
bool isSelfLoop(const QString &host, int port);

// ----------------------------------------------------------------------------
// query 取值（同名键取**第一个**；值做一次 percent-decode；键名大小写不敏感）
// ----------------------------------------------------------------------------

QString queryValue(const QString &queryRaw, const QString &key);
bool    queryHas(const QString &queryRaw, const QString &key);

// allowInsecure 家族：allowInsecure / allowinsecure / allow_insecure / insecure /
// skip-cert-verify / verify_cert / skip_cert_verify（大小写不敏感）
bool isAllowInsecureKey(const QString &key);
bool hasAllowInsecureKey(const QString &queryRaw);

// 逗号串 → 去空列表（alpn 用）
QStringList splitCommaList(const QString &value);

// 多值取第一个（wsHost 里机场会写 "a.com,b.com"，其余进 warning）
QString firstOfCommaList(const QString &value, bool *hadExtra);

// ----------------------------------------------------------------------------
// 传输层映射（CONTRACT §4.5-B / §4.4；**全项目唯一映射点**）
// ----------------------------------------------------------------------------

// type/net → Transport。
//   · tcp/raw→Tcp、ws→Ws、grpc→Grpc、httpupgrade→HttpUpgrade、xhttp/splithttp→Xhttp
//   · h2/http → Xhttp 且 *h2Migrated=true（Xray 26.x 已移除这两种 network，
//     **绝不生成 "h2" / "http"**，见 SPEC B23）
//   · quic/kcp/gun/未知 → *unsupported=true（由调用方决定 supported=false 并给原因）
bool mapTransport(const QString &type, Transport *out, bool *h2Migrated, bool *unsupported,
                  QString *detail);

// 组合合法性（CONTRACT §4.5-C / §4.5-E）：约束维度是**传输**，不是协议。
// reality × {ws, httpupgrade} 非法；reality × {tcp, grpc, xhttp} 合法（四种协议一律如此）。
// 返回 true 表示组合合法；false 时 *reason 填入人话原因（"REALITY 不支持该传输方式"）。
bool validateCombination(Transport transport, Security security, QString *reason);

// 指纹白名单：chrome/firefox/safari/random 原样；ios/android/edge → chrome + warning；
// 其它 → chrome + warning。返回规范化后的值。
QString normalizeFingerprint(const QString &fp, QStringList *warnings);

// Shadowsocks 加密方式白名单（**全项目唯一一份**）。
//
// 为什么必须收敛到一处：分享链接（parse_ss.cpp）、Clash YAML（ClashSubset.cpp）、
// sing-box JSON（SingBoxSubset.cpp）三个入口都要判同一件事。三份白名单里
// 只要有一份多写/少写一个 method，症状就是"这条订阅的节点导进来了、就是连不上"，
// 而排查的人根本想不到是三个文件不一致。内核支持哪些 method 是**内核事实**，
// 不是各入口的偏好。
bool isSupportedSsMethod(const QString &method);


// UUID 规范化：大小写无关，输出小写 36 位（8-4-4-4-12 十六进制）。
// 非法（含缺省、长度不对、含非十六进制）→ false。
bool normalizeUuid(const QString &in, QString *out);

// ----------------------------------------------------------------------------
// 共享层：把 query 里的传输/安全参数一次性落到 Profile
// ----------------------------------------------------------------------------

// vless 与 trojan 的 query 键集合完全相同（CONTRACT §4.5），只有缺省值不同：
//   · security 缺省：trojan=Tls，vless=None
//   · trojan 显式 security=none → 强制补正为 Tls + "[修正]" warning
// 返回 false 表示该节点应被跳过（err 已填）；返回 true 时允许 supported=false
// （组合非法/传输不支持的情形，见 ParseOutcome 的注释）。
bool applyStreamQuery(const QString &queryRaw, Protocol protocol, Profile *profile,
                      QStringList *warnings, ParseError *err);

// ----------------------------------------------------------------------------
// 名称
// ----------------------------------------------------------------------------

// fragment（或 JSON 的 ps）→ 节点名：
//   · QUrl::fromPercentEncoding 一次（UTF-8，emoji/中文原样）
//   · trim；空 → fallback（形如 "vmess-host:port"）
//   · 超过 64 个 UTF-16 单元 → 截断（不拒绝），且不把代理对切成半个
QString finalizeName(const QString &rawName, const QString &fallback);

} // namespace UriParser::detail
