#include "ui/logoorb.h"

#include "ui/widgets.h"

#include <QDateTime>
#include <QHideEvent>
#include <QPainter>
#include <QShowEvent>

#include <cmath>

namespace lazycoder {

LogoOrb::LogoOrb(QWidget *parent) : QWidget(parent)
{
  setFixedSize(20, 20);
  initGeometry();
  startedMs_ = QDateTime::currentMSecsSinceEpoch();
  timer_.setInterval(16); // smooth 60fps
  connect(&timer_, &QTimer::timeout, this, [this] {
    if (!running_ || !uiAnimationsEnabled()) {
      timer_.stop();
      return;
    }
    update();
  });
  repaintOnThemeChange(this);
}

void LogoOrb::setRunning(bool running)
{
  if (running_ == running) return;
  running_ = running;
  if (running) startedMs_ = QDateTime::currentMSecsSinceEpoch();
  if (running && isVisible() && uiAnimationsEnabled()) timer_.start();
  else timer_.stop();
  update();
}

void LogoOrb::showEvent(QShowEvent *event)
{
  QWidget::showEvent(event);
  if (running_ && uiAnimationsEnabled()) timer_.start();
}

void LogoOrb::hideEvent(QHideEvent *event)
{
  timer_.stop();
  QWidget::hideEvent(event);
}

void LogoOrb::paintEvent(QPaintEvent *)
{
  if (running_ && isVisible() && uiAnimationsEnabled() && !timer_.isActive()) timer_.start();
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(Qt::NoPen);
  const Theme &t = theme();
  const QColor dotColor = running_ ? t.accent : t.textTertiary;

  if (!running_ || !uiAnimationsEnabled()) {
    // Static settled dot-matrix glyph.
    for (const QPointF &pt : zPoints_) {
      painter.setOpacity(0.9);
      painter.setBrush(dotColor);
      painter.drawEllipse(pt, 0.72, 0.72);
    }
    return;
  }

  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  const qreal elapsed = std::fmod(qreal(now - startedMs_), 8240.0);
  const auto easeMorph = [](qreal x) {
    return x < 0.5 ? 4.0 * x * x * x : 1.0 - std::pow(-2.0 * x + 2.0, 3.0) / 2.0;
  };
  qreal morph = 0.0;
  if (elapsed < 5000.0) morph = 0.0;
  else if (elapsed < 6296.0) morph = easeMorph((elapsed - 5000.0) / 1296.0);
  else if (elapsed < 7160.0) morph = 1.0;
  else if (elapsed < 7952.0) morph = 1.0 - easeMorph((elapsed - 7160.0) / 792.0);
  else morph = 0.0;

  const qreal angle = (now / 2500.0) * 2.0 * 3.14159265358979323846;
  const qreal cosA = std::cos(angle);
  const qreal sinA = std::sin(angle);
  const qreal count = qreal(kDotCount);

  painter.setBrush(dotColor);
  for (int i = 0; i < kDotCount; ++i) {
    const Vec3 &sp = sphere_[i];
    const qreal orbX = 10.0 + 8.5 * (sp.x * cosA + sp.z * sinA);
    const qreal orbY = 10.0 - 8.5 * sp.y;
    const qreal depth = (-sp.x * sinA + sp.z * cosA + 1.0) * 0.5;
    const qreal orbOpacity = (i % 3 == 0) ? (0.35 + 0.60 * depth) : 0.0;

    const qreal stagger = (morph == 0.0 || morph == 1.0)
        ? morph
        : qBound<qreal>(0.0, morph + (i / count - 0.5) * 0.06, 1.0);
    const bool isTarget = targetIndex_[i] >= 0;
    const QPointF tgt = isTarget ? zPoints_[targetIndex_[i]] : QPointF(orbX, orbY);
    const qreal dx = tgt.x() - orbX;
    const qreal dy = tgt.y() - orbY;
    const qreal len = std::hypot(dx, dy);
    const qreal invLen = len > 1e-6 ? 1.0 / len : 1.0;
    const qreal arc = std::sin(3.14159265358979323846 * stagger) * 0.45 * ((i % 2) ? 1.0 : -1.0);
    const qreal px = orbX + dx * stagger - dy * invLen * arc;
    const qreal py = orbY + dy * stagger + dx * invLen * arc;
    const qreal alpha = orbOpacity + ((isTarget ? 1.0 : 0.0) - orbOpacity) * stagger;
    if (alpha <= 0.02) continue;
    painter.setOpacity(alpha);
    painter.drawEllipse(QPointF(px, py), 0.65, 0.65);
  }
}

void LogoOrb::initGeometry()
{
  // Sampled centerline of both entangled photon-arc crescents from
  // resources/brand/logo.svg, mapped cleanly into the 20x20 orb viewport.
  static const qreal kLogoCoords[][2] = {
    // Upper-left crescent
    {12.21, 3.36}, {11.12, 3.09}, {10.00, 3.00}, {9.10, 3.06}, {8.02, 3.29},
    {6.96, 3.69},  {6.00, 4.25},  {5.14, 4.96},  {4.53, 5.63}, {3.91, 6.55},
    {3.44, 7.57},  {3.13, 8.64},  {3.00, 9.75},  {3.03, 10.65}, {3.22, 11.75},
    // Lower-right crescent (180-degree symmetric partner)
    {7.79, 16.64}, {8.88, 16.91}, {10.00, 17.00}, {10.90, 16.94}, {11.98, 16.71},
    {13.04, 16.31},{14.00, 15.75},{14.86, 15.04}, {15.47, 14.37}, {16.09, 13.45},
    {16.56, 12.43},{16.87, 11.36},{17.00, 10.25}, {16.97, 9.35},  {16.78, 8.25},
  };
  constexpr int kLogoCount = int(sizeof(kLogoCoords) / sizeof(kLogoCoords[0]));
  zPoints_.clear();
  zPoints_.reserve(kLogoCount);
  for (int i = 0; i < kLogoCount; ++i)
    zPoints_.append(QPointF(kLogoCoords[i][0], kLogoCoords[i][1]));

  sphere_.resize(kDotCount);
  targetIndex_.fill(-1, kDotCount);
  const qreal golden = 3.14159265358979323846 * (3.0 - std::sqrt(5.0));
  for (int i = 0; i < kDotCount; ++i) {
    const qreal y = 1.0 - (qreal(i) / (kDotCount - 1)) * 2.0;
    const qreal r = std::sqrt(qMax<qreal>(0.0, 1.0 - y * y));
    const qreal theta = golden * i;
    sphere_[i] = {std::cos(theta) * r, y, std::sin(theta) * r};
  }
  for (int j = 0; j < kLogoCount; ++j) {
    const int idx = (j * kDotCount) / kLogoCount;
    if (idx >= 0 && idx < kDotCount) targetIndex_[idx] = j;
  }
}

} // namespace lazycoder
