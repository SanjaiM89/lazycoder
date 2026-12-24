// The LazyCoder animated logo orb: a 105-dot 3D Fibonacci sphere that morphs
// into the two entangled crescents of the brand mark over an 8240ms cycle.
#pragma once

#include <QPointF>
#include <QTimer>
#include <QVector>
#include <QWidget>

namespace lazycoder {

class LogoOrb : public QWidget {
  Q_OBJECT
public:
  explicit LogoOrb(QWidget *parent = nullptr);

  void setRunning(bool running);
  bool isRunning() const { return running_; }

protected:
  void showEvent(QShowEvent *event) override;
  void hideEvent(QHideEvent *event) override;
  void paintEvent(QPaintEvent *event) override;

private:
  struct Vec3 { qreal x, y, z; };
  static constexpr int kDotCount = 105;

  void initGeometry();

  QTimer timer_;
  QVector<Vec3> sphere_;
  QVector<QPointF> zPoints_;
  QVector<int> targetIndex_;
  qint64 startedMs_ = 0;
  bool running_ = false;
};

} // namespace lazycoder
