# Xraya 测试说明（tests/README.md）

> 本目录是 **TDD 先行的测试骨架**：测试先于实现落盘。
>
> `CMakeLists.txt` 里保留了**依赖缺口保护**（见 §1.3）：业务头文件缺失时测试目标会自动
> 退出默认构建并暂不注册 ctest，模块补齐后自动恢复 —— 所以"测试暂时不跑"与
> "测试还没写"是两件不同的事，前者会在 configure 输出里明确打印。
>
> 当前有两个测试目标（见 §1.4）：
> - `xraya_tests` —— `QCoreApplication`，纯逻辑单测（解析 / 配置 / store / 进程）
> - `xraya_gui_tests` —— `QApplication`，**窗口行为**回归（状态灯 / 地图显隐 / 搜索 / 标记颜色）

---

## 1. 怎么跑测试

### 1.1 最常用的一条命令

```bash
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

预期看到**两个**用例都 Passed：

```
Test #1: xraya_tests ......... Passed
Test #2: xraya_gui_tests ..... Passed
100% tests passed out of 2
```

（只想跑 GUI 那一半：`ctest --test-dir build -R xraya_gui_tests --output-on-failure`）

### 1.2 只跑某个用例组（调试时用）

测试可执行文件接受一个"类名子串"作为过滤参数：

```bash
./build/xraya_tests Base64DecodeTest     # 只跑 Base64 解码那组
./build/xraya_tests Parser               # 跑所有类名含 Parser 的组
./build/xraya_tests                      # 跑全部
```

### 1.2.1 GUI 测试（`xraya_gui_tests`）

`tests/gui/` 下的用例需要 `QApplication`（要构造 `QWidget`），因此是**独立的可执行目标**，
不能并进 `xraya_tests`（后者是 `QCoreApplication`，见 §1.4）。

```bash
# ctest 方式（推荐）—— CMakeLists 已自动注入 QT_QPA_PLATFORM=offscreen
ctest --test-dir build -R xraya_gui_tests --output-on-failure

# 手工直接跑 —— **必须自己带 offscreen**，否则无头环境下会 abort
QT_QPA_PLATFORM=offscreen ./build/xraya_gui_tests
QT_QPA_PLATFORM=offscreen ./build/xraya_gui_tests -v1          # 看每个用例的 PASS/FAIL
QT_QPA_PLATFORM=offscreen ./build/xraya_gui_tests mapVisibility # 过滤单个用例
```

> ⚠️ **手工跑一定要带 `QT_QPA_PLATFORM=offscreen`**。实测（本机，无 DISPLAY）：
> 不带时 Qt 的 xcb 插件初始化失败，进程直接 `Aborted (core dumped)`（退出码 134），
> 报错发生在任何断言之前，看上去像"测试代码有问题"，实际只是没指定平台插件。
> 通过 ctest 跑不存在这个问题 —— `set_tests_properties` 已经设了环境变量。

### 1.3 ⚠️ 当前阶段（实现尚未落地）的特殊说明

`CMakeLists.txt` 里有一层**依赖缺口保护**：配置阶段会扫描 `tests/unit/*.cpp`，
若其中 `#include` 的业务头文件还不存在，则：

- 打印 `Xraya: 测试依赖 N 个尚不存在的业务头文件…`
- 把 `xraya_tests` 标为 `EXCLUDE_FROM_ALL`（**不拖垮** `cmake --build build`）
- **不注册** ctest 用例（`ctest -N` 显示 `Total Tests: 0`）

这是有意设计：M1 期间主程序必须随时可构建，不能因为测试文件先落盘就全员构建红。
缺的头文件补齐后，`ninja` 会自动重新配置并**自动恢复**测试目标与 ctest 注册，无需手改 CMake。

在缺口未消除时，仍可手动尝试编译测试目标（预期失败，用于确认缺口）：

```bash
cmake --build build --target xraya_tests
```

### 1.4 为什么是**两个**测试目标（`xraya_tests` / `xraya_gui_tests`）

| | `xraya_tests` | `xraya_gui_tests` |
|---|---|---|
| 源码 | `tests/unit/**.cpp` | `tests/gui/**.cpp` |
| 应用对象 | `QCoreApplication` | `QApplication` |
| 能构造 `QWidget` | ❌ 不行（Qt 直接 abort） | ✅ 可以 |
| 平台插件 | 不需要 | 必须 `offscreen`（ctest 自动注入） |
| 跑的内容 | 解析 / 配置生成 / store / 进程管理等纯逻辑 | 窗口构造、状态灯、地图显隐、搜索过滤、标记颜色 |
| 是否链接资源 | 不需要 | **必须**（theme + mapdata + icons） |

**不要把 `xraya_tests` 改成 `QApplication` 来"顺便"测 GUI**：那样所有纯逻辑单测都会被
拖进 GUI 依赖，无头 CI 上任何显示环境问题都会让整条测试线一起红，
而这些问题与"解析器对不对"毫无关系。两条线各自独立，失败信号才可归因。

---

## 2. 目录结构

```
tests/
├── README.md                   ← 本文件
├── data/                       ← 测试数据（fixture），被测试读取
│   ├── sub_plain.txt           5 行明文订阅（vmess/vless+reality/trojan/ss/hysteria2）
│   ├── sub_b64.txt             同上内容的 base64 版（标准字母表、无 padding、长度 %4==0）
│   ├── sub_b64url.txt          同上内容的 base64url 版（+ / 换成 - _）
│   ├── sub_no_padding.txt      2 行订阅的 base64，且**真的缺 padding**（长度 %4==2）
│   └── sub_meta.txt            元信息行 + 注释行 + 空行 + 5 行节点（共 11 行）
├── unit/                       ← 目标 xraya_tests（QCoreApplication，纯逻辑）
│   ├── test_main.cpp           ← 唯一 main：遍历注册表逐个 QTest::qExec，汇总退出码
│   ├── test_registry.h/.cpp    ← 极简注册表（见 §4，为什么不能每个文件自带 main）
│   ├── test_support.h          ← 公共辅助：fixture 路径、xray 探测、递归查 JSON 键
│   ├── test_uri_parser.cpp     ← 第一批：解析契约（45 个用例）
│   └── test_config_builder.cpp ← 第二批：配置生成契约（32 个用例，含参数化行）
└── gui/                        ← 目标 xraya_gui_tests（QApplication，窗口行为）
    ├── test_gui.cpp            ← QTEST_MAIN + 全部 GUI 用例（见 §3.4）
    └── gui_fixtures.h          ← 夹具：造 profiles.json、定义节点总数常量
```

⚠️ **`tests/gui/` 必须从 `xraya_tests` 的源码收集范围里排除**（`CMakeLists.txt` 里
`list(FILTER XRAYA_TEST_SOURCES EXCLUDE REGEX "/tests/gui/")`）。
两边各自带 `main`（`test_main.cpp` 的 vs `QTEST_MAIN` 生成的），同时编进一个目标
必然 `multiple definition of main`。

---

## 3. 测试覆盖了什么

### 3.1 `test_uri_parser.cpp`（45 个用例，7 个用例组）

| 用例组 | 覆盖内容 | 用例数 |
|---|---|---|
| `Base64DecodeTest` | 标准 base64 / 缺 padding / base64url / 明文不误判 / 非法长度 / 非法字符 / `encodeUrlSafe` | 7 |
| `UriParseProtocolTest` | vmess(base64 JSON) / vless+reality(pbk,sid,fp,sni) / trojan / ss(SIP002) / hysteria2 / `hy2://` 别名 / 内核支持矩阵 | 8 |
| `FragmentDecodeTest` | emoji 名原样还原 / `%20` 解码 / 空 fragment 缺省命名 / 超长名截断到 64 | 4 |
| `UnsupportedSchemeTest` | tuic 识别但 `isKernelSupported=false` / 未知协议跳过不崩溃 / 非 URI 行 / 空串 / 单行失败不污染其它行 | 5 |
| `AllowInsecureDowngradeTest` | `allowInsecure=1`、`insecure=1`、大小写变体、`skip-cert-verify`、`verify_cert` 全部丢弃并留逐字 warning；正常链接不误报 | 4 |
| `SubscriptionMetaTest` | `#subscription-userinfo` 流量/到期 / 注释行不入 nodes 也不算 skipped / title 与 update-interval / 数字非法按 0 / `expire=0` 示为不过期 / 键名大小写不敏感 | 6 |
| `ParserBoundaryTest` | 缺 uuid / 缺 pbk / 缺密码 / 端口 70000 / 端口 0 / 自环 `127.0.0.1:10808` / ss plugin / ss 非法 method / 解析器不抛异常 / 混合订阅分流 / 明文与 base64 结果一致 | 11 |

### 3.2 `test_config_builder.cpp`（20 个用例，5 个用例组，含 15 个参数化行）

| 用例组 | 覆盖内容 | 用例数 |
|---|---|---|
| `XrayConfigValidationTest` | **5 种协议各生成一份，跑真实 `xray run -c <f> -test`**；hysteria2 映射成 `protocol:"hysteria"` + 双 `version:2`；vmess `alterId` 恒 0；vless `encryption` 恒 `none`；ss 无 `streamSettings`；tuic 拒绝生成；空 server / 越界端口拒绝生成 | 12（含 5 行参数化） |
| `InboundContractTest` | 5 种协议下 inbounds 恒为 socks+http 且只绑 `127.0.0.1`（负向断言≠`0.0.0.0`）；端口取自 `BuildOptions`；`socksPort=0` 拒绝；`pickLocalPort` 范围 `base..base+19`；`pickPortPair` 两端口不同 | 9（含 5 行参数化） |
| `AllowInsecureAbsenceTest` | **递归**断言整份配置**不存在** `allowInsecure`/`insecure`/`skip-cert-verify`/`pinnedPeerCertSha256` 等键（是"不存在"，不是"设为 false"）；`realitySettings` 键白名单 | 6（含 5 行参数化） |
| `LogConfigTest` | `log.loglevel` 存在且 ∈ {warning, info}；`access == "none"`；默认不生成 `routing`；统计关闭时不生成 `stats`/`policy` | 4 |
| `CredentialPlacementTest` | 凭据只许出现在 `outbounds` 内，`inbounds`/`log` 段不得出现节点密码 | 1 |

### 3.3 为什么这些断言值得信任（均已实测核对）

以下三条是**本机实测结论**，不是照抄文档：

1. **`xray -test` 的输出去向**：校验结果全部写 **stdout**，stderr 为空；成功退出码 `0`，
   失败退出码 `23`。→ 所以断言只认**退出码**，文本仅作诊断，避免把日志格式当成契约。
2. **`allowInsecure` 真的会让 `-test` 失败**（不是"可能"）：
   在 `tlsSettings` 里写 `allowInsecure:true`，Xray 26.11.9 直接报
   `The feature "allowInsecure" has been removed and migrated to "pinnedPeerCertSha256"(pcs)…`，退出码 23。
   → 所以契约要求的是"字段整个不出现"，测试用递归查键来钉住这一点。
3. **reality 的 `publicKey` 必须是合法 32 字节 base64url**：
   随便写 `abc123` 会被内核拒绝（`invalid "password": abc123`）；`shortId` 必须是偶数长度十六进制。
   → 所以 `test_config_builder.cpp` 里用的是 `xray x25519` 生成的真公钥，避免测试因假数据而"永远红且原因不明"。

> 关于 base64 的**一处实测纠偏**：`CONTRACT.md §4.3` 写"Qt 的 `fromBase64` 遇到缺 padding 会静默失败"。
> 实测（Qt 6.12.1）**并非如此**：长度 `%4==2/3` 时 Qt 会静默补齐；真正失败的是 `%4==1` 与含非法字符的输入。
> 因此测试不写"Qt 会失败"这种伪前提，只断言契约行为本身
> （无论带不带 padding，`Base64::decode` 都必须成功）——断言行为，不断言实现细节。
> 仍建议实现者自己补 padding：这是可移植性保险，且 `Base64.h` 是唯一入口，改一处即可。

### 3.4 `gui/test_gui.cpp`（11 个用例 + init/cleanup，1 个用例组 `GuiWiringTest`）

这个目标存在的**唯一理由**：`tests/unit/` 用 `QCoreApplication`，创建不出 `QWidget`。
所以"状态灯是不是真的绿了""切页后地图有没有淡出""断开后定位点是不是真的不画了"
这类断言过去只能写进 `temp/verify_wiring.cpp` 手工跑 —— **不在 ctest 里，等于没有自动回归**。

| 用例 | 覆盖内容 | 断言类型 |
|---|---|---|
| `resourcesAreMounted` | `:/theme/app.qss`（含 `QLabel#statusDot` 与绿灯色 `#3DDC97`）、`:/map/world.json`（含 `points`）、6 个 `:/icons/*.svg` 非 null、`qApp->styleSheet()` 非空 | 前提自检 |
| `mainWindowConstructsShowsAndGrabs` | 能构造 / `isVisible()` / `grab()` 非空且尺寸 = 1280×800；整窗颜色种类 > 32（证明真的渲染了）；陆地色 `#444E61` 像素 > 500（证明地图数据画上了） | 构造 + 像素 |
| `statusDotFollowsConnectionState` | `Connected` → `running=true` + `statusText=已连接` + 灯中心像素 ≈ `#3DDC97`；`Disconnected` → `running=false` + `已停止` + 灯中心 ≈ `#24262E`；负向：断开后不得仍是绿 | 属性 + 像素 |
| `mapVisibilityFollowsPageSwitch` | `navList.setCurrentRow(0)` → `MapPane::isMapVisible()==true`；1/2/3 → `false`；切回 0 → 恢复 `true` | 状态 |
| `profileSearchFiltersAndUpdatesCount` | `8/8` → 搜「香港」`4/8` 且列表 4 行 → 无命中 `0/8` → 清空恢复 `8/8`；另加按 server 搜（`hk1.example.com` → 1 行） | 状态 |
| `drawerOnlyOnMainPage` | 抽屉的祖先链上 `MapPane` 必须是 `pageStack` 的页 0；页 1/2/3 的子树里找不到 `BottomSheet`；逐页切换看 `isVisible()`；`sheet->x()` 必须等于侧栏让位量 | 结构 + 可见性 |
| `drawerHeaderShowsNodeProtocolAndSpeed` | 折叠态三格 `#sheetSummary` / `#sheetProtocol` / `#sheetSpeed` 都存在且 y 中心在同一行（横向顺序 节点 → 协议 → 速度）；无真实速率数据时速度格必须是 `—`，**不许**伪造 `0 B/s` 或曲线 | 布局 + 文案 |
| `mapMarkerOnlyAppearsWhenConnected` | `setAccentColor("#5A9DF5")` 后 `map->accentColor()` 同步（F7 换色灌到自绘控件）；**未连接时强调色与灰色像素都必须为 0**（用户报的"没连接却有个定位点"）；`Connected` → 强调色像素 > 0；`Disconnected` / `Failed` → 又回到 0 | 像素 |
| `startClickDoesNotOptimisticallyReportConnected` | 点「连接」**返回那一刻**（不跑事件循环）文案必须是 `连接中…`、**不是** `已连接`，且 `running=false`；无 `/usr/bin/xray` 时 `QSKIP` | 状态（防乐观置位） |
| `sheetDetailRowsFollowSelection` | 概览四行 `#infoValue`（协议 / 地址 / 传输 / 内核）在选中节点后必须是真实值，地址形如 `host:port`；换一个节点值要跟着换（防"只在第一次生效"）；选中前不得停留在上一台 | 文案 |
| `removingConnectedNodeConvergesUi` | **SPEC B10**：连接态下让 store 里那个节点消失 → 抽屉摘要退回 `未选择节点`、概览四行退回 `—`、地图定位点撤掉；收尾把夹具写回，避免污染后续用例 | 状态（数据→界面收敛） |

**为什么这些用例真的能跑在 offscreen 下**（实测，不是推测）：
`offscreen` 平台插件实现了完整的光栅绘制路径，`QWidget::grab()` 能把控件渲染进 `QImage`。
所以状态灯中心像素、地图标记颜色、整窗颜色种类都取得到真值 ——
它缺的只是"窗口显示在物理屏幕上"，而测试不需要那个。

**数据隔离**：`initTestCase()` 用 `Paths::setOverrideRoot(<临时目录>)` +
`QSettings::setPath(..., <临时目录>)`，全程不碰 `~/.local/share/Xraya` 与 `~/.config/Xraya`。
实测确认跑完测试后两个真实目录的 mtime 不变。

> ⚠️ **一处历史坑（已在本目标中规避）**：`temp/verify_wiring.cpp` 里那句
> `QMetaObject::invokeMethod(&w, "showPage", ...)` 其实**一直是失败的**——
> `MainWindow::showPage()` 声明在 `private:` 区且**不是槽**，反射调用返回 `false`。
> 那份程序没检查返回值，而窗口本来就停在第 0 页，所以"看起来通过了"。
> 同样 `setRunningState(bool)` 也是 private 非槽，反射同样返回 `false`。
> 本目标因此改走两条**真实可反射**的路径：
> `onConnectionStateChanged(int)`（`private slots:` 区，反射可达）与
> `navList->setCurrentRow(n)`（用户真实点击路径 → `onNavChanged` → `showPage`）。
> 并在每次 `invokeMethod` 上**断言了返回值**，避免同样的"空转通过"再次发生。

---

## 4. 为什么有 `test_registry` 这套自研小机制

构建契约要求"**一个** `xraya_tests` 可执行文件跑完全部单测"，
但 Qt Test 的 `QTEST_GUILESS_MAIN` / `QTEST_MAIN` 宏会在每个 `.cpp` 里生成一个 `main()`，
两个文件就 `multiple definition of main`。

所以：

- `test_main.cpp` 提供**唯一** `main`，遍历注册表逐个 `QTest::qExec`；
- 每个测试文件末尾用 `XRAYA_REGISTER_TEST(类名)` 把自己登记进注册表。

⚠️ **该机制要求测试 `.cpp` 被直接编进可执行文件**（不能先打成静态库），
否则静态注册器可能被链接器丢弃，出现"零用例组"的假象。
当前 `CMakeLists.txt` 正是直接编入，且 `test_main.cpp` 在**零用例组时会返回 2**（fail-closed），
保证"测试没跑"绝不会被误读成"测试全绿"。

---

## 5. 实现者必须先提供哪些头文件 / 类

测试**只 include 头文件名**，接口以 `team/<run>/CONTRACT.md` 为唯一权威。
下列头文件缺失时，测试无法编译（当前即此状态）：

| 头文件 | 必须提供的符号 | 契约位置 |
|---|---|---|
| `src/core/Profile.h` | `enum class Protocol{Vmess,Vless,Trojan,Shadowsocks,Hysteria2,Socks,Http,Tuic,Unsupported}`；`enum class Transport{Tcp,Ws,Grpc,Xhttp,HttpUpgrade,Hysteria}`；`enum class Security{None,Tls,Reality}`；`struct Profile`（字段名=JSON 键名，**无 `allowInsecure`**）；`bool isKernelSupported(Protocol)`；`QString protocolDisplayName(Protocol)` | §3.1 |
| `src/parser/UriParser.h` | `namespace UriParser`：`struct ParseError{code,field,detail}`、`struct ParseOutcome{ok,profile,error,warnings}`、`parse(const QString&)`、`struct LineResult{lineNo,outcome,maskedHead}`、`struct ParsedSubscription{nodes,skipped,meta}`、`parseLines(const QString&)`、`isSupportedScheme(QString)`、`unsupportedReason(QString)`；以及 `struct SubscriptionMeta{hasUserInfo,upload,download,total,expire,title,updateIntervalHours}` | §4.1、§4.9 |
| `src/xray/ConfigBuilder.h` | `struct BuildOptions{socksPort,httpPort,statsEnabled,apiPort}`、`struct BuildResult{ok,config,errorCode,errorDetail}`、`ConfigBuilder::build(const Profile&, const BuildOptions&)`、`ConfigBuilder::pickLocalPort(int)`、`ConfigBuilder::pickPortPair(int,int,int*,int*,QString*)` | §5.1 |
| `src/parser/Base64.h` | `namespace Base64`：`bool decode(const QString&, QByteArray*)`、`QString encodeUrlSafe(const QByteArray&)` | §4.3 |

> 头文件放哪个子目录由实现者按 CONTRACT 的 `inScope` 决定；
> 因为 `CMakeLists.txt` 把 `src/` 加进了 `target_include_directories`，
> 测试里的 `#include "Profile.h"` 会按文件名在 `src/` 下递归可搜到（需实现者放到 `src/core/` 等子目录时，
> 要么保持文件名唯一，要么在 CMake 里补 `src/core`、`src/parser`、`src/xray` 的 include 路径——
> 后者属于构建基座（T01）的责任范围，**不要**由测试侧去凑路径）。

---

## 6. 新增测试怎么加

1. 在 `tests/unit/` 下新建 `xxx_test.cpp`（**不需要改 `CMakeLists.txt`**，`tests/*.cpp` 是自动收集的）。
2. 按下面骨架写：

```cpp
#include "你的业务头.h"

#include "test_registry.h"
#include "test_support.h"

#include <QtTest>

class MyFeatureTest : public QObject
{
    Q_OBJECT

private slots:
    void positiveCase()
    {
        QCOMPARE(2 + 2, 4);
    }

    void negativeCase()   // 每条正向断言都建议配一条负向
    {
        QVERIFY(!someFunctionWithBadInput());
    }
};

XRAYA_REGISTER_TEST(MyFeatureTest)
#include "xxx_test.moc"     // 文件名必须与 .cpp 一致，且以 .moc 结尾
```

3. 需要新的 fixture 就放 `tests/data/`，用 `XrayaTestSupport::dataFile("xxx.txt")` 取绝对路径
   （不要用相对路径——ctest 的工作目录与手工执行不一定相同）。
4. 需要断言 JSON 里"某键不存在"时，用 `XrayaTestSupport::jsonContainsKey(...)` 做**递归**查找，
   不要只看顶层（`allowInsecure` 这类字段往往藏在 `tlsSettings` 里）。

### 6.1 新增 **GUI** 用例怎么加

`tests/gui/` 也是自动收集的（`CMakeLists.txt` 里 `GLOB_RECURSE tests/gui/*.cpp`），
新增 `.cpp` 同样**不需要改 CMake**。但与 `tests/unit/` 有三点不同：

1. **`QTEST_MAIN` 只能有一个**。当前由 `test_gui.cpp` 提供，所以新用例应当写成
   `GuiWiringTest`（或任何已有测试类）的 `private slots`，加在现有文件里；
   若确实要拆成独立文件，必须把 `QTEST_MAIN(...)` 从旧文件搬走，否则
   `multiple definition of main`。
2. **共享夹具放 `gui_fixtures.h`**（`inline` 函数），不要各文件复制 JSON ——
   "计数 8/8"这类断言依赖节点数，复制两份必然漂移。节点总数用
   `XrayaGuiTest::kFixtureProfileCount`，**不写字面量 8**。
3. **`invokeMethod` 必须断言返回值**。`private:` 区且非槽的函数（例如
   `showPage()`、`setRunningState()`）反射调用会返回 `false` 且什么都不做；
   不检查返回值就会得到"永远绿的空转测试"（`temp/verify_wiring.cpp` 就踩过这个坑）。
   优先用**真实用户路径**（如 `navList->setCurrentRow(n)`）或 `private slots:`
   区的槽（如 `onConnectionStateChanged(int)`）。

GUI 用例骨架：

```cpp
// tests/gui/test_gui.cpp 里追加到已有测试类
void GuiWiringTest::myNewGuiCase()
{
    auto *widget = m_window->findChild<QLineEdit *>(QStringLiteral("profileSearch"));
    QVERIFY2(widget != nullptr, qPrintable(m_dumpAllNames));  // 失败时打出所有 objectName

    widget->setText(QStringLiteral("香港"));
    QApplication::processEvents();          // 让 textChanged 的槽跑完
    // ... 断言
}
```

### 写用例的硬要求（本项目约定）

- **每条正向断言至少配一条负向断言**：只证明"好输入能过"是不够的，必须证明"坏输入被挡住"。
- **不许 `QSKIP` 掉本该验证的东西来凑绿**：环境缺失（如没有 xray 二进制）才允许 skip，且必须在 TEST.md 里登记"未验证"。
- **不许把 lint / 构建成功当运行时成功**：编译通过 ≠ 行为正确，该跑的真实调用（如 `xray -test`）必须真跑。
- **断言行为，不断言实现细节**：例如不要断言"Qt 会失败"，而要断言"我们的函数必须成功"。
- **不要 `#include` 别人的测试文件**：测试之间必须互不依赖，每个文件都能单独编译。
- **GUI 用例不要依赖窗口在屏幕上的位置/尺寸**：只用 `grab()` 出来的像素与控件状态。
  断言像素时留容差（`colorNear(..., 40)`），因为抗锯齿会让中心像素偏离色值几个单位。

---

## 7. 已知的"未验证项"登记方式

凡是因环境缺失而 `QSKIP` 的用例，必须在 run 目录的 `TEST.md` 里登记为"未验证"，
并写清**跳过条件**与**补验方式**。禁止把 SKIP 计入"通过"。

### 7.1 当前 GUI 测试的跳过项

| 用例 | 跳过条件 | 补验方式 |
|---|---|---|
| `startClickDoesNotOptimisticallyReportConnected` | 环境里没有 `/usr/bin/xray`（`QSKIP`） | 装好 xray 后重跑 `ctest -R xraya_gui_tests`；本机已有该二进制，实测此项**通过**而非跳过 |

其余 12 个 GUI 用例**不依赖任何外部环境**（内核 / 网络 / 显示器），因此在 CI 上恒定执行。
