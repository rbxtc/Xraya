#include "MapView.h"

#include "Theme.h"
#include "support/Motion.h"

#include <QFile>
#include <QFontMetricsF>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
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
    setAutoFillBackground(false);
    setAttribute(Qt::WA_OpaquePaintEvent, false);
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
    const double dLon = std::abs(wrapLongitude(m_marker.x() - lonLat.x()));
    return dLon < 0.02 && std::abs(m_marker.y() - lonLat.y()) < 0.02;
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

void MapView::startRouteAnimation()
{
    if (!Motion::enabled()) {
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
    const bool wanted = Motion::enabled() && (m_markerActive || hasRoute());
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

void MapView::setViewportBottomInset(int pixels)
{
    const int clamped = qBound(0, pixels, qMax(0, height() - 120));
    if (clamped == m_viewportBottomInset)
        return;
    m_viewportBottomInset = clamped;
    update();
}

void MapView::centerOn(double lon, double lat, double zoom)
{
    const double targetZoom = zoom > 0.0 ? zoom : 3.0;
    m_zoom = qBound(1.0, targetZoom, 8.0);

    const QPointF n = project(lon, lat);
    const double w = width() * m_zoom;
    const double h = height() * m_zoom;
    const double visibleBottom = qMax(120.0, static_cast<double>(height() - m_viewportBottomInset));
    const double centeredOriginX = width() / 2.0 - n.x() * w;
    const double centeredOriginY = visibleBottom / 2.0 - n.y() * h;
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
    m_contentOpacity = clamped;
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

    const QPointF origin = copyNearestTo(
        toScreen(project(m_routeOrigin.x(), m_routeOrigin.y())), width() / 2.0);
    const QPointF destination = copyNearestTo(
        toScreen(project(m_routeDestination.x(), m_routeDestination.y())), origin.x());

    const QColor previewInk(0x8F, 0x96, 0xA3);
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
        painter.setPen(m_routePreview ? QColor(0x8F, 0x96, 0xA3) : theme.mapLabelText);
        painter.drawText(box, Qt::AlignCenter, text);
    };

    QRectF destinationBox;
    bool hasDestinationBox = false;
    if (showDestination
        && !(markerAtDestination && !m_markerLabel.isEmpty())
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
    if (validCount < 2)
        return;

    const int count = m_routeHops.size();
    QVector<QPointF> screen(count);
    QVector<bool> drawable(count, false);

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

    if (m_contentOpacity <= 0.001)
        return;

    if (!m_defaultViewApplied && width() > 200 && height() > 200) {
        m_defaultViewApplied = true;
        centerOn(132.0, 30.0, 1.65);
    }

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const Theme::Palette &theme = Theme::palette();

    painter.setOpacity(m_contentOpacity);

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

    painter.setBrush(theme.mapLand);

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

    if (m_showHopRoute)
        drawHopRoute(painter, theme);
    if (m_routeEnabled)
        drawRoute(painter, theme, !m_showHopRoute);

    if (m_localActive && validLonLat(m_localOrigin)) {
        QPointF base = toScreen(project(m_localOrigin.x(), m_localOrigin.y()));
        base = copyNearestTo(base, width() / 2.0);
        const QColor localInk(0x8F, 0x96, 0xA3);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(localInk.red(), localInk.green(), localInk.blue(), 34));
        painter.drawEllipse(base, 10.0, 10.0);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(QColor(localInk.red(), localInk.green(), localInk.blue(), 190),
                            1.6));
        painter.drawEllipse(base, 5.0, 5.0);
        painter.setBrush(QColor(theme.mapLabelBg.red(), theme.mapLabelBg.green(),
                                theme.mapLabelBg.blue(), 200));
        painter.setPen(QPen(theme.mapLabelBorder, 1.0));
        const QString text = m_localLabel.isEmpty() ? QStringLiteral("本地") : m_localLabel;
        QFont labelFont = painter.font();
        labelFont.setPointSize(9);
        painter.setFont(labelFont);
        const QFontMetricsF labelMetrics(labelFont);
        const QRectF textRect = labelMetrics.boundingRect(text);
        QRectF box(base.x() + 10.0, base.y() - (textRect.height() + 6.0) / 2.0,
                   textRect.width() + 12.0, textRect.height() + 6.0);
        if (box.right() > width() - 2.0)
            box.moveLeft(base.x() - 10.0 - box.width());
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(theme.mapLabelBg.red(), theme.mapLabelBg.green(),
                                theme.mapLabelBg.blue(), 210));
        painter.drawRoundedRect(box, 5, 5);
        painter.setPen(QPen(theme.mapLabelBorder, 1.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(box, 5, 5);
        painter.setPen(localInk);
        painter.drawText(box, Qt::AlignCenter, text);
    }

    if (m_markerActive && m_marker.x() >= -180.0 && m_marker.y() >= -90.0) {
        QPointF base = toScreen(project(m_marker.x(), m_marker.y()));
        while (base.x() < 0)
            base.rx() += worldW;
        while (base.x() >= worldW)
            base.rx() -= worldW;
        const QPointF center = base;

        const QColor accent = m_accentColor;
        const QColor haloNear = QColor(accent.red(), accent.green(), accent.blue(), 90);
        const QColor haloFar = QColor(accent.red(), accent.green(), accent.blue(), 40);
        const QColor ringColor = accent.lighter(145);

        if (m_markerActive) {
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
        }

        painter.setBrush(m_markerActive ? accent : theme.textTertiary);
        painter.setPen(QPen(m_markerActive ? ringColor : theme.textTertiary.lighter(120),
                            1.5));
        painter.drawEllipse(center, 4.5, 4.5);

        QString markerText = m_markerLabel;
        if (!m_markerActive && !markerText.isEmpty())
            markerText += QStringLiteral(" (已断开)");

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
