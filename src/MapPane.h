#pragma once
//
// Map page container that hosts the map view, status overlays and the bottom sheet.

#include <QVariantAnimation>
#include <QWidget>

class MapView;
class BottomSheet;
namespace M3 { class PillButton; }

class MapPane : public QWidget
{
    Q_OBJECT

public:
    explicit MapPane(QWidget *parent = nullptr);

    MapView *mapView() const { return m_map; }
    BottomSheet *bottomSheet() const { return m_sheet; }

    void setOverlayLeftInset(int pixels);
    int overlayLeftInset() const { return m_overlayLeftInset; }

    void setMapOpacity(qreal opacity);
    void applyTheme();
    void setMapVisible(bool visible, bool animate = true);
    bool isMapVisible() const { return m_mapVisible; }

    void setExitSummary(const QString &text);

signals:
    void exitChipClicked();
    void zoomInRequested();
    void zoomOutRequested();
    void resetViewRequested();

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void layoutChildren();
    void updateViewportInsets();

    MapView *m_map = nullptr;
    BottomSheet *m_sheet = nullptr;
    QWidget *m_hudLeft = nullptr;
    QWidget *m_hudRight = nullptr;
    M3::PillButton *m_exitChip = nullptr;
    bool m_mapVisible = true;
    qreal m_mapOpacity = 1.0;
    qreal m_animOpacity = 1.0;
    QVariantAnimation *m_opacityAnim = nullptr;
    int m_overlayLeftInset = 0;
    bool m_inLayout = false;
};
