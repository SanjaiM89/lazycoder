#include "backdrop.h"

#include <QGraphicsBlurEffect>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QHash>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QWidget>
#include <optional>

#include <QtMath>

namespace lazycoder::backdrop {
namespace {

constexpr int kMaxSourceDim = 2560;

// Legibility ceiling for the window layer. After dimming, the brightest
// large patch of the photo (everything above the 92nd percentile) stays at
// or below this sRGB code, where every light ink tier keeps >= 3:1. Bright
// wallpapers get their darkness raised to reach it; dark ones are left at
// the user's slider value. 0 means "no floor needed".
constexpr int kCeilingCode = 110;
constexpr int kBrightPercentile = 92;
constexpr int kDimRed = 12, kDimGreen = 9, kDimBlue = 8;

// Soft shades behind the chrome that sits straight on the wallpaper: the
// title row, tab bar and thread header at the top, the status bar at the
// bottom. Their small text would otherwise be the first to wash out over a
// bright sky or lamp. Glass boxes painted later cover the shade.
constexpr int kTopShade = 200;
constexpr int kTopShadeAlpha = 160;
constexpr int kBottomShade = 56;
constexpr int kBottomShadeAlpha = 120;

QImage source;
QString sourcePath;
// Optional so QPixmap is never constructed before QGuiApplication exists.
std::optional<QPixmap> sharp, blurred, windowLayer;
QImage smallCached;
QSize cachedBaseSize;
QSize cachedLookSize;
int cachedBlurAmount = -1;
int cachedDimAmount = -1;
QPointer<QWidget> rootWidget;
bool light = false;
QColor accentColor(252, 199, 115);
int blurAmount = 60, dimAmount = 45;   // percent, from Settings
int dimFloor = 0;                      // percent; 0 = slider value is already enough
QHash<quint64, QPixmap> secondaryWindowLayers;
QHash<quint64, QPixmap> secondaryBlurLayers;

int effectiveDim() { return qBound(dimAmount, dimFloor, 80); }

QPixmap coverScale(const QPixmap &src, const QSize &px, qreal dpr)
{
  QPixmap scaled = src.scaled(px, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
  scaled = scaled.copy((scaled.width() - px.width()) / 2,
                       (scaled.height() - px.height()) / 2,
                       px.width(), px.height());
  scaled.setDevicePixelRatio(dpr);
  return scaled;
}

quint64 secondaryKey(const QSize &px, qreal dpr, bool blurredLayer)
{
  quint64 key = 1469598103934665603ULL;
  const auto mix = [&key](quint64 v) { key ^= v + 0x9e3779b97f4a7c15ULL + (key << 6) + (key >> 2); };
  mix(quint64(px.width()));
  mix(quint64(px.height()));
  mix(quint64(dpr * 100));
  mix(qHash(sourcePath));
  mix(quint64(blurredLayer ? 1 : 0));
  if (!blurredLayer) {
    mix(quint64(blurAmount));
    mix(quint64(effectiveDim()));
  }
  return key;
}

QImage blur(const QImage &in, qreal radius)
{
  QGraphicsScene scene;
  auto *item = scene.addPixmap(QPixmap::fromImage(in));
  auto *fx = new QGraphicsBlurEffect;
  fx->setBlurRadius(radius);
  item->setGraphicsEffect(fx);
  QImage out(in.size(), QImage::Format_ARGB32_Premultiplied);
  out.fill(Qt::black);
  QPainter p(&out);
  scene.render(&p, QRectF(out.rect()), QRectF(out.rect()));
  return out;
}

void analyse()
{
  const QImage s = source.scaled(64, 64).convertToFormat(QImage::Format_RGB32);
  double weight[24] = {};
  for (int y = 0; y < s.height(); ++y)
    for (int x = 0; x < s.width(); ++x) {
      const QColor c = s.pixelColor(x, y);
      if (c.hsvHue() >= 0)
        weight[c.hsvHue() / 15] += c.hsvSaturationF() * c.valueF();
    }
  light = false;   // glass is always dark, like the reference
  int best = 0;
  for (int i = 1; i < 24; ++i)
    if (weight[i] > weight[best]) best = i;
  // Ignore near-grey noise. Lift deep blues and reds toward pastel ink
  // until the accent works both as text and as a dark-on-colour button.
  accentColor = QColor(252, 199, 115);
  if (weight[best] > 20) {
    for (int saturation = 112; saturation >= 0; saturation -= 4) {
      accentColor = QColor::fromHsv(best * 15 + 7, saturation, 250);
      if (qGray(accentColor.rgb()) >= 196) break;
    }
  }
}

void rebuild()
{
  if (!rootWidget || source.isNull()) return;
  const qreal dpr = rootWidget->devicePixelRatioF();
  const QSize px = rootWidget->size() * dpr;
  if (px.isEmpty()) return;

  const bool baseStale = (px != cachedBaseSize || !sharp || sharp->isNull()
                          || !blurred || blurred->isNull());
  if (baseStale) {
    cachedBaseSize = px;
    // "cover" fit: fill the window, crop the overflow
    QImage fit = source.scaled(px, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    fit = fit.copy((fit.width() - px.width()) / 2, (fit.height() - px.height()) / 2,
                   px.width(), px.height());
    QPixmap sharpPx = QPixmap::fromImage(fit);
    sharpPx.setDevicePixelRatio(dpr);
    sharp = std::move(sharpPx);

    // blur a quarter-size copy (cheap), then scale back up
    const QSize smallPx(qMax(1, px.width() / 4), qMax(1, px.height() / 4));
    smallCached = fit.scaled(smallPx, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const QImage soft = blur(smallCached, 14);
    // The ceiling is judged on what is actually shown: the cover-fitted,
    // frosted slice of the wallpaper for this window size.
    dimFloor = dimFloorFor(soft);
    QPixmap blurredPx = QPixmap::fromImage(
        soft.scaled(px, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    blurredPx.setDevicePixelRatio(dpr);
    blurred = std::move(blurredPx);
    cachedLookSize = {};
  }

  const int dim = effectiveDim();
  const bool lookStale = (px != cachedLookSize || cachedBlurAmount != blurAmount
                          || cachedDimAmount != dim || !windowLayer
                          || windowLayer->isNull());
  if (lookStale) {
    cachedLookSize = px;
    cachedBlurAmount = blurAmount;
    cachedDimAmount = dim;

    QImage layer;
    if (blurAmount == 0) {
      layer = sharp->toImage();
    } else if (blurAmount == 100) {
      layer = blurred->toImage();
    } else {
      layer = blur(smallCached, blurRadius(blurAmount))
                  .scaled(px, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    // Pre-bake dim overlay directly into the cached window pixmap so
    // paintWindow() is a single fast blit with zero extra alpha pass.
    if (dim > 0 && !layer.isNull()) {
      QPainter lp(&layer);
      lp.fillRect(layer.rect(), QColor(kDimRed, kDimGreen, kDimBlue, dim * 255 / 100));
    }
    QPixmap layerPx = QPixmap::fromImage(layer);
    layerPx.setDevicePixelRatio(dpr);
    windowLayer = std::move(layerPx);
    secondaryWindowLayers.clear();
  }
}

void installSource(const QImage &img, const QString &path)
{
  source = img;
  if (!source.isNull() && (source.width() > kMaxSourceDim || source.height() > kMaxSourceDim)) {
    source = source.scaled(kMaxSourceDim, kMaxSourceDim, Qt::KeepAspectRatio,
                           Qt::SmoothTransformation);
  }
  sourcePath = source.isNull() ? QString() : path;
  sharp.reset();
  blurred.reset();
  windowLayer.reset();
  secondaryWindowLayers.clear();
  secondaryBlurLayers.clear();
  smallCached = QImage();
  cachedBaseSize = cachedLookSize = {};
  cachedBlurAmount = cachedDimAmount = -1;
  dimFloor = source.isNull() ? 0 : dimFloorFor(source);
  if (!source.isNull()) analyse();
}

} // namespace

void shadeChrome(QPainter &p, const QSize &size)
{
  if (size.isEmpty()) return;
  const auto dim = [](int alpha) { return QColor(kDimRed, kDimGreen, kDimBlue, alpha); };
  const qreal top = qMin<qreal>(size.height(), kTopShade);
  QLinearGradient topShade(0, 0, 0, top);
  topShade.setColorAt(0.0, dim(kTopShadeAlpha));
  topShade.setColorAt(1.0, dim(0));
  p.fillRect(QRectF(0, 0, size.width(), top), topShade);
  const qreal bottom = qMin<qreal>(size.height(), kBottomShade);
  QLinearGradient bottomShade(0, size.height() - bottom, 0, size.height());
  bottomShade.setColorAt(0.0, dim(0));
  bottomShade.setColorAt(1.0, dim(kBottomShadeAlpha));
  p.fillRect(QRectF(0, size.height() - bottom, size.width(), bottom), bottomShade);
}

int dimFloorFor(const QImage &image)
{
  if (image.isNull()) return 0;
  QImage s = image;
  if (s.width() > 512 || s.height() > 512)
    s = s.scaled(512, 512, Qt::KeepAspectRatio, Qt::FastTransformation);
  s = s.convertToFormat(QImage::Format_RGB32);
  // Histogram of gamma-encoded luma on a <= 256x256 grid: the dim overlay
  // blends in that space, so its ceiling is expressed there too.
  int hist[256] = {};
  const int stepX = qMax(1, s.width() / 256);
  const int stepY = qMax(1, s.height() / 256);
  qint64 total = 0;
  for (int y = 0; y < s.height(); y += stepY) {
    for (int x = 0; x < s.width(); x += stepX) {
      const QRgb c = s.pixel(x, y);
      const int luma = (2126 * qRed(c) + 7152 * qGreen(c) + 722 * qBlue(c)) / 10000;
      ++hist[luma];
      ++total;
    }
  }
  qint64 seen = 0;
  int bright = 255;
  for (int v = 0; v < 256; ++v) {
    seen += hist[v];
    if (seen * 100 > total * kBrightPercentile) {
      bright = v;
      break;
    }
  }
  const int dimLuma = (2126 * kDimRed + 7152 * kDimGreen + 722 * kDimBlue) / 10000;
  if (bright <= qMax(kCeilingCode, dimLuma)) return 0;
  const qreal need = qreal(bright - kCeilingCode) / qreal(bright - dimLuma);
  return qBound(0, int(qCeil(need * 100.0)), 80);
}

void setRoot(QWidget *root)
{
  if (rootWidget == root) return;
  rootWidget = root;
  cachedBaseSize = cachedLookSize = {};
}

bool load(const QString &path)
{
  if (path.isEmpty()) {
    installSource(QImage(), QString());
    return false;
  }
  if (path == sourcePath && !source.isNull()) return true;
  installSource(QImage(path), path);
  return !source.isNull();
}

void loadImage(const QImage &image, const QString &path)
{
  installSource(image, path);
}

QString currentPath() { return sourcePath; }
bool active() { return !source.isNull(); }
bool imageIsLight() { return light; }
QColor accent() { return accentColor; }
int blurPercent() { return blurAmount; }
int dimFloorPercent() { return dimFloor; }
int effectiveDimPercent() { return effectiveDim(); }

void setLook(int blurPercent, int dimPercent)
{
  const int b = qBound(0, blurPercent, 100);
  const int d = qBound(0, dimPercent, 80);
  if (b == blurAmount && d == dimAmount) return;
  blurAmount = b;
  dimAmount = d;
  // Only windowLayer needs rebuilding; sharp and blurred stay cached.
  cachedLookSize = {};
  secondaryWindowLayers.clear();
  secondaryBlurLayers.clear();
}

void paintWindow(QWidget *root, QPainter &p)
{
  if (!active()) return;
  rebuild();
  if (!windowLayer) return;
  if (!root || root == rootWidget) {
    p.drawPixmap(0, 0, *windowLayer);
    if (rootWidget) shadeChrome(p, rootWidget->size());
    return;
  }
  const qreal dpr = root->devicePixelRatioF();
  const QSize px = root->size() * dpr;
  if (px.isEmpty()) return;
  const quint64 key = secondaryKey(px, dpr, false);
  auto it = secondaryWindowLayers.constFind(key);
  if (it == secondaryWindowLayers.constEnd()) {
    if (secondaryWindowLayers.size() >= 6) secondaryWindowLayers.clear();
    it = secondaryWindowLayers.insert(key, coverScale(*windowLayer, px, dpr));
  }
  p.drawPixmap(0, 0, it.value());
  shadeChrome(p, root->size());
}

bool paintGlass(QWidget *w, QPainter &p, const QRectF &body, qreal radius, int tintAlpha)
{
  if (!active() || !rootWidget) return false;
  rebuild();
  if (!blurred) return false;
  QWidget *win = w ? w->window() : nullptr;
  const bool isSecondary = win && win != rootWidget;
  const QWidget *origin = isSecondary ? win : rootWidget.data();
  const QPoint offset = w->mapToGlobal(QPoint()) - origin->mapToGlobal(QPoint());
  const QPixmap *layerPtr = &(*blurred);
  QPixmap secondaryPx;
  if (isSecondary) {
    const qreal dpr = win->devicePixelRatioF();
    const QSize px = win->size() * dpr;
    if (!px.isEmpty()) {
      const quint64 key = secondaryKey(px, dpr, true);
      auto it = secondaryBlurLayers.constFind(key);
      if (it == secondaryBlurLayers.constEnd()) {
        if (secondaryBlurLayers.size() >= 6) secondaryBlurLayers.clear();
        it = secondaryBlurLayers.insert(key, coverScale(*blurred, px, dpr));
      }
      secondaryPx = it.value();
      layerPtr = &secondaryPx;
    }
  }

  p.save();
  p.setRenderHint(QPainter::Antialiasing);
  QPainterPath path;
  path.addRoundedRect(body, radius, radius);
  p.setClipPath(path, Qt::IntersectClip);
  p.drawPixmap(-offset, *layerPtr);
  // Same dim as the window layer: a glass box is never brighter than the
  // wallpaper around it, however bright the photo is.
  if (const int dim = effectiveDim())
    p.fillPath(path, QColor(kDimRed, kDimGreen, kDimBlue, dim * 255 / 100));
  QLinearGradient tint(body.topLeft(), body.bottomLeft());
  tint.setColorAt(0, QColor(27, 29, 36, tintAlpha));
  tint.setColorAt(1, QColor(12, 14, 20, tintAlpha));
  p.fillPath(path, tint);
  QLinearGradient rim(body.topLeft(), body.bottomRight());
  rim.setColorAt(0, QColor(255, 255, 255, 46));
  rim.setColorAt(0.55, QColor(255, 255, 255, 14));
  rim.setColorAt(1, QColor(255, 255, 255, 28));
  p.setPen(QPen(QBrush(rim), 1));
  p.setBrush(Qt::NoBrush);
  p.drawRoundedRect(body.adjusted(.5, .5, -.5, -.5), radius, radius);
  p.restore();
  return true;
}

} // namespace lazycoder::backdrop
