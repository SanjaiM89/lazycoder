// Whole-window custom appearance backdrop. One wallpaper is owned by the
// window and painted behind everything; only the composer and popups paint a
// separate frosted glass box on top of it.
#pragma once

#include <QColor>
#include <QImage>
#include <QPointer>
#include <QRectF>
#include <QSize>
#include <QString>

class QPainter;
class QWidget;

namespace lazycoder::backdrop {

// Registers the root window that owns the wallpaper.
void setRoot(QWidget *root);

// Loads an image file as the custom background. An empty or unreadable path
// turns custom mode off. Caches are invalidated.
bool load(const QString &path);

// Loads an already-decoded image (e.g. decoded on a worker thread) without
// re-reading from disk.
void loadImage(const QImage &image, const QString &path = QString());

QString currentPath();
bool active();
bool imageIsLight();
QColor accent();
int blurPercent();

// Blur and darkness percentages from Settings. Invalidates the cached
// window layer so the next paint rebuilds it.
void setLook(int blurPercent, int dimPercent);

// Paints the blurred, dimmed wallpaper layer aligned to root.
void paintWindow(QWidget *root, QPainter &painter);

// Paints a frosted glass box (composer/popup): clipped blurred wallpaper
// slice aligned via mapToGlobal, translucent tint and a faint rim. Returns
// false when custom mode is inactive so callers keep their normal painting.
bool paintGlass(QWidget *w, QPainter &painter, const QRectF &body, qreal radius,
                int tintAlpha);

} // namespace lazycoder::backdrop
