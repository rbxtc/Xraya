#pragma once

#include <QWidget>

class QPropertyAnimation;
class QStackedWidget;
class QLabel;

// 可拖动的底部抽屉（BottomSheet）。
//
// 设计要点（为什么这样做）：
//   1. 抽屉浮在地图上方（父控件 MapPane 把它贴底摆放 + raise()），
//      所以它**不参与任何 QLayout**，自身高度与 y 坐标完全由自己算。
//   2. 用 maximumHeight 做动画是因为 QPropertyAnimation 只能动 Qt 属性；
//      每帧把 own geometry 同步到这个值，视觉上就是平滑长高/变矮。
//   3. 拖动时**不做动画**直接跟手，松手才吸附到最近档位：
//      拖动中加动画会出现"手指在走、面板在追"的橡皮筋感。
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

    // 折叠态那一行摘要（节点名 + 速率），由 MainWindow 更新。
    // 摘要标签的 objectName 分别是 profileName / sheetSummarySub，
    // 与 SPEC 的 #profileName 保持一致（测试按 findChild 找）。
    void setSummaryText(const QString &text);
    void setSummarySubText(const QString &subText);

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

    static constexpr int kCollapsedHeight = 96;
    static constexpr int kDragZoneHeight = 60;
    static constexpr int kHandleWidth = 40;
    static constexpr int kHandleHeight = 4;
    static constexpr int kHandleTopMargin = 10;

    QWidget *m_header = nullptr;         // 折叠态摘要行
    QWidget *m_actionHost = nullptr;     // 摘要行右侧：连接/断开按钮
    QLabel *m_summary = nullptr;
    QLabel *m_summarySub = nullptr;
    QStackedWidget *m_stack = nullptr;

    QPropertyAnimation *m_animation = nullptr;

    Snap m_snap = Snap::Collapsed;
    bool m_dragging = false;
    bool m_handleHovered = false;
    bool m_inSyncGeometry = false;
    int m_dragStartY = 0;
    int m_dragStartHeight = 0;
    int m_targetHeight = kCollapsedHeight;
    int m_panelAlpha = 220;
};
