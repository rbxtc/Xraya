#include "M3.h"

#include "Theme.h"
#include "support/Motion.h"

#include <QApplication>
#include <QDialog>
#include <QEasingCurve>
#include <QEnterEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QGraphicsOpacityEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIntValidator>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPropertyAnimation>
#include <QResizeEvent>
#include <QScreen>
#include <QSignalBlocker>
#include <QStyleOptionViewItem>
#include <QTextCursor>
#include <QTimer>
#include <QVBoxLayout>
#include <QVariantAnimation>
#include <QWindow>

#include <algorithm>
#include <cmath>

namespace M3 {

namespace {

QColor blend(const QColor &foreground, const QColor &background, qreal alpha)
{
    const qreal a = qBound(0.0, alpha, 1.0);
    return QColor(qRound(foreground.red() * a + background.red() * (1.0 - a)),
                  qRound(foreground.green() * a + background.green() * (1.0 - a)),
                  qRound(foreground.blue() * a + background.blue() * (1.0 - a)));
}

QPixmap tintedPixmap(const QString &resourcePath, const QColor &color, int pixels)
{
    if (resourcePath.isEmpty())
        return {};
    const QIcon source(resourcePath);
    if (source.isNull())
        return {};

    const int px = std::max(1, pixels);
    QPixmap glyph = source.pixmap(QSize(px, px) * 2);
    if (glyph.isNull())
        return {};
    glyph.setDevicePixelRatio(1.0);

    QPixmap canvas(QSize(px, px) * 2);
    canvas.fill(Qt::transparent);
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.drawPixmap(0, 0, glyph.scaled(canvas.size(), Qt::KeepAspectRatio,
                                          Qt::SmoothTransformation));
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(canvas.rect(), color);
    painter.end();
    canvas.setDevicePixelRatio(2.0);
    return canvas;
}

class Scrim : public QWidget
{
public:
    explicit Scrim(QWidget *parent)
        : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents, false);
        setAttribute(Qt::WA_NoSystemBackground, true);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QColor color = Theme::palette().scrim;
        color.setAlpha(qMax(color.alpha(), 150));
        QPainter painter(this);
        painter.fillRect(rect(), color);
    }
};

class DropdownPopup : public QFrame
{
public:
    explicit DropdownPopup(QWidget *parent)
        : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint)
    {
        setAttribute(Qt::WA_TranslucentBackground, true);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const Theme::Palette &p = Theme::palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.setPen(QPen(p.outlineVariant, 1.0));
        painter.setBrush(p.surfaceHigh);
        painter.drawRoundedRect(box, 16, 16);
    }
};

constexpr int kRailItemGap = 4;
constexpr int kRailTopMargin = 12;
constexpr int kRailBottomMargin = 16;
constexpr int kRailBadge = 64;
// Slide duration for the selected pill in milliseconds. Icons and labels do not animate.
constexpr int kSidebarIndicatorMotionMs = 260;

} // namespace

QColor cardColor(CardRole role)
{
    const Theme::Palette &p = Theme::palette();
    switch (role) {
    case CardRole::SurfaceLowest:      return p.surfaceLowest;
    case CardRole::SurfaceLow:         return p.surfaceLow;
    case CardRole::SurfaceContainer:   return p.surfaceContainer;
    case CardRole::SurfaceHigh:        return p.surfaceHigh;
    case CardRole::SurfaceHighest:     return p.surfaceHighest;
    case CardRole::PrimaryContainer:   return p.primaryContainer;
    case CardRole::SecondaryContainer: return p.secondaryContainer;
    case CardRole::TertiaryContainer:  return p.tertiaryContainer;
    case CardRole::ErrorContainer:     return p.errorContainer;
    case CardRole::Transparent:        return QColor(Qt::transparent);
    }
    return p.surfaceLow;
}

// Card
Card::Card(CardRole role, int radius, QWidget *parent)
    : QWidget(parent)
    , m_role(role)
    , m_radius(radius)
{
    setAttribute(Qt::WA_Hover, true);
    setAttribute(Qt::WA_StyledBackground, false);
}

void Card::setRole(CardRole role)
{
    if (m_role == role)
        return;
    m_role = role;
    update();
}

void Card::setRadius(int radius)
{
    if (m_radius == radius)
        return;
    m_radius = radius;
    update();
}

void Card::setInteractive(bool interactive)
{
    if (m_interactive == interactive)
        return;
    m_interactive = interactive;
    setCursor(interactive ? Qt::PointingHandCursor : Qt::ArrowCursor);
    update();
}

void Card::setSelected(bool selected)
{
    if (m_selected == selected)
        return;
    m_selected = selected;
    update();
}

void Card::setHairline(bool enabled)
{
    if (m_hairline == enabled)
        return;
    m_hairline = enabled;
    update();
}

void Card::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const int radius = std::min(m_radius, static_cast<int>(box.height() / 2));

    QColor background = cardColor(m_role);
    if (m_interactive && (m_hovered || m_pressed)) {
        const Theme::Palette &p = Theme::palette();
        const qreal alpha = m_pressed ? 0.12 : 0.06;
        background = blend(p.onSurface, background.isValid() ? background : p.surfaceLow,
                           alpha);
    }

    if (background.alpha() > 0) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(background);
        painter.drawRoundedRect(box, radius, radius);
    }

    if (m_hairline) {
        QColor border = Theme::palette().outlineVariant;
        border.setAlpha(130);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(border, 1.0));
        painter.drawRoundedRect(box, radius, radius);
    }

    if (m_selected) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(Theme::palette().primary, 1.5));
        painter.drawRoundedRect(box, radius, radius);
    }
}

void Card::mousePressEvent(QMouseEvent *event)
{
    if (m_interactive && event->button() == Qt::LeftButton) {
        m_pressed = true;
        update();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void Card::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_interactive && m_pressed && event->button() == Qt::LeftButton) {
        const bool inside = rect().contains(event->position().toPoint());
        m_pressed = false;
        update();
        if (inside)
            emit clicked();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void Card::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QWidget::enterEvent(event);
}

void Card::leaveEvent(QEvent *event)
{
    m_hovered = false;
    m_pressed = false;
    update();
    QWidget::leaveEvent(event);
}

// PillButton
PillButton::PillButton(const QString &text, QWidget *parent)
    : QPushButton(text, parent)
{
    setProperty("m3Pill", true);
    setAttribute(Qt::WA_Hover, true);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    setAutoDefault(false);
    setDefault(false);
    setFlat(true);

    m_morphAnim = new QPropertyAnimation(this, "morphProgress", this);
    m_morphAnim->setDuration(Motion::duration(240));
    m_morphAnim->setEasingCurve(QEasingCurve::OutCubic);

    m_spinAnim = new QVariantAnimation(this);
    m_spinAnim->setDuration(900);
    m_spinAnim->setStartValue(0.0);
    m_spinAnim->setEndValue(360.0);
    m_spinAnim->setLoopCount(-1);
    m_spinAnim->setEasingCurve(QEasingCurve::Linear);
    connect(m_spinAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_spinAngle = v.toReal();
        update();
    });
}

void PillButton::setVariant(ButtonVariant variant)
{
    if (m_variant == variant)
        return;
    m_variant = variant;
    update();
}

void PillButton::setButtonSize(ButtonSize size)
{
    if (m_size == size)
        return;
    m_size = size;
    updateGeometry();
    update();
}

void PillButton::setLeadingIcon(const QString &resourcePath, int pixels)
{
    m_iconResource = resourcePath;
    m_iconPixels = std::max(8, pixels);
    updateGeometry();
    update();
}

void PillButton::clearLeadingIcon()
{
    m_iconResource.clear();
    updateGeometry();
    update();
}

void PillButton::setTrailingIcon(const QString &resourcePath, int pixels)
{
    m_trailingIconResource = resourcePath;
    m_trailingIconPixels = std::max(8, pixels);
    updateGeometry();
    update();
}

void PillButton::clearTrailingIcon()
{
    m_trailingIconResource.clear();
    updateGeometry();
    update();
}

void PillButton::setIconOnly(bool iconOnly)
{
    if (m_iconOnly == iconOnly)
        return;
    m_iconOnly = iconOnly;
    updateGeometry();
    update();
}

void PillButton::setCornerRadius(int radius)
{
    m_cornerRadius = radius;
    update();
}

void PillButton::setSelected(bool selected)
{
    if (m_selected == selected)
        return;
    m_selected = selected;
    update();
}

void PillButton::setMorphProgress(qreal progress)
{
    const qreal clamped = qBound(0.0, progress, 1.0);
    if (qFuzzyCompare(m_morphProgress, clamped))
        return;
    m_morphProgress = clamped;
    update();
}

void PillButton::morphTo(qreal target, bool animate)
{
    const qreal clamped = qBound(0.0, target, 1.0);
    if (!animate || !Motion::enabled() || !isVisible()) {
        if (m_morphAnim)
            m_morphAnim->stop();
        setMorphProgress(clamped);
        return;
    }
    if (m_morphAnim->state() == QAbstractAnimation::Running)
        m_morphAnim->stop();
    m_morphAnim->setStartValue(m_morphProgress);
    m_morphAnim->setEndValue(clamped);
    m_morphAnim->start();
}

void PillButton::setLoading(bool loading)
{
    m_loading = loading;
    updateLoadingAnimation();
    update();
}

void PillButton::updateLoadingAnimation()
{
    if (m_loading && isVisible() && Motion::enabled()) {
        if (m_spinAnim->state() != QAbstractAnimation::Running)
            m_spinAnim->start();
    } else {
        m_spinAnim->stop();
        m_spinAngle = 250.0;
    }
}

void PillButton::showEvent(QShowEvent *event)
{
    QPushButton::showEvent(event);
    updateLoadingAnimation();
}

void PillButton::hideEvent(QHideEvent *event)
{
    m_spinAnim->stop();
    if (m_morphAnim->state() == QAbstractAnimation::Running) {
        const qreal target = m_morphAnim->endValue().toReal();
        m_morphAnim->stop();
        setMorphProgress(target);
    }
    QPushButton::hideEvent(event);
}

void PillButton::refreshTheme()
{
    update();
}

QColor PillButton::containerColor() const
{
    const Theme::Palette &p = Theme::palette();
    if (!isEnabled()) {
        if (m_variant == ButtonVariant::Outlined || m_variant == ButtonVariant::Text)
            return Qt::transparent;
        return p.surfaceHigh;
    }
    switch (m_variant) {
    case ButtonVariant::Filled:  return p.primary;
    case ButtonVariant::Tonal:   return p.secondaryContainer;
    case ButtonVariant::Outlined:
    case ButtonVariant::Text:    return Qt::transparent;
    case ButtonVariant::Error:   return p.error;
    }
    return p.primary;
}

QColor PillButton::contentColor() const
{
    const Theme::Palette &p = Theme::palette();
    if (!isEnabled())
        return p.textDisabled;
    switch (m_variant) {
    case ButtonVariant::Filled:  return p.onPrimary;
    case ButtonVariant::Tonal:   return p.onSecondaryContainer;
    case ButtonVariant::Outlined:
    case ButtonVariant::Text:    return p.primary;
    case ButtonVariant::Error:   return p.onError;
    }
    return p.onPrimary;
}

int PillButton::heightForSize() const
{
    switch (m_size) {
    case ButtonSize::Small:  return 32;
    case ButtonSize::Large:  return 56;
    case ButtonSize::Medium: return 40;
    }
    return 40;
}

int PillButton::horizontalPadding() const
{
    switch (m_size) {
    case ButtonSize::Small:  return 18;
    case ButtonSize::Large:  return 32;
    case ButtonSize::Medium: return 24;
    }
    return 24;
}

QFont PillButton::labelFont() const
{
    QFont font = QWidget::font();
    font.setPixelSize(m_size == ButtonSize::Small ? 13 : 14);
    font.setWeight(QFont::DemiBold);
    return font;
}

QSize PillButton::sizeHint() const
{
    const int height = heightForSize();
    if (m_iconOnly)
        return QSize(height, height);

    const QFontMetrics metrics(labelFont());
    int width = metrics.horizontalAdvance(text()) + horizontalPadding() * 2 + 4;
    if (!m_iconResource.isEmpty())
        width += m_iconPixels + 8;
    if (!m_trailingIconResource.isEmpty())
        width += m_trailingIconPixels + 6;
    return QSize(std::max(width, height), height);
}

QSize PillButton::minimumSizeHint() const
{
    return sizeHint();
}

void PillButton::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const int buttonHeight = heightForSize();
    const int contentHeight = height();
    const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const int pillRadius = m_cornerRadius >= 0
                               ? m_cornerRadius
                               : std::min(buttonHeight, static_cast<int>(box.height())) / 2;
    const int squircleRadius = 16;
    const int radius = qRound(pillRadius + (squircleRadius - pillRadius) * m_morphProgress);

    const QColor background = containerColor();
    const QColor foreground = contentColor();

    if (background.alpha() > 0) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(background);
        painter.drawRoundedRect(box, radius, radius);
    }

    if (m_variant == ButtonVariant::Outlined) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(Theme::palette().outline, 1.0));
        painter.drawRoundedRect(box, radius, radius);
    }

    if (isEnabled() && (underMouse() || isDown())) {
        QColor layer = foreground;
        layer.setAlpha(isDown() ? 31 : 20);
        painter.setPen(Qt::NoPen);
        painter.setBrush(layer);
        painter.drawRoundedRect(box, radius, radius);
    }

    if (hasFocus() && m_focusVisible) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(Theme::palette().primary, 2.0));
        painter.drawRoundedRect(box.adjusted(1, 1, -1, -1), radius > 2 ? radius - 2 : radius,
                                radius > 2 ? radius - 2 : radius);
    } else if (m_selected) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(Theme::palette().primary, 1.0));
        painter.drawRoundedRect(box.adjusted(1, 1, -1, -1),
                                radius > 2 ? radius - 1 : radius,
                                radius > 2 ? radius - 1 : radius);
    }

    const QIcon icon = m_iconResource.isEmpty()
                           ? QIcon()
                           : QIcon(tintedPixmap(m_iconResource, foreground,
                                                m_iconOnly ? (buttonHeight >= 56 ? 24 : 20)
                                                           : m_iconPixels));
    const QIcon trailingIcon = m_trailingIconResource.isEmpty()
                                   ? QIcon()
                                   : QIcon(tintedPixmap(m_trailingIconResource, foreground,
                                                        m_trailingIconPixels));

    auto drawSpinner = [&](const QRect &area) {
        painter.setBrush(Qt::NoBrush);
        QPen pen(foreground, 2.2);
        pen.setCapStyle(Qt::RoundCap);
        painter.setPen(pen);
        const QRectF arc = QRectF(area).adjusted(2, 2, -2, -2);
        painter.drawArc(arc, qRound(-m_spinAngle * 16.0), 120 * 16);
    };

    painter.setPen(foreground);
    painter.setFont(labelFont());

    if (m_iconOnly) {
        const int px = buttonHeight >= 56 ? 24 : 20;
        const QRect iconRect(rect().center().x() - px / 2,
                             rect().center().y() - px / 2, px, px);
        if (m_loading) {
            drawSpinner(iconRect);
        } else if (!icon.isNull()) {
            icon.paint(&painter, iconRect, Qt::AlignCenter,
                       isEnabled() ? QIcon::Normal : QIcon::Disabled);
        }
        return;
    }

    const QFontMetrics metrics(labelFont());
    const bool showIndicator = m_loading || !icon.isNull();
    const int gap = showIndicator ? 8 : 0;
    const int iconWidth = showIndicator ? m_iconPixels : 0;
    const int trailingWidth = trailingIcon.isNull() ? 0 : m_trailingIconPixels;
    const int trailingGap = trailingWidth > 0 ? 6 : 0;
    const int fullTextWidth = metrics.horizontalAdvance(text());
    const int chromeWidth = iconWidth + gap + trailingWidth + trailingGap;
    const int maxPadding = qMax(0, (width() - chromeWidth - fullTextWidth) / 2);
    const int padding = std::min(horizontalPadding(), maxPadding);
    const int available = width() - padding * 2 - chromeWidth;
    const QString label = metrics.elidedText(text(), Qt::ElideRight, std::max(0, available));
    const int textWidth = metrics.horizontalAdvance(label);
    const int totalWidth = iconWidth + gap + textWidth + trailingGap + trailingWidth;

    int x = (width() - totalWidth) / 2;
    if (showIndicator) {
        const QRect iconRect(x, (contentHeight - m_iconPixels) / 2, m_iconPixels, m_iconPixels);
        if (m_loading) {
            drawSpinner(iconRect);
        } else {
            icon.paint(&painter, iconRect, Qt::AlignCenter,
                       isEnabled() ? QIcon::Normal : QIcon::Disabled);
        }
        x += m_iconPixels + gap;
    }
    const QRect textRect(x, 0, textWidth, contentHeight);
    painter.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, label);
    x += textWidth;
    if (trailingWidth > 0) {
        x += trailingGap;
        const QRect iconRect(x, (contentHeight - m_trailingIconPixels) / 2,
                             m_trailingIconPixels, m_trailingIconPixels);
        trailingIcon.paint(&painter, iconRect, Qt::AlignCenter,
                           isEnabled() ? QIcon::Normal : QIcon::Disabled);
    }
}

void PillButton::enterEvent(QEnterEvent *event)
{
    update();
    QPushButton::enterEvent(event);
}

void PillButton::leaveEvent(QEvent *event)
{
    update();
    QPushButton::leaveEvent(event);
}

void PillButton::focusInEvent(QFocusEvent *event)
{
    const Qt::FocusReason reason = event->reason();
    m_focusVisible = reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason
                     || reason == Qt::ShortcutFocusReason;
    update();
    QPushButton::focusInEvent(event);
}

void PillButton::focusOutEvent(QFocusEvent *event)
{
    m_focusVisible = false;
    update();
    QPushButton::focusOutEvent(event);
}

// Slider
Slider::Slider(QWidget *parent)
    : QSlider(Qt::Horizontal, parent)
{
    setMinimumHeight(32);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAttribute(Qt::WA_Hover, true);

    m_thumbAnim = new QVariantAnimation(this);
    m_thumbAnim->setDuration(120);
    m_thumbAnim->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_thumbAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_thumbWidth = v.toReal();
        update();
    });
}

QSize Slider::sizeHint() const
{
    return QSize(260, 32);
}

QSize Slider::minimumSizeHint() const
{
    return QSize(120, 32);
}

void Slider::animateThumbWidth(qreal target)
{
    if (qFuzzyCompare(m_thumbWidth, target)
        && m_thumbAnim->state() != QAbstractAnimation::Running) {
        return;
    }
    m_thumbAnim->stop();
    if (!Motion::enabled()) {
        m_thumbWidth = target;
        update();
        return;
    }
    m_thumbAnim->setStartValue(m_thumbWidth);
    m_thumbAnim->setEndValue(target);
    m_thumbAnim->start();
}

void Slider::updateValueFromPosition(int x)
{
    const int left = 10;
    const int usable = qMax(1, width() - 20);
    const qreal ratio = qBound(0.0, (x - left) / qreal(usable), 1.0);
    setValue(minimum() + qRound(ratio * (maximum() - minimum())));
}

void Slider::paintEvent(QPaintEvent *)
{
    const Theme::Palette &p = Theme::palette();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF track(10.0, (height() - 16.0) / 2.0, qMax(1, width() - 20), 16.0);
    const qreal ratio = maximum() > minimum()
                            ? (value() - minimum()) / qreal(maximum() - minimum())
                            : 0.0;
    const qreal thumbCenter = track.left() + ratio * track.width();
    const qreal thumbWidth = m_dragging ? 12.0 : m_thumbWidth;
    const qreal gap = 4.0;

    painter.setPen(Qt::NoPen);
    painter.setBrush(isEnabled() ? p.surfaceHighest : p.surfaceHigh);
    painter.drawRoundedRect(track, 8, 8);

    QPainterPath clip;
    clip.addRoundedRect(track, 8, 8);
    painter.save();
    painter.setClipPath(clip);
    painter.setBrush(isEnabled() ? p.primary : p.textDisabled);
    const qreal activeRight = qBound(track.left(), thumbCenter - thumbWidth / 2.0 - gap,
                                     track.right());
    painter.drawRect(QRectF(track.left(), track.top(), activeRight - track.left(),
                            track.height()));
    painter.restore();

    painter.setPen(Qt::NoPen);
    QColor stop = isEnabled() ? p.onSurfaceVariant : p.textDisabled;
    stop.setAlpha(150);
    painter.setBrush(stop);
    const qreal dotY = track.center().y() - 2.0;
    painter.drawEllipse(QRectF(track.left() + 5.0, dotY, 4.0, 4.0));
    painter.drawEllipse(QRectF(track.right() - 9.0, dotY, 4.0, 4.0));

    const QRectF thumb(thumbCenter - thumbWidth / 2.0, track.center().y() - 12.0,
                       thumbWidth, 24.0);
    painter.setBrush(isEnabled() ? p.primary : p.textDisabled);
    painter.setPen(Qt::NoPen);
    painter.drawRoundedRect(thumb, thumbWidth / 2.0, thumbWidth / 2.0);

    if (hasFocus() && m_focusVisible) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(p.primary, 2.0));
        painter.drawRoundedRect(track.adjusted(-4, -4, 4, 4), 12, 12);
    }
}

void Slider::mousePressEvent(QMouseEvent *event)
{
    if (!isEnabled()) {
        QSlider::mousePressEvent(event);
        return;
    }
    if (event->button() == Qt::LeftButton) {
        m_dragging = true;
        animateThumbWidth(12.0);
        updateValueFromPosition(event->position().toPoint().x());
        setSliderDown(true);
        event->accept();
        return;
    }
    QSlider::mousePressEvent(event);
}

void Slider::mouseMoveEvent(QMouseEvent *event)
{
    if (m_dragging) {
        updateValueFromPosition(event->position().toPoint().x());
        event->accept();
        return;
    }
    QSlider::mouseMoveEvent(event);
}

void Slider::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_dragging && event->button() == Qt::LeftButton) {
        m_dragging = false;
        setSliderDown(false);
        animateThumbWidth(m_hovered ? 10.0 : 8.0);
        emit sliderReleased();
        event->accept();
        return;
    }
    QSlider::mouseReleaseEvent(event);
}

void Slider::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    if (!m_dragging)
        animateThumbWidth(10.0);
    QSlider::enterEvent(event);
}

void Slider::leaveEvent(QEvent *event)
{
    m_hovered = false;
    if (!m_dragging)
        animateThumbWidth(8.0);
    QSlider::leaveEvent(event);
}

void Slider::focusInEvent(QFocusEvent *event)
{
    m_focusVisible = event->reason() == Qt::TabFocusReason
                     || event->reason() == Qt::BacktabFocusReason
                     || event->reason() == Qt::ShortcutFocusReason;
    update();
    QSlider::focusInEvent(event);
}

void Slider::focusOutEvent(QFocusEvent *event)
{
    m_focusVisible = false;
    update();
    QSlider::focusOutEvent(event);
}

// SegmentedControl
SegmentedControl::SegmentedControl(QWidget *parent)
    : QWidget(parent)
{
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAttribute(Qt::WA_Hover, true);
    setFixedHeight(40);
    setMinimumWidth(120);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
}

void SegmentedControl::addOption(const QString &text, const QString &iconResource)
{
    m_options.append({text, iconResource});
    if (m_compact)
        setMinimumWidth(compactWidthHint());
    updateGeometry();
    update();
}

void SegmentedControl::setCurrentIndex(int index)
{
    if (m_options.isEmpty())
        return;
    const int clamped = qBound(0, index, m_options.size() - 1);
    if (clamped == m_current)
        return;
    if (Motion::enabled() && std::abs(m_progress - clamped) > 0.001) {
        if (!m_anim) {
            m_anim = new QVariantAnimation(this);
            m_anim->setDuration(260);
            QEasingCurve curve(QEasingCurve::OutBack);
            curve.setAmplitude(0.5);
            m_anim->setEasingCurve(curve);
            connect(m_anim, &QVariantAnimation::valueChanged, this,
                    [this](const QVariant &value) {
                        m_progress = value.toReal();
                        update();
                    });
        }
        m_anim->stop();
        m_anim->setStartValue(m_progress);
        m_anim->setEndValue(static_cast<qreal>(clamped));
        m_anim->start();
    } else {
        if (m_anim)
            m_anim->stop();
        m_progress = clamped;
    }
    m_current = clamped;
    update();
}

void SegmentedControl::setCompact(bool compact)
{
    if (m_compact == compact)
        return;
    m_compact = compact;
    if (m_compact) {
        setFixedHeight(36);
        setMinimumWidth(compactWidthHint());
        setMaximumWidth(QWIDGETSIZE_MAX);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    } else {
        setFixedHeight(40);
        setMinimumWidth(120);
        setMaximumWidth(QWIDGETSIZE_MAX);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }
    updateGeometry();
    update();
}

int SegmentedControl::compactWidthHint() const
{
    QFont labelFont = font();
    labelFont.setPixelSize(12);
    labelFont.setWeight(QFont::DemiBold);
    const QFontMetrics metrics(labelFont);
    int width = 8;
    for (const Option &option : m_options) {
        width += metrics.horizontalAdvance(option.text) + 18;
        if (!option.icon.isEmpty())
            width += 18;
    }
    return qMax(84, width);
}

QRect SegmentedControl::segmentRect(int index) const
{
    const int inset = m_compact ? 3 : 4;
    const QRect inner = rect().adjusted(inset, inset, -inset, -inset);
    if (m_options.isEmpty())
        return inner;
    const int segmentWidth = inner.width() / m_options.size();
    return QRect(inner.left() + index * segmentWidth, inner.top(),
                 index == m_options.size() - 1 ? inner.right() - (inner.left() + index * segmentWidth) + 1
                                               : segmentWidth,
                 inner.height());
}

QRect SegmentedControl::sliderRect() const
{
    if (m_options.isEmpty())
        return {};
    const int lower = qBound(0, static_cast<int>(std::floor(m_progress)), m_options.size() - 1);
    const int upper = qBound(0, static_cast<int>(std::ceil(m_progress)), m_options.size() - 1);
    const qreal t = m_progress - std::floor(m_progress);
    const QRect a = segmentRect(lower);
    const QRect b = segmentRect(upper);
    QRectF rect(a);
    rect.moveLeft(a.x() + (b.x() - a.x()) * t);
    rect.setWidth(a.width() + (b.width() - a.width()) * t);
    return rect.toRect();
}

int SegmentedControl::segmentAt(const QPoint &pos) const
{
    for (int i = 0; i < m_options.size(); ++i) {
        if (segmentRect(i).contains(pos))
            return i;
    }
    return -1;
}

QSize SegmentedControl::sizeHint() const
{
    if (m_compact) {
        QFont labelFont = font();
        labelFont.setPixelSize(12);
        labelFont.setWeight(QFont::DemiBold);
        const QFontMetrics metrics(labelFont);
        int width = 8;
        for (const Option &option : m_options) {
            width += metrics.horizontalAdvance(option.text) + 18;
            if (!option.icon.isEmpty())
                width += 18;
        }
        return QSize(qMax(84, width), 36);
    }
    QFontMetrics metrics(font());
    int width = 8;
    for (const Option &option : m_options) {
        width += metrics.horizontalAdvance(option.text) + 20 + 22;
        if (!option.icon.isEmpty())
            width += 22;
    }
    return QSize(qMax(120, width), 40);
}

QSize SegmentedControl::minimumSizeHint() const
{
    return sizeHint();
}

void SegmentedControl::paintEvent(QPaintEvent *)
{
    const Theme::Palette &p = Theme::palette();
    const bool enabled = isEnabled();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(QPen(p.outlineVariant, 1.0));
    painter.setBrush(enabled ? p.surfaceHigh : p.surfaceLow);
    painter.drawRoundedRect(box, box.height() / 2, box.height() / 2);

    const QRect slider = sliderRect();
    if (!slider.isNull()) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(enabled ? p.secondaryContainer : p.surfaceHighest);
        painter.drawRoundedRect(QRectF(slider).adjusted(0.5, 0.5, -0.5, -0.5),
                                slider.height() / 2, slider.height() / 2);
    }

    for (int i = 0; i < m_options.size(); ++i) {
        const QRect seg = segmentRect(i);
        const bool selected = i == m_current;
        if (enabled && !selected && i == m_hover) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(p.surfaceHighest);
            painter.drawRoundedRect(QRectF(seg).adjusted(0.5, 0.5, -0.5, -0.5),
                                    seg.height() / 2, seg.height() / 2);
        }

        QFont labelFont = font();
        labelFont.setPixelSize(m_compact ? 12 : 13);
        labelFont.setWeight(selected ? QFont::DemiBold : QFont::Medium);
        painter.setFont(labelFont);
        const QColor ink = !enabled
            ? p.textDisabled
            : (selected ? p.onSecondaryContainer : p.onSurfaceVariant);
        painter.setPen(ink);

        const Option &option = m_options.at(i);
        const QFontMetrics metrics(labelFont);
        QString iconResource = selected ? QString() : option.icon;
        if (selected && !m_compact) {
            const bool lightContainer = p.secondaryContainer.lightness() > 150;
            iconResource = lightContainer ? QStringLiteral(":/icons/check-dark.svg")
                                          : QStringLiteral(":/icons/check-light.svg");
        }
        const QPixmap icon = iconResource.isEmpty()
                                 ? QPixmap()
                                 : tintedPixmap(iconResource, ink, selected ? 14 : 16);
        const int iconWidth = icon.isNull() ? 0 : (selected ? 14 : 16);
        const int gap = icon.isNull() ? 0 : 8;
        const int padding = m_compact ? 16 : 20;
        const int available = qMax(0, seg.width() - padding - iconWidth - gap);
        const QString label = metrics.elidedText(option.text, Qt::ElideRight, available);
        const int textWidth = metrics.horizontalAdvance(label);
        const int totalWidth = iconWidth + gap + textWidth;
        int x = seg.center().x() - totalWidth / 2;
        if (!icon.isNull()) {
            painter.drawPixmap(QRect(x, seg.center().y() - iconWidth / 2, iconWidth, iconWidth),
                               icon);
            x += iconWidth + gap;
        }
        painter.drawText(QRect(x, seg.top(), textWidth + 2, seg.height()),
                         Qt::AlignLeft | Qt::AlignVCenter, label);

        if (enabled && selected && hasFocus() && m_focusVisible) {
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(p.primary, 2.0));
            painter.drawRoundedRect(QRectF(seg).adjusted(1.5, 1.5, -1.5, -1.5),
                                    seg.height() / 2, seg.height() / 2);
        }
    }
}

void SegmentedControl::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        const int index = segmentAt(event->position().toPoint());
        if (index >= 0 && index != m_current) {
            setCurrentIndex(index);
            emit currentChanged(m_current);
        }
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void SegmentedControl::mouseMoveEvent(QMouseEvent *event)
{
    const int hover = segmentAt(event->position().toPoint());
    if (hover != m_hover) {
        m_hover = hover;
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void SegmentedControl::leaveEvent(QEvent *event)
{
    m_hover = -1;
    update();
    QWidget::leaveEvent(event);
}

void SegmentedControl::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right) {
        const int delta = event->key() == Qt::Key_Right ? 1 : -1;
        const int next = qBound(0, m_current + delta, m_options.size() - 1);
        if (next != m_current) {
            setCurrentIndex(next);
            emit currentChanged(m_current);
        }
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void SegmentedControl::focusInEvent(QFocusEvent *event)
{
    m_focusVisible = event->reason() == Qt::TabFocusReason
                     || event->reason() == Qt::BacktabFocusReason
                     || event->reason() == Qt::ShortcutFocusReason;
    update();
    QWidget::focusInEvent(event);
}

void SegmentedControl::focusOutEvent(QFocusEvent *event)
{
    m_focusVisible = false;
    update();
    QWidget::focusOutEvent(event);
}

// NumberField
NumberField::NumberField(QWidget *parent)
    : QWidget(parent)
{
    setMinimumHeight(40);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(2);

    m_minus = new PillButton(QStringLiteral("−"), this);
    m_minus->setButtonSize(ButtonSize::Small);
    m_minus->setVariant(ButtonVariant::Text);
    m_minus->setFixedSize(28, 28);
    m_minus->setToolTip(QStringLiteral("减少"));
    layout->addWidget(m_minus);

    m_edit = new QLineEdit(this);
    m_edit->setObjectName(QStringLiteral("numberFieldEdit"));
    m_edit->setFrame(false);
    m_edit->setAlignment(Qt::AlignCenter);
    m_edit->setStyleSheet(QStringLiteral(
        "QLineEdit { background: transparent; border: none; padding: 0px; }"));
    m_edit->setValidator(new QIntValidator(this));
    m_edit->setAttribute(Qt::WA_MacShowFocusRect, false);
    layout->addWidget(m_edit, 1);

    m_plus = new PillButton(QStringLiteral("＋"), this);
    m_plus->setButtonSize(ButtonSize::Small);
    m_plus->setVariant(ButtonVariant::Text);
    m_plus->setFixedSize(28, 28);
    m_plus->setToolTip(QStringLiteral("增加"));
    layout->addWidget(m_plus);

    connect(m_minus, &QPushButton::clicked, this, [this] { adjust(-m_step); });
    connect(m_plus, &QPushButton::clicked, this, [this] { adjust(m_step); });
    connect(m_edit, &QLineEdit::textChanged, this, [this](const QString &text) {
        if (m_syncing)
            return;
        bool ok = false;
        const int parsed = text.toInt(&ok);
        if (ok && parsed >= m_min && parsed <= m_max) {
            if (parsed != m_value) {
                m_value = parsed;
                emit valueChanged(m_value);
            }
            syncButtons();
        }
    });
    connect(m_edit, &QLineEdit::editingFinished, this, [this] { commitText(); });

    m_edit->installEventFilter(this);
    setValue(m_min);
}

void NumberField::setRange(int minimum, int maximum)
{
    m_min = qMin(minimum, maximum);
    m_max = qMax(minimum, maximum);
    setValue(qBound(m_min, m_value, m_max));
}

void NumberField::setStep(int step)
{
    m_step = qMax(1, step);
}

void NumberField::setValue(int value)
{
    const int clamped = qBound(m_min, value, m_max);
    if (m_value == clamped && m_edit && !m_edit->text().isEmpty())
        return;
    m_value = clamped;
    if (m_edit) {
        m_syncing = true;
        m_edit->setText(QString::number(m_value));
        m_syncing = false;
    }
    syncButtons();
    emit valueChanged(m_value);
}

void NumberField::commitText()
{
    bool ok = false;
    const int parsed = m_edit->text().toInt(&ok);
    setValue(ok ? parsed : m_value);
    m_edit->setText(QString::number(m_value));
}

void NumberField::adjust(int delta)
{
    setValue(m_value + delta);
}

void NumberField::syncButtons()
{
    if (m_minus)
        m_minus->setEnabled(m_value > m_min);
    if (m_plus)
        m_plus->setEnabled(m_value < m_max);
}

QSize NumberField::sizeHint() const
{
    return QSize(132, 40);
}

QSize NumberField::minimumSizeHint() const
{
    return QSize(112, 40);
}

void NumberField::paintEvent(QPaintEvent *)
{
    const Theme::Palette &p = Theme::palette();
    const bool enabled = isEnabled();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const bool focused = enabled && m_edit && m_edit->hasFocus();
    const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setBrush(enabled ? p.surfaceHigh : p.surfaceLow);
    painter.setPen(QPen(focused ? p.primary : p.outlineVariant, focused ? 1.5 : 1.0));
    painter.drawRoundedRect(box, 20, 20);
}

bool NumberField::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_edit) {
        if (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut) {
            update();
        } else if (event->type() == QEvent::KeyPress) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
                commitText();
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

// ColorSwatch
ColorSwatch::ColorSwatch(const QColor &color, QWidget *parent)
    : QAbstractButton(parent)
    , m_color(color)
{
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setFixedSize(36, 36);
    setAttribute(Qt::WA_Hover, true);
}

void ColorSwatch::setColor(const QColor &color)
{
    if (m_color == color)
        return;
    m_color = color;
    update();
}

void ColorSwatch::paintEvent(QPaintEvent *)
{
    const Theme::Palette &p = Theme::palette();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF fill(4, 4, 28, 28);
    painter.setPen(Qt::NoPen);
    painter.setBrush(m_color);
    painter.drawEllipse(fill);

    if (isChecked() || m_hovered) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(isChecked() ? p.onSurface : p.outline, isChecked() ? 2.5 : 1.5));
        painter.drawEllipse(fill.adjusted(-1.5, -1.5, 1.5, 1.5));
    }

    if (isChecked()) {
        const bool lightFill = m_color.lightness() > 150;
        const QString check = lightFill ? QStringLiteral(":/icons/check-dark.svg")
                                        : QStringLiteral(":/icons/check-light.svg");
        const QPixmap icon = tintedPixmap(check, lightFill ? QColor(0x1b, 0x1b, 0x1f)
                                                           : QColor(Qt::white), 14);
        if (!icon.isNull())
            painter.drawPixmap(QRect(11, 11, 14, 14), icon);
    }

    if (hasFocus() && m_focusVisible) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(p.primary, 2.0));
        painter.drawEllipse(QRectF(1.5, 1.5, width() - 3.0, height() - 3.0));
    }
}

void ColorSwatch::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QAbstractButton::enterEvent(event);
}

void ColorSwatch::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QAbstractButton::leaveEvent(event);
}

void ColorSwatch::focusInEvent(QFocusEvent *event)
{
    const Qt::FocusReason reason = event->reason();
    m_focusVisible = reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason
                     || reason == Qt::ShortcutFocusReason;
    update();
    QAbstractButton::focusInEvent(event);
}

void ColorSwatch::focusOutEvent(QFocusEvent *event)
{
    m_focusVisible = false;
    update();
    QAbstractButton::focusOutEvent(event);
}

// Switch
Switch::Switch(QWidget *parent)
    : QAbstractButton(parent)
{
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover, true);
    setFixedSize(sizeHint());
    connect(this, &QAbstractButton::toggled, this, [this](bool checked) { animateTo(checked); });
}

QSize Switch::sizeHint() const
{
    return QSize(52, 32);
}

void Switch::setThumbProgress(qreal progress)
{
    const qreal bounded = qBound(0.0, progress, 1.0);
    if (qFuzzyCompare(m_progress, bounded))
        return;
    m_progress = bounded;
    update();
}

void Switch::animateTo(bool checked)
{
    const qreal target = checked ? 1.0 : 0.0;
    if (!Motion::enabled()) {
        if (m_anim)
            m_anim->stop();
        setThumbProgress(target);
        return;
    }
    if (!m_anim) {
        m_anim = new QPropertyAnimation(this, "thumbProgress", this);
        m_anim->setEasingCurve(QEasingCurve::OutBack);
        m_anim->setDuration(260);
    }
    m_anim->stop();
    m_anim->setStartValue(m_progress);
    m_anim->setEndValue(target);
    m_anim->start();
}

void Switch::paintEvent(QPaintEvent *)
{
    const Theme::Palette &p = Theme::palette();
    const bool enabled = isEnabled();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF track(0.5, 4.5, width() - 1.0, height() - 9.0);
    const bool on = isChecked();
    painter.setPen(on && enabled ? Qt::NoPen : QPen(p.outlineVariant, 1.0));
    painter.setBrush(!enabled ? p.surfaceLow : on ? p.primary : p.surfaceHighest);
    painter.drawRoundedRect(track, track.height() / 2.0, track.height() / 2.0);

    if (m_hovered && enabled) {
        QColor layer = on ? p.onPrimary : p.onSurface;
        layer.setAlpha(20);
        painter.setPen(Qt::NoPen);
        painter.setBrush(layer);
        painter.drawRoundedRect(track, track.height() / 2.0, track.height() / 2.0);
    }

    const qreal thumbSize = isDown() ? 28.0 : 24.0;
    const qreal travel = track.width() - thumbSize - 8.0;
    const qreal x = track.left() + 4.0 + qBound(0.0, m_progress, 1.0) * travel;
    const QRectF thumb(x, track.center().y() - thumbSize / 2.0, thumbSize, thumbSize);

    painter.setPen(Qt::NoPen);
    painter.setBrush(!enabled ? p.surfaceHighest : on ? p.onPrimary : p.surfaceLow);
    painter.drawEllipse(thumb);

    const bool darkThumb = on && p.onPrimary.lightness() < 150;
    const QString icon = on ? (darkThumb ? QStringLiteral(":/icons/check-light.svg")
                                          : QStringLiteral(":/icons/check-dark.svg"))
                            : QStringLiteral(":/icons/close.svg");
    const QPixmap glyph = tintedPixmap(
        icon, !enabled ? p.textDisabled : on ? p.primary : p.onSurfaceVariant, 14);
    if (!glyph.isNull()) {
        painter.drawPixmap(QRect(thumb.center().x() - 7.0, thumb.center().y() - 7.0, 14, 14),
                           glyph);
    }

    if (enabled && hasFocus() && m_focusVisible) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(p.primary, 2.0));
        painter.drawRoundedRect(QRectF(1.0, 1.0, width() - 2.0, height() - 2.0), 15.0, 15.0);
    }
}

void Switch::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QAbstractButton::enterEvent(event);
}

void Switch::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QAbstractButton::leaveEvent(event);
}

void Switch::focusInEvent(QFocusEvent *event)
{
    m_focusVisible = event->reason() == Qt::TabFocusReason
                     || event->reason() == Qt::BacktabFocusReason;
    update();
    QAbstractButton::focusInEvent(event);
}

void Switch::focusOutEvent(QFocusEvent *event)
{
    m_focusVisible = false;
    update();
    QAbstractButton::focusOutEvent(event);
}

// Chip
Chip::Chip(const QString &text, QWidget *parent)
    : QAbstractButton(parent)
{
    setText(text);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover, true);
}

void Chip::setLeadingIcon(const QString &resourcePath, int pixels)
{
    m_icon = resourcePath;
    m_iconPixels = std::max(8, pixels);
    updateGeometry();
    update();
}

void Chip::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    updateGeometry();
    update();
}

void Chip::setCheckIndicatorVisible(bool visible)
{
    m_checkIndicator = visible;
    updateGeometry();
    update();
}

QSize Chip::sizeHint() const
{
    QFont font = QWidget::font();
    font.setPixelSize(13);
    font.setWeight(QFont::DemiBold);
    const QFontMetrics metrics(font);
    int width = metrics.horizontalAdvance(text()) + 32;
    const bool leading = (!m_icon.isEmpty() && !m_active) || (m_active && m_checkIndicator);
    if (leading)
        width += 14 + 6;
    return QSize(std::max(width, 40), 32);
}

void Chip::paintEvent(QPaintEvent *)
{
    const Theme::Palette &p = Theme::palette();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF box(0.5, 0.5, width() - 1.0, height() - 1.0);
    painter.setPen(m_active ? Qt::NoPen : QPen(p.outline, 1.0));
    painter.setBrush(m_active ? p.secondaryContainer : Qt::transparent);
    painter.drawRoundedRect(box, box.height() / 2.0, box.height() / 2.0);

    if (m_hovered) {
        QColor layer = m_active ? p.onSecondaryContainer : p.primary;
        layer.setAlpha(18);
        painter.setPen(Qt::NoPen);
        painter.setBrush(layer);
        painter.drawRoundedRect(box, box.height() / 2.0, box.height() / 2.0);
    }

    QFont font = QWidget::font();
    font.setPixelSize(13);
    font.setWeight(QFont::DemiBold);
    painter.setFont(font);
    const QFontMetrics metrics(font);
    const bool useCheck = m_active && m_checkIndicator;
    const QString iconPath = useCheck ? QStringLiteral(":/icons/check.svg") : m_icon;
    const QPixmap icon = iconPath.isEmpty()
                             ? QPixmap()
                             : tintedPixmap(iconPath,
                                            m_active ? p.onSecondaryContainer : p.onSurfaceVariant,
                                            14);
    const int iconWidth = icon.isNull() ? 0 : 14;
    const int gap = icon.isNull() ? 0 : 6;
    const int available = qMax(0, width() - 16 - iconWidth - gap - 8);
    const QString label = metrics.elidedText(text(), Qt::ElideRight, available);
    const int textWidth = metrics.horizontalAdvance(label);
    int x = (width() - iconWidth - gap - textWidth) / 2;
    if (!icon.isNull()) {
        painter.drawPixmap(QRect(x, (height() - 14) / 2, 14, 14), icon);
        x += 14 + gap;
    }
    painter.setPen(m_active ? p.onSecondaryContainer : p.onSurfaceVariant);
    painter.drawText(QRect(x, 0, textWidth + 2, height()), Qt::AlignLeft | Qt::AlignVCenter,
                     label);

    if (hasFocus() && m_focusVisible) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(p.primary, 2.0));
        painter.drawRoundedRect(box.adjusted(1, 1, -1, -1), box.height() / 2.0,
                                box.height() / 2.0);
    }
}

void Chip::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QAbstractButton::enterEvent(event);
}

void Chip::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QAbstractButton::leaveEvent(event);
}

void Chip::focusInEvent(QFocusEvent *event)
{
    m_focusVisible = event->reason() == Qt::TabFocusReason
                     || event->reason() == Qt::BacktabFocusReason;
    update();
    QAbstractButton::focusInEvent(event);
}

void Chip::focusOutEvent(QFocusEvent *event)
{
    m_focusVisible = false;
    update();
    QAbstractButton::focusOutEvent(event);
}

// Badge
// ListCardDelegate
ListCardDelegate::ListCardDelegate(QObject *parent)
    : QStyledItemDelegate(parent)
{
}

QSize ListCardDelegate::sizeHint(const QStyleOptionViewItem &option,
                                 const QModelIndex &index) const
{
    Q_UNUSED(option)
    Q_UNUSED(index)
    return QSize(120, 40);
}

void ListCardDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                             const QModelIndex &index) const
{
    const Theme::Palette &p = Theme::palette();
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);

    const bool selected = option.state & QStyle::State_Selected;
    const bool hovered = option.state & QStyle::State_MouseOver;
    const bool enabled = option.state & QStyle::State_Enabled;

    const QRectF card = QRectF(option.rect).adjusted(4, 2, -4, -2);
    if (selected) {
        painter->setPen(Qt::NoPen);
        painter->setBrush(p.secondaryContainer);
        painter->drawRoundedRect(card, 14, 14);
    } else if (hovered) {
        painter->setPen(Qt::NoPen);
        painter->setBrush(p.surfaceHigh);
        painter->drawRoundedRect(card, 14, 14);
    }

    QFont textFont = option.font;
    textFont.setWeight(selected ? QFont::DemiBold : QFont::Normal);
    painter->setFont(textFont);
    painter->setPen(!enabled ? p.textDisabled
                             : (selected ? p.onSecondaryContainer : p.onSurface));
    const QRect textRect = card.toRect().adjusted(14, 0, -14, 0);
    const QString text = option.fontMetrics.elidedText(
        index.data(Qt::DisplayRole).toString(), Qt::ElideRight, textRect.width());
    painter->drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, text);

    painter->restore();
}

Badge::Badge(const QString &text, Tone tone, QWidget *parent)
    : QWidget(parent)
    , m_text(text)
    , m_tone(tone)
{
    setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
}

void Badge::setText(const QString &text)
{
    if (m_text == text)
        return;
    m_text = text;
    updateGeometry();
    update();
}

void Badge::setTone(Tone tone)
{
    if (m_tone == tone)
        return;
    m_tone = tone;
    update();
}

QSize Badge::sizeHint() const
{
    QFont font = QWidget::font();
    font.setPixelSize(11);
    font.setWeight(QFont::DemiBold);
    const QFontMetrics metrics(font);
    return QSize(metrics.horizontalAdvance(m_text) + 16, 20);
}

void Badge::paintEvent(QPaintEvent *)
{
    const Theme::Palette &p = Theme::palette();
    QColor tone = p.textTertiary;
    switch (m_tone) {
    case Tone::Primary: tone = p.primary; break;
    case Tone::Success: tone = p.success; break;
    case Tone::Warning: tone = p.warning; break;
    case Tone::Error: tone = p.danger; break;
    case Tone::Neutral: break;
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    QColor background = tone;
    background.setAlpha(m_tone == Tone::Neutral ? 28 : 34);
    painter.setPen(Qt::NoPen);
    painter.setBrush(background);
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);

    QFont font = QWidget::font();
    font.setPixelSize(11);
    font.setWeight(QFont::DemiBold);
    painter.setFont(font);
    painter.setPen(tone);
    const QRect textRect = rect().adjusted(6, 0, -6, 0);
    painter.drawText(textRect, Qt::AlignCenter,
                     painter.fontMetrics().elidedText(m_text, Qt::ElideRight,
                                                      textRect.width()));
}

// ElidedLabel
ElidedLabel::ElidedLabel(const QString &text, QWidget *parent)
    : QLabel(text, parent)
{
    setWordWrap(false);
}

QSize ElidedLabel::minimumSizeHint() const
{
    return QSize(24, QLabel::sizeHint().height());
}

void ElidedLabel::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.setFont(font());
    const QPalette::ColorGroup group = isEnabled() ? QPalette::Active : QPalette::Disabled;
    painter.setPen(palette().color(group, foregroundRole()));
    const QRect area = contentsRect();
    const QString label = fontMetrics().elidedText(text(), Qt::ElideRight, area.width());
    painter.drawText(area, static_cast<int>(alignment()), label);
}

// LinearProgress
LinearProgress::LinearProgress(QWidget *parent)
    : QWidget(parent)
{
    setMinimumHeight(8);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_anim = new QVariantAnimation(this);
    m_anim->setStartValue(0.0);
    m_anim->setEndValue(1.0);
    m_anim->setDuration(1600);
    m_anim->setLoopCount(-1);
    m_anim->setEasingCurve(QEasingCurve::Linear);
    connect(m_anim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_phase = v.toReal();
        update();
    });
}

void LinearProgress::setValue(qreal value)
{
    const qreal bounded = qBound(0.0, value, 1.0);
    if (qFuzzyCompare(m_value, bounded))
        return;
    m_value = bounded;
    update();
}

void LinearProgress::setIndeterminate(bool indeterminate)
{
    if (m_indeterminate == indeterminate)
        return;
    m_indeterminate = indeterminate;
    if (m_indeterminate && isVisible() && Motion::enabled())
        m_anim->start();
    else
        m_anim->stop();
    update();
}

void LinearProgress::setAccentColor(const QColor &color)
{
    m_accent = color;
    update();
}

void LinearProgress::setPhase(qreal phase)
{
    m_phase = phase;
    update();
}

QSize LinearProgress::sizeHint() const
{
    return QSize(280, 8);
}

void LinearProgress::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (m_indeterminate && Motion::enabled())
        m_anim->start();
}

void LinearProgress::hideEvent(QHideEvent *event)
{
    m_anim->stop();
    QWidget::hideEvent(event);
}

void LinearProgress::paintEvent(QPaintEvent *)
{
    const Theme::Palette &p = Theme::palette();
    const QColor accent = m_accent.isValid() ? m_accent : p.primary;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const qreal trackHeight = qMin<qreal>(8.0, height());
    const QRectF track(0.0, (height() - trackHeight) / 2.0, width(), trackHeight);
    painter.setPen(Qt::NoPen);
    painter.setBrush(p.surfaceHighest);
    painter.drawRoundedRect(track, trackHeight / 2.0, trackHeight / 2.0);

    painter.save();
    QPainterPath clip;
    clip.addRoundedRect(track, trackHeight / 2.0, trackHeight / 2.0);
    painter.setClipPath(clip);

    if (m_indeterminate) {
        const qreal band = qMax<qreal>(48.0, width() * 0.42);
        const qreal travel = width() + band * 2.0;
        const qreal x = Motion::enabled() ? -band + m_phase * travel : (width() - band) * 0.5;
        QLinearGradient gradient(x, 0, x + band, 0);
        gradient.setColorAt(0.0, QColor(accent.red(), accent.green(), accent.blue(), 0));
        gradient.setColorAt(0.45, QColor(accent.red(), accent.green(), accent.blue(), 210));
        gradient.setColorAt(1.0, accent);
        painter.setBrush(gradient);
        painter.drawRoundedRect(QRectF(x, track.top(), band, track.height()),
                                track.height() / 2.0, track.height() / 2.0);
    } else {
        const qreal activeWidth = track.width() * m_value;
        if (activeWidth > 0.1) {
            QLinearGradient gradient(track.topLeft(), track.topRight());
            gradient.setColorAt(0.0, accent);
            gradient.setColorAt(1.0, accent.lighter(122));
            painter.setBrush(gradient);
            const qreal radius = qMin<qreal>(track.height() / 2.0, activeWidth / 2.0);
            painter.drawRoundedRect(QRectF(0.0, track.top(), activeWidth, track.height()),
                                    radius, radius);

            if (m_value < 0.995 && activeWidth > track.height()) {
                const QColor stop = Theme::isDark() ? p.surfaceLowest : p.surface;
                painter.setBrush(stop);
                painter.drawEllipse(QPointF(activeWidth - track.height() / 2.0,
                                            track.center().y()),
                                    track.height() * 0.22, track.height() * 0.22);
            }
        }
    }
    painter.restore();
}

// Dropdown
Dropdown::Dropdown(QWidget *parent)
    : QWidget(parent)
{
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    setMinimumHeight(40);
}

Dropdown::~Dropdown()
{
    if (m_popup)
        delete m_popup;
}

void Dropdown::addItem(const QString &text, const QVariant &data)
{
    m_items.append(Item{text, data});
    if (m_current < 0 && !m_items.isEmpty()) {
        m_current = 0;
        emit currentIndexChanged(0);
    }
    updateGeometry();
    update();
}

void Dropdown::clearItems()
{
    m_items.clear();
    m_current = -1;
    updateGeometry();
    update();
}

void Dropdown::setCurrentIndex(int index)
{
    if (m_items.isEmpty()) {
        m_current = -1;
        return;
    }
    const int bounded = qBound(0, index, m_items.size() - 1);
    if (m_current == bounded)
        return;
    m_current = bounded;
    update();
    emit currentIndexChanged(m_current);
}

QString Dropdown::currentText() const
{
    if (m_current < 0 || m_current >= m_items.size())
        return QString();
    return m_items.at(m_current).text;
}

QVariant Dropdown::currentData() const
{
    if (m_current < 0 || m_current >= m_items.size())
        return QVariant();
    return m_items.at(m_current).data;
}

void Dropdown::setPlaceholderText(const QString &text)
{
    m_placeholder = text;
    update();
}

QSize Dropdown::sizeHint() const
{
    QFont font = QWidget::font();
    font.setPixelSize(13);
    const QFontMetrics metrics(font);
    int width = 200;
    for (const Item &item : m_items)
        width = std::max(width, metrics.horizontalAdvance(item.text) + 76);
    return QSize(width, 40);
}

void Dropdown::paintEvent(QPaintEvent *)
{
    const Theme::Palette &p = Theme::palette();
    const bool enabled = isEnabled();
    const bool focusVisible = enabled && hasFocus() && m_focusVisible;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF box(0.5, 0.5, width() - 1.0, height() - 1.0);
    const bool active = enabled && ((m_popup && m_popup->isVisible()) || focusVisible);
    painter.setPen(QPen(active ? p.primary : p.outlineVariant, focusVisible ? 1.5 : 1.0));
    painter.setBrush(!enabled ? p.surfaceLow
                              : (m_hovered || focusVisible) ? p.surfaceHigh : p.surfaceHighest);
    painter.drawRoundedRect(box, 12, 12);

    QFont font = QWidget::font();
    font.setPixelSize(13);
    font.setWeight(QFont::Medium);
    painter.setFont(font);
    painter.setPen(!enabled ? p.textDisabled : m_current >= 0 ? p.onSurface : p.textTertiary);
    const QString text = currentText().isEmpty() ? m_placeholder : currentText();
    const QFontMetrics metrics(font);
    const QRect textRect(14, 0, qMax(0, width() - 48), height());
    painter.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter,
                     metrics.elidedText(text, Qt::ElideRight, textRect.width()));

    const QPixmap chevron =
        tintedPixmap(QStringLiteral(":/icons/chevron-down.svg"),
                     enabled ? p.onSurfaceVariant : p.textDisabled, 16);
    if (!chevron.isNull()) {
        painter.drawPixmap(QRect(width() - 30, (height() - 16) / 2, 16, 16), chevron);
    }
}

void Dropdown::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        if (m_popup && m_popup->isVisible())
            closePopup();
        else
            openPopup();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void Dropdown::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QWidget::enterEvent(event);
}

void Dropdown::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QWidget::leaveEvent(event);
}

void Dropdown::focusInEvent(QFocusEvent *event)
{
    const Qt::FocusReason reason = event->reason();
    m_focusVisible = reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason
                     || reason == Qt::ShortcutFocusReason;
    update();
    QWidget::focusInEvent(event);
}

void Dropdown::focusOutEvent(QFocusEvent *event)
{
    m_focusVisible = false;
    update();
    QWidget::focusOutEvent(event);
}

void Dropdown::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Space || event->key() == Qt::Key_Return
        || event->key() == Qt::Key_Enter) {
        openPopup();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Down)
        setCurrentIndex(m_current + 1);
    else if (event->key() == Qt::Key_Up)
        setCurrentIndex(m_current - 1);
    else
        QWidget::keyPressEvent(event);
}

void Dropdown::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_popup && m_popup->isVisible())
        openPopup();
}

void Dropdown::openPopup()
{
    if (m_items.isEmpty())
        return;
    if (!m_popup) {
        m_popup = new DropdownPopup(this);
        m_popup->setObjectName(QStringLiteral("m3DropdownPopup"));
        auto *layout = new QVBoxLayout(m_popup);
        layout->setContentsMargins(6, 6, 6, 6);
        auto *list = new QListWidget(m_popup);
        m_popupList = list;
        list->setFrameShape(QFrame::NoFrame);
        list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        list->setFocusPolicy(Qt::NoFocus);
        list->setTextElideMode(Qt::ElideRight);
        list->setWordWrap(false);
        layout->addWidget(list);
        connect(list, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
            const int row = static_cast<QListWidget *>(m_popupList)->row(item);
            closePopup();
            setCurrentIndex(row);
        });
    }

    auto *list = static_cast<QListWidget *>(m_popupList);
    {
        const QSignalBlocker blocker(list);
        list->clear();
        for (const Item &item : m_items)
            list->addItem(item.text);
        list->setCurrentRow(m_current);
    }

    const Theme::Palette &p = Theme::palette();
    m_popup->setStyleSheet(
        QStringLiteral("QListWidget{background:transparent;border:none;outline:none;"
                       "padding:0px;}"
                       "QListWidget::item{color:%1;padding:0px 12px;border-radius:10px;"
                       "min-height:38px;}"
                       "QListWidget::item:hover{background:%2;}"
                       "QListWidget::item:selected{background:%3;color:%4;}")
            .arg(p.onSurface.name(), p.hover.name(), p.secondaryContainer.name(),
                 p.onSecondaryContainer.name()));
    const QFontMetrics metrics(font());
    int popupWidth = width();
    for (const Item &item : m_items)
        popupWidth = qMax(popupWidth, metrics.horizontalAdvance(item.text) + 48);
    const int popupHeight = qMin(360, m_items.size() * 40 + 12);
    QPoint position = mapToGlobal(QPoint(0, height() + 6));
    if (QScreen *screen = QGuiApplication::screenAt(position)) {
        const QRect available = screen->availableGeometry();
        popupWidth = qMin(popupWidth, available.width() - 16);
        position.setX(qBound(available.left() + 8, position.x(),
                             available.right() - popupWidth - 8));
        if (position.y() + popupHeight > available.bottom() - 8)
            position.setY(qMax(available.top() + 8, mapToGlobal(QPoint(0, 0)).y()
                                                        - popupHeight - 6));
    }
    m_popup->setGeometry(QRect(position, QSize(popupWidth, popupHeight)));
    m_popup->show();
    m_popup->raise();
    update();
}

void Dropdown::closePopup()
{
    if (!m_popup)
        return;
    m_popup->hide();
    update();
}

// Dialog
Dialog::Dialog(QWidget *parent)
    : QDialog(parent, Qt::Dialog | Qt::FramelessWindowHint)
{
    setAttribute(Qt::WA_TranslucentBackground, true);
    setModal(true);
    setMinimumWidth(420);
    setMaximumWidth(560);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(28, 26, 28, 22);
    root->setSpacing(14);
    m_root = root;

    auto *titleRow = new QHBoxLayout;
    titleRow->setContentsMargins(0, 0, 0, 0);
    titleRow->setSpacing(12);
    m_icon = new QLabel(this);
    m_icon->setFixedSize(28, 28);
    m_icon->setAlignment(Qt::AlignCenter);
    m_title = new QLabel(this);
    m_title->setWordWrap(true);
    QFont titleFont = font();
    titleFont.setPixelSize(20);
    titleFont.setWeight(QFont::Bold);
    m_title->setFont(titleFont);
    m_title->setStyleSheet(QStringLiteral("color:%1;background:transparent;")
                               .arg(Theme::palette().onSurface.name()));
    titleRow->addWidget(m_icon, 0, Qt::AlignTop);
    titleRow->addWidget(m_title, 1);
    root->addLayout(titleRow);

    m_message = new QLabel(this);
    m_message->setWordWrap(true);
    m_message->setTextFormat(Qt::PlainText);
    m_message->setStyleSheet(QStringLiteral("color:%1;background:transparent;")
                                 .arg(Theme::palette().onSurfaceVariant.name()));
    root->addWidget(m_message);

    m_inputLabel = new QLabel(this);
    m_inputLabel->setVisible(false);
    m_inputLabel->setStyleSheet(QStringLiteral("color:%1;background:transparent;")
                                    .arg(Theme::palette().onSurfaceVariant.name()));
    root->addWidget(m_inputLabel);

    const QString inputStyle = QStringLiteral(
        "QLineEdit,QPlainTextEdit{background:%1;color:%2;border:1px solid %3;"
        "border-radius:12px;padding:8px 12px;selection-background-color:%4;"
        "selection-color:%5;}"
        "QLineEdit:focus,QPlainTextEdit:focus{border:1.5px solid %4;}")
        .arg(Theme::palette().surfaceHighest.name(), Theme::palette().onSurface.name(),
             Theme::palette().outlineVariant.name(), Theme::palette().primary.name(),
             Theme::palette().onPrimary.name());
    m_edit = new QLineEdit(this);
    m_edit->setStyleSheet(inputStyle);
    m_edit->setMinimumHeight(40);
    m_edit->setVisible(false);
    root->addWidget(m_edit);

    m_multiline = new QPlainTextEdit(this);
    m_multiline->setStyleSheet(inputStyle);
    m_multiline->setMinimumHeight(120);
    m_multiline->setVisible(false);
    root->addWidget(m_multiline);

    m_actions = new QHBoxLayout;
    m_actions->setContentsMargins(0, 8, 0, 0);
    m_actions->setSpacing(8);
    m_actions->addStretch(1);
    m_actions->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    root->addLayout(m_actions);

    setKind(Kind::Info);
}

Dialog::~Dialog()
{
    if (m_scrim) {
        m_scrim->hide();
        m_scrim->deleteLater();
        m_scrim = nullptr;
    }
}

void Dialog::setTitle(const QString &title)
{
    m_title->setText(title);
}

void Dialog::setMessage(const QString &message)
{
    m_message->setText(message);
}

void Dialog::addContent(QWidget *widget)
{
    if (widget == nullptr || m_root == nullptr)
        return;
    m_root->insertWidget(m_root->indexOf(m_actions), widget);
}

void Dialog::setKind(Kind kind)
{
    m_kind = kind;
    QString icon = QStringLiteral(":/icons/info.svg");
    QColor tint = Theme::palette().primary;
    switch (kind) {
    case Kind::Warning: icon = QStringLiteral(":/icons/signal.svg"); tint = Theme::palette().warning; break;
    case Kind::Error: icon = QStringLiteral(":/icons/close.svg"); tint = Theme::palette().danger; break;
    case Kind::Question: icon = QStringLiteral(":/icons/info.svg"); tint = Theme::palette().primary; break;
    case Kind::Info: break;
    }
    m_icon->setPixmap(tintedPixmap(icon, tint, 24));
}

void Dialog::setInputEnabled(bool multiline, const QString &initialText)
{
    m_edit->setVisible(!multiline);
    m_multiline->setVisible(multiline);
    if (multiline) {
        m_multiline->setPlainText(initialText);
        m_multiline->setFocus();
        m_multiline->moveCursor(QTextCursor::End);
    } else {
        m_edit->setText(initialText);
        m_edit->setFocus();
        m_edit->deselect();
        m_edit->setCursorPosition(m_edit->text().size());
    }
}

QString Dialog::inputText() const
{
    return m_multiline->isVisible() ? m_multiline->toPlainText() : m_edit->text();
}

void Dialog::setButtons(const QString &confirmText, const QString &cancelText, bool destructive)
{
    m_confirmText = confirmText;
    m_cancelText = cancelText;
    m_destructive = destructive;
    while (QLayoutItem *item = m_actions->takeAt(0)) {
        if (QWidget *widget = item->widget())
            widget->deleteLater();
        delete item;
    }
    m_actions->addStretch(1);
    if (cancelText.isEmpty()) {
        auto *confirm = new PillButton(confirmText, this);
        confirm->setButtonSize(ButtonSize::Medium);
        confirm->setVariant(destructive ? ButtonVariant::Error : ButtonVariant::Filled);
        confirm->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        confirm->setMaximumWidth(220);
        connect(confirm, &QPushButton::clicked, this, [this] {
            m_dialogOk = true;
            m_dialogInput = inputText();
            accept();
        });
        m_actions->addWidget(confirm);
        return;
    }
    auto *cancel = new PillButton(cancelText, this);
    cancel->setButtonSize(ButtonSize::Medium);
    cancel->setVariant(ButtonVariant::Text);
    cancel->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    cancel->setMaximumWidth(220);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    m_actions->addWidget(cancel);

    auto *confirm = new PillButton(confirmText, this);
    confirm->setButtonSize(ButtonSize::Medium);
    confirm->setVariant(destructive ? ButtonVariant::Error : ButtonVariant::Filled);
    confirm->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    confirm->setMaximumWidth(220);
    connect(confirm, &QPushButton::clicked, this, [this] {
        m_dialogOk = true;
        m_dialogInput = inputText();
        accept();
    });
    m_actions->addWidget(confirm);
}

void Dialog::addAction(const QString &text, bool primary, bool destructive,
                       const std::function<void()> &handler)
{
    auto *button = new PillButton(text, this);
    button->setButtonSize(ButtonSize::Medium);
    button->setVariant(destructive ? ButtonVariant::Error
                                   : (primary ? ButtonVariant::Filled
                                              : ButtonVariant::Text));
    button->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    button->setMaximumWidth(220);
    connect(button, &QPushButton::clicked, this, [this, handler] {
        if (handler)
            handler();
        m_dialogOk = true;
        m_dialogInput = inputText();
        accept();
    });
    m_actions->addWidget(button);
}

void Dialog::addValidatedAction(const QString &text, bool primary, bool destructive,
                                const std::function<bool()> &handler)
{
    auto *button = new PillButton(text, this);
    button->setButtonSize(ButtonSize::Medium);
    button->setVariant(destructive ? ButtonVariant::Error
                                   : (primary ? ButtonVariant::Filled
                                              : ButtonVariant::Text));
    button->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    button->setMaximumWidth(220);
    connect(button, &QPushButton::clicked, this, [this, handler] {
        if (handler && !handler())
            return;
        accept();
    });
    m_actions->addWidget(button);
}

void Dialog::addCancelAction(const QString &text)
{
    auto *button = new PillButton(text, this);
    button->setButtonSize(ButtonSize::Medium);
    button->setVariant(ButtonVariant::Text);
    button->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    button->setMaximumWidth(220);
    connect(button, &QPushButton::clicked, this, &QDialog::reject);
    m_actions->addWidget(button);
}

QSize Dialog::sizeHint() const
{
    return QSize(460, QDialog::sizeHint().height());
}

void Dialog::paintEvent(QPaintEvent *)
{
    const Theme::Palette &p = Theme::palette();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(p.outlineVariant, 1.0));
    painter.setBrush(p.surfaceHigh);
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 28, 28);
}

void Dialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    QWidget *host = parentWidget() ? parentWidget()->window() : nullptr;
    if (host) {
        if (!m_scrim) {
            m_scrim = new Scrim(host);
            connect(host, &QObject::destroyed, this, [this] { m_scrim = nullptr; });
        }
        m_scrim->setGeometry(host->rect());
        m_scrim->show();
        m_scrim->raise();
        if (Motion::enabled()) {
            auto *effect = new QGraphicsOpacityEffect(m_scrim);
            effect->setOpacity(0.0);
            m_scrim->setGraphicsEffect(effect);
            auto *anim = new QVariantAnimation(m_scrim);
            anim->setStartValue(0.0);
            anim->setEndValue(1.0);
            anim->setDuration(Motion::duration(150));
            anim->setEasingCurve(QEasingCurve::OutCubic);
            connect(anim, &QVariantAnimation::valueChanged, m_scrim, [effect](const QVariant &v) {
                effect->setOpacity(v.toReal());
            });
            connect(anim, &QVariantAnimation::finished, m_scrim,
                    [this] { m_scrim->setGraphicsEffect(nullptr); });
            anim->start(QAbstractAnimation::DeleteWhenStopped);
        }
    }
    adjustSize();
    if (QScreen *screen = QGuiApplication::screenAt(mapToGlobal(QPoint(0, 0))))
        resize(width(), qMin(height(), screen->availableGeometry().height() * 86 / 100));
    centerOnParent();
    raise();

    QTimer::singleShot(0, this, [this] {
        if (m_edit && m_edit->isVisible()) {
            m_edit->deselect();
            m_edit->setCursorPosition(m_edit->text().size());
        }
        if (m_multiline && m_multiline->isVisible())
            m_multiline->moveCursor(QTextCursor::End);
    });
}

void Dialog::hideEvent(QHideEvent *event)
{
    QDialog::hideEvent(event);
    if (m_scrim) {
        m_scrim->hide();
        m_scrim->deleteLater();
        m_scrim = nullptr;
    }
}

void Dialog::centerOnParent()
{
    QWidget *host = parentWidget() ? parentWidget()->window() : nullptr;
    if (!host)
        return;
    const QPoint topLeft = host->mapToGlobal(QPoint(0, 0));
    move(topLeft.x() + (host->width() - width()) / 2,
         topLeft.y() + (host->height() - height()) / 2);
}

void Dialog::information(QWidget *parent, const QString &title, const QString &message)
{
    Dialog dialog(parent);
    dialog.setTitle(title);
    dialog.setMessage(message);
    dialog.setKind(Kind::Info);
    dialog.setButtons(QStringLiteral("知道了"), QString());
    dialog.exec();
}

void Dialog::warning(QWidget *parent, const QString &title, const QString &message)
{
    Dialog dialog(parent);
    dialog.setTitle(title);
    dialog.setMessage(message);
    dialog.setKind(Kind::Warning);
    dialog.setButtons(QStringLiteral("知道了"), QString());
    dialog.exec();
}

bool Dialog::confirm(QWidget *parent, const QString &title, const QString &message,
                     const QString &confirmText, const QString &cancelText, bool destructive)
{
    Dialog dialog(parent);
    dialog.setTitle(title);
    dialog.setMessage(message);
    dialog.setKind(destructive ? Kind::Warning : Kind::Question);
    dialog.setButtons(confirmText, cancelText, destructive);
    dialog.exec();
    return dialog.m_dialogOk;
}

std::optional<QString> Dialog::getText(QWidget *parent, const QString &title,
                                       const QString &label, const QString &initial,
                                       bool multiline)
{
    Dialog dialog(parent);
    dialog.setTitle(title);
    dialog.setMessage(label);
    dialog.setInputEnabled(multiline, initial);
    dialog.setButtons(QStringLiteral("确定"), QStringLiteral("取消"));
    dialog.exec();
    if (!dialog.m_dialogOk)
        return std::nullopt;
    return dialog.inputText();
}

// Snackbar
Snackbar::Snackbar(QWidget *parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_TransparentForMouseEvents, false);
    setCursor(Qt::ArrowCursor);
    hide();
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    connect(m_timer, &QTimer::timeout, this, &Snackbar::dismiss);
    if (parent) {
        parent->installEventFilter(this);
        setParent(parent);
    }
}

void Snackbar::showMessage(const QString &text, int timeoutMs, const QString &actionText,
                           const std::function<void()> &action)
{
    m_queue.append(Message{text, timeoutMs, actionText, action});
    if (!isVisible())
        showNext();
}

void Snackbar::clearQueue()
{
    m_queue.clear();
    m_timer->stop();
    hide();
}

QSize Snackbar::sizeHint() const
{
    QFont font = QWidget::font();
    font.setPixelSize(13);
    const QFontMetrics metrics(font);
    int width = metrics.horizontalAdvance(m_current.text) + 48;
    if (!m_current.actionText.isEmpty())
        width += metrics.horizontalAdvance(m_current.actionText) + 26;
    return QSize(qBound(260, width, 620), 52);
}

bool Snackbar::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == parentWidget() && event->type() == QEvent::Resize)
        reposition();
    return QWidget::eventFilter(watched, event);
}

void Snackbar::showNext()
{
    if (m_queue.isEmpty()) {
        hide();
        return;
    }
    m_current = m_queue.takeFirst();
    m_hovered = false;
    resize(sizeHint());
    reposition();
    show();
    raise();
    m_timer->start(m_current.timeoutMs);
    update();
}

void Snackbar::dismiss()
{
    m_timer->stop();
    hide();
    m_current = Message{};
    if (!m_queue.isEmpty())
        QTimer::singleShot(120, this, &Snackbar::showNext);
}

void Snackbar::setAreaInsets(int left, int bottom)
{
    m_areaLeft = qMax(0, left);
    m_areaBottom = qMax(0, bottom);
    if (isVisible())
        reposition();
}

void Snackbar::reposition()
{
    QWidget *host = parentWidget();
    if (!host)
        return;
    const int availableWidth = qMax(220, host->width() - m_areaLeft - 32);
    QSize wanted = sizeHint();
    wanted.setWidth(qMin(wanted.width(), availableWidth));
    resize(wanted);
    const int x = m_areaLeft + (host->width() - m_areaLeft - width()) / 2;
    const int y = host->height() - m_areaBottom - height() - 16;
    move(qMax(0, x), qMax(0, y));
}

QRect Snackbar::actionRect() const
{
    if (m_current.actionText.isEmpty())
        return QRect();
    QFont font = QWidget::font();
    font.setPixelSize(13);
    font.setWeight(QFont::DemiBold);
    const QFontMetrics metrics(font);
    const int actionWidth = metrics.horizontalAdvance(m_current.actionText) + 20;
    return QRect(width() - actionWidth - 12, (height() - 32) / 2, actionWidth, 32);
}

void Snackbar::paintEvent(QPaintEvent *)
{
    const Theme::Palette &p = Theme::palette();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF box(0.5, 0.5, width() - 1.0, height() - 1.0);
    painter.setPen(QPen(p.outlineVariant, 1.0));
    painter.setBrush(p.inverseSurface);
    painter.drawRoundedRect(box, 14, 14);

    QFont font = QWidget::font();
    font.setPixelSize(13);
    painter.setFont(font);
    painter.setPen(p.inverseOnSurface);
    const QRect textRect(18, 0, width() - 36 - (actionRect().isValid() ? actionRect().width() + 12 : 0),
                         height());
    painter.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter,
                     painter.fontMetrics().elidedText(m_current.text, Qt::ElideMiddle,
                                                      textRect.width()));

    if (!m_current.actionText.isEmpty()) {
        QFont actionFont = font;
        actionFont.setWeight(QFont::DemiBold);
        painter.setFont(actionFont);
        painter.setPen(p.inversePrimary);
        painter.drawText(actionRect(), Qt::AlignCenter, m_current.actionText);
    }
}

void Snackbar::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && actionRect().contains(event->position().toPoint())) {
        const auto action = m_current.action;
        dismiss();
        if (action)
            action();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void Snackbar::mouseMoveEvent(QMouseEvent *event)
{
    m_hovered = actionRect().contains(event->position().toPoint());
    setCursor(m_hovered ? Qt::PointingHandCursor : Qt::ArrowCursor);
    QWidget::mouseMoveEvent(event);
}

// StatusDot
StatusDot::StatusDot(QWidget *parent)
    : QLabel(parent)
{
    setObjectName(QStringLiteral("statusDot"));
    setFixedSize(12, 12);
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setToolTip(QStringLiteral("未连接"));
    setProperty("running", false);
}

void StatusDot::setPhase(int phase)
{
    m_phase = qBound(0, phase, 3);
    setProperty("running", m_phase == 2);
    update();
}

void StatusDot::paintEvent(QPaintEvent *)
{
    const Theme::Palette &p = Theme::palette();
    QColor fill = p.dotIdle;
    QColor ring = p.outlineVariant;
    switch (m_phase) {
    case 1: fill = p.warning; break;
    case 2: fill = p.success; break;
    case 3: fill = p.danger; break;
    default: break;
    }
    if (m_phase != 0) {
        ring = fill;
        ring.setAlpha(90);
    }

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(ring, 1.0));
    painter.setBrush(fill);
    painter.drawEllipse(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5));
}

// Sidebar
Sidebar::Sidebar(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("navigationRail"));
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    setAttribute(Qt::WA_Hover, true);

    m_dot = new StatusDot(this);
}

int Sidebar::addItem(const QString &iconResource, const QString &label)
{
    m_items.append({iconResource, label});
    if (m_items.size() == 1)
        m_current = 0;
    // Item count changed the slot geometry: stop any running pill animation so it
    // cannot settle at a stale position.
    if (m_indicatorAnim)
        m_indicatorAnim->stop();
    if (!m_items.isEmpty())
        m_indicatorTop = static_cast<qreal>(indicatorRect(m_current).top());
    update();
    return m_items.size() - 1;
}

bool Sidebar::animationsEnabled() const
{
    return Motion::enabled();
}

void Sidebar::setCurrentIndex(int index)
{
    if (m_items.isEmpty())
        return;
    const int clamped = qBound(0, index, m_items.size() - 1);
    if (clamped == m_current) {
        update();
        return;
    }

    // Only the selected pill moves; icons and labels stay on their static slots
    // and never participate in interpolation.
    const qreal oldTop = m_indicatorTop >= 0.0
                             ? m_indicatorTop
                             : static_cast<qreal>(indicatorRect(m_current).top());
    m_current = clamped;
    const qreal targetTop = static_cast<qreal>(indicatorRect(clamped).top());

    if (animationsEnabled() && isVisible() && oldTop != targetTop) {
        if (!m_indicatorAnim) {
            m_indicatorAnim = new QVariantAnimation(this);
            m_indicatorAnim->setDuration(kSidebarIndicatorMotionMs);
            m_indicatorAnim->setEasingCurve(QEasingCurve::InOutCubic);
            connect(m_indicatorAnim, &QVariantAnimation::valueChanged, this,
                    [this](const QVariant &value) {
                        m_indicatorTop = value.toReal();
                        update();
                    });
            connect(m_indicatorAnim, &QVariantAnimation::finished, this, [this] {
                // Snap to the current selected slot at the end to avoid subpixel drift.
                m_indicatorTop = static_cast<qreal>(indicatorRect(m_current).top());
                update();
            });
        }
        // Rapid switching: stop the old animation and retarget from the current
        // pill position to the latest selection.
        m_indicatorAnim->stop();
        m_indicatorTop = oldTop;
        m_indicatorAnim->setStartValue(oldTop);
        m_indicatorAnim->setEndValue(targetTop);
        m_indicatorAnim->start();
    } else {
        if (m_indicatorAnim)
            m_indicatorAnim->stop();
        m_indicatorTop = targetTop;
    }

    update();
    emit currentChanged(m_current);
}

QRect Sidebar::pillRectForItem(int index) const
{
    if (index < 0 || index >= m_items.size())
        return QRect();
    return indicatorRect(index);
}

QRect Sidebar::activePillRect() const
{
    if (m_items.isEmpty())
        return QRect();
    QRect pill = indicatorRect(m_current);
    const qreal top = m_indicatorTop >= 0.0 ? m_indicatorTop : pill.top();
    pill.moveTop(qRound(top));
    return pill;
}

void Sidebar::setStatusText(const QString &text)
{
    if (m_statusText == text)
        return;
    m_statusText = text;
    update();
}

void Sidebar::setStatusPhase(int phase)
{
    m_statusPhase = phase;
    switch (phase) {
    case 1: m_statusText = QStringLiteral("连接中"); break;
    case 2: m_statusText = QStringLiteral("已连接"); break;
    case 3: m_statusText = QStringLiteral("连接失败"); break;
    default: m_statusText = QStringLiteral("未连接"); break;
    }
    if (m_dot)
        m_dot->setPhase(phase);
    update();
}

void Sidebar::setPanelAlpha(int alpha)
{
    const int clamped = qBound(0, alpha, 255);
    if (m_panelAlpha == clamped)
        return;
    m_panelAlpha = clamped;
    update();
}

void Sidebar::refreshTheme()
{
    update();
}

QSize Sidebar::sizeHint() const
{
    return QSize(kSidebarWidth, 640);
}

QRect Sidebar::itemRect(int index) const
{
    const int top = kRailTopMargin + index * (kSidebarItemHeight + kRailItemGap);
    return QRect(4, top, width() - 8, kSidebarItemHeight);
}

QRect Sidebar::indicatorRect(int index) const
{
    const QRect item = itemRect(index);
    return QRect(item.center().x() - 28, item.top() + 8, 56, 32);
}

QRect Sidebar::statusCardRect() const
{
    return QRect((width() - kRailBadge) / 2,
                 height() - kRailBottomMargin - kRailBadge, kRailBadge, kRailBadge);
}

int Sidebar::itemAt(const QPoint &pos) const
{
    for (int i = 0; i < m_items.size(); ++i) {
        if (itemRect(i).contains(pos))
            return i;
    }
    return -1;
}

void Sidebar::syncDotGeometry()
{
    if (!m_dot)
        return;
    const QRect card = statusCardRect();
    m_dot->move(card.center().x() - m_dot->width() / 2, card.top() + 14);
}

void Sidebar::paintPills(QPainter &painter) const
{
    if (m_items.isEmpty())
        return;

    const Theme::Palette &p = Theme::palette();
    // Current top of the selected pill: between two slots while animating,
    // exactly at the selected slot when idle.
    const qreal pillTop = m_indicatorTop >= 0.0
                              ? m_indicatorTop
                              : static_cast<qreal>(indicatorRect(m_current).top());

    // First pass paints only background pills: surfaceHigh for hovered,
    // non-selected items and secondaryContainer for the selected pill
    // (using the animated top).
    for (int i = 0; i < m_items.size(); ++i) {
        const bool selected = i == m_current;
        const bool hovered = i == m_hover;
        if (!selected && !hovered)
            continue;

        QRect pill = indicatorRect(i);
        if (selected)
            pill.moveTop(qRound(pillTop));

        painter.setPen(Qt::NoPen);
        painter.setBrush(selected ? p.secondaryContainer : p.surfaceHigh);
        painter.drawRoundedRect(pill, 16, 16);

        // The focus ring follows the selected pill, including its animated position.
        if (selected && hasFocus() && m_focusVisible) {
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(p.primary, 2.0));
            painter.drawRoundedRect(pill.adjusted(-2, -2, 2, 2), 18, 18);
        }
    }
}

void Sidebar::paintItemContent(QPainter &painter, int index) const
{
    const Theme::Palette &p = Theme::palette();
    const bool selected = index == m_current;
    // Icons and labels always use the static slot indicatorRect(index) and
    // never follow the animated pill.
    const QRect slot = indicatorRect(index);
    const Item &item = m_items.at(index);

    const QPixmap icon = tintedPixmap(item.icon,
                                      selected ? p.onSecondaryContainer : p.onSurfaceVariant,
                                      24);
    if (!icon.isNull()) {
        const int px = 24;
        const QRect iconRect(slot.center().x() - px / 2,
                             slot.center().y() - px / 2, px, px);
        painter.drawPixmap(iconRect, icon);
    }

    QFont labelFont = font();
    labelFont.setPixelSize(12);
    labelFont.setWeight(selected ? QFont::DemiBold : QFont::Medium);
    painter.setFont(labelFont);
    painter.setPen(selected ? p.onSurface : p.onSurfaceVariant);
    const QRect labelRect(itemRect(index).left() + 2, slot.bottom() + 5,
                          itemRect(index).width() - 4, 14);
    const QFontMetrics labelMetrics(labelFont);
    painter.drawText(labelRect, Qt::AlignHCenter | Qt::AlignVCenter,
                     labelMetrics.elidedText(item.label, Qt::ElideRight, labelRect.width()));
}

void Sidebar::paintEvent(QPaintEvent *)
{
    const Theme::Palette &p = Theme::palette();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    QColor background = p.sidebar;
    background.setAlpha(m_panelAlpha);
    painter.fillRect(rect(), background);

    // Two-pass painting: all background pills first (hover / selected), then
    // all icons and labels. Pills stay below the content and never cover it
    // while sliding.
    paintPills(painter);

    for (int i = 0; i < m_items.size(); ++i)
        paintItemContent(painter, i);

    const QRect card = statusCardRect();
    painter.setPen(Qt::NoPen);
    painter.setBrush(p.surfaceLow);
    painter.drawRoundedRect(card, Shape::Lg, Shape::Lg);

    QFont statusFont = font();
    statusFont.setPixelSize(11);
    statusFont.setWeight(QFont::DemiBold);
    painter.setFont(statusFont);
    painter.setPen(p.onSurfaceVariant);
    const QRect statusRect(card.left() + 4, card.top() + 30, card.width() - 8, 16);
    const QFontMetrics statusMetrics(statusFont);
    painter.drawText(statusRect, Qt::AlignHCenter | Qt::AlignTop,
                     statusMetrics.elidedText(m_statusText, Qt::ElideRight,
                                              statusRect.width()));
}

void Sidebar::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    clearMask();
    syncDotGeometry();

    const bool animating = m_indicatorAnim
                           && m_indicatorAnim->state() == QAbstractAnimation::Running;
    if (!animating && !m_items.isEmpty()) {
        // Sync the pill top to the selected slot while idle so initial show and
        // resize leave no offset.
        m_indicatorTop = static_cast<qreal>(indicatorRect(m_current).top());
    }
    // While animating, the pill top is a pixel value and the slot top depends
    // only on item index and fixed item height, independent of widget width or
    // height. Progress and target remain valid across repaints at the new width.
    update();
}

void Sidebar::mouseMoveEvent(QMouseEvent *event)
{
    const int hover = itemAt(event->position().toPoint());
    if (hover != m_hover) {
        m_hover = hover;
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void Sidebar::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        const QPoint pos = event->position().toPoint();
        if (statusCardRect().contains(pos)) {
            emit statusClicked();
            event->accept();
            return;
        }
        const int index = itemAt(pos);
        if (index >= 0) {
            setCurrentIndex(index);
            event->accept();
            return;
        }
    }
    QWidget::mousePressEvent(event);
}

void Sidebar::mouseReleaseEvent(QMouseEvent *event)
{
    QWidget::mouseReleaseEvent(event);
}

void Sidebar::leaveEvent(QEvent *event)
{
    if (m_hover != -1) {
        m_hover = -1;
        update();
    }
    QWidget::leaveEvent(event);
}

void Sidebar::focusInEvent(QFocusEvent *event)
{
    const Qt::FocusReason reason = event->reason();
    m_focusVisible = reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason
                     || reason == Qt::ShortcutFocusReason;
    update();
    QWidget::focusInEvent(event);
}

void Sidebar::focusOutEvent(QFocusEvent *event)
{
    m_focusVisible = false;
    update();
    QWidget::focusOutEvent(event);
}

void Sidebar::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Down || event->key() == Qt::Key_Right) {
        setCurrentIndex(m_current + 1);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Up || event->key() == Qt::Key_Left) {
        setCurrentIndex(m_current - 1);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Home) {
        setCurrentIndex(0);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_End) {
        setCurrentIndex(m_items.size() - 1);
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

// PageHeader
PageHeader::PageHeader(const QString &iconResource, const QString &title,
                       const QString &subtitle, QWidget *parent)
    : QWidget(parent)
    , m_iconResource(iconResource)
{
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(14);

    m_badge = new Card(CardRole::SecondaryContainer, 14, this);
    m_badge->setFixedSize(48, 48);
    auto *badgeLayout = new QVBoxLayout(m_badge);
    badgeLayout->setContentsMargins(0, 0, 0, 0);
    m_icon = new QLabel(m_badge);
    m_icon->setAlignment(Qt::AlignCenter);
    m_icon->setFixedSize(24, 24);
    badgeLayout->addWidget(m_icon, 0, Qt::AlignCenter);
    layout->addWidget(m_badge, 0, Qt::AlignVCenter);

    auto *textColumn = new QVBoxLayout;
    textColumn->setContentsMargins(0, 0, 0, 0);
    textColumn->setSpacing(2);

    m_title = new QLabel(title, this);
    m_title->setObjectName(QStringLiteral("pageTitle"));
    QFont titleFont = m_title->font();
    titleFont.setPixelSize(24);
    titleFont.setWeight(QFont::Bold);
    m_title->setFont(titleFont);
    m_title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

    m_subtitle = new QLabel(subtitle, this);
    m_subtitle->setObjectName(QStringLiteral("pageSubtitle"));
    QFont subtitleFont = m_subtitle->font();
    subtitleFont.setPixelSize(13);
    m_subtitle->setFont(subtitleFont);
    m_subtitle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_subtitle->setWordWrap(true);

    textColumn->addWidget(m_title);
    textColumn->addWidget(m_subtitle);
    layout->addLayout(textColumn, 1);

    m_actions = new QHBoxLayout;
    m_actions->setContentsMargins(0, 0, 0, 0);
    m_actions->setSpacing(8);
    m_actions->addStretch(1);
    layout->addLayout(m_actions);

    refreshTheme();
}

void PageHeader::addAction(QWidget *action)
{
    if (!action)
        return;
    m_actions->insertWidget(std::max(0, m_actions->count() - 1), action,
                           0, Qt::AlignVCenter);
}

void PageHeader::setTitleText(const QString &text)
{
    m_title->setText(text);
}

void PageHeader::setSubtitleText(const QString &text)
{
    m_subtitle->setText(text);
}

void PageHeader::applyTextColors()
{
    const Theme::Palette &p = Theme::palette();

    QPalette titlePalette = m_title->palette();
    titlePalette.setColor(QPalette::WindowText, p.onSurface);
    m_title->setPalette(titlePalette);

    QPalette subtitlePalette = m_subtitle->palette();
    subtitlePalette.setColor(QPalette::WindowText, p.onSurfaceVariant);
    m_subtitle->setPalette(subtitlePalette);
}

void PageHeader::refreshTheme()
{
    applyTextColors();
    m_icon->setPixmap(tintedPixmap(m_iconResource,
                                   Theme::palette().onSecondaryContainer, 24));
    m_badge->update();
}

// Page
Page::Page(const QString &iconResource, const QString &title, const QString &subtitle,
           QWidget *parent)
    : QWidget(parent)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_header = new PageHeader(iconResource, title, subtitle, this);
    root->addWidget(m_header);

    m_body = new QVBoxLayout;
    m_body->setContentsMargins(0, 18, 0, 0);
    m_body->setSpacing(16);
    root->addLayout(m_body, 1);
}

void Page::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
}

// SearchField
SearchField::SearchField(QWidget *parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_Hover, true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMinimumHeight(48);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(42, 0, 14, 0);
    layout->setSpacing(0);

    m_edit = new QLineEdit(this);
    m_edit->setFrame(false);
    m_edit->setStyleSheet(QStringLiteral(
        "QLineEdit { background: transparent; border: none; padding: 0px; }"));
    m_edit->setAttribute(Qt::WA_MacShowFocusRect, false);
    m_edit->setClearButtonEnabled(true);
    layout->addWidget(m_edit, 1);

    connect(m_edit, &QLineEdit::textChanged, this, &SearchField::textChanged);
    m_edit->installEventFilter(this);
    refreshTheme();
}

void SearchField::setEditObjectName(const QString &name)
{
    m_edit->setObjectName(name);
}

QString SearchField::text() const
{
    return m_edit->text();
}

void SearchField::setText(const QString &text)
{
    m_edit->setText(text);
}

void SearchField::clear()
{
    m_edit->clear();
}

void SearchField::setPlaceholderText(const QString &text)
{
    m_edit->setPlaceholderText(text);
}

void SearchField::setClearButtonEnabled(bool enabled)
{
    m_edit->setClearButtonEnabled(enabled);
}

QSize SearchField::sizeHint() const
{
    return QSize(320, 48);
}

void SearchField::refreshTheme()
{
    const Theme::Palette &p = Theme::palette();
    QPalette editPalette = m_edit->palette();
    editPalette.setColor(QPalette::Text, p.onSurface);
    editPalette.setColor(QPalette::WindowText, p.onSurface);
    editPalette.setColor(QPalette::PlaceholderText, p.textTertiary);
    editPalette.setColor(QPalette::Highlight, p.primary);
    editPalette.setColor(QPalette::HighlightedText, p.onPrimary);
    m_edit->setPalette(editPalette);
    update();
}

void SearchField::paintEvent(QPaintEvent *)
{
    const Theme::Palette &p = Theme::palette();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const bool focused = m_edit->hasFocus();
    painter.setPen(Qt::NoPen);
    painter.setBrush(focused || m_hovered ? p.surfaceHighest : p.surfaceHigh);
    painter.drawRoundedRect(box, box.height() / 2, box.height() / 2);

    if (focused) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(p.primary, 1.5));
        painter.drawRoundedRect(box, box.height() / 2, box.height() / 2);
    }

    const QPixmap icon = tintedPixmap(QStringLiteral(":/icons/search.svg"),
                                      focused ? p.primary : p.onSurfaceVariant, 18);
    if (!icon.isNull()) {
        painter.drawPixmap(QRect(16, (height() - 18) / 2, 18, 18), icon);
    }
}

void SearchField::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QWidget::enterEvent(event);
}

void SearchField::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QWidget::leaveEvent(event);
}

bool SearchField::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_edit
        && (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)) {
        update();
    }
    return QWidget::eventFilter(watched, event);
}

// StatusPill
StatusPill::StatusPill(QWidget *parent)
    : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(14, 0, 14, 0);
    layout->setSpacing(0);

    m_label = new QLabel(QStringLiteral("已停止"), this);
    m_label->setObjectName(QStringLiteral("statusText"));
    QFont labelFont = m_label->font();
    labelFont.setPixelSize(12);
    labelFont.setWeight(QFont::DemiBold);
    m_label->setFont(labelFont);
    layout->addWidget(m_label);
    setMinimumHeight(30);
    refreshTheme();
}

void StatusPill::setRunning(bool running)
{
    setPhase(running ? 2 : 0);
}

void StatusPill::setPhase(int phase)
{
    const int clamped = qBound(0, phase, 3);
    if (m_phase == clamped && m_running == (clamped == 2))
        return;
    m_phase = clamped;
    m_running = clamped == 2;
    refreshTheme();
}

void StatusPill::refreshTheme()
{
    const Theme::Palette &p = Theme::palette();
    QColor text = p.onSurfaceVariant;
    switch (m_phase) {
    case 1: text = p.warning; break;
    case 2: text = p.success; break;
    case 3: text = p.error; break;
    default: break;
    }
    QPalette palette = m_label->palette();
    palette.setColor(QPalette::WindowText, text);
    m_label->setPalette(palette);
    update();
}

QSize StatusPill::sizeHint() const
{
    const QSize label = m_label->sizeHint();
    return QSize(label.width() + 28, std::max(30, label.height() + 8));
}

void StatusPill::paintEvent(QPaintEvent *)
{
    const Theme::Palette &p = Theme::palette();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QColor background = p.surfaceHigh;
    switch (m_phase) {
    case 1: background = p.warningContainer; break;
    case 2: background = p.successContainer; break;
    case 3: background = p.errorContainer; break;
    default: break;
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(background);
    painter.drawRoundedRect(box, box.height() / 2, box.height() / 2);
}

} // namespace M3
