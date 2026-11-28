#pragma once

#include <QColor>
#include <QPointF>
#include <QPolygonF>
#include <QString>
#include <QVector>
#include <QWidget>

// 世界地图控件：绘制陆地轮廓，并标出当前节点的地理位置。
// 支持滚轮缩放、左键拖动平移。
class MapView : public QWidget
{
    Q_OBJECT

public:
    explicit MapView(QWidget *parent = nullptr);

    // lonLat 为 (经度, 纬度)。传 (-1,-1) 表示清除标记。
    void setMarker(const QPointF &lonLat, const QString &label);

    // 标记的"连接态"。
    //   true  = 已连接：强调色圆点 + 光晕
    //   false = 未连接：**整段不画**（连灰点都不画）
    //
    // 为什么未连接时不能留一个灰点（用户明确要求）：
    //   旧实现是"断开后把点转灰、位置仍然标着"，理由是"位置是事实，别让用户
    //   以为节点丢了"。但实际观感是"根本还没连，地图上却已经有个点标着某个
    //   国家"，比"选过的城市没显示"更容易被误读成"已经连上了这个节点"。
    //   位置信息现在由抽屉摘要与顶部卡片承担（那里写着节点名与 host:port），
    //   地图只表达一件事：**连接落在哪里**。
    //
    // 语义仍是"状态位 + 幂等 setter"，只是 render 侧把未连接当作"没有标记"。
    // 这样"先选节点、后连接"的顺序天然正确：选节点时写入坐标但状态为 false
    // （不显示），Connected 回调置 true 才画出来。
    void setMarkerActive(bool active);
    bool markerActive() const { return m_markerActive; }

    // 把指定经纬度移到视口中心并适度放大。
    // 用户要求"地图自动居中到节点所在地"：节点在美国时不该还盯着欧亚大陆看。
    // zoom 传 <=0 表示用默认放大级别（3.0x，足以看清一个国家）。
    void centerOn(double lon, double lat, double zoom = 0.0);
    void clearMarker();

    // 地图内容整体透明度（0.0–1.0）。
    //
    // 为什么不用 QGraphicsOpacityEffect：
    //   那个 effect 走的是「离屏 pixmap 渲染 → 再合成」的路线，全屏地图每帧
    //   要多一次约 1280×800×4B 的分配 + blit，拖动时是纯浪费；
    //   而 painter.setOpacity() 就是同一趟绘制里的 alpha 混合，零额外开销。
    void setContentOpacity(qreal opacity);
    qreal contentOpacity() const { return m_contentOpacity; }

    // 地图标记的强调色（UI-STYLE.md §1.3 尾段 / F7）。
    //
    // 为什么必须有这个接口：标记是**全屏唯一的一个彩色点**，而应用其余部分的
    // 强调色由 MainWindow::setAccentColor() 通过替换 QSS 文本控制 —— 地图是自绘
    // 的，不经过 QSS，于是用户把强调色改成翠绿后，界面全绿、地图上仍是蓝点，
    // 看起来像"换色只换了一半"。实测的旧值 #3F8CF0/#5A9DF5/#D2E8FC 是 Theme.cpp
    // 遗留的旧色板蓝，与 QSS 的紫罗兰从一开始就不是一套。
    //
    // 不改任何已有签名：这是**新增**的 setter，默认值仍是旧蓝，
    // 因此 MapView 单独使用（测试 / 预览）时行为不变。
    // 派生规则（光晕/圆点/描边三档）在 .cpp 里由传入色统一算出，
    // 不要求调用方传三个颜色 —— 传得越多，越容易漏传一处而半蓝半绿。
    void setAccentColor(const QColor &color);
    QColor accentColor() const { return m_accentColor; }

protected:
    void paintEvent(QPaintEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    void loadLandmass();
    // 约束平移量：
    //   · 横向（经度）：对 worldW 取模，实现无限环绕
    //   · 纵向（纬度）：钳制在合理范围，避免把地图拖到只剩极区空白
    void clampPan();

    // 经纬度 → 归一化 [0,1] 平面坐标（墨卡托投影）
    QPointF project(double lon, double lat) const;
    // 归一化坐标 → 屏幕像素
    QPointF toScreen(const QPointF &normalized) const;

    QVector<QPolygonF> m_land;   // 每块陆地的顶点，存的是经纬度
    QPointF m_marker{-1.0, -1.0};
    QString m_markerLabel;
    // 标记的颜色语义（true=已连接）。见 setMarkerActive() 的注释。
    bool m_markerActive = true;
    // 标记的强调色：由 MainWindow::setAccentColor() 灌入（见 setAccentColor 的说明）。
    // 默认取旧色板蓝 #3F8CF0，保证"没人调过"时渲染结果与改动前完全一致。
    QColor m_accentColor{0x3f, 0x8c, 0xf0};
    double m_zoom = 1.0;
    QPointF m_pan;               // 拖动产生的像素偏移
    QPoint m_lastMouse;
    qreal m_contentOpacity = 1.0;
};
