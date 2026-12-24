// Shared 33ms shimmer clock and the gradient text painter used by every live
// label (working line, thought heading, running tool titles).
#pragma once

#include <QColor>
#include <QObject>
#include <QSet>

class QPainter;
class QRectF;
class QTimer;
class QWidget;

namespace lazycoder {

class ShimmerClock : public QObject {
  Q_OBJECT
public:
  static ShimmerClock &instance();
  void setActive(QWidget *widget, bool active);
  void refresh();

signals:
  void tick();

private:
  explicit ShimmerClock(QObject *parent = nullptr);
  QTimer *timer_ = nullptr;
  QSet<QWidget *> active_;
};

inline ShimmerClock &shimmerClock() { return ShimmerClock::instance(); }

void paintShimmer(QPainter &p, const QRectF &r, const QString &text,
                  const QColor &weak, const QColor &strong, qint64 ms);

} // namespace lazycoder
