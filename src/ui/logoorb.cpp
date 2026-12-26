#include "ui/logoorb.h"

#include "ui/shimmer.h"
#include "ui/widgets.h"

#include <QPainter>
#include <QtMath>

namespace lazycoder {

LogoOrb::LogoOrb(QWidget *parent) : QWidget(parent)
{
  setFixedSize(20, 20);
  connect(&shimmerClock(), &ShimmerClock::tick, this, [this] {
    if (running_ && isVisible()) update();
  });
  repaintOnThemeChange(this);
}

void LogoOrb::setRunning(bool running)
{
  if (running_ == running) return;
  running_ = running;
  if (running) clock_.start();
  shimmerClock().setActive(this, running && isVisible());
  update();
}

void LogoOrb::showEvent(QShowEvent *event)
{
  QWidget::showEvent(event);
  shimmerClock().setActive(this, running_);
}

void LogoOrb::hideEvent(QHideEvent *event)
{
  shimmerClock().setActive(this, false);
  QWidget::hideEvent(event);
}

void LogoOrb::paintEvent(QPaintEvent *)
{
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.translate(10, 10);
  const Theme &t = theme();
  const QColor ink = running_ ? t.violet : t.textTertiary;
  const bool moving = running_ && uiAnimationsEnabled();
  const qreal phase = moving ? (clock_.elapsed() % 3200) / 3200.0 : 0;
  const qreal wave = qSin(qDegreesToRadians(720.0 * phase));
  const qreal radius = 7 + 0.6 * wave;
  const QRectF ring(-radius, -radius, radius * 2, radius * 2);
  p.rotate(18 + phase * 360 + 10 * wave);
  for (int i = 0; i < 2; ++i) {
    p.setPen(QPen(t.alpha(ink, 0.28), 2, Qt::SolidLine, Qt::RoundCap));
    p.drawArc(ring, 0, 116 * 16);
    p.setPen(QPen(ink, 2.2, Qt::SolidLine, Qt::RoundCap));
    p.drawArc(ring, 0, qRound((78 + 25 * wave) * 16));
    p.rotate(180);
  }
  if (moving) {
    p.setPen(Qt::NoPen);
    p.setBrush(t.alpha(ink, 0.65 + 0.3 * wave));
    const qreal dot = 1.65 + 0.45 * wave;
    p.drawEllipse(QPointF(), dot, dot);
  }
}

} // namespace lazycoder
