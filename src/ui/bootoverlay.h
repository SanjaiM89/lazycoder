// Startup splash matching the Electron boot screen exactly: a 92px breathing
// mark, the uppercase letter-spaced wordmark and a 110px track with a 45%
// sweeping segment, then a 420ms fade out.
#pragma once

#include <QImage>
#include <QWidget>

class QGraphicsOpacityEffect;
class QVariantAnimation;

namespace lazycoder {

class BootOverlay : public QWidget {
  Q_OBJECT
public:
  explicit BootOverlay(QWidget *parent = nullptr);
  void finish(int delayMs = 550);
  void setAnimationsEnabled(bool enabled);

protected:
  void paintEvent(QPaintEvent *event) override;

private:
  QVariantAnimation *breathe_ = nullptr;
  QVariantAnimation *sweep_ = nullptr;
  QGraphicsOpacityEffect *opacity_ = nullptr;
  QImage mark_;
  qreal breathePhase_ = 0;
  qreal sweepPhase_ = 0;
  bool animations_ = true;
  bool finished_ = false;
};

} // namespace lazycoder
