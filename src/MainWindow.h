#pragma once

#include <QMainWindow>
#include <QString>
#include <QStringList>
#include <QRegion>
#include <QVector>

class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QWidget;
class QNetworkAccessManager;
class MapView;
class BottomSheet;
class MapPane;
class WallpaperHost;
class ConnectionController;
class StatsPoller;
class LatencyProbe;
class SettingsPage;
class ProfilesPage;
class ProfileStore;
struct Profile;
struct SubscriptionMeta;

// 主窗口：右侧区域是一叠**整页**，侧栏作为 overlay 浮在最上层。
//
// 布局（本轮重构之后）：
//   WallpaperHost（自绘壁纸，整个窗口的最底层）
//   ├ QHBoxLayout
//   │ └ QStackedWidget m_pageStack   铺满整个窗口（侧栏不切宽度）
//   │    ├ [页0] MapPane             ← **主界面**：地图铺满 + 抽屉浮在底部 + 顶卡
//   │    │        ├ MapView
//   │    │        ├ BottomSheet      抽屉只属于这一页（左边界让出侧栏 left = 64）
//   │    │        └ mapTopCard
//   │    ├ [页1] ProfilesPage        全屏页面：节点列表
//   │    ├ [页2] LogPage             全屏页面：日志
//   │    └ [页3] SettingsPage        全屏页面：设置
//   └ Sidebar                        脱离布局的浮层：贴左边 margin 0、通高，宽 64，raise()
//
// 为什么改成「一叠整页」而不是「一个抽屉装四页」：
//   上一版把节点 / 日志 / 设置也塞进底部抽屉（BottomSheet 的 contentStack），
//   于是切到任何一页，屏幕下半部分都还是那块 320~600px 宽的抽屉 ——
//   用户的直接感受是"怎么所有界面都有那个抽屉"。
//   抽屉的语义是"**主界面**里可上拉的地图详情"，它天然属于主界面；
//   节点列表 / 日志 / 设置是**独立的功能页**，需要整页宽度（全宽列表、更多日志行、
//   两列设置）。两者混在一起，两边都做不好：抽屉太矮装不下设置，页面太窄铺不开列表。
//   所以改成 QStackedWidget：页面切换只切右侧那一层，抽屉跟着 MapPane 一起
//   只出现在第 0 页。这样"抽屉只在主界面"是**结构保证**的，不靠显隐逻辑维持。
//
// 为什么侧栏仍是「手工定位的浮层」而不是回到布局的一列：
//   主界面的地图必须铺满整个窗口（含侧栏下方那一条），这是 F4 定下的视觉前提；
//   一旦把侧栏放回 QHBoxLayout，地图就会被切掉 64px。故保持 overlay，
//   由非地图页的外框用**左边距让位**（见 wrapFullPage），
//   让"整页内容"从侧栏右边开始 —— 视觉上等价于"侧栏一列 + 右侧区域一叠页"。
//
// 为什么壁纸画在容器背景上，而不是再叠一个 WallpaperLayer 控件：
//   实测（/tmp/qtverify/test5）证明多层兄弟控件靠 raise() 叠加时，
//   只要层序/几何有一步没算对，grab() 就会只拿到最底层。
//   "父控件先画背景，半透明子控件往上叠" 天然正确，不依赖 z-order。
class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    // 透明度统一入口（0–100 百分比）：设置对话框实时预览也走这里。
    void setMapOpacity(int percent);
    void setUiOpacity(int percent);
    // 壁纸：空串表示清除（退回深色渐变）。
    void setWallpaper(const QString &path);

    int mapOpacity() const { return m_mapOpacity; }
    // 强调色（十六进制，如 #7A6CFF）：默认紫罗兰，用户可在设置里改
    void setAccentColor(const QString &hex);
    QString accentColor() const { return m_accentColor; }
    int uiOpacity() const { return m_uiOpacity; }

private slots:
    void onNavChanged(int index);
    void onPickCoreClicked();
    void onStartClicked();
    void onStopClicked();
    void onImportSubscriptionClicked();
    void onOpenSettings();
    // 订阅拉取开始（HTTP GET）。
    //
    // 放在 slots 里而不是普通私有函数：它本身就是"某个动作触发的一件事"
    // （粘贴 URL 导入、以及后续 T14 的"订阅标题右侧刷新按钮"都要调它），
    // 做成槽才能被 connect / QMetaObject::invokeMethod 直接触发 ——
    // 后面那个能力让"导入 → 解析 → 落库 → 流量条"这条链路可以被自动化验证，
    // 而不必真的弹一个 QInputDialog 去人工点。
    void startSubscriptionFetch(const QString &url);
    // 订阅拉取完成（成功/失败都走这里）
    void onSubscriptionFetched();
    // 连接状态机回调
    void onConnectionStateChanged(int state);
    void onConnectionLog(const QString &line);
    void onConnectionError(const QString &message, const QString &code);

private:
    void buildUi();
    QWidget *buildSidebar();

    // F4：把侧栏摆成「浮在地图上的 overlay」，并同步抽屉的左侧让位。
    //
    // 为什么单独抽出来而不是散在 buildUi() 里：侧栏几何同时被两处依赖 ——
    //   ① 侧栏自己的 rect（本轮：贴左边 x=0、通高，宽 64）
    //   ② 抽屉的 left inset（侧栏宽 + 左缝 + 间距），窗口宽度变了要重算夹取上界
    //   两处必须在同一次调用里一起改，否则会出现"侧栏挪了、抽屉还压在下面"
    //   的中间态。收敛成一个函数后只有一个时序点，resize 也走这里。
    void syncSidebarGeometry();
    // 圆角矩形区域（给侧栏的 setMask 用）。实现见 .cpp（为什么不用 QSS 的
    // border-radius 也写在那里）。
    // corners：哪些角要做圆角（见 CornerBit）。默认四角都圆 —— 那是"四边
    //   都悬空"的浮岛形态；侧栏贴左边之后传 CornersRight，左侧两角保持直角。
    static QRegion roundedRegion(const QRect &rect, int radius, unsigned corners);

    // 圆角角的位掩码。为什么不用 Qt::Corner：那是个 0/1/2/3 的**序号枚举**
    //   （Qt 没有为它定义 Q_DECLARE_FLAGS），不能按位组合成"我要右边两个角"。
    //   这里用一组自定义位，顺序与 roundedRegion 实现里的角数组一一对应。
    enum CornerBit : unsigned {
        CornerTopLeft = 1u << 0,
        CornerTopRight = 1u << 1,
        CornerBottomLeft = 1u << 2,
        CornerBottomRight = 1u << 3,
        CornersAll = CornerTopLeft | CornerTopRight | CornerBottomLeft | CornerBottomRight,
        // 贴左边时只圆右边两角（左侧贴边还倒圆角会显得"悬空"，见 .cpp 说明）。
        CornersRight = CornerTopRight | CornerBottomRight,
    };

    // ---- 日志页的三件套（整页之后才需要，见各实现处的说明）----
    // 为什么日志要拆成"全量行 + 渲染出的子集"两份：
    //   QPlainTextEdit 是纯文本，没有"隐藏某一行"的概念。要做到"清空过滤后
    //   能看到之前被过滤掉的行"，唯一稳的做法是保留全量原始行，
    //   过滤只影响**怎么渲染**。上一版节点页踩过的坑就是过滤时动了数据源。
    QStringList logFilterTerms() const;          // 从 #logSearch 解析关键字（AND 语义）
    bool logLineMatches(const QString &line) const;
    void appendLogToView(const QString &line);    // 增量追加（逐条日志走这里）
    void rebuildLogView();                       // 全量重建（过滤串变化 / 清空时走这里）

protected:
    // 监听壁纸宿主（m_host）的 resize：侧栏/抽屉的 overlay 几何依赖它。
    // 用事件过滤器而不是 QMainWindow::resizeEvent —— 宿主的尺寸由 central
    // widget 布局决定，主窗口 resize 之后宿主还会再排一次，过滤器的时机更准，
    // 而且首次 show 也能收到（构造期宿主尺寸还是默认值）。
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    // ---- 四个页面（索引与侧栏一一对应：0=主界面 1=节点 2=日志 3=设置）----
    //
    // 页 0 由 MapPane 自己构造（地图 + 抽屉），这里不再需要 buildOverviewPage()：
    // 抽屉里的「概览」内容（节点摘要 / 协议 / 地址 / 传输）改由 buildSheetOverview()
    // 产出，只装进 BottomSheet 的内容区 —— 它服务的是主界面，不是"第 0 页的整页内容"。
    QWidget *buildSheetOverview();
    // 页 1/2/3 是**独立整页**，不再是抽屉里的内容。
    // 三者都会经 wrapFullPage() 套一层统一外框（左让位 64 / 上留 12 / 右 24 / 下 16），
    // 保证"整页"的边距节奏与抽屉的 12/16 一致，也让内容从侧栏右边开始。
    QWidget *buildProfilesPage();
    QWidget *buildLogPage();
    // 把一页内容套上整页外框（见实现处：为什么非地图页需要左边距让位侧栏）。
    QWidget *wrapFullPage(QWidget *content);

    // 「切页」的唯一入口：QStackedWidget 当前页 + 侧栏选中 + 地图显隐，三件事只在这里做。
    //
    // 为什么必须收敛成一个函数：
    //   原来 onNavChanged() 和 onOpenSettings() 各手写一遍 setContentIndex +
    //   setSnap + setMapVisible。只要存在第二条进页面的路径，就一定有人漏掉其中
    //   一步 —— 实际已经漏过：从侧栏齿轮进设置页时地图没有淡出，因为那条路径
    //   只写了内容页切换，没写地图显隐。页面再增加时同样的错会再犯一次。
    //   收敛之后，"地图只在主界面显示"这条规则只有一个判断点（pageIndex == 0）。
    void showPage(int pageIndex);

    // 从别的页面回到地图页后，把用户设置的地图透明度补回去。
    // 原因见实现处（MapPane 的淡入动画和"地图透明度"共用同一个渲染通道）。
    void restoreMapOpacityAfterFadeIn();

    // 启动时把 QSettings 里的端口 / 定位方式合并进 Settings 单例。
    // 设置页只负责"用户改了什么"，落盘权威仍是 Settings（settings.json），
    // 而 ConnectionController 只认 Settings —— 两边不合一次就会出现
    // "界面显示 2080、实际连 10808"这种最难查的分裂。
    void syncConnectionSettingsFromQSettings();
    // 把 uiOpacity 灌进各面板底板（QSS rgba + BottomSheet 自绘 alpha）。
    void applyUiOpacity();
    void loadStoredAppearance();
    // 换强调色后重建侧栏图标（图标是按颜色预染色的位图，不重建会留旧色）
    void refreshNavIcons();
    static QString iconResourceForRow(int row);
    void setRunningState(bool running);

    // 抽屉「概览」四行（协议 / 地址 / 传输 / 内核）的取值。
    //
    // 抽成一个函数是因为有**三个**触发点：选中节点变化、连接态变化、
    // 内核路径变化。写三遍必然漂移（"选了节点但协议还是横杠"就是这么来的）。
    // 传 nullptr 时表示没有节点：四行一律退回中性文案。
    void updateSheetDetail(const Profile *profile);
    // 「内核」那一行显示什么（路径 / "未选择"）。与选中节点无关，故单独抽。
    QString corePathDisplay() const;
    // 本地端口那一行：优先显示**连接后实际用的**端口（可能与设置值不同，
    // 设置值被占用时内核会向后顺延），未连接时显示设置值。
    QString localPortsDisplay() const;
    // 订阅用量那一行（手工节点无订阅 → "—"）。
    QString quotaDisplayFor(const Profile *profile) const;

    // 侧栏底部状态灯的**四态**（UI-STYLE.md §5.3 F3）。
    //
    // 为什么需要它：setRunningState(bool) 只能表达"运行/停止"两态，而
    // ConnectionController 有 5 个状态。用户在点"连接"之后、内核还没起来的那几秒里，
    // 灯仍然是灰的 —— 于是"点了没反应"成了用户的直接感受。Connecting / Disconnecting
    // 都属于"正在动"，必须有一个第三态（琥珀）把它和"静止的灰""成功的绿"区分开。
    //
    // 四态映射：Idle 灰 / Pending 琥珀 / Connected 绿 / Failed 红。
    // 颜色全部来自 app.qss 已定义的 token（success #3DDC97 / warning #FFB454 /
    // danger #FF5D6C），不在这里新造色值。
    enum class DotPhase { Idle, Pending, Connected, Failed };
    void setStatusDotPhase(DotPhase phase);
    void appendLog(const QString &text);

    // 点顶卡 → 测当前节点的 TCP 握手延迟。
    //
    // 为什么是**当前选中的节点**而不是"正在连接的节点"：
    //   用户点这个的动机通常是"连之前先看看这条快不快"，所以未连接时也该能用。
    //   只有"没选任何节点"时才什么都不做（并给出提示，不静默）。
    void onMeasureLatencyClicked();

    // —— 业务接线 ——
    const Profile *currentProfile() const;

    // 「节点」页选中变化 → 抽屉摘要 / 顶部卡片 / 地图标记三处同步。
    //
    // 为什么是窗口的槽而不是节点页自己更新这三处：
    //   抽屉、顶卡、地图都属于主界面（页 0），节点页（页 1）看不见它们，
    //   也不该知道它们存在。节点页只发"哪条被选中"，窗口决定谁跟着变 ——
    //   这样将来加第四个展示位（比如托盘提示）不需要改节点页。
    void onProfileSelected(const QString &profileId);

    // 节点/订阅数据变了之后的界面自检（SPEC B10 的兜底一半）。
    //
    // 只做一件事：如果"当前选中的节点"已经不在 store 里了，把抽屉摘要、
    // 顶部卡片、地图标记全部退回中性状态，并在它正是连接目标时补一次断开。
    // 不在这里重建任何列表 —— 那是节点页自己的职责（它连了同一个 changed 信号）。
    void onStoreChanged();

    // 「刷新这个订阅」：按 subscriptionId 找回保存的订阅地址，重新拉一次。
    // 为什么放在 MainWindow 而不是 ProfilesPage：
    //   拉取要复用**同一条**导入链路（base64 解码 → 解析 → userInfo 落库 →
    //   replaceSubscription → save）。若节点页自己再发一次 HTTP 并自己解析，
    //   就出现了第二份导入实现 —— 其中一份迟早会漏掉 userInfo 或去重。
    //   节点页只发"我要刷新这一组"的信号，真正的动作在这里。
    void refreshSubscriptionById(const QString &subscriptionId);

    // 把一批解析出来的节点交给 ProfileStore 并落盘。
    // 两个导入入口（粘贴正文 / 拉订阅）共用这一条路径 —— 原来两处各写一遍
    // 持久化，只要改一处格式就会漏掉另一处（这正是本次技术债的成因）。
    //
    // userInfo：订阅正文里的 `#subscription-userinfo:` 元信息（流量 / 到期）。
    //   传 nullptr = 这次导入没有元信息（例如手工粘贴的分享链接正文）。
    //   有元信息就写进 Subscription.userInfo —— 这是「节点页流量条」唯一的
    //   数据来源，不在这里写就永远是空的（Detail 见实现处）。
    // 返回这些节点**实际归属**的 subscriptionId；空串 = 被上限拒绝、没有写入。
    QString applyImportedProfiles(const QVector<Profile> &profiles, const QString &subscriptionName,
                                  const QString &subscriptionUrl,
                                  const SubscriptionMeta *userInfo = nullptr,
                                  const QString &forcedSubscriptionId = QString());

    // 节点名 → 经纬度（启发式，认不出返回 false）
    static bool guessLocation(const QString &name, QPointF *lonLat, QString *label);

    // 侧栏固定宽度（SPEC 不变量，不可改）。
    static constexpr int kSidebarWidth = 64;
    // 侧栏浮层的外边距（本轮：margin: 0 0 0 0 —— 贴左边、通高）。
    //
    // 历史（UI.md §7 原方案 margin: 12 0 12 12）：左缝 12 是为了「缝隙里能看到
    //   地图」—— 那是判断 overlay 是否真的浮起的视觉证据（UI.md §9 V2）。
    // 用户在下述三选一里选了「浮层但贴左侧边」：**保持浮层、去掉外圈空隙**。
    //   于是左缝归零，侧栏左边缘与窗口左边缘重合；地图仍从它背后铺满整窗，
    //   "浮层"语义没有变（侧栏依然不占布局宽度）。
    static constexpr int kSidebarMarginLeft = 0;
    // 上下外边距：实测后取 0（方案 A，理由见 syncSidebarGeometry 里的说明）。
    static constexpr int kSidebarMarginVertical = 0;
    // 侧栏与抽屉/整页内容之间的间距。
    // 本轮从 12 降到 0：左缝本来就已经不存在了，若这里还留 12，
    // 抽屉/整页内容会在侧栏右边 12px 处开始 —— 一道**没有任何视觉理由**的
    // 悬空缝（原来那 12 是"侧栏与内容之间的呼吸缝"，它依附于左缝存在）。
    // 现在抽屉 left = 64 + 0 + 0 = 64，与侧栏右边缘严丝合缝。
    static constexpr int kSidebarGap = 0;
    // 侧栏浮层的圆角（UI.md §7：border-radius: 14px）。
    static constexpr int kSidebarRadius = 14;
    // 非地图页（整页）的外框边距。为什么左边也是"侧栏让位"：
    //   侧栏是浮层，不占布局宽度；整页页面若要"从侧栏右边开始"，就必须自己
    //   让出 kSidebarLeftInset = 0 + 64 + 0 = 64。这不是重复定义侧栏尺寸 ——
    //   数字仍只写在这里，syncSidebarGeometry() 把实测宽度反过来灌给 MapPane，
    //   两边共用同一组常量。
    static constexpr int kPageMarginTop = 12;
    static constexpr int kPageMarginRight = 24;
    static constexpr int kPageMarginBottom = 16;
    // 注意：这里**没有**"整页内容最大宽度"这个常量，这是刻意的。
    //   节点页/日志页要的是"铺满"（列表更宽、日志行更长），
    //   设置页要的是"表单列别太宽" —— 后者属于设置页自己（kFormMaxWidth）。
    //   把两者合并成一个外层常量，只会让其中一边做不对。

    WallpaperHost *m_host = nullptr;
    MapPane *m_pane = nullptr;
    MapView *m_map = nullptr;
    BottomSheet *m_sheet = nullptr;

    SettingsPage *m_settingsPage = nullptr;
    // 页面索引：0=主界面（地图+抽屉） 1=节点 2=日志 3=设置。
    // 这四个值和侧栏 kNavItems 的数组下标是**同一个索引空间**
    // （buildSidebar 里有 static_assert 钉住），加页面时两边必须一起加。
    static constexpr int kSettingsPageIndex = 3;
    static constexpr int kOverviewPageIndex = 0;
    QListWidget *m_nav = nullptr;
    // 右侧区域的一叠整页（页 0 = MapPane，页 1..3 = 全屏页面）。
    // 取代了上一版的 m_contentStack（那是**抽屉内部**的 QStackedWidget）。
    QStackedWidget *m_pageStack = nullptr;
    // 非地图页的外框控件（页 1..3）。背景由 applyUiOpacity() 用 QPalette 灌，
    // 理由与侧栏一致（QSS 拼不出变量式 rgba，且控件级 setStyleSheet 会屏蔽
    // 整棵子树继承 app.qss）。这里存指针只是为了让那一个函数能拿到它们。
    QVector<QWidget *> m_pageSurfaces;
    QWidget *m_sidebar = nullptr;
    QPlainTextEdit *m_logView = nullptr;
    QLabel *m_statusDot = nullptr;
    QLabel *m_statusText = nullptr;
    QLabel *m_profileName = nullptr;
    // 抽屉概览那四行的值标签（协议 / 地址 / 传输 / 内核）。
    // 以前它们只在 makeInfoRow() 里被创建一次、字面量写死 "—"，全库再无
    // setText —— 用户看到四个永久横杠。现在留着指针，由 updateSheetDetail() 灌。
    QLabel *m_sheetProtocol = nullptr;
    QLabel *m_sheetAddress = nullptr;
    QLabel *m_sheetTransport = nullptr;
    QLabel *m_sheetCore = nullptr;
    // 抽屉展开后补的两行（2026-11-28 用户反馈"那么大抽屉只有一点东西"）：
    //   · 本地代理端口 —— 配浏览器时天天要查，之前只在设置页和日志里；
    //   · 订阅流量/到期 —— 数据早就在库里（节点页顶部用了），抽屉里居然没有。
    // 这两行是"把空白填成用户真会看的东西"，不是凑数。
    QLabel *m_sheetPorts = nullptr;
    QLabel *m_sheetQuota = nullptr;
    // 「节点」页：**独立组件**（src/ProfilesPage.*）。
    //
    // 为什么从 MainWindow 里搬走：这一页有自己的状态（分组树的展开/折叠、
    // 多选、过滤串、选中记忆、右键菜单上下文），而且它是本次用户投诉的两个
    // 问题（删不掉 / 不分组）的所在地。把这几百行留在 2300 行的 MainWindow 里，
    // 每次"重建列表"的调用点都可能顺手搅乱别的页面的状态。
    // 现在边界很干净：ProfilesPage 只认 ProfileStore，窗口级能力（弹导入框、
    // 发 HTTP 刷新、写日志）全部走信号回到这里。
    ProfilesPage *m_profilesPage = nullptr;
    // 「日志」页：全量原始行 + 当前过滤串 + 显示计数。
    // m_logLines 存的是**带时间戳的最终文本**（appendLog 里格式化一次），
    // 这样过滤与重渲染都不必重新格式化，也不会出现"过滤后时间戳变了"。
    QStringList m_logLines;
    QStringList m_logFilter;       // 已解析的关键字（AND 语义），空 = 不过滤
    QLabel *m_logCountLabel = nullptr;
    // 日志保留上限（条）。5000 条约 1 MB，够用户往回翻很久，
    // 同时防止长时间挂机把内存吃掉。
    static constexpr int kMaxLogLines = 5000;
    // 顶部浮动信息卡（Proton 风格）的三个文本槽
    QLabel *m_topCardTitle = nullptr;
    QLabel *m_topCardSub = nullptr;
    QLabel *m_topCardMeta = nullptr;
    QPushButton *m_startButton = nullptr;
    QPushButton *m_stopButton = nullptr;

    QString m_corePath;
    bool m_connected = false;              // 单按钮的当前语义（决定点击走哪条路）
    QString m_accentColor = QStringLiteral("#7A6CFF");  // 强调色，可调
    int m_mapOpacity = 100;
    int m_uiOpacity = 100;
    // 「正在把持久化的外观值灌进 UI」或「切页后补回地图透明度」这类**非用户操作**的
    // 程序性写入置位。置位时 setMapOpacity/setUiOpacity 不回写 QSettings ——
    // 否则启动一次、切一次页就把用户设置重写一遍，等于把"默认值"刻进磁盘，
    // 以后改默认值对老用户再也不生效。
    bool m_syncingAppearance = false;
    // 侧栏底板是否已补过一次（见 eventFilter 里 F4 的必要补丁说明）。
    // QSS 的 polish 会把侧栏 palette 刷成透明，覆盖只发生一次，
    // 因此只补一次就够 —— 不必每次 resize 都重设 palette。
    bool m_sidebarBackdropSynced = false;
    // 基准样式表：alpha 占位符 __UI_ALPHA__ 在 applyUiOpacity() 里被替换。
    QString m_panelStyleTemplate;

    // 「当前选中的节点」——按 id 记忆，而不是按行号。
    //
    // 为什么必须独立存一份：加了搜索过滤之后，用户可能在选中某节点后去搜别的
    // 关键字，这时该节点**不在可见树上**（树上没有 currentItem）。若 selection
    // 只由"屏幕上选中的项"推导，点"连接"就会得到"请先选择节点"——但用户明明选过，
    // 只是被自己的搜索词挡住了。选择是用户意图，过滤只是"现在看什么"，
    // 两者不能互相清零。
    //
    // 现在的真源在 ProfilesPage（它自己的 m_selectedProfileId）；这里这份是
    // 窗口侧的镜像，供 currentProfile() 在**不碰 UI 控件**的只读上下文里取节点
    // （onStartClicked / onConnectionStateChanged / 顶卡刷新都要它）。
    //
    // mutable 的理由：currentProfile() 是 const（调用点遍布只读上下文），
    // 它在发现"记着的节点已被删除"时需要清掉这条失效记忆。强行改成非 const
    // 会污染一串只读接口，而用 const_cast 又会掩盖这个"逻辑上的缓存失效"意图。
    mutable QString m_selectedProfileId;

    // —— 业务状态（T15 接线 / T10 改为 ProfileStore）——
    // 节点与订阅的**唯一**内存模型与持久化通道。界面层不再持有 m_profiles：
    // 界面只管展示，级联删除 / 孤儿清理 / 去重 / 计数全部由 store 负责。
    ProfileStore *m_store = nullptr;
    QNetworkAccessManager *m_net = nullptr;
    ConnectionController *m_conn = nullptr;
    // 真实速率采样器（`xray api statsquery` 子进程，见 src/xray/StatsPoller.h）。
    // 生命周期跟着连接态走：Connected 时 start、其余态一律 stop。
    StatsPoller *m_stats = nullptr;
    // 上一次记录过的速率查询失败原因（去重用，避免每秒刷同一行日志）
    QString m_statsLastError;

    // —— 测延迟（用户要求"点一下右上角那个"）——
    //
    // 顶卡指针：整卡是点击热区，见 buildMapPane() 与 eventFilter()。
    QWidget *m_topCard = nullptr;
    // TCP 握手探测器：唯一执行者，MainWindow 只发指令、收结果。
    LatencyProbe *m_latency = nullptr;
    // 当前订阅来源名（只用于日志与提示文案）。真实归属由 store 里的
    // Subscription.id 决定，界面不再自己维护"订阅是谁"这件事。
    QString m_subName;

    // 「这次拉取是刷新哪个订阅」（空串 = 普通导入：新订阅 / 手动粘贴）。
    //
    // 为什么要有它：startSubscriptionFetch() 是异步的（15s 超时），拉完回来时
    // onSubscriptionFetched() 只知道 URL。若它按 URL 重新查一次订阅 id，
    // 一旦期间用户改过地址或改名，节点就会被写到另一个分组里
    // （表现为"点了刷新，节点跑到别的组下面去了"）。
    // 所以发起时记下目标 id，拉取完成时沿用它，用完立刻清空。
    QString m_refreshTargetSubscriptionId;
};
