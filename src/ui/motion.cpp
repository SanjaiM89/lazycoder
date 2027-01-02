#include "ui/motion.h"

#include "core/theme.h"

#include <QGraphicsOpacityEffect>
#include <QLayout>
#include <QPropertyAnimation>
#include <QTimer>

#include <cmath>

namespace lazycoder::motion {

qreal outCubic(qreal t)
{
  const qreal clamped = qBound<qreal>(0.0, t, 1.0);
  return 1.0 - std::pow(1.0 - clamped, 3.0);
}

namespace {

const QLatin1String kBodyFadeName("motionBodyFade");

qreal bodyFadeOpacity(const QWidget *body)
{
  if (!body) return -1.0;
  if (auto *effect = qobject_cast<const QGraphicsOpacityEffect *>(body->graphicsEffect())) {
    if (effect->objectName() == kBodyFadeName) return effect->opacity();
  }
  return -1.0;
}

void clearBodyFade(QWidget *body)
{
  if (!body) return;
  if (auto *effect = qobject_cast<QGraphicsOpacityEffect *>(body->graphicsEffect())) {
    if (effect->objectName() == kBodyFadeName) body->setGraphicsEffect(nullptr);
  }
}

QGraphicsOpacityEffect *installBodyFade(QWidget *body, qreal opacity)
{
  auto *effect = new QGraphicsOpacityEffect(body);
  effect->setObjectName(kBodyFadeName);
  effect->setOpacity(opacity);
  body->setGraphicsEffect(effect);
  return effect;
}

void startBodyFade(QWidget *body, QGraphicsOpacityEffect *effect, qreal from, qreal to,
                   int durationMs)
{
  auto *fade = new QPropertyAnimation(effect, "opacity", body);
  fade->setObjectName(QStringLiteral("motionBodyAnim"));
  fade->setDuration(durationMs);
  fade->setStartValue(from);
  fade->setEndValue(to);
  fade->setEasingCurve(QEasingCurve::OutCubic);
  QObject::connect(fade, &QPropertyAnimation::finished, body, [body, effect] {
    if (body->graphicsEffect() == effect) body->setGraphicsEffect(nullptr);
  });
  fade->start(QAbstractAnimation::DeleteWhenStopped);
}

} // namespace

bool bodyAnimating(const QWidget *body)
{
  return body && body->property("motionBodyAnimating").toBool();
}

void stopBodyAnimation(QWidget *body)
{
  if (!body) return;
  const auto animations =
      body->findChildren<QPropertyAnimation *>(QStringLiteral("motionBodyAnim"));
  for (QPropertyAnimation *old : animations) old->stop();
  body->setProperty("motionBodyAnimating", false);
  clearBodyFade(body);
}

void animateBodyOpen(QWidget *body, int durationMs)
{
  if (!body) return;
  const bool visibleParent = body->parentWidget() && body->parentWidget()->isVisible();
  if (!uiAnimationsEnabled() || !visibleParent) {
    stopBodyAnimation(body);
    body->setMaximumHeight(QWIDGETSIZE_MAX);
    body->show();
    return;
  }
  // Reversing mid-flight starts from the current height and opacity instead
  // of snapping back to zero.
  const bool midMotion = body->isVisible() && bodyAnimating(body);
  const int currentHeight = qMax(0, body->height());
  const qreal currentFade = bodyFadeOpacity(body);
  const int startHeight = midMotion ? currentHeight : 0;
  const qreal fadeStart = midMotion ? qBound<qreal>(0.0, currentFade < 0 ? 0.0 : currentFade, 1.0)
                                    : 0.0;
  stopBodyAnimation(body);
  body->setMaximumHeight(startHeight);
  body->show();
  if (QLayout *layout = body->layout()) layout->activate();
  const int target = qMax(1, body->sizeHint().height());
  const int growStart = qMin(startHeight, target);
  auto *animation = new QPropertyAnimation(body, "maximumHeight", body);
  animation->setObjectName(QStringLiteral("motionBodyAnim"));
  animation->setDuration(durationMs);
  animation->setStartValue(growStart);
  animation->setEndValue(target);
  animation->setEasingCurve(QEasingCurve::OutCubic);
  body->setProperty("motionBodyAnimating", true);
  QObject::connect(animation, &QPropertyAnimation::finished, body, [body] {
    body->setProperty("motionBodyAnimating", false);
    body->setMaximumHeight(QWIDGETSIZE_MAX);
  });
  animation->start(QAbstractAnimation::DeleteWhenStopped);
  if (fadeStart < 0.999) {
    QGraphicsOpacityEffect *effect = installBodyFade(body, fadeStart);
    startBodyFade(body, effect, fadeStart, 1.0, durationMs);
  }
}

void animateBodyClose(QWidget *body, int durationMs)
{
  if (!body) return;
  if (!uiAnimationsEnabled() || !body->isVisible()) {
    stopBodyAnimation(body);
    body->hide();
    body->setMaximumHeight(QWIDGETSIZE_MAX);
    return;
  }
  const qreal currentFade = bodyFadeOpacity(body);
  const qreal fadeStart = qBound<qreal>(0.0, currentFade < 0 ? 1.0 : currentFade, 1.0);
  const int start = body->height() > 0 ? body->height() : body->sizeHint().height();
  stopBodyAnimation(body);
  auto *animation = new QPropertyAnimation(body, "maximumHeight", body);
  animation->setObjectName(QStringLiteral("motionBodyAnim"));
  animation->setDuration(durationMs);
  animation->setStartValue(start);
  animation->setEndValue(0);
  animation->setEasingCurve(QEasingCurve::OutCubic);
  body->setProperty("motionBodyAnimating", true);
  QObject::connect(animation, &QPropertyAnimation::finished, body, [body] {
    body->setProperty("motionBodyAnimating", false);
    body->hide();
    body->setMaximumHeight(QWIDGETSIZE_MAX);
  });
  animation->start(QAbstractAnimation::DeleteWhenStopped);
  if (fadeStart > 0.001) {
    QGraphicsOpacityEffect *effect = installBodyFade(body, fadeStart);
    startBodyFade(body, effect, fadeStart, 0.0, durationMs);
  }
}

void animateRowIn(QWidget *row, int durationMs, int risePx)
{
  if (!row || !uiAnimationsEnabled() || !row->isVisible()) return;
  row->setProperty("motionRowIn", true);
  auto *effect = new QGraphicsOpacityEffect(row);
  effect->setOpacity(0.0);
  row->setGraphicsEffect(effect);
  auto *fade = new QPropertyAnimation(effect, "opacity", row);
  fade->setDuration(durationMs);
  fade->setStartValue(0.0);
  fade->setEndValue(1.0);
  fade->setEasingCurve(QEasingCurve::OutCubic);
  QObject::connect(fade, &QPropertyAnimation::finished, row, [row] {
    if (row) row->setGraphicsEffect(nullptr);
  });
  fade->start(QAbstractAnimation::DeleteWhenStopped);
  if (risePx <= 0) return;
  QPointer<QWidget> guard(row);
  QTimer::singleShot(0, row, [guard, durationMs, risePx] {
    if (!guard || !guard->isVisible()) return;
    const QPoint end = guard->pos();
    guard->move(end + QPoint(0, risePx));
    auto *rise = new QPropertyAnimation(guard, "pos", guard);
    rise->setDuration(durationMs);
    rise->setStartValue(end + QPoint(0, risePx));
    rise->setEndValue(end);
    rise->setEasingCurve(QEasingCurve::OutCubic);
    rise->start(QAbstractAnimation::DeleteWhenStopped);
  });
}

void animateRowGrowIn(QWidget *row, int durationMs)
{
  if (!row || !uiAnimationsEnabled() || !row->isVisible()) return;
  row->setProperty("motionRowIn", true);
  auto *effect = new QGraphicsOpacityEffect(row);
  effect->setOpacity(0.0);
  row->setGraphicsEffect(effect);
  auto *fade = new QPropertyAnimation(effect, "opacity", row);
  fade->setDuration(durationMs);
  fade->setStartValue(0.0);
  fade->setEndValue(1.0);
  fade->setEasingCurve(QEasingCurve::OutCubic);
  QObject::connect(fade, &QPropertyAnimation::finished, row, [row] {
    if (row) row->setGraphicsEffect(nullptr);
  });
  fade->start(QAbstractAnimation::DeleteWhenStopped);

  // Measured before the row is clipped to nothing. The rows above it stay put
  // because the layout only ever sees this row grow.
  const int target = qMax(1, row->sizeHint().height());
  row->setMaximumHeight(0);
  auto *grow = new QPropertyAnimation(row, "maximumHeight", row);
  grow->setObjectName(QStringLiteral("motionRowGrow"));
  grow->setDuration(durationMs);
  grow->setStartValue(0);
  grow->setEndValue(target);
  grow->setEasingCurve(QEasingCurve::OutCubic);
  QObject::connect(grow, &QPropertyAnimation::finished, row, [row] {
    row->setMaximumHeight(QWIDGETSIZE_MAX);
  });
  grow->start(QAbstractAnimation::DeleteWhenStopped);
}

HoverTransition::HoverTransition(std::function<void(qreal)> apply, qreal initial)
    : apply_(std::move(apply)), value_(initial)
{
  animation_.setDuration(HoverMs);
  animation_.setEasingCurve(QEasingCurve::OutCubic);
  QObject::connect(&animation_, &QVariantAnimation::valueChanged, &animation_,
                   [this](const QVariant &value) {
                     value_ = value.toReal();
                     if (apply_) apply_(value_);
                   });
}

void HoverTransition::snap(qreal target)
{
  animation_.stop();
  value_ = qBound<qreal>(0.0, target, 1.0);
  if (apply_) apply_(value_);
}

void HoverTransition::setTarget(qreal target, const QWidget *owner, int durationMs)
{
  target = qBound<qreal>(0.0, target, 1.0);
  if (!uiAnimationsEnabled() || (owner && !owner->isVisible())) {
    animation_.stop();
    value_ = target;
    if (apply_) apply_(value_);
    return;
  }
  animation_.stop();
  animation_.setDuration(durationMs);
  animation_.setStartValue(value_);
  animation_.setEndValue(target);
  animation_.start();
}

} // namespace lazycoder::motion
