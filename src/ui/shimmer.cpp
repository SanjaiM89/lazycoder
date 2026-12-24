#include "ui/shimmer.h"

#include "ui/widgets.h"

#include <QFontMetricsF>
#include <QLinearGradient>
#include <QPainter>
#include <QPen>
#include <QTimer>
#include <QWidget>

#include <cmath>

namespace lazycoder {

ShimmerClock::ShimmerClock(QObject *parent) : QObject(parent)
{
  timer_ = new QTimer(this);
  timer_->setInterval(33);
  connect(timer_, &QTimer::timeout, this, [this] {
    if (!uiAnimationsEnabled()) {
      timer_->stop();
      return;
    }
    bool anyVisible = false;
    for (QWidget *widget : active_) {
      if (widget && widget->isVisible()) {
        anyVisible = true;
        break;
      }
    }
    if (!anyVisible) {
      timer_->stop();
      return;
    }
    emit tick();
  });
}

ShimmerClock &ShimmerClock::instance()
{
  static ShimmerClock clock;
  return clock;
}

void ShimmerClock::setActive(QWidget *widget, bool active)
{
  if (!widget) return;
  if (active) {
    if (!active_.contains(widget)) {
      active_.insert(widget);
      connect(widget, &QObject::destroyed, this, [this, widget] {
        active_.remove(widget);
        refresh();
      });
    }
  } else {
    active_.remove(widget);
  }
  refresh();
}

void ShimmerClock::refresh()
{
  bool anyVisible = false;
  if (uiAnimationsEnabled()) {
    for (QWidget *widget : active_) {
      if (widget && widget->isVisible()) {
        anyVisible = true;
        break;
      }
    }
  }
  if (anyVisible && !timer_->isActive()) timer_->start();
  else if (!anyVisible && timer_->isActive()) timer_->stop();
}

void paintShimmer(QPainter &p, const QRectF &r, const QString &text,
                  const QColor &weak, const QColor &strong, qint64 ms)
{
  const int flags = Qt::AlignVCenter | Qt::AlignLeft;
  p.setPen(weak);
  p.drawText(r, flags, text);
  if (!uiAnimationsEnabled()) return;
  shimmerClock().refresh();
  constexpr qreal band = 140.0, speed = 145.0;
  const qreal width = QFontMetricsF(p.font()).horizontalAdvance(text);
  if (width <= 0.0) return;
  const qreal x = r.left() - band + std::fmod(ms * speed / 1000.0, width + band);
  const auto mix = [](qreal a, qreal b) { return a + (b - a) * 0.85; };
  QColor lit = QColor::fromRgbF(mix(weak.redF(), strong.redF()),
      mix(weak.greenF(), strong.greenF()), mix(weak.blueF(), strong.blueF()));
  QColor clear = lit;
  clear.setAlpha(0);
  QLinearGradient g(x, 0, x + band, 0);
  g.setColorAt(0.0, clear);
  g.setColorAt(0.5, lit);
  g.setColorAt(1.0, clear);
  p.setPen(QPen(QBrush(g), 0));
  p.drawText(r, flags, text);
}

} // namespace lazycoder
