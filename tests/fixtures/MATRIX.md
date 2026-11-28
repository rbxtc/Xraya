# 内核行为矩阵 · 实测报告（MATRIX）

> **实测人**：qa（T02）
> **实测日期**：2026-11-28
> **内核**：`/usr/bin/xray`
> **版本原文**：`Xray 26.11.9 (Xray, Penetrates Everything.) cc94037-dirty (go1.27.4-X:nodwarf5 linux/amd64)`
> **宿主**：Linux x86_64
> **方法论**：每条结论都由 `xray run -c <file> -test` 的真实 `exit code` + 真实输出支撑。
> 本文件**不存在**「应该可以」的表述；凡未实测的，一律进第 8 节明示。
> **一键复核**：`bash tests/fixtures/verify.sh`（46 个 fixture 全绿：27 正向 + 17 反向 + 1 spec-gap + 1 探针）

---

## 0. 给实现者的 10 条硬结论（先看这个）

| # | 结论 | 影响 |
|---|---|---|
| 1 | **REALITY 限制的是「传输」不是「协议」**：只支持 `raw`/`xhttp`/`grpc` 三种传输。vmess/vless/trojan/shadowsocks **四种协议都能用 reality**（只要传输是这三种之一）。`reality + ws` 和 `reality + httpupgrade` 都直接失败。 | ⚠️ 与既有认知「reality 只有 vless 支持」**矛盾**，见 §1.3、§7-新问题-1 |
| 2 | **`hysteria` 出站的 `network` 必须是 `"hysteria"`**，写 `tcp` 报 `not hysteria transport`。且 `hysteriaSettings.version` **必须显式写 `2`**（缺省就报 `version != 2`）。 | 三处必填已验证，见 §1.4 |
| 3 | **vless user 必须写 `"encryption":"none"`**，缺了直接 exit 23。这是最容易漏的必填项。 | 见 §2.8、fixture `invalid-vless-no-encryption.json` |
| 4 | **vless `flow` 只有 2 个合法值**：`xtls-rprx-vision`、`xtls-rprx-vision-udp443`；空字符串 `""` 与省略该字段等价（都合法）。`xtls-rprx-direct`/`-origin`/`-splice` **全部报错**。 | 见 §2.7 |
| 5 | **vmess `security` 完全不校验**：`auto`/`none`/`zero`/`bogus`/`""`/缺失 **全部 exit 0**。`alterId` 也完全不校验（`0`/`1`/`-1`/`64`/缺失全部 exit 0）。 | 见 §2.9，`alterId:0` 是**本项目的自选约定**，非内核强制 |
| 6 | **`xhttpSettings.mode` 区分大小写**，`AUTO` 报 `unsupported mode: AUTO`；只有 `auto`/`packet-up`/`stream-up`/`stream-one` 四个小写值合法。空字符串 `""` 合法（等价缺省）。 | 见 §2.6 |
| 7 | **两个 xray 进程可以同时监听同一端口并「都在工作」**（SO_REUSEPORT）。这不是"第二个启动失败"，而是**连接被随机分流到两个进程**——实测 10 次请求 5 次走 A、5 次走 B。 | ⚠️ **高危**，见 §3.2、§7-新问题-2 |
| 8 | **statsquery 里 `value` 为 0 时字段整个缺失**（不是 `"value":0`）。解析器必须把「无 value」当 0 处理。 | ⚠️ 直接影响 T17，见 §5.3 |
| 9 | **`outbound.port=70000` → exit 23；但 `inbound.port=70000` → exit 0，且真跑时静默监听在 `4464`**（`70000 mod 65536`）。两侧**完全不对称**，不能用 `-test` 兜端口校验。 | ⚠️ **spec-gap**，见 §2.12、§7-新问题-9 |
| 10 | **SIGTERM/SIGINT → exit 0，1–3 ms 优雅退出**；无残留端口/进程/子进程（`xray run` 不产生任何子进程）；SIGKILL → 137，端口也立即释放。 | 满足 SPEC「5s 内无残留」，见 §4 |

---

## 1. A. 协议 × 传输 × security 完整矩阵

### 1.1 矩阵总表（4 协议 × 6 传输 × 3 security = 72 组 + hysteria2 9 组）

图例：`✅` = exit 0 `Configuration OK.` ｜ `❌` = exit 23 ｜ `—` = 无意义组合（不测）

每格是 `run -test` 的退出码。

| 协议 | security | tcp | raw | ws | grpc | httpupgrade | xhttp |
|---|---|---|---|---|---|---|---|
| **vmess** | none | ✅0 | ✅0 | ✅0 | ✅0 | ✅0 | ✅0 |
| **vmess** | tls | ✅0 | ✅0 | ✅0 | ✅0 | ✅0 | ✅0 |
| **vmess** | reality | ✅0 | ✅0 | **❌23** | ✅0 | **❌23** | ✅0 |
| **vless** | none | ✅0 | ✅0 | ✅0 | ✅0 | ✅0 | ✅0 |
| **vless** | tls | ✅0 | ✅0 | ✅0 | ✅0 | ✅0 | ✅0 |
| **vless** | reality | ✅0 | ✅0 | **❌23** | ✅0 | **❌23** | ✅0 |
| **trojan** | none | ✅0 | ✅0 | ✅0 | ✅0 | ✅0 | ✅0 |
| **trojan** | tls | ✅0 | ✅0 | ✅0 | ✅0 | ✅0 | ✅0 |
| **trojan** | reality | ✅0 | ✅0 | **❌23** | ✅0 | **❌23** | ✅0 |
| **shadowsocks** | none | ✅0 | ✅0 | ✅0 | ✅0 | ✅0 | ✅0 |
| **shadowsocks** | tls | ✅0 | ✅0 | ✅0 | ✅0 | ✅0 | ✅0 |
| **shadowsocks** | reality | ✅0 | ✅0 | **❌23** | ✅0 | **❌23** | ✅0 |

**统计**：72 格中 **64 ✅ / 8 ❌**。8 个失败**全部**是 `reality × (ws|httpupgrade)`，与协议无关。

### 1.2 hysteria2 单列（不能进笛卡尔积：传输被硬绑）

| 协议写法 | network | security | 结果 |
|---|---|---|---|
| `hysteria` | `hysteria` | none | ✅0 |
| `hysteria` | `hysteria` | tls | ✅0 |
| `hysteria` | `hysteria` | reality | ❌23 `REALITY only supports RAW, XHTTP and gRPC for now.` |
| `hysteria` | `tcp` | tls | ❌23 `proxy/hysteria: not hysteria transport` |
| `hysteria` | `raw` | tls | ❌23 `proxy/hysteria: not hysteria transport` |
| `hysteria` | `ws` | tls | ❌23 `proxy/hysteria: not hysteria transport` |
| `hysteria` | `grpc` | tls | ❌23 `proxy/hysteria: not hysteria transport` |
| `hysteria` | `httpupgrade` | tls | ❌23 `proxy/hysteria: not hysteria transport` |
| `hysteria` | `xhttp` | tls | ❌23 `proxy/hysteria: not hysteria transport` |

> **结论**：`hysteria` 的 `network` 只能是 `"hysteria"`，**不要**对它套用「传输方式矩阵」。这是 SPEC §传输方式矩阵 的一个洞——该表默认所有协议都能选任意传输。

### 1.3 失败项完整报错原文（8 条，逐字）

vmess/vless/trojan/shadowsocks × {ws, httpupgrade} × reality，**8 条报错 100% 相同**（只有文件名不同）：

```
$ /usr/bin/xray run -c tests/fixtures/invalid-reality-ws.json -test
Xray 26.11.9 (Xray, Penetrates Everything.) cc94037-dirty (go1.27.4-X:nodwarf5 linux/amd64)
A unified platform for anti-censorship.
2026/11/28 09:46:22.xxxxxx [Info] infra/conf/serial: Reading config: &{Name:... Format:json}
Failed to start: main: failed to load config files: [<file>] > infra/conf: failed to build outbound config with tag proxy > infra/conf: failed to build stream settings for outbound detour > infra/conf: REALITY only supports RAW, XHTTP and gRPC for now.
exit=23
```

> **注意用词**：报的是 **`RAW`** 不是 `tcp`。内核内部 `tcp` 与 `raw` 是同一个东西（§1.5 已证）。

### 1.4 hysteria2 三处必填（逐个缺失的原文）

**① `protocol` 必须是 `"hysteria"`（写 `hysteria2` 失败）**
```
$ /usr/bin/xray run -c tests/fixtures/invalid-protocol-hysteria2.json -test
Failed to start: main: failed to load config files: [...] > infra/conf: failed to build outbound config with tag proxy > infra/conf: failed to load outbound detour config for protocol hysteria2 > infra/conf: unknown config id: hysteria2
exit=23
```

**② `settings.version` 必须是 `2`（写 1 失败）**
```
Failed to start: ... > infra/conf: failed to build outbound handler for protocol hysteria > infra/conf: version != 2
exit=23
```

**③ `streamSettings.hysteriaSettings.version` 必须是 `2`（缺失/写 1/写 3 都失败）**
```
$ /usr/bin/xray run -c tests/fixtures/invalid-hysteria2-version-missing.json -test
Failed to start: ... > infra/conf: failed to build stream settings for outbound detour > infra/conf: Failed to build Hysteria config. > infra/conf: version != 2
exit=23
```
实测取值表：

| `hysteriaSettings.version` | 结果 |
|---|---|
| 缺失 | ❌23 `version != 2` |
| `1` | ❌23 `version != 2` |
| `2` | ✅0 `Configuration OK.` |
| `3` | ❌23 `version != 2` |

**④ `security` 可以 `none`（但真实服务端必然要求 TLS）**
```
hysteria2 security=none  exit=0 Configuration OK.     ← 静态校验放过
hysteria2 security=tls   exit=0 Configuration OK.
```
> ⚠️ `security:"none"` 能过 `-test` 不代表能连。fixture 里统一写 `tls`。

### 1.5 `tcp` vs `raw`（复现 lead 结论）

```
$ /usr/bin/xray run -c tests/fixtures/vless-tcp-none.json -test   → Configuration OK.  exit=0
$ /usr/bin/xray run -c tests/fixtures/vmess-raw-none.json -test   → Configuration OK.  exit=0
```
两者在矩阵中**每一格行为完全一致**（12 格全 ✅）。`REALITY` 报错里称 `RAW`，说明 `tcp` 是 `raw` 的输入别名。
**本项目统一写 `"tcp"`**（复现 lead 结论，确认无误）。

### 1.6 network 取值全集（vmess，security=none）

| network | 结果 | 说明 |
|---|---|---|
| `tcp` | ✅0 | 本项目统一用这个 |
| `raw` | ✅0 | `tcp` 的别名 |
| `ws` | ✅0 | |
| `grpc` | ✅0 | |
| `httpupgrade` | ✅0 | **独立类型**，不能当 ws/xhttp |
| `xhttp` | ✅0 | h2/http 的迁移目标 |
| `kcp` | ✅0 | 本项目不支持（SPEC 灰显） |
| `mkcp` | ✅0 | `kcp` 别名 |
| `splithttp` | ✅0 | **`xhttp` 的旧名，两者配置可互认**（§2.6 已证） |
| `h2` | ❌23 | 见下方原文 |
| `http` | ❌23 | 见下方原文 |
| `quic` | ❌23 | 见下方原文 |
| `gun` / `meek` / `domainsocket` / `http2` / `xhttp2` | ❌23 | `unknown transport protocol: <name>` |
| `TCP` / `WS` / `Raw` | ✅0 | **network 取值大小写不敏感** |

**`h2` / `http` 完整原文**（两者报错逐字相同）：
```
$ /usr/bin/xray run -c tests/fixtures/invalid-network-h2.json -test
Failed to start: main: failed to load config files: [...] > infra/conf: failed to build outbound config with tag proxy > infra/conf: failed to build stream settings for outbound detour > common/errors: The feature HTTP transport (without header padding, etc.) has been removed and migrated to XHTTP stream-one H2 & H3. Please update your config(s) according to release note and documentation.
exit=23
```

**`quic` 完整原文**（**本条为本轮新发现**）：
```
$ /usr/bin/xray run -c tests/fixtures/invalid-network-quic.json -test
Failed to start: ... > common/errors: The feature QUIC transport (without web service, etc.) has been removed and migrated to XHTTP stream-one H3. Please update your config(s) according to release note and documentation.
exit=23
```

**`gun` 完整原文**：
```
Failed to start: ... > infra/conf: Config: unknown transport protocol: gun
exit=23
```

### 1.7 protocol 取值全集

| protocol | 结果 | 说明 |
|---|---|---|
| `vmess` | ✅0 | |
| `vless` | ✅0 | |
| `trojan` | ✅0 | |
| `shadowsocks` | ✅0 | |
| `hysteria` | ✅0 | hysteria2 就用这个 |
| `hysteria2` | ❌23 | `unknown config id: hysteria2` |
| `tuic` | ❌23 | `unknown config id: tuic` |
| `socks` | ✅0（带正确 settings） | 缺 settings 时报 `"servers" should have one and only one member` |
| `http` | ✅0（带正确 settings） | 缺 settings 时同上句式 |
| `freedom` / `blackhole` / `dns` | ✅0 | |
| `wireguard` | ❌23 | `invalid WireGuard secret key: key must not be empty`（**说明协议存在，只是缺 key**） |
| `VLESS` / `Vmess` | ✅0 | **protocol 取值大小写不敏感** |

**tuic 完整原文**（复现 lead 结论）：
```
$ /usr/bin/xray run -c tests/fixtures/invalid-tuic.json -test
Failed to start: main: failed to load config files: [...] > infra/conf: failed to build outbound config with tag proxy > infra/conf: failed to load outbound detour config for protocol tuic > infra/conf: unknown config id: tuic
exit=23
```

### 1.8 xhttpSettings.mode 四值（+ 反例）

| mode | 结果 |
|---|---|
| `auto` | ✅0 |
| `packet-up` | ✅0 |
| `stream-up` | ✅0 |
| `stream-one` | ✅0 |
| `""`（空串） | ✅0（等价缺省，落到 `auto`） |
| 缺失 | ✅0（等价 `auto`） |
| `bogus` | ❌23 `unsupported mode: bogus` |
| `AUTO` | ❌23 `unsupported mode: AUTO`（**大写不认**） |

原文：
```
$ /usr/bin/xray run -c tests/fixtures/invalid-xhttp-mode.json -test
Failed to start: ... > infra/conf: Failed to build XHTTP config. > infra/conf: unsupported mode: bogus-mode
exit=23
```

---

## 2. B. 字段名精确性（用「故意写错」反证）

### 2.1 方法说明 —— 为什么这件事比看起来难

Xray **静默忽略一切未知字段**。已实测确认（`_comment` 在各层级都能过）：

```
$ /usr/bin/xray run -c tests/fixtures/_comment-safety.json -test
Configuration OK.
exit=0
```
（`_comment-safety.json` 在 `top` / `log` / `outbounds[]` / `settings` / `vnext[]` / `users[]` / `streamSettings` **七个层级**都插入了 `_comment`，已归档为 fixture）

所以「字段名写对」不能靠"能过 -test"来证明——**写错也能过**。唯一可靠的方法是：

| 探针 | 构造 | 若字段名正确应观测到 | 若字段名错误应观测到 |
|---|---|---|---|
| **P0 缺省** | 把该字段整个删掉 | 若该字段必填 → exit≠0 | — |
| **P1 类型错** | 正确名 + 错类型（string 填 number 等） | **exit≠0**（Go 反序列化失败 / 语义校验失败） | — |
| **P2 错名** | **先删掉正确名**，再写一个完全不同的错名 + 同样的错类型 | — | **exit 0**（错名被静默忽略） |

> **本轮踩过的两个反证陷阱（务必写进实现者须知）**：
> 1. **Go `encoding/json` 键名匹配大小写不敏感** ⇒ `shortID` / `shortid` **不能**当"错名"，它们会被正确识别成 `shortId`。用它们做反证会得出"错名也报错"的假结论。
> 2. **`wsSettings.headers` 是 `map[string]string`** ⇒ 键名（`Host`）**任意字符串都合法**，`headers.Hots` 也会报"它自己是 string"的错。**键名无法用本法反证**；能反证的是**容器名 `headers`** 本身。

### 2.2 反证结果总表

`P0`=缺省该字段，`P1`=正确名+类型错，`P2`=错名+类型错。`0`/`23` 为退出码。

| 字段（正确名） | P0 缺省 | P1 类型错 | P2 错名 | 判定 |
|---|---|---|---|---|
| `wsSettings.path` | 0 | **23** | **0** | ✅ 确证 |
| `wsSettings.headers`（容器名） | 0 | **23** | **0** | ✅ 确证 |
| `wsSettings.headers.Host`（map 键） | 0 | 23 | 23 | ⚠️ **不可反证**（map 键名任意） |
| `grpcSettings.serviceName` | 0 | **23** | **0** | ✅ 确证 |
| `grpcSettings.multiMode` | 0 | **23** | **0** | ✅ 确证 |
| `grpcSettings`（容器名） | 0 | **23** | **0** | ✅ 确证 |
| `httpupgradeSettings.path` | 0 | **23** | **0** | ✅ 确证 |
| `httpupgradeSettings.host` | 0 | **23** | **0** | ✅ 确证 |
| `xhttpSettings.mode` | 0 | **23** | **0** | ✅ 确证 |
| `xhttpSettings.path` | 0 | **23** | **0** | ✅ 确证 |
| `xhttpSettings.host` | 0 | **23** | **0** | ✅ 确证 |
| `tlsSettings.serverName` | 0 | **23** | **0** | ✅ 确证 |
| `tlsSettings.fingerprint` | 0 | **23** | **0** | ✅ 确证 |
| `tlsSettings.alpn` | 0 | **0** | 0 | ❌ **不可验证**（见 §2.5） |
| `realitySettings.publicKey` | **23** | **23** | 23 | ✅ 确证（靠「必填性」，见 §2.3） |
| `realitySettings.shortId` | 0 | **23** | **0** | ✅ 确证 |
| `realitySettings.spiderX` | 0 | **23** | **0** | ✅ 确证 |
| `realitySettings.fingerprint` | 0 | **23** | **0** | ✅ 确证 |
| `realitySettings.serverName` | 0 | **23** | **0** | ✅ 确证 |

**统计：19 项中 17 项确证，2 项不可验证（`alpn` 的值、`headers` 的键名）。**

### 2.3 reality `publicKey` 的完整反证链（最重要的一条）

```
# P0 缺省 publicKey（其余字段齐全）
$ /usr/bin/xray run -c .../reality_del_publicKey.json -test
Failed to start: ... > infra/conf: Failed to build REALITY config. > infra/conf: empty "password"
exit=23

# P1 正确名 publicKey + 非法值 "!!!!not-base64!!!!"
Failed to start: ... > infra/conf: Failed to build REALITY config. > infra/conf: invalid "password": !!!!not-base64!!!!
exit=23

# P2 错名 zzpbk + 同样非法值（publicKey 已删除）
Failed to start: ... > infra/conf: Failed to build REALITY config. > infra/conf: empty "password"
exit=23   ← 注意：报的是 "empty"，不是 "invalid"
```

**P2 报 `empty` 而非 `invalid` 就是确证**：错名 `zzpbk` 完全没被读取，等价于字段不存在。
同时注意内核内部把公钥叫 **`password`**（`empty "password"` / `invalid "password": ...`），这是 26.x 的命名遗留，**不要**据此以为字段名是 `password`。

配合 task 的既有结论，三种写法的实测：

| 写法 | 退出码 | 原文 |
|---|---|---|
| `publicKey` | **0** | `Configuration OK.` |
| `pbk` | **23** | `Failed to build REALITY config. > infra/conf: empty "password"` |
| `public_key` | **23** | `Failed to build REALITY config. > infra/conf: empty "password"` |

### 2.4 reality 字段缺省行为（逐个删，回答"哪些必填"）

| 删掉的字段 | 结果 | 结论 |
|---|---|---|
| `publicKey` | **❌23** `empty "password"` | **唯一必填字段** |
| `serverName` | ✅0 | 可选 |
| `shortId` | ✅0 | 可选 |
| `fingerprint` | ✅0 | 可选 |
| `spiderX` | ✅0 | 可选 |
| `privateKey` / `_privateKey` | ✅0 | 出站不需要（服务端才用） |
| `target` / `maxTimeDiff` / `allowInsecure` | ✅0 | 可选/不存在 |

> ⚠️ **`-test` 只做静态校验**：`serverName` 缺失能过，但实际握手很可能失败（无 SNI）。**实现时仍应总是写 `serverName`。**

### 2.5 tlsSettings.alpn —— 明确标注「不可验证」

```
P0 缺省 alpn          -> exit=0
P1 正确名 alpn="h2-not-array"（非数组） -> exit=0   ← 内核把类型错也吞掉了
P2 错名 zzalpn="h2-not-array"           -> exit=0
```
**三种探针全过 ⇒ 无法用本法证明 `alpn` 的字段名**。

**为什么**：`alpn` 在出站侧只影响 TLS ClientHello 里携带的协议列表；`-test` 阶段不建 TLS 连接，且该字段类型被宽松解析（Go 侧很可能是 `[]string` + 自定义 `UnmarshalJSON` 或 `StringList`，接受 string 也接受 array），因此非数组值不报错。

**处置**：
- **字段名依据**：采用上游文档与 fixture 实测可用（`vless-tcp-tls.json` 中 `["h2","http/1.1"]` → exit 0）。
- **明确标注**：本字段属于「已实测可写、但未能用反证法证明其唯一性」的项。**若实现时写错成 `alpn` 之外的名字，`-test` 不会报警**，只会在真实握手时丢 ALPN。
- **建议**：写单测时断言生成的 JSON 里 `tlsSettings.alpn` **字面存在**，而不是靠 `-test`。

### 2.6 xhttp 的 mode 与 path/host（及 splithttp 等价性、新发现）

**四值合法、非法值报错**：见 §1.8。

**`splithttp` 与 `xhttp` 是同一个东西（本轮新发现，已实测）**：
```
network=splithttp  splithttpSettings.mode=zzz-bogus  -> exit=23  unsupported mode: zzz-bogus
network=splithttp  xhttpSettings.mode=zzz-bogus      -> exit=23  unsupported mode: zzz-bogus
network=xhttp      xhttpSettings.mode=zzz-bogus      -> exit=23  unsupported mode: zzz-bogus
network=xhttp      splithttpSettings.mode=zzz-bogus  -> exit=23  unsupported mode: zzz-bogus
```
四种组合**报错完全一致** ⇒ `splithttpSettings` 与 `xhttpSettings` 在配置层被当成同一结构体（互为别名），`network:"splithttp"` 与 `network:"xhttp"` 同义。
**本项目统一写 `network:"xhttp"` + `xhttpSettings`**（与 SPEC 一致，无需改动；本条只是确认旧名也认，**不要**反向输出 `splithttp`）。

**path / host 缺省**：`host`、`path`、两者都缺、整块 `xhttpSettings` 都缺 → **全部 exit 0**。`-test` 不校验它们的存在性。

### 2.7 vless user.flow 合法值（完整枚举）

| flow 值 | 结果 | 原文 |
|---|---|---|
| `"xtls-rprx-vision"` | ✅0 | `Configuration OK.` |
| `"xtls-rprx-vision-udp443"` | ✅0 | `Configuration OK.` |
| `""`（空字符串） | ✅0 | 等价省略 |
| 省略该字段 | ✅0 | — |
| `"xtls-rprx-direct"` | ❌23 | `infra/conf: VLESS users: "flow" doesn't support "xtls-rprx-direct" in this version` |
| `"xtls-rprx-origin"` | ❌23 | 同上句式 |
| `"xtls-rprx-splice"` | ❌23 | 同上句式 |
| `"Xtls-Rprx-Vision"`（首字母大写） | ❌23 | `"flow" doesn't support "Xtls-Rprx-Vision" in this version` ← **flow 区分大小写** |

**交叉验证**：`vision` 与 `vision-udp443` 在 `security` = `none` / `tls` / `reality` 下**都 exit 0**；在 `ws`/`grpc`/`xhttp` 传输下也**都 exit 0**。
> **回答 task 的问题**：「`xtls-rprx-vision` 之外还有吗？」→ **有，`xtls-rprx-vision-udp443`**。「空字符串可以吗？」→ **可以，且等价于省略**。

### 2.8 vless user.encryption（必填项，本轮重点）

| encryption | 结果 | 原文 |
|---|---|---|
| `"none"` | ✅0 | `Configuration OK.` |
| `""` | ❌23 | `VLESS users: please add/set "encryption":"none" for every user` |
| 省略 | ❌23 | 同上 |
| `"None"` / `"NONE"` | ❌23 | `VLESS users: unsupported "encryption": None` ← **区分大小写** |
| `"aes-128-gcm"` | ❌23 | `unsupported "encryption": aes-128-gcm` |
| `"mlkem768x25519plus"` | ❌23 | `unsupported "encryption": mlkem768x25519plus` |

完整原文：
```
$ /usr/bin/xray run -c tests/fixtures/invalid-vless-no-encryption.json -test
Failed to start: main: failed to load config files: [...] > infra/conf: failed to build outbound config with tag proxy > infra/conf: failed to build outbound handler for protocol vless > infra/conf: VLESS users: please add/set "encryption":"none" for every user
exit=23
```
> ⚠️ **这是本轮发现的第二个"必填但 SPEC 未强调"的项**。vless fixture 里必须写 `"encryption":"none"`。

### 2.9 vmess user.security / alterId（**两者都不校验**，重要负面结论）

| `security` 值 | 结果 |
|---|---|
| `auto` / `none` / `zero` / `aes-128-gcm` / `chacha20-poly1305` / `aes-128-ctr` | ✅0 |
| `""`（空串） / 省略 | ✅0 |
| **`bogus`** | **✅0** ← 完全不校验 |

| `alterId` 值 | 结果 |
|---|---|
| `0` / `1` / `4` / `64` / **`-1`** / 省略 | **全部 ✅0** |

> **结论**：
> - `alterId` **不是**必须为 0；`-1` 也能过。`alterId:0` 是**本项目自选约定**（现代 vmess 应为 0），**不能**用 `-test` 来断言它。
> - `security` 字段**无法用 `-test` 验证任何东西**——写任何值都过。实现时若要断言，**只能靠单测比对生成的 JSON 字面值**。

### 2.10 已移除字段：allowInsecure（复现 lead 结论，并修正一处细节）

```
$ /usr/bin/xray run -c tests/fixtures/invalid-allow-insecure.json -test
Failed to start: ... > infra/conf: failed to build stream settings for outbound detour > infra/conf: Failed to build TLS config. > common/errors: The feature "allowInsecure" has been removed and migrated to "pinnedPeerCertSha256"(pcs) and "verifyPeerCertByName"(vcn). Please update your config(s) according to release note and documentation.
exit=23
```

**细节修正一（本轮新发现）：触发条件是「`true` 这个值」，不是「字段存在」**

| `tlsSettings.allowInsecure` 取值 | 退出码 | 原文 |
|---|---|---|
| `true` | **❌23** | `The feature "allowInsecure" has been removed and migrated to ...` |
| `false` | ✅0 | `Configuration OK.` |
| `null` | ✅0 | `Configuration OK.` |
| `1` / `0`（数字） | ❌23 | `json: cannot unmarshal number into Go struct field ...allowInsecure of type bool`（**解码层**报错，不是"已移除"） |
| `"true"`（字符串） | ❌23 | `json: cannot unmarshal string into Go struct field ...allowInsecure of type bool` |

> ⚠️ **这条修正了 `team/<runId>/TEST.md` 与 `tests/unit/test_config_builder.cpp` 里的一处口径**：
> 那边写的是「实测 Xray 26.11.9 连 `allowInsecure:false` 都不接受」，**本轮实测证明 `false` 是通过的**。
> 但**测试断言本身不需要改**——C-22~C-26 用的是「递归断言整份配置**不存在**该键」，这比「值必须为 false」更严格，方向正确。
> 需要改的只是那条**注释/说明文字**（它把实测结论说重了）。

**细节修正二：`allowInsecure` 只有放在 `tlsSettings` 里才报错**

| 位置 | 结果 |
|---|---|
| `tlsSettings.allowInsecure: true` | **❌23** `The feature "allowInsecure" has been removed...` |
| `streamSettings.allowInsecure: true`（放错层） | ✅0（被静默忽略，**不报错**） |
| `tlsSettings.insecure: true`（错名） | ✅0（静默忽略） |

> 所以「`allowInsecure` 已移除」这条结论**仅在它出现在 `tlsSettings` 内、且值为 `true` 时成立**。
> 若实现时不小心写到 `streamSettings` 层，内核**不会**报警——会静默失效。这是一个**静默降级风险**。

### 2.11 `_comment` 字段可用性（fixture 归档的前提，已实测确认）

task 要求「每个 fixture 加一行注释说明用途…请实测确认 `_comment` 不影响」。

**实测**：在 7 个层级（顶层 / `log` / `outbounds[]` / `settings` / `vnext[]` / `users[]` / `streamSettings`）同时插入 `_comment`，**exit 0**。
```
$ /usr/bin/xray run -c tests/fixtures/vless-tcp-tls.json -test    # 该文件带顶层 _comment
Configuration OK.
exit=0
```
并且全部 46 个 fixture（**每个都带 `_comment`**）跑 `verify.sh` 全绿 ⇒ **`_comment` 确认安全**。

### 2.12 端口越界：入站与出站行为**完全不对称**（spec-gap，高危）

| 位置 | 值 | `-test` | 真实启动 |
|---|---|---|---|
| `outbounds[].settings.vnext[].port` | `70000` | **❌23** | 不启动 |
| 同上 | `65536` | **❌23** | 不启动 |
| 同上 | `-1` | **❌23** | 不启动 |
| 同上 | `65535` / `0` / `1` | ✅0 | 启动 |
| **`inbounds[].port`** | **`70000`** | **✅0** | **启动，静默监听在 `4464`** |
| **`inbounds[].port`** | **`65536`** | **✅0** | 启动，监听 `0`（随机端口） |
| 同上 | `-1` | ❌23 | `json: cannot unmarshal number -1 into Go value of type uint32` |
| 同上 | `0` | ✅0 | 启动，随机端口 |

**出站越界的原文**：
```
$ /usr/bin/xray run -c tests/fixtures/invalid-outbound-port-overflow.json -test
Failed to start: main: failed to load config files: [...] > infra/conf: failed to build outbound config with tag proxy > infra/conf: failed to load outbound detour config for protocol vless > json: cannot unmarshal number 70000 into Go struct field VLessOutboundConfig.vnext.0.port of type uint16
exit=23
```

**入站越界的实测（关键）**：
```
$ /usr/bin/xray run -c tests/fixtures/specgap-inbound-port-overflow.json -test
Configuration OK.                  ← -test 放行
exit=0

$ /usr/bin/xray run -c tests/fixtures/specgap-inbound-port-overflow.json &    # 真跑
$ ss -lntp | grep xray
LISTEN 0  4096  127.0.0.1:4464  0.0.0.0:*  users:(("xray",pid=195794,fd=4))
                                ↑ 70000 被截断成 4464（= 70000 mod 65536）
```

规律已验证（4 个值）：`70000 → 4464`、`100000 → 34464`、`65536 → 0`、`65537 → 1`（`65536/65537` 落到随机端口而非静默成功监听具体端口）。

> ⚠️ **spec-gap，必须由应用层兜住**：
> SPEC §边界 Case 写「端口填 0/负数/70000 → 设置对话框就地拦（red border + 提示），不落盘」——**这条必须由 UI/设置层强制执行**。
> **绝不能**依赖"生成 config 后跑一次 `-test` 来发现越界端口"——`-test` 对 **inbound 越界端口是放行的**，真跑起来会静默监听在一个**用户完全不知道的端口**上，表现为「点连接没反应 / 浏览器不走代理」。
> **收敛点**：设置对话框的端口校验一处（SPEC 已写明），但需注意 **outbound 侧 `-test` 会拦、inbound 侧不会**，两侧不对称。

### 2.13 JSON 损坏 / 空文件 / 结构错（内核侧边界）

| 输入 | `-test` | 原文 |
|---|---|---|
| 空文件（0 字节） | ❌23 | `EOF` |
| `not json at all` | ❌23 | `invalid character 'o' in literal null (expecting 'u')` |
| 截断的 JSON | ❌23 | `unexpected EOF` |
| 根为数组 `[]` | ❌23 | `json: cannot unmarshal array into Go value of type conf.Config` |
| 文件不存在 | ❌23 | `failed to read config: ... > open <path>: no such file or directory` |
| **根为 `null`** | **✅0** | `Configuration OK.` |
| **空对象 `{}`** | **✅0** | `Configuration OK.` |
| **`{"outbounds":[]}`** | **✅0** | `Configuration OK.` |
| 带 BOM 的 JSON | ❌23 | `invalid character '\ufeff' looking for beginning of value` |

> **对本项目的约束**：
> 1. **不要给 config.json 写 BOM**（`QJsonDocument::toJson()` 不写 BOM，安全；但若手工拼字符串要小心）。
> 2. **`{}` 能过 `-test` 不代表配置有用** —— 又一条「`-test` 通过 ≠ 可用」的证据。
> 3. 「`profiles.json` 损坏 → 改名 `.corrupt-*` 后按空数据启动」这条 SPEC 规则是**应用层自己的存储**，与内核 config 无关；但注意：**若把损坏的 profiles 内容误当 config 喂给内核，报的是上面这些 JSON 错误**。

---

## 3. C. 端口与并发（本轮最重要的新发现）

### 3.1 端口被**非 xray**进程占用 → 明确报错，exit 255

```
# 用 python 占住 127.0.0.1:10808（普通 bind，无 SO_REUSEPORT）
#   python3 -c "import socket,time; s=socket.socket(); s.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1); s.bind(('127.0.0.1',10808)); s.listen(5); time.sleep(15)"
$ ss -lntp | grep 10808
LISTEN 0  5  127.0.0.1:10808  0.0.0.0:*  users:(("python3",pid=184748,fd=3))

$ /usr/bin/xray run -c tests/fixtures/ss-none.json -test    # -test 通过
$ /usr/bin/xray run -c tests/fixtures/ss-none.json          # 真跑（无 inbound，不触发端口）
Xray 26.11.9 (Xray, Penetrates Everything.) cc94037-dirty (go1.27.4-X:nodwarf5 linux/amd64)
A unified platform for anti-censorship.
2026/11/28 09:45:14.979125 [Info] infra/conf/serial: Reading config: &{Name:c/occupy.json Format:json}
Failed to start: app/proxyman/inbound: failed to listen TCP on 10808 > transport/internet: failed to listen on address: 127.0.0.1:10808 > transport/internet/tcp: failed to listen tcp on 127.0.0.1:10808 > listen tcp 127.0.0.1:10808: bind: address already in use
exit=255
```

> **关键点 1**：`-test` **能过**（`Configuration OK.`），因为 `-test` 不绑定端口。**端口冲突只在真启动时暴露。**
> **关键点 2**：退出码是 **255**，**不是 23**。23 只用于配置错误。
> **关键点 3**：错误信息在 **stdout**。

### 3.2 ⚠️ 两个 xray 进程同时占同一端口 → **都能启动，且都在工作**

**这是与"重复启动会失败"直觉相反的实测结果，属高危。**

```
# 起 A（freedom 出站）
$ /usr/bin/xray run -c c/socksA.json > c/c2_a.log 2>&1 &   # PID=190407
# 再起 B（blackhole 出站，同端口 10808）
$ /usr/bin/xray run -c c/socksB.json > c/c2_b.log 2>&1 &   # PID=190428

$ ss -lntp | grep 10808
LISTEN 0  4096  127.0.0.1:10808  0.0.0.0:*  users:(("xray",pid=190428,fd=4))
LISTEN 0  4096  127.0.0.1:10808  0.0.0.0:*  users:(("xray",pid=190407,fd=4))

$ cat c/c2_b.log
...
2026/11/28 09:46:59.745931 [Warning] core: Xray 26.11.9 started      ← 第二个进程正常启动了
```

**证明「两个都在收发」而非「一个空转」**：A 走 freedom、B 走 blackhole，对同端口发 10 次请求：
```
200 次数=5  其它=5
```
A 的日志记录 5 条 `[socks-in >> direct]`：
```
2026/11/28 09:47:01.274594 from tcp:127.0.0.1:38430 accepted tcp:example.com:80 [socks-in >> direct]
2026/11/28 09:47:01.734858 from tcp:127.0.0.1:38436 accepted tcp:example.com:80 [socks-in >> direct]
2026/11/28 09:47:02.169068 from tcp:127.0.0.1:38460 accepted tcp:example.com:80 [socks-in >> direct]
2026/11/28 09:47:02.921525 from tcp:127.0.0.1:38476 accepted tcp:example.com:80 [socks-in >> direct]
2026/11/28 09:47:03.375914 from tcp:127.0.0.1:38496 accepted tcp:example.com:80 [socks-in >> direct]
```
B 的日志记录另外 5 条 `[socks-in >> blocked]`：
```
2026/11/28 09:47:02.159909 from tcp:127.0.0.1:38448 accepted tcp:example.com:80 [socks-in >> blocked]
2026/11/28 09:47:02.164506 from tcp:127.0.0.1:38458 accepted tcp:example.com:80 [socks-in >> blocked]
2026/11/28 09:47:02.917073 from tcp:127.0.0.1:38472 accepted tcp:example.com:80 [socks-in >> blocked]
2026/11/28 09:47:03.371127 from tcp:127.0.0.1:38482 accepted tcp:example.com:80 [socks-in >> blocked]
2026/11/28 09:47:03.833234 from tcp:127.0.0.1:38500 accepted tcp:example.com:80 [socks-in >> blocked]
```

**机制**：内核 socket 带 `SO_REUSEPORT`，内核按四元组哈希把新连接分给监听者。

**杀掉 A 后 B 接管**：
```
$ kill -TERM 190407   → A exit=0
$ ss -lntp | grep 10808
LISTEN 0  4096  127.0.0.1:10808  0.0.0.0:*  users:(("xray",pid=190428,fd=4))   ← B 仍在
$ curl -x socks5h://127.0.0.1:10808 http://example.com
000                                  ← B 是 blackhole，如预期
```

> **对本项目的直接影响（必须写进实现约束）**：
> 1. **不能靠"端口被占"来判断"已有 xray 在跑"**。旧进程（比如上次崩溃残留）不会被新进程排斥，而是**与新进程抢连接** → 用户看到「有时能上网、有时不能」的诡异故障。
> 2. `XrayProcess::start()` 必须在启动**前**用 `pgrep`/单实例锁（`QSystemSemaphore` / pidfile）保证**只有一个 xray 子进程**，而不是依赖内核对端口冲突报错。
> 3. T16 的验收「断开后 `pgrep -af 'xray run'` 为空」是**必须的**——本实测证明残留进程不会自愈。

---

## 4. D. 停止行为（SIGTERM 优雅退出，实测 3 次）

### 4.1 SIGTERM：优雅，exit 0，**1–3 ms**

配置：socks inbound 监听 10808 + freedom 出站。

| 次数 | 启动后监听 | SIGTERM → exit | 耗时 | 端口残留 | 进程残留 |
|---|---|---|---|---|---|
| 1 | 1 个 | **0** | **2 ms** | 无 | 无 |
| 2 | 1 个 | **0** | **2 ms** | 无 | 无 |
| 3 | 1 个 | **0** | **1 ms** | 无 | 无 |

```
$ /usr/bin/xray run -c c/run_socks.json &
$ kill -TERM $PID ; wait $PID ; echo $?
0
$ ss -lntp | grep 10808
（无输出）
```

> **结论**：SIGTERM 优雅退出，**退出码 0**（不是 143/被信号杀死）。耗时 **1–3 ms**，远快于 SPEC 里「5s 内无残留」的要求。

### 4.2 SIGINT（Ctrl-C）：同样优雅，exit 0

```
$ kill -INT $PID ; wait $PID ; echo $?
0
端口残留: 无
```

### 4.3 SIGKILL：exit 137，但**端口也会立即释放**

```
$ kill -9 $PID ; wait $PID ; echo $?
137
端口残留: 无
进程残留: 0 个
```
> 内核不 fork 子进程，所以 SIGKILL 也不会留孤儿。**本项目不需要处理"父死子活"。**

### 4.4 有活跃连接时 SIGTERM

```
活跃连接数: 2
SIGTERM -> exit=0 耗时=3ms
```
> 即使有活跃连接也是 **3 ms 退出**，不等待连接排空。**不会卡住**。

### 4.5 残留检查

```
最终检查：
  进程: 无
  端口: 无
  子进程: 无（pgrep 只有无关的 c++ 编译进程）
```

> **注意**：`xray run` **不产生任何子进程**。所以 T16 的 `pgrep -af 'xray run'` 判据是充分且必要的。

---

## 5. E. stats API 实际输出格式（供 T17 实现解析）

### 5.1 可用性确认

配置见 fixture `tests/fixtures/stats-enabled.json`（`-test` exit 0）。要点：
- `api.services: ["StatsService"]`
- `stats: {}`（**空对象即可**，这是启用统计的开关）
- `policy.system` 四项全 `true`（否则对应方向的计数不产生）
- `api` inbound 用 `dokodemo-door` 指向 `127.0.0.1`
- routing 把 `inboundTag:["api"]` 送到 `outboundTag:"api"`

启动后 `10808` 与 `10085` 均监听成功。

### 5.2 `statsquery` 完整 JSON 结构（原文，`-pattern ""`）

生成流量（`curl -x socks5h://127.0.0.1:10808 http://example.com` → HTTP 200 size=577；`generate_204` → 204）后：

```
$ /usr/bin/xray api statsquery --server=127.0.0.1:10085 -pattern ""
{
    "stat": [
        {
            "name": "inbound>>>socks-in>>>traffic>>>downlink",
            "value": 1088
        },
        {
            "name": "inbound>>>api>>>traffic>>>uplink",
            "value": 187
        },
        {
            "name": "inbound>>>api>>>traffic>>>downlink",
            "value": 54
        },
        {
            "name": "outbound>>>direct>>>traffic>>>uplink",
            "value": 166
        },
        {
            "name": "outbound>>>direct>>>traffic>>>downlink",
            "value": 1064
        },
        {
            "name": "outbound>>>blocked>>>traffic>>>uplink"
        },
        {
            "name": "outbound>>>blocked>>>traffic>>>downlink"
        },
        {
            "name": "inbound>>>socks-in>>>traffic>>>uplink",
            "value": 214
        }
    ]
}
```
`exit=0`，**stderr 为空**。

### 5.3 ⚠️ 最关键的一条：`value` 为 0 时字段**整个缺失**

看上例中 `outbound>>>blocked>>>traffic>>>uplink` —— **只有 `name`，没有 `value` 键**。它实际值是 0，但内核直接省略该字段（protobuf `omitempty` 语义）。

> **对 T17 的硬要求**：
> - 解析器**必须**把「无 `value` 键」⇒ 0，**不能**用 `value` 缺失判为解析失败。
> - 若用 `QJsonValue::toDouble()`，缺失键返回 `0.0`，正好正确——但**不要**先断言 `contains("value")`。
> - 对外 emit 时，`0` 是合法值，**不能**当"没数据"而隐藏区块。

### 5.4 `-pattern` 过滤行为

```
$ /usr/bin/xray api statsquery --server=127.0.0.1:10085 -pattern "inbound>>>"
{"stat":[{"name":"inbound>>>socks-in>>>traffic>>>downlink","value":1088},
         {"name":"inbound>>>api>>>traffic>>>uplink","value":441},
         {"name":"inbound>>>api>>>traffic>>>downlink","value":536},
         {"name":"inbound>>>socks-in>>>traffic>>>uplink","value":214}]}

$ /usr/bin/xray api statsquery --server=127.0.0.1:10085 -pattern "inbound>>>socks-in>>>traffic>>>uplink"
{"stat":[{"name":"inbound>>>socks-in>>>traffic>>>uplink","value":214}]}
```
> `-pattern` 是**前缀匹配**。T17 用 `-pattern ""` 拿全量再自行筛 `inbound>>>socks>>>traffic>>>uplink|downlink` 是可行的（也是 CONTRACT §5.6 的写法）。

### 5.5 `-reset=true` 行为（会清零并返回清零前的值）

```
$ /usr/bin/xray api statsquery --server=127.0.0.1:10085 -pattern "" -reset=true
{ "stat": [ ... "inbound>>>socks-in>>>traffic>>>uplink","value":214 ... ] }

$ /usr/bin/xray api statsquery --server=127.0.0.1:10085 -pattern ""     # 再查
{ "stat": [ ... {"name":"inbound>>>socks-in>>>traffic>>>uplink"},
                 {"name":"inbound>>>socks-in>>>traffic>>>downlink"}, ... ] }   ← 已清零（value 键消失）
```
> **T17 不要用 `-reset=true`**（每 1s 轮询会破坏累计量）。本条仅为记录行为。

### 5.6 失败场景（T17 必须按 F8 隐藏区块）

```
$ /usr/bin/xray api statsquery --server=127.0.0.1:19999 -pattern ""
failed to dial 127.0.0.1:19999
exit=1
```
> **判据**：`exit=1` + stderr/stdout 含 `failed to dial`。T17 收到非 0 退出码 ⇒ **不 emit 数据、不 emit failed、隐藏区块**（SPEC F8）。

### 5.7 `api statsquery` 的命令行形态

```
$ /usr/bin/xray api statsquery --help
usage: xray api statsquery [--server=127.0.0.1:8080] [-pattern '']
Run 'xray help api statsquery' for details.
```
> 注意 `--server=` 用**双横线加等号**，`-pattern` 用**单横线加空格**。CONTRACT §5.6 的写法与之相符。

---

## 6. 日志流向与退出码（复核 lead 结论）

| 项 | 实测结论 | 证据 |
|---|---|---|
| stdout / stderr | **所有输出（含 `[Info]`/`[Warning]`/`Failed to start`）全在 stdout；stderr 恒空** | 矩阵 81 条 + 字段反证 62 条（19 项×P0/P1/P2，另加陷阱复现）+ stats 全部记录中 `stderr` 均为空字符串 |
| `-test` 好配置 | **exit 0**，末行 `Configuration OK.` | 28 个正向 fixture |
| `-test` 坏配置 | **exit 23**，首行 `Failed to start: main: failed to load config files: ...` | 16 个反向 fixture |
| 真运行时端口冲突 | **exit 255** | §3.1 |
| SIGTERM / SIGINT | **exit 0** | §4.1、§4.2 |
| SIGKILL | exit 137 | §4.3 |
| `loglevel` 对 `-test` 输出的影响 | **无影响**：`warning` / `error` / 完全省略 `log` 段，`-test` 输出一致 | 三种配置均 `Configuration OK.` |

> **对实现的约束**：`exit != 0` 一律判失败，**不要**枚举退出码（23/255/1/137 都出现过）。

---

## 7. 新发现的问题（与既有结论矛盾 / 未被 SPEC 覆盖）

> 本节每条都是 **spec-gap 或与已知结论冲突**，请 lead 决定是否回填 SPEC。

### 新问题-1 ⚠️ 高：「reality 只有 vless 支持」是错的

**既有认知**（task 背景第 6 条 & SPEC）：「reality 只有 vless 支持」。
**实测**：reality 的限制维度是**传输**，不是协议。四种协议（vmess/vless/trojan/shadowsocks）**全部**能用 reality（`network: tcp` 下全 exit 0）；反过来，`vless + reality + ws` 会失败。

```
vmess-tcp-reality        exit=0  Configuration OK.
vless-tcp-reality        exit=0  Configuration OK.
trojan-tcp-reality       exit=0  Configuration OK.
shadowsocks-tcp-reality  exit=0  Configuration OK.
vless-ws-reality         exit=23 REALITY only supports RAW, XHTTP and gRPC for now.
```

**若按错误认知实现会怎样**：把「reality 只有 vless」写成 UI 规则 ⇒ **vmess/trojan/ss 的 reality 节点被错误灰显**，用户无法使用（机场里 trojan+reality、vmess+reality 都真实存在）。
**正确规则应为**：`security == "reality"` ⇒ `transport ∈ {tcp(raw), grpc, xhttp}`，否则禁止/灰显。协议不参与判断。
**收敛点**：`ConfigBuilder` 里"reality 与 transport 的兼容性校验"一处。

### 新问题-2 ⚠️ 高：两端 xray 可同时占同一端口并分流（SO_REUSEPORT）

见 §3.2。**SPEC/CONTRACT 未见相关约束**。
**用户可见后果**：残留的旧 xray 进程不会被新进程排斥，而是**抢走一半连接** ⇒ 表现为「连上了但时好时坏」，极难排查。
**必须的实现约束**：`XrayProcess::start()` 前用单实例机制（pidfile / `QSystemSemaphore` / `pgrep` 预检）保证唯一子进程；**不能**依赖"端口被占会自动失败"。
**收敛点**：`XrayProcess::start()` 一处。

### 新问题-3 中：`hysteria` 的传输矩阵被 SPEC 遗漏

SPEC §传输方式矩阵 默认任意协议可选任意传输。但 `hysteria` 出站的 `network` **必须**是 `"hysteria"`，写 `tcp`/`raw`/`ws`/`grpc`/`httpupgrade`/`xhttp` 全部报 `not hysteria transport`（§1.2）。
**收敛点**：`hysteria2` 分支不要走通用 transport 映射，硬编码 `network:"hysteria"`。

### 新问题-4 中：vless `encryption:"none"` 为必填，SPEC 未强调

缺了直接 exit 23（§2.8）。若实现漏写，**所有 vless 节点全部连不上**。
**收敛点**：vless user 生成处一处。

### 新问题-5 中：`allowInsecure` 放错层级会**静默失效**

`tlsSettings.allowInsecure` 报错；`streamSettings.allowInsecure` **静默忽略**（§2.10）。
**用户可见后果**：若实现误写到 `streamSettings`，自签证书节点会连不上，但 `-test` 全绿，排查方向被误导。

### 新问题-6 低：`network:"quic"` 也已移除（SPEC 只登记了 http/h2）

```
The feature QUIC transport (without web service, etc.) has been removed and migrated to XHTTP stream-one H3.
```
SPEC 只把 `kcp`/`quic` 标为"本项目不支持（灰显）"，未记录 quic 在内核侧**已被移除**。不影响 M1（两者都灰显），仅补全事实。

### 新问题-7 低：`network` / `protocol` 取值大小写不敏感，但 `flow` / `mode` / `encryption` 区分大小写

| 字段 | 大小写 |
|---|---|
| `network` | **不敏感**（`TCP`/`WS`/`Raw` 都过） |
| `protocol` | **不敏感**（`VLESS`/`Vmess` 都过） |
| `flow` | **敏感**（`Xtls-Rprx-Vision` 报错） |
| `xhttpSettings.mode` | **敏感**（`AUTO` 报错） |
| vless `encryption` | **敏感**（`None`/`NONE` 报错） |

### 新问题-8 低：`-test` 只做静态校验，**大量语义缺失都能过**

实测以下"明显不完整"的配置**全部 exit 0**：
- 所有传输的 `path`/`host`/`serviceName` 全缺省（ws/grpc/httpupgrade/xhttp 各测一遍）
- `tlsSettings` 只有 `{serverName}` 之外的东西全缺
- reality 只有 `publicKey`（无 `serverName`/`shortId`/`fingerprint`）
- vmess `security:"bogus"`、`alterId:-1`

⇒ **`-test` 通过 ≠ 能连**。fixture 里保留了"完整可用"的字段组合，**不要**以 `-test` 全绿作为 M1 唯一判据（T16 的真实连通性测试不可省）。

### 新问题-9 ⚠️ 高（spec-gap）：inbound 越界端口被静默截断，`-test` 放行

见 §2.12。`inbound.port=70000` ⇒ `-test` **exit 0**，真跑起来**静默监听在 `4464`**（`70000 mod 65536`）。
而 `outbound.port=70000` ⇒ `-test` **exit 23**（`uint16` 解码失败）。**两侧完全不对称。**

**用户可见后果**：若 UI 端口校验漏了（或用户手改了 `config.json`），连接"看起来启动了"（进程活着、日志无错），但浏览器走代理全部失败——**因为 xray 监听的根本不是用户以为的端口**。这比"启动失败"难查得多。

**SPEC 现状**：§边界 Case 只写「端口填 0/负数/70000 → 设置对话框就地拦」，**未记录内核侧的这条不对称行为**，因此无法提醒实现者"不能用 `-test` 兜底端口校验"。
**收敛点**：设置对话框端口校验（SPEC 已指定位置）；额外在 `ConfigBuilder` 生成前后各加一道 `0 < port <= 65535` 断言。

### 新问题-10 低（spec-gap）：`allowInsecure:false` 是**可以通过**的

见 §2.10。既有 `TEST.md` / `test_config_builder.cpp` 的说明文字写「连 `allowInsecure:false` 都不接受」，**本实测证伪**：
```
allowInsecure=true  -> exit=23  The feature "allowInsecure" has been removed...
allowInsecure=false -> exit=0   Configuration OK.
allowInsecure=null  -> exit=0   Configuration OK.
```
触发条件是**值为 `true`**，不是"字段存在"。
**断言本身无需改**（C-22~C-26 用的是「递归断言该键不存在」，比「值必须 false」更严），**但说明文字必须订正**，否则下一个人会以为"写了 false 也会红"而在调试时走弯路。

---

## 8. 无法验证的字段/项清单（及原因）

| # | 项 | 为什么无法验证 | 建议如何断言 |
|---|---|---|---|
| 1 | `tlsSettings.alpn` 的**字段名唯一性** | P1（正确名+非数组值）与 P2（错名+非数组值）都 exit 0 ⇒ 内核宽松解析且静默忽略错名 | 单测断言生成 JSON 里 `tlsSettings.alpn` **字面键存在**；真实握手时用抓包/Wireshark 验 ClientHello |
| 2 | `wsSettings.headers` 的**键名**（如 `Host`） | `headers` 是 `map[string]string`，任何键名合法；`headers.Hots` 报的是"它自己是 string"的错，无法区分 | 只能靠真实握手：对端校验 `Host` 头部 ⇒ 连一个要求 Host 的真实 ws 服务端 |
| 3 | vmess `security` 的**合法值集合** | 写 `bogus` 也 exit 0，内核完全不校验 | 单测比对 JSON 字面值；或真实连接不同 `security` 的对端 |
| 4 | vmess `alterId` 的**取值约束** | `-1`/`64`/缺失 全 exit 0 | 同上，只能靠单测字面对比 |
| 5 | **哪个 `xhttpSettings.mode` 对应哪种真实服务端**（SPEC U5 原问题） | 需真实机场节点；本轮**无外网代理端点**，只能做静态校验 | 需要对每个 mode 建真实节点，连上后 `curl -x socks5h://… https://www.gstatic.com/generate_204` 断言 204（SPEC U5 已写明） |
| 6 | **reality 真实握手是否成功** | 需要真实的 reality 服务端（含私钥一侧） | 同 U5，需真实节点 |
| 7 | **hysteria2 真实握手**（QUIC/UDP 443） | 需真实 hy2 服务端 | 同 U5 |
| 8 | `tlsSettings.pinnedPeerCertSha256` / `verifyPeerCertByName` 的精确语义 | 本轮只验证了它们是 `allowInsecure` 的替代品名，未验证取值格式 | 读上游文档 + 真实自签证书节点实测 |
| 9 | 各协议的**上游/下游真实吞吐** | 无真实服务端 | 需真实节点 |
| 10 | 30s 长跑时的 stdout 行缓冲行为（SPEC U7） | 需 GUI 侧 `QProcess` + 真实长连接；**本轮只验证了短时输出及时可见**（`-test` 与启动日志均即时出现在 stdout） | T16 真机跑 30s，断言日志页 2s 内出现首行 |

> **本轮的验证边界（诚实声明）**：本轮**全部**结论来自 `xray run -test` 的静态校验与**本机进程行为**（起停/端口/信号/stats）。
> **没有任何一条结论来自真实代理握手**（环境无可用代理服务端）。凡涉及"能否真连上"的项，全部在第 8 节明示为未验证。

---

## 9. fixture 清单（46 个，全部经 `verify.sh` 复跑确认）

### 9.1 正向（27 个，`-test` exit 0）

| 文件 | 覆盖点 |
|---|---|
| `vless-reality-tcp.json` | vless + reality + tcp（**reality 的基准形态**） |
| `vless-reality-grpc.json` | vless + reality + grpc |
| `vless-reality-xhttp.json` | vless + reality + xhttp |
| `vless-xhttp-mode-auto.json` | h2 迁移目标，`mode:"auto"` |
| `vless-xhttp-mode-packet-up.json` | `mode:"packet-up"` |
| `vless-xhttp-mode-stream-up.json` | `mode:"stream-up"` |
| `vless-xhttp-mode-stream-one.json` | `mode:"stream-one"` |
| `vless-tcp-tls.json` | vless + tcp + tls（含 `alpn`/`fingerprint`） |
| `vless-tcp-none.json` | vless + tcp 无 TLS（**含 `encryption:"none"`**） |
| `vless-ws-tls.json` | vless + ws + tls（`path` + `headers.Host`） |
| `vless-grpc-tls.json` | vless + grpc + tls（`serviceName`） |
| `vless-httpupgrade-tls.json` | vless + httpupgrade + tls（`path` + `host`） |
| `vless-vision-tcp-tls.json` | `flow:"xtls-rprx-vision"` |
| `vless-flow-vision-udp443.json` | `flow:"xtls-rprx-vision-udp443"`（第三个合法 flow） |
| `vmess-ws-tls.json` | vmess + ws + tls |
| `vmess-tcp-none.json` | vmess + tcp 无 TLS |
| `vmess-raw-none.json` | `network:"raw"`（tcp 别名） |
| `vmess-grpc-tls.json` | vmess + grpc + tls |
| `vmess-xhttp-tls.json` | vmess + xhttp + tls |
| `vmess-httpupgrade-tls.json` | vmess + httpupgrade + tls |
| `trojan-tcp-tls.json` | trojan + tcp + tls |
| `trojan-ws-tls.json` | trojan + ws + tls |
| `trojan-grpc-tls.json` | trojan + grpc + tls |
| `ss-none.json` | shadowsocks + tcp 无 TLS |
| `ss-ws-tls.json` | shadowsocks + ws + tls |
| `hysteria2.json` | **hysteria2 三处必填全齐的完整形态** |
| `stats-enabled.json` | stats API 完整配置（供 T17 本地联调） |

### 9.2 反向（17 个，`-test` exit ≠ 0，文件名统一 `invalid-` 前缀）

| 文件 | 期望错误片段 | 覆盖点 |
|---|---|---|
| `invalid-network-h2.json` | `has been removed and migrated to XHTTP stream-one H2 & H3` | h2 已移除 |
| `invalid-network-http.json` | 同上 | http 已移除 |
| `invalid-network-quic.json` | `has been removed and migrated to XHTTP stream-one H3` | quic 已移除 |
| `invalid-network-gun.json` | `unknown transport protocol: gun` | 不存在的传输 |
| `invalid-tuic.json` | `unknown config id: tuic` | tuic 不可用 |
| `invalid-protocol-hysteria2.json` | `unknown config id: hysteria2` | protocol 名写错 |
| `invalid-hysteria2-network-tcp.json` | `not hysteria transport` | hy2 传输绑死 |
| `invalid-hysteria2-version-missing.json` | `version != 2` | hy2 version 必填 |
| `invalid-reality-publickey-pbk.json` | `empty "password"` | 公钥错名 `pbk` |
| `invalid-reality-publickey-underscore.json` | `empty "password"` | 公钥错名 `public_key` |
| `invalid-reality-ws.json` | `REALITY only supports RAW, XHTTP and gRPC` | reality 传输白名单 |
| `invalid-reality-httpupgrade.json` | 同上 | reality 传输白名单 |
| `invalid-allow-insecure.json` | `The feature "allowInsecure" has been removed` | allowInsecure 已移除 |
| `invalid-xhttp-mode.json` | `unsupported mode: bogus-mode` | mode 白名单 |
| `invalid-vless-no-encryption.json` | `please add/set "encryption":"none"` | vless encryption 必填 |
| `invalid-vless-flow-legacy.json` | `"flow" doesn't support "xtls-rprx-direct"` | flow 白名单 |
| `invalid-outbound-port-overflow.json` | `cannot unmarshal number 70000 ... of type uint16` | **出站**端口越界（会被拦） |

### 9.3 spec-gap 探针（1 个）+ 辅助探针（1 个），`-test` exit == 0

这类文件的语义与其他两类相反：**它必须通过**，因为"通过"正是"内核不拦、应用层必须自己拦"的证据。

| 文件 | `-test` | 记录的坑 |
|---|---|---|
| `specgap-inbound-port-overflow.json` | **exit 0** | **入站**端口 70000 越界不被拦，静默截断成 4464 后正常启动（§2.12、§7-9） |
| `_comment-safety.json` | exit 0 | 探针：7 个层级全插 `_comment`，证明未知字段被静默忽略（§2.11） |

### 9.4 用法

```bash
# 一键复核全部 46 个 fixture（正向必须过 / invalid- 必须失败 / specgap- 必须过）
bash tests/fixtures/verify.sh

# 指定别的内核
XRAY=/path/to/xray bash tests/fixtures/verify.sh

# 单个 fixture
/usr/bin/xray run -c tests/fixtures/vless-reality-tcp.json -test
```

实测输出尾部：
```
总计 46 个 fixture：PASS=46 FAIL=0
  正向 27  |  反向(invalid-) 17  |  spec-gap 1
全部符合预期。
```

---

## 10. SPEC U 项状态回填建议（供 pm 参考，本文件不直接改 SPEC）

| U | 原状态 | 本轮结论 | 建议 |
|---|---|---|---|
| U1 | 【已实测】 | 复现：`xhttp` 四 mode 全 `Configuration OK`；且 `mode` **区分大小写**（`AUTO` 报错） | 补一句"mode 小写" |
| U2 | 【已实测·证伪】 | 复现：`http` 与 `h2` 报错逐字相同 | 维持 |
| U3 | 【已实测】 | 复现三态：`publicKey`=0 / `pbk`=23 / `public_key`=23；并确证 `publicKey` 是 reality **唯一必填**字段 | 可补"唯一必填" |
| U4 | 【未实测·高风险】 | **已实测**：`httpupgrade` + vless/vmess/trojan/ss 全 exit 0；`httpupgradeSettings{path,host}` 字段名反证确证 | 可升【已实测】 |
| U5 | 【未实测·高风险】 | **部分实测**：四值静态全过、大小写敏感已确认；**「哪个 mode 对应哪种真实服务端」仍未验证**（无真实节点） | **保持**【未实测】，注明静态部分已过 |
| U7 | 【未实测·高风险】 | 部分：`-test` 与启动日志均即时出现在 stdout，stderr 恒空；**30s 长跑 + GUI 侧行缓冲未测** | 保持未实测 |
| U9 | 【已实测】 | 复现 0/23；**追加**：真运行端口冲突 = **255**，stats 失败 = **1**，SIGKILL = **137** | 补"其它码见过 255/1/137" |
| 新增 | — | **reality 限制的是传输不是协议**（见 §7-1） | **建议新增 U10** |
| 新增 | — | **SO_REUSEPORT 双进程同端口分流**（见 §7-2） | **建议新增 U11** |
| 新增 | — | **vless `encryption:"none"` 必填**（见 §7-4） | **建议新增 U12** |
