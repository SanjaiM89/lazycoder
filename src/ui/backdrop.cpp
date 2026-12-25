#include "backdrop.h"

#include <QGraphicsBlurEffect>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QWidget>

namespace lazycoder::backdrop {
namespace {

QImage source;
QImage sharp, blurred;   // both cached at root-widget size
QSize cachedSize;
QPointer<QWidget> rootWidget;
bool light = false;
QColor accentColor(154, 115, 248);
int blurAmount = 60, dimAmount = 45;   // percent, from Settings
QImage windowLayer;                    // what the whole window shows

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
  if (px.isEmpty() || (px == cachedSize && !sharp.isNull())) return;
  cachedSize = px;

  // "cover" fit: fill the window, crop the overflow
  QImage fit = source.scaled(px, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
  fit = fit.copy((fit.width() - px.width()) / 2, (fit.height() - px.height()) / 2,
                 px.width(), px.height());
  sharp = fit;
  sharp.setDevicePixelRatio(dpr);

  // blur a quarter-size copy (cheap), then scale back up
  const QSize smallPx(qMax(1, px.width() / 4), qMax(1, px.height() / 4));
  const QImage small = fit.scaled(smallPx, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
  blurred = blur(small, 10).scaled(px, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
  blurred.setDevicePixelRatio(dpr);

  // one continuous layer for the whole window, strength set by the user
  if (blurAmount == 0) {
    windowLayer = sharp;
  } else {
    windowLayer = blur(small, blurAmount * 0.16)
                      .scaled(px, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    windowLayer.setDevicePixelRatio(dpr);
  }
}

} // namespace

void setRoot(QWidget *root) { rootWidget = root; cachedSize = {}; }

bool load(const QString &path)
{
  source = path.isEmpty() ? QImage() : QImage(path);
  sharp = blurred = QImage();
  cachedSize = {};
  if (!source.isNull()) analyse();
  return !source.isNull();
}

bool active() { return !source.isNull(); }
bool imageIsLight() { return light; }
QColor accent() { return accentColor; }

void setLook(int blurPercent, int dimPercent)
{
  const int b = qBound(0, blurPercent, 100);
  const int d = qBound(0, dimPercent, 80);
  if (b == blurAmount && d == dimAmount) return;
  blurAmount = b;
  dimAmount = d;
  cachedSize = {};
}

void paintWindow(QWidget *root, QPainter &p)
{
  if (!active()) return;
  rebuild();
  p.drawImage(0, 0, windowLayer);
  p.fillRect(root->rect(), QColor(12, 9, 8, dimAmount * 255 / 100));
}

bool paintGlass(QWidget *w, QPainter &p, const QRectF &body, qreal radius, int tintAlpha)
{
  if (!active() || !rootWidget) return false;
  rebuild();
  const QPoint offset = w->mapToGlobal(QPoint()) - rootWidget->mapToGlobal(QPoint());

  p.save();
  p.setRenderHint(QPainter::Antialiasing);
  QPainterPath path;
  path.addRoundedRect(body, radius, radius);
  p.setClipPath(path, Qt::IntersectClip);
  p.drawImage(-offset, blurred);
  p.fillPath(path, light ? QColor(255, 255, 255, tintAlpha) : QColor(18, 16, 18, tintAlpha));
  p.setClipping(false);
  p.setPen(QPen(QColor(255, 255, 255, light ? 150 : 26), 1));
  p.setBrush(Qt::NoBrush);
  p.drawRoundedRect(body.adjusted(.5, .5, -.5, -.5), radius, radius);
  p.restore();
  return true;
}

} // namespace lazycoder::backdrop
