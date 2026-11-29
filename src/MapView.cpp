#include "MapView.h"

#include "Theme.h"

#include <QFile>
#include <QFontMetricsF>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QLinearGradient>

#include <cmath>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>
#include <QtMath>

namespace {

// 墨卡托投影在极区会让纬度趋于无穷，因此限制到 ±85°。
constexpr double kMaxLatitude = 85.0;

double wrapLongitude(double lon)
{
    while (lon > 180.0)
        lon -= 360.0;
    while (lon < -180.0)
        lon += 360.0;
    return lon;
}

} // namespace

MapView::MapView(QWidget *parent)
    : QWidget(parent)
{
    setMinimumSize(360, 240);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);
    setCursor(Qt::OpenHandCursor);
    // 地图是「铺满右侧列的背景层」，不能有自己的一块不透明底板，
    // 否则壁纸永远透不出来。这里显式关掉自动填充背景。
    setAutoFillBackground(false);
    setAttribute(Qt::WA_OpaquePaintEvent, false);
    loadLandmass();
}

void MapView::loadLandmass()
{
    QFile file(QStringLiteral(":/map/world.json"));
    if (!file.open(QIODevice::ReadOnly))
        return;

    // 数据格式：points 是所有顶点拍平的一维经纬度数组，starts 是每块陆地的起点索引。
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    const QJsonArray points = root.value(QStringLiteral("points")).toArray();
    const QJsonArray starts = root.value(QStringLiteral("starts")).toArray();

    const int totalPoints = points.size() / 2;
    m_land.reserve(starts.size());

    for (int i = 0; i + 1 < starts.size(); ++i) {
        const int from = starts.at(i).toInt();
        const int to = qMin(starts.at(i + 1).toInt(), totalPoints);

        QPolygonF polygon;
        polygon.reserve(to - from);
        for (int p = from; p < to; ++p)
            polygon << QPointF(points.at(p * 2).toDouble(), points.at(p * 2 + 1).toDouble());

        if (polygon.size() >= 3)
            m_land.append(polygon);
    }
}

QPointF MapView::project(double lon, double lat) const
{
    lon = wrapLongitude(lon);
    lat = qBound(-kMaxLatitude, lat, kMaxLatitude);

    const double x = (lon + 180.0) / 360.0;
    const double rad = qDegreesToRadians(lat);
    const double mercator = qLn(qTan(M_PI / 4.0 + rad / 2.0));
    const double maxMercator = qLn(qTan(M_PI / 4.0 + qDegreesToRadians(kMaxLatitude) / 2.0));
    const double y = 0.5 - mercator / (2.0 * maxMercator);
    return QPointF(x, y);
}

QPointF MapView::toScreen(const QPointF &normalized) const
{
    const double baseW = width();
    const double baseH = height();
    const double w = baseW * m_zoom;
    const double h = baseH * m_zoom;

    // 以控件中心为缩放中心，再叠加拖动偏移。
    const double originX = (baseW - w) / 2.0 + m_pan.x();
    const double originY = (baseH - h) / 2.0 + m_pan.y();
    return QPointF(originX + normalized.x() * w, originY + normalized.y() * h);
}

bool MapView::validLonLat(const QPointF &lonLat) const
{
    // std::isfinite 挡掉 NaN/Inf（上游解析失败时可能传进来）；
    // 经纬度范围与 project() 的约定保持一致。
    return std::isfinite(lonLat.x()) && std::isfinite(lonLat.y())
        && lonLat.x() >= -180.0 && lonLat.x() <= 180.0
        && lonLat.y() >= -90.0 && lonLat.y() <= 90.0;
}

QPointF MapView::copyNearestTo(const QPointF &screen, double targetX) const
{
    const double worldW = width() * m_zoom;
    if (worldW <= 1.0)
        return screen;
    // 第 k 份副本的 x = screen.x() + k*worldW，取离 targetX 最近的那份。
    const double k = std::round((targetX - screen.x()) / worldW);
    return QPointF(screen.x() + k * worldW, screen.y());
}

bool MapView::markerCovers(const QPointF &lonLat) const
{
    if (!m_markerActive || !validLonLat(m_marker) || !validLonLat(lonLat))
        return false;
    // 经度差要过一遍环绕（179.9 与 -179.9 实际只差 0.2°）。
    const double dLon = std::abs(wrapLongitude(m_marker.x() - lonLat.x()));
    return dLon < 0.02 && std::abs(m_marker.y() - lonLat.y()) < 0.02;
}

void MapView::setMarker(const QPointF &lonLat, const QString &label)
{
    m_marker = lonLat;
    m_markerLabel = label;
    // 打点即"这里有一条活跃的连接"：重置为活跃态，断开时再由
    // setMarkerActive(false) 显式隐藏。理由见 MapView.h 里的说明。
    //
    // 注意：**只有活跃态才会真的画出来**（见 paintEvent）。
    // 未连接时连灰点都不画 —— 用户明确要求"没连接就别在地图上显示定位点"。
    m_markerActive = true;
    update();
}

void MapView::setMarkerActive(bool active)
{
    // 幂等：状态机每次 Connected/Disconnected 都可能重入，值没变就不必重绘。
    // 但**不能**在"没有标记"时提前返回 —— 状态位必须记住，
    // 否则"先断开、后选节点"的顺序会让新标记错误地亮成已连接色。
    if (m_markerActive == active)
        return;
    m_markerActive = active;
    update();
}

void MapView::setAccentColor(const QColor &color)
{
    // F7：地图标记跟随强调色。**只是新增接口，不改任何已有签名**。
    //
    // 为什么标记必须跟色（而不是留旧蓝）：标记是全屏唯一的彩色点，是"改色生效了"
    // 最容易被用户盯住的地方。若它不跟，用户把强调色改成翠绿后会看到
    // "界面全绿、地图上仍是蓝点"，观感就是上一轮那个"换色只换一半"的 bug 复活。
    //
    // 传进来的颜色可能是任意用户色，所以这里做**合法性 + 兜底**：
    //   无效色直接忽略（保持当前色），绝不让地图画出一个黑色/透明点。
    if (!color.isValid())
        return;
    if (m_accentColor == color)
        return;   // 幂等：换色入口可能被重复调用（启动灌值 + 用户点击）
    m_accentColor = color;
    update();
}

void MapView::setRouteEndpoints(const QPointF &originLonLat, const QString &originLabel,
                                const QPointF &destinationLonLat, const QString &destinationLabel)
{
    m_routeOrigin = originLonLat;
    m_routeDestination = destinationLonLat;
    m_routeOriginLabel = originLabel;
    m_routeDestinationLabel = destinationLabel;
    // 只要调用过就开启；坐标是否可用在绘制时再校验（hasRoute()）。
    // 这样上游可以先设坐标、后补有效值，不必反复开关。
    m_routeEnabled = true;
    update();
}

void MapView::clearRoute()
{
    m_routeOrigin = QPointF(-1.0, -1.0);
    m_routeDestination = QPointF(-1.0, -1.0);
    m_routeOriginLabel.clear();
    m_routeDestinationLabel.clear();
    m_routeHops.clear();
    m_routeEnabled = false;
    m_showHopRoute = false;
    update();
}

void MapView::setRouteHops(const QVector<RoutePoint> &hops)
{
    m_routeHops = hops;
    update();
}

void MapView::setShowHopRoute(bool enabled)
{
    if (m_showHopRoute == enabled)
        return;
    m_showHopRoute = enabled;
    update();
}

bool MapView::hasRoute() const
{
    // 默认线路是否真正可画：开关打开且两端坐标都合法。
    return m_routeEnabled && validLonLat(m_routeOrigin) && validLonLat(m_routeDestination);
}

void MapView::centerOn(double lon, double lat, double zoom)
{
    // 目标放大级别：默认 3x —— 全世界视图下 3 倍刚好把一个国家拉到半个屏幕，
    // 再大就只剩城市了；再小则看不出移动。
    const double targetZoom = zoom > 0.0 ? zoom : 3.0;
    m_zoom = qBound(1.0, targetZoom, 8.0);

    // 计算该经纬度在 zoom=1、pan=0 时的屏幕坐标，再换算需要的平移量，
    // 使它的落点正好在视口中心。
    //   toScreen 的公式：origin + normalized * (size * zoom)，
    //   其中 origin = (size - size*zoom)/2 + pan
    //   令 toScreen(n) == size/2，解出 pan。
    const QPointF n = project(lon, lat);
    const double w = width() * m_zoom;
    const double h = height() * m_zoom;
    const double centeredOriginX = width() / 2.0 - n.x() * w;
    const double centeredOriginY = height() / 2.0 - n.y() * h;
    m_pan = QPointF(centeredOriginX - (width() - w) / 2.0,
                    centeredOriginY - (height() - h) / 2.0);

    // 同样要过一遍约束：高纬度节点（如北欧）直接算出来的 panY 可能把
    // 地图顶部拖到视口外，表现为"上面一条空白"。
    clampPan();

    update();
}

void MapView::clearMarker()
{
    m_marker = QPointF(-1.0, -1.0);
    m_markerLabel.clear();
    // 同时清掉"活跃"状态位。
    //
    // 这是自测抓出来的真 bug：原来只清坐标、不动 m_markerActive，于是
    // "清掉标记"之后 markerActive() 仍然返回 true。绘制侧因为坐标是 (-1,-1)
    // 不会画东西，所以肉眼看不出来 —— 但状态位在说谎，任何依赖它做判断的
    // 地方（以及测试里的断言）都会被带偏。没有标记就不该有"标记是活跃的"。
    m_markerActive = false;
    update();
}

void MapView::setContentOpacity(qreal opacity)
{
    const qreal clamped = qBound(0.0, opacity, 1.0);
    if (qFuzzyCompare(clamped, m_contentOpacity))
        return;
    m_contentOpacity = clamped;
    update();
}

void MapView::clampPan()
{
    const double worldW = width() * m_zoom;
    const double worldH = height() * m_zoom;

    // 横向：环绕。把 pan.x 收进 [0, worldW)，配合多份绘制就是无限。
    if (worldW > 1.0) {
        while (m_pan.x() >= worldW)
            m_pan.rx() -= worldW;
        while (m_pan.x() < 0.0)
            m_pan.rx() += worldW;
    } else {
        m_pan.rx() = 0.0;
    }

    // 纵向：不环绕，但要防止把地图拖出视口。
    //
    // 允许的 pan.y 范围推导：
    //   originY = (H - worldH)/2 + panY
    //   地图顶部 originY 不能低于 0（否则上方露白）
    //   地图底部 originY + worldH 不能高于 H（否则下方露白）
    // 但 zoom == 1 时 worldH == H，此时 panY 必须为 0（否则必定露白）。
    // 放大后（worldH > H）才有可拖空间：panY ∈ [-(worldH-H)/2, (worldH-H)/2]。
    if (worldH > height() + 0.5) {
        const double limit = (worldH - height()) / 2.0;
        m_pan.ry() = qBound(-limit, m_pan.y(), limit);
    } else {
        m_pan.ry() = 0.0;
    }
}

void MapView::drawRoute(QPainter &painter, const Theme::Palette &theme, bool drawCurve)
{
    if (!hasRoute())
        return;

    // 起点先选离视口中心最近的横向副本；终点再选离起点最近的一份。
    // 逐点选副本是避免"从东经 170° 画到西经 170° 却横跨整张地图"的关键。
    const QPointF origin = copyNearestTo(
        toScreen(project(m_routeOrigin.x(), m_routeOrigin.y())), width() / 2.0);
    const QPointF destination = copyNearestTo(
        toScreen(project(m_routeDestination.x(), m_routeDestination.y())), origin.x());

    const QColor accent = m_accentColor;
    const QColor lineColor(accent.red(), accent.green(), accent.blue(), 200);
    const QColor glowColor(accent.red(), accent.green(), accent.blue(), 50);

    if (drawCurve) {
        const QPointF delta = destination - origin;
        const double length = std::hypot(delta.x(), delta.y());
        if (length > 1.5) {
            // 法线统一取"向上"的一侧，弧线像一条悬在地图上的连线，而不是直尺线。
            QPointF normal(-delta.y() / length, delta.x() / length);
            if (normal.y() > 0.0)
                normal = -normal;
            const double bend = qMin(length * 0.18, 90.0);
            const QPointF control = (origin + destination) / 2.0 + normal * bend;

            QPainterPath path(origin);
            path.quadTo(control, destination);

            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(glowColor, 6.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPath(path);
            painter.setPen(QPen(lineColor, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPath(path);
        }
    }

    // 起点：空心圆 + 光晕。空心是为了与终点的实心强调色点形成语义区分。
    painter.setPen(Qt::NoPen);
    painter.setBrush(glowColor);
    painter.drawEllipse(origin, 9.0, 9.0);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(lineColor, 2.0));
    painter.drawEllipse(origin, 5.0, 5.0);

    // 终点：若现有节点标记已经画在同一位置，直接复用，避免同色圆点叠出脏边。
    const bool markerAtDestination = markerCovers(m_routeDestination);
    if (!markerAtDestination) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(accent.red(), accent.green(), accent.blue(), 40));
        painter.drawEllipse(destination, 14.0, 14.0);
        painter.setBrush(QColor(accent.red(), accent.green(), accent.blue(), 90));
        painter.drawEllipse(destination, 8.0, 8.0);
        painter.setBrush(accent);
        painter.setPen(QPen(accent.lighter(145), 1.5));
        painter.drawEllipse(destination, 4.5, 4.5);
    }

    // 标签：小号，复用标记标签的圆角底板与主题色。
    QFont font = painter.font();
    font.setPointSize(9);
    painter.setFont(font);
    const QFontMetricsF metrics(font);
    const QRectF viewport(this->rect());

    auto drawLabel = [&](const QRectF &box, const QString &text) {
        if (text.isEmpty() || !viewport.intersects(box))
            return;
        painter.setPen(Qt::NoPen);
        painter.setBrush(theme.mapLabelBg);
        painter.drawRoundedRect(box, 5, 5);
        painter.setPen(QPen(theme.mapLabelBorder, 1.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(box, 5, 5);
        painter.setPen(theme.mapLabelText);
        painter.drawText(box, Qt::AlignCenter, text);
    };

    // 终点标签优先；标记已在终点且自带标签时不再重复画一份。
    QRectF destinationBox;
    bool hasDestinationBox = false;
    if (!(markerAtDestination && !m_markerLabel.isEmpty())
        && !m_routeDestinationLabel.isEmpty()) {
        const QRectF textRect = metrics.boundingRect(m_routeDestinationLabel);
        destinationBox = QRectF(destination.x() + 12.0,
                                destination.y() - (textRect.height() + 6.0) / 2.0,
                                textRect.width() + 12.0, textRect.height() + 6.0);
        if (destinationBox.right() > width() - 2.0)
            destinationBox.moveLeft(destination.x() - 12.0 - destinationBox.width());
        hasDestinationBox = true;
        drawLabel(destinationBox, m_routeDestinationLabel);
    }

    // 起点标签放在点上方；与终点标签冲突时继续上移，极端情况下改放点下方。
    const QString originText = m_routeOriginLabel.isEmpty()
        ? QStringLiteral("本机") : m_routeOriginLabel;
    const QRectF originTextRect = metrics.boundingRect(originText);
    QRectF originBox(origin.x() - (originTextRect.width() + 12.0) / 2.0,
                     origin.y() - 14.0 - (originTextRect.height() + 6.0),
                     originTextRect.width() + 12.0, originTextRect.height() + 6.0);
    if (hasDestinationBox && originBox.intersects(destinationBox))
        originBox.moveBottom(destinationBox.top() - 4.0);
    if (originBox.top() < 2.0)
        originBox.moveTop(origin.y() + 14.0);
    drawLabel(originBox, originText);
}

void MapView::drawHopRoute(QPainter &painter, const Theme::Palette &theme)
{
    if (!m_showHopRoute)
        return;

    int validCount = 0;
    for (const RoutePoint &hop : m_routeHops) {
        if (hop.valid && validLonLat(QPointF(hop.lon, hop.lat)))
            ++validCount;
    }
    // 少于两个可用点就没有线段可画；但不清空线路数据，默认线路由调用方决定去留。
    if (validCount < 2)
        return;

    const int count = m_routeHops.size();
    QVector<QPointF> screen(count);
    QVector<bool> drawable(count, false);

    // 逐点选择横向副本：段首选视口中心附近，段内选离上一个有效点最近的一份。
    // 遇到无效点就复位 inSegment，下一段重新从视口中心开始 —— 绝不跨缺失跳连线。
    QPointF previous;
    bool inSegment = false;
    for (int i = 0; i < count; ++i) {
        const RoutePoint &hop = m_routeHops.at(i);
        const QPointF lonLat(hop.lon, hop.lat);
        if (!hop.valid || !validLonLat(lonLat)) {
            inSegment = false;
            continue;
        }
        const QPointF base = toScreen(project(hop.lon, hop.lat));
        const QPointF point = inSegment
            ? copyNearestTo(base, previous.x())
            : copyNearestTo(base, width() / 2.0);
        screen[i] = point;
        drawable[i] = true;
        previous = point;
        inSegment = true;
    }

    const QColor accent = m_accentColor;
    const QColor lineColor(accent.red(), accent.green(), accent.blue(), 200);
    const QColor glowColor(accent.red(), accent.green(), accent.blue(), 50);

    // 连续有效段：只有相邻两点都有效才连线；无效点天然把路径切断。
    QPainterPath path;
    for (int i = 0; i < count; ++i) {
        if (!drawable.at(i))
            continue;
        if (i == 0 || !drawable.at(i - 1))
            path.moveTo(screen.at(i));
        else
            path.lineTo(screen.at(i));
    }

    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(glowColor, 6.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPath(path);
    painter.setPen(QPen(lineColor, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPath(path);

    // 每个有效跳点：小圆点 + 序号圆标（序号 = 数组下标 + 1，保持真实顺序）。
    QFont font = painter.font();
    font.setPointSize(7);
    painter.setFont(font);
    const QFontMetricsF metrics(font);
    const QRectF viewport(this->rect());

    for (int i = 0; i < count; ++i) {
        if (!drawable.at(i))
            continue;
        const QPointF point = screen.at(i);

        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(accent.red(), accent.green(), accent.blue(), 70));
        painter.drawEllipse(point, 6.0, 6.0);
        painter.setBrush(accent);
        painter.setPen(QPen(accent.lighter(145), 1.0));
        painter.drawEllipse(point, 3.0, 3.0);

        const QString number = QString::number(i + 1);
        const QRectF textRect = metrics.boundingRect(number);
        const double radius = qMax(textRect.width(), textRect.height()) / 2.0 + 4.0;
        const QPointF badge = point + QPointF(10.0, -10.0);
        const QRectF badgeBox(badge.x() - radius, badge.y() - radius,
                              radius * 2.0, radius * 2.0);
        if (!viewport.intersects(badgeBox))
            continue;

        painter.setPen(Qt::NoPen);
        painter.setBrush(theme.mapLabelBg);
        painter.drawEllipse(badgeBox);
        painter.setPen(QPen(theme.mapLabelBorder, 1.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(badgeBox);
        painter.setPen(theme.mapLabelText);
        painter.drawText(badgeBox, Qt::AlignCenter, number);
    }
}

void MapView::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)

    // 0% 时直接不画：既省 CPU，也保证「地图完全隐形、只剩壁纸」是真正的干净状态
    // （否则 antialiasing 会在边缘留下极浅的残留像素）。
    if (m_contentOpacity <= 0.001)
        return;

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    // 所有颜色从当前主题取：深色 / 浅色切换时，MainWindow 只需要 update()，
    // 不必再逐个 setter 灌色。地图是自绘的，QSS 管不到它。
    const Theme::Palette &theme = Theme::palette();

    // ★ 一行控制整层 alpha：海洋底、网格、陆地、标记**全部**跟着变，
    //   不需要逐个改颜色里的 alpha 值（那样每个颜色都得乘一遍，容易漏）。
    painter.setOpacity(m_contentOpacity);

    // 海洋底：垂直渐变而非纯色 —— 大片单色会让画面发闷、没有纵深。
    // 深色主题是"从高空看夜色地表"，浅色主题是"纸质地图的浅蓝海面"。
    QLinearGradient ocean(0, 0, 0, height());
    ocean.setColorAt(0.0, theme.mapOceanTop);
    ocean.setColorAt(0.55, theme.mapOceanMid);
    ocean.setColorAt(1.0, theme.mapOceanBottom);
    painter.fillRect(rect(), ocean);

    // ------------------------------------------------------------------
    // 经度环绕（无限横向滚动）
    // ------------------------------------------------------------------
    // 球面地图在横向上是首尾相接的：从东经 180° 继续向东就回到西经 180°。
    // 不做环绕时，用户拖到地图边缘就"撞墙"，右手边一片空白 —— 这正是
    // 用户反馈的"没有无限接"。
    //
    // 做法：把整张世界图在水平方向重复画 N 份，份数由「视口能容纳的宽度」
    // 决定；每份的 x 偏移是 kWorldW。竖直方向**不环绕**（墨卡托在南北极收敛，
    // 纵向环绕没有物理意义，也会让极区变形到无法辨认）。
    //
    // 平移量在 mouseMoveEvent 里对世界宽度取模，所以 m_pan 永远落在一个
    // 周期内；配合这里的多份绘制，视觉上就是无限延伸。
    const double worldW = width() * m_zoom;    // 一个完整世界的屏幕宽度

    // 份数必须**覆盖整个视口**，否则放大后边缘会露白（实测 4x 时像素数抖动）。
    //
    // 推导：toScreen() 把归一化坐标 [0,1] 映射到 [originX, originX+worldW]，
    //       其中 originX = (W - worldW)/2 + panX。
    //       第 k 份占 [originX + k*worldW, originX + (k+1)*worldW]。
    //       要让视口 [0, W] 被完全覆盖，需要：
    //         k_min = floor((0   - originX) / worldW) - 1
    //         k_max = ceil ((W   - originX) / worldW) + 1
    //       +1/-1 是安全余量（亚像素与抗锯齿）。
    //   不能只按 width()/worldW 算份数 —— 那个式子忽略了 pan 偏移，
    //       拖动后起点会整体偏出视口。
    const double originX = (this->width() - worldW) / 2.0 + m_pan.x();
    const int copyStart = worldW > 1.0
        ? static_cast<int>(std::floor((0.0 - originX) / worldW)) - 1
        : -1;
    const int copyEnd = worldW > 1.0
        ? static_cast<int>(std::ceil((this->width() - originX) / worldW)) + 1
        : 1;

    // 经纬网格：只提供空间参照，不抢陆地的视觉焦点（浅色主题下同样压得很淡）。
    painter.setPen(QPen(theme.mapGrid, 0.8));
    for (int copy = copyStart; copy <= copyEnd; ++copy) {
        const double dx = copy * worldW;
        for (int lon = -180; lon <= 180; lon += 30) {
            const QPointF top = toScreen(project(lon, kMaxLatitude)) + QPointF(dx, 0);
            const QPointF bottom = toScreen(project(lon, -kMaxLatitude)) + QPointF(dx, 0);
            if (top.x() >= -1 && top.x() <= width() + 1)
                painter.drawLine(top, bottom);
        }
        // 纬度线横向贯穿整份世界（从 -180 到 180），每份画一次即可
        for (int lat = -60; lat <= 60; lat += 30) {
            const QPointF left = toScreen(project(-180, lat)) + QPointF(dx, 0);
            const QPointF right = toScreen(project(180, lat)) + QPointF(dx, 0);
            if (left.y() >= -1 && left.y() <= height() + 1)
                painter.drawLine(left, right);
        }
    }

    // 陆地：底色 + 比底色略亮的描边，形成微弱的立体感；
    // 再用一次带 alpha 的粗描边在外侧做柔光，让陆地像从海洋里浮起来。
    // 三档颜色（填充 / 柔光 / 海岸线）全部来自 Theme::palette()。
    painter.setBrush(theme.mapLand);

    // 每份世界各画一遍，实现横向无缝衔接。
    for (int copy = copyStart; copy <= copyEnd; ++copy) {
        const double dx = copy * worldW;

        // 第一遍：外侧柔光（粗、低 alpha）。
        // 填充与柔光都取自主题，避免"改了主题但第二遍又刷回旧色"。
        painter.setBrush(theme.mapLand);
        painter.setPen(QPen(theme.mapGlow, 2.6));
        QVector<QPolygonF> screenLand;
        screenLand.reserve(m_land.size());
        for (const QPolygonF &land : m_land) {
            QPolygonF screenPolygon;
            screenPolygon.reserve(land.size());
            for (const QPointF &lonLat : land)
                screenPolygon << toScreen(project(lonLat.x(), lonLat.y())) + QPointF(dx, 0);
            screenLand.append(screenPolygon);
            painter.drawPolygon(screenPolygon);
        }

        // 第二遍：清晰的海岸线（细、高 alpha）
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(theme.mapCoast, 0.9));
        for (const QPolygonF &polygon : screenLand)
            painter.drawPolygon(polygon);
    }

    // 连接线路：铺在节点标记下方，保证标记圆点始终压在线上。
    // 开启跳点模式时只画跳点线 + 起终点标记，不再画默认曲线（避免两条线重叠）。
    if (m_showHopRoute)
        drawHopRoute(painter, theme);
    if (m_routeEnabled)
        drawRoute(painter, theme, !m_showHopRoute);

    // 位置标记
    //   环绕模式下同一经纬度可能同时出现在多个副本里，但只需画"离视口最近"
    //   的那一份 —— 否则拖过头会看到两个相同标记。
    // 只画"已连接"的标记。
    //
    // 用户明确要求：**没连接的时候地图上不该有任何定位点**（连灰点也不要）。
    // 旧实现是"断开后转灰仍保留位置"，理由是"位置是事实，别让用户以为节点丢了"；
    // 但实际观感是"我根本还没连，地图上却已经有个点标着某个国家"，
    // 比"选过的城市没显示"更容易被误读成"已经连上了这个节点"。
    // 现在的位置信息由抽屉摘要与顶部卡片承担，地图只表达"连接落在哪里"。
    if (m_markerActive && m_marker.x() >= -180.0 && m_marker.y() >= -90.0) {
        QPointF base = toScreen(project(m_marker.x(), m_marker.y()));
        // 把标记平移到 [0, width) 内最近的等价位置
        while (base.x() < 0)
            base.rx() += worldW;
        while (base.x() >= worldW)
            base.rx() -= worldW;
        const QPointF center = base;

        // 两套配色：已连接（强调色，带光晕）。
        // 现在的 paintEvent 只在活跃态进入这个分支，未连接态**整段都不画** ——
        // 所以下面保留的灰点分支已不会被走到，仅作为绘制代码的单一出口留着。
        // 为什么未连接不用"更淡的强调色"：深色地图底上，低 alpha 的
        // 彩色会和海面/陆地混成一团，用户分不清"标记变淡了"还是"标记没了"。
        //
        // F7：三档颜色全部从 m_accentColor **派生**，不再写死旧色板蓝。
        //   派生规则（只由主色算，调用方不必传三个色，少一个漏改的机会）：
        //     · 光晕     = 主色 + alpha（同色系发光，不引入第二个色相）
        //     · 圆点     = 主色 itself（最饱和，是"当前节点"的落点）
        //     · 描边亮环 = 主色提亮 45%（深层底色上勾出轮廓，避免圆点糊进光晕里）
        //   为什么描边用 lighter 而不是写死 #D2E8FC：紫色的浅色是淡紫，绿色的是淡绿，
        //   写死一个浅蓝会在非蓝色强调色下"发脏"（这正是旧版 #C9C2FF 踩过的坑）。
        const QColor accent = m_accentColor;
        const QColor haloNear = QColor(accent.red(), accent.green(), accent.blue(), 90);
        const QColor haloFar = QColor(accent.red(), accent.green(), accent.blue(), 40);
        const QColor ringColor = accent.lighter(145);

        if (m_markerActive) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(haloFar);
            painter.drawEllipse(center, 14.0, 14.0);
            painter.setBrush(haloNear);
            painter.drawEllipse(center, 8.0, 8.0);
        }

        // 实心圆点：活跃 = 强调色圆点 + 提亮环；非活跃 = 灰点 + 中灰环
        painter.setBrush(m_markerActive ? accent : theme.textTertiary);
        painter.setPen(QPen(m_markerActive ? ringColor : theme.textTertiary.lighter(120),
                            1.5));
        painter.drawEllipse(center, 4.5, 4.5);

        // 标签：断开后加"(已断开)"后缀。
        // 为什么不在 MainWindow 里改字符串：后缀属于"标记自身的状态展示"，
        // 放在绘制处才能保证"转灰"与"文案"永远同时发生 —— 分成两处写，
        // 一定会出现"灰了但没写断开"的中间版本（TASKS T15 的验收项之一）。
        QString markerText = m_markerLabel;
        if (!m_markerActive && !markerText.isEmpty())
            markerText += QStringLiteral(" (已断开)");

        // 标签
        if (!markerText.isEmpty()) {
            QFont font = painter.font();
            font.setPointSize(10);
            painter.setFont(font);
            const QFontMetrics metrics(font);
            const QRect textRect = metrics.boundingRect(markerText).adjusted(-8, -4, 8, 4);
            QRectF box(center.x() + 12, center.y() - textRect.height() / 2.0,
                       textRect.width(), textRect.height());

            painter.setPen(Qt::NoPen);
            painter.setBrush(theme.mapLabelBg);
            painter.drawRoundedRect(box, 6, 6);
            painter.setPen(QPen(theme.mapLabelBorder, 1.0));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(box, 6, 6);
            painter.setPen(m_markerActive ? theme.mapLabelText : theme.mapLabelTextDim);
            painter.drawText(box, Qt::AlignCenter, markerText);
        }
    }
}

void MapView::wheelEvent(QWheelEvent *event)
{
    // ------------------------------------------------------------------
    // 缩放锚点：鼠标所指的位置在缩放前后**必须停在原处**。
    // ------------------------------------------------------------------
    // 用户报："用鼠标滚轮放大地图时地图会错误向右移动"。
    //
    // 原因：原来只改 m_zoom 不动 m_pan。而 toScreen() 里
    //     originX = (baseW - w)/2 + pan，  w = baseW * zoom
    // 放大时 w 变大，(baseW - w)/2 变得更负 ⇒ 整张图在屏幕上向左平移，
    // 视觉上就是"地图往右跑"。这是所有地图控件都会踩的坑。
    //
    // 正确做法：解出"让锚点不变"所需的 pan。
    //   设缩放前 zoom0/w0/origin0，缩放后 zoom1/w1/origin1。
    //   锚点处的归一化坐标（缩放前后是同一个地理点）：
    //       n = (mouseX - origin0) / w0
    //   要让它缩放后仍落在 mouseX：
    //       mouseX = origin1 + n * w1
    //   而 origin1 = (baseW - w1)/2 + pan1，代入解得：
    //       pan1 = mouseX - n * w1 - (baseW - w1)/2
    //
    // 竖直方向同理（但纵向不环绕，另有边界约束）。

    const double oldZoom = m_zoom;
    const double factor = event->angleDelta().y() > 0 ? 1.15 : 1.0 / 1.15;
    const double newZoom = qBound(1.0, oldZoom * factor, 8.0);

    // 到达缩放边界时直接返回，避免在夹紧值上反复重算 pan 造成漂移
    if (qFuzzyCompare(newZoom, oldZoom)) {
        event->accept();
        return;
    }

    const double baseW = width();
    const double baseH = height();
    const double w0 = baseW * oldZoom;
    const double w1 = baseW * newZoom;
    const double h0 = baseH * oldZoom;
    const double h1 = baseH * newZoom;

    const QPointF mouse = event->position();   // 控件局部坐标
    const double origin0X = (baseW - w0) / 2.0 + m_pan.x();
    const double origin0Y = (baseH - h0) / 2.0 + m_pan.y();

    // 锚点的归一化坐标（0..1）
    const double nx = w0 > 0.0 ? (mouse.x() - origin0X) / w0 : 0.5;
    const double ny = h0 > 0.0 ? (mouse.y() - origin0Y) / h0 : 0.5;

    m_zoom = newZoom;

    // 反解新的平移量
    m_pan.rx() = mouse.x() - nx * w1 - (baseW - w1) / 2.0;
    m_pan.ry() = mouse.y() - ny * h1 - (baseH - h1) / 2.0;

    clampPan();
    update();
    event->accept();
}

void MapView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        m_lastMouse = event->pos();
        setCursor(Qt::ClosedHandCursor);
    }
}

void MapView::mouseMoveEvent(QMouseEvent *event)
{
    if (!(event->buttons() & Qt::LeftButton))
        return;

    m_pan += event->pos() - m_lastMouse;
    m_lastMouse = event->pos();

    // 统一走 clampPan()：横向取模（无限环绕）、纵向钳制（不拖出视口）。
    // 之前这里手写了一份取模逻辑，和 wheelEvent 里的不一致 ——
    // 一份约束散落在两处，改一处忘另一处就会出"缩放后地图跑偏"这类问题。
    clampPan();
    update();
    setCursor(Qt::ClosedHandCursor);
}

void MapView::mouseReleaseEvent(QMouseEvent *event)
{
    // 松手后必须把光标还原成「可拖动」的手，否则会一直卡在抓取态 ——
    // 旧版本缺这一步，用户松开鼠标后光标仍是 ClosedHand，像卡住了。
    if (event->button() == Qt::LeftButton)
        setCursor(Qt::OpenHandCursor);
    QWidget::mouseReleaseEvent(event);
}
