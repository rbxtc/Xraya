#pragma once

#include <QPixmap>
#include <QSize>
#include <QString>
#include <QWidget>

class QPainter;

// 壁纸绘制器：把一张图片按「cover（等比裁切填满）」语义铺到目标矩形。
//
// 为什么不做成独立的 QWidget 叠在最底层：
//   实测（/tmp/qtverify/test5）表明多层兄弟控件叠加时，只要层序/几何有一步没算对，
//   grab() 就只拿到最底层的图。这里改成「画在父控件背景上」——
//   父控件先画壁纸，半透明的子控件（地图 / 面板）再往上叠，天然就是正确的 alpha 混合，
//   没有额外控件、没有额外 z-order，最不容易踩坑。
//
// 缓存策略：把「已按目标尺寸裁切 + 缩放」的结果缓存成 QPixmap，
//   只有尺寸变化（resize / DPR 变化）时才重新采样，
//   避免每帧都对 4K 原图做一次高开销的平滑缩放。
class WallpaperLayer
{
public:
    WallpaperLayer() = default;

    // 返回 false 表示图元为空（此时会自动退回深色渐变兜底）。
    bool setImage(const QPixmap &image);
    // 读文件失败时不清空旧图，仅返回 false（不弹窗，沿用非阻断口径）。
    bool setImage(const QString &path);
    void clear();

    bool hasImage() const { return !m_source.isNull(); }

    // 在 logicalRect 内绘制壁纸；dpr 用于按设备像素生成缓存，保证高 DPI 不糊。
    void paint(QPainter *painter, const QSize &logicalSize, qreal dpr) const;

private:
    // 无壁纸时的兜底：深色线性渐变，避免纯黑。
    static void paintFallback(QPainter *painter, const QSize &size);
    void ensureCache(const QSize &deviceSize, qreal dpr) const;

    QPixmap m_source;                 // 原图（保持原始分辨率）
    mutable QPixmap m_cache;          // 已裁切缩放到目标尺寸的缓存
    mutable QSize m_cacheSize;        // 缓存对应的设备像素尺寸
};

// 承载壁纸的容器：整个主窗口的中央控件。
// 它的 paintEvent 负责「最底层」内容，所有子控件都半透明地叠在它上面。
class WallpaperHost : public QWidget
{
    Q_OBJECT

public:
    explicit WallpaperHost(QWidget *parent = nullptr);

    bool setWallpaper(const QString &path);
    void clearWallpaper();
    QString wallpaperPath() const { return m_path; }

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    WallpaperLayer m_wallpaper;
    QString m_path;
};
