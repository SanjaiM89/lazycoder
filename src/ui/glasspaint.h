#pragma once
// Shared glass-painting helpers used by every glass component.
// Adapted for LazyCode: the glass tint comes from the app theme
// (charcoal surfaces in quantum-dark, light surfaces in quantum-light).

#include "core/theme.h"
#include "ui/widgets.h"

#include <QGraphicsBlurEffect>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>

namespace lazycoder::glass {

inline bool isDark(const QPalette &pal)
{
  return pal.color(QPalette::Window).lightness() < 128;
}

// Blur a pixmap (done once, when a component opens).
inline QPixmap blurPixmap(const QPixmap &src, qreal radius)
{
  QImage img = src.toImage();
  const qreal dpr = img.devicePixelRatio();
  img.setDevicePixelRatio(1);

  QGraphicsScene scene;
  auto *item = scene.addPixmap(QPixmap::fromImage(img));
  auto *fx = new QGraphicsBlurEffect;
  fx->setBlurRadius(radius * dpr);
  fx->setBlurHints(QGraphicsBlurEffect::QualityHint);
  item->setGraphicsEffect(fx);

  QImage out(img.size(), QImage::Format_ARGB32_Premultiplied);
  out.fill(Qt::transparent);
  QPainter p(&out);
  scene.render(&p, QRectF(out.rect()), QRectF(out.rect()));
  p.end();

  out.setDevicePixelRatio(dpr);
  return QPixmap::fromImage(out);
}

// A card of glass: soft shadow, blurred backdrop (if any), tint, top sheen, bright rim.
// `backdropPos` is where the (blurred) backdrop pixmap's top-left sits in painter coordinates.
inline void paintGlass(QPainter &p, const QRectF &body, qreal radius, const QPixmap &backdrop,
                       const QPointF &backdropPos, bool dark, int shadow = 14, int fillAlpha = 0)
{
  p.save();
  const bool hasBackdrop = !backdrop.isNull();

  QPainterPath path;
  path.addRoundedRect(body, radius, radius);

  // soft layered shadow
  if (shadow > 0) {
    const int dy = shadow * 4 / 7;
    const int a = qMax(2, (dark ? 7 : 4) * 14 / shadow);
    p.setPen(Qt::NoPen);
    for (int i = shadow; i >= 1; --i) {
      p.setBrush(QColor(0, 0, 0, a));
      p.drawRoundedRect(body.adjusted(-i, -i + dy, i, i + dy), radius + i, radius + i);
    }
  }

  // glass body: blurred backdrop + theme tint + sheen
  p.save();
  p.setClipPath(path);
  if (hasBackdrop)
    p.drawPixmap(backdropPos, backdrop);
  const Theme &t = theme();
  QColor tint = dark ? t.bgElevated : t.bgContainer;
  tint.setAlpha(fillAlpha > 0 ? fillAlpha : (hasBackdrop ? 165 : (dark ? 235 : 240)));
  p.fillPath(path, tint);

  // Rim/sheen base: the theme's glassRim override when set (charcoal uses a
  // soft neutral grey) so the edge never reads as a stark white border.
  const QColor rimBase = themeGlassRim(t);
  auto tintAlpha = [&rimBase](qreal a) {
    QColor c = rimBase;
    c.setAlphaF(a);
    return c;
  };

  QLinearGradient sheen(0, body.top(), 0, body.bottom());
  sheen.setColorAt(0.0, tintAlpha(dark ? 0.12 : 0.43));
  sheen.setColorAt(0.45, tintAlpha(0.0));
  sheen.setColorAt(1.0, tintAlpha(dark ? 0.03 : 0.12));
  p.fillRect(body, sheen);
  p.restore();

  // rim: bright top-left, dim middle, soft bottom-right
  QLinearGradient rim(body.topLeft(), body.bottomRight());
  rim.setColorAt(0.0, tintAlpha(dark ? 0.47 : 0.85));
  rim.setColorAt(0.5, tintAlpha(dark ? 0.09 : 0.23));
  rim.setColorAt(1.0, tintAlpha(dark ? 0.31 : 0.65));
  p.setBrush(Qt::NoBrush);
  p.setPen(QPen(QBrush(rim), 1.0));
  p.drawRoundedRect(body.adjusted(0.5, 0.5, -0.5, -0.5), radius - 0.5, radius - 0.5);

  p.restore();
}

} // namespace lazycoder::glass
