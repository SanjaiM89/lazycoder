#include "ui/snow.h"

#include "core/theme.h"
#include "ui/widgets.h"

#include <QEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRandomGenerator>
#include <QTimerEvent>
#include <QtMath>

namespace lazycoder::snow {

namespace {
bool gEnabled = true;

qreal smooth(qreal v)
{
  v = qBound(0.0, v, 1.0);
  return v * v * (3.0 - 2.0 * v);
}
} // namespace

bool enabled() { return gEnabled; }
void setEnabled(bool on) { gEnabled = on; }

void paintCap(QPainter &painter, const QRectF &card, qreal radius, bool dark)
{
  if (!gEnabled || card.width() < 4 * radius) return;

  const qreal left = card.left() + 2;
  const qreal right = card.right() - 2;
  // Height of the card's top edge at x, following the rounded corners.
  const auto edge = [&](qreal x) {
    const qreal d = qMin(x - card.left(), card.right() - x);
    if (d >= radius) return card.top();
    const qreal k = radius - d;
    return card.top() + radius - qSqrt(qMax(0.0, radius * radius - k * k));
  };

  QVector<QPointF> top, bottom;
  for (qreal x = left;; x = qMin(x + 3.0, right)) {
    // Leave the centre clear so the focus ring remains visible.
    const qreal distance = qMin(x - left, right - x);
    const qreal taper = smooth(distance / 22.0)
        * (1.0 - smooth(distance / qMin(175.0, card.width() * 0.35)));
    const qreal rise = 4.2 + 1.5 * qSin(x * 0.019 + 1.3) + 0.9 * qSin(x * 0.053)
        + 0.4 * qSin(x * 0.14);
    const qreal depth = 4.0 + 1.1 * qSin(x * 0.041 + 2.0) + 0.5 * qSin(x * 0.11);
    top.append({x, edge(x) - rise * taper});
    bottom.append({x, edge(x) + depth * taper});
    if (x >= right) break;
  }

  QPainterPath drift(top.first());
  for (const QPointF &p : top) drift.lineTo(p);
  for (auto it = bottom.crbegin(); it != bottom.crend(); ++it) drift.lineTo(*it);
  drift.closeSubpath();

  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setOpacity(0.72);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(0, 0, 0, dark ? 60 : 24));
  painter.drawPath(drift.translated(0, 1.5));
  QLinearGradient fill(0, card.top() - kCapRise, 0, card.top() + 6);
  fill.setColorAt(0.0, QColor(255, 255, 255));
  fill.setColorAt(1.0, dark ? QColor(214, 221, 232) : QColor(226, 235, 248));
  painter.setBrush(fill);
  if (!dark) painter.setPen(QPen(QColor(170, 190, 218), 1));
  painter.drawPath(drift);
  painter.restore();
}

Snowfall::Snowfall(QWidget *parent, QWidget *avoid) : QWidget(parent), avoid_(avoid)
{
  setAttribute(Qt::WA_TransparentForMouseEvents);
  setAttribute(Qt::WA_NoSystemBackground);
  setFocusPolicy(Qt::NoFocus);
  if (parent) {
    parent->installEventFilter(this);
    setGeometry(parent->rect());
  }
}

void Snowfall::sync()
{
  setVisible(gEnabled);
  if (!gEnabled) return;
  raise();
  if (isVisible() && uiAnimationsEnabled()) {
    clock_.restart();
    timer_.start(33, this);
  } else {
    timer_.stop(); // reduced motion: flakes stay still
  }
  update();
}

bool Snowfall::eventFilter(QObject *watched, QEvent *event)
{
  if (watched == parentWidget() && event->type() == QEvent::Resize) {
    setGeometry(parentWidget()->rect());
    populate();
  }
  return QWidget::eventFilter(watched, event);
}

void Snowfall::populate()
{
  const int wanted = qBound(20, width() * height() / 16000, 110);
  auto *random = QRandomGenerator::global();
  const auto next = [random] { return random->generateDouble(); };
  while (flakes_.size() < wanted)
    flakes_.append({next(), next(), 0.8 + 1.4 * next(), 14 + 26 * next(), 6.28 * next(),
                    int(60 + 120 * next())});
  flakes_.resize(wanted);
}

QPointF Snowfall::position(const Flake &f) const
{
  return {f.x * width() + 6.0 * qSin(f.phase + f.y * 12.0), f.y * height()};
}

void Snowfall::showEvent(QShowEvent *event)
{
  QWidget::showEvent(event);
  if (flakes_.isEmpty()) populate();
  raise();
  if (uiAnimationsEnabled()) {
    clock_.restart();
    timer_.start(33, this);
  }
}

void Snowfall::hideEvent(QHideEvent *event)
{
  timer_.stop();
  QWidget::hideEvent(event);
}

void Snowfall::timerEvent(QTimerEvent *event)
{
  if (event->timerId() != timer_.timerId()) return QWidget::timerEvent(event);
  const qreal seconds = qMin<qint64>(clock_.restart(), 100) / 1000.0;
  if (!window()->isActiveWindow() || height() <= 0) return;
  // Repaint only where a flake was and where it is now, not the whole page.
  const auto area = [this](const Flake &f) {
    return QRectF(position(f) - QPointF(4, 4), QSizeF(8, 8)).toAlignedRect();
  };
  for (Flake &f : flakes_) {
    update(area(f));
    f.y += f.speed * seconds / height();
    if (f.y > 1.0) {
      f.y = 0.0;
      f.x = QRandomGenerator::global()->generateDouble();
    }
    update(area(f));
  }
}

void Snowfall::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(Qt::NoPen);
  if (avoid_ && avoid_->isVisible()) {
    const QRect skip(avoid_->mapTo(parentWidget(), QPoint()), avoid_->size());
    painter.setClipRegion(QRegion(rect()).subtracted(skip));
  }
  QColor color = theme().dark ? QColor(255, 255, 255) : QColor(130, 160, 205);
  for (const Flake &f : flakes_) {
    color.setAlpha(f.alpha);
    painter.setBrush(color);
    painter.drawEllipse(position(f), f.radius, f.radius);
  }
}

} // namespace lazycoder::snow
