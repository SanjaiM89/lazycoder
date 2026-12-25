#include "backdrop.h"

#include <QGraphicsBlurEffect>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QWidget>
#include <optional>

namespace lazycoder::backdrop {
namespace {

constexpr int kMaxSourceDim = 2560;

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
QColor accentColor(154, 115, 248);
int blurAmount = 60, dimAmount = 45;   // percent, from Settings
QHash<quint64, QPixmap> secondaryWindowLayers;
QHash<quint64, QPixmap> secondaryBlurLayers;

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
    mix(quint64(dimAmount));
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
  accentColor = weight[best] > 0
      ? QColor::fromHsv(best * 15 + 7, 150, 240)
      : QColor(154, 115, 248);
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
    QPixmap blurredPx = QPixmap::fromImage(
        blur(smallCached, 14).scaled(px, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    blurredPx.setDevicePixelRatio(dpr);
    blurred = std::move(blurredPx);
    cachedLookSize = {};
  }

  const bool lookStale = (px != cachedLookSize || cachedBlurAmount != blurAmount
                          || cachedDimAmount != dimAmount || !windowLayer
                          || windowLayer->isNull());
  if (lookStale) {
    cachedLookSize = px;
    cachedBlurAmount = blurAmount;
    cachedDimAmount = dimAmount;

    QImage layer;
    if (blurAmount == 0) {
      layer = sharp->toImage();
    } else if (blurAmount == 100) {
      layer = blurred->toImage();
    } else {
      layer = blur(smallCached, blurAmount * 0.16)
                  .scaled(px, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    // Pre-bake dim overlay directly into the cached window pixmap so
    // paintWindow() is a single fast blit with zero extra alpha pass.
    if (dimAmount > 0 && !layer.isNull()) {
      QPainter lp(&layer);
      lp.fillRect(layer.rect(), QColor(12, 9, 8, dimAmount * 255 / 100));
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
  if (!source.isNull()) analyse();
}

} // namespace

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
}

void paintWindow(QWidget *root, QPainter &p)
{
  if (!active()) return;
  rebuild();
  if (!windowLayer) return;
  if (!root || root == rootWidget) {
    p.drawPixmap(0, 0, *windowLayer);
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
  p.fillPath(path, light ? QColor(255, 255, 255, tintAlpha) : QColor(18, 16, 18, tintAlpha));
  p.setClipping(false);
  p.setPen(QPen(QColor(255, 255, 255, light ? 150 : 26), 1));
  p.setBrush(Qt::NoBrush);
  p.drawRoundedRect(body.adjusted(.5, .5, -.5, -.5), radius, radius);
  p.restore();
  return true;
}

} // namespace lazycoder::backdrop
