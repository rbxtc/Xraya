#pragma once

#include <QColor>
#include <QWidget>

class QPropertyAnimation;
class QStackedWidget;
class QLabel;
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
// 折叠态摘要行的排布（用户指定，2026-11-28）
// ============================================================================
//   |当前节点 | 协议 | 当前速度 + 小折线图 | 连接按钮|
//
//   为什么是这四格、且按这个顺序：折叠态只有 96px（一行），它要回答的是
//   用户扫一眼就想知道的三件事 ——「连的是谁」(节点名)、「用什么连的」(协议)、
//   「现在跑不跑」(速度)，最后才是动作按钮。改动前这里放的是
//   `↓ 0 B/s   ↑ 0 B/s` 这段**硬编码假数据**（README 已知限制第 1 条），
//   既没有协议、也没有真实速率 —— 用户看到的"消息太少"指的就是这个。
//
//   速率（2026-11-28 起）有真实数据源：`xray api statsquery` 子进程，
//   由 src/xray/StatsPoller 每秒采一次。但**"查不到"仍是一个必须表达的
//   状态**：折线图控件 SpeedSparkline 在**没有样本**时画一条平底纹，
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
    //   抽屉只服务主界面，内容区实际只有一页。
    //
    //   为什么不干脆把 QStackedWidget 换成裸 QWidget：
    //     QStackedWidget 在这里还负责"折叠时整块藏起内容"（syncStackVisibility）
    //     与"内容不参与把手/摘要行布局计算"这两件几何事；换掉要重写那段逻辑，
    //     收益为零。索引接口保留但**只有 0**，调用方别再往里加页。
    void setContentWidget(QWidget *widget);
    QStackedWidget *contentStack() const { return m_stack; }
    void setContentIndex(int index);
    int contentCount() const;

    // 折叠态摘要行（用户指定的四格排布）：
    //   |当前节点 | 协议 | 当前速度 + 小折线图 | 连接按钮|
    //
    // objectName 一览（测试与 QSS 都按它们找，改名要同步 tests/gui/test_gui.cpp）：
    //   #sheetSummary    —— 当前节点名（保留旧名，SPEC 的 #profileName 另有其人）
    //   #sheetProtocol   —— 协议（如 "VLESS"、"Trojan"），没选节点时是 "—"
    //   #sheetSpeed      —— 速度文案；**目前没有真实数据源**，调用方传 "—"
    //   #speedSparkline  —— 小折线图（无样本时画平底纹，见 SpeedSparkline.h）
    //
    // 为什么把 setSummaryText 留着不改名：它是既有调用点（MainWindow 里 3 处）
    // 与测试都在用的名字，改名的收益只有"更整齐"，代价是同步两处 ——— 不划算。
    void setSummaryText(const QString &text);

    // 协议一栏。空串按 "—" 显示（没选节点时不该留一片空白）。
    void setProtocolText(const QString &protocol);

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
    // 展开档在"内容高度"之外额外给的呼吸量（上下各约 12px）。
    static constexpr int kExpandedPadding = 24;
    static constexpr int kDragZoneHeight = 60;
    static constexpr int kHandleWidth = 40;
    static constexpr int kHandleHeight = 4;
    static constexpr int kHandleTopMargin = 10;

    QWidget *m_header = nullptr;         // 折叠态摘要行
    QWidget *m_actionHost = nullptr;     // 摘要行右侧：连接/断开按钮
    QLabel *m_summary = nullptr;         // #sheetSummary  —— 当前节点名
    QLabel *m_protocol = nullptr;        // #sheetProtocol —— 协议
    QLabel *m_speed = nullptr;           // #sheetSpeed    —— 速度文案（"—" = 无数据）
    QWidget *m_sparkline = nullptr;      // #speedSparkline—— 小折线图
    QStackedWidget *m_stack = nullptr;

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
