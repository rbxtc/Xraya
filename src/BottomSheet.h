#pragma once

#include <QColor>
#include <QPoint>
#include <QString>
#include <QVector>
#include <QWidget>

class QCheckBox;
class QLabel;
class QListWidget;
class QPropertyAnimation;
class QPushButton;
class QStackedWidget;
class SpeedSparkline;

// 可拖动的底部抽屉（BottomSheet）。
//
// 设计要点（为什么这样做）：
//   1. 抽屉浮在地图上方（父控件 MapPane 把它贴底摆放 + raise()），
//      所以它**不参与任何 QLayout**，自身高度与 y 坐标完全由自己算。
//   2. 用 maximumHeight 做动画是因为 QPropertyAnimation 只能动 Qt 属性；
//      每帧把 own geometry 同步到这个值，视觉上就是平滑长高/变矮。
//   3. 拖动时**不做动画**直接跟手，松手才吸附到最近档位：
//      拖动中加动画会出现"手指在走、面板在追"的橡皮筋感。
//
// ============================================================================
// 折叠态摘要行的排布（用户指定，2026-11-29 布局重构）
// ============================================================================
//   | 节点+协议 | 连接 IP + 地区代码 + 延迟 | 速度 + 折线图 | 连接/断开按钮 |
//
//   收起状态**必须保持一行四块**，顺序固定，不允许换行或拆成网格。
//   注意：这里说的是"一行四块"（三块摘要 + 右侧按钮容器）；
//   其余档位头部会换成一条大型 IP 信息栏（见 m_ipBar），按钮位置不变。
//   四块各自套一层视觉底板（QSS #summaryNodeBlock / #summaryIpBlock /
//   #summarySpeedBlock / #sheetActions），块间距 10，靠底色与描边分区。
//
//   宽度比例：节点块 3 : IP 块 2 : 速度块 2 : 按钮块固定宽度，
//   节点名最长、需要最多空间；IP 与速度长度稳定；按钮不参与拉伸。
//
//   折叠态只回答四件事：
//     · 连的是谁、用什么协议（节点块，点击展开快捷切换）
//     · 当前连接 IP 与地区代码（未连接时显示"未连接"，绝不编造 IP）
//     · 现在跑多快（真实速率来自 `xray api statsquery`，见 StatsPoller.h）
//     · 连接 / 断开（同一个按钮，文案与外观随状态变化）
//
//   速度折线图控件 SpeedSparkline 在**没有样本**时画一条平底纹，
//   绝不伪造曲线；`setSpeedText` 收到的文案由调用方决定，
//   查不到时调用方传 "—"，不要传 "0 B/s"（那会被读成"测过了，是 0"）。
class BottomSheet : public QWidget
{
    Q_OBJECT
    // 动画目标属性：QPropertyAnimation 通过 meta-object 按名字取值/写值。
    Q_PROPERTY(int sheetHeight READ sheetHeight WRITE setSheetHeight)

public:
    enum class Snap { Collapsed, Half, Expanded };
    Q_ENUM(Snap)

    explicit BottomSheet(QWidget *parent = nullptr);

    // 三档的目标高度（Collapsed 固定 96；Half/Expanded 按宿主高度百分比）。
    int heightForSnap(Snap snap) const;

    Snap snap() const { return m_snap; }
    // animate=false 用于初始化 / 窗口 resize（避免刚起来就播动画）。
    void setSnap(Snap snap, bool animate = true);

    // 内容区：由 MainWindow 往里塞**主界面概览**（当前节点摘要 + 协议/地址/传输）。
    //
    // ⚠️ 这里曾经装过四页（概览 / 节点 / 日志 / 设置），于是切到任何界面
    //   屏幕下半部分都还是这块抽屉 —— 用户明确反馈"怎么所有界面都有那个抽屉"。
    //   现在节点 / 日志 / 设置已升为**整页**（见 MainWindow 的 m_pageStack），
    //   抽屉只服务主界面。
    //
    //   内容区现在有两页：
    //     0 = 概览详情（固化信息）
    //     1 = 节点快捷切换（点击折叠态「节点块」后展开，2026-11-29）
    //   不再接受更多页面 —— 其它功能都是整页。
    void setContentWidget(QWidget *widget);
    QStackedWidget *contentStack() const { return m_stack; }
    void setContentIndex(int index);
    int contentCount() const;

    // ---- 折叠态四块的数据入口 ----
    // 节点块：
    //   #sheetSummary   —— 当前节点名（保留旧名，SPEC 的 #profileName 另有其人）
    //   #sheetProtocol  —— 协议（如 "VLESS"、"Trojan"），没选节点时是 "—"
    // 点击节点块 → 展开节点快捷切换界面（见 signal summaryNodeClicked）。
    void setSummaryText(const QString &text);

    // 协议一栏。空串按 "—" 显示（没选节点时不该留一片空白）。
    void setProtocolText(const QString &protocol);

    // IP 块：当前连接使用的 IP + 地区代码。
    //   ip 为空       → 显示 "—"
    //   region 为空    → 显示 "—"
    //   未连接时调用 clearConnectionInfo()，地区格显示"未连接"，
    //   绝不显示 0.0.0.0 或上一个节点的残留地址。
    void setConnectionInfo(const QString &ip, const QString &regionCode);
    void clearConnectionInfo();

    // 延迟（如 "38 ms"）。空串按 "—"。
    // 同一份文案会同时写进：收起态 IP 块的延迟、大型 IP 栏的延迟、
    // 以及详情页的「延迟」字段。
    void setLatencyText(const QString &text);

    // 大型 IP 信息栏（展开档位显示的整条 IP 卡）。
    //   regionCode → 大号地区代码（#ipBarRegion）
    //   ip         → IP（#ipBarIp）
    //   location   → 国家 / 省 / 城市（#ipBarLocation）
    //   latency    → 延迟（#ipBarLatency）
    // 任一项为空按 "—" 处理；location 为空时显示 "未连接"。
    void setIpBarData(const QString &regionCode, const QString &ip,
                      const QString &location, const QString &latency);

    // ---- IP 详情页 ----
    // 详情页由抽屉自己创建并持有，但**不在构造函数里**加入内容栈：
    // 内容栈的 0/1 是 MainWindow 注入的概览 / 快捷切换，顺序不能被打乱。
    QWidget *detailPage() const { return m_detailPage; }
    // 幂等安装：只有尚未加入内容栈时才 addWidget。
    void ensureDetailPageInstalled();
    // 先安装详情页，再切到它（不会自动改变抽屉高度，由调用方决定）。
    void showIpDetail();
    // 回到内容栈第 0 页（概览）。
    void showMainExpanded();

    // 详情页字段：当前 IP / 归属地 / 运营商（组织 / ASN）/ 延迟 / 跳数。
    // 空串按 "—"；location 为空按 "未连接"。
    void setIpDetailData(const QString &ip, const QString &location, const QString &isp,
                         const QString &latency, const QString &hopCount);
    // 断开连接时调用：字段回空状态、跳点清空、状态回「尚未测试当前线路」。
    void clearIpDetail();

    // 「测试当前线路」按钮的忙碌态：置灰并改文案「正在测试…」。
    void setRouteTestBusy(bool busy);
    // 跳点连线开关。setShowHopRoute 用 QSignalBlocker 避免回环触发信号。
    void setShowHopRoute(bool enabled);
    bool showHopRoute() const;

    // 线路测试状态文案。error=true 时置动态属性 level="danger"。
    void setRouteStatus(const QString &text, bool error = false);

    // 跳点列表的一行。没有应答时 hasReply=false，只显示 TTL 与「无应答」。
    struct RouteHopView
    {
        int ttl = 0;
        QString address;
        QString location;
        QString rttText;
        bool hasReply = false;
    };
    void setRouteHops(const QVector<RouteHopView> &hops);
    void clearRouteHops();

    // 速度一栏。**没有真实数据源时请传 "—"**，不要传 "0 B/s" ——
    // 后者会被用户读成"测过了，真的是 0"。
    void setSpeedText(const QString &text);

    // 折线图：强调色由 MainWindow 灌入（与地图标记同一条派生命令），
    // 连接态决定它的存在感（未连接时压暗）。样本入口是 pushSpeedSample()。
    void setSparklineAccent(const QColor &color);
    void setSparklineRunning(bool running);
    void pushSpeedSample(double bytesPerSecond);
    void clearSpeedSamples();
    // 供测试取像素 / 判断"这条线到底有没有数据"。
    QWidget *sparkline() const;

    // 折叠态右侧的按钮容器：MainWindow 把「连接 / 断开」按钮塞进来。
    // 为什么不在 BottomSheet 里自己造按钮：按钮的启用状态、点击后的业务逻辑
    // 都属于 MainWindow/Controller，抽屉只负责"提供一个位置"。
    QWidget *actionHost() const { return m_actionHost; }

    // 抽屉底板与摘要区底色，alpha 由 MainWindow 按 uiOpacity 统一灌进来。
    void applyPanelAlpha(int alpha);

    // 主题切换后刷新预染色的 icon-only 图标（详情页返回）。
    void applyTheme();

    // 供父控件在 resize 后调用：按最新宿主尺寸重算几何。
    void syncGeometry();

    // ---- 动画属性（供 QPropertyAnimation 使用）----
    int sheetHeight() const { return m_targetHeight; }
    void setSheetHeight(int px);

signals:
    void snapChanged(BottomSheet::Snap snap);
    void dragStarted();
    void dragFinished();
    // 高度变化 → 父控件需要重新摆位（抽屉贴底，y 跟着变）。
    void heightChanged(int height);
    // 用户点击折叠态的「节点 + 协议」块 → 期望展开节点快捷切换界面。
    // 抽屉自身不知道节点数据，切页与列表内容由 MainWindow 决定。
    void summaryNodeClicked();
    // 点击折叠态的「连接 IP」块 → MainWindow 负责展开抽屉。
    void summaryIpBlockClicked();
    // 点击展开态的大型 IP 栏 → MainWindow 负责 showIpDetail()。
    void ipBarClicked();
    // 详情页「测试当前线路」被点击。
    void routeTestRequested();
    // 详情页「显示跳点连线」开关变化。
    void showHopRouteChanged(bool enabled);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    // 滚轮：在抽屉上滚动 → 三档之间升降（用户报"抽屉不能用鼠标滚轮拉出"）。
    // 用 angleDelta 累积而不是"一格一档"，避免高精度滚轮（触控板）一次滑很远。
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void setupUi();
    // 详情页只构建一次（构造时创建，但不入栈；见 ensureDetailPageInstalled）。
    void buildDetailPage();
    // 头部双模式切换：收起 / 贴折叠高度 → 三块摘要行；其余档位 → 大型 IP 栏。
    // 用高度阈值判断，拖动过程中也会逐帧调用（见 applyPixelHeight）。
    void syncHeaderMode();
    // 拖动区：顶部 60px（把手 + 摘要行）。超出这个区域落在内容上，交给内容自己处理。
    bool isInDragZone(const QPoint &pos) const;
    void updateCursorFor(const QPoint &pos);
    // 以像素高度直接驱动（拖动时用），会同步自身几何。
    void applyPixelHeight(int px);
    void animateTo(int targetHeight);
    void syncStackVisibility();
    // 刷新 m_contentHeight（展开档定高的依据）。见 setContentWidget()。
    void refreshContentHeight();

    static constexpr int kCollapsedHeight = 96;
    // 大型 IP 栏所在头部的高度（约 88–100px，保证大号地区代码不被裁切）。
    static constexpr int kIpBarHeight = 96;
    // 展开档在"内容高度"之外额外给的呼吸量（上下各约 12px）。
    static constexpr int kExpandedPadding = 24;
    static constexpr int kDragZoneHeight = 60;
    static constexpr int kHandleWidth = 40;
    static constexpr int kHandleHeight = 4;
    static constexpr int kHandleTopMargin = 10;

    QWidget *m_header = nullptr;         // 折叠态四块所在的一行
    QStackedWidget *m_headerStack = nullptr; // 头部双模式：摘要行 / 大型 IP 栏
    QWidget *m_summaryRow = nullptr;     // 页 0：节点 / IP / 速度三块
    QWidget *m_ipBar = nullptr;          // 页 1：大型 IP 信息栏（可点击）
    QWidget *m_nodeBlock = nullptr;      // 节点 + 协议（可点击 → 快捷切换）
    QWidget *m_ipBlock = nullptr;        // 连接 IP + 地区代码 + 延迟
    QWidget *m_speedBlock = nullptr;     // 速度 + 折线图
    QWidget *m_actionHost = nullptr;     // 第四块：连接 / 断开按钮容器
    QLabel *m_summary = nullptr;         // #sheetSummary  —— 当前节点名
    QLabel *m_protocol = nullptr;        // #sheetProtocol —— 协议
    QLabel *m_connectionIp = nullptr;    // #connectionIp  —— 连接 IP
    QLabel *m_regionCode = nullptr;      // #regionCode    —— 地区代码
    QLabel *m_connectionLatency = nullptr; // #connectionLatency —— 延迟
    QLabel *m_speed = nullptr;           // #sheetSpeed    —— 速度文案（"—" = 无数据）
    QWidget *m_sparkline = nullptr;      // #speedSparkline—— 小折线图
    QStackedWidget *m_stack = nullptr;

    // 大型 IP 栏的四个标签。
    QLabel *m_ipBarRegion = nullptr;
    QLabel *m_ipBarIp = nullptr;
    QLabel *m_ipBarLocation = nullptr;
    QLabel *m_ipBarLatency = nullptr;

    // 详情页（构建后长期持有；安装进内容栈是惰性的）。
    QWidget *m_detailPage = nullptr;
    QLabel *m_detailIp = nullptr;
    QLabel *m_detailLocation = nullptr;
    QLabel *m_detailIsp = nullptr;
    QLabel *m_detailLatency = nullptr;
    QLabel *m_detailHopCount = nullptr;
    QLabel *m_routeStatus = nullptr;
    QPushButton *m_routeTestButton = nullptr;
    QCheckBox *m_showHopSwitch = nullptr;
    QListWidget *m_hopList = nullptr;

    // 四块上的拖动 / 点击区分（节点块既要能点开切换，也要能拖着抽屉升降）。
    //   · 按下时记录起点；
    //   · 移动超过 4px 才进入拖动，避免"手抖一下"把点击吃掉；
    //   · 没进入拖动就抬起 → 节点块发 summaryNodeClicked()。
    bool m_blockPressed = false;
    bool m_blockDragging = false;
    QPoint m_blockPressGlobal;

    // 大型 IP 栏只做点击判定，不参与拖动。
    bool m_ipBarPressed = false;
    QPoint m_ipBarPressGlobal;
    // 头部当前是否处于「摘要行」模式（用于避免每帧重复改 min/max 高度）。
    bool m_headerShowsSummary = true;

    QPropertyAnimation *m_animation = nullptr;

    Snap m_snap = Snap::Collapsed;
    bool m_dragging = false;
    bool m_handleHovered = false;
    bool m_inSyncGeometry = false;
    int m_dragStartY = 0;
    int m_dragStartHeight = 0;
    int m_targetHeight = kCollapsedHeight;
    // 内容区的实际高度（展开档据此定高，见 heightForSnap）。
    // 在 setContentWidget() 与 resize 后刷新，避免每帧算布局。
    int m_contentHeight = 0;
    int m_panelAlpha = 220;
};
