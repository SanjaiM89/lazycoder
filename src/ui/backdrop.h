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

// Darkness the window layer actually uses: the Settings value, or the
// legibility floor for a bright wallpaper when that is higher.
int effectiveDimPercent();
// That floor for the loaded wallpaper (0 when the slider value suffices).
int dimFloorPercent();
// The floor for any image: darkness needed so its brightest large patch
// stays under the legibility ceiling. Pure; also used for previews.
int dimFloorFor(const QImage &image);

// Glass tint strengths by surface role (see backdrop::surface).
constexpr int TintPanel = 148;
constexpr int TintCard = 115;
constexpr int TintComposer = 168;
constexpr int TintPopup = 212;

// Keep mid-range settings detailed; reserve deep defocus for the top end.
inline qreal blurRadius(int percent)
{
  const qreal amount = percent / 100.0;
  return 14.0 * amount * amount * amount;
}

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
