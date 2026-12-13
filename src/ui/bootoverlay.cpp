#include "ui/bootoverlay.h"

#include "ui/widgets.h"

#include <QGraphicsOpacityEffect>
#include <QPainter>
#include <QPropertyAnimation>
#include <QTimer>
#include <QVariantAnimation>

#include <cmath>

namespace lazycoder {

namespace {
// The boot screen is intentionally always dark, exactly like the Electron one.
const QColor kBackground(QStringLiteral("#17181c"));
const QColor kMark(QStringLiteral("#a78bfa")); // violet-400, brand tint
const QColor kWord(QStringLiteral("#8e8e99"));
const QColor kTrack(255, 255, 255, 20); // #ffffff14
} // namespace

BootOverlay::BootOverlay(QWidget *parent) : QWidget(parent)
{
  setAttribute(Qt::WA_StyledBackground, false);
  opacity_ = new QGraphicsOpacityEffect(this);
  opacity_->setOpacity(1.0);
  setGraphicsEffect(opacity_);

  // The mark is the original masked loading-line artwork, loaded through the
  // SVG image plugin and tinted to the boot colour.
  QImage source(QStringLiteral(":/resources/loading-mark.svg"));
  if (!source.isNull()) {
    source = source.scaled(184, 184, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                     .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QImage tinted(source.size(), QImage::Format_ARGB32_Premultiplied);
    tinted.fill(kMark);
    QPainter painter(&tinted);
    painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
    painter.drawImage(0, 0, source);
    painter.end();
    mark_ = tinted;
  }

  breathe_ = new QVariantAnimation(this);
  breathe_->setStartValue(0.0);
  breathe_->setEndValue(1.0);
  breathe_->setDuration(2100);
  breathe_->setLoopCount(-1);
  connect(breathe_, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
    breathePhase_ = value.toReal();
    update();
  });
  breathe_->start();

  sweep_ = new QVariantAnimation(this);
  sweep_->setStartValue(0.0);
  sweep_->setEndValue(1.0);
  sweep_->setDuration(1150);
  sweep_->setLoopCount(-1);
  sweep_->setEasingCurve(QEasingCurve::InOutCubic);
  connect(sweep_, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
    sweepPhase_ = value.toReal();
    update();
  });
  sweep_->start();
}

void BootOverlay::setAnimationsEnabled(bool enabled)
{
  animations_ = enabled;
  if (!enabled) {
    breathe_->stop();
    sweep_->stop();
    update();
  } else if (!breathe_->state()) {
    breathe_->start();
    sweep_->start();
  }
}

void BootOverlay::finish(int delayMs)
{
  if (finished_) return;
  finished_ = true;
  QTimer::singleShot(delayMs, this, [this] {
    if (!animations_) {
      breathe_->stop();
      sweep_->stop();
      hide();
      deleteLater(); // MainWindow nulls its pointer via destroyed()
      return;
    }
    auto *fade = new QPropertyAnimation(opacity_, "opacity", this);
    fade->setDuration(420);
    fade->setStartValue(opacity_->opacity());
    fade->setEndValue(0.0);
    fade->setEasingCurve(QEasingCurve::InOutCubic);
    connect(fade, &QPropertyAnimation::finished, this, [this] {
      breathe_->stop();
      sweep_->stop();
      hide();
      deleteLater(); // MainWindow nulls its pointer via destroyed()
    });
    fade->start(QAbstractAnimation::DeleteWhenStopped);
  });
}

void BootOverlay::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.fillRect(rect(), kBackground);

  // Same breathing curve as boot-breathe: .94 -> 1 -> .94 scale, .62 -> 1 -> .62
  // opacity, with the peak at 52% of the 2.1s cycle.
  const qreal phase = breathePhase_;
  const qreal t = phase <= 0.52 ? phase / 0.52 : (1.0 - phase) / 0.48;
  const qreal smooth = t * t * (3 - 2 * t);
  const qreal scale = 0.94 + 0.06 * smooth;
  const qreal markOpacity = 0.62 + 0.38 * smooth;

  const qreal centerX = width() / 2.0;
  const qreal totalHeight = 92 + 18 + 20 + 18 + 2;
  qreal y = height() / 2.0 - totalHeight / 2.0;

  // Mark.
  painter.save();
  painter.translate(centerX, y + 46);
  painter.scale(scale, scale);
  painter.setOpacity(markOpacity);
  if (!mark_.isNull()) {
    painter.drawImage(QRectF(-46, -46, 92, 92), mark_);
  } else {
    // Fallback when the SVG plugin is unavailable: a simple rounded stroke.
    painter.setPen(QPen(kMark, 9, Qt::SolidLine, Qt::RoundCap));
    painter.drawArc(QRectF(-30, -30, 60, 60), 30 * 16, 270 * 16);
  }
  painter.restore();
  y += 92 + 18;

  // Wordmark.
  QFont wordFont = uiFont(15, QFont::DemiBold);
  wordFont.setLetterSpacing(QFont::AbsoluteSpacing, 2.4); // .16em
  painter.setFont(wordFont);
  painter.setOpacity(0.8);
  painter.setPen(kWord);
  painter.drawText(QRectF(0, y, width(), 20), Qt::AlignCenter, QStringLiteral("LAZYCODER"));
  painter.setOpacity(1.0);
  y += 20 + 18;

  // Sweeping loading line.
  const QRectF track(centerX - 55, y, 110, 2);
  painter.setPen(Qt::NoPen);
  painter.setBrush(kTrack);
  painter.drawRoundedRect(track, 1, 1);

  painter.save();
  painter.setClipRect(track);
  painter.setBrush(kWord);
  const qreal span = track.width() * 0.45;
  // boot-sweep: translateX(-110%) -> translateX(250%) of the span's own width.
  const qreal x = track.left() + span * (-1.1 + 3.6 * sweepPhase_);
  painter.drawRoundedRect(QRectF(x, track.top(), span, 2), 1, 1);
  painter.restore();
}

} // namespace lazycoder
