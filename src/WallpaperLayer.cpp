#include "WallpaperLayer.h"

#include "Theme.h"

#include <QLinearGradient>
#include <QPainter>
#include <QPaintEvent>
#include <QResizeEvent>
#include <QtMath>

// WallpaperLayer

bool WallpaperLayer::setImage(const QPixmap &image)
{
    if (image.isNull())
        return false;

    m_source = image;
    m_cache = QPixmap();
    m_cacheSize = QSize();
    return true;
}

bool WallpaperLayer::setImage(const QString &path)
{
    if (path.isEmpty())
        return false;

    QPixmap loaded;
    if (!loaded.load(path))
        return false;

    return setImage(loaded);
}

void WallpaperLayer::clear()
{
    m_source = QPixmap();
    m_cache = QPixmap();
    m_cacheSize = QSize();
}

void WallpaperLayer::ensureCache(const QSize &deviceSize, qreal dpr) const
{
    if (!m_cache.isNull() && m_cacheSize == deviceSize)
        return;
    if (m_source.isNull() || deviceSize.isEmpty())
        return;

    const qreal targetRatio = qreal(deviceSize.width()) / qreal(deviceSize.height());
    const qreal sourceRatio = qreal(m_source.width()) / qreal(m_source.height());

    QRect crop(QPoint(0, 0), m_source.size());
    if (sourceRatio > targetRatio) {
        const int croppedWidth = qRound(m_source.height() * targetRatio);
        crop.setWidth(qMin(croppedWidth, m_source.width()));
        crop.moveLeft((m_source.width() - crop.width()) / 2);
    } else if (sourceRatio < targetRatio) {
        const int croppedHeight = qRound(m_source.width() / targetRatio);
        crop.setHeight(qMin(croppedHeight, m_source.height()));
        crop.moveTop((m_source.height() - crop.height()) / 2);
    }

    QPixmap scaled = m_source.copy(crop).scaled(deviceSize, Qt::IgnoreAspectRatio,
                                                Qt::SmoothTransformation);
    if (scaled.isNull())
        return;

    scaled.setDevicePixelRatio(qMax<qreal>(1.0, dpr));

    m_cache = scaled;
    m_cacheSize = deviceSize;
}

void WallpaperLayer::paintFallback(QPainter *painter, const QSize &size)
{
    const Theme::Palette &theme = Theme::palette();
    QLinearGradient gradient(0, 0, 0, size.height());
    gradient.setColorAt(0.0, theme.wallpaperTop);
    gradient.setColorAt(1.0, theme.wallpaperBottom);
    painter->fillRect(QRect(QPoint(0, 0), size), gradient);
}

void WallpaperLayer::paint(QPainter *painter, const QSize &logicalSize, qreal dpr) const
{
    if (!painter || logicalSize.isEmpty())
        return;

    if (m_source.isNull()) {
        paintFallback(painter, logicalSize);
        return;
    }

    const qreal effectiveDpr = qMax<qreal>(1.0, dpr);
    const QSize deviceSize(qMax(1, qRound(logicalSize.width() * effectiveDpr)),
                           qMax(1, qRound(logicalSize.height() * effectiveDpr)));

    ensureCache(deviceSize, effectiveDpr);
    if (m_cache.isNull()) {
        paintFallback(painter, logicalSize);
        return;
    }

    painter->save();
    painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter->drawPixmap(QPoint(0, 0), m_cache);
    painter->restore();
}

// WallpaperHost

WallpaperHost::WallpaperHost(QWidget *parent)
    : QWidget(parent)
{
    setAutoFillBackground(false);
    setAttribute(Qt::WA_OpaquePaintEvent, false);
}

bool WallpaperHost::setWallpaper(const QString &path)
{
    m_path = path;
    const bool ok = m_wallpaper.setImage(path);
    update();
    return ok;
}

void WallpaperHost::clearWallpaper()
{
    m_path.clear();
    m_wallpaper.clear();
    update();
}

void WallpaperHost::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    update();
}

void WallpaperHost::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    QPainter painter(this);
    m_wallpaper.paint(&painter, size(), devicePixelRatioF());
}
