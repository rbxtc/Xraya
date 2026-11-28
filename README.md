# Xraya — Xray 代理客户端

一个自己写的 Xray 图形客户端：粘贴机场订阅链接、点一下就连上，地图上告诉你节点在哪个国家。

![Xraya 主界面](docs/preview-v6.png)

---

## 这是什么

**一句话**：Xraya 是给"机场订阅党"用的桌面软件 —— 你把机场给的订阅链接粘进去，它帮你把节点列表拉下来、把配置文件生成好、把 `xray` 内核跑起来，然后你在浏览器/系统里指一下代理端口就能上网了。

它替代的是 v2rayN、Clash Verge、Nekoray 这一类软件。区别是它只做 Xray 内核、只做一件事，界面是深色的、地图铺满整块。

**它自己不是代理**。真正的翻墙工作是 `xray` 这个可执行文件干的（下称"内核"），Xraya 只负责：管理节点 → 生成内核配置文件 → 启动/停止内核 → 显示状态和日志。

**给不看代码的人**：本项目全程由 AI 协助编写，你不需要懂 C++ 也能用；只有想自己改界面/加功能时才需要看 [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)。

---

## 能做什么

- **三种订阅格式都认** —— 分享链接列表（`vless://…`）、**Clash / Mihomo YAML**（`proxies:`）、**sing-box JSON**（`outbounds`）。按格式自动识别，不用你选（机场常见的 base64 订阅、明文订阅、整份被 base64 包一层的也认），一次导入一百多个节点没问题（真订阅 120 个节点实测 0 跳过）
- **也可以直接粘贴分享链接** —— `vmess://` `vless://` `trojan://` `ss://` `hy2://` 一行一条，手动加节点
- **一键连接 / 断开** —— 同一个按钮，未连接时显示电源图标（连接），已连接时变成叉号（断开）
- **地图上看节点在哪** —— 选中节点地图会自动飞过去，连接中标记亮色带光晕，**断开后整个标记不画**（不是转灰留在原地）
- **换肤** —— 6 种强调色（紫罗兰/天青/翠绿/琥珀/玫红/石墨）、可调地图透明度与界面透明度、可换自定义壁纸
- **节点分组管理** —— 按订阅分组、搜索过滤、多选删除、右键刷新订阅 / 重命名 / 删整组
- **看得到订阅流量与到期** —— 机场在订阅正文里写 `#subscription-userinfo` 的话，节点页顶部会显示已用流量和到期日
- **日志页** —— 带时间戳、可多关键字过滤（空格分隔 = 全部命中才显示），最多保留 5000 行

---

## 怎么用

### 第一步：准备内核

Xraya **不自带**内核，你得先有一个 `xray` 可执行文件。

**检查是不是已经装了**：

```bash
xray version
```

有输出（形如 `Xray 26.11.9 (...) ...`）就说明装好了，跳到第二步。

**Linux 安装（官方脚本，需要 root）**：

```bash
bash -c "$(curl -L https://github.com/XTLS/Xray-install/raw/main/install-release.sh)" @ install
```

装完的可执行文件在 `/usr/local/bin/xray`。

> ⚠️ **Xraya 会自动探测的路径只有 `/usr/bin/xray`**（启动时若该文件存在就直接用它）。
> 官方脚本装的是 `/usr/local/bin/xray`，**大概率需要你手动指一次**：
> 侧栏「设置」→「连接」→「内核」→ 点「浏览…」→ 选 `/usr/local/bin/xray`。
> 选完下面会显示内核版本，显示出版本号就说明认到了。

**没有 root 也可以用**：从 [Xray-core Releases](https://github.com/XTLS/Xray-core/releases) 下 `Xray-linux-64.zip`，解压出 `xray` 放到任意目录，同样在设置里用「浏览…」指过去。

> **版本要求**：本项目实测用的是 Xray 26.11.9。老版本（26.x 之前）可能不认 `xhttp` 传输和 `hysteria2`，遇到怪问题先升级内核。

### 第二步：导入订阅

1. 点侧栏第二个图标「节点」
2. 点右上角「导入订阅」
3. 粘贴**机场给你的订阅链接**（`http://` 或 `https://` 开头那一长串，通常带 token）
4. 等几秒 —— 状态栏会提示「已导入 N 个节点」，列表里出现按订阅分组的树

**也可以直接粘分享链接**：同一个输入框里粘 `vmess://...` 这类正文（不是网址），软件会走本地解析，存进「手动添加」分组。

**Clash / sing-box 订阅不用你转换**：如果机场给的是 Clash/Mihomo 的 YAML 配置或 sing-box 的 JSON 配置，直接照常粘贴/导入就行，软件会认出来。识别失败时日志里会写明是哪一行的问题（例如 `Clash 配置第 144 行：…`），而不是笼统地报"格式不对"。

关于这两种格式的两条边界（先说清楚，免得你以为节点丢了）：

- Clash 配置里的 `proxy-providers` 是**另一个要再拉一次的订阅列表**，本版本不展开它，只导入 `proxies:` 里的静态节点。日志会提示这一条。
- sing-box 配置里的 `selector` / `direct` / `block` / `dns` 是路由骨架、不是节点，会被忽略且**不计入"跳过"**，所以别被"跳过 0 行"以外的小数字吓到。

**导入时的提示怎么读**：

| 你看到的 | 含义 |
|---|---|
| `已导入 120 个节点` | 成功 |
| `订阅正文为 base64 形态，已解码（120 个节点）` | 机场给的是 base64 格式，已自动解开 |
| `订阅导入完成：N 个节点（M 个内核不支持），跳过 K 行` | 有个别行是坏的，或用了 Xray 不支持的协议 —— 跳过的行不影响其它节点 |
| `订阅内容无法识别 [XE-SUB-FMT-004]` | 拿到的不是订阅内容（多半是机场欠费返回的网页、或链接被截断） |
| `订阅拉取失败` | 网络问题 / 链接过期 / 需要代理才能访问 |
| `订阅数已达上限 50` | 一个软件里最多 50 个订阅，删几个旧的 |
| `节点保存失败（详见日志）` | 磁盘写不进去，去日志页看具体原因 |

### 第三步：连接

1. 在「节点」页点一个节点（点一行就选中了）
2. 点底部抽屉摘要行右侧的「**连接**」按钮（紫色主按钮，图标是电源）
3. 等 1~3 秒：
   - 按钮图标变成叉号 → **连上了**
   - 侧栏底部小圆点变绿 → **连上了**
   - 地图上出现定位点（亮色带光晕）、地图自动飞到节点位置
   - 顶部卡片显示节点名和 `host:port`

**再点一次同一个按钮就是断开**，图标变回电源、圆点变灰、地图上的定位点直接消失。

> **"连上了"到底意味着什么**：意味着**本地代理端口已经能接受连接了**，不代表"这个节点一定上得了网"。
> 节点本身挂了、机场限速、服务端配置错，都可能表现出"连上了但打不开网页" —— 看下面第四步和 [排障手册](docs/TROUBLESHOOTING.md)。

### 第四步：让浏览器走代理

连上之后，Xraya 在本机开了两个代理端口（默认值）：

| 类型 | 地址 |
|---|---|
| SOCKS5 | `127.0.0.1:10808` |
| HTTP | `127.0.0.1:10809` |

> 如果这两个端口被别的软件占了，Xraya 会**自动往后顺延**（最多试 20 个）。
> 实际用了哪个端口，连上之后日志页会写 `[连接] 本地端口：socks=… ，http=…`，以日志为准。
> 想固定端口就去「设置」→「连接」→「本地端口」改（改动**下次连接**才生效）。

**先验证代理本身通不通**（终端里跑）：

```bash
curl -x socks5h://127.0.0.1:10808 -s -o /dev/null -w '%{http_code}\n' https://www.gstatic.com/generate_204
```

返回 `204` 就是通的；返回 `000` 或报连接错误就是不通（去排障手册）。

**然后按平台设置：**

#### Firefox（推荐，最简单）

设置 → 网络设置 → 手动配置代理 → SOCKS 主机填 `127.0.0.1`、端口 `10808`，选 **SOCKS v5**，勾上「使用 SOCKS v5 时代理 DNS 查询」。这是浏览器自己的设置，不用动系统。

#### Chrome / Edge / Chromium

这两个走系统代理设置（见下面 GNOME/KDE）。想单独给 Chrome 设可以用启动参数：

```bash
google-chrome-stable --proxy-server="socks5://127.0.0.1:10808"
```

#### GNOME（Ubuntu / Fedora 桌面等）

设置 → 网络 → 网络代理 → 手动 → SOCKS 主机 `127.0.0.1`、端口 `10808`。

或者命令行：

```bash
gsettings set org.gnome.system.proxy mode 'manual'
gsettings set org.gnome.system.proxy.socks host '127.0.0.1'
gsettings set org.gnome.system.proxy.socks port 10808
```

关掉代理：`gsettings set org.gnome.system.proxy mode 'none'`

#### KDE Plasma

系统设置 → 网络 → 代理 → 手动 → SOCKS 代理 `127.0.0.1` 端口 `10808`。

#### 只给某个终端程序用（最稳，不影响全局）

```bash
export ALL_PROXY=socks5h://127.0.0.1:10808
curl https://ipinfo.io/ip      # 看出口 IP 是不是变成节点 IP 了
```

> **注意 `socks5h` 里的 `h`**：它表示"域名也交给代理解析"。写成 `socks5://` 时域名在本地解析，被墙的域名会解析失败 —— 这是最常见的一个坑。

---

## 支持哪些协议

| 协议 | 能导入 | 能连接 | 备注 |
|---|---|---|---|
| **VLESS** | ✅ | ✅ | 支持 reality、vision flow（`xtls-rprx-vision` / `-udp443`）、xhttp 及其 `extra` 参数 |
| **VMess** | ✅ | ✅ | 老式 `alterId>0` 的节点会按 AEAD（alterId=0）生成 |
| **Trojan** | ✅ | ✅ | 必须走 TLS；链接里没写 tls 或写了 `security=none` 时会自动补上 tls |
| **Shadowsocks** | ✅ | ✅ | 支持 SIP002 格式（含 base64 凭据）；带 `plugin=` 的节点会标注为不支持 |
| **Hysteria2**（`hysteria2://` / `hy2://`） | ✅ | ✅ | 需要 Xray 26.x 以上；内核里叫 `hysteria` + `version: 2`，Xraya 已自动处理 |
| **SOCKS / HTTP** 出站节点 | ✅ | ✅ | 少见，能解析 |
| **TUIC** | ✅ 只显示 | ❌ **连不了** | 内核不支持。节点会入库、列表里可见但置灰，点连接会提示不支持 |
| **SSR / SSH / WireGuard** | ✅ 只显示 | ❌ **连不了** | 同上，只能看见，不能连 |

**传输方式**：`tcp`（含 `raw` 别名）、`ws`、`grpc`、`xhttp`（含旧名 `splithttp`）、`httpupgrade`、`hysteria`（仅 hysteria2）。

**几个 Xraya 会替你处理的兼容问题**（这些不处理内核会直接拒绝启动）：

- 链接里写 `net=h2` 或 `net=http` 的节点 → 自动迁移成 `xhttp`（Xray 26.x 已移除这两种传输）
- 链接里带 `allowInsecure=1` / `insecure=1` / `skip-cert-verify=1` → 识别后**丢弃**（该参数已被内核移除），不会写进配置
- Trojan 链接里没写 tls、或写了 `security=none` → 自动按 tls 生成
- 老式 `alterId>0` 的 vmess → 按 AEAD（`alterId=0`）生成
- REALITY 只允许 `tcp` / `grpc` / `xhttp` 三种传输，链接里 reality + ws 的节点会连不上并给出明确原因

> **关于上面前四条的提示信息**：解析器把每一处自动修正都记成了 warning（例如 `[降级] alterId>0 的老 vmess 节点已按 AEAD(alterId=0) 生成`、`该节点使用了已移除的 allowInsecure 参数，已自动忽略`），
> 但这些 warning **目前只存在于解析结果的数据结构里，界面上不显示、日志里也不打**（见「已知限制」第 11 条）。
> 也就是说：修正是**静默生效**的。如果你怀疑某条节点被改过，请用 [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md) §6.4 的命令直接看生成的 config.json。

---

## 界面怎么用

侧栏四个图标（从上到下）：**地图（主界面）、节点、日志、设置**。底部小圆点是连接状态灯。

### 主界面（地图页）

- **地图**：滚轮缩放（1~8 倍）、按住左键拖动平移、东西方向可以一直滚（经度环绕）
- **顶部浮动卡片**：节点名 + 连接状态 + `host:port`
- **底部抽屉**：折叠态一行是 `当前节点 | 协议 | 当前下载速度 + 小折线图 | 连接按钮`，这是最常看的一档；点摘要行或滚轮可以切换三档高度（收起 / 半开 / 展开），展开后才是协议、地址、传输、内核四行详情
- 标记含义：**亮色带光晕 = 已连接**，**未连接时一个点都不画**（连不上就是不画，不留一个灰点让你以为连上了）

### 节点页

- 顶部搜索框：搜节点名、服务器地址、订阅名都行
- 树形分组：每个订阅一组，鼠标悬停组标题能看到订阅地址（脱敏后）和上次刷新结果
- 「新增」= 粘贴分享链接加节点；「删除」= 删除选中的节点（可 Ctrl/Shift 多选）
- **右键菜单**：节点上右键 → 复制分享链接 / 复制节点地址 / 删除这个节点；订阅组上右键 → 刷新这个订阅 / 重命名订阅 / 删除整组

### 日志页

- 「清空」只清屏幕，不影响磁盘上的日志文件
- 右上角搜索框支持多关键字（空格分隔，**全部命中**才显示），后面 `3/120` 表示"显示 3 行 / 总共 120 行"
- 内核自己吐的日志以 `[校验] ` 开头的是配置校验阶段的输出

### 设置页

![设置页](docs/preview-settings.png)

| 分组 | 项目 | 说明 |
|---|---|---|
| 外观 | 地图透明度 | 0~100%，调到 0 地图完全不显示，壁纸露出来 |
| 外观 | 界面透明度 | 30~100%（最低 30%，再低按钮就看不见了） |
| 外观 | 强调色 | 6 个预设色块：紫罗兰（默认）、天青、翠绿、琥珀、玫红、石墨 |
| 外观 | 壁纸 | 选一张图片铺在窗口最底层；「清除」恢复深色渐变 |
| 连接 | 内核 | 指到 `xray` 可执行文件，下面会显示探测到的版本 |
| 连接 | 本地端口 | SOCKS 与 HTTP 端口，**下次连接生效** |
| 数据 | 定位方式 | 见「已知限制」—— 当前只有第一档真的工作 |
| 数据 | 更新 GeoIP 数据 | **按钮在，功能没做**（点了会明确告诉你"暂未实现"） |
| 关于 | 应用版本 / 内核版本 / 数据目录 | 只读，可选中复制；「打开」直接在文件管理器里打开数据目录 |

快捷键：`Ctrl + ,` 打开设置。

---

## 出问题了怎么办

**第一件事永远是：点侧栏「日志」页，看最后几行。** 大多数问题日志里都有原文。

**日志里的错误码**（方括号里那个 `XE-...`）含义速查：

| 错误码 | 什么意思 | 你该做什么 |
|---|---|---|
| `XE-CORE-NOPATH-020` | 还没设置内核路径 | 设置 → 连接 → 内核 → 浏览 |
| `XE-CORE-MISSING-021` | 内核文件不存在 / 没有执行权限 | 确认路径对、`chmod +x` |
| `XE-CORE-START-023` | 内核启动失败（配置错 / 秒退 / 10 秒没就绪） | 看同一条日志里带出来的内核原文 |
| `XE-CORE-PORT-024` | 本地端口从设定值起连续 20 个都被占用 | 改端口，或关掉占用端口的程序 |
| `XE-CONN-BUSY-031` | 正在连接/已连接时又点了连接 | 等它连完，不用管 |
| `XE-CONN-NODE-GONE-032` | 要连的节点已经被删了 | 重新选一个节点 |
| `XE-CONN-NODE-DISABLED-033` | 这个协议内核不支持（TUIC/SSR/SSH/WireGuard） | 换节点 |
| `XE-CFG-WRITE-050` | 配置文件写不进磁盘 | 检查磁盘空间和 `~/.local/share/Xraya` 权限 |
| `XE-SUB-URL-001` | 订阅链接不是 http/https 开头 | 重新复制链接 |
| `XE-SUB-NET-002` | 拉订阅时网络错误 / 非 2xx / 重定向超过 5 跳 | 检查网络、链接是否过期 |
| `XE-SUB-SIZE-003` | 订阅正文超过 2 MiB | 订阅太大了，找机场要精简版 |
| `XE-SUB-FMT-004` | 拿到的内容既不是 base64 也不是分享链接列表 | 多半是机场返回了网页/报错页，浏览器打开链接看看 |
| `XE-SUB-EMPTY-005` | 订阅内容为空或只有注释 | 机场欠费了，或者这个订阅被清空了 |
| `XE-NODE-PROTO-010` | 该节点的协议/传输内核不支持 | 换节点 |
| `XE-NODE-FIELD-011` | 链接缺必填字段（uuid / 密码 / reality 公钥） | 找机场要正确链接 |
| `XE-NODE-VALUE-012` | 字段取值非法（端口越界、reality 配了 ws、flow 不认识） | 找机场要正确链接 |

**逐症状的详细排查**（带具体命令）看：[docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md)

---

## 从源码构建

> 只在 **Linux** 上验证过（Arch/CachyOS + GCC 16.2.1 + Qt 6.12.1）。macOS / Windows 没测过，理论上 Qt 跨平台，但没做打包。

**依赖**：

- CMake **≥ 3.24**（要用 `$<LINK_LIBRARY:WHOLE_ARCHIVE,...>`）
- C++23 编译器：**GCC ≥ 13** 或 **Clang ≥ 17**（用了 `std::expected`、`std::print`）
- Qt **≥ 6.5**：Core / Gui / Widgets / Network / Test（`qt6-svg` 可选，装了才有图标）
- 可选加速：`mold`（链接器）、`ccache`（编译缓存）—— 装了自动启用，没装不影响

Debian/Ubuntu 装依赖：

```bash
sudo apt install build-essential cmake ninja-build qt6-base-dev libqt6svg6-dev
```

Arch：

```bash
sudo pacman -S base-devel cmake ninja qt6-base qt6-svg
```

**构建**：

```bash
cmake -S . -B build -G Ninja
cmake --build build
./build/xraya
```

**跑测试**：

```bash
ctest --test-dir build --output-on-failure
```

两个测试目标：

| 目标 | 跑什么 | 环境 |
|---|---|---|
| `xraya_tests` | 纯逻辑单测：解析、配置生成、存储、进程生命周期 | 不需要显示器 |
| `xraya_gui_tests` | 窗口行为：状态灯颜色、地图显隐、搜索计数、定位点只在连接时出现 | 强制 `offscreen` 平台 |

只跑某组（调试时）：

```bash
./build/xraya_tests Parser          # 跑所有类名含 Parser 的用例组
QT_QPA_PLATFORM=offscreen ./build/xraya_gui_tests -v1
```

重新核对内核配置 fixture（需要本机有 xray）：

```bash
bash tests/fixtures/verify.sh
```

> 手工跑 GUI 测试**必须**自己带 `QT_QPA_PLATFORM=offscreen`，否则无 `DISPLAY` 时 Qt 会直接 abort（退出码 134）。走 `ctest` 不需要，CMake 已经注入了。

**数据存在哪**：

| 内容 | 路径 |
|---|---|
| 节点 + 订阅 | `~/.local/share/Xraya/profiles.json`（权限 0600） |
| 设置 | `~/.config/Xraya/settings.json` |
| 生成的配置 | `~/.local/share/Xraya/config/config.json`（+ `config.json.bak`） |
| 内核实际使用的配置 | `~/.local/share/Xraya/runtime/config.json` |
| 单实例锁 / 内核 PID | `~/.local/share/Xraya/runtime/xraya.lock`、`xray.pid` |
| 应用日志 | `~/.local/share/Xraya/logs/app-YYYYMMDD.log`（单文件 5 MiB，最多 3 份） |

设置页「关于」→「数据目录」→ 点「打开」可以直接在文件管理器里定位。

---

## 已知限制

诚实列清楚，免得你以为是 bug：

1. **速度格只有"结算值"，没有实时速率。** 抽屉那一格会显示从内核统计 API（`xray api statsquery`）读到的下载速率，但 **Xray 的流量计数器不是实时累加的 —— 一次传输走到结尾才整块结算**。实测（本地 freedom 出站 + 限速下载，不依赖外网）：一份 100 MB 文件限速 2 MB/s 传输，**全程每秒采样一次：第 1 秒增 12 字节，其后连续 43 次采样（第 2~44 秒）增量全是 0**，第 45 秒一次性增加 `100000208` —— 正好是整份文件。同期系统网卡计数显示流量一直在跑。后果是**下载大文件 / 看视频的整段时间里看不到有意义的数字**，直到那一块结算才跳一下。
   我们的处理：**凡是算不出可信速率的时候一律显示 `—`，绝不显示 `0 B/s`** —— 因为在这个数据源下 `0` 的含义是"还不知道"，不是"没有流量"。代价是：真的没流量时你也只会看到 `—`。这是有意的取舍，宁可少一个数字，不要多一个假数字。
   （排查过并排除的替代数据源：`outbound>>>*` 口径同样关闭才结算；`/proc/<pid>/io` 的 `rchar/wchar` 因零拷贝不走 read/write 系统调用，几十 MB 传输只记到几百字节；`statsonline` 一类只给会话数、且要求 per-user 维度；`/proc/net/dev` 的回环接口虽然实时，但没有方向（每个包同时计入 rx 和 tx），而且它量的是**整机**回环流量：实测倍数在 1.0×～2.0× 之间随部署形态变化，同机别的进程还会一起记进去。）
2. **没有延迟测试 / 测速。** `Profile` 里有 `latencyMs` 字段，但没有任何代码去测。
3. **地图定位靠"猜节点名"。** 当前只有一个内置的中英双语城市表（约 20 个城市：东京/大阪/香港/台北/新加坡/首尔/洛杉矶/纽约/西雅图/硅谷/伦敦/法兰克福/阿姆斯特丹/莫斯科/悉尼/巴黎/伊斯坦布尔/孟买…）。节点名里认不出地名的，**地图上就不放标记**（宁可不标也不乱标）。设置里的「离线 GeoIP 库」和「在线 API」两档**只记下选择，没有实现**，所以不管选哪个，实际都是名称匹配。
4. **「更新 GeoIP 数据」按钮未实现**，点了只会在日志里写一句说明。
5. **只在 Linux 上测过。** Arch/CachyOS + Qt 6.12.1 实测；Windows/macOS 未验证，也没做安装包。
6. **`tuic` / `ssr` / `ssh` / `wireguard` 只能显示不能连** —— 这是 Xray 内核的限制，不是本软件的。
7. **"连上了"不等于"能上网"。** 状态只保证本地端口在监听。真实可用性请用第四步的 `curl` 命令验证。
8. **节点名的分组/定位完全照抄订阅原文**，不自动加地区标签（用户明确要求保留原名）。
9. **单实例锁只防"两个 Xraya"**。它是靠 `~/.local/share/Xraya/runtime/xraya.lock` 实现的；如果你绕过它手工再起一个 `xray run`，内核会 SO_REUSEPORT 抢连接（实测两个进程同占一个端口时各分走约一半流量），表现出来是"有时能上网有时不能"。
10. **不支持分流规则（routing）、不支持链式代理、不支持 TUN 模式**。它就是个本地 SOCKS/HTTP 代理，系统级全局代理要你自己设。
11. **导入阶段的 warning 不回显。** 解析器对每处自动修正（`[降级]`、`[修正]`、`allowInsecure 已忽略`、`[回落]` 等）都会记一条 warning，但导入流程**不展示、不打日志** —— 这些提示只存在于内存数据结构里，没有接到界面。
    （对比：`[提示] ...` 这类来自**配置生成阶段**的 warning **会**在点连接时写进日志；只有**解析阶段**的丢了。）
    所以修正是静默生效的；要核对实际结果请按 [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md) §6.4 的命令直接看 `config.json`。

---

## 更多文档

- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) —— 给开发者：模块划分、数据流、关键设计决策
- [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md) —— 按症状索引的排障手册，每条都给具体命令
- [tests/README.md](tests/README.md) —— 测试怎么跑、用例覆盖了什么
- [tests/fixtures/MATRIX.md](tests/fixtures/MATRIX.md) —— Xray 内核行为的实测矩阵（协议×传输×security，46 个 fixture）

### 仓库里的两个非产品目录

这两个目录**不是产品功能**，不会被 `cmake` 编进 `xraya`，普通用户用不到；留着是因为它们能让别人复现我们的验证结论。

- **`tools/`** —— 一次性的验证探针，每个都靠离屏渲染取**真实像素**来判定，而不是靠"看起来没问题"：
  - `ui_contrast_probe.cpp` —— 面板与地图的 WCAG 对比度（"抽屉浮不起来"的算术依据出自它）
  - `accent_guard_probe.cpp` —— 换肤之后有没有旧色残留（`#7A6CFF` 系是否被漏改）
  - `verify_icons.cpp` —— 逐个 SVG 渲染并统计已绘制像素占比与灰度层次

  它们不进构建：要用时单独编（`g++ -std=c++23 $(pkg-config --cflags --libs Qt6Widgets) tools/xxx.cpp -o /tmp/xxx`），路径按脚本自身位置解析，clone 到任何地方都能跑。

- **`scripts/`** —— `xraya-guard.sh` / `xraya-restore.sh`：每 30 秒把工作区快照到一个独立的 git 仓库（`~/.xraya-autosave`，不碰你的主仓库），开发中意外中断时能找回。**给协作用，不是给用户用的功能**，默认路径取脚本所在的仓库根。

---

## 关于本文档

本文档由技术文档员依据**已落盘的源码与实测记录**编写，不是照模板填的。写的时候做了两件事：

**一、所有事实都能反查到出处**

| 内容 | 出处 |
|---|---|
| 所有 `XE-...` 错误码 | 源码里的字符串常量（`src/net/`、`src/parser/UriParser.h`、`src/xray/`、`src/core/`） |
| 所有超时/上限/默认端口 | 源码里的 `static constexpr` |
| 所有文件路径 | `src/support/Paths.cpp` 的函数实现 |
| 内核退出码、`REALITY only supports...`、`not hysteria transport`、SO_REUSEPORT、stderr 恒空 | `tests/fixtures/MATRIX.md` 里的实测记录 |
| 计数器"连接关闭才结算" | 本地 freedom 出站内核 + 限速长连接实测（传输期间 `statsquery` 恒为 12 字节，同期网卡实收 60 MB），不是推断 |
| 「没做」的功能 | 逐条 grep 源码确认（例如 `Settings::latencyMs` 有字段无写入方、GeoIP 两档只存选择不生效） |

**二、命令的依赖做过核查**

本文命令只用 `bash` / `curl` / `jq` / `grep` / `sed` / `tr` / `gawk` / `ss` / `ps` / `pkill` / `df` / `diff` / `getent` / `dmesg` / `xray`。
JSON 解析一律用 `jq`（不依赖 `python3` —— 有些发行版只提供 `python3.X` 而没有 `python3` 软链）。

> ⚠️ **未端到端执行的部分**：编写时没有可用的命令执行环境，所以「每条命令在每台机器上的实际输出」没有被逐一跑过
> （`ss` / `dmesg` / `gsettings` 的输出格式各发行版有差异）。
> 想快速确认文档可信，跑下面三条 —— 它们覆盖了本文档最核心的三个内核结论：
>
> ```bash
> # ① 坏配置 → exit 23，且全部输出在 stdout、stderr 为空
> /usr/bin/xray run -c tests/fixtures/invalid-reality-ws.json -test >/tmp/o.log 2>/tmp/e.log
> echo "exit=$? stdout=$(wc -c </tmp/o.log) stderr=$(wc -c </tmp/e.log)"
> grep -o 'REALITY only supports[^"]*' /tmp/o.log | head -1
>
> # ② spec-gap：inbound 端口 70000 竟然能过 -test（所以必须应用层自己拦）
> /usr/bin/xray run -c tests/fixtures/specgap-inbound-port-overflow.json -test 2>&1 | tail -2
>
> # ③ 46 个 fixture 全套回归
> bash tests/fixtures/verify.sh | tail -6
> ```
