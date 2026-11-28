# Xraya 架构说明（docs/ARCHITECTURE.md）

> 读者假设：你会一点 C++，但没读过这个项目的代码。看完这篇应该能回答三个问题 ——
> **代码分几块、数据怎么流动、为什么当初这么选**。
>
> 面向使用者的说明在 [README.md](../README.md)；按症状排障在 [TROUBLESHOOTING.md](TROUBLESHOOTING.md)。

---

## 1. 一句话架构

```
Qt Widgets 界面  ──直连──▶  业务模块（纯函数 + 少量 QObject 状态机）  ──QProcess──▶  xray 内核
      ▲                            │
      └────── 信号/槽回传 ──────────┘
```

**没有服务端、没有数据库、没有插件系统**。整个程序就是：读本地 JSON → 解析链接 → 拼一份 xray 配置 → 起一个子进程 → 在界面上显示状态。

技术栈：**C++23 + Qt 6（Widgets / Network / Test）+ CMake + Ninja**。业务代码编译成一个静态库 `xraya_core`，主程序和测试共用同一份产物（见 §6）。

---

## 2. 模块划分与职责

目录按"职责"分，不按"层"分。每个目录都能一句话说清它管什么。

| 目录 | 职责 | 关键约束 |
|---|---|---|
| `src/core/` | **数据模型 + 状态机**：`Profile`（一个节点）、`Subscription`（一个订阅源）、`Settings`（全局设置）、`ConnectionController`（连接状态机） | 模型字段名 == JSON 键名；不碰网络、不碰 UI |
| `src/parser/` | **把文本变成 `Profile`**：`UriParser`（分发）、`Base64`（解码）、`parse_vmess/vless/trojan/ss/hysteria/unsupported`（各协议）、`XhttpExtra`（xhttp 混淆参数） | 无 IO、无网络、无状态、**永不抛异常** |
| `src/net/` | **订阅管道**：`SubscriptionFetcher`（HTTP 拉取）、`SubscriptionDecoder`（判断 base64/明文并解出正文） | 纯函数式解码器 + 一个 `QObject` 拉取器 |
| `src/store/` | **持久化**：`ProfileStore`（节点 + 订阅的唯一内存模型与落盘通道） | 显式 `save()`；级联删除/孤儿清理/去重/计数都在这一层 |
| `src/support/` | **横切支撑件**：`Paths`（唯一的路径拼装点）、`JsonStore`（原子写 + 0600）、`AppLog`（日志环形缓冲 + 落盘）、`Redact`（脱敏） | 全工程只许有一份实现，任何模块都调它 |
| `src/xray/` | **与内核打交道**：`ConfigBuilder`（`Profile` → `config.json` 的 `QJsonObject`）、`XrayProcess`（子进程生命周期） | `ConfigBuilder` 是纯函数；`XrayProcess` 是唯一能起进程的地方 |
| `src/`（根） | **界面**：`MainWindow`（外壳 + 侧栏 + 页面栈 + 接线）、`MapView`/`MapPane`（地图）、`BottomSheet`（底部抽屉）、`ProfilesPage`（节点页）、`SettingsPage`（设置页）、`SettingsDialog`（遗留对话框）、`Theme`、`WallpaperLayer` | 界面层**不写业务逻辑**：它只发信号、收信号、改文案 |
| `resources/` | `app.qss`（深色主题样式表，1335 行）、`map/world.json`（Natural Earth 110m 陆地轮廓，30KB）、`icons/*.svg`（14 个手写 SVG 图标） | 全部编译进二进制（`qt_add_resources`），运行时不依赖外部文件 |

### 2.1 各模块的"唯一职责"是怎么保证的

这个项目刻意让**每类事情只有一个实现点**，因为用户明确说过"我就只会一点 C++，这个项目我也学不来"—— 代码必须靠结构保证一致性，不能靠人记住约定。

| 这件事 | 唯一实现点 | 违反它会怎样 |
|---|---|---|
| 拼文件路径 | `Paths::*()` | 会出现"改了数据目录但老数据还在旧地方" |
| 写 JSON 到磁盘 | `JsonStore::save()` | 漏掉 fsync 会在断电后留下 0 字节文件 |
| 脱敏 | `Redact::*()` | uuid/密码进日志 = 安全事故 |
| 生成 config.json | `ConfigBuilder::build()` | 同一个内核坑要修两遍 |
| 起/停内核进程 | `XrayProcess` | 两个地方各起一次 → 端口被抢 |
| 判断"内核支不支持这个协议" | `isKernelSupported(Protocol)`（`Profile.h`，inline） | UI、连接、落库三处判断会漂移 |
| 解码 base64 | `Base64::decode()` | 每个协议各写一遍，边界情况各错一次 |

`src/support/Paths.h` 的注释写得很直白：*"任何模块都只许调这里，禁止出现第二个 `QDir::homePath() + "/.local/share/..."`"*。

---

## 3. 数据流：从一条订阅链接到一个跑起来的内核

### 3.1 总览

```
     用户粘贴 https://airport.example/sub?token=xxx
                    │
                    ▼
  ┌─────────────────────────────────────────────────────────┐
  │ ① SubscriptionFetcher            （src/net/）            │
  │    GET，15s 超时，手动跟随重定向（最多 5 跳），2 MiB 上限  │
  │    → 失败时给 XE-SUB-URL-001 / XE-SUB-NET-002 /          │
  │      XE-SUB-SIZE-003 / XE-SUB-EMPTY-005                 │
  └─────────────────────────┬───────────────────────────────┘
                            │ 响应体（QByteArray）
                            ▼
  ┌─────────────────────────────────────────────────────────┐
  │ ② SubscriptionDecoder            （src/net/）            │
  │    ① trim + 换行归一化（\r\n / \r → \n）                  │
  │    ② 整串是合法 base64 且解出内容含 "://" → 用解码结果    │
  │    ③ 否则原文含 "://" → 按明文                           │
  │    ③b 否则是纯注释正文 → 放行（下游报 EMPTY-005）          │
  │    ④ 都不通 → XE-SUB-FMT-004                            │
  └─────────────────────────┬───────────────────────────────┘
                            │ 归一化后的纯文本
                            ▼
  ┌─────────────────────────────────────────────────────────┐
  │ ③ UriParser::parseLines          （src/parser/）         │
  │    逐行：trim → 丢空行 → '#'/'//' 行进元信息解析           │
  │           → 其余行按 scheme 查注册表                      │
  │    parse_vmess / vless / trojan / ss / hysteria         │
  │    → ParsedSubscription{ nodes[], skipped[], meta }     │
  └─────────────────────────┬───────────────────────────────┘
                            │ QVector<Profile>（draft，无 id）
                            ▼
  ┌─────────────────────────────────────────────────────────┐
  │ ④ ProfileStore                   （src/store/）          │
  │    upsertSubscription() → replaceSubscription()         │
  │    → 赋 id / createdAt、批内去重、级联、总量截断到 2000    │
  │    → save()：原子写 profiles.json（0600）                │
  └─────────────────────────┬───────────────────────────────┘
                            │ 用户点了「连接」，选中一个 Profile
                            ▼
  ┌─────────────────────────────────────────────────────────┐
  │ ⑤ ConnectionController::connect  （src/core/）           │
  │    ① 幂等闸门 ② 内核路径 ③ 节点可连性                     │
  │    ④ pickPortPair（从设置值起各试 20 个，避开占用）        │
  │    ⑤ ConfigBuilder::build（含端口三道断言）               │
  │    ⑥ 先备份 config.json → .bak，再原子写新文件            │
  └─────────────────────────┬───────────────────────────────┘
                            │ QJsonObject config
                            ▼
  ┌─────────────────────────────────────────────────────────┐
  │ ⑥ XrayProcess::start             （src/xray/）           │
  │    单实例锁 → 孤儿内核清理 → 校验 corePath                │
  │    → 落盘 runtime/config.json（0600）                    │
  │    → `xray run -c <cfg> -test` 闸门（8s，只认 exitCode）  │
  │    → 真启动 → 记 PID → 10s 内等就绪                       │
  └─────────────────────────┬───────────────────────────────┘
                            │ ready()（进程活着 + socks 端口在听）
                            ▼
              ConnectionController 状态：Connecting → Connected
                            │
                            ▼
                  界面：按钮变叉号 / 灯变绿 / 地图标记变亮
```

### 3.2 反向流：内核日志怎么回到界面

```
xray 子进程 stdout（注意：不是 stderr）
   │  setProcessChannelMode(MergedChannels) + 只连 readyReadStandardOutput
   ▼
XrayProcess::emitOutputLines(text, prefix="[校验] "|"")
   │  按 \n 切，m_partial 缓冲半行，**只 emit 完整行**
   │  每行过 Redact::logLine()
   ▼
signal logLine(QString)
   ▼
ConnectionController::onCoreLog → signal logLine
   ▼
MainWindow::onConnectionLog → appendLog()
   ├─▶ m_logLines（全量原始行，上限 5000）──▶ 日志页（按过滤串渲染子集）
   └─▶ AppLog::instance().log() ──▶ logs/app-YYYYMMDD.log（5 MiB 轮转，留 3 份）
```

**这里有一个很容易踩的坑**：xray 的全部输出走 **stdout**，stderr 恒空（在内核矩阵实测里 81 条配置的 stderr 全是空字符串）。所以正确写法是 `MergedChannels`（把 stderr 也汇进 stdout 通道），然后**只连 stdout**。如果按常规直觉只连 stderr，界面会得到永远空白的日志页 —— 而进程、端口、连接全都"正常"，排查方向会被彻底带偏。

### 3.3 分层依赖方向

允许的依赖（上面的依赖下面的）：

```
       src/*.cpp（界面）
            │
            ▼
   ConnectionController / ProfileStore / SubscriptionFetcher
            │
            ▼
   ConfigBuilder / XrayProcess / UriParser / SubscriptionDecoder
            │
            ▼
   Profile / Settings / Base64 / JsonStore / Paths / Redact / AppLog
```

**没有反向依赖**。特别地：

- `Profile` / `Settings` 只依赖 QtCore，不知道有网络、有 UI
- `ConfigBuilder` 是**纯函数**：输入 `Profile` + 端口，输出 `QJsonObject`，**不写文件、不碰进程**
- `parser` 层不依赖 `net` 层的**网络**部分：`UriParser` 只调 `SubscriptionDecoder::decode()`，而后者是纯函数（只依赖 QtCore），所以不构成"解析层依赖网络层"的倒挂

---

## 4. 关键设计决策（以及当初为什么不选另一条路）

每一条都是"踩过之后写下来的"，不是教科书结论。

### 4.1 为什么 `ProfileStore` 用**显式 `save()`**，而不是每次修改自动落盘

**决策**：修改方法只动内存 + `emit changed()`，由调用方在一批操作结束后调一次 `save()`。

**原因**：刷新一个 500 节点的订阅时，若 `addProfile` 每调一次就写一次盘，就是 500 次"写临时文件 → fsync → rename"。fsync 在 SSD 上也是毫秒级，500 次 ≈ 秒级卡死；更糟的是**中途崩溃会留下"只导入了一半"的文件**。而全量重写 2000 条 JSON 也就毫秒级，一次足够。

**代价**：调用方必须记得调 `save()`，忘了就丢数据。用代码约束弥补：`ProfileStore` 的 `save()` 返回 `bool`，失败时 `emit saveFailed(msg)`，界面层必须处理（`MainWindow::applyImportedProfiles` 里就是显式检查 + 状态栏提示）。

**例外**：`load()` 内部会自己跑一次 `purgeOrphans()`，但 `load()` 本身**不写盘** —— 孤儿清理要等调用方 `save()` 才真正落到磁盘，避免"读一次文件就写一次盘"。

### 4.2 为什么需要**单实例锁**（`QLockFile`），而不是靠"端口冲突检测"

这是本项目最重要的一条实测结论。

**事实**：Linux 上 `SO_REUSEPORT` 允许**两个 xray 进程同时监听同一端口并且都在工作**，内核按四元组哈希把新连接随机分给其中一个 —— 实测 10 次请求 5:5 分配。

**后果**：上次崩溃残留的旧内核不会被新进程排斥，而是**抢走约一半连接**。用户看到的是"有时能上网、有时不能"，而进程、日志、端口**全部正常**。这是最难查的一类 bug。

**所以**：`XrayProcess::start()` 第 ① 步就是 `QLockFile(Paths::lockFile())`，拿不到就 `XE-CONN-BUSY-031` 拒绝；第 ② 步按 `runtime/xray.pid` 精确清理上次残留的内核（先 SIGTERM 等 1s，再 SIGKILL 等 1s）。

**为什么按 PID 文件精确清理、不 `pgrep` 广域扫**：`xray run` 不 fork 任何子进程（实测），所以不存在"父死子活"，按 PID 文件清就够了。广域 `pgrep` 会误杀用户自己开的其它 xray。清理前还会读 `/proc/<pid>/cmdline` 确认它确实是内核（防 pid 被复用后误杀无关进程）。

### 4.3 为什么**不用** `QGraphicsOpacityEffect` 做透明度

**需求**：地图和界面面板要可调透明度（好让用户设置的壁纸透出来）。

**试过的三条路**：

| 方案 | 结果 |
|---|---|
| `QGraphicsOpacityEffect` | ❌ **对 self-paint 控件在 `render()` 下失效，只在 `grab()` 下生效** —— 也就是说截图和实际显示不一致。统一不用。 |
| `QStackedLayout::StackAll` 三层叠放 | ❌ 实测 `grab()` 只拿到最底层，三层几何都对但合成失败 |
| **`QPalette` + QSS `rgba()` + `painter.setOpacity()`** | ✅ 三层都实测有效 |

**最终做法**：透明度走 **`QPalette`**（不参与 QSS 级联，不会被样式表覆盖），壁纸画在**父容器的 `paintEvent`** 上（而不是叠一个独立 QWidget），半透明的子控件天然做 alpha 混合。理由写在 `WallpaperLayer.h`：*"多层兄弟控件叠加时，只要层序/几何有一步没算对，grab() 就只拿到最底层的图"*。

**顺带踩过的两个坑**（都被写进注释防回归）：

- QSS 里 `QWidget#mapPane > QWidget` 这种**通配子选择器**会把浮动卡片刷成透明 —— 改成显式列表（`MapView` / `BottomSheet`）
- 对某个控件调 `setStyleSheet()` 会**屏蔽整棵子树的 `app.qss` 规则** —— 所以透明度不能走控件级 styleSheet

### 4.4 为什么 base64 不用 `QByteArray::fromBase64` 直接解

`src/parser/Base64.h` 自己实现了一个宽容解码器。原因（Qt 6.12.1 实测）：

| 输入 | Qt 的行为 | 危害 |
|---|---|---|
| 长度 `%4 == 2/3`（缺 padding） | 静默补齐，能解 | 无害（但仍然自己补，作为可移植性保险） |
| 长度 `%4 == 1` | 返回空 | 调用方能感知失败，可接受 |
| **含非法字符（`$`、空格等）** | **静默丢字符继续解** | ⚠️ 把一份坏订阅解成"看似成功"的垃圾，再二次解码把节点解坏 |

所以 `Base64::decode()` 必须自己做四件事：字母表归一化（`-`→`+`、`_`→`/`）、去空白、补 padding、**显式校验每个字符都在字母表内**。另外解出的字节必须能按 UTF-8 严格解码且不含 NUL 才算成功。

### 4.5 为什么 `parseLines` 内部做整份解码（而不是留给调用方）

**历史事故**：`MainWindow::onSubscriptionFetched()` 曾经直接 `QString::fromUtf8(body)` 传给 `parseLines`，而当时 `parseLines` 不做整份解码 ⇒ 机场的 base64 订阅被当成"一行非法链接" ⇒ 用户真实订阅的 **120 个节点全部导入失败**，症状是"0 个节点 + 跳过 1 行"，极难归因。

**决策**：把解码下沉到 `UriParser::parseLines()` 内部（方案 A）。理由：调用方原本有**两处**（粘贴导入 + URL 导入），以后还会有"刷新订阅"。解码外置等于每加一个入口就多一次"忘记解码"的机会，而忘记的后果不是报错，是**静默的"0 个节点"**。

**调用方纪律**：`MainWindow` 里现在**只** `QString::fromUtf8(body)` 然后交给 `parseLines`，**不要**再解一次。重复解码对本例无损，但会让错误码分支判断错位。

### 4.6 为什么落盘用 JSON 而不是 `QSettings`

`QSettings` 在 Linux 上是 INI：**不能原子替换、不能带 schemaVersion、损坏时行为不可控**。而 `JsonStore` 已经具备原子写（`QSaveFile` = 临时文件→fsync→rename）、损坏时改名 `.corrupt-<ts>` 留证、权限 0600 的全套能力。

**但有一处历史包袱**：`src/SettingsDialog.cpp`（遗留代码，禁止改动）已经按 `QSettings` 的 `("/Xraya","Xraya")` 读写外观三项（`ui/mapOpacity`、`ui/uiOpacity`、`ui/wallpaperPath`）。所以 `Settings` 类额外提供 `loadFromQSettings()` / `saveToQSettings()` 两个桥接方法，让界面层继续用它的键，`Settings` 仍是唯一的数据权威。

**权威归属（重要，容易搞错）**：

| 数据 | 权威存储 | 镜像 / 回显 |
|---|---|---|
| SOCKS/HTTP 端口、内核路径、定位方式、coreVersion | `Settings` 单例（`~/.config/Xraya/settings.json`） | `SettingsPage` 只读 `Settings` 回显 |
| 地图透明度、界面透明度、壁纸、强调色 | `QSettings`（`SettingsDialog` 与 `SettingsPage` 都认） | `Settings` 里的同名字段只是桥接镜像 |

之前踩过的分裂：`SettingsPage` 只写 `QSettings`，而 `ConnectionController` 只读 `Settings` ⇒ 症状是"设置页显示 2080、实际连的还是 10808"。现在 `MainWindow` 在信号接线里**同时**写两边。

### 4.7 为什么端口校验必须自己做（不能靠 `-test`）

实测结论，两侧**完全不对称**：

| 场景 | `-test` 结果 |
|---|---|
| `outbound.port = 70000` | ✅ 正确报错，exit 23 |
| **`inbound.port = 70000`** | ❌ **exit 0 通过，但真跑时静默监听在 `70000 mod 65536 = 4464`** |

所以 `ConfigBuilder` 有**三道**端口断言：`build()` 入口、`pickLocalPort()` 出口（`base + i > 65535` 立即返回 -1，不回绕）、`build()` 返回值复核（遍历生成结果里所有 `inbounds[].port`）。

### 4.8 为什么"就绪"的判定是"进程活着 + socks 端口在听"，而不是"日志里出现某个词"

- **禁止 grep `"Configuration OK"` 判断 `-test` 成功**：locale 和文案都会变，只有退出码是稳定契约。所以 `-test` 阶段**只认 `exitCode() == 0`**，失败只判 `!= 0`，不枚举具体码值。
- **禁止把 `started` 关键字当唯一就绪判据**：xray 的启动日志格式也可能变。所以同时探测 socks 端口能否 `connect`，**先到者为准**，10 秒超时 → `XE-CORE-START-023`。
- **`ready()` ≠ 能上网**：`{}` 这种空配置都能通过 `-test`。架构上明确把"真实握手（`curl` 走 socks 拿 204）"划在 `XrayProcess` 的能力边界之外 —— 它给的保证只有"本地端口可以接受连接"。

### 4.9 为什么 `ConfigBuilder` 是纯函数、`XrayProcess` 独占进程

- `ConfigBuilder::build()` 不写文件、不起进程，只返回 `QJsonObject`。好处：**可以单独做单元测试**（断言生成的 JSON 字面值），不需要真内核。
- 反过来，那些 `-test` **拦不住**的项必须靠单测钉住（实测 `-test` 放过：`{}`、根为 null、ws/grpc 的 path 全缺、reality 只有 publicKey、vmess `security:"bogus"`、inbound 端口 70000）。这类断言只有纯函数才能做。
- `XrayProcess` 是**唯一**能起进程的地方，它负责把那一堆平台相关的收尾工作（锁、PID 文件、孤儿清理、终止升级 SIGTERM→SIGKILL）收在一处。

### 4.10 为什么协议解析用静态注册表，而不是 `if/switch`

`UriParser.cpp` 里**没有任何具体协议分支**。每个 `parse_xxx.cpp` 末尾一行 `XRAYA_REGISTER_SCHEME("vless", parseVless);` 自注册。

理由：`switch-case` 硬编码时，每加一个协议都要回来改同一个文件（返工主因）；注册表模式下，**新增协议只新增一个 `.cpp`**，而且缺某个 `parse_xxx.cpp` 时该 scheme 自然落到"未注册 → `XE-NODE-PROTO-010`"，其它协议的测试仍然全绿。

双保险：`CMakeLists.txt` 链接 `xraya_core` 时用了 `$<LINK_LIBRARY:WHOLE_ARCHIVE,...>`，强制整库入链 —— 否则静态库的"只抽取被引用的目标文件"行为会把自注册的翻译单元整个丢掉，注册项在运行期凭空消失。

### 4.11 为什么"内核不支持的协议"也要入库显示

用户明确要求"**能看见但禁用**"，所以 `tuic` / `ssr` / `ssh` / `wireguard` 这些节点：

- ✅ 解析成功、`ok=true`、入库、列表可见
- ✅ 行尾标「内核不支持」、置灰、tooltip 给原因
- ✅ 由 `isKernelSupported(protocol)` **派生**可连性（**不单独存 `enabled` 字段**，避免两套真相）
- ❌ 点连接会被 `XE-CONN-NODE-DISABLED-033` 兜底拦截

**唯一例外**：连 `server`/`port` 都缺的空壳行，按 `XE-NODE-FIELD-011` 进 `skipped[]`（这种连"是个节点"都不成立）。

---

## 5. 错误码体系

格式：`XE-<域>-<名>-<序号>`。域有四个：

| 域 | 归属模块 | 例子 |
|---|---|---|
| `XE-SUB-` | 订阅管道（fetcher + decoder） | `XE-SUB-FMT-004` |
| `XE-NODE-` | 解析 / 配置生成（单个节点的问题） | `XE-NODE-PROTO-010` |
| `XE-CORE-` | 内核与本地端口 | `XE-CORE-START-023` |
| `XE-CONN-` | 连接状态机 | `XE-CONN-BUSY-031` |
| `XE-CFG-` | 配置文件落盘 | `XE-CFG-WRITE-050` |

**设计原则**：

1. **码定行为，文案给人**。同一个码的文案可以改，码不变 —— 测试断言码，不文案。
2. **每个码必须有明确的"用户下一步"**。给不出下一步的不叫错误码，叫日志。
3. **`BUSY` 是幂等语义，不是错误**：连接中再点连接不算失败，UI 不该弹大红框。
4. **不允许把失败吞成一句"连接失败"**。`ConnectionController::fail(code, detail)` 是唯一出口，`detail` 必须是可读中文且**不含原始凭据**。

完整清单（含触发条件、用户可见文案、处理动作）见 [TROUBLESHOOTING.md §5](TROUBLESHOOTING.md#5-错误码全表)。代码里的定义点：`src/parser/UriParser.h`（`namespace codes`）、`src/net/SubscriptionFetcher.cpp`、`src/net/SubscriptionDecoder.cpp`、`src/xray/ConfigBuilder.h`、`src/xray/XrayProcess.cpp`、`src/core/ConnectionController.cpp`。

---

## 6. 构建结构

`CMakeLists.txt` 是唯一需要随模块增长而改的文件 —— 但通常**不需要改**。

```
src/**/*.cpp,h  ──GLOB_RECURSE CONFIGURE_DEPENDS──▶  xraya_core (STATIC)
                                                          │
                        ┌─────────────────────────────────┼──────────────────┐
                        ▼                                 ▼                  ▼
                     xraya                           xraya_tests       xraya_gui_tests
              （src/main.cpp）              （tests/unit/*.cpp）   （tests/gui/*.cpp）
                                              QCoreApplication       QApplication
```

几个刻意为之的点：

- **业务代码编成静态库**，主程序和测试共用一份产物。否则两套目标各编一遍全量源码，构建时间翻倍，还容易出"两套目标编译宏不一致"的隐性 bug。
- **`WHOLE_ARCHIVE` 链接**：见 §4.10。
- **`main.cpp` 从静态库里剔除**：否则主程序和测试链接期必然 `multiple definition of main`。
- **所有 `src/` 子目录自动加入 include path**：让 `#include "Redact.h"` 这种扁平写法不必关心文件在哪个子目录，新增模块目录也自动生效。
- **UI 资源挂在可执行文件上**（不是静态库），并且抽成 `xraya_attach_ui_resources(target)` 函数，主程序和 `xraya_gui_tests` 调同一个 —— 否则 GUI 测试验证的是"一个没有样式的窗口"，绿得毫无意义。
- **`mold` / `ccache` 自动探测**：装了就用，没装静默退回，别人的机器不会因此构建失败。
- **`-Wall -Wextra -Wpedantic` 但刻意不加 `-Werror`**：开发期一个未使用参数就断构建，会逼大家关掉警告，得不偿失。零警告靠 review 约束。
- **测试依赖缺口自愈门控**：配置期扫描 `tests/unit/*.cpp` 的 `#include "*.h"`，若有业务头文件还不存在，就把 `xraya_tests` 标为 `EXCLUDE_FROM_ALL` 并暂不注册 ctest —— 保证主程序永远可构建。头文件出现后 ninja 自动重配、目标自动回归。

---

## 7. 测试组织

### 7.1 为什么是**两个**测试目标

| | `xraya_tests` | `xraya_gui_tests` |
|---|---|---|
| 源码 | `tests/unit/**.cpp` | `tests/gui/**.cpp` |
| 应用对象 | `QCoreApplication` | `QApplication` |
| 能构造 `QWidget` | ❌ Qt 直接 abort | ✅ |
| 平台插件 | 不需要 | 必须 `offscreen`（ctest 已注入） |
| 链接 UI 资源 | 不需要 | **必须**（theme + mapdata + icons） |
| 跑什么 | 解析 / 配置生成 / 存储 / 进程生命周期 | 状态灯颜色、地图显隐、搜索计数、定位点只在连接时出现 |
| 入口 | `tests/unit/test_main.cpp` 的 `main` | `QTEST_MAIN` 生成 |

**不能合成一个**：把 `xraya_tests` 改成 `QApplication` 是最省事但最糟的做法 —— 所有纯逻辑单测都会被拖进 GUI 依赖，无头 CI 上任何显示环境问题都会让整条测试线一起红，而这些问题与"解析器对不对"毫无关系。两条线各自独立，失败信号才可归因。

### 7.2 两个测试目标都在测什么

**`xraya_tests`**（`tests/unit/`，24 个用例组，见 `XRAYA_REGISTER_TEST`）：

| 文件 | 覆盖 |
|---|---|
| `test_uri_parser.cpp` | Base64 各种形态、5 种协议解析、fragment 解码、不支持协议、`allowInsecure` 丢弃、订阅元信息、边界（缺 uuid / 缺 pbk / 端口越界 / ss plugin） |
| `test_config_builder.cpp` | **5 种协议各生成一份，跑真实 `xray run -c <f> -test`**；inbound 恒 `127.0.0.1`；**递归**断言整份配置不存在 `allowInsecure` 等键；log 段；凭据只出现在 `outbounds` |
| `test_subscription_decoder.cpp` | base64 / base64url / 缺 padding / 明文 / 纯注释 / 空 / 双重解码防护 / **真实 120 节点订阅集成** / xhttp `extra` |
| `test_profile_store.cpp` | v1→v2 迁移、级联删除、孤儿清理、去重、50 订阅上限、2000 节点截断、显式 save |
| `test_json_store.cpp` | `Paths` 重定向、原子写、0600、损坏文件改名留证 |
| `test_xray_process.cpp` | 内核报错中文映射（9 条分支逐个验）、`-test` 各退出码、单实例锁、孤儿清理 |
| `test_connection_controller.cpp` | 幂等（BUSY）、无内核路径、协议不支持、节点已删、端口不可用 |

用假内核算子（`tests/fixtures/fake_core_*.sh`：`ok` / `bad` / `portbusy` / `die`）覆盖内核行为，不需要真的 xray 也能跑大部分进程用例。

**`xraya_gui_tests`**（`tests/gui/test_gui.cpp`，1 个用例组 `GuiWiringTest`）：资源挂载自检、窗口构造 + `grab()` 像素、状态灯跟随连接态、切页地图显隐、搜索过滤计数、定位点只在连接时出现（未连接时强调色与灰色像素都必须为 0）、点连接不会乐观置位成"已连接"。

**为什么 `offscreen` 够用**（实测，不是推测）：`offscreen` 平台插件实现了完整的光栅绘制路径，`QWidget::grab()` 能把控件渲染进 `QImage` —— 状态灯中心像素、地图标记颜色、整窗颜色种类都取得到真值。它缺的只是"窗口真的显示在物理屏幕上"，而测试不需要那个。

### 7.3 测试的硬约定

- **每条正向断言至少配一条负向断言**：只证明"好输入能过"不够，必须证明"坏输入被挡住"。
- **不许 `QSKIP` 掉本该验证的东西来凑绿**：只有环境缺失（如没有 `xray` 二进制）才允许 skip，且必须在 TEST.md 登记"未验证"。
- **不许把构建成功当运行时成功**：编译通过 ≠ 行为正确，该跑的真实调用（如 `xray -test`）必须真跑。
- **断言行为，不断言实现细节**：例如不断言"Qt 的 `fromBase64` 会失败"，而断言"我们的函数必须成功"。
- **`invokeMethod` 必须断言返回值**：`private:` 区且非槽的函数反射调用返回 `false` 且什么都不做 —— 不检查返回值就会得到"永远绿的空转测试"（历史上真踩过）。
- **测试数据隔离**：`initTestCase()` 用 `Paths::setOverrideRoot(<临时目录>)` + `QSettings::setPath(...)`，全程不碰真实的 `~/.local/share/Xraya`。

### 7.4 自研的极简测试注册表

Qt Test 的 `QTEST_GUILESS_MAIN` / `QTEST_MAIN` 宏会在**每个** `.cpp` 里生成一个 `main()`，两个测试文件就 `multiple definition of main`。所以：

- `tests/unit/test_main.cpp` 提供**唯一** `main`，遍历注册表逐个 `QTest::qExec`
- 每个测试文件末尾一行 `XRAYA_REGISTER_TEST(类名)` 把自己登记进去
- `test_main.cpp` 在**零用例组时返回 2**（fail-closed）—— 保证"测试没跑"绝不被误读成"测试全绿"

**该机制要求测试 `.cpp` 被直接编进可执行文件**（不能先打成静态库），否则静态注册器可能被链接器丢弃，出现"零用例组"的假象。

---

## 8. 想改代码时从哪下手

| 想做什么 | 改哪里 | 注意 |
|---|---|---|
| 加一种协议 | 新建 `src/parser/parse_xxx.cpp` + 末尾一行 `XRAYA_REGISTER_SCHEME`，在 `Protocol` 枚举加值、在 `isKernelSupported` / `protocolDisplayName` 补分支 | 不用改 `CMakeLists.txt`（GLOB 自动收集），不用改 `UriParser.cpp` |
| 加一种传输方式 | `Transport` 枚举 + `transportName()` + `ConfigBuilder` 的 `network` 输出 + `UriParser::detail::mapTransport` | 注意 `ConfigBuilder` 头部列出的 ①~⑩ 硬规则 |
| 改配色 / 样式 | `resources/app.qss`（按 objectName 选），配色常量在 `src/Theme.cpp` | 强调色替换逻辑在 `MainWindow::setAccentColor`，默认基色 `#7A6CFF` |
| 加一个页面 | `MainWindow` 的 `kNavItems` 数组 + `m_pageStack->addWidget()` | `static_assert` 会钉住"navList 项数 == 页面数" |
| 改地图投影 / 绘制 | `src/MapView.cpp` 的 `project()` 和 `paintEvent()` | `kMaxLatitude = 85.0` **不能动**（墨卡托在 ±90° 趋于无穷） |
| 改节点名 → 定位的映射 | `MainWindow::guessLocation()` 里的 `kTable` | 认不出就返回 false（宁可不标，也不乱标） |
| 加一个持久化字段 | `Profile` / `Subscription` / `Settings` 加成员 + `toJson()` / `fromJson()` | **字段名必须等于 JSON 键名**（既有 key 值已冻结，改名 = 用户数据丢失） |
| 加错误码 | 先确定它属于哪个域，再到对应模块的常量区加 | 必须有明确"用户下一步" |

---

## 9. 相关文档

- [README.md](../README.md) —— 给使用者：怎么装、怎么用、支持什么
- [TROUBLESHOOTING.md](TROUBLESHOOTING.md) —— 按症状索引的排障手册
- [tests/README.md](../tests/README.md) —— 测试怎么跑、怎么加用例
- [tests/fixtures/MATRIX.md](../tests/fixtures/MATRIX.md) —— Xray 内核行为实测矩阵（72 格协议×传输×security、退出码全集、SO_REUSEPORT 等结论）
