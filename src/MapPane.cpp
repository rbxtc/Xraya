#include "MapPane.h"

#include "BottomSheet.h"
#include "MapView.h"

#include <QResizeEvent>

MapPane::MapPane(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("mapPane"));

    // 地图：铺满整个右侧列（从顶端到底端），半透明露出壁纸。
    m_map = new MapView(this);

    // 抽屉：浮在地图上，贴底。构造顺序决定了初始 z-order，
    // 但下面仍然显式 raise() —— 不依赖创建顺序这种隐式约定。
    m_sheet = new BottomSheet(this);
    m_sheet->raise();

    // 抽屉每帧改高度时（拖动 / 吸附动画），都要重新贴底摆放。
    connect(m_sheet, &BottomSheet::heightChanged, this, [this](int) { positionSheet(); });

    // 父控件自己不画背景 —— 背景是 MainWindow 的 WallpaperHost，
    // 这里保持透明，壁纸才能透上来。
    setAutoFillBackground(false);

    layoutChildren();
}

void MapPane::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    layoutChildren();
}

void MapPane::setMapVisible(bool visible, bool animate)
{
    m_mapVisible = visible;

    // 先停掉可能在跑的过场动画，再决定要怎么过渡。
    //
    // 这是本次修的一个真 bug（测试里表现为"偶发蓝像素=0"）：
    //   切到节点页 → setMapVisible(false) 起一段 1.0 → 0.0 的淡出动画；
    //   若用户在 180ms 内就切回主界面 → setMapVisible(true)，
    //   此时 m_animOpacity 还是 1.0（动画第一帧还没跑），于是
    //   from == to == 1.0 走下面的提前返回分支：直接把透明度设成 1.0，
    //   **但那段淡出动画没有被停**，它继续一帧帧把透明度拖向 0。
    //   结果：地图明明"可见"（isMapVisible() == true），却整块画不出来，
    //   直到用户再切一次页才恢复 —— 用户看到的是"地图没了、一片黑"。
    //   快速点两下侧栏就能复现，所以必须在入口处无条件 stop()。
    if (m_opacityAnim)
        m_opacityAnim->stop();

    // 用 MapView 自己的内容透明度做过渡，而不是 hide()。
    //   · 与"地图透明度"设置（m_contentOpacity）是同一个通道，
    //     所以切换页面和用户手动调透明度用的是同一套渲染路径，不会打架。
    //   · 用 QPropertyAnimation 动一个自定义属性不划算（MapView 没有暴露
    //     可动画的 Q_PROPERTY），这里用 QVariantAnimation 每帧喂 opacity，
    //     实现上更直接，也不改动 MapView 的接口。
    const qreal from = m_animOpacity;
    const qreal to = visible ? 1.0 : 0.0;
    if (qFuzzyCompare(from, to)) {
        // 终点已达成：直接落到目标值，并把动画用的镜像值同步过去，
        // 否则下一次过渡会从一个"动画自认为的位置"算起，出现跳变。
        m_animOpacity = to;
        m_map->setContentOpacity(to);
        return;
    }

    if (!m_opacityAnim) {
        m_opacityAnim = new QVariantAnimation(this);
        m_opacityAnim->setDuration(animate ? 180 : 0);
        m_opacityAnim->setEasingCurve(QEasingCurve::OutCubic);
        connect(m_opacityAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
            m_animOpacity = v.toReal();
            m_map->setContentOpacity(m_animOpacity);
        });
    }
    m_opacityAnim->stop();
    m_opacityAnim->setStartValue(from);
    m_opacityAnim->setEndValue(to);
    m_opacityAnim->start();
}

void MapPane::setOverlayLeftInset(int pixels)
{
    // 负数没有意义（抽屉会跑到宿主左边外面），统一夹到 0。
    // 上界夹到宿主宽度的 40%：窗口极窄时不至于把抽屉压成一条缝。
    const int maxInset = qMax(0, width() * 40 / 100);
    const int clamped = qBound(0, pixels, maxInset);
    if (clamped == m_overlayLeftInset)
        return;
    m_overlayLeftInset = clamped;
    positionSheet();
}

void MapPane::layoutChildren()
{
    if (!m_map || !m_sheet)
        return;

    // 地图永远铺满整个区域：抽屉遮住它，但不改变它的大小。
    // 这一点是本次需求的要害 —— 地图是"背景"，不是"上半屏"。
    // F4 之后这个"区域"就是**整个窗口**（侧栏浮在上面，不再切掉 64px）。
    m_map->setGeometry(rect());

    // 宿主尺寸变了，抽屉要按新的百分比重算档位高度，然后重新贴底。
    m_sheet->syncGeometry();
    positionSheet();
    m_sheet->raise();
}

void MapPane::positionSheet()
{
    if (!m_sheet)
        return;
    // 抽屉贴底：y = 宿主高 - 抽屉高，宽度 = 宿主宽 - 左侧让位。
    // 不放进 QVBoxLayout 是因为那会变成"上下分割"，地图会被压缩到上半屏 ——
    // 用户要的是抽屉**浮在**地图上遮住下半部分。
    const int sheetHeight = m_sheet->height();
    const int sheetWidth = qMax(0, width() - m_overlayLeftInset);
    m_sheet->move(m_overlayLeftInset, qMax(0, height() - sheetHeight));
    m_sheet->resize(sheetWidth, sheetHeight);
}
