# Xraya 排障手册（docs/TROUBLESHOOTING.md）

> **怎么用这篇**：按"你看到的症状"跳过去，照检查命令的顺序一条条跑，哪条不对就停在那条对应的段落。
>
> 每条命令都是**可以直接复制到终端**的。`$` 开头的是普通用户，`#` 开头的是 root。
>
> 面向使用者的基本用法在 [README.md](../README.md)；模块与数据流在 [ARCHITECTURE.md](ARCHITECTURE.md)。

---

## 0. 三分钟通用排查流程

不管什么症状，先按这个顺序走一遍 —— 90% 的问题在这里就能定位。

```bash
# ① 内核对不对：在不在、是不是可执行、什么版本
ls -l /usr/bin/xray /usr/local/bin/xray 2>&1
/usr/bin/xray version 2>&1 | head -1

# ② Xraya 认为内核是哪个
jq -r '.corePath // "(未设置)"' ~/.config/Xraya/settings.json 2>&1

# ③ 有没有残留内核进程（有就该被自动化清理，见 §7.1）
ps -eo pid,etime,cmd | grep '[x]ray run'

# ④ 端口在不在听、被谁占着
ss -lntp 2>/dev/null | grep -E ':1080[89]|:10085'

# ⑤ 应用日志最后 30 行（含内核原文）
tail -30 ~/.local/share/Xraya/logs/app-$(date +%Y%m%d).log

# ⑥ 生成的配置长什么样
ls -l ~/.local/share/Xraya/config/ ~/.local/share/Xraya/runtime/
```

> **本篇命令用到的工具**：`bash` `curl` `jq` `grep` `sed` `tr` `gawk` `ss` `ps` `pkill` `pgrep` `ls` `df` `diff` `getent` `dmesg` `xray`。
> 这些在主流 Linux 发行版都自带（`jq` 需要额外装：`sudo apt install jq` / `sudo pacman -S jq`）。
> 解析 JSON 一律用 `jq` 而不是 `python3` —— 少一个依赖，而且 `jq` 本来就更适合这件事。

**日志页优先**：界面里侧栏第三个图标就是日志页，它显示的内容和上面的 `app-YYYYMMDD.log` 是同一批。日志里方括号的 `XE-...` 就是错误码，直接查 [§5 错误码全表](#5-错误码全表)。

**先分清三种失败**（后面每一节都会用到这个区分）：

| 阶段 | 判断依据 | 含义 |
|---|---|---|
| **导入失败** | 日志里有 `XE-SUB-*` | 网络/订阅内容的问题，还没到节点层面 |
| **连接失败** | 日志里有 `XE-CORE-*` / `XE-CONN-*` / `XE-NODE-*` | 内核或配置的问题 |
| **连上了但打不开网页** | 没有错误码，灯是绿的，但 `curl` 拿不到 204 | 节点/服务端/浏览器代理设置的问题，**不是 Xraya 的 bug** |

---

## 1. 症状：导入订阅后 **0 个节点**

这是历史上最严重的一类问题。症状是状态栏提示"已导入 0 个节点"或"跳过 N 行"，或者干脆什么都没发生。

### 1.1 先看日志里是哪一类

```bash
tail -40 ~/.local/share/Xraya/logs/app-$(date +%Y%m%d).log | grep -E '订阅|导入|XE-SUB'
```

日志文案与病因对照：

| 日志里出现 | 病因 | 跳到 |
|---|---|---|
| `订阅正文为 base64 形态，已解码（0 个节点）` | 解开了，但里面没有可用链接 | [§1.4](#14-解码成功但-0-个节点) |
| `订阅内容无法识别 [XE-SUB-FMT-004]` | 拿到的不是订阅（HTML 错误页 / 纯文本提示） | [§1.2](#12-xe-sub-fmt-004-拿到的是网页或错误文本) |
| `订阅内容为空（服务器返回 0 字节）` / `XE-SUB-EMPTY-005` | 服务器返回空 | [§1.5](#15-xe-sub-empty-005-订阅是空的) |
| `订阅拉取失败：...` / `XE-SUB-NET-002` | 网络层就没通 | [§1.6](#16-xe-sub-net-002-根本拉不下来) |
| `粘贴导入：0 个节点，跳过 N 行` | 分享链接正文本身有问题 | [§1.4](#14-解码成功但-0-个节点) |
| 完全没有"订阅"相关日志 | 请求根本没发出去，或 URL 被判为无效 | [§1.3](#13-xe-sub-url-001-链接被判定无效) |

### 1.2 `XE-SUB-FMT-004`：拿到的是网页或错误文本

**含义**：Xraya 拿到的内容"既不是合法 base64，也不含 `://`"，也不是纯注释正文。

**最常见的原因（按概率排序）**：

1. **机场欠费/到期** → 返回一个 HTML 页面说"套餐已过期"
2. **token 失效** → 返回一段纯文本或 JSON 错误对象
3. **链接被截断** → 复制时少了后半段
4. **粘错了链接** → 贴的是机场的官网地址，不是订阅地址

**怎么确认**：把订阅链接直接拉下来，看返回的到底是什么。

```bash
# 把 <你的订阅链接> 换成真实链接（必须加引号，链接里常有 & 号）
curl -sS -L '<你的订阅链接>' -o /tmp/sub.raw -w 'HTTP=%{http_code} SIZE=%{size_download}\n'
head -c 400 /tmp/sub.raw; echo
```

**结果判读**：

| 你看到 | 结论 |
|---|---|
| 一堆 `vmess://` `vless://` 明文 | 订阅正常，问题在别处 → §1.4 |
| 一长串大小写字母数字 + `/` `+` `=` | base64 订阅，正常 → §1.4 |
| `<!DOCTYPE html>` / `<html` | **就是网页**：机场欠费 / 需要登录 / 链接错了 |
| `{"error":"..."}` / `{"msg":"..."}` | 机场返回的 API 错误，按里面的话处理 |
| `HTTP=404` | 链接路径错了 |
| `HTTP=403` | token 过期或被封 |
| `SIZE=0` | 服务器返回空 → §1.5 |

**验证这份内容里到底有没有节点**：

```bash
# ① 数含 "://" 的行（引号把冒号和斜杠分开写，避免命令历史把斜杠当转义）
grep -c ':'"//" /tmp/sub.raw

# ② 各协议链接各有多少条
grep -oE '^(vmess|vless|trojan|ss|hysteria2|hy2)://' /tmp/sub.raw | sort | uniq -c
```

② 的输出形如（数字是条数）：

```
     38 ss://
     62 vmess://
     20 vless://
```

如果一条都没有，那这份内容确实不含**明文**节点 —— 它可能是 base64，继续往下看。

**base64 订阅手动解码验证**：

```bash
# 容忍缺 padding 与 URL-safe 字母表的 base64 解码。
# 中间那步用于按 len%4 补 '='；优先用 gawk，系统里没有 gawk 就用 awk。
tr -d '\r\n \t' < /tmp/sub.raw \
  | tr '_-' '/+' \
  | gawk '{n=length($0)%4; if(n==2) print $0"=="; else if(n==3) print $0"="; else print $0}' \
  | base64 -d 2>/dev/null | head -5
```

> 若报 `gawk: command not found`，把命令里的 `gawk` 换成 `awk`（多数发行版的 `awk` 就是 `gawk` 的软链）；
> 两者都没有时用 `busybox awk` 或直接跳过这一步，改用 §1.4 的单条链接验证。

能解出 `vmess://` 之类的行，说明这份订阅确实是 base64，问题在解析层 → §1.4。

> **技术背景**：Xraya 的解码器（`src/parser/Base64.h`）刻意不用 `QByteArray::fromBase64` 直接解。实测 Qt 6.12.1 在遇到**非法字符时会静默丢字符继续解** —— 那会把一份坏订阅解成"看似成功"的垃圾。所以 Xraya 自己做了字母表归一化、补 padding、**非法字符显式拒绝**。上面 `tr` + `gawk` 模拟的就是前两步。

### 1.3 `XE-SUB-URL-001`：链接被判定无效

**含义**：URL 不合法，或协议不是 `http` / `https`，或 host 为空。

```bash
# 检查是否有隐藏字符（从聊天软件复制的链接常带零宽空格/全角字符）
printf '%s' '<你的订阅链接>' | od -c | head -5
```

**检查项**：

- 是不是 `http://` 或 `https://` 开头？`ftp://`、`file://`、裸域名都会被拒
- 有没有前导/尾随空格？粘贴时容易被带上
- 有没有全角字符？（中文输入法下的 `：` `/`）
- 有没有被聊天软件"美化"成超链接、带上了 `<>` 或重复的 `https://`？

**正常链接长这样**：

```
https://sub.example.com/api/v1/client/subscribe?token=abc123def456
```

### 1.4 解码成功但 0 个节点

说明整份解码没问题，但**每一行都解析失败**。这时日志里应该有 `跳过 N 行`。

**先看行尾是不是有怪字符**：

```bash
head -5 /tmp/sub.raw | cat -A
```

`cat -A` 把行尾显示成 `$`、Tab 显示成 `^I`。行尾是 `^M$`（Windows 换行）是**正常**的，Xraya 会把 `\r\n` 与单独的 `\r` 都归一化成 `\n`。

**单独验证某一条链接**：

```bash
# 取第一条分享链接
grep -oE '^(vmess|vless|trojan|ss|hysteria2|hy2)://[^[:space:]]+' /tmp/sub.raw | head -1 > /tmp/one.txt
wc -c /tmp/one.txt
sed 's|://[^@]*@|://***@|' /tmp/one.txt        # 脱敏后看结构
```

然后在界面里用「节点」页 →「新增」按钮粘贴这一条，看提示。

**常见原因**：

| 现象 | 原因 | 处置 |
|---|---|---|
| 全是 `tuic://` `ssr://` `ssh://` | 机场只给了 Xray 不支持的协议 | 正常现象：节点会**入库并显示但置灰**，不能连（这是设计，不是 bug） |
| `ss://` 带 `plugin=` | Xray 不支持 ss 的插件模式 | 该节点标注为不支持，只能看见 |
| 链接里有 IPv6 方括号 `[::1]` | 解析器支持，但 `::1:443` 这种写法有歧义 | 找机场要标准格式 |
| 日志里是 `XE-NODE-FIELD-011` | 缺 uuid / 密码 / reality 公钥 | 找机场要完整链接 |
| 日志里是 `XE-NODE-VALUE-012` | 端口越界、reality 配了 ws、flow 不认识 | 找机场要正确链接 |
| 日志里是 `XE-NODE-PROTO-010` | 协议/传输内核不支持 | 该节点会入库但置灰 |

**关于行号**：日志里"跳过第 N 行"的 N 指的是**解码之后**文本里的行号，不是原始 base64 的行号（原始 base64 通常只有 1 行长）。这一点写在 `src/parser/UriParser.h` 的 `decodedFromBase64` 字段注释里。

### 1.5 `XE-SUB-EMPTY-005`：订阅是空的

**三种情况**：

1. **服务器返回 0 字节** → 机场侧问题，或链接需要特定 UA
2. **只有注释行**（`#` 或 `//` 开头）→ 机场清空了订阅
3. **正文是纯空白** → 同上

```bash
# 确认返回体大小
curl -sS -L '<你的订阅链接>' -o /tmp/sub.raw -w 'SIZE=%{size_download}\n'

# 看前 10 行是什么
head -10 /tmp/sub.raw
```

如果只有 `#profile-title:` / `#subscription-userinfo:` 这类元信息行，说明**订阅存在但没有节点** —— 找机场。

### 1.6 `XE-SUB-NET-002`：根本拉不下来

**含义**：网络错误（超时 / DNS / 取消）、非 2xx 状态码、重定向超过 5 跳。

```bash
# ① 先确认能访问那个域名
curl -sS -I '<你的订阅链接>' 2>&1 | head -20

# ② 只看最终地址 + 状态码 + 跳了几次
curl -sS -L -o /dev/null \
     -w 'final=%{url_effective} code=%{http_code} redirects=%{num_redirects}\n' \
     '<你的订阅链接>'

# ③ DNS 解析正常吗（把域名换成你链接里的）
getent hosts sub.example.com

# ④ 是不是要代理才能访问（机场订阅域名在国内常常直连不了）
curl -sS -x socks5h://127.0.0.1:10808 -I '<你的订阅链接>' 2>&1 | head -5
```

**对照表**：

| 现象 | 原因 | 处置 |
|---|---|---|
| `Could not resolve host` | DNS 问题，或域名打错 | 检查链接、换 DNS |
| `Connection timed out` | 域名被墙 / 机场挂了 | 挂个代理再试（第 ④ 条） |
| `code=403` | token 过期或被封 | 去机场面板重新复制订阅链接 |
| `code=404` | 路径错 | 同上 |
| `redirects=5` 以上 | 重定向环（Xraya 最多跟 5 跳） | 用 `curl -L` 拿到 `final=` 那行里的真实地址，直接用它 |
| `HTTP=200` 但 Xraya 说拉取失败 | 极少数：chunked 传输中途断流 | 换个网络再试 |

### 1.7 `XE-SUB-SIZE-003`：订阅超过 2 MiB

Xraya 在下载**过程中**就检查体积上限（不是等下载完才看），超过 2 MiB 立刻中止并关连接。

```bash
curl -sS -L '<你的订阅链接>' -o /tmp/sub.raw -w 'SIZE=%{size_download}\n'
```

如果确实很大：找机场要"精简订阅"（很多机场提供 `?flag=clash` 之类的参数过滤节点），或者只订阅你需要的分组。

### 1.8 「订阅数已达上限 50」

上限是 **50 个订阅**（`ProfileStore::kMaxSubscriptions`），节点上限 **2000**（`kMaxProfiles`）。

```bash
# 数一下现在有几个订阅、几个节点
jq '{订阅数: (.subscriptions | length), 节点数: (.profiles | length)}' \
   ~/.local/share/Xraya/profiles.json

# 列出每个订阅的名字与 id
jq -r '.subscriptions[] | "\(.name)\t\(.id)"' ~/.local/share/Xraya/profiles.json
```

删掉不用的订阅（节点页右键订阅组 →「删除这个订阅…」）。

---

## 2. 症状：节点显示出来了，但**连不上**

### 2.1 先按错误码分流

```bash
tail -50 ~/.local/share/Xraya/logs/app-$(date +%Y%m%d).log | grep -E 'XE-|连接|校验'
```

| 错误码 | 跳到 |
|---|---|
| `XE-CORE-NOPATH-020` / `XE-CORE-MISSING-021` | [§2.2](#22-内核路径问题) |
| `XE-CONN-NODE-DISABLED-033` | [§2.3](#23-这个协议内核不支持) |
| `XE-NODE-*` | [§2.4](#24-xe-node--配置生成被拒) |
| `XE-CORE-PORT-024` | [§2.5](#25-xe-core-port-024-本地端口全被占) |
| `XE-CORE-START-023` | [§2.6](#26-xe-core-start-023-内核拒绝启动) |
| `XE-CONN-BUSY-031` | 不是错误，等它连完（见 §5.6） |
| `XE-CONN-NODE-GONE-032` | 节点被删了，重选一个 |

### 2.2 内核路径问题

```bash
# ① 文件在不在、有没有执行权限
ls -l /usr/bin/xray /usr/local/bin/xray 2>&1

# ② 能不能跑
/usr/bin/xray version 2>&1 | head -1

# ③ Xraya 存的是哪个路径
jq -r '.corePath // "(未设置)"' ~/.config/Xraya/settings.json 2>&1
```

**常见问题**：

| 现象 | 原因 | 处置 |
|---|---|---|
| `No such file or directory` | 没装，或装在别处 | 见 README「第一步：准备内核」 |
| `Permission denied` | 没有执行权限 | `chmod +x <路径>` |
| `cannot execute binary file: Exec format error` | 架构不对（下了 arm64 的包在 x86 上跑） | `uname -m` 看架构，换对应包 |
| `error while loading shared libraries` | 缺运行库 | 装对应 glibc，或换静态版 xray |
| `(未设置)` | 从没在设置里指过 | 设置 → 连接 → 内核 → 浏览… |

> **注意**：Xraya 启动时只自动探测 `/usr/bin/xray` 这**一个固定路径**（不是扫 `PATH`）。
> 官方安装脚本装到 `/usr/local/bin/xray`，所以**大概率需要你手动指一次**。

### 2.3 这个协议内核不支持

错误码 `XE-CONN-NODE-DISABLED-033`。节点列表里该行会置灰，tooltip 会写原因。

**Xray 内核不支持的协议**：`tuic`、`ssr`、`ssh`、`wireguard`，以及带 `plugin=` 的 ss。

这不是 Xraya 能修的 —— 它取决于 `xray` 内核本身：

```bash
# 确认你的内核到底认识哪些协议
/usr/bin/xray help 2>&1 | head -20
```

**处置**：换节点。如果订阅里**全是**这类节点，说明该机场的协议组合不适合 Xray 内核（得用 sing-box 内核的客户端）。

### 2.4 `XE-NODE-*` — 配置生成被拒

这三个码来自 `ConfigBuilder`，含义是"在起进程之前就发现这个节点生成不出合法配置"。

| 码 | 具体含义（源码里的判定点） |
|---|---|
| `XE-NODE-PROTO-010` | `isKernelSupported(protocol) == false` |
| `XE-NODE-FIELD-011` | 必填字段缺失：`server` 空、`port` 为 0、vmess/vless 缺 uuid、trojan/ss/hysteria2 缺密码、ss 缺 method、reality 缺 publicKey |
| `XE-NODE-VALUE-012` | 取值非法：服务器端口不在 1..65535、reality 配了 ws/httpupgrade、vless flow 不是 `xtls-rprx-vision` / `xtls-rprx-vision-udp443`、ss method 不在白名单 |

**手工验证某个节点的原始链接**：在节点页右键该节点 →「复制分享链接」，然后：

```bash
# 用单引号包住，避免 ! $ 等被 shell 解释
echo '<粘进来的链接>' | sed 's|://[^@]*@|://***@|'
```

先看脱敏后的结构：`scheme://***@host:port?参数#名称`。检查：

- `host` 和 `port` 在不在、port 是不是 `1..65535`
- vless/vmess 的 `@` 前面有没有东西（uuid）
- reality 节点是不是 `security=reality&pbk=...&sid=...`，而且 `type` 是 `tcp`/`grpc`/`xhttp`（**不能是 ws / httpupgrade**）

**常见根因**：

| 根因 | 说明 | 依据 |
|---|---|---|
| REALITY × WebSocket / httpupgrade | 内核明确拒绝：`REALITY only supports RAW, XHTTP and gRPC for now` | 实测，`tests/fixtures/invalid-reality-ws.json` |
| vless 缺 `encryption=none` | 内核对 vless 是**必填**，缺了 exit 23 | 实测，`invalid-vless-no-encryption.json` |
| vless flow 用了旧值 | `xtls-rprx-direct` / `-origin` / `-splice` 全部报错 | 实测，`invalid-vless-flow-legacy.json` |
| ss method 不在白名单 | 比如 `none` / 拼错 | 解析期就判定 |

### 2.5 `XE-CORE-PORT-024`：本地端口全被占

Xraya 从设置值开始，**连续试 20 个**端口（默认起点 10808 与 10809，即 10808–10827 / 10809–10828），每个都要能 `bind("127.0.0.1", port)` 成功。

```bash
# 看默认区间里谁在占着
ss -lntp 2>/dev/null | grep -E ':108[0-2][0-9]'

# 单独确认某个端口是否空闲（有输出=被占，无输出=空闲）
ss -lnt | grep ':10808' || echo "10808 空闲"
```

**常见占用者**：上一个没退干净的 xray、另一个代理客户端（Clash / v2rayN）、开发用的本地服务。

```bash
# 干掉残留的 xray（先确认是残留再杀）
ps -eo pid,etime,cmd | grep '[x]ray run'
pkill -f 'xray run'

# 或者换个端口：设置 → 连接 → 本地端口
```

> 端口改动**下次连接才生效** —— 端口是写进内核配置文件的，已连接的进程不会热改。

### 2.6 `XE-CORE-START-023`：内核拒绝启动

这是**最需要看原文**的一类。Xraya 会把内核输出的前两行（脱敏后）附在同一条日志里，前缀 `[校验] `。

```bash
# 找最近几条 START-023
grep -n 'XE-CORE-START-023' ~/.local/share/Xraya/logs/app-$(date +%Y%m%d).log | tail -3
```

然后手工跑一遍校验 —— **这一步最有用**：

```bash
# 先确认哪份配置是最新的（Xraya 会写两份，见 §6.1）
ls -lt ~/.local/share/Xraya/config/config.json ~/.local/share/Xraya/runtime/config.json 2>&1

# 用内核校验它（注意：xray 全部输出走 stdout，所以 2>&1 也要加）
/usr/bin/xray run -c ~/.local/share/Xraya/config/config.json -test 2>&1; echo "exit=$?"
```

**退出码含义**（实测全集）：

| exit | 含义 | 处置 |
|---|---|---|
| `0` | 配置合法（**但不代表能上网**，见 §3） | 问题在别处 |
| `23` | 配置错误 | 看输出里的 `Failed to start: ...` 具体原因 |
| `255` | 真启动时端口被**非 xray** 进程占用 | §2.5 |
| `1` | api statsquery 连不上 | 与连接无关 |
| `137` | 被 SIGKILL | 你自己杀的 |

**`-test` 输出里的关键词 → 病因**（Xraya 已把这些翻译成中文，这里是原文对照）：

| 内核原文关键词 | 真正原因 | Xraya 的中文提示 |
|---|---|---|
| `invalid "password"` / `empty "password"` | **reality 语境下指公钥不对**，不是密码 | `REALITY 公钥格式不正确（publicKey 无效），请重新导入该节点` |
| `failed to build REALITY config` | reality 字段不完整 | `REALITY 配置无法构建：请检查 publicKey / shortId / serverName` |
| `allowInsecure ... has been removed` | 配置里混进了已被移除的参数 | `配置里出现了已移除的参数（allowInsecure），请重新导入该订阅` |
| `REALITY only supports` | reality 配了 ws / httpupgrade | `REALITY 仅支持 tcp/grpc/xhttp 传输` |
| `unknown config id` / `unknown transport protocol` | tuic / h2 / quic 之类 | `内核不认识该配置项` |
| `not hysteria transport` | hysteria2 的 network 不是 `hysteria` | `hysteria2 的传输方式必须是 hysteria` |
| `address already in use` / `bind:` | 端口冲突 | `本地端口被占用，请在设置里更换端口` |
| `please add/set "encryption"` | vless 缺 `encryption:"none"` | `vless 用户缺少 encryption:"none"` |
| `without tls ... prohibited` | 无 TLS 却连公网地址 | `该节点在无 TLS 时不允许连接公网地址` |

> ⚠️ **不要用 `grep "Configuration OK"` 判断成功**。locale 和文案都会变，只有退出码是稳定契约。
> Xraya 自己也只认 `exitCode() == 0`，并且**不枚举**具体失败码（未来版本可能新增码）。

**`-test` 通过了却还是起不来？** 可能是：

- 端口真启动时才绑（`-test` 不绑端口）
- 配置里带了 `api` 段但 `apiPort` 被占
- 10 秒内没就绪（超时 → 同一个 `XE-CORE-START-023`）

### 2.7 症状：连上了，但过一会儿自己断了

```bash
# 看是不是内核自己退出的
grep -E '内核意外退出|退出码|stopped' ~/.local/share/Xraya/logs/app-$(date +%Y%m%d).log | tail -10

# 看内核有没有被 OOM 杀掉
dmesg 2>/dev/null | tail -30 | grep -iE 'oom|killed process'
```

**被 OOM 杀了**：机器内存不够，关掉别的程序或加内存。

**如果是"有时能上网有时不能"** —— 这是 SO_REUSEPORT 双进程症状，见 §7.1。

### 2.8 症状：连上了但**地图上没有标记**

**这是设计，不是 bug**。地图定位靠"从节点名里认地名"，认不出就不标（宁可不标，也不乱标）。

```bash
# 看前 20 个节点名里有多少能匹配到内置城市表
jq -r '.profiles[0:20][].name' ~/.local/share/Xraya/profiles.json > /tmp/names.txt
wc -l < /tmp/names.txt

# 数命中数（关键词与 MainWindow::guessLocation 的 kTable 同源）
grep -icE '东京|tokyo|日本|japan|大阪|osaka|香港|hong|台湾|taiwan|台北|taipei|新加坡|singapore|韩国|korea|首尔|seoul|美国|洛杉矶|los angeles|纽约|new york|西雅图|seattle|硅谷|san jose|英国|london|伦敦|德国|frankfurt|法兰克福|荷兰|amsterdam|阿姆斯特丹|俄罗斯|moscow|莫斯科|澳大利亚|sydney|悉尼|法国|paris|巴黎|土耳其|istanbul|伊斯坦布尔|印度|mumbai|孟买' /tmp/names.txt

# 具体看每条有没有命中
grep -inE '东京|tokyo|香港|hong|新加坡|singapore|美国|los angeles|伦敦|london' /tmp/names.txt || echo "前 20 个节点名里一个地名都没有 → 地图不会标点"
```

**处置**：设置里的「离线 GeoIP 库」和「在线 API」两档**当前没有实现**，选哪个实际都走名称匹配。想扩大城市覆盖只能改代码（`MainWindow::guessLocation` 的 `kTable`，当前约 20 个城市）。

---

## 3. 症状：连上了，灯是绿的，但**打不开网页**

这一类**没有任何 `XE-` 错误码** —— 因为它不归 Xraya 管。按下面顺序排查。

### 3.1 第一步：确认本地代理端口真的通

```bash
# ① 端口在监听吗
ss -lnt | grep -E ':1080[89]'

# ② SOCKS5 代理能不能拿到 204（这是最关键的一条）
curl -x socks5h://127.0.0.1:10808 -s -o /dev/null \
     -w 'code=%{http_code} time=%{time_total}s\n' \
     --max-time 15 https://www.gstatic.com/generate_204

# ③ HTTP 代理端口
curl -x http://127.0.0.1:10809 -s -o /dev/null \
     -w 'code=%{http_code}\n' --max-time 15 https://www.gstatic.com/generate_204

# ④ 出口 IP 变成节点 IP 了吗
curl -x socks5h://127.0.0.1:10808 -s --max-time 15 https://api.ipify.org; echo
```

**判读**：

| 结果 | 结论 | 跳到 |
|---|---|---|
| `code=204` | **代理链路完全正常** —— 问题在浏览器/系统代理设置 | [§3.2](#32-第二步确认浏览器真的走了代理) |
| `code=000` + `Connection refused` | 端口没在听 → 其实没连上 | §2.6 |
| `code=000` + 超时 | 端口在听但节点不通（服务端挂了/被墙/机场限速） | [§3.3](#33-第三步代理通了但目标站点打不开) |
| 返回其它码 | 代理通，但目标站点行为异常 | §3.3 |
| `curl: (97) Can't complete SOCKS5 connection` | SOCKS 握手失败，通常内核没就绪或配置错 | §2.6 |

> **注意 `socks5h` 里的 `h`**：域名交给代理解析。写成 `socks5://` 是**本地**解析 —— 被墙的域名会在这里就解析失败，看起来像"代理不通"，其实是 DNS 污染。这个差别坑过很多人。

### 3.2 第二步：确认浏览器真的走了代理

**最常见的错误**：Xraya 连上了，但浏览器还直连。

| 平台/浏览器 | 怎么查 |
|---|---|
| **Firefox** | 设置 → 网络设置：必须是「手动配置代理」+ SOCKS v5 `127.0.0.1:10808`，并勾「使用 SOCKS v5 时代理 DNS」。Firefox 默认**不读**系统代理 |
| **GNOME / Ubuntu** | `gsettings get org.gnome.system.proxy mode` → 必须是 `'manual'` |
| **KDE** | 系统设置 → 网络 → 代理 → 手动 |
| **Chrome** | 跟随系统代理（GNOME 设置生效）。想独立设置用 `--proxy-server="socks5://127.0.0.1:10808"` |
| **命令行程序** | `echo $ALL_PROXY $HTTPS_PROXY`，没设就 `export ALL_PROXY=socks5h://127.0.0.1:10808` |

**验证浏览器到底有没有走代理**：浏览器里打开 <https://api.ipify.org>，看返回的 IP 是不是节点的 IP。如果还是你家宽带的 IP → 代理没生效。

**GNOME 一键设置/恢复**：

```bash
# 开启
gsettings set org.gnome.system.proxy mode 'manual'
gsettings set org.gnome.system.proxy.socks host '127.0.0.1'
gsettings set org.gnome.system.proxy.socks port 10808

# 确认
gsettings get org.gnome.system.proxy mode

# 关闭
gsettings set org.gnome.system.proxy mode 'none'
```

### 3.3 第三步：代理通了，但目标站点打不开

`curl -x socks5h://...` 拿不到 204，说明**节点本身**有问题。逐层隔离：

```bash
# ① 直连目标（不走代理）—— 判断是"墙"还是"节点坏了"
curl -s -o /dev/null -w 'direct code=%{http_code}\n' --max-time 8 https://www.gstatic.com/generate_204

# ② 走代理连"一定能通"的站点
curl -x socks5h://127.0.0.1:10808 -s -o /dev/null -w 'proxy code=%{http_code}\n' \
     --max-time 15 http://cp.cloudflare.com/generate_204

# ③ 走代理连一个纯 IP（跳过 DNS）
curl -x socks5h://127.0.0.1:10808 -s -o /dev/null -w 'ip code=%{http_code}\n' \
     --max-time 15 http://1.1.1.1

# ④ 看内核日志里有没有连接失败
tail -50 ~/.local/share/Xraya/logs/app-$(date +%Y%m%d).log | grep -iE 'failed|refused|timeout|rejected'
```

| 结果组合 | 结论 |
|---|---|
| ①通 ②通 | 目标站点自己挂了，或需要特定地区节点 |
| ①不通 ②通 | 节点在工作，但目标站点连不上 → 换节点/换地区 |
| ①不通 ②不通 ③通 | DNS 问题：节点侧 DNS 解析失败 → 换节点 |
| ①②③全不通 | **节点废了**：服务端挂了 / 机场限速 / 节点到期 / 被墙 |

**换节点验证**：在节点页换另一个地区的节点，重复上面的 ② 命令。换节点就通，说明是那个节点的问题，不是软件的问题。

### 3.4 DNS 相关

```bash
# 看系统 DNS
resolvectl status 2>/dev/null | head -20 || cat /etc/resolv.conf

# 对比：直连解析 vs 通过代理访问
getent hosts www.google.com
curl -x socks5h://127.0.0.1:10808 -s -o /dev/null -w '%{http_code}\n' --max-time 15 https://www.google.com

# 对比 socks5（本地解析）与 socks5h（代理侧解析）
curl -x socks5://127.0.0.1:10808  -s -o /dev/null -w 'socks5  code=%{http_code}\n' --max-time 15 https://www.google.com
curl -x socks5h://127.0.0.1:10808 -s -o /dev/null -w 'socks5h code=%{http_code}\n' --max-time 15 https://www.google.com
```

**判据**：`socks5` 失败而 `socks5h` 成功 → 就是 DNS 污染。**请始终用 `socks5h`**。

### 3.5 节点连通但速度极慢

```bash
# 测三次，看时间分解
for i in 1 2 3; do
  curl -x socks5h://127.0.0.1:10808 -s -o /dev/null \
       -w "第${i}次 code=%{http_code} dns=%{time_namelookup}s conn=%{time_connect}s total=%{time_total}s\n" \
       --max-time 20 https://www.gstatic.com/generate_204
done
```

- `time_namelookup` 大 → 节点侧 DNS 慢
- `time_connect` 大 → 到节点的链路慢（距离/线路差）
- `time_total` 大但前两个小 → 节点带宽被限或多人共享

**Xraya 不提供测速功能**（见 README「已知限制」），只能用上面的命令手工测。

---

## 4. 症状：日志页是**空白**的

### 4.1 先分清"哪种空白"

| 现象 | 病因 |
|---|---|
| 从头到尾一行都没有 | 过滤串把所有行都过滤掉了 → §4.2 |
| 只有应用日志，没有内核日志 | 内核没起来，或内核日志没被读到 → §4.3 |
| 日志有内容但看不到内核报错 | 内核报错走 stdout，去日志文件里搜 → §4.3 |
| 有内容但只剩最近几千行 | 上限 5000 行，旧行被丢弃 → §4.4 |

### 4.2 过滤串把内容藏了

日志页右上角的搜索框支持多关键字（空格分隔 = **全部命中才显示**）。右侧的 `3/120` 表示"显示 3 行 / 总共 120 行"。

**清空搜索框**即可恢复全部。另外注意：**「清空」按钮只清屏幕上的行**，不影响磁盘上的日志文件。

### 4.3 内核日志为什么可能看不到（重要）

**这是一个已知的、容易把人带偏的坑**：

> **`xray` 的全部输出走 stdout，stderr 恒空。**

实测依据：81 条配置矩阵 + 62 条字段反证里，`stderr` 全是空字符串；`xray run -c cfg.json >out.log 2>err.log` 的结果是 `out.log` 有全部日志（含错误），`err.log` 空。

**所以**：任何"只连 stderr"的实现都会得到一个**永远空白的日志页**，但进程、端口、连接全都"正常" —— 排查方向会被彻底带偏。

Xraya 的正确做法（`src/xray/XrayProcess.cpp`）：

```cpp
m_proc->setProcessChannelMode(QProcess::MergedChannels);  // stderr 汇进 stdout 通道
// 只连 readyReadStandardOutput
```

**你自己验证这一点**：

```bash
/usr/bin/xray run -c ~/.local/share/Xraya/config/config.json -test \
    >/tmp/out.log 2>/tmp/err.log
echo "exit=$?"
echo "--- stdout: $(wc -c </tmp/out.log) 字节 ---"; head -5 /tmp/out.log
echo "--- stderr: $(wc -c </tmp/err.log) 字节 ---"; head -5 /tmp/err.log
```

你会看到 stderr 是 `0 字节`。

**内核日志在磁盘上还有一份吗？** 有。Xraya 的 `AppLog` 会把转发的内核行写进 `~/.local/share/Xraya/logs/app-YYYYMMDD.log`，行格式 `[HH:mm:ss] LEVEL 消息`。所以即使界面日志页被清空了，文件里还在：

```bash
grep -E '校验|内核|xray' ~/.local/share/Xraya/logs/app-$(date +%Y%m%d).log | tail -40
ls -lh ~/.local/share/Xraya/logs/
```

**日志文件轮转规则**：单文件 5 MiB（`AppLog::kMaxFileBytes`），最多保留 3 份（`kMaxFiles`），超出删最老的。

### 4.4 日志上限

内存日志最多 **5000 行**（`MainWindow::kMaxLogLines`），`QPlainTextEdit` 也设了 `setMaximumBlockCount(5000)`。超出丢最旧的 —— 长时间挂着跑，早期日志会从界面消失。**磁盘文件里有全量**（受 5 MiB × 3 限制）。

### 4.5 界面完全没反应

```bash
# 看进程还在不在
pgrep -af xraya

# 从终端启动，直接看 stderr
cd /path/to/Xraya && ./build/xraya 2>&1 | head -40
```

如果启动就崩，多半是 Qt 平台插件问题：

```bash
# 无显示器环境（SSH）下启动 GUI 会 abort
echo "DISPLAY=$DISPLAY WAYLAND_DISPLAY=$WAYLAND_DISPLAY"

# 用 offscreen 验证程序本身能跑（看不到界面，但能确认不是程序坏了）
QT_QPA_PLATFORM=offscreen timeout 3 ./build/xraya; echo "exit=$?"
```

退出码 `134`（`Aborted`）= 没有可用的显示服务。

---

## 5. 错误码全表

> 来源：`src/net/SubscriptionFetcher.cpp`、`src/net/SubscriptionDecoder.cpp`、`src/parser/UriParser.h`、`src/xray/ConfigBuilder.h`、`src/xray/XrayProcess.cpp`、`src/core/ConnectionController.cpp`。
> 这些是**代码里真实存在的字符串常量**，不是文档编的。

### 5.1 订阅层（`XE-SUB-*`）

| 码 | 定义位置 | 触发条件 | 用户下一步 |
|---|---|---|---|
| `XE-SUB-URL-001` | `SubscriptionFetcher.cpp` | URL 无效，或 scheme 不是 http/https，或 host 为空 | 重新复制链接 |
| `XE-SUB-NET-002` | `SubscriptionFetcher.cpp` | 网络错误（超时/DNS/取消）、非 2xx、重定向超过 5 跳 | 检查网络与链接有效期 |
| `XE-SUB-SIZE-003` | `SubscriptionFetcher.cpp` | 响应体超过 2 MiB（下载过程中即中止） | 要精简订阅 |
| `XE-SUB-FMT-004` | `SubscriptionDecoder.cpp` | 既不是合法 base64（或解出内容无 `://`）、也不是含 `://` 的明文、也不是纯注释正文 | §1.2 |
| `XE-SUB-EMPTY-005` | `SubscriptionDecoder.cpp` / `SubscriptionFetcher.cpp` | 响应体为空或纯空白；或正文只有注释行 | §1.5 |
| `XE-SUB-LIMIT-007` | 只在代码注释里出现（`ProfileStore.cpp:557`、`ProfileStore.h:144`、`MainWindow.cpp:1864`），**没有对应的字符串常量** | 订阅数已达 50 上限时，实际只写日志 `订阅数已达上限 50，未导入：<host>` + 状态栏提示，**不打这个码** | 删旧订阅 |

**相关常量**：拉取超时 15 000 ms（`kTimeoutMs`）、体积上限 2 MiB（`kMaxBodyBytes`）、重定向上限 5 跳（`kMaxRedirects`）、UA 为 `Xraya/0.1.0`。

### 5.2 节点层（`XE-NODE-*`）

| 码 | 定义位置 | 触发条件 | 用户下一步 |
|---|---|---|---|
| `XE-NODE-PROTO-010` | `UriParser.h` / `ConfigBuilder.cpp` | scheme 未注册；或协议/传输内核不支持（tuic、ssr、ssh、wireguard、kcp、quic、ss+plugin） | 换节点（节点仍会入库并灰显） |
| `XE-NODE-FIELD-011` | `UriParser.h` / `ConfigBuilder.cpp` | 必填字段缺失（server / uuid / 密码 / ss method / reality 公钥） | 找机场要完整链接 |
| `XE-NODE-VALUE-012` | `UriParser.h` / `ConfigBuilder.cpp` | 取值非法（端口越界、reality × ws/httpupgrade、flow 不认识、ss method 不在白名单） | 找机场要正确链接 |
| `XE-NODE-HTTP-MIGRATED-014` | 只在 `UriParser.cpp:436` 的**注释**里出现（没有字符串常量、没有任何地方打出来） | 链接里写 `net=h2` / `net=http` 时，`h2Migrated=true` 会被记进 `profiles.json`，传输自动迁移成 xhttp | **不是错误**，warning 级。⚠️ 当前**界面与日志都不显示这个提示**（见 README「已知限制」第 11 条）；要确认请查 `profiles.json` 里的 `h2Migrated` 字段（§6.4 附近给了命令） |

### 5.3 内核与端口（`XE-CORE-*`）

| 码 | 定义位置 | 触发条件 | 用户下一步 |
|---|---|---|---|
| `XE-CORE-NOPATH-020` | `ConnectionController.cpp` | 未设置内核路径就点连接 | 设置 → 连接 → 内核 |
| `XE-CORE-MISSING-021` | `XrayProcess.cpp` | `corePath` 不存在 / 不是文件 / 无执行权限 / 无法执行（架构不符、缺库） | §2.2 |
| `XE-CORE-START-023` | `XrayProcess.cpp` | `-test` 非 0；启动后 10 秒未就绪；运行中意外退出；无法终止 | §2.6（**看原文**） |
| `XE-CORE-PORT-024` | `XrayProcess.cpp` / `ConfigBuilder.cpp` / `ConnectionController.cpp` | 本地端口从设定值起连续 20 个都不可用；或端口越界（1..65535） | §2.5 |

> **`XE-CORE-VER-022`（内核版本 < 1.8.0）在 SPEC 里定义了，但代码里没有实现版本下限校验** —— 不要指望它出现。

### 5.4 连接状态机（`XE-CONN-*`）

| 码 | 定义位置 | 触发条件 | 用户下一步 |
|---|---|---|---|
| `XE-CONN-BUSY-031` | `ConnectionController.cpp` / `XrayProcess.cpp` | `Connecting`/`Connected`/`Disconnecting` 期间又调 `connect()`；或单实例锁被占 | **不用管**，等它连完（见 §5.6） |
| `XE-CONN-NODE-GONE-032` | `ConnectionController.cpp` | 要连的节点已被删除（拿到的 Profile 为空） | 重选节点 |
| `XE-CONN-NODE-DISABLED-033` | `ConnectionController.cpp` | `isKernelSupported(protocol) == false` | 换节点 |

### 5.5 配置落盘（`XE-CFG-*`）

| 码 | 定义位置 | 触发条件 | 用户下一步 |
|---|---|---|---|
| `XE-CFG-WRITE-050` | `XrayProcess.cpp` / `ConnectionController.cpp` | `config.json` 写不进（权限 / 磁盘满 / `QSaveFile::commit` 失败） | 查磁盘空间与目录权限 |

```bash
# 排查 WRITE-050
df -h ~/.local/share/Xraya
ls -ld ~/.local/share/Xraya ~/.local/share/Xraya/config ~/.local/share/Xraya/runtime
touch ~/.local/share/Xraya/config/.write-test && echo "可写" && rm -f ~/.local/share/Xraya/config/.write-test
```

### 5.6 特别注意：BUSY 不是"错误"

`XE-CONN-BUSY-031` 是**幂等语义**。连接中再点连接，Xraya 会拒绝并给这个码，但它的意思是"我已经在处理了，这次请求忽略"。

**它不应该被当成失败弹大红框。** 如果你看到连接中又弹了个错误框说 BUSY，那是 UI 层的 bug，不是业务错误。

---

## 6. 症状：配置文件相关的怪现象

### 6.1 有两份 config.json

| 路径 | 由谁写 | 用途 |
|---|---|---|
| `~/.local/share/Xraya/config/config.json` | `ConnectionController::persistConfigFile()` | 正式配置；写入前会把旧文件重命名成 `.bak`（只保 1 份） |
| `~/.local/share/Xraya/runtime/config.json` | `XrayProcess::persistConfig()` | 内核**实际启动时**用的那份（`QSaveFile` 原子写，权限 0600） |

两份内容应该一致（后者是前者传进来的同一个 `QJsonObject`）。怀疑不一致时：

```bash
ls -l ~/.local/share/Xraya/config/ ~/.local/share/Xraya/runtime/

# 用 jq -S 规范化后再 diff，避免键顺序不同造成的假差异
diff <(jq -S . ~/.local/share/Xraya/config/config.json) \
     <(jq -S . ~/.local/share/Xraya/runtime/config.json) \
  && echo "两份配置一致"
```

### 6.2 权限不对

配置里有节点凭据（uuid / 密码 / reality 公钥），所以必须是 **0600**；数据目录 **0700**。

```bash
ls -l ~/.local/share/Xraya/*.json ~/.local/share/Xraya/config/ ~/.local/share/Xraya/runtime/

# 修复
chmod 700 ~/.local/share/Xraya ~/.local/share/Xraya/config ~/.local/share/Xraya/runtime
chmod 600 ~/.local/share/Xraya/*.json ~/.local/share/Xraya/*/config.json 2>/dev/null
```

> 权限收紧失败**不会阻断连接**（某些文件系统不支持权限位），但日志里会有一条 `[提示] 无法把配置权限收紧到 0600`。

### 6.3 手动跑一遍生成的配置（最有效的调试手段）

```bash
# 校验
/usr/bin/xray run -c ~/.local/share/Xraya/config/config.json -test 2>&1 | tail -5
echo "exit=$?"

# 真跑（前台，Ctrl+C 停止）—— 用来隔离"是配置问题还是 Xraya 的问题"
/usr/bin/xray run -c ~/.local/share/Xraya/config/config.json 2>&1 | head -20
```

> 真跑之前**先在界面里断开**，否则会和界面起的进程抢端口（SO_REUSEPORT，见 §7.1）。

### 6.4 看生成的配置里到底写了什么

```bash
# inbounds：本地端口 + 是否只绑 127.0.0.1
jq -r '.inbounds[] | "inbound: \(.protocol)  listen=\(.listen)  port=\(.port)"' \
   ~/.local/share/Xraya/config/config.json

# outbounds：协议 + 传输 + 安全层
jq -r '.outbounds[] | "outbound: tag=\(.tag // "-")  protocol=\(.protocol)  network=\(.streamSettings.network // "-")  security=\(.streamSettings.security // "-")"' \
   ~/.local/share/Xraya/config/config.json

# 确认没有 allowInsecure（它已被内核移除，出现就必然 exit 23）
jq '[.. | objects | has("allowInsecure")] | map(select(.)) | length' \
   ~/.local/share/Xraya/config/config.json

# 确认没有 h2 / http / raw / quic / splithttp 传输（都被规范化掉了）
jq -r '[.. | objects | .network? // empty] | unique | .[]' \
   ~/.local/share/Xraya/config/config.json
```

**期望结果**：

- `allowInsecure` 的计数是 `0`
- `network` 只出现 `tcp` / `ws` / `grpc` / `xhttp` / `httpupgrade` / `hysteria`

### 6.5 核对"哪些节点被自动迁移/修正过"

因为解析阶段的 warning **不回显**（见 README「已知限制」第 11 条），要确认某条节点有没有被改过，只能看落库的数据：

```bash
# ① 哪些节点原本是 net=h2 / net=http（已被迁移到 xhttp）
jq -r '.profiles[] | select(.h2Migrated == true) | "\(.name)\t\(.server):\(.port)\ttransport=\(.transport)"' \
   ~/.local/share/Xraya/profiles.json

# ② 哪些节点是"内核不支持"（tuic/ssr/ssh/wireguard/ss+plugin）
jq -r '.profiles[] | select(.supported == false) | "\(.name)\t\(.unsupportedScheme)\t\(.unsupportedReason)"' \
   ~/.local/share/Xraya/profiles.json

# ③ 哪些老 vmess 节点的 alterId > 0（生成时被按 alterId=0 处理）
jq -r '.profiles[] | select(.protocol == "vmess" and (.alterId // 0) > 0) | "\(.name)\talterId=\(.alterId)"' \
   ~/.local/share/Xraya/profiles.json

# ④ 各协议分别有多少个节点
jq -r '.profiles[] | .protocol' ~/.local/share/Xraya/profiles.json | sort | uniq -c

# ⑤ 各传输方式分别有多少个节点
jq -r '.profiles[] | .transport' ~/.local/share/Xraya/profiles.json | sort | uniq -c
```

> 落库的枚举值都是**小写字符串**（`Profile::toJson()` 里走 `protocolKey()` / `transportName()` / `securityName()`）：
> `protocol` 是 `vmess` / `vless` / `trojan` / `shadowsocks` / `hysteria2` / `socks` / `http` / `tuic` / `unsupported`；
> `transport` 是 `tcp` / `ws` / `grpc` / `xhttp` / `httpupgrade` / `hysteria`；
> `security` 是 `none` / `tls` / `reality`。
> 注意 hysteria2 在 `profiles.json` 里是 `hysteria2`，在 `config.json` 里是 `hysteria`（+ `version:2`）—— 两个不同的口径，别混。

---

## 7. 症状：怪异的"有时通有时不通"

### 7.1 SO_REUSEPORT：两个 xray 抢同一个端口

**这是本项目实测过的最阴险的一个问题。**

**事实**：Linux 上两个 xray 进程**可以同时监听同一个端口并且都在工作**，内核按四元组哈希把新连接随机分给其中一个 —— 实测 10 次请求 5:5 分配。

**用户看到的现象**：有时能上网、有时不能。而**进程正常、日志正常、端口正常**。

**诊断**：

```bash
# 看是不是有两个以上的 xray 在跑
ps -eo pid,ppid,etime,cmd | grep '[x]ray'

# 看端口被几个进程监听（同一端口出现两行就是它）
ss -lntp 2>/dev/null | grep ':10808'
```

**处置**：

```bash
# 清掉所有 xray 进程，然后重新从界面连接
pkill -f 'xray run'
sleep 1
ps -eo pid,cmd | grep '[x]ray' || echo "已清空"

# 清掉 Xraya 的锁与 pid 文件（正常退出会自动清，崩溃时可能残留）
rm -f ~/.local/share/Xraya/runtime/xraya.lock ~/.local/share/Xraya/runtime/xray.pid
```

**Xraya 的防护（三层）**：

1. `QLockFile` 单实例锁（`runtime/xraya.lock`）—— 拿不到就 `XE-CONN-BUSY-031` 拒绝
2. 启动前按 `runtime/xray.pid` 精确清理上次残留的内核（先 SIGTERM 等 1 s，再 SIGKILL 等 1 s）
3. 清理前读 `/proc/<pid>/cmdline` 确认它确实是内核 —— 防 pid 被复用时误杀无关进程

**但它防不住"你自己手工再起一个 `xray run`"，也防不住另一个客户端软件同时起 xray。**

### 7.2 残留进程 / 残留锁

```bash
# 全面体检
ls -la ~/.local/share/Xraya/runtime/
ps -eo pid,cmd | grep '[x]ray'
ss -lnt | grep -E ':108[0-2][0-9]'

# 确认 Xraya 自己没在跑就可以清
pkill -f xraya
rm -f ~/.local/share/Xraya/runtime/xraya.lock ~/.local/share/Xraya/runtime/xray.pid
```

### 7.3 Xraya 崩了，内核还在跑

Xraya 关闭窗口时会调 `shutdownForExit()`（SIGTERM → 等 2 s → SIGKILL → 等 1 s），正常退出不会有残留。但如果 Xraya 被 `kill -9`，内核会成为孤儿 —— **下次连接时会自动清理**（§7.1 的第 2 条防护）。

想立刻清掉：

```bash
pkill -f 'xray run'
```

---

## 8. 症状：数据丢了 / 想重来

### 8.1 节点列表没了

```bash
ls -la ~/.local/share/Xraya/

# 看有没有 .corrupt-* 文件（坏文件会被改名留证，不会被删除）
ls -la ~/.local/share/Xraya/*.corrupt-* 2>/dev/null
```

**`JsonStore` 的行为**：读到坏 JSON 时会把原文件改名成 `<name>.corrupt-<ts>`，然后按空数据继续 —— **绝不因为一个坏文件拦死程序启动**。

如果你能找到 `.corrupt-*` 文件且内容还算完整：

```bash
# 先看它到底坏在哪（jq 会指出具体位置）
jq . ~/.local/share/Xraya/profiles.json.corrupt-* 2>&1 | head -5
```

常见是末尾少了 `}` 或多了一个逗号。修好后：

```bash
cp ~/.local/share/Xraya/profiles.json.corrupt-<时间戳> ~/.local/share/Xraya/profiles.json
# 再校验一遍
jq empty ~/.local/share/Xraya/profiles.json && echo "JSON 合法"
```

### 8.2 完全从零开始

```bash
# ⚠️ 先备份！这一步会删掉所有节点、订阅、设置
cp -a ~/.local/share/Xraya /tmp/xraya-backup-$(date +%s)
cp -a ~/.config/Xraya   /tmp/xraya-config-backup-$(date +%s)

# 然后清理
rm -rf ~/.local/share/Xraya ~/.config/Xraya
```

重启 Xraya 就是空的了。

### 8.3 只重置外观

外观三项（地图透明度 / 界面透明度 / 壁纸）和强调色存在 `QSettings` 里：

```bash
ls -la ~/.config/Xraya/
grep -rl 'mapOpacity' ~/.config/Xraya/ 2>/dev/null
```

更稳的做法：设置页里把两个滑块拉回 100%、强调色选「紫罗兰」、壁纸点「清除」。

### 8.4 备份建议

```bash
# 一份完整备份（含凭据，注意保管）
tar czf ~/xraya-backup-$(date +%Y%m%d).tgz \
    ~/.local/share/Xraya/profiles.json \
    ~/.config/Xraya/settings.json
```

> 备份文件里有订阅 token 和节点密码，别随手发给人。

---

## 9. 提交问题前请准备好这些信息

```bash
{
  echo "=== 内核 ==="
  /usr/bin/xray version 2>&1 | head -1
  ls -l /usr/bin/xray /usr/local/bin/xray 2>&1
  echo "=== 系统 ==="
  uname -a
  head -3 /etc/os-release 2>/dev/null
  echo "=== Xraya 认的内核路径 ==="
  jq -r '.corePath // "(未设置)"' ~/.config/Xraya/settings.json 2>&1
  echo "=== 端口设置 ==="
  jq '{socksPort, httpPort, apiPort}' ~/.config/Xraya/settings.json 2>&1
  echo "=== 进程 ==="
  ps -eo pid,etime,cmd | grep '[x]ray'
  echo "=== 端口 ==="
  ss -lnt | grep -E ':108[0-2][0-9]'
  echo "=== 配置校验 ==="
  /usr/bin/xray run -c ~/.local/share/Xraya/config/config.json -test 2>&1 | tail -3
  echo "=== 配置摘要 ==="
  jq -r '.outbounds[] | "\(.protocol) / \(.streamSettings.network // "-") / \(.streamSettings.security // "-")"' \
     ~/.local/share/Xraya/config/config.json 2>&1
  echo "=== 日志尾 ==="
  tail -40 ~/.local/share/Xraya/logs/app-$(date +%Y%m%d).log
} > /tmp/xraya-diag.txt 2>&1

echo "诊断信息已写到 /tmp/xraya-diag.txt"
```

**贴之前先扫一眼 `/tmp/xraya-diag.txt`**，确认里面没有 token / uuid / 密码（Xraya 自己的日志是脱敏的，但你手写的部分不会）。

---

## 10. 试过所有办法还是不行

按顺序做这三件事，基本能定位到"到底是哪一层坏了"。

### 10.1 完全绕过 Xraya：手工起内核

```bash
# 先停掉界面里的连接，再手工起
pkill -f 'xray run'
/usr/bin/xray run -c ~/.local/share/Xraya/config/config.json >/tmp/x.log 2>&1 &
sleep 2

curl -x socks5h://127.0.0.1:10808 -s -o /dev/null \
     -w 'code=%{http_code}\n' --max-time 15 https://www.gstatic.com/generate_204

tail -20 /tmp/x.log
kill %1
```

- **这一步能通** → 配置和节点都没问题，问题在 Xraya 的进程管理或 UI 层
- **这一步不通** → 问题在配置或节点本身，Xraya 只是把它显示出来了而已

### 10.2 检查内核行为矩阵：你的这类配置内核到底认不认

```bash
bash tests/fixtures/verify.sh
```

这个脚本会把 `tests/fixtures/*.json` 全部重跑一遍 `xray run -c <f> -test`，按文件名前缀断言：

| 前缀 | 期望 | 含义 |
|---|---|---|
| 无前缀 | `exit == 0` | 正向：这种配置内核认 |
| `invalid-` | `exit != 0` | 反向：内核明确拒绝 |
| `specgap-` | `exit == 0` **但应用层必须自己拦** | 内核不拦的坑（比如 inbound 端口 70000 被静默截断） |

**全部 PASS 说明你的内核与本项目的所有实测结论一致**，那问题基本不在内核版本上。脚本退出码：`0` 全符合预期、`1` 有 fixture 不符、`2` 内核不存在。

### 10.3 用最小配置排除法

```bash
# 只留第一个出站、去掉 routing / api / stats / policy，生成一份最小配置
jq '{
  log: .log,
  inbounds: .inbounds,
  outbounds: [.outbounds[0]]
}' ~/.local/share/Xraya/config/config.json > /tmp/xraya-min.json

jq -r '.inbounds[] | "inbound: \(.protocol) \(.listen):\(.port)"' /tmp/xraya-min.json
jq -r '.outbounds[] | "outbound: \(.protocol) network=\(.streamSettings.network // "-")"' /tmp/xraya-min.json

/usr/bin/xray run -c /tmp/xraya-min.json -test 2>&1 | tail -3; echo "exit=$?"
```

如果最小配置也过不了，问题就在那个出站的字段上（对照 §2.4 的三张表）。

---

## 11. 关于本文命令的验证状态（诚实说明）

本文档由技术文档员编写，编写时**没有可用的命令执行环境**（本会话无 shell 工具）。因此：

**已核实的部分**（读代码得到，逐条可查）：

- 所有错误码字符串 —— 直接从源码常量里摘的，不是编的（见 §5 每行的「定义位置」）
- 所有常量值 —— 直接从 `static constexpr` 里抄的（见附录 B）
- 所有文件路径 —— 从 `src/support/Paths.cpp` 的函数实现逐个推导
- 所有内核退出码与报错原文 —— 来自 `tests/fixtures/MATRIX.md` 的实测记录（72 格矩阵 + 46 个 fixture）
- 目录里实际存在的工具链 —— `cmake` / `ninja` / `mold` / `ccache` / `ctest` / `xray` / `curl` / `jq` / `ss` / `pkill` 均已在本机确认存在
- **已剔除本机不存在的命令**：初稿用过 `python3` 与裸 `awk`，本机只有 `python3.14`、没有 `awk` 只有 `gawk` —— 已全部改成 `jq`，并把 `awk` 那处显式标注了 gawk/awk 的回退写法

**尚未端到端跑过的部分**：

- 每条命令在**你的**发行版上的实际输出（`ss` / `dmesg` / `gsettings` 的输出格式各发行版略有差异）
- `jq` 表达式针对真实的 `profiles.json` / `config.json` 的实际输出（字段名是从 `Profile::toJson()` 与 `ConfigBuilder` 的 `insert()` 逐字核对过的，但没跑过真实文件）

**你可以自己验证这三条最关键的**（它们是本文档的核心判断依据）：

```bash
# ① 内核版本与退出码契约：坏配置应该是 23
/usr/bin/xray version 2>&1 | head -1
/usr/bin/xray run -c tests/fixtures/invalid-reality-ws.json -test >/tmp/o.log 2>/tmp/e.log
echo "exit=$?  stdout=$(wc -c </tmp/o.log) 字节  stderr=$(wc -c </tmp/e.log) 字节"
grep -o 'REALITY only supports[^"]*' /tmp/o.log | head -1

# ② spec-gap：inbound 端口 70000 竟然能过 -test（所以必须自己拦）
/usr/bin/xray run -c tests/fixtures/specgap-inbound-port-overflow.json -test 2>&1 | tail -2
echo "exit=$?（期望 0 —— 内核不拦，应用层必须拦）"

# ③ fixture 全套回归：期望全部 PASS
bash tests/fixtures/verify.sh | tail -6
```

这三条如果与本文档描述一致，说明文档的内核侧结论可信。

---

## 附录 A：文件与路径速查

| 内容 | 路径 |
|---|---|
| 节点 + 订阅 | `~/.local/share/Xraya/profiles.json`（0600） |
| 设置 | `~/.config/Xraya/settings.json` |
| 正式配置 | `~/.local/share/Xraya/config/config.json` |
| 上一份配置 | `~/.local/share/Xraya/config/config.json.bak` |
| 内核实际用的配置 | `~/.local/share/Xraya/runtime/config.json` |
| 单实例锁 | `~/.local/share/Xraya/runtime/xraya.lock` |
| 内核 PID | `~/.local/share/Xraya/runtime/xray.pid` |
| 应用日志 | `~/.local/share/Xraya/logs/app-YYYYMMDD.log` |
| 坏文件留证 | `~/.local/share/Xraya/*.corrupt-<时间戳>` |

> 全部可用环境变量 `XRAYA_DATA_DIR` 重定向数据根目录（QA 自动化用；此时配置目录也一并落在同一个隔离根下）。

## 附录 B：源码里的常量速查

| 常量 | 值 | 位置 |
|---|---|---|
| 订阅拉取超时 | 15 000 ms | `SubscriptionFetcher::kTimeoutMs` |
| 订阅体积上限 | 2 MiB | `SubscriptionFetcher::kMaxBodyBytes` |
| 重定向上限 | 5 跳 | `SubscriptionFetcher::kMaxRedirects` |
| 默认 SOCKS / HTTP / API 端口 | 10808 / 10809 / 10085 | `Settings::kDefault*Port` |
| 端口顺延尝试次数 | 20 | `ConfigBuilder::kMaxPortTries` |
| `-test` 超时 | 8 000 ms | `XrayProcess::kTestTimeoutMs` |
| 就绪超时 | 10 000 ms | `XrayProcess::kReadyTimeoutMs` |
| 停止等待 | SIGTERM 2 000 ms → SIGKILL 1 000 ms | `XrayProcess::kTerminateWaitMs` / `kKillWaitMs` |
| 孤儿内核清理等待 | 1 000 ms | `XrayProcess::kOrphanWaitMs` |
| 订阅数上限 | 50 | `ProfileStore::kMaxSubscriptions` |
| 节点数上限 | 2000 | `ProfileStore::kMaxProfiles` |
| 日志行数上限（界面） | 5000 | `MainWindow::kMaxLogLines` |
| 日志文件上限 | 5 MiB × 3 份 | `AppLog::kMaxFileBytes` / `kMaxFiles` |
| 界面透明度下限 | 30% | `SettingsPage::kMinUiOpacity` |
| 地图透明度下限 | 0% | `SettingsDialog::kMinMapOpacity` |

## 附录 C：还需查阅的文档

- [README.md](../README.md) —— 安装、使用、协议支持表、已知限制
- [ARCHITECTURE.md](ARCHITECTURE.md) —— 模块划分、数据流、设计决策
- [tests/fixtures/MATRIX.md](../tests/fixtures/MATRIX.md) —— Xray 内核行为实测矩阵（协议 × 传输 × security 72 格、退出码全集、REALITY 限制等）
- [tests/README.md](../tests/README.md) —— 测试怎么跑
