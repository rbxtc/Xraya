#pragma once
//
// Custom-painted world map with node markers, route arcs and pan/zoom interaction.

#include <QColor>
#include <QPointF>
#include <QPolygonF>
#include <QRect>
#include <QString>
#include <QVector>
#include <QWidget>

class QPainter;
class QVariantAnimation;

namespace Theme { struct Palette; }

class MapView : public QWidget
{
    Q_OBJECT

public:
    explicit MapView(QWidget *parent = nullptr);

    void setMarker(const QPointF &lonLat, const QString &label);

    void setMarkerActive(bool active);
    bool markerActive() const { return m_markerActive; }

    void centerOn(double lon, double lat, double zoom = 0.0);
    void zoomBy(double factor);
    void resetView();
    void clearMarker();

    void setViewportInsets(int left, int top, int right, int bottom);
    void setViewportBottomInset(int pixels);
    int viewportBottomInset() const { return m_insetBottom; }
    QRect visibleViewportRect() const;

    void setContentOpacity(qreal opacity);
    qreal contentOpacity() const { return m_contentOpacity; }
    void setBackgroundOpacity(qreal opacity);
    qreal backgroundOpacity() const { return m_backgroundOpacity; }

    void setAccentColor(const QColor &color);
    QColor accentColor() const { return m_accentColor; }

    struct RoutePoint
    {
        double lon = 0.0;
        double lat = 0.0;
        QString label;
        QString ip;
        bool valid = false;
    };

    void setRouteEndpoints(const QPointF &originLonLat, const QString &originLabel,
                           const QPointF &destinationLonLat, const QString &destinationLabel);
    void clearRoute();
    void setRoutePreview(bool preview);
    bool routePreview() const { return m_routePreview; }

    void setLocalOrigin(const QPointF &lonLat, const QString &label);
    void clearLocalOrigin();

    void setRouteHops(const QVector<RoutePoint> &hops);
    void setShowHopRoute(bool enabled);
    bool showHopRoute() const { return m_showHopRoute; }
    bool hasRoute() const;
    int routeHopCount() const { return m_routeHops.size(); }

    int displayedLabelCount() const { return m_displayedLabelCount; }
    int displayedHopBadgeCount() const { return m_displayedHopBadgeCount; }

protected:
    void changeEvent(QEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    void loadLandmass();
    void clampPan();

    QPointF project(double lon, double lat) const;
    QPointF toScreen(const QPointF &normalized) const;

    bool validLonLat(const QPointF &lonLat) const;
    QPointF copyNearestTo(const QPointF &screen, double targetX) const;
    bool markerCovers(const QPointF &lonLat) const;
    void startRouteAnimation();
    void updateAmbientAnimation();
    QVector<QPointF> hopScreenPoints(QVector<bool> &drawable) const;

    void drawRoute(QPainter &painter, const Theme::Palette &theme, bool drawCurve);
    void drawHopRoute(QPainter &painter, const Theme::Palette &theme);
    void drawOverlayLabels(QPainter &painter, const Theme::Palette &theme);

    QVector<QPolygonF> m_land;
    QPointF m_marker{-1.0, -1.0};
    QString m_markerLabel;
    bool m_markerActive = false;
    QColor m_accentColor;
    double m_zoom = 1.0;
    QPointF m_pan;
    QPoint m_lastMouse;
    qreal m_contentOpacity = 1.0;
    qreal m_backgroundOpacity = 1.0;
    int m_insetLeft = 0;
    int m_insetTop = 0;
    int m_insetRight = 0;
    int m_insetBottom = 0;
    int m_displayedLabelCount = 0;
    int m_displayedHopBadgeCount = 0;

    QPointF m_routeOrigin{-1.0, -1.0};
    QPointF m_routeDestination{-1.0, -1.0};
    QString m_routeOriginLabel;
    QString m_routeDestinationLabel;
    bool m_routeEnabled = false;
    bool m_routePreview = false;
    QPointF m_localOrigin{-1.0, -1.0};
    QString m_localLabel;
    bool m_localActive = false;
    bool m_defaultViewApplied = false;

    QVector<RoutePoint> m_routeHops;
    bool m_showHopRoute = false;

    qreal m_routeProgress = 1.0;
    QVariantAnimation *m_routeAnim = nullptr;

    qreal m_ambientPhase = 0.0;
    QVariantAnimation *m_ambientAnim = nullptr;
};
