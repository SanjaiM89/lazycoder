// Shared UI motion helpers and timings (Phase 6). Every helper is a no-op
// when uiAnimationsEnabled() is false and never starts a timer on a hidden
// widget, so loading history stays instant and idle/hidden views stay quiet.
#pragma once

#include <QPointer>
#include <QVariantAnimation>
#include <QWidget>

#include <functional>

namespace lazycoder::motion {

inline constexpr int BodyOpenMs = 200;
inline constexpr int BodyCloseMs = 160;
inline constexpr int RowInMs = 180;
inline constexpr int RowRisePx = 4;
inline constexpr int RowGrowMs = 320;
inline constexpr int ChevronMs = 160;
inline constexpr int HoverMs = 120;
inline constexpr int SidebarMoveMs = 180;

qreal outCubic(qreal t);

// Height + opacity reveal/collapse for a thought/tool body. Opening grows max
// height and fades in over 200 ms OutCubic; closing shrinks and fades out over
// 160 ms. While a body animation runs the widget carries the
// "motionBodyAnimating" property so callers can avoid overriding its visibility
// mid-flight.
void animateBodyOpen(QWidget *body, int durationMs = BodyOpenMs);
void animateBodyClose(QWidget *body, int durationMs = BodyCloseMs);
bool bodyAnimating(const QWidget *body);
void stopBodyAnimation(QWidget *body);

// Fade + 4 px rise for a newly inserted row (180 ms). Skips hidden widgets.
void animateRowIn(QWidget *row, int durationMs = RowInMs, int risePx = RowRisePx);

// opencode's row growth: a newly inserted row grows in from no height while
// fading up, on a 0.32 s spring that settles without overshoot. Skips hidden
// widgets.
void animateRowGrowIn(QWidget *row, int durationMs = RowGrowMs);

// Animated numeric hover state driver (120 ms OutCubic). Call setTarget on
// enter/leave; apply() receives the interpolated 0..1 value.
class HoverTransition {
public:
  explicit HoverTransition(std::function<void(qreal)> apply, qreal initial = 0.0);
  void setTarget(qreal target, const QWidget *owner = nullptr, int durationMs = HoverMs);
  void snap(qreal target);
  qreal value() const { return value_; }

private:
  QVariantAnimation animation_;
  std::function<void(qreal)> apply_;
  qreal value_ = 0.0;
};

} // namespace lazycoder::motion
