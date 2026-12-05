#include "MapPane.h"

#include "BottomSheet.h"
#include "MapView.h"
#include "ui/M3.h"

#include <QHBoxLayout>
#include <QResizeEvent>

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
    m_exitChip->setFixedHeight(34);
    m_exitChip->setVariant(M3::ButtonVariant::Tonal);
    m_exitChip->setLeadingIcon(QStringLiteral(":/icons/globe.svg"), 14);
    m_exitChip->setToolTip(QStringLiteral("点击重新探测出口 IP"));
    connect(m_exitChip, &QPushButton::clicked, this, &MapPane::exitChipClicked);
    leftLayout->addWidget(m_exitChip);

    m_proxyChip = new M3::PillButton(QStringLiteral("仅本地端口"), m_hudLeft);
    m_proxyChip->setObjectName(QStringLiteral("mapProxyChip"));
    m_proxyChip->setButtonSize(M3::ButtonSize::Small);
    m_proxyChip->setFixedHeight(34);
    m_proxyChip->setVariant(M3::ButtonVariant::Outlined);
    m_proxyChip->setLeadingIcon(QStringLiteral(":/icons/power.svg"), 14);
    m_proxyChip->setToolTip(QStringLiteral("点击接管 / 恢复系统代理"));
    connect(m_proxyChip, &QPushButton::clicked, this, &MapPane::proxyChipClicked);
    leftLayout->addWidget(m_proxyChip);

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
        button->setFixedSize(34, 34);
        button->setToolTip(QString::fromUtf8(kZoom[i].tip));
        if (i == 0)
            connect(button, &QPushButton::clicked, this, &MapPane::zoomInRequested);
        else if (i == 1)
            connect(button, &QPushButton::clicked, this, &MapPane::zoomOutRequested);
        else
            connect(button, &QPushButton::clicked, this, &MapPane::resetViewRequested);
        rightLayout->addWidget(button);
        if (i < 2) {
            auto *sep = new QWidget(m_hudRight);
            sep->setFixedWidth(1);
            sep->setFixedHeight(18);
            sep->setStyleSheet(QStringLiteral("background: rgba(128,132,144,90);"));
            rightLayout->addWidget(sep, 0, Qt::AlignVCenter);
        }
    }

    connect(m_sheet, &BottomSheet::heightChanged, this, [this](int) { positionSheet(); });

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
    if (m_map && m_sheet)
        m_map->setViewportBottomInset(visible ? m_sheet->height() + 12 : 0);

    if (m_opacityAnim)
        m_opacityAnim->stop();

    const qreal from = m_animOpacity;
    const qreal to = visible ? 1.0 : 0.0;
    if (qFuzzyCompare(from, to)) {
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
    const int maxInset = qMax(0, width() * 40 / 100);
    const int clamped = qBound(0, pixels, maxInset);
    if (clamped == m_overlayLeftInset)
        return;
    m_overlayLeftInset = clamped;
    layoutChildren();
}

void MapPane::layoutChildren()
{
    if (!m_map || !m_sheet)
        return;

    m_map->setGeometry(rect());

    m_sheet->syncGeometry();
    positionSheet();
    m_sheet->raise();

    if (m_hudLeft) {
        m_hudLeft->adjustSize();
        m_hudLeft->move(m_overlayLeftInset + 16, 16);
        m_hudLeft->raise();
    }
    if (m_hudRight) {
        m_hudRight->adjustSize();
        m_hudRight->move(qMax(0, width() - m_hudRight->width() - 16), 16);
        m_hudRight->raise();
    }
}

void MapPane::setExitSummary(const QString &text)
{
    if (m_exitChip && !text.isEmpty())
        m_exitChip->setText(text);
}

void MapPane::setProxySummary(const QString &text)
{
    if (m_proxyChip && !text.isEmpty())
        m_proxyChip->setText(text);
}

void MapPane::positionSheet()
{
    if (!m_sheet)
        return;
    const int sheetHeight = m_sheet->height();
    const int sheetWidth = qMax(0, width() - m_overlayLeftInset);
    m_sheet->move(m_overlayLeftInset, qMax(0, height() - sheetHeight));
    m_sheet->resize(sheetWidth, sheetHeight);

    m_map->setViewportBottomInset(m_mapVisible ? sheetHeight + 12 : 0);
}
