#include "MapView.h"

#include <QFile>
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

void MapView::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)

    // 0% 时直接不画：既省 CPU，也保证「地图完全隐形、只剩壁纸」是真正的干净状态
    // （否则 antialiasing 会在边缘留下极浅的残留像素）。
    if (m_contentOpacity <= 0.001)
        return;

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    // ★ 一行控制整层 alpha：海洋底、网格、陆地、标记**全部**跟着变，
    //   不需要逐个改颜色里的 alpha 值（那样每个颜色都得乘一遍，容易漏）。
    painter.setOpacity(m_contentOpacity);

    // 海洋底：垂直渐变而非纯色。
    //   · 纯色是"复古感"的主要来源之一 —— 大片单色让画面发闷、没有纵深。
    //   · 从顶部偏蓝的深空色过渡到底部近黑，模拟"从高空看向夜色地表"的观感。
    //   · 仍然写不透明色，透明度统一由上面的 painter.setOpacity 控制
    //     （在颜色里再塞 alpha 会和 setOpacity 相乘，曲线变成非线性的）。
    // ⚠️ 配色演进（2026-11-28，两轮；第一轮我的判断是错的）
    //
    // 【第一轮：色相统一 —— 方向对，做法错】
    //   用户最初说"默认强调色是紫色，结果地图上蓝色，抽屉又是灰色"。
    //   我测出地图海洋 H=219°、强调色 H=246°，差 27°，于是把地图色相
    //   旋到 246°（紫），并精确保持亮度不变。
    //   用户看完说："配色虽然统一了，就是感觉怪怪的"。
    //
    // 【为什么怪 —— 第二轮才想明白】
    //   实测整窗 **97.6% 的像素 L<0.05**（几乎全黑）。在这种底子上，
    //   色相差 27° 人眼分辨不出来，能分辨的只有**亮度**。
    //   我把强调色（本该是小面积点缀）扩展成了 60% 面积的背景色 ——
    //   紫色在暗处比蓝色更有"色彩感"，铺满就成了"一块紫色的东西"，
    //   而不是"深色背景"。
    //
    // 【第二轮：回冷色 + 提明度】
    //   · 色相回 **H=219° 冷蓝**，**饱和度 61% → 40%**：大面积更沉，
    //     读作中性背景而不是色块；
    //   · **明度提一档**（海洋中 V 15%→19%，陆地 V 31%→38%）：
    //     让层次来自亮度，而不是靠色相硬撑；
    //   · 强调色 #7A6CFF 仍只出现在**小面积**（选中态/按钮/连线/图标）。
    //
    //   这是深色 UI 的通行做法：背景低饱和冷色，品牌色只做点缀。
    //   第一轮我把这条搞反了。
    QLinearGradient ocean(0, 0, 0, height());
    ocean.setColorAt(0.0, QColor(0x16, 0x1b, 0x26));   // H=219° 冷蓝
    ocean.setColorAt(0.55, QColor(0x1a, 0x20, 0x2b));  // H=219° 冷蓝
    ocean.setColorAt(1.0, QColor(0x10, 0x14, 0x1d));   // H=219° 冷蓝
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

    // 经纬网格：压得更暗、更细。
    //   原来 #1e242c 在深色海洋上仍然抢眼，网格线会和陆地块争视觉焦点。
    //   现代地图产品（如 Mapbox 深色主题）的网格几乎不可见，只提供空间参照。
    painter.setPen(QPen(QColor(0x25, 0x2c, 0x3a, 140), 0.8));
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

    // 陆地：双色填充 + 发光边缘。
    //   纯单色填充（原来的 #1f262e）让所有大陆平贴在同一个平面上，没有体积感。
    //   现代做法是"底色 + 比底色略亮的描边"，描边勾出海岸线，形成微弱的立体感；
    //   再用一次带 alpha 的粗描边在外侧做柔光，让陆地像从海洋里浮起来。
    //   两遍绘制是有代价的（126 个多边形 × 2665 个点），但只在 paintEvent 里跑，
    //   且缩放到 8x 时仍然流畅，因此不做额外缓存 —— 缓存会在缩放/平移时失效，
    //   反而增加复杂度。
    // 陆地填充 #444E61（H=219° 冷蓝，2026-11-28 第二轮配色）。
    // ⚠️ 本行注释曾经写的是 #2B3C4F，而代码早已改成紫色 #3A3562 ——
    //    注释和代码对不上，照着注释改色的人会改错地方。现已同步。
    //
    // 为什么必须换（「主界面中间空荡荡」的算术原因）：
    //   · #182230 的 L = 0.01552，海洋中段 #111826 的 L = 0.01086，
    //     离屏实测对比度只有 **1.08:1**（按海洋顶算 1.13:1）；
    //   · 暗场下人眼要 ≥1.30:1 才能稳定分辨相邻两个色块。低于它，
    //     126 块大陆全部"沉进"海里 —— 地图不是没内容，是内容看不见。
    //   · #444E61 的 L = 0.07541 → 对海洋中段 **1.71:1**，大陆轮廓明确浮起。
    //     （注：旧注释写 #2B3C4F 的 L=0.04384 是错的，真值 0.04310。）
    //     这个量级正是 Mapbox dark 系陆地色的档位，冷而不艳。
    //   · 为什么陆地可以比抽屉底板 #24272E（L=0.02213）还亮：
    //     层级靠**面积与位置**区分（地图铺满整屏、面板是浮层），不靠压暗地图。
    //     反过来做（把地图压到比面板还暗）会得到"一块看不清的深底 + 一块亮面板"，
    //     视觉重心直接跑到面板上 —— 这才是真正破坏层次的做法。
    //   · 只改**填充**，不改描边：外发光 #2E4A6B@55 / 海岸线 #415C7D 都必须比填充
    //     更亮才形成"底色 + 亮边"的层次；若一并提亮就变成"亮块 + 亮边"，边界反而消失。
    painter.setBrush(QColor(0x44, 0x4e, 0x61));

    // 每份世界各画一遍，实现横向无缝衔接。
    for (int copy = copyStart; copy <= copyEnd; ++copy) {
        const double dx = copy * worldW;

        // 第一遍：外侧柔光（粗、低 alpha）
        //   这里是**陆地填充的第二次覆盖**（同一色值），必须与上面的 F2 值同步改，
        //   否则第二遍又会把陆地刷回旧色 —— 症状是"改了颜色但屏幕没变"。
        painter.setBrush(QColor(0x44, 0x4e, 0x61));
        painter.setPen(QPen(QColor(0x52, 0x60, 0x78, 55), 2.6));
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
        painter.setPen(QPen(QColor(0x5e, 0x70, 0x91), 0.9));
        for (const QPolygonF &polygon : screenLand)
            painter.drawPolygon(polygon);
    }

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
        painter.setBrush(m_markerActive ? accent : QColor(0x6E, 0x73, 0x82));
        painter.setPen(QPen(m_markerActive ? ringColor : QColor(0x8a, 0x8f, 0x9e),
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
            painter.setBrush(QColor(0x22, 0x27, 0x31, 230));
            painter.drawRoundedRect(box, 4, 4);
            painter.setPen(QPen(QColor(0x43, 0x4c, 0x5c), 1.0));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(box, 4, 4);
            painter.setPen(m_markerActive ? QColor(0xe4, 0xe6, 0xea) : QColor(0x8a, 0x8f, 0x9e));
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
