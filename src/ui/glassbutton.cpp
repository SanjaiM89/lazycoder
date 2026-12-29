#include "glassbutton.h"
#include "ui/glass_surfaces.h"

#include "core/hig.h"
#include "glasspaint.h"

#include <QEasingCurve>
#include <QEnterEvent>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QPainter>
#include <QVariantAnimation>

namespace lazycoder {

namespace {
constexpr int kHeight = 36;
constexpr int kHPad = 20;
constexpr int kMinW = 84;
constexpr int kRing = 2; // room around the pill for the focus ring
}

GlassButton::GlassButton(const QString &text, QWidget *parent) : QAbstractButton(parent)
{
  setText(text);
  setFont(hig::font(hig::TextStyle::Body));
  setCursor(Qt::PointingHandCursor);
  setFocusPolicy(Qt::StrongFocus);
  setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);

  hoverAnim_ = new QVariantAnimation(this);
  hoverAnim_->setDuration(140);
  hoverAnim_->setEasingCurve(QEasingCurve::OutCubic);
  connect(hoverAnim_, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
    hover_ = v.toReal();
    update();
  });
}

void GlassButton::setDestructive(bool d)
{
  destructive_ = d;
  update();
}

void GlassButton::setPrimary(bool primary)
{
  primary_ = primary;
  update();
}

QSize GlassButton::sizeHint() const
{
  const int tw = fontMetrics().horizontalAdvance(text());
  return QSize(qMax(kMinW, tw + 2 * kHPad) + 2 * kRing, kHeight + 2 * kRing);
}

void GlassButton::animateHover(qreal to)
{
  hoverAnim_->stop();
  hoverAnim_->setStartValue(hover_);
  hoverAnim_->setEndValue(to);
  hoverAnim_->start();
}

void GlassButton::enterEvent(QEnterEvent *e)
{
  QAbstractButton::enterEvent(e);
  animateHover(1.0);
}

void GlassButton::leaveEvent(QEvent *e)
{
  QAbstractButton::leaveEvent(e);
  animateHover(0.0);
}

void GlassButton::focusInEvent(QFocusEvent *e)
{
  QAbstractButton::focusInEvent(e);
  keyboardFocus_ = e->reason() == Qt::TabFocusReason || e->reason() == Qt::BacktabFocusReason
      || e->reason() == Qt::ShortcutFocusReason;
  update();
}

void GlassButton::focusOutEvent(QFocusEvent *e)
{
  QAbstractButton::focusOutEvent(e);
  keyboardFocus_ = false;
  update();
}

void GlassButton::keyPressEvent(QKeyEvent *e)
{
  if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
    click();
    return;
  }
  QAbstractButton::keyPressEvent(e);
}

void GlassButton::paintEvent(QPaintEvent *)
{
  const Theme &t = theme();
  const bool dark = t.dark;
  const qreal press = isDown() ? 1.0 : 0.0;

  QPainter p(this);
  p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
  if (!isEnabled())
    p.setOpacity(0.4);

  QRectF r = QRectF(rect()).adjusted(kRing, kRing, -kRing, -kRing);

  // press: shrink a touch around the centre
  if (isDown()) {
    p.translate(r.center());
    p.scale(0.97, 0.97);
    p.translate(-r.center());
  }

  const qreal radius = r.height() / 2;

  // fill
  if (primary_ && !destructive_) {
    const auto mix = [](const QColor &a, const QColor &b, qreal t) {
      return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t,
                              a.greenF() + (b.greenF() - a.greenF()) * t,
                              a.blueF() + (b.blueF() - a.blueF()) * t,
                              a.alphaF() + (b.alphaF() - a.alphaF()) * t);
    };
    QColor fill = mix(t.violet, t.violetHover, qBound<qreal>(0.0, hover_ + press * 0.5, 1.0));
    if (isDown()) fill = fill.darker(106);
    p.setPen(Qt::NoPen);
    p.setBrush(fill);
    p.drawRoundedRect(r, radius, radius);
  } else if (backdrop::surface(this, p, r, radius, backdrop::Level::Control)) {
    // Custom appearance: translucent ink control wash, with accent/danger
    // feedback so the button still reads as pressable.
    QColor overlay = destructive_ ? t.danger : QColor(255, 255, 255);
    overlay.setAlphaF(destructive_ ? (0.14 + 0.10 * hover_ + 0.10 * press)
                                   : (0.10 * hover_ + 0.10 * press));
    p.setPen(Qt::NoPen);
    p.setBrush(overlay);
    p.drawRoundedRect(r, radius, radius);
  } else {
    QColor fill;
    if (destructive_) {
      fill = t.danger;
      fill.setAlphaF(0.16 + 0.10 * hover_ + 0.10 * press);
    } else {
      // Hover/press fill: charcoal hoverTint when the theme defines one
      // (charcoal: subtle lift, not solid white); else white/black as before.
      const QColor base = t.hoverTint.isValid() ? t.hoverTint
                                               : (dark ? QColor(255, 255, 255) : QColor(0, 0, 0));
      fill = base;
      fill.setAlphaF(dark ? 0.14 + 0.08 * hover_ + 0.08 * press
                          : 0.06 + 0.05 * hover_ + 0.06 * press);
    }
    p.setPen(Qt::NoPen);
    p.setBrush(fill);
    p.drawRoundedRect(r, radius, radius);

    // glass rim
    const QColor rimBase = themeGlassRim(t);
    auto rimAlpha = [&rimBase](int a) {
      QColor c = rimBase;
      c.setAlpha(a);
      return c;
    };
    QLinearGradient rim(r.topLeft(), r.bottomRight());
    rim.setColorAt(0.0, rimAlpha(dark ? 90 : 220));
    rim.setColorAt(0.5, rimAlpha(dark ? 18 : 50));
    rim.setColorAt(1.0, rimAlpha(dark ? 60 : 170));
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QBrush(rim), 1.0));
    p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
  }

  // label
  QFont f = font();
  f.setWeight(QFont::Medium);
  p.setFont(f);
  p.setPen(destructive_ ? t.danger : (primary_ ? t.violetFg : t.textPrimary));
  p.drawText(r, Qt::AlignCenter | Qt::TextSingleLine, text());

  // keyboard focus ring
  if (keyboardFocus_ && hasFocus()) {
    QColor ring = t.accent;
    ring.setAlpha(170);
    p.resetTransform();
    p.setOpacity(1.0);
    p.setPen(QPen(ring, 2));
    p.setBrush(Qt::NoBrush);
    const QRectF rr = QRectF(rect()).adjusted(1, 1, -1, -1);
    p.drawRoundedRect(rr, rr.height() / 2, rr.height() / 2);
  }
}

} // namespace lazycoder

#include "glassbutton.moc"
