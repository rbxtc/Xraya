#pragma once

#include <QColor>
#include <QPointF>
#include <QPolygonF>
#include <QString>
#include <QVector>
#include <QWidget>

class QPainter;

namespace Theme { struct Palette; }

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

    // ------------------------------------------------------------------
    // 连接线路 / 跳点线路
    // ------------------------------------------------------------------
    // 一个线路点。lon/lat 与 setMarker() 的约定一致：(经度, 纬度)。
    // valid == false 表示该跳没有可用坐标，绘制时只断线、不补点。
    struct RoutePoint
    {
        double lon = 0.0;
        double lat = 0.0;
        QString label;       // 起点「本机」、终点地区名或跳点序号标签
        QString ip;          // 可空
        bool valid = false;  // false = 该跳没有可用坐标；绘制时断线
    };

    // 默认起终点线路（本机 → 节点 IP 地理位置）。
    // 只有调用过本函数才会画线：未调用时 m_routeEnabled 为 false，
    // 地图上不会凭空出现强调色像素（现有标记测试依赖这一点）。
    void setRouteEndpoints(const QPointF &originLonLat, const QString &originLabel,
                           const QPointF &destinationLonLat, const QString &destinationLabel);
    void clearRoute();

    // 跳点线路：按传入顺序绘制；valid=false 的跳点只断线，不补点。
    void setRouteHops(const QVector<RoutePoint> &hops);
    void setShowHopRoute(bool enabled);
    bool showHopRoute() const { return m_showHopRoute; }
    bool hasRoute() const;
    int routeHopCount() const { return m_routeHops.size(); }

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

    // 经纬度是否落在可绘制范围内（也顺带挡住 NaN/Inf）。
    bool validLonLat(const QPointF &lonLat) const;
    // 把单个屏幕点平移到离 targetX 最近的横向世界副本上。
    // 环绕模式下同一经纬度有无数份等价副本，逐点选取最近的一份，
    // 才能避免跨整张地图的假线。
    QPointF copyNearestTo(const QPointF &screen, double targetX) const;
    // 现有节点标记是否已经画在该经纬度上（用于避免重复画终点圆点/标签）。
    bool markerCovers(const QPointF &lonLat) const;

    // 默认线路：起点空心圆、终点强调色实心点、可选的大弧线。
    // drawCurve=false 时只画端点与标签（跳点模式下保留终点标记）。
    void drawRoute(QPainter &painter, const Theme::Palette &theme, bool drawCurve);
    // 跳点线路：按数组顺序连成若干连续段，并在每个有效跳点画序号圆标。
    void drawHopRoute(QPainter &painter, const Theme::Palette &theme);

    QVector<QPolygonF> m_land;   // 每块陆地的顶点，存的是经纬度
    QPointF m_marker{-1.0, -1.0};
    QString m_markerLabel;
    // 标记的颜色语义（true=已连接）。见 setMarkerActive() 的注释。
    //
    // 默认必须是 false：坐标哨兵 (-1,-1) 恰好落在有效经纬度范围内
    // （经度 ≥ -180、纬度 ≥ -90），绘制侧只检查这个范围而不看 active 时，
    // 未连接的启动首帧会在几内亚湾画出一个点。active 是"是否真有标记"的
    // 唯一开关，setMarker() 会把它置 true。
    bool m_markerActive = false;
    // 标记的强调色：由 MainWindow::setAccentColor() 灌入（见 setAccentColor 的说明）。
    // 默认取与 Theme::defaultAccent() 一致的 Google 蓝，避免启动首帧与界面不同色。
    QColor m_accentColor{0x4c, 0x8d, 0xf6};
    double m_zoom = 1.0;
    QPointF m_pan;               // 拖动产生的像素偏移
    QPoint m_lastMouse;
    qreal m_contentOpacity = 1.0;

    // 默认线路：仅当 setRouteEndpoints() 调用过才启用。
    // 坐标哨兵 (-1,-1) 本身落在合法经纬度范围内，所以必须靠独立开关
    // m_routeEnabled 判断"有没有线路"，不能只看坐标。
    QPointF m_routeOrigin{-1.0, -1.0};
    QPointF m_routeDestination{-1.0, -1.0};
    QString m_routeOriginLabel;
    QString m_routeDestinationLabel;
    bool m_routeEnabled = false;

    // 跳点线路：数组顺序即真实顺序，序号 = 下标 + 1。
    QVector<RoutePoint> m_routeHops;
    bool m_showHopRoute = false;
};
