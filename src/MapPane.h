#pragma once

#include <QVariantAnimation>
#include <QWidget>

class MapView;
class BottomSheet;

// 右侧主区域容器：地图铺满 + 抽屉浮动遮挡。
//
// 为什么不用 QVBoxLayout 把地图和抽屉上下排开：
//   那样会变成「上下分割」——抽屉会压缩地图的高度，地图就只剩上半屏。
//   用户要的是「地图铺满整个右侧，抽屉浮在上面遮住下半部分」。
//   所以这里地图 setGeometry(rect()) 铺满，抽屉手工定位到贴底，
//   再用 raise() 保证抽屉在地图之上（实测 raise 方案 grab() 能正确合成）。
//
// 注意：这里**不**使用 QStackedLayout::StackAll —— 实测它 grab() 只拿到最底层，
//   三层几何都对但合成失败（见 /tmp/qtverify/test5.cpp 方案 B）。
class MapPane : public QWidget
{
    Q_OBJECT

public:
    explicit MapPane(QWidget *parent = nullptr);

    MapView *mapView() const { return m_map; }
    BottomSheet *bottomSheet() const { return m_sheet; }

    // 顶部浮动信息卡（Proton VPN 风格）：贴在右上角，不参与布局高度计算，
    // 只是浮在地图之上。传 nullptr 表示不显示。
    // 为什么做成"插槽"而不是固定内容：卡片里放什么由 MainWindow 决定，
    // MapPane 只管位置与层级。
    void setTopCard(QWidget *card);

    // 抽屉左侧让位（F4：侧栏改成浮层后，抽屉不能压在侧栏下方）。
    //
    // 为什么需要这个接口：
    //   侧栏原来是 QHBoxLayout 里的一列（占 64px 布局宽度），抽屉从 x=0 铺满窗口，
    //   两者互不重叠。改成 overlay 之后地图与抽屉都拿到**整个窗口宽度**，抽屉
    //   会盖住侧栏 —— 视觉上是"侧栏被压在抽屉下面"，点击也被抽屉吃掉。
    //   UI.md §7 原规则是「抽屉 left = 64 + 12 + 12 = 88」，即在抽屉左侧留出
    //   一条能看到地图的缝隙，侧栏因此始终浮在最上面。
    //   本轮用户改选「浮层但贴左侧边」：侧栏贴死左边（x=0）、外圈空隙归零，
    //   于是让位量变成 64（= 侧栏宽 64 + 左缝 0 + 间距 0）。接口本身不变 ——
    //   这里只吃一个像素数，具体多少由 MainWindow 决定。
    //
    // 让位量由 MainWindow 计算（它才知道侧栏宽度与浮层外边距），MapPane 只负责
    // "贴底 + 让出左侧 inset" 这两件几何事，不重复定义侧栏尺寸。
    void setOverlayLeftInset(int pixels);
    int overlayLeftInset() const { return m_overlayLeftInset; }

    // 地图只在「主界面」显示（用户要求）。
    // 切到节点/日志/设置页时地图淡出，只留抽屉 —— 避免"每个界面都顶着一张地图"
    // 那种喧宾夺主的观感，也让内容页有干净的阅读底。
    // 不用 hide() 而用透明度过渡：hide() 会让抽屉下面的壁纸直接露出来，
    // 从"地图"切到"纯色"太跳；淡出到 0 是同一套视觉语言的延续。
    void setMapVisible(bool visible, bool animate = true);
    // 顶部卡片跟着地图一起显隐：它挂在 MapPane 上而不是 MapView 里，
    // 所以 setMapVisible 不会自动带上它。
    void setTopCardVisible(bool visible);
    bool isMapVisible() const { return m_mapVisible; }

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void layoutChildren();
    void positionSheet();
    void positionTopCard();   // 顶部浮动卡片的定位（右上角，随窗口尺寸重算）

    MapView *m_map = nullptr;
    BottomSheet *m_sheet = nullptr;
    QWidget *m_topCard = nullptr;
    bool m_mapVisible = true;
    qreal m_animOpacity = 1.0;
    QVariantAnimation *m_opacityAnim = nullptr;
    // 抽屉左侧让位量（px）。0 = 老行为（抽屉从 x=0 铺满）。
    // F4 之后 MainWindow 会设它；侧栏贴左边之后是 64 = 侧栏 64 + 左缝 0 + 间距 0。
    int m_overlayLeftInset = 0;
};
