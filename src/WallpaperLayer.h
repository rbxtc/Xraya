#pragma once
//
// Background wallpaper layer with blur and opacity control.

#include <QPixmap>
#include <QSize>
#include <QString>
#include <QWidget>

class QPainter;

class WallpaperLayer
{
public:
    WallpaperLayer() = default;

    bool setImage(const QPixmap &image);
    bool setImage(const QString &path);
    void clear();

    bool hasImage() const { return !m_source.isNull(); }

    void paint(QPainter *painter, const QSize &logicalSize, qreal dpr) const;

private:
    static void paintFallback(QPainter *painter, const QSize &size);
    void ensureCache(const QSize &deviceSize, qreal dpr) const;

    QPixmap m_source;
    mutable QPixmap m_cache;
    mutable QSize m_cacheSize;
};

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
