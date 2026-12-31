#include "MapView.h"

#include "Theme.h"
#include "support/Motion.h"

#include <QFile>
#include <QFontMetricsF>
#include <QEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineF>
#include <QMouseEvent>
#include <QLinearGradient>
#include <QEasingCurve>
#include <QVariantAnimation>

#include <cmath>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>
#include <QtMath>

namespace {

constexpr double kMaxLatitude = 85.0;
constexpr double kMarkerCoverEpsilon = 0.03;
constexpr double kOriginMergeEpsilon = 0.05;
constexpr double kAnchorVisibleSlack = 24.0;
constexpr double kCoincidentAnchorPx = 18.0;
constexpr double kHopBadgeSuppressPx = 18.0;
constexpr double kHopBadgeDedupePx = 8.0;
constexpr double kLabelCollisionMargin = 3.0;

double wrapLongitude(double lon)
{
    while (lon > 180.0)
        lon -= 360.0;
    while (lon < -180.0)
        lon += 360.0;
    return lon;
}

bool nearlySameLocation(const QPointF &a, const QPointF &b, double epsilon)
{
    if (!std::isfinite(a.x()) || !std::isfinite(a.y())
        || !std::isfinite(b.x()) || !std::isfinite(b.y()))
        return false;
    if (a.x() < -180.0 || a.x() > 180.0 || a.y() < -90.0 || a.y() > 90.0)
        return false;
    if (b.x() < -180.0 || b.x() > 180.0 || b.y() < -90.0 || b.y() > 90.0)
        return false;
    return std::abs(wrapLongitude(a.x() - b.x())) <= epsilon
        && std::abs(a.y() - b.y()) <= epsilon;
}

class LabelLayout
{
public:
    explicit LabelLayout(const QRectF &viewport) : m_viewport(viewport) {}

    QRectF place(const QSizeF &size, const QPointF &anchor, qreal gap,
                 qreal margin = kLabelCollisionMargin)
    {
        if (size.width() <= 0.0 || size.height() <= 0.0
            || size.width() > m_viewport.width() || size.height() > m_viewport.height())
            return QRectF();

        const qreal w = size.width();
        const qreal h = size.height();
        const qreal diagonal = gap * 0.72;
        const QPointF offsets[] = {
            QPointF(gap, -h / 2.0),
            QPointF(-gap - w, -h / 2.0),
            QPointF(-w / 2.0, -gap - h),
            QPointF(-w / 2.0, gap),
            QPointF(diagonal, -diagonal - h),
            QPointF(-diagonal - w, -diagonal - h),
            QPointF(diagonal, diagonal),
            QPointF(-diagonal - w, diagonal),
        };
        for (const QPointF &offset : offsets) {
            const QRectF box = clampBox(QRectF(anchor + offset, size));
            if (box.isNull() || collides(box, margin))
                continue;
            m_occupied.append(box);
            return box;
        }
        return QRectF();
    }

    QRectF placeBadge(qreal radius, const QPointF &anchor, qreal margin = 2.0)
    {
        const qreal gap = radius + 4.0;
        const QPointF centers[] = {
            anchor + QPointF(gap, -gap),
            anchor + QPointF(gap, gap),
            anchor + QPointF(-gap, -gap),
            anchor + QPointF(-gap, gap),
            anchor + QPointF(gap, 0.0),
            anchor + QPointF(-gap, 0.0),
            anchor + QPointF(0.0, -gap),
            anchor + QPointF(0.0, gap),
        };
        for (const QPointF &center : centers) {
            const QRectF box = clampBox(QRectF(center.x() - radius, center.y() - radius,
                                               radius * 2.0, radius * 2.0));
            if (box.isNull() || collides(box, margin))
                continue;
            m_occupied.append(box);
            return box;
        }
        return QRectF();
    }

    bool anchorVisible(const QPointF &anchor) const
    {
        return m_viewport.adjusted(-kAnchorVisibleSlack, -kAnchorVisibleSlack,
                                   kAnchorVisibleSlack, kAnchorVisibleSlack)
            .contains(anchor);
    }

private:
    QRectF clampBox(const QRectF &box) const
    {
        const qreal w = box.width();
        const qreal h = box.height();
        if (w <= 0.0 || h <= 0.0
            || w > m_viewport.width() || h > m_viewport.height())
            return QRectF();
        const qreal x = qBound(m_viewport.left(), box.left(), m_viewport.right() - w);
        const qreal y = qBound(m_viewport.top(), box.top(), m_viewport.bottom() - h);
        return QRectF(x, y, w, h);
    }

    bool collides(const QRectF &box, qreal margin) const
    {
        const QRectF padded = box.adjusted(-margin, -margin, margin, margin);
        for (const QRectF &used : m_occupied) {
            if (used.intersects(padded))
                return true;
        }
        return false;
    }

    QRectF m_viewport;
    QVector<QRectF> m_occupied;
};

} // namespace

MapView::MapView(QWidget *parent)
    : QWidget(parent)
{
    setMinimumSize(360, 240);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);
    setCursor(Qt::OpenHandCursor);
    setAutoFillBackground(false);
    setAttribute(Qt::WA_OpaquePaintEvent, false);
    m_accentColor = Theme::palette().primary;
    loadLandmass();
}

void MapView::loadLandmass()
{
    QFile file(QStringLiteral(":/map/world.json"));
    if (!file.open(QIODevice::ReadOnly))
        return;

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

    const double originX = (baseW - w) / 2.0 + m_pan.x();
    const double originY = (baseH - h) / 2.0 + m_pan.y();
    return QPointF(originX + normalized.x() * w, originY + normalized.y() * h);
}

bool MapView::validLonLat(const QPointF &lonLat) const
{
    return std::isfinite(lonLat.x()) && std::isfinite(lonLat.y())
        && lonLat.x() >= -180.0 && lonLat.x() <= 180.0
        && lonLat.y() >= -90.0 && lonLat.y() <= 90.0;
}

QPointF MapView::copyNearestTo(const QPointF &screen, double targetX) const
{
    const double worldW = width() * m_zoom;
    if (worldW <= 1.0)
        return screen;
    const double k = std::round((targetX - screen.x()) / worldW);
    return QPointF(screen.x() + k * worldW, screen.y());
}

bool MapView::markerCovers(const QPointF &lonLat) const
{
    if (!m_markerActive || !validLonLat(m_marker) || !validLonLat(lonLat))
        return false;
    return nearlySameLocation(m_marker, lonLat, kMarkerCoverEpsilon);
}

void MapView::setMarker(const QPointF &lonLat, const QString &label)
{
    m_marker = lonLat;
    m_markerLabel = label;
    m_markerActive = true;
    updateAmbientAnimation();
    update();
}

void MapView::setMarkerActive(bool active)
{
    if (m_markerActive == active)
        return;
    m_markerActive = active;
    updateAmbientAnimation();
    update();
}

void MapView::setAccentColor(const QColor &color)
{
    if (!color.isValid())
        return;
    if (m_accentColor == color)
        return;
    m_accentColor = color;
    update();
}

void MapView::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::PaletteChange
        || event->type() == QEvent::StyleChange
        || event->type() == QEvent::ApplicationPaletteChange) {
        const QColor primary = Theme::palette().primary;
        if (primary.isValid())
            m_accentColor = primary;
        update();
    }
}

void MapView::setRouteEndpoints(const QPointF &originLonLat, const QString &originLabel,
                                const QPointF &destinationLonLat, const QString &destinationLabel)
{
    m_routeOrigin = originLonLat;
    m_routeDestination = destinationLonLat;
    m_routeOriginLabel = originLabel;
    m_routeDestinationLabel = destinationLabel;
    m_routeEnabled = true;
    startRouteAnimation();
    updateAmbientAnimation();
    update();
}

void MapView::hideEvent(QHideEvent *event)
{
    if (m_routeAnim)
        m_routeAnim->stop();
    m_routeProgress = 1.0;
    if (m_ambientAnim)
        m_ambientAnim->stop();
    QWidget::hideEvent(event);
}

void MapView::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    updateAmbientAnimation();
}

void MapView::startRouteAnimation()
{
    if (!Motion::enabled() || !isVisible() || m_contentOpacity <= 0.001) {
        if (m_routeAnim) {
            m_routeAnim->stop();
            m_routeAnim->deleteLater();
            m_routeAnim = nullptr;
        }
        m_routeProgress = 1.0;
        return;
    }

    if (!m_routeAnim) {
        m_routeAnim = new QVariantAnimation(this);
        connect(m_routeAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
            m_routeProgress = v.toReal();
            update();
        });
        connect(m_routeAnim, &QVariantAnimation::finished, this, [this] {
            m_routeProgress = 1.0;
            update();
        });
    }

    m_routeAnim->stop();
    m_routeAnim->setStartValue(0.0);
    m_routeAnim->setEndValue(1.0);
    m_routeAnim->setDuration(Motion::duration(480));
    m_routeAnim->setEasingCurve(QEasingCurve::OutCubic);
    m_routeAnim->start();
}

void MapView::updateAmbientAnimation()
{
    const bool wanted = Motion::enabled() && isVisible() && m_contentOpacity > 0.001
                        && (m_markerActive || hasRoute());
    if (!wanted) {
        if (m_ambientAnim)
            m_ambientAnim->stop();
        m_ambientPhase = 0.0;
        update();
        return;
    }
    if (!m_ambientAnim) {
        m_ambientAnim = new QVariantAnimation(this);
        m_ambientAnim->setStartValue(0.0);
        m_ambientAnim->setEndValue(1.0);
        m_ambientAnim->setDuration(2600);
        m_ambientAnim->setLoopCount(-1);
        m_ambientAnim->setEasingCurve(QEasingCurve::Linear);
        connect(m_ambientAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
            m_ambientPhase = v.toReal();
            update();
        });
    }
    if (m_ambientAnim->state() != QAbstractAnimation::Running)
        m_ambientAnim->start();
}

void MapView::clearRoute()
{
    if (m_routeAnim)
        m_routeAnim->stop();
    m_routeProgress = 1.0;
    m_routeOrigin = QPointF(-1.0, -1.0);
    m_routeDestination = QPointF(-1.0, -1.0);
    m_routeOriginLabel.clear();
    m_routeDestinationLabel.clear();
    m_routeHops.clear();
    m_routeEnabled = false;
    m_showHopRoute = false;
    updateAmbientAnimation();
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
    if (enabled) {
        if (m_routeAnim)
            m_routeAnim->stop();
        m_routeProgress = 1.0;
        update();
    } else {
        startRouteAnimation();
    }
    updateAmbientAnimation();
}

bool MapView::hasRoute() const
{
    return m_routeEnabled && validLonLat(m_routeOrigin) && validLonLat(m_routeDestination);
}

void MapView::setViewportInsets(int left, int top, int right, int bottom)
{
    const int l = qMax(0, left);
    const int t = qMax(0, top);
    const int r = qMax(0, right);
    const int b = qMax(0, bottom);
    if (l == m_insetLeft && t == m_insetTop
        && r == m_insetRight && b == m_insetBottom)
        return;
    m_insetLeft = l;
    m_insetTop = t;
    m_insetRight = r;
    m_insetBottom = b;
    update();
}

void MapView::setViewportBottomInset(int pixels)
{
    setViewportInsets(m_insetLeft, m_insetTop, m_insetRight, pixels);
}

QRect MapView::visibleViewportRect() const
{
    const QRect bounds = rect();
    if (bounds.isEmpty())
        return bounds;
    const int minW = qMin(120, bounds.width());
    const int minH = qMin(120, bounds.height());
    const int maxHorizontal = qMax(0, bounds.width() - minW);
    const int maxVertical = qMax(0, bounds.height() - minH);
    const int left = qBound(0, m_insetLeft, maxHorizontal);
    const int right = qBound(0, m_insetRight, maxHorizontal - left);
    const int top = qBound(0, m_insetTop, maxVertical);
    const int bottom = qBound(0, m_insetBottom, maxVertical - top);
    return bounds.adjusted(left, top, -right, -bottom);
}

void MapView::centerOn(double lon, double lat, double zoom)
{
    const double targetZoom = zoom > 0.0 ? zoom : 3.0;
    m_zoom = qBound(1.0, targetZoom, 8.0);

    const QPointF n = project(lon, lat);
    const double w = width() * m_zoom;
    const double h = height() * m_zoom;
    const QPointF focus = QRectF(visibleViewportRect()).center();
    const double centeredOriginX = focus.x() - n.x() * w;
    const double centeredOriginY = focus.y() - n.y() * h;
    m_pan = QPointF(centeredOriginX - (width() - w) / 2.0,
                    centeredOriginY - (height() - h) / 2.0);

    clampPan();

    update();
}

void MapView::setRoutePreview(bool preview)
{
    if (m_routePreview == preview)
        return;
    m_routePreview = preview;
    update();
}

void MapView::setLocalOrigin(const QPointF &lonLat, const QString &label)
{
    m_localOrigin = lonLat;
    m_localLabel = label;
    m_localActive = validLonLat(lonLat);
    update();
}

void MapView::clearLocalOrigin()
{
    m_localActive = false;
    update();
}

void MapView::zoomBy(double factor)
{
    if (factor <= 0.0 || !qIsFinite(factor))
        return;
    const QPointF centerPos(width() / 2.0, height() / 2.0);
    const double baseW = width();
    const double baseH = height();
    const double oldZoom = m_zoom;
    const double oldW = baseW * oldZoom;
    const double oldH = baseH * oldZoom;
    const double originX = (baseW - oldW) / 2.0 + m_pan.x();
    const double originY = (baseH - oldH) / 2.0 + m_pan.y();
    const double nx = (centerPos.x() - originX) / oldW;
    const double ny = (centerPos.y() - originY) / oldH;

    m_zoom = qBound(1.0, m_zoom * factor, 8.0);
    const double newW = baseW * m_zoom;
    const double newH = baseH * m_zoom;
    m_pan.rx() = centerPos.x() - nx * newW - (baseW - newW) / 2.0;
    m_pan.ry() = centerPos.y() - ny * newH - (baseH - newH) / 2.0;
    clampPan();
    update();
}

void MapView::resetView()
{
    m_defaultViewApplied = true;
    centerOn(132.0, 30.0, 1.65);
}

void MapView::clearMarker()
{
    m_marker = QPointF(-1.0, -1.0);
    m_markerLabel.clear();
    m_markerActive = false;
    updateAmbientAnimation();
    update();
}

void MapView::setContentOpacity(qreal opacity)
{
    const qreal clamped = qBound(0.0, opacity, 1.0);
    if (qFuzzyCompare(clamped, m_contentOpacity))
        return;
    const bool wasVisible = m_contentOpacity > 0.001;
    m_contentOpacity = clamped;
    if (wasVisible != (clamped > 0.001))
        updateAmbientAnimation();
    if (clamped <= 0.001) {
        m_displayedLabelCount = 0;
        m_displayedHopBadgeCount = 0;
    }
    update();
}

void MapView::setBackgroundOpacity(qreal opacity)
{
    const qreal clamped = qBound(0.0, opacity, 1.0);
    if (qFuzzyCompare(clamped, m_backgroundOpacity))
        return;
    m_backgroundOpacity = clamped;
    update();
}

void MapView::clampPan()
{
    const double worldW = width() * m_zoom;
    const double worldH = height() * m_zoom;

    if (worldW > 1.0) {
        while (m_pan.x() >= worldW)
            m_pan.rx() -= worldW;
        while (m_pan.x() < 0.0)
            m_pan.rx() += worldW;
    } else {
        m_pan.rx() = 0.0;
    }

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

    const QPointF viewportCenter = QRectF(visibleViewportRect()).center();
    const QPointF origin = copyNearestTo(
        toScreen(project(m_routeOrigin.x(), m_routeOrigin.y())), viewportCenter.x());
    const QPointF destination = copyNearestTo(
        toScreen(project(m_routeDestination.x(), m_routeDestination.y())), origin.x());

    const QColor previewInk = theme.mapLabelTextDim;
    const QColor accent = m_routePreview ? previewInk : m_accentColor;
    const QColor lineColor(accent.red(), accent.green(), accent.blue(),
                           m_routePreview ? 150 : 200);
    const QColor glowColor(accent.red(), accent.green(), accent.blue(),
                           m_routePreview ? 20 : 50);
    const qreal progress = drawCurve ? qBound(0.0, m_routeProgress, 1.0) : 1.0;
    const bool showDestination = (!drawCurve) || progress >= 0.999;

    if (drawCurve) {
        const QPointF delta = destination - origin;
        const double length = std::hypot(delta.x(), delta.y());
        if (length > 1.5 && progress > 0.0) {
            QPointF normal(-delta.y() / length, delta.x() / length);
            if (normal.y() > 0.0)
                normal = -normal;
            const double bend = qMin(length * 0.18, 90.0);
            const QPointF control = (origin + destination) / 2.0 + normal * bend;

            QPainterPath path(origin);
            if (progress >= 0.999) {
                path.quadTo(control, destination);
            } else {
                constexpr int kSamples = 64;
                for (int i = 1; i <= kSamples; ++i) {
                    const qreal t = progress * i / qreal(kSamples);
                    const qreal mt = 1.0 - t;
                    path.lineTo(mt * mt * origin + 2.0 * mt * t * control + t * t * destination);
                }
            }

            painter.setBrush(Qt::NoBrush);
            if (!m_routePreview) {
                painter.setPen(QPen(glowColor, 6.0, Qt::SolidLine, Qt::RoundCap,
                                    Qt::RoundJoin));
                painter.drawPath(path);
            }
            painter.setPen(QPen(lineColor, 2.2,
                                m_routePreview ? Qt::DashLine : Qt::SolidLine,
                                Qt::RoundCap, Qt::RoundJoin));
            painter.drawPath(path);

            if (progress >= 0.999 && !m_routePreview) {
                auto bezierAt = [&](qreal t) {
                    const qreal mt = 1.0 - t;
                    return mt * mt * origin + 2.0 * mt * t * control + t * t * destination;
                };
                constexpr int kFlowDots = 3;
                painter.setPen(Qt::NoPen);
                for (int i = 0; i < kFlowDots; ++i) {
                    const qreal t = std::fmod(m_ambientPhase + i / qreal(kFlowDots), 1.0);
                    const QPointF dot = bezierAt(t);
                    painter.setBrush(QColor(accent.red(), accent.green(), accent.blue(), 60));
                    painter.drawEllipse(dot, 5.5, 5.5);
                    painter.setBrush(QColor(accent.red(), accent.green(), accent.blue(), 230));
                    painter.drawEllipse(dot, 2.0, 2.0);
                }
                painter.setBrush(Qt::NoBrush);
            }
        }
    }

    painter.setPen(Qt::NoPen);
    painter.setBrush(glowColor);
    painter.drawEllipse(origin, 9.0, 9.0);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(lineColor, 2.0));
    painter.drawEllipse(origin, 5.0, 5.0);

    const bool markerAtDestination = markerCovers(m_routeDestination);
    if (showDestination && !markerAtDestination) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(accent.red(), accent.green(), accent.blue(), 40));
        painter.drawEllipse(destination, 14.0, 14.0);
        painter.setBrush(QColor(accent.red(), accent.green(), accent.blue(), 90));
        painter.drawEllipse(destination, 8.0, 8.0);
        painter.setBrush(accent);
        painter.setPen(QPen(accent.lighter(145), 1.5));
        painter.drawEllipse(destination, 4.5, 4.5);
    }
}

QVector<QPointF> MapView::hopScreenPoints(QVector<bool> &drawable) const
{
    const int count = m_routeHops.size();
    QVector<QPointF> screen(count);
    drawable = QVector<bool>(count, false);

    const QPointF center = QRectF(visibleViewportRect()).center();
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
            : copyNearestTo(base, center.x());
        screen[i] = point;
        drawable[i] = true;
        previous = point;
        inSegment = true;
    }
    return screen;
}

void MapView::drawHopRoute(QPainter &painter, const Theme::Palette &theme)
{
    Q_UNUSED(theme)
    if (!m_showHopRoute)
        return;

    QVector<bool> drawable;
    const QVector<QPointF> screen = hopScreenPoints(drawable);

    int validCount = 0;
    for (bool isDrawable : drawable) {
        if (isDrawable)
            ++validCount;
    }
    if (validCount < 2)
        return;

    const QColor accent = m_accentColor;
    const QColor lineColor(accent.red(), accent.green(), accent.blue(), 200);
    const QColor glowColor(accent.red(), accent.green(), accent.blue(), 50);

    QPainterPath path;
    QPointF lastPoint;
    bool hasPoint = false;
    for (int i = 0; i < screen.size(); ++i) {
        if (!drawable.at(i)) {
            hasPoint = false;
            continue;
        }
        const QPointF &point = screen.at(i);
        if (hasPoint && QLineF(lastPoint, point).length() < 0.5)
            continue;
        if (hasPoint)
            path.lineTo(point);
        else
            path.moveTo(point);
        lastPoint = point;
        hasPoint = true;
    }

    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(glowColor, 6.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPath(path);
    painter.setPen(QPen(lineColor, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPath(path);

    QVector<QPointF> drawnDots;
    for (int i = 0; i < screen.size(); ++i) {
        if (!drawable.at(i))
            continue;
        const QPointF &point = screen.at(i);
        bool duplicate = false;
        for (const QPointF &seen : drawnDots) {
            if (QLineF(seen, point).length() < 1.5) {
                duplicate = true;
                break;
            }
        }
        if (duplicate)
            continue;
        drawnDots.append(point);

        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(accent.red(), accent.green(), accent.blue(), 70));
        painter.drawEllipse(point, 6.0, 6.0);
        painter.setBrush(accent);
        painter.setPen(QPen(accent.lighter(145), 1.0));
        painter.drawEllipse(point, 3.0, 3.0);
    }
}

void MapView::drawOverlayLabels(QPainter &painter, const Theme::Palette &theme)
{
    const QRectF viewport = QRectF(visibleViewportRect());
    if (viewport.width() <= 1.0 || viewport.height() <= 1.0)
        return;

    LabelLayout layout(viewport);
    const QPointF focus = viewport.center();

    const bool routeActive = hasRoute();
    const bool showDestination = routeActive
        && (m_showHopRoute || m_routeProgress >= 0.999);

    QPointF originScreen;
    QPointF destinationScreen;
    if (routeActive) {
        originScreen = copyNearestTo(
            toScreen(project(m_routeOrigin.x(), m_routeOrigin.y())), focus.x());
        destinationScreen = copyNearestTo(
            toScreen(project(m_routeDestination.x(), m_routeDestination.y())),
            originScreen.x());
    }

    const bool localValid = m_localActive && validLonLat(m_localOrigin);
    QPointF localScreen;
    if (localValid) {
        localScreen = copyNearestTo(
            toScreen(project(m_localOrigin.x(), m_localOrigin.y())), focus.x());
    }

    const bool markerShown = m_markerActive && validLonLat(m_marker);
    QPointF markerScreen;
    if (markerShown) {
        if (routeActive && markerCovers(m_routeDestination))
            markerScreen = destinationScreen;
        else
            markerScreen = copyNearestTo(
                toScreen(project(m_marker.x(), m_marker.y())), focus.x());
    }

    auto drawLabelBox = [&](const QRectF &box, const QString &text, const QColor &textColor,
                            qreal radius) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(theme.mapLabelBg);
        painter.drawRoundedRect(box, radius, radius);
        painter.setPen(QPen(theme.mapLabelBorder, 1.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(box, radius, radius);
        painter.setPen(textColor);
        painter.drawText(box, Qt::AlignCenter, text);
    };

    bool markerLabelDrawn = false;
    if (markerShown && !m_markerLabel.isEmpty() && layout.anchorVisible(markerScreen)) {
        QFont font = painter.font();
        font.setPointSize(10);
        painter.setFont(font);
        const QFontMetricsF metrics(font);
        const QRectF textRect = metrics.boundingRect(m_markerLabel).adjusted(-8, -4, 8, 4);
        const QRectF box = layout.place(textRect.size(), markerScreen, 16.0);
        if (!box.isNull()) {
            drawLabelBox(box, m_markerLabel, theme.mapLabelText, 6.0);
            ++m_displayedLabelCount;
            markerLabelDrawn = true;
        }
    }

    const bool markerHidesDestinationLabel = markerShown
        && markerCovers(m_routeDestination) && !m_markerLabel.isEmpty();
    if (showDestination && !markerHidesDestinationLabel
        && !m_routeDestinationLabel.isEmpty() && layout.anchorVisible(destinationScreen)) {
        QFont font = painter.font();
        font.setPointSize(9);
        painter.setFont(font);
        const QFontMetricsF metrics(font);
        const QRectF textRect = metrics.boundingRect(m_routeDestinationLabel);
        const QSizeF size(textRect.width() + 12.0, textRect.height() + 6.0);
        const QRectF box = layout.place(size, destinationScreen, 14.0);
        if (!box.isNull()) {
            drawLabelBox(box, m_routeDestinationLabel,
                         m_routePreview ? theme.mapLabelTextDim : theme.mapLabelText, 5.0);
            ++m_displayedLabelCount;
        }
    }

    struct OriginLabel
    {
        QPointF anchor;
        QString text;
        bool local = false;
        bool preview = false;
    };
    QVector<OriginLabel> originLabels;
    const bool mergeOrigins = routeActive && localValid
        && nearlySameLocation(m_routeOrigin, m_localOrigin, kOriginMergeEpsilon);
    if (routeActive) {
        if (mergeOrigins) {
            OriginLabel label;
            label.anchor = originScreen;
            if (!m_localLabel.isEmpty())
                label.text = m_localLabel;
            else if (!m_routeOriginLabel.isEmpty())
                label.text = m_routeOriginLabel;
            else
                label.text = QStringLiteral("本地");
            label.preview = m_routePreview;
            originLabels.append(label);
        } else {
            OriginLabel routeLabel;
            routeLabel.anchor = originScreen;
            routeLabel.text = m_routeOriginLabel.isEmpty()
                ? QStringLiteral("本机") : m_routeOriginLabel;
            routeLabel.preview = m_routePreview;
            originLabels.append(routeLabel);
            if (localValid) {
                OriginLabel localLabel;
                localLabel.anchor = localScreen;
                localLabel.text = m_localLabel.isEmpty()
                    ? QStringLiteral("本地") : m_localLabel;
                localLabel.local = true;
                originLabels.append(localLabel);
            }
        }
    } else if (localValid) {
        OriginLabel localLabel;
        localLabel.anchor = localScreen;
        localLabel.text = m_localLabel.isEmpty()
            ? QStringLiteral("本地") : m_localLabel;
        localLabel.local = true;
        originLabels.append(localLabel);
    }

    for (const OriginLabel &label : originLabels) {
        if (label.text.isEmpty() || !layout.anchorVisible(label.anchor))
            continue;
        if (markerLabelDrawn
            && QLineF(label.anchor, markerScreen).length() <= kCoincidentAnchorPx)
            continue;
        QFont font = painter.font();
        font.setPointSize(9);
        painter.setFont(font);
        const QFontMetricsF metrics(font);
        const QRectF textRect = metrics.boundingRect(label.text);
        const QSizeF size(textRect.width() + 12.0, textRect.height() + 6.0);
        const QRectF box = layout.place(size, label.anchor, 12.0);
        if (box.isNull())
            continue;
        const QColor textColor = label.local
            ? theme.mapLabelTextDim
            : (label.preview ? theme.mapLabelTextDim : theme.mapLabelText);
        drawLabelBox(box, label.text, textColor, 5.0);
        ++m_displayedLabelCount;
    }

    if (!m_showHopRoute)
        return;

    QVector<bool> drawable;
    const QVector<QPointF> hopPoints = hopScreenPoints(drawable);
    int validCount = 0;
    for (bool isDrawable : drawable) {
        if (isDrawable)
            ++validCount;
    }
    if (validCount < 2)
        return;

    QVector<QPointF> suppressedAnchors;
    if (routeActive) {
        suppressedAnchors.append(originScreen);
        suppressedAnchors.append(destinationScreen);
    } else if (localValid) {
        suppressedAnchors.append(localScreen);
    }
    if (markerShown)
        suppressedAnchors.append(markerScreen);

    QFont font = painter.font();
    font.setPointSize(7);
    painter.setFont(font);
    const QFontMetricsF metrics(font);
    QVector<QPointF> visitedPoints;
    for (int i = 0; i < hopPoints.size(); ++i) {
        if (!drawable.at(i))
            continue;
        const QPointF point = hopPoints.at(i);
        bool duplicate = false;
        for (const QPointF &seen : visitedPoints) {
            if (QLineF(seen, point).length() <= kHopBadgeDedupePx) {
                duplicate = true;
                break;
            }
        }
        if (duplicate)
            continue;
        visitedPoints.append(point);

        bool nearAnchor = false;
        for (const QPointF &anchor : suppressedAnchors) {
            if (QLineF(anchor, point).length() <= kHopBadgeSuppressPx) {
                nearAnchor = true;
                break;
            }
        }
        if (nearAnchor || !layout.anchorVisible(point))
            continue;

        const QString number = QString::number(i + 1);
        const QRectF textRect = metrics.boundingRect(number);
        const qreal radius = qMax(textRect.width(), textRect.height()) / 2.0 + 4.0;
        const QRectF badgeBox = layout.placeBadge(radius, point);
        if (badgeBox.isNull())
            continue;

        painter.setPen(Qt::NoPen);
        painter.setBrush(theme.mapLabelBg);
        painter.drawEllipse(badgeBox);
        painter.setPen(QPen(theme.mapLabelBorder, 1.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(badgeBox);
        painter.setPen(theme.mapLabelText);
        painter.drawText(badgeBox, Qt::AlignCenter, number);
        ++m_displayedHopBadgeCount;
    }
}

void MapView::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)

    m_displayedLabelCount = 0;
    m_displayedHopBadgeCount = 0;

    if (m_contentOpacity <= 0.001)
        return;

    if (!m_defaultViewApplied && width() > 200 && height() > 200) {
        m_defaultViewApplied = true;
        centerOn(132.0, 30.0, 1.65);
    }

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const Theme::Palette &theme = Theme::palette();

    const qreal contentOpacity = m_contentOpacity;
    const qreal backgroundOpacity = m_backgroundOpacity;
    painter.setOpacity(contentOpacity);

    if (backgroundOpacity > 0.001) {
        painter.save();
        painter.setOpacity(contentOpacity * backgroundOpacity);
        QLinearGradient ocean(0, 0, 0, height());
        ocean.setColorAt(0.0, theme.mapOceanTop);
        ocean.setColorAt(0.55, theme.mapOceanMid);
        ocean.setColorAt(1.0, theme.mapOceanBottom);
        painter.fillRect(rect(), ocean);

        const double worldW = width() * m_zoom;
        const double originX = (this->width() - worldW) / 2.0 + m_pan.x();
        const int copyStart = worldW > 1.0
            ? static_cast<int>(std::floor((0.0 - originX) / worldW)) - 1
            : -1;
        const int copyEnd = worldW > 1.0
            ? static_cast<int>(std::ceil((this->width() - originX) / worldW)) + 1
            : 1;

        painter.setPen(QPen(theme.mapGrid, 0.8));
        for (int copy = copyStart; copy <= copyEnd; ++copy) {
            const double dx = copy * worldW;
            for (int lon = -180; lon <= 180; lon += 30) {
                const QPointF top = toScreen(project(lon, kMaxLatitude)) + QPointF(dx, 0);
                const QPointF bottom = toScreen(project(lon, -kMaxLatitude)) + QPointF(dx, 0);
                if (top.x() >= -1 && top.x() <= width() + 1)
                    painter.drawLine(top, bottom);
            }
            for (int lat = -60; lat <= 60; lat += 30) {
                const QPointF left = toScreen(project(-180, lat)) + QPointF(dx, 0);
                const QPointF right = toScreen(project(180, lat)) + QPointF(dx, 0);
                if (left.y() >= -1 && left.y() <= height() + 1)
                    painter.drawLine(left, right);
            }
        }

        for (int copy = copyStart; copy <= copyEnd; ++copy) {
            const double dx = copy * worldW;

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

            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(theme.mapCoast, 0.9));
            for (const QPolygonF &polygon : screenLand)
                painter.drawPolygon(polygon);
        }
        painter.restore();
        painter.setOpacity(contentOpacity);
    }

    if (m_showHopRoute)
        drawHopRoute(painter, theme);
    if (m_routeEnabled)
        drawRoute(painter, theme, !m_showHopRoute);

    const bool routeActive = hasRoute();
    const QPointF viewportCenter = QRectF(visibleViewportRect()).center();
    const bool localValid = m_localActive && validLonLat(m_localOrigin);
    const bool localMergedWithRoute = routeActive && localValid
        && nearlySameLocation(m_routeOrigin, m_localOrigin, kOriginMergeEpsilon);

    if (localValid && !localMergedWithRoute) {
        QPointF base = toScreen(project(m_localOrigin.x(), m_localOrigin.y()));
        base = copyNearestTo(base, viewportCenter.x());
        const QColor localInk = theme.mapLabelTextDim;
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(localInk.red(), localInk.green(), localInk.blue(), 34));
        painter.drawEllipse(base, 10.0, 10.0);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(QColor(localInk.red(), localInk.green(), localInk.blue(), 190),
                            1.6));
        painter.drawEllipse(base, 5.0, 5.0);
    }

    if (m_markerActive && validLonLat(m_marker)) {
        QPointF center;
        if (routeActive && markerCovers(m_routeDestination)) {
            const QPointF origin = copyNearestTo(
                toScreen(project(m_routeOrigin.x(), m_routeOrigin.y())),
                viewportCenter.x());
            center = copyNearestTo(
                toScreen(project(m_routeDestination.x(), m_routeDestination.y())),
                origin.x());
        } else {
            center = copyNearestTo(
                toScreen(project(m_marker.x(), m_marker.y())), viewportCenter.x());
        }

        const QColor accent = m_accentColor;
        const QColor haloNear = QColor(accent.red(), accent.green(), accent.blue(), 90);
        const QColor haloFar = QColor(accent.red(), accent.green(), accent.blue(), 40);
        const QColor ringColor = accent.lighter(145);

        constexpr qreal kTwoPi = 6.28318530717958647692;
        const qreal breath = 0.5 - 0.5 * std::cos(m_ambientPhase * kTwoPi);
        QColor breathingFar = haloFar;
        breathingFar.setAlpha(qRound(40 + 38 * breath));
        QColor breathingNear = haloNear;
        breathingNear.setAlpha(qRound(90 - 22 * breath));
        painter.setPen(Qt::NoPen);
        painter.setBrush(breathingFar);
        painter.drawEllipse(center, 14.0 + 7.0 * breath, 14.0 + 7.0 * breath);
        painter.setBrush(breathingNear);
        painter.drawEllipse(center, 8.0, 8.0);

        painter.setBrush(accent);
        painter.setPen(QPen(ringColor, 1.5));
        painter.drawEllipse(center, 4.5, 4.5);
    }

    drawOverlayLabels(painter, theme);
}

void MapView::wheelEvent(QWheelEvent *event)
{

    const double oldZoom = m_zoom;
    const double factor = event->angleDelta().y() > 0 ? 1.15 : 1.0 / 1.15;
    const double newZoom = qBound(1.0, oldZoom * factor, 8.0);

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

    const QPointF mouse = event->position();
    const double origin0X = (baseW - w0) / 2.0 + m_pan.x();
    const double origin0Y = (baseH - h0) / 2.0 + m_pan.y();

    const double nx = w0 > 0.0 ? (mouse.x() - origin0X) / w0 : 0.5;
    const double ny = h0 > 0.0 ? (mouse.y() - origin0Y) / h0 : 0.5;

    m_zoom = newZoom;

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

    clampPan();
    update();
    setCursor(Qt::ClosedHandCursor);
}

void MapView::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
        setCursor(Qt::OpenHandCursor);
    QWidget::mouseReleaseEvent(event);
}
