# Tasks

- [x] Task 1: 新增 IP 地理查询服务 `IpGeoLookup`
  - [x] SubTask 1.1: 新建 `src/net/IpGeoLookup.{h,cpp}`，复用 `ipwho.is` 响应结构，解析 IP、国家代码、国家、省/州、城市、经纬度、ISP / 组织 / ASN。
  - [x] SubTask 1.2: 提供异步 `lookup(const QString &ipOrHost)`、超时（约 2.5s）、一次只保留一个在途请求、按 IP 缓存成功结果、失败返回面向用户的原因。
  - [x] SubTask 1.3: 提供可单测的纯解析函数（不触网）；非法坐标、`success=false`、空 IP 必须返回失败而不是 (0,0)。
  - [x] SubTask 1.4: 单测覆盖正常 IPv4 / IPv6 响应、缺字段、失败响应、缓存复用。

- [x] Task 2: 新增线路跳点探测 `RouteProbe`
  - [x] SubTask 2.1: 新建 `src/net/RouteProbe.{h,cpp}`；用 `QStandardPaths::findExecutable()` 探测 `traceroute` / `tracepath`，不再实现 raw socket。
  - [x] SubTask 2.2: 使用 `QProcess` 参数列表启动，禁止 shell 拼接；首选 `traceroute -n -q 1 -w 2 -m 30 <host>`，`tracepath -n` 作为回退。
  - [x] SubTask 2.3: 定义 `Hop { ttl, address, rttMs, hasReply }`；解析 IPv4 / IPv6 / `*` / `* * *`；按 TTL 顺序输出，不补造缺失跳。
  - [x] SubTask 2.4: 总超时（约 45–60s）、可取消、失败原因分类（缺少工具 / 无权限 / 超时 / 解析失败 / 无应答）。
  - [x] SubTask 2.5: 单测覆盖真实样例输出、无应答行、IPv6、无关警告行、空输出。

- [x] Task 3: 核心程序自动定位 `CoreLocator`
  - [x] SubTask 3.1: 新建 `src/support/CoreLocator.{h,cpp}`，实现候选路径生成（显式 Settings → 旧 QSettings → `<appDir>/bin/xray[.exe]` → `<appDir>/xray[.exe]` → Unix `/usr/bin/xray`）。
  - [x] SubTask 3.2: 候选校验 `exists && isExecutable`，不扫描 `PATH`，不写死开发机绝对路径。
  - [x] SubTask 3.3: MainWindow 启动、`onStartClicked()` 前调用统一检测；命中后同步 `Settings` + `QSettings` + `m_corePath` + 日志。
  - [x] SubTask 3.4: SettingsPage 的「内核」与「关于」改用同一检测结果；未找到时显示「未检测到内核」，连接时给出明确错误提示。
  - [x] SubTask 3.5: 单测覆盖候选顺序、Windows `.exe` 名称、不可执行文件、全部缺失。

- [x] Task 4: 抽屉收起 / 展开双模式与双列卡片
  - [x] SubTask 4.1: `BottomSheet` 头部拆成「收起四块摘要行」与「展开大型 IP 栏」两个互斥视图：`Collapsed` 显示四块；其余档位显示 IP 栏。
  - [x] SubTask 4.2: 收起态 IP 块增加延迟字段，布局为「连接 IP + 地区 chip + 延迟」标题行 + IP 值行；未连接显示 `— / 未连接 / —`。
  - [x] SubTask 4.3: 大型 IP 栏左侧大号地区代码，中间 IP / 归属地 / 延迟，右侧保留同一个连接按钮；点击信息栏发出 `ipBarClicked()`。
  - [x] SubTask 4.4: 展开态内容页改为双列 `QGridLayout` 卡片：第一行「连接节点」「连接协议」，第二行「连接速度」；不添加第四张或占位卡。
  - [x] SubTask 4.5: 速度卡片展示当前下行/上行、较大 `SpeedSparkline`、本轮峰值；无数据统一显示 `—`。
  - [x] SubTask 4.6: 保留导入订阅 / 新增节点操作行（它们是按钮，不是信息卡片），保留节点快捷切换页。

- [x] Task 5: IP 详情页
  - [x] SubTask 5.1: 在抽屉内容栈新增详情页（点击大型 IP 栏进入），提供返回主展开页按钮。
  - [x] SubTask 5.2: 展示当前 IP、归属地、运营商 / 组织 / ASN、延迟、跳数；未连接 / 未获取时使用明确占位文案。
  - [x] SubTask 5.3: 增加「测试当前线路」按钮与「显示跳点连线」开关；开关默认关闭。
  - [x] SubTask 5.4: 增加可滚动跳点列表：TTL、IP、归属地、RTT；`hasReply=false` 显示「无应答」，不编造 IP / 归属地。
  - [x] SubTask 5.5: 处理测试中 / 失败 / 缺少工具 / 空结果状态；重新测试会取消旧任务。
  - [x] SubTask 5.6: 断开、重连、切换节点时清空跳点与详情，旧结果不得回写。

- [x] Task 6: 连接洞察编排与自动检测
  - [x] SubTask 6.1: MainWindow 增加连接代次 `m_insightGeneration`；Connected 时自增并启动一轮检测，断开 / 失败 / 重连 / 切换节点时自增使在途结果失效。
  - [x] SubTask 6.2: 自动解析当前连接 IP（`connectionProfile()->server`，IPv6 优先，回退 IPv4），并调用 `IpGeoLookup`。
  - [x] SubTask 6.3: 自动调用现有 `LatencyProbe` 测一次 TCP 握手延迟；结果写入收起 IP 块、大型 IP 栏与详情页。
  - [x] SubTask 6.4: 调用现有 `UserLocation` 获取本机 IP 地理位置；失败时地图不画起点。
  - [x] SubTask 6.5: 将本机坐标、节点坐标、标签、IP、归属地、运营商、延迟推送给抽屉与地图；任一失败时按字段降级。
  - [x] SubTask 6.6: 删除旧的 `onMeasureLatencyClicked()` 顶卡入口，保留详情页手动测延迟/线路测试；连接按钮状态逻辑不变。

- [x] Task 7: 地图连接线路绘制
  - [x] SubTask 7.1: `MapView` 增加线路 API：设置起点/终点（经纬度 + 标签）、设置跳点序列、设置是否显示跳点连线、清空线路、查询是否有线路。
  - [x] SubTask 7.2: 默认线路绘制本机 → 节点 IP，起点与终点样式可区分，线路颜色由 `m_accentColor` 派生。
  - [x] SubTask 7.3: 跳点模式按真实顺序绘制折线 + 序号；缺坐标的跳点处断线，不从缺失跳直连终点。
  - [x] SubTask 7.4: 处理横向经度环绕、缩放、平移；每一段选择最近的等价屏幕坐标，避免横跨整张地图的假连线。
  - [x] SubTask 7.5: 断开 / 重连 / 切换节点时 `clearRoute()`；未连接不绘制任何线路或起点。
  - [x] SubTask 7.6: 移除 MainWindow 右上角浮动卡片创建与所有更新点；清理 `MapPane` 仅为顶卡服务的 `setTopCard` / `setTopCardVisible` / `positionTopCard`。

- [x] Task 8: QSS 与 M3 主题适配
  - [x] SubTask 8.1: 为大型 IP 栏、地区代码、归属地、延迟、双列卡片、详情页、跳点行、测试按钮、开关增加基于主题 token 的样式。
  - [x] SubTask 8.2: 统一圆角（卡片 16 / 信息栏 20）与间距（卡片间 12、分组间 16），补齐 default / hover / pressed / selected / disabled 状态。
  - [x] SubTask 8.3: 深色与浅色主题下检查文字/背景对比度；所有新增颜色来自 `@TOKEN@`，不写固定色值。
  - [x] SubTask 8.4: 确认强调色切换后，IP 栏、卡片选中态、地图线路、地图起点/终点全部同步。
  - [x] SubTask 8.5: 图标系统改为开源许可的 Material Symbols Rounded（Apache 2.0），补齐 map/nodes/log/settings/power/close/refresh/add/delete/check/chevron/back 等；在 `resources/icons/` 附来源与许可证说明。
  - [x] SubTask 8.6: 图标已足够表达含义的次要操作改为图标按钮（含 tooltip），移除冗余文字；连接主按钮继续保留状态文字（“连接 / 连接中… / 断开连接 / 断开中…”）。
  - [x] SubTask 8.7: 自带开源字体（Noto Sans SC，OFL 1.1）并挂进资源，`Theme::apply()` 注册应用字体；QSS 使用该字族，附字体许可证。
  - [x] SubTask 8.8: 按 M3 / M3 Expressive 调整按钮 pill 形状、状态层、卡片与信息栏层级；不改变已批准的四块/双列/信息栏结构。

- [x] Task 10: 修复地理查询在“有 AAAA 但无 IPv6 出口”环境下的超时
  - [x] SubTask 10.1: `IpGeoLookup` 解析 `ipwho.is` 的 IPv4 地址并缓存，HTTPS 请求改用 IPv4 字面量 + `setPeerVerifyName("ipwho.is")` + `Host: ipwho.is` + 禁用 HTTP/2，避免系统优先走不可达 IPv6。
  - [x] SubTask 10.2: 超时从 2.5s 调整到能容纳一次 DNS + TLS + HTTP 的值（约 4.5s），失败仍明确降级，不伪造数据。
  - [x] SubTask 10.3: `UserLocation` 在原有 v4/v6 查询全部失败时，增加 `ipinfo.io/json` 回退（IPv4-only 主机），成功则填充本机坐标/城市/国家与 publicIp，失败仍报 Failed。
  - [x] SubTask 10.4: 更新/补充单测（新增解析与回退分支的纯逻辑测试，不依赖外网），跑完整 ctest。
  - [x] SubTask 10.5: 用真实网络验证 `IpGeoLookup("8.8.8.8")` 能返回 US/Google，且总耗时可控；验证失败路径仍然返回 error 而不是 (0,0)。

- [x] Task 9: 测试与验收
  - [x] SubTask 9.1: 单测：`IpGeoLookup` 解析、`RouteProbe` 解析与工具缺失、`CoreLocator` 顺序。
  - [x] SubTask 9.2: GUI 测试：收起四块仍一行且含延迟；展开后四块消失并出现大型 IP 栏；点击 IP 栏进入详情并可返回。
  - [x] SubTask 9.3: GUI 测试：卡片严格双列且只有三张；断开后 IP / 延迟 / 线路 / 详情清空。
  - [x] SubTask 9.4: GUI 测试：同一连接按钮三态不变；深色/浅色切换后关键控件仍可见。
  - [x] SubTask 9.5: 完整构建与 `ctest`；手工检查连接 → 断开 → 重连 → 切换节点 → 切换主题。

# Task Dependencies

- Task 4、Task 6 依赖 Task 1。
- Task 5 依赖 Task 2、Task 4。
- Task 6、Task 7 依赖 Task 1、Task 2、Task 4。
- Task 3 独立，可与 Task 1 / Task 2 并行。
- Task 8 依赖 Task 4、Task 5、Task 7 的控件与 objectName 定稿。
- Task 10 依赖 Task 1、Task 6 的查询链路。
- Task 9 依赖全部实现任务完成（含 Task 10）。
