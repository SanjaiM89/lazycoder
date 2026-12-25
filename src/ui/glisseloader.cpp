#include "ui/glisseloader.h"

#include "core/theme.h"
#include "ui/backdrop.h"
#include "ui/glasspaint.h"

#include <QDateTime>
#include <QGraphicsOpacityEffect>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QTimer>

#include <cmath>

namespace lazycoder {

namespace {

qreal inOutCubic(qreal t)
{
  t = qBound<qreal>(0.0, t, 1.0);
  return t < 0.5 ? 4.0 * t * t * t : 1.0 - std::pow(-2.0 * t + 2.0, 3.0) / 2.0;
}

} // namespace

GlisseLoaderOverlay::GlisseLoaderOverlay(QWidget *parent) : QWidget(parent)
{
  setAttribute(Qt::WA_StyledBackground, false);
  setAttribute(Qt::WA_TransparentForMouseEvents, false);
  opacity_ = new QGraphicsOpacityEffect(this);
  opacity_->setOpacity(1.0);
  setGraphicsEffect(opacity_);

  timer_ = new QTimer(this);
  timer_->setInterval(16); // ~60fps
  connect(timer_, &QTimer::timeout, this, [this] {
    const qint64 elapsed = QDateTime::currentMSecsSinceEpoch() - startMs_;
    spinPhase_ = std::fmod(elapsed / 800.0, 1.0);
    barPhase_ = std::fmod(elapsed / 1150.0, 1.0);
    update();
  });
  hide();
}

void GlisseLoaderOverlay::showMessage(const QString &label, const QString &detail)
{
  label_ = label;
  detail_ = detail;
  fading_ = false;
  if (auto *old = opacity_->findChild<QPropertyAnimation *>(QStringLiteral("glisseFade")))
    old->stop();
  opacity_->setOpacity(1.0);
  if (parentWidget()) setGeometry(parentWidget()->rect());
  startMs_ = QDateTime::currentMSecsSinceEpoch();
  spinPhase_ = 0.0;
  barPhase_ = 0.0;
  show();
  raise();
  syncTimers();
  update();
}

void GlisseLoaderOverlay::fadeOut(int durationMs)
{
  if (!isVisible() || fading_) return;
  fading_ = true;
  if (!uiAnimationsEnabled() || durationMs <= 0) {
    if (timer_) timer_->stop();
    hide();
    fading_ = false;
    return;
  }
  auto *anim = new QPropertyAnimation(opacity_, "opacity", opacity_);
  anim->setObjectName(QStringLiteral("glisseFade"));
  anim->setDuration(durationMs);
  anim->setStartValue(opacity_->opacity());
  anim->setEndValue(0.0);
  anim->setEasingCurve(QEasingCurve::OutCubic);
  connect(anim, &QPropertyAnimation::finished, this, [this] {
    if (!fading_) return;
    if (timer_) timer_->stop();
    hide();
    fading_ = false;
  });
  anim->start(QAbstractAnimation::DeleteWhenStopped);
}

void GlisseLoaderOverlay::syncTimers()
{
  if (!timer_) return;
  if (isVisible() && uiAnimationsEnabled()) {
    if (!timer_->isActive()) timer_->start();
  } else {
    timer_->stop();
  }
}

void GlisseLoaderOverlay::resizeEvent(QResizeEvent *event)
{
  QWidget::resizeEvent(event);
}

void GlisseLoaderOverlay::paintEvent(QPaintEvent *)
{
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  const bool glass = backdrop::active();

  // Translucent scrim behind the floating glass card.
  p.fillRect(rect(), glass ? QColor(12, 10, 12, 145)
                           : (t.dark ? QColor(12, 12, 12, 160) : QColor(248, 248, 248, 170)));

  const qreal cardW = qMin<qreal>(320.0, width() - 48.0);
  const qreal cardH = detail_.isEmpty() ? 176.0 : 200.0;
  const QRectF card((width() - cardW) / 2.0, (height() - cardH) / 2.0, cardW, cardH);

  if (glass) {
    backdrop::paintGlass(this, p, card, 24, 185);
  } else {
    glass::paintGlass(p, card, 24, QPixmap(), QPointF(), t.dark, 18, t.dark ? 235 : 244);
  }

  const QColor fg = glass ? QColor(255, 255, 255, 235) : t.textPrimary;
  const QColor muted = glass ? QColor(255, 255, 255, 160) : t.textSecondary;
  const QColor fill = glass ? backdrop::accent() : t.violet;

  // 64px circular orb holding the 32px 8-spoke Apple-style spinner.
  const qreal orbSize = 64.0;
  const QRectF orb(card.center().x() - orbSize / 2.0, card.top() + 30.0, orbSize, orbSize);
  p.setPen(QPen(QColor(fill.red(), fill.green(), fill.blue(), 52), 1.0));
  p.setBrush(QColor(fill.red(), fill.green(), fill.blue(), 26));
  p.drawEllipse(orb);

  p.save();
  p.translate(orb.center());
  p.setPen(Qt::NoPen);
  // 8 spokes rotated 45 deg apart; opacity decays from 0.6 down to 0.05.
  constexpr int kSpokes = 8;
  for (int i = 0; i < kSpokes; ++i) {
    const qreal delay = i / qreal(kSpokes);
    qreal phase = std::fmod(spinPhase_ - delay + 1.0, 1.0);
    // Match lg-spinner keyframes: 0->0.05, 0.125->0.60, 1.0->0.05
    qreal alpha;
    if (phase < 0.125) alpha = 0.05 + (phase / 0.125) * 0.55;
    else alpha = 0.60 - ((phase - 0.125) / 0.875) * 0.55;
    QColor spoke = fill;
    spoke.setAlphaF(qBound(0.05, alpha * 1.45, 0.95));
    p.save();
    p.rotate(i * 45.0);
    p.setBrush(spoke);
    // 32px spinner geometry: width 4px, height 9.6px, offset from center
    p.drawRoundedRect(QRectF(-2.0, -16.0, 4.0, 9.6), 2.0, 2.0);
    p.restore();
  }
  p.restore();

  // Label (15px semibold)
  const qreal labelY = orb.bottom() + 14.0;
  p.setFont(uiFont(15, QFont::DemiBold));
  p.setPen(fg);
  p.drawText(QRectF(card.left() + 20, labelY, card.width() - 40, 22),
             Qt::AlignCenter, label_);

  qreal barTop = labelY + 34.0;
  if (!detail_.isEmpty()) {
    p.setFont(uiFont(11.5));
    p.setPen(muted);
    p.drawText(QRectF(card.left() + 24, labelY + 24.0, card.width() - 48, 20),
               Qt::AlignCenter, detail_);
    barTop = labelY + 54.0;
  }

  // Indeterminate sliding pill bar (132 x 3 px)
  const qreal barW = 132.0;
  const qreal barH = 3.0;
  const QRectF track(card.center().x() - barW / 2.0, barTop, barW, barH);
  p.setPen(Qt::NoPen);
  p.setBrush(QColor(fg.red(), fg.green(), fg.blue(), 30));
  p.drawRoundedRect(track, 1.5, 1.5);

  const qreal thumbW = barW * 0.42;
  // Ping-pong smoothly inside the track so the pill is always visible even
  // during short 120–180ms loads.
  const qreal tri = barPhase_ < 0.5 ? (barPhase_ * 2.0) : (2.0 - barPhase_ * 2.0);
  const qreal eased = inOutCubic(tri);
  const qreal thumbX = track.left() + eased * (barW - thumbW);
  p.save();
  QPainterPath clip;
  clip.addRoundedRect(track, 1.5, 1.5);
  p.setClipPath(clip);
  p.setBrush(fill);
  p.drawRoundedRect(QRectF(thumbX, track.top(), thumbW, barH), 1.5, 1.5);
  p.restore();
}

} // namespace lazycoder
