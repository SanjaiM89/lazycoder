#include "backdrop.h"

#include <QGraphicsBlurEffect>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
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
}

void paintWindow(QWidget *root, QPainter &p)
{
  Q_UNUSED(root);
  if (!active()) return;
  rebuild();
  if (windowLayer) p.drawPixmap(0, 0, *windowLayer);
}

bool paintGlass(QWidget *w, QPainter &p, const QRectF &body, qreal radius, int tintAlpha)
{
  if (!active() || !rootWidget) return false;
  rebuild();
  if (!blurred) return false;
  const QPoint offset = w->mapToGlobal(QPoint()) - rootWidget->mapToGlobal(QPoint());

  p.save();
  p.setRenderHint(QPainter::Antialiasing);
  QPainterPath path;
  path.addRoundedRect(body, radius, radius);
  p.setClipPath(path, Qt::IntersectClip);
  p.drawPixmap(-offset, *blurred);
  p.fillPath(path, light ? QColor(255, 255, 255, tintAlpha) : QColor(18, 16, 18, tintAlpha));
  p.setClipping(false);
  p.setPen(QPen(QColor(255, 255, 255, light ? 150 : 26), 1));
  p.setBrush(Qt::NoBrush);
  p.drawRoundedRect(body.adjusted(.5, .5, -.5, -.5), radius, radius);
  p.restore();
  return true;
}

} // namespace lazycoder::backdrop
