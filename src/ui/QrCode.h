#pragma once

#include <QColor>
#include <QImage>
#include <QString>
#include <QVector>

namespace QrCode {

bool canEncode(const QString &text);

QImage encode(const QString &text, int scale = 6, int quietZone = 4,
              const QColor &foreground = QColor(0x10, 0x12, 0x16),
              const QColor &background = QColor(0xFF, 0xFF, 0xFF));

QVector<QVector<bool>> matrix(const QString &text);

constexpr int kMaxVersion = 20;

} // namespace QrCode
