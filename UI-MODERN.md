# UI-MODERN.md — 界面现代化改版规格（去"复古感"）

> 写者：**ui**（UI 设计师）。本文件是**可落地的设计规格**，配套产物：
> - 图标：`resources/icons/*.svg`（12 个，手写，已落盘）
> - 样式：`resources/app.qss`（已按本文件新色板**整体重写**）
> - 代码：`src/MainWindow.cpp`（仅图标相关改动，已落盘）
>
> 约束：**未改** `MapView.cpp` / `BottomSheet.cpp` / `CMakeLists.txt` / `src/core/**` / `src/parser/**` / `src/xray/**`。
> 本文中所有新的自绘代码均为**设计建议**（供 lead 派给有权限的人落地），标注 `［建议代码］`。
> 取证能力声明见 §0。

---

## 0. 取证边界（必须让 lead 知道）

| 项 | 实际结果 | 影响 |
|---|---|---|
| 本会话 shell | **无**。工具集只有 read / write / edit / glob / grep / read_image / web_search / web_fetch / 任务板。 | §6 的 `cmake --build` / `xraya_tests` / offscreen 启动**我跑不了**，由 lead 或 qa 代跑。 |
| SVG 渲染验证 | 已写好验证程序 `tools/verify_icons.cpp` 与运行说明（§2.3），**待有 shell 的角色执行**。 | 图标"非空白"的结论当前为**静态复核**（结构、坐标范围、无外部引用），不是像素实测。 |
| 视觉验收（截图） | **无法**（无 GUI、无 shell） | 依赖 §7 清单由人/qa 执行。 |

> 我不会把静态复核包装成"已实测"。下面凡是没有跑过的，都写明"待验"。

---

## 1. 诊断复核：lead 的 5 条判断，哪些成立

逐条对照代码给出判定与证据。**结论：3 条完全成立、1 条部分成立（需要修正表述）、1 条成立但根因不同；另补充 6 条漏掉的真正"复古感"来源。**

| # | lead 的判断 | 判定 | 证据 / 修正 |
|---|---|---|---|
| 1 | 用字符当图标（`◎` `≡` `▤`，`MainWindow.cpp:48` 有 `const char *glyph`） | ✅ **成立** | `MainWindow.cpp:45-56` 定义 `struct NavItem { const char *glyph; const char *title; }`，`kNavItems` 三个条目是 `"\u25CE"` `"\u2261"` `"\u25A4"`；`buildSidebar()` 第 236 行 `navItem->setText(QString::fromUtf8(item.glyph))`。设置入口同样用字符：第 248 行 `QPushButton(QString::fromUtf8("\u2699"))`。→ **共 4 处字符图标**（lead 说 3 处，漏了齿轮）。 |
| 2 | 配色沉闷，全是深灰无层次 | ✅ **成立，且可量化** | `Theme.cpp:14-25` 的 `Colors`：`#1e2024` / `#24272c` / `#15171a` / `#3f8cf0`。**关键缺陷不是"深"，而是"色相全为 0"**：`#1e2024`→`#24272c` 的 RGB 差值 (6,7,8)，三档表面在屏幕上几乎分不出层次；强调色 `#3f8cf0` 是典型的浏览器默认蓝（Chromium link blue 近似值），这正是"2010 年代 Qt 默认主题"的视觉签名。 |
| 3 | 无圆角/阴影/渐变，`border-radius` 用得少 | ⚠️ **部分成立，表述需修正** | 圆角**并不少**：`app.qss` 里 `border-radius` 出现 15+ 次（5/6/8/10/16px 都有），抽屉还有自绘 16px 圆角（`BottomSheet.cpp:417`）。真正的问题是 **① 圆角尺度混乱**（5/6/8/10/14/16 六种，没有体系）；**② 有圆角但没边框/高光配合**，圆角在纯深灰上根本看不出来；**③ 确实没有渐变**（主按钮 `#primaryButton` 是纯色 `#3f8cf0`，hover 纯色 `#5a9df5`）。→ 应表述为"**圆角无体系、缺少层次工具（渐变/高光/细边框）**"，而不是"没有圆角"。 |
| 4 | 地图纯色（陆地 `#1f262e`、海洋 `#12161c`） | ✅ **成立** | `MapView.cpp:140` `painter.fillRect(rect(), QColor(0x12,0x16,0x1c))`；`:158-159` `setPen(QPen(QColor(0x33,0x3b,0x45), 0.8))` + `setBrush(QColor(0x1f,0x26,0x2e))`。**补充一处更刺眼的**：`:143` 网格 `QPen(QColor(0x1e,0x24,0x2c), 1.0)` —— 网格色与陆地填充色（`0x1f262e`）几乎同亮度，导致"网格线和陆地糊成一片"，这是地图看起来"脏"而不只是"平"的直接原因。 |
| 5 | 无图标资源，0 个 svg/png | ✅ **成立** | `resources/` 原本只有 `app.qss` 与 `map/world.json`；全项目 grep 无 `setIcon(` / `QIcon(` 调用。 |

### 1.1 lead 漏掉的 6 条（同样是"复古感"来源）

| # | 缺陷 | 证据 | 为什么"显旧" |
|---|---|---|---|
| A1 | **字号阶梯只有 3 档且都用默认字体**：11 / 12 / 13px，标题 15 / 18px。全项目**零 `font-family` 设定**（除日志与数值用等宽）。 | `app.qss:11,130,341,351` | 未指定字族的 Qt 应用在 Linux 上落到 DejaVu Sans / Noto Sans，正是"Linux 桌面 2010 年代软件"的辨识特征。现代深色 UI（Linear/Raycast）靠字重与字距拉层次，而非字号。 |
| A2 | **`letter-spacing: 1px` + `text-transform: uppercase` 的"分区标题"**，但中文根本不响应 `text-transform`，`letter-spacing` 在中文小字上反而更糊。 | `app.qss:132-134`（`QLabel#sectionTitle`），且该 objectName **在代码里从未被使用**（grep `setObjectName` 全项目无 `sectionTitle`）。 | 这是一条**死规则**：写了但没人用，纯噪声。 |
| A3 | **两套互相冲突的 `QLabel#statusText` 规则** | `app.qss:121-124`（`#959ba5`）与 `:345-348`（`#7c828c` + `12px`）。后者覆盖前者，实现是"偶然正确"。 | 维护坑，且实际渲染是二次覆盖后的值，不是设计意图。 |
| A4 | **`QLabel#statusDot` vs 代码里的 `m_statusDot`** —— 名字其实一致（`MainWindow.cpp:264` 用的就是 `statusDot`），但 `UI.md §7` 曾建议改名 `sidebarStatusDot`，**该建议未落地**，现在 `app.qss` 里 `#statusDot` 与 `#sidebarStatusDot` **两条规则并存**（`:112-119` 与 `:310-317`），后者永远不命中。 | 见左 | 死规则，改色时容易改错一条。 |
| A5 | **`QListWidget#navList::item` 设了 `font-size: 17px`** 来放大字符图标，同时 `setSizeHint(QSize(48,44))`。一旦换成真图标，17px 字号会顶乱行高。 | `app.qss:297`、`MainWindow.cpp:239` | 换图标时必须同步删掉这条 `font-size`。 |
| A6 | **滚动条 10px、把手纯灰、无内边距**；输入框 focus 只是换边框色，无光晕；按钮 `pressed` 用 `#1a1c1f` 比窗口底色还深，视觉上"塌陷成洞"。 | `app.qss:213-253, 62-69` | 细节组合起来就是"老桌面软件"的手感。 |

> **总结给 lead**：你的 5 条方向都对，**第 3 条需要换表述**（不是"没圆角"，是"圆角无体系 + 缺渐变/高光"），第 1 条实际是 **4 处**不是 3 处。真正的"复古感"里还有 6 条你没列，其中 A1（无字族设定）和 A3/A4（死规则）最值得修。

---

## 2. 图标交付（已落盘）

### 2.1 清单

目录：`resources/icons/`，统一 `24×24 viewBox`、`fill="none"`、`stroke="currentColor"`、`stroke-width="2"`、`stroke-linecap/linejoin="round"`（Lucide/Feather 线条语言，**全部自己画**，未复制任何现成素材）。

| 文件 | 用途 | **代码里实际挂在哪**（已接） |
|---|---|---|
| `map.svg` | 地图（侧栏第 1 项） | `kNavItems[0]` |
| `nodes.svg` | 节点/服务器列表（侧栏第 2 项） | `kNavItems[1]` |
| `log.svg` | 日志/终端（侧栏第 3 项） | `kNavItems[2]` |
| `settings.svg` | 齿轮（侧栏底部设置入口） | `settingsButton`（`#sidebarAction`） |
| `power.svg` | 电源/连接 | 「连接」`#primaryButton`（白色） |
| `close.svg` | 关闭/断开 | 「断开」按钮 |
| `folder.svg` | 选择文件 | 「选择内核…」（`buildOverviewPage`） |
| `refresh.svg` | 刷新订阅 | 「导入订阅…」×2（概览页灰色 + 节点页白色） |
| `plus.svg` | 新增 | 节点页「新增」 |
| `trash.svg` | 删除 | 节点页「删除」（danger 红） |
| `chevron-up.svg` | 抽屉把手方向 | **未接线**（把手当前是自绘横条，见 `BottomSheet.cpp:433-439`）；留作备用 |
| `signal.svg` | 信号塔 | **未接线**，备用 |

设计要点：
- **安全区**：所有几何坐标都落在 `2..22`；叠上 `stroke-width=2`（半宽 1）后最外沿为 `1..23`，不会被 `viewBox` 裁切。唯一例外是 `refresh.svg` 的箭头尖端 `x=21.9` → 最外沿 `22.9`，仍在 24 以内。
- 只用 `path / rect / circle`，**无 `style` 属性、无 `<defs>`、无外部引用、无 `<text>`、无 `transform`** —— 最大兼容 `QSvgRenderer`（SVG Tiny 1.2 子集）。
- **所有数字显式写出**（`M 9 4 L 3 6 ...`，不用 `m6-2` 这类隐式符号）。隐式符号在规范里合法，但不同解析器对"当前点"的容错度不一样，手写图标时这是最常见的"某台机器上图形变形"来源。
- 每段圆弧都是 **≤ 180° 的小弧**，`large-arc=0` 恒定自洽；弦长都 < 直径，保证圆心唯一可解。
- `settings.svg` 用"中心圆 + 8 根辐条"而非真实齿形：在 24px 下齿形会糊成一坨，这是 Raycast/Linear 同款取舍。

### 2.2 ⚠️ 一个必须知道的颜色问题（已用代码规避）

SVG 里写的 `stroke="currentColor"` 在 **`QSvgRenderer` / Qt 的 SVG 图像插件里不会自动跟随 QSS 或 QPalette**，多数情况下解析成**黑色**。深色背景上就是"看不见的图标"。

因此 `MainWindow.cpp` 里**没有**直接 `QIcon(":/icons/x.svg")` 了事，而是走 `makeThemedIcon()`：先把 SVG 渲染成 2x `QPixmap`，再用 `CompositionMode_SourceIn` 无条件染色，并同时输出 1x/2x 两个 `QPixmap` 塞进 `QIcon`。这样**完全不依赖 Qt 对 `currentColor` 的支持程度**，颜色 100% 可控，2x 屏也不糊。

### 2.3 渲染验证程序（**请代跑**，我没有 shell）

验证程序已落盘：`tools/verify_icons.cpp`（在 `tools/` 下，不在 `src/` 里，**不会被主构建收集**，不影响零警告门禁）。

```bash
cd /mnt/data/Xraya
# 单文件临时工程，不进主构建
mkdir -p /tmp/iconverify
cp tools/verify_icons.cpp /tmp/iconverify/main.cpp
cat > /tmp/iconverify/CMakeLists.txt <<'EOF'
cmake_minimum_required(VERSION 3.24)
project(v LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
find_package(Qt6 REQUIRED COMPONENTS Core Gui Svg)
qt_standard_project_setup()
qt_add_executable(v main.cpp)
target_link_libraries(v PRIVATE Qt6::Core Qt6::Gui Qt6::Svg)
EOF
cmake -S /tmp/iconverify -B /tmp/iconverify/build -G Ninja
cmake --build /tmp/iconverify/build
QT_QPA_PLATFORM=offscreen /tmp/iconverify/build/v
```

期望输出（每个图标一行，按文件名排序）：

```
图标目录：resources/icons
SVG 数量：12
  [ OK ] chevron-up.svg  已绘制像素=NNN/576  平均灰度=0  viewBox=24x24
  [ OK ] close.svg       ...
  ...
结果：全部通过，失败 0 个
```

判据：`QSvgRenderer::isValid()==true`（合法 SVG）+ 非透明像素 > 20（不是空白）。若 `平均灰度=0`，正好印证 §2.2 —— 图标是黑的，必须靠 `makeThemedIcon()` 染色。

同名 PNG 会落在 `/tmp/icon-verify/`，可直接贴给 lead 看。

---

## 3. 新配色方案（现代深色，可直接照抄）

设计语言参考：Linear（层级 + 克制强调）、Raycast（半透明玻璃 + 细边框）、Arc（色彩生命力）、Vercel（近黑底 + 高对比文字）。

三条硬规则：
1. **表面色阶用"蓝紫微偏"的中性灰**，不再是 RGB 三通道差值 <10 的纯灰。这样 `surface-0..3` 在屏幕上**能一眼分出层次**。
2. **强调色换成紫罗兰靛 `#7A6CFF`**，彻底脱离"浏览器默认蓝"。它同时具备：深色底上对比度够（对 `#101116` 约 5.6:1），且与语义色（绿/橙/红）在色相环上拉开。
3. **所有面板底板写 `rgba()`**（配合项目已有的 `uiOpacity` 机制），文字/图标**永远实色**（沿用 `app.qss:357-366` 的既有约定）。

### 3.1 表面色阶（从深到浅）

| Token | 十六进制 | 用途 / 使用场景 |
|---|---|---|
| `surface-0` | `#0B0C0F` | 最底层：窗口兜底、日志正文底、输入框底 |
| `surface-1` | `#101116` | 侧栏、抽屉主体、列表容器底 |
| `surface-2` | `#16171C` | 卡片、按钮默认底、工具条、弹出菜单 |
| `surface-3` | `#1D1F26` | hover 态、悬浮面板、列表项 hover、组合框下拉 |
| `surface-4` | `#24262E` | 选中/按下态、滑块槽、次级按钮 hover |

> 相邻档差值 ≈ (5,5,6)→(7,7,10)，亮度单调 +18%/+15%，在 sRGB 深色区肉眼可分。

### 3.2 边框与分隔

> ⚠️ **Qt QSS 与 Web CSS 的关键差异**：`rgba()` 的第 4 个参数在 **Qt 里必须是 0–255 的整数**（或百分比），写 `0.055` 这类 0–1 小数会被解析器截断成 0 = 完全透明。
> 因此下表的"等价写法"一列给出**实际要写进 QSS 的整数值**，小数仅供理解比例。

| Token | 比例 | **QSS 实写值** | 用途 |
|---|---|---|---|
| `border-subtle` | 5.5% | `rgba(255,255,255,14)` | 卡片/抽屉内部分隔、列表容器外框 |
| `border-default` | 10% | `rgba(255,255,255,26)` | 按钮、输入框默认边框 |
| `border-strong` | 16% | `rgba(255,255,255,41)` | hover 边框、聚焦前的强调 |
| `border-accent` | 45% | `rgba(122,108,255,115)` | 输入框 focus、选中卡片 |
| `highlight-top` | 9% | `rgba(255,255,255,23)` | 卡片/抽屉**顶部 1px 高光**（模拟内阴影） |

### 3.3 文字

| Token | 值 | 对比度（对 `surface-1 #101116`） | 用途 |
|---|---|---|---|
| `text-primary` | `#EDEEF2` | ≈ 15.9:1 | 标题、节点名、主按钮文字 |
| `text-secondary` | `#A2A6B2` | ≈ 7.1:1 | 正文、列表项、表单标签 |
| `text-tertiary` | `#727687` | ≈ 3.9:1 | 提示、路径、时间戳（**仅非关键信息**） |
| `text-disabled` | `#4C5060` | ≈ 2.2:1 | 禁用态（`item:disabled`、disabled 按钮） |
| `text-on-accent` | `#FFFFFF` | — | 强调色/渐变按钮上的文字 |

> `text-tertiary` < 4.5:1，**只允许用于非关键辅助信息**；关键文案禁止用它（列入 §7 验收）。

### 3.4 强调色（有生命力）

| Token | 值 | 用途 |
|---|---|---|
| `accent` | `#7A6CFF` | 主强调：选中态、focus 边框、滑块已选区 |
| `accent-hover` | `#8E83FF` | hover 提亮 |
| `accent-active` | `#6555F0` | 按下（比默认更暗 = 内陷感） |
| `accent-grad-from` | `#8B7CFF` | 主按钮渐变起点（上） |
| `accent-grad-to` | `#6A5BF2` | 主按钮渐变终点（下） |
| `accent-soft` | 16% → `rgba(122,108,255,41)` | 选中背景、低透明度底色 |
| `accent-soft-strong` | 26% → `rgba(122,108,255,66)` | 选中项左侧指示条底衬、文本选区 |
| `accent-2` | `#4FC3F7` | 次强调（青）：地图标记、速率数值、渐变辅助色 |

### 3.5 语义色

| Token | 值 | soft 变体（QSS 实写） | 用途 |
|---|---|---|---|
| `success` | `#3DDC97` | `rgba(61,220,151,41)` | 已连接、状态灯 `[running="true"]` |
| `warning` | `#FFB454` | `rgba(255,180,84,41)` | 连接中 / 内核不支持 / 到期提醒 |
| `danger` | `#FF5D6C` | `rgba(255,93,108,41)` | 连接失败、删除按钮、错误日志 |
| `info` | `#7A6CFF` | `rgba(122,108,255,41)` | 一般提示（复用 accent） |

### 3.6 面板底板（**必须 rgba**，配合 `uiOpacity`）

| 面板 | 值 | 说明 |
|---|---|---|
| 侧栏 | `rgba(16, 17, 22, __UI_ALPHA__)` | 运行时由 `MainWindow::applyUiOpacity()` 注入 alpha |
| 抽屉 | `rgba(22, 23, 28, α)`（自绘，见 §5.3 补丁） | 建议换成 `surface-2` 的 RGB(22,23,28)，替代现在的 (26,29,33) |
| 卡片/顶栏 | `rgba(29, 31, 38, 247)` | 静态 rgba，不走滑块 |
| 抽屉内列表 | `rgba(11, 12, 15, 140)` | 在抽屉底上再压一层，形成"凹槽" |

### 3.7 间距 / 圆角 / 字阶 Token

| 类别 | 值 |
|---|---|
| 间距 | `4 / 6 / 8 / 12 / 16 / 24`（只允许这 6 个值） |
| 圆角 | `r-sm=6`（输入框、小按钮）· `r-md=8`（列表项、次级按钮）· `r-lg=10`（主按钮、侧栏项）· `r-xl=12`（卡片、顶栏）· `r-2xl=16`（仅抽屉顶部两角） |
| 字阶 | `11/600 标签`（`letter-spacing: 0.5`）· `12 辅助` · `13/400 正文` · `14/600 小标题` · `18/600 页面标题` |
| 动效 | hover `100ms` · 按下 `80ms` · 抽屉吸附 `200ms OutCubic`（沿用 `BottomSheet.cpp:28-29`） |

---

## 4. QSS 改了什么（`resources/app.qss` 已整体重写）

文件从 489 行 → **约 636 行**，**保留全部既有 objectName 选择器**（除两条死规则，见下），逐项改动：

| 区块 | 改动 |
|---|---|
| 基础 | `QWidget` **新增 `font-family`**（Inter → SF Pro → Segoe UI → Noto Sans CJK SC，修 A1）；文字色 → `#EDEEF2`；`QToolTip` 圆角 8 + `rgba(29,31,38,247)` 底 + 细边框。 |
| 按钮 | 默认底 → `#16171C`、圆角 6（原 5）、`padding 6px 14px`；hover → `#1D1F26` + `border-strong`；**pressed 改为 `#0F1014` + 更弱边框**（不再是"塌成洞"）。**刻意不改 pressed 的 padding**——改了会变 sizeHint、同排按钮互相推挤抖行。 |
| 主按钮 | **渐变** `qlineargradient(上 #8B7CFF → 下 #6A5BF2)` + 1px 内高光边框 `rgba(255,255,255,51)` + hover 提亮、pressed 换纯 `#6555F0`。 |
| 危险按钮 | 默认 `#FF5D6C` 文字 + `rgba(255,93,108,51)` 边框；hover 底 `rgba(255,93,108,36)`。 |
| 侧栏导航 | **删掉 `font-size: 17px`**（A5，换图标后它会顶乱行高）；item 圆角 10、`margin: 3px 8px`、`padding: 8px`；**selected = `rgba(122,108,255,41)` 底 + 左侧 2px 竖条 `#7A6CFF` + 文字 `#FFFFFF`**（`padding-left` 6 补偿边框占位，内容区恒 32px，切换时图标与文字都不抖）；hover = `rgba(255,255,255,14)`。 |
| 侧栏齿轮 | `#sidebarAction` 背景透明、圆角 10；hover `rgba(255,255,255,16)`；pressed `rgba(255,255,255,31)`。 |
| 列表（通用） | 容器底 `rgba(11,12,15,140)`、圆角 8、边框 `rgba(255,255,255,20)`；item 圆角 6、padding `8px 10px`；hover `rgba(255,255,255,14)`；**selected 用淡紫 + 左侧 2px 竖条**（不再用 `#2a3a4f` 这种脏蓝）。 |
| 日志 | 底 `#0B0C0F`、圆角 8、`padding 8px`、`selection` 用 `rgba(122,108,255,66)`；字族不变（等宽是本项目的正确选择）。 |
| 输入框 | 底 `#0B0C0F`、圆角 6；**focus = `rgba(122,108,255,230)` 边框 + 底色微提亮 `#0D0E13`**（QSS 无 box-shadow，双层模拟光晕）。 |
| 滚动条 | **10px → 6px**，把手 `rgba(255,255,255,36)`、hover `61`、pressed 变紫 `rgba(122,108,255,160)`、**完全圆头（radius 3）**、`margin: 2px 1px` 让它离边缘留白。 |
| 状态灯 | **只保留 `#statusDot` 一条规则**——`#sidebarStatusDot` 那条代码从未使用、永远不命中，已作为死规则删除（A4）。`[running="true"]` → `#3DDC97` + `rgba(61,220,151,71)` 边框当光晕。 |
| 分割条 | 2px → 1px，颜色 `rgba(255,255,255,14)`。 |
| 抽屉 | `#bottomSheet` 仍透明（自绘）；摘要行字重/字号微调；抽屉内列表 `rgba(11,12,15,140)`、日志 `rgba(11,12,15,158)`，都不补实。 |
| 滑块 | 槽 4px→ **6px**（更易点）、已选区**渐变**紫、把手 16px 白 + 2px 紫边框，hover 放大到 18px，pressed 变实心 `#7A6CFF`。 |
| 死规则清理 | 删除 `QLabel#sectionTitle`（代码从未使用，A2）；删除与 `#statusText` 重复的第二条规则（A3）；删除 `QFrame#separator`（`#separator` 这个 objectName 代码里也没有）。 |
| `#mapTopCard` 等 5 条 | **新增**（其他成员并发加了顶部浮动信息卡，我按本文件色板统一其配色：底 `rgba(20,22,30,205)`、圆角 12、`[connected]` 用语义绿 `#3DDC97`，原先的 `#4ADE80`/`#6E7382`/圆角 14 已归并到色板）。 |
| `#primaryButton[connected="true"]` | **新增**（单按钮的连接态）：危险态渐变改用 danger 色族 `#FF7C88 → #E5544E`，并补 `:pressed`，否则按下时回落到默认紫，闪一下很跳。 |
| 透明度约定 | **原样保留**「底板 rgba、文字实色」口径，并在文件头写明。 |

**顺手修掉的两处 Qt QSS 陷阱**（都会导致"样式写了但没效果"）：
1. `rgba()` 的 alpha 全部改成 0–255 整数（原稿试写过 `0.55` 这类小数，Qt 会截断成 0）。
2. 不给 `QComboBox::down-arrow` 设 `width:0; height:0`——Qt 的 QSS 不支持 border 三角，那样写会让箭头彻底消失。
3. `font-family` 末尾**不写 `sans-serif`** —— Qt 不认 CSS 通用族名，会当成一个叫 "sans-serif" 的字族去找，属于无效条目。
4. `QListWidget` 加 `alternate-background-color: transparent` —— 代码里 `setAlternatingRowColors(true)` 的隔行色取自 `QPalette::AlternateBase`（`Theme.cpp` 里还是旧值 `#24272c`），不盖掉就会在新配色里浮出两道旧灰条纹。

**保留了全部既有 selector**（未删除任何被代码使用过的 objectName）：`#appHost` / `#mapPane` / `#sheetStack` / `#sheetHeader` / `#sheetActions` / `#profileName` / `#pageTitle` / `#logView` / `#fieldLabel` / `#infoValue` / `#opacitySlider` / `#opacityValue` / `#wallpaperPath` / `#settingsHint` / `#primaryButton` / `#dangerButton` / `#statusDot` / `#statusText` / `#sidebar` / `#navList` / `#sidebarAction` / `#bottomSheet` / `#sheetSummary` / `#sheetSummarySub` / `QComboBox QAbstractItemView`。

---

## 5. 需要 lead 在 `CMakeLists.txt` 加什么（我按约定没改它）

### 5.1 挂载图标资源（**必需，否则图标全部走字符兜底**）

> ✅ **状态更新**：其他成员已经按本节规格把这段加进了 `CMakeLists.txt`（第 188–212 行），
> 且写法和下面一致（`GLOB ... CONFIGURE_DEPENDS` + 逐个设 `QT_RESOURCE_ALIAS` + `PREFIX "/icons"`）。
> **我确认过资源路径是 `:/icons/<文件名>.svg`，与 `MainWindow.cpp` 里的写法一致，无需再改。**
> 下面保留原始规格作为对照。

在 `qt_add_resources(xraya "theme" ...)` 那个块**之后**追加：

```cmake
# 图标资源：resources/icons/*.svg → :/icons/<name>.svg
# 注意：qt_add_resources 不接受"绝对路径且未设 alias"，这里显式设 alias，
#       保证资源路径恒为 :/icons/<文件名>，代码里拼接才稳定。
file(GLOB_RECURSE XRAYA_ICON_FILES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/*.svg
)
if(XRAYA_ICON_FILES)
    foreach(_icon_file IN LISTS XRAYA_ICON_FILES)
        get_filename_component(_icon_name "${_icon_file}" NAME)
        set_property(SOURCE "${_icon_file}" PROPERTY QT_RESOURCE_ALIAS "${_icon_name}")
    endforeach()
    qt_add_resources(xraya "icons"
        PREFIX "/icons"
        FILES ${XRAYA_ICON_FILES}
    )
    message(STATUS "Xraya: 已挂载图标资源 ${XRAYA_ICON_FILES}")
endif()
```

**不需要** `find_package(... COMPONENTS Svg)`、**不需要** `target_link_libraries(... Qt6::Svg)`：
`QIcon(":/icons/x.svg")` 走的是 Qt 的 **SVG imageformats 插件**（本机在 `/usr/lib/qt6/plugins/imageformats/libqsvg.so`），运行时自动加载，无需链接。
（只有直接用 `QSvgRenderer` C++ API 才需要链接 `Qt6::Svg` —— 本方案没用。）

> 可用性已核实：`/usr/lib/cmake/Qt6Svg/Qt6SvgConfig.cmake` 存在，插件 `.so` 存在。

### 5.2 顺带修一行（**必需，否则侧栏仍是旧灰**）

`MainWindow.cpp` 里 `m_panelStyleTemplate` 写死了旧的 `rgba(23, 25, 29, __UI_ALPHA__)`（改动后位于 `applyUiOpacity()` 内，当前约 **第 637 行**），而控件级样式表**优先级高于** `app.qss`，因此我在 `app.qss` 里改的侧栏色会被它盖掉。请把这 4 行改成：

```cpp
        m_panelStyleTemplate =
            QStringLiteral("QWidget#sidebar {"
                           "  background-color: rgba(16, 17, 22, __UI_ALPHA__);"
                           "  border: none;"
                           "  border-right: 1px solid rgba(255, 255, 255, 20);"
                           "}");
```

（这是**非图标部分**的改动，超出我的授权范围，所以只给补丁不动手。）

### 5.3 抽屉底板色（可选，`BottomSheet.cpp:427`）

```cpp
    painter.fillPath(panel, QColor(0x16, 0x17, 0x1c, qBound(0, m_panelAlpha, 255)));
```
把 `0x1a,0x1d,0x21` 换成新 `surface-2` `0x16,0x17,0x1c`，并把顶部高光改成两段渐变（见 §6.6）。

### 5.4 侧栏图标居中与 QSS 的耦合（改样式前必读）

`MainWindow.cpp` 里的 `kNavCanvasWidth = 32` 与 `app.qss` 的导航项 padding **是同一组数字的两处表达**：

```
水平：64(侧栏) − 8×2(margin) = 48(条目) − 8×2(padding) = 32 = kNavCanvasWidth
垂直：46(sizeHint) − 3×2(margin) = 40(条目) − 8×2(padding) = 24 ≥ 22(图标高) ✓
```

为什么需要它：侧栏导航项**只有图标、没有文字**，Qt 会把 `QIcon` 画在条目内容区的**左端**；QSS 的 `text-align` 只影响文字，改不了图标位置。所以我把图标画进一张 32×22 的透明画布并居中，图标宽度正好等于内容区宽 → **左对齐即等价于居中**，与 QStyle 实现无关。

**联动约束（改一个必须改另一个）**：
- 改 `#navList::item` 的 `padding`/`margin` → 必须同步 `kNavCanvasWidth`（否则图标偏）。
- 改 `sizeHint` 高度 → 要保证 `高度 − 3×2 − 8×2 ≥ 22`，否则图标被压扁。
- `selected` 态的 `padding-left: 6px` 是为 `border-left: 2px` 做的补偿（6+2=8），**两行必须一起改**，否则切换导航时图标横移。

> 这组数字我在第一版里写错过一次（padding 10 → 内容区只有 28，装不下 22 高的图标又会让宽度算成 28 但实际是 18），已按"先算清楚再写"的方式重算并修正。

---

## 6. 地图视觉现代化（**不改 `MapView.cpp`，只给建议**）

### 6.0 现状问题定位

| 现在 | 问题 |
|---|---|
| 海洋 `#12161c` 纯色 | 大面积死色，且比侧栏还亮 → 视觉重心错误 |
| 网格 `#1e242c` 1px | 亮度接近陆地 `#1f262e`，**线和陆地糊在一起** |
| 陆地 单色 `#1f262e` + 描边 `#333b45` 0.8px | 描边太细太暗，在大陆块边缘几乎看不出边界 |
| 标记 三层同心圆（40/90 alpha） | 静态，无渐变，边缘硬 |

### 6.1 海洋：径向渐变（受光球面感）

［建议代码］替换 `MapView.cpp:140`：

```cpp
    // 海洋：径向渐变替代纯色。
    // 中心略亮 → 四周压暗，模拟"球面受光"，同时把视觉重心从侧栏抢回来。
    // 注意：这里仍然用不透明 RGB(alpha=255)，整层 alpha 由上面的
    // painter.setOpacity(m_contentOpacity) 统一控制，避免 alpha 相乘。
    QRadialGradient ocean(QPointF(rect().center()), qMax(width(), height()) * 0.62);
    ocean.setColorAt(0.00, QColor(0x14, 0x22, 0x36));  // 中心：略亮的深蓝
    ocean.setColorAt(0.55, QColor(0x0C, 0x14, 0x22));  // 过渡
    ocean.setColorAt(1.00, QColor(0x06, 0x0A, 0x12));  // 边缘：近黑
    painter.fillRect(rect(), ocean);

    // 极轻的顶部暗角，让浮在上方的 UI 卡片更容易"浮起来"
    QLinearGradient vignette(0, 0, 0, height() * 0.35);
    vignette.setColorAt(0.0, QColor(0, 0, 0, 60));
    vignette.setColorAt(1.0, QColor(0, 0, 0, 0));
    painter.fillRect(QRectF(0, 0, width(), height() * 0.35), vignette);
```

### 6.2 经纬网格：改用"白 + 低 alpha"而不是"深灰实色"

［建议代码］替换 `MapView.cpp:143-155`：

```cpp
    // 网格：以前是 #1e242c（与陆地同亮度，抢戏）。
    // 改成低 alpha 的白色 —— 它会自动适配任何海洋底色，
    // 且永远"退"到背景里，不会和陆地打架。
    QPen gridPen(QColor(255, 255, 255, 26), 1.0);   // ≈ alpha 0.10
    gridPen.setCosmetic(true);                      // 缩放时不加粗
    painter.setPen(gridPen);
    // …后面的 drawLine 循环不用改…
```

### 6.3 陆地：双色（填充 + 亮边 + 边缘微光）

［建议代码］替换 `MapView.cpp:157-166`：

```cpp
    // 陆地分三遍画，做出"平面 + 描边 + 微光"的层次：
    //   ① 外发光：宽笔 + 低 alpha 青蓝，只描一遍，让海岸线有"光边"
    //   ② 填充：深青蓝，比海洋亮一档（层次分明但不刺眼）
    //   ③ 实边：中性蓝灰 1px，收住形状
    //
    // 性能：三遍 = 3 × 多边形数量。world.json 只有几十块陆地、几百个顶点，
    // 单帧成本可忽略；如果将来数据变细，把①②合进 QPixmap 缓存即可。
    QVector<QPolygonF> screenLand;
    screenLand.reserve(m_land.size());
    for (const QPolygonF &land : m_land) {
        QPolygonF poly;
        poly.reserve(land.size());
        for (const QPointF &lonLat : land)
            poly << toScreen(project(lonLat.x(), lonLat.y()));
        screenLand.append(poly);
    }

    // ① 微光
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor(0x4F, 0xC3, 0xF7, 34), 3.2));
    for (const QPolygonF &poly : screenLand)
        painter.drawPolygon(poly);

    // ② 填充（双色：内陆深、整体亮一档）
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0x1B, 0x27, 0x36));
    for (const QPolygonF &poly : screenLand)
        painter.drawPolygon(poly);

    // ③ 实边
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor(0x3A, 0x55, 0x70), 1.0));
    for (const QPolygonF &poly : screenLand)
        painter.drawPolygon(poly);
```

> 如果想更"现代"（Linear 风），把陆地填充做成**垂直微渐变**：给每个多边形用 `QLinearGradient(0, boundingRect.top, 0, boundingRect.bottom)`，`#1E2C3C → #16202C`。代价是每块陆地建一个 gradient 对象（几十个，可忽略）。

### 6.4 标记点：柔和光晕（渐变，而非同心圆硬边）

［建议代码］替换 `MapView.cpp:173-182`：

```cpp
    // 外圈光晕：径向渐变，中心 alpha 高、外缘 0 —— 比三层同心圆柔和得多
    QRadialGradient halo(center, 18.0);
    halo.setColorAt(0.00, QColor(0x4F, 0xC3, 0xF7, 110));
    halo.setColorAt(0.45, QColor(0x7A, 0x6C, 0xFF, 60));
    halo.setColorAt(1.00, QColor(0x7A, 0x6C, 0xFF, 0));
    painter.setPen(Qt::NoPen);
    painter.setBrush(halo);
    painter.drawEllipse(center, 18.0, 18.0);

    // 实心点：accent-2 填充 + 白描边（1.2px），并在内层加一点高光
    painter.setBrush(QColor(0x4F, 0xC3, 0xF7));
    painter.setPen(QPen(QColor(0xEC, 0xF7, 0xFF), 1.2));
    painter.drawEllipse(center, 4.5, 4.5);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(255, 255, 255, 150));
    painter.drawEllipse(center - QPointF(1.2, 1.4), 1.3, 1.3);
```

**脉冲动画**：`MapView` 目前没有定时器（`setMarker` 只 `update()` 一次）。若要做脉冲，正确做法（不改 `paintEvent` 结构）：

［建议代码］
```cpp
// MapView.h
    QTimer *m_pulseTimer = nullptr;   // 有标记时才 running
    qreal m_pulsePhase = 0.0;         // 0..1 循环
// 构造里：
    m_pulseTimer = new QTimer(this);
    m_pulseTimer->setInterval(40);            // 25fps，够顺滑且省电
    connect(m_pulseTimer, &QTimer::timeout, this, [this] {
        m_pulsePhase = std::fmod(m_pulsePhase + 0.04, 1.0);
        update();
    });
// setMarker() 里 m_pulseTimer->start()；clearMarker() 里 stop()。
// paintEvent 里把光晕半径改成 14.0 + 8.0 * m_pulsePhase，
// alpha 乘 (1.0 - m_pulsePhase) —— 就是标准的"扩散涟漪"。
```
> ⚠️ 25fps 全屏重绘会吃掉 3~6% CPU（陆地三遍绘制 + 全屏渐变）。**建议只在 `m_contentOpacity > 0.2` 且窗口 visible 时跑**，并在 `hideEvent` 里 `stop()`。

### 6.5 标记标签：换成现代胶囊

［建议代码］替换 `MapView.cpp:185-202` 的框体部分：

```cpp
    // 现代胶囊：r=8、底色 rgba(22,23,28,0.92)、1px 白 12% 边框、左侧 3px 强调条
    const QRectF box(center.x() + 14, center.y() - textRect.height() / 2.0,
                     textRect.width(), textRect.height());
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(22, 23, 28, 235));
    painter.drawRoundedRect(box, 8, 8);
    painter.setPen(QPen(QColor(255, 255, 255, 32), 1.0));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(box, 8, 8);
    // 左侧强调条
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0x4F, 0xC3, 0xF7));
    painter.drawRoundedRect(QRectF(box.left() + 1, box.top() + 4, 2.5, box.height() - 8), 1.25, 1.25);
    painter.setPen(QColor(0xED, 0xEE, 0xF2));
    painter.drawText(box.adjusted(8, 0, 0, 0), Qt::AlignCenter, m_markerLabel);
```

### 6.6 抽屉：更细的顶部高光

［建议代码］`BottomSheet.cpp:429-431` 改成 3 段：

```cpp
    // 顶部高光：中间最亮、两端淡出 → 更像"玻璃上缘"
    QLinearGradient edge(0, 0, width(), 0);
    edge.setColorAt(0.0, QColor(255, 255, 255, 0));
    edge.setColorAt(0.5, QColor(255, 255, 255, 46));
    edge.setColorAt(1.0, QColor(255, 255, 255, 0));
    painter.setPen(Qt::NoPen);
    painter.fillRect(QRectF(radius, 0, width() - 2 * radius, 1.0), edge);
```

---

## 7. 视觉验收清单（可机判 / 可截图）

### 7.1 构建门（**待 lead 代跑**，我无 shell）

```bash
cd /mnt/data/Xraya
cmake --build build-lead 2>&1 | tail -10                      # 期望：零警告
./build-lead/xraya_tests 2>&1 | grep "用例组：" | tail -1       # 期望：17 个，失败 0 个
QT_QPA_PLATFORM=offscreen timeout 3 ./build-lead/xraya; echo "exit=$?"   # 期望：exit=124
```

### 7.2 静态检查（我已完成的）

- [x] 12 个 SVG 均为合法 XML 结构：单根 `<svg>`、`xmlns` 齐备、标签全部闭合、无外部 `href`、无 `<script>`、无 `<foreignObject>`、无 `<style>`。
- [x] 每个 SVG `width/height=24` 且 `viewBox="0 0 24 24"`；坐标范围逐个核对过，最外沿（含 `stroke-width=2` 半宽）均落在 `1..23` 内（`refresh.svg` 箭头尖端到 `22.9`，仍未被裁切）。
- [x] 12 个 SVG 均含用途 + **几何推导**注释（`<!-- ... -->`），风格统一（`fill="none"` + `currentColor` + `stroke-width=2` + `round`）。
- [x] 所有 path 数字**显式写出**，不含 `m6-2` 这类隐式符号；圆弧段都 ≤180° 且弦长 < 直径，`large-arc=0` 处处自洽（`trash.svg` 的桶身已从圆弧改成直线收口，彻底消除圆心歧义）。
- [x] `app.qss` 中所有 selector 均为**代码里真实存在**的 objectName 或控件类（逐个 grep 核对过）；未引入"写了但没人用"的新规则。
- [x] `app.qss` 保留透明度约定：**底板 rgba、文字实色**，无新增不透明大块背景。
- [x] `app.qss` 全部 `rgba()` 的第 4 参数均为 **0–255 整数**（已修正 3 处小数写法）。
- [x] `app.qss` 圆角只用 5 档（3/6/8/10/12/16，其中 3 是细长条的半径=高度一半），无历史遗留的 5px/14px。
- [x] C++ 侧：`makeThemedIcon()` 在资源缺失时返回空 `QIcon`，**不会崩**（可先合代码、后挂资源）。
- [x] C++ 侧：`makeThemedIcon()` 是 `namespace {}` 内的自由函数，配 `QPainter/QPixmap/QIcon/QColor` 四个 include，无未声明符号。
- [x] C++ 侧：导航图标染色只有 `refreshNavIcons()` **一处**实现（不是局部 lambda 复制两份），换强调色时必然同步。

### 7.3 视觉（需人/qa 目测或截图）

- [ ] **V1 图标非空**：侧栏 3 项 + 齿轮显示真图标（挂载资源后），**不是** `◎ ≡ ▤ ⚙`。
- [ ] **V2 图标颜色**：未选中 `#727687`；选中 = 当前强调色（默认 `#7A6CFF`，随设置可调）。**不能是黑色**（黑 = 染色失败，回看 §2.2）。
- [ ] **V2b 图标居中**：三个导航图标在侧栏**水平居中**且**切换时不横移**（验证 `kNavCanvasWidth=32` 与 QSS `padding:8px` / `padding-left:6px` 的联动，见 §5.4）。
- [ ] **V3 层次可辨**：截图取色，侧栏底 / 抽屉底 / 顶部卡片底三处像素**互不相同且亮度单调递增**（不再是 `#1e2024` vs `#24272c` 那种肉眼难分）。
- [ ] **V4 选中指示条**：侧栏选中项左缘有 2px 紫条 + 淡紫底；未选中项无。
- [ ] **V5 主按钮渐变**：连接按钮顶部像素比底部亮（取色 diff ≥ 8）；已连接时按钮变红渐变，且**按下不回落成紫色**。
- [ ] **V6 输入框 focus**：边框变紫（`rgba(122,108,255,230)`）且底色微提亮。
- [ ] **V7 滚动条**：宽度 6px、两端完全圆头、hover 变亮、pressed 变紫。
- [ ] **V8 对比度**：`#EDEEF2` 主文字对任意面板 ≥ 7:1；`#A2A6B2` 正文 ≥ 4.5:1；**关键文案不得使用 `#727687`**。
- [ ] **V9 透明度不被破坏**：`uiOpacity` 调到 30% → 面板底板变淡、**文字仍是 `#EDEEF2` 实色**、图标仍清晰。
- [ ] **V10 抽屉把手**：40×4 圆头、hover 从 alpha 71 → 107（`BottomSheet.cpp:438` 行为未变）。
- [ ] **V11 零回归**：`#profileName` / `#statusText` / `#pageTitle` / `#logView` / `#opacitySlider` 视觉仍在（没有因为重写 QSS 丢样式）。
- [ ] **V12 节点列表无旧灰条纹**：确认 `alternate-background-color: transparent` 生效，隔行不变色（旧 palette 的 `#24272c` 未漏出）。
- [ ] **V13 换强调色**：设置里改强调色 → 侧栏选中条 / 选中项图标 / 主按钮渐变 / 输入框 focus **一起变**，且无紫色残留。
- [ ] **V14 地图（若采纳 §6）**：海洋中心比边缘亮；网格比陆地暗且不抢戏；海岸线有可见光边；标记光晕为渐变而非硬边同心圆。

---

## 8. 给 lead 的交接摘要

1. **诊断**：你的 5 条里 **4 条成立**（字符图标 / 配色沉闷 / 地图纯色 / 无图标资源），第 3 条需改表述为"**圆角无体系 + 缺渐变/高光**"——圆角其实用了 15+ 次、有 6 种尺度，问题不是"没有"。字符图标的实际数量是 **4 处**（含齿轮 `⚙`），不是 3 处。另补 6 条漏项，最值得修的是 **A1 无字族设定**、**A3/A4 死规则**、**A5 `font-size:17px` 会顶乱图标行高**。
2. **图标**：12 个手写 SVG 已落盘 `resources/icons/`，风格统一 Lucide/Feather，几何全部显式推导。**关键坑**：`currentColor` 在 Qt 的 SVG 渲染里解析成黑色，深色背景等于隐形 → C++ 用 `makeThemedIcon()` 的 `CompositionMode_SourceIn` 强制染色（同时输出 1x/2x）。渲染验证程序在 `tools/verify_icons.cpp`，**请代跑**（我无 shell，§2.3 有完整命令）。
3. **配色**：surface-0..4 五档（`#0B0C0F`→`#24262E`，不再是肉眼难分的纯灰）、强调色换紫罗兰 `#7A6CFF`（彻底离开浏览器默认蓝 `#3f8cf0`）、语义色 `#3DDC97`/`#FFB454`/`#FF5D6C`、全部底板 `rgba()` 兼容 `uiOpacity`。完整色板见 §3。
4. **QSS**：`resources/app.qss` 已**整体重写**（489 → 729 行），保留全部在用 objectName；改动见 §4。**删掉 3 条死规则**（`#sectionTitle`、重复的 `#statusText`、`#sidebarStatusDot`）。另外把并发新增的 `#mapTopCard` / `#primaryButton[connected]` 两组规则**归并到本文件色板**（原色 `#4ADE80`/`#6E7382`/圆角 14 不在体系内）。
5. **CMakeLists**：✅ **已由其他成员按 §5.1 规格加好**（`CMakeLists.txt:188-212`，`PREFIX "/icons"` + 逐个 alias），我核对过资源路径与代码一致，**无需再改**。**不需要** `Qt6::Svg` 链接。剩下**§5.2 一行必须同步改**：`m_panelStyleTemplate` 写死了旧侧栏色 `rgba(23,25,29,·)`，控件级样式表优先级高于 `app.qss`，不改它新侧栏色不生效。
6. **地图**：§6 给了可直接粘贴的 QPainter 片段（径向渐变海洋、白+低 alpha 网格、三遍陆地含光边、渐变光晕标记、胶囊标签），并指出脉冲动画需要 `QTimer` + 25fps 的 CPU 代价与「隐藏时停止」的规避。

### ⚠️ 并发改动协调记录（重要）

本文件写作期间，其他成员**同时**在改 `MainWindow.cpp` / `MainWindow.h` / `MapPane.*` / `CMakeLists.txt` / `app.qss`。我做了以下协调，避免留下"两份实现"：

| 冲突点 | 现象 | 我的处理 |
|---|---|---|
| `m_startButton` 重复创建 | `buildUi()` 里出现两段 `m_startButton = new QPushButton(...)`，第一段创建的按钮泄漏且不可见 | **合并为一段**（保留单按钮 + 图标切换 + `m_connected` 分流那版），并补注释说明首帧图标只是初值 |
| 导航图标染色逻辑 | 我原写了局部 lambda `applyNavIcon`，并发代码又加了成员函数 `refreshNavIcons()` | **删掉我的 lambda，统一走 `refreshNavIcons()`**。理由：`setAccentColor()` 换色后必须重刷图标，两套实现必然漂移 |
| 选中态图标颜色 | `refreshNavIcons()` 里写死 `#A2A6B2`（未选中）/ 用 `m_accentColor`（选中）；我原先写死 `#C9C2FF` | 采用 `m_accentColor` 版本（跟随可调强调色），未选中统一 `#727687` 与 QSS 的 `text-tertiary` 对齐。**同一原因**把 QSS 里三处不参与换色的 `#C9C2FF` 改为 `#FFFFFF` / `#7A6CFF`（用户把强调色调蓝后，淡紫文字配蓝底会发脏） |
| `kNavCanvasWidth` | 我原先按 `padding:10px` 算成 28，但并发改动又改了尺寸；且 28 时内容区其实只有 18px，**装不下 22px 图标** | **重算**：`padding` 改回 `8px` → 内容区 32 = `kNavCanvasWidth`；`sizeHint` 高度 44→46 保证垂直留 2px 呼吸；`selected` 的 `padding-left` 改 6（+2px border = 8） |
| `#mapTopCard` 等新规则 | 用的色值不在色板内（`#4ADE80`、`#6E7382`、圆角 14、`rgba(20,22,30,205)` 未标注） | 归并：连接态改语义绿 `#3DDC97`、辅助文字改 `#727687`、圆角 14→**12（r-xl）**，并补注释说明层级 |
| `#primaryButton[connected="true"]` | 危险态渐变缺 `:pressed`，按下会回落成默认紫，闪一下很跳 | 补齐 `:pressed`（`#C93B36`），色值统一到 danger 色族 |

> 这些都是**样式/图标层面的收敛**，没有改动任何业务逻辑（`ConnectionController`、`XrayProcess`、parser、设置读写一律未碰）。

### 我未做/不能做

- **未跑构建 / 测试 / offscreen 启动**（本会话无 shell）。§7.1 的三条命令请代跑。
- **未做图标像素级验证**（无 shell）：仅做了静态复核（结构、坐标范围、圆弧自洽性、无外部引用）+ 提供了可执行验证程序 `tools/verify_icons.cpp`。
- **未改 `MainWindow.cpp` 的非图标部分**：`m_panelStyleTemplate` 一行以补丁形式给出（§5.2）。
- **未改 `MapView.cpp` / `BottomSheet.cpp` / `CMakeLists.txt`**（按约束），相关改动全部以建议代码形式给出。
- **未接线 `chevron-up.svg` / `signal.svg`**：抽屉把手目前是自绘横条（`BottomSheet.cpp:433-439`），改成图标需要动 `BottomSheet.cpp`，超出授权，故留作备用。

### 改动文件清单

| 文件 | 状态 | 说明 |
|---|---|---|
| `resources/icons/*.svg` | **新建 12 个** | 手写图标，每个带用途 + 几何推导注释 |
| `resources/app.qss` | **整体重写** | 489 → 729 行；含并发新增规则的色值归并 |
| `src/MainWindow.cpp` | **改**（图标相关） | `NavItem` 改 `icon` 字段、新增 `makeThemedIcon()`、导航/按钮/齿轮共 **9 处 `setIcon`**、`refreshNavIcons()` 与画布宽度对齐；另合并了一处并发产生的重复 `m_startButton` 创建 |
| `tools/verify_icons.cpp` | **新建** | 验证程序，在 `tools/` 下不进主构建 |
| `UI-MODERN.md` | **新建** | 本文件 |
