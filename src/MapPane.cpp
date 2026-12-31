#include "MapPane.h"

#include "BottomSheet.h"
#include "MapView.h"
#include "Theme.h"
#include "support/Motion.h"
#include "ui/M3.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QPainter>
#include <QResizeEvent>

namespace {

class HudSeparator : public QWidget
{
public:
    explicit HudSeparator(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setFixedSize(1, 18);
        setAutoFillBackground(false);
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
    }

protected:
    void changeEvent(QEvent *event) override
    {
        QWidget::changeEvent(event);
        if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange)
            update();
    }

    void paintEvent(QPaintEvent *) override
    {
        const Theme::Palette &palette = Theme::palette();
        const QColor base = palette.mapOceanMid;
        const QColor tone = palette.outlineVariant;
        constexpr qreal alpha = 120.0 / 255.0;
        const QColor blended(qRound(tone.red() * alpha + base.red() * (1.0 - alpha)),
                             qRound(tone.green() * alpha + base.green() * (1.0 - alpha)),
                             qRound(tone.blue() * alpha + base.blue() * (1.0 - alpha)));
        QPainter painter(this);
        painter.fillRect(rect(), blended);
    }
};

} // namespace

MapPane::MapPane(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("mapPane"));

    m_map = new MapView(this);

    m_sheet = new BottomSheet(this);
    m_sheet->raise();

    m_hudLeft = new QWidget(this);
    m_hudLeft->setObjectName(QStringLiteral("mapHudLeft"));
    auto *leftLayout = new QHBoxLayout(m_hudLeft);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(8);

    m_exitChip = new M3::PillButton(QStringLiteral("本地直连"), m_hudLeft);
    m_exitChip->setObjectName(QStringLiteral("mapExitChip"));
    m_exitChip->setButtonSize(M3::ButtonSize::Small);
    m_exitChip->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_exitChip->setFixedHeight(32);
    m_exitChip->setVariant(M3::ButtonVariant::Tonal);
    m_exitChip->setLeadingIcon(QStringLiteral(":/icons/globe.svg"), 14);
    m_exitChip->setToolTip(QStringLiteral("点击重新探测出口 IP"));
    connect(m_exitChip, &QPushButton::clicked, this, &MapPane::exitChipClicked);
    leftLayout->addWidget(m_exitChip);

    m_hudRight = new QWidget(this);
    m_hudRight->setObjectName(QStringLiteral("mapHudRight"));
    auto *rightLayout = new QHBoxLayout(m_hudRight);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(0);
    const struct { const char *text; const char *name; const char *tip; } kZoom[] = {
        {"＋", "mapZoomIn", "放大地图"},
        {"−", "mapZoomOut", "缩小地图"},
        {"⌖", "mapZoomReset", "复位到当前节点 / 默认视野"},
    };
    for (int i = 0; i < 3; ++i) {
        auto *button = new M3::PillButton(QString::fromUtf8(kZoom[i].text), m_hudRight);
        button->setObjectName(QString::fromLatin1(kZoom[i].name));
        button->setButtonSize(M3::ButtonSize::Small);
        button->setVariant(M3::ButtonVariant::Tonal);
        button->setFixedSize(32, 32);
        button->setToolTip(QString::fromUtf8(kZoom[i].tip));
        if (i == 0)
            connect(button, &QPushButton::clicked, this, &MapPane::zoomInRequested);
        else if (i == 1)
            connect(button, &QPushButton::clicked, this, &MapPane::zoomOutRequested);
        else
            connect(button, &QPushButton::clicked, this, &MapPane::resetViewRequested);
        rightLayout->addWidget(button);
        if (i < 2) {
            auto *sep = new HudSeparator(m_hudRight);
            rightLayout->addWidget(sep, 0, Qt::AlignVCenter);
        }
    }

    connect(m_sheet, &BottomSheet::snapChanged, this,
            [this](BottomSheet::Snap) { layoutChildren(); });
    connect(m_sheet, &BottomSheet::overlayGeometryChanged, this,
            [this] { layoutChildren(); });
    connect(m_sheet, &BottomSheet::heightChanged, this,
            [this](int) { layoutChildren(); });

    setAutoFillBackground(false);

    layoutChildren();
}

void MapPane::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    layoutChildren();
}

void MapPane::setMapOpacity(qreal opacity)
{
    m_mapOpacity = qBound(0.0, opacity, 1.0);
    m_map->setContentOpacity(m_mapOpacity * m_animOpacity);
}

void MapPane::setMapVisible(bool visible, bool animate)
{
    m_mapVisible = visible;
    updateViewportInsets();

    if (m_opacityAnim)
        m_opacityAnim->stop();

    const qreal from = m_animOpacity;
    const qreal to = visible ? 1.0 : 0.0;
    if (!animate || !isVisible() || !Motion::enabled() || qFuzzyCompare(from, to)) {
        m_animOpacity = to;
        m_map->setContentOpacity(m_mapOpacity * to);
        return;
    }

    if (!m_opacityAnim) {
        m_opacityAnim = new QVariantAnimation(this);
        m_opacityAnim->setDuration(180);
        m_opacityAnim->setEasingCurve(QEasingCurve::OutCubic);
        connect(m_opacityAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
            m_animOpacity = v.toReal();
            m_map->setContentOpacity(m_mapOpacity * m_animOpacity);
        });
    }
    m_opacityAnim->stop();
    m_opacityAnim->setStartValue(from);
    m_opacityAnim->setEndValue(to);
    m_opacityAnim->start();
}

void MapPane::setOverlayLeftInset(int pixels)
{
    const int maxInset = qMax(0, width() * 40 / 100);
    const int clamped = qBound(0, pixels, maxInset);
    if (clamped == m_overlayLeftInset)
        return;
    m_overlayLeftInset = clamped;
    layoutChildren();
}

void MapPane::layoutChildren()
{
    if (!m_map || !m_sheet || m_inLayout)
        return;
    m_inLayout = true;

    m_map->setGeometry(rect());

    m_sheet->setGeometry(rect());
    m_sheet->setOverlayLeftInset(m_overlayLeftInset);
    m_sheet->raise();

    if (m_hudRight)
        m_hudRight->adjustSize();
    const int rightHudWidth = m_hudRight ? m_hudRight->width() : 0;

    if (m_hudLeft) {
        if (m_exitChip) {
            m_exitChip->setFixedHeight(32);
            const int desiredWidth = m_exitChip->sizeHint().width();
            const int horizontalChrome = m_overlayLeftInset + 16 + 16 + rightHudWidth + 8;
            const int availableWidth = qMax(72, width() - horizontalChrome);
            m_exitChip->setFixedWidth(qMin(desiredWidth, availableWidth));
        }
        m_hudLeft->adjustSize();
        m_hudLeft->move(m_overlayLeftInset + 16, 16);
        m_hudLeft->raise();
    }

    if (m_hudRight) {
        const QRect inspectorRect = m_sheet->visibleInspectorGeometry();
        const int maxRight = qMax(0, width() - 16 - m_hudRight->width());
        const int minLeft = m_hudLeft
            ? m_hudLeft->x() + m_hudLeft->width() + 8
            : m_overlayLeftInset + 16 + 8;
        int x = inspectorRect.isNull()
            ? maxRight
            : inspectorRect.left() - 12 - m_hudRight->width();
        x = qBound(0, x, maxRight);
        if (minLeft <= maxRight)
            x = qMax(x, minLeft);
        m_hudRight->move(x, 16);
        m_hudRight->raise();
    }

    updateViewportInsets();

    if (m_hudLeft)
        m_hudLeft->raise();
    if (m_hudRight)
        m_hudRight->raise();

    m_inLayout = false;
}

void MapPane::setExitSummary(const QString &text)
{
    if (!m_exitChip || text.isEmpty())
        return;
    if (m_exitChip->text() != text)
        m_exitChip->setText(text);
    m_exitChip->setToolTip(text);
    m_exitChip->updateGeometry();
    if (m_hudLeft)
        m_hudLeft->adjustSize();
    layoutChildren();
}

void MapPane::updateViewportInsets()
{
    if (!m_map || !m_sheet)
        return;

    const QRect inspectorRect = m_sheet->visibleInspectorGeometry();
    const int rightInset = inspectorRect.isNull()
        ? 12 : qMax(12, width() - inspectorRect.left() + 12);
    const int bottomInset = m_mapVisible ? m_sheet->bottomInset() + 8 : 0;
    m_map->setViewportInsets(m_overlayLeftInset, 12, rightInset, bottomInset);
}
