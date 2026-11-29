#include "WallpaperLayer.h"

#include "Theme.h"

#include <QLinearGradient>
#include <QPainter>
#include <QPaintEvent>
#include <QResizeEvent>
#include <QtMath>

// ============================================================================
// WallpaperLayer
// ============================================================================

bool WallpaperLayer::setImage(const QPixmap &image)
{
    if (image.isNull())
        return false;

    m_source = image;
    // 换了图，缓存必须作废；下一帧 paint() 会按新尺寸重建。
    m_cache = QPixmap();
    m_cacheSize = QSize();
    return true;
}

bool WallpaperLayer::setImage(const QString &path)
{
    if (path.isEmpty())
        return false;

    QPixmap loaded;
    // 注意：加载失败时**不清空**旧壁纸，也不弹窗 —— 沿用项目「非阻断」口径，
    // 用户把路径打错时界面不会突然变黑。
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

    // ---- cover 语义：先按目标宽高比在源图上居中裁出最大可用区域，再缩放 ----
    //
    // 为什么不用 drawPixmap(targetRect, src) 直接拉伸：
    //   那会把 16:9 的壁纸压进 4:3 的窗口，人物/图形全部变形。
    // 为什么不用 QSS border-image：
    //   Qt 的 border-image 只有 stretch/repeat/round，没有 cover，最终还是要自己裁。
    const qreal targetRatio = qreal(deviceSize.width()) / qreal(deviceSize.height());
    const qreal sourceRatio = qreal(m_source.width()) / qreal(m_source.height());

    QRect crop(QPoint(0, 0), m_source.size());
    if (sourceRatio > targetRatio) {
        // 源图更"宽"：裁掉左右两侧，保留中间
        const int croppedWidth = qRound(m_source.height() * targetRatio);
        crop.setWidth(qMin(croppedWidth, m_source.width()));
        crop.moveLeft((m_source.width() - crop.width()) / 2);
    } else if (sourceRatio < targetRatio) {
        // 源图更"高"：裁掉上下
        const int croppedHeight = qRound(m_source.width() / targetRatio);
        crop.setHeight(qMin(croppedHeight, m_source.height()));
        crop.moveTop((m_source.height() - crop.height()) / 2);
    }

    // 缓存尺寸用「设备像素」而不是逻辑像素：这样 2x 屏上不会糊。
    QPixmap scaled = m_source.copy(crop).scaled(deviceSize, Qt::IgnoreAspectRatio,
                                                Qt::SmoothTransformation);
    if (scaled.isNull())
        return;

    // 关键：把 DPR 写进缓存图。之后在逻辑坐标系里 drawPixmap(0,0,cache) 时，
    // Qt 会自动除以 DPR，正好铺满 logicalSize —— 不需要我们再算一次缩放矩形。
    scaled.setDevicePixelRatio(qMax<qreal>(1.0, dpr));

    m_cache = scaled;
    m_cacheSize = deviceSize;
}

void WallpaperLayer::paintFallback(QPainter *painter, const QSize &size)
{
    // 无图兜底：跟随主题的柔和渐变，避免大片纯黑/纯白显得像渲染失败。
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

// ============================================================================
// WallpaperHost
// ============================================================================

WallpaperHost::WallpaperHost(QWidget *parent)
    : QWidget(parent)
{
    // 不设 autoFillBackground：本控件自己画背景，让 Qt 的调色板底色别再刷一层。
    setAutoFillBackground(false);
    setAttribute(Qt::WA_OpaquePaintEvent, false);
}

bool WallpaperHost::setWallpaper(const QString &path)
{
    m_path = path;
    const bool ok = m_wallpaper.setImage(path);
    // 成功或失败都要重绘：成功是新图，失败（路径无效）要显示兜底渐变。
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
    // 壁纸缓存的尺寸跟着控件走，所以 resize 后必须整块重绘（否则会留下旧像素）。
    update();
}

void WallpaperHost::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    QPainter painter(this);
    m_wallpaper.paint(&painter, size(), devicePixelRatioF());
}
