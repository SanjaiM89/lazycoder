// Winter theme: a snow drift on the composer card and light snowfall.
#pragma once

#include <QBasicTimer>
#include <QElapsedTimer>
#include <QPointer>
#include <QVector>
#include <QWidget>

class QPainter;

namespace lazycoder::snow {

inline constexpr int kCapRise = 8; // room the drift needs above the card

bool enabled();
void setEnabled(bool on);

// Paints a drift along the top edge of a rounded card.
void paintCap(QPainter &painter, const QRectF &card, qreal radius, bool dark);

// Click-through overlay covering its parent; flakes skip the `avoid` widget.
class Snowfall : public QWidget {
public:
  explicit Snowfall(QWidget *parent, QWidget *avoid = nullptr);
  void sync(); // call after the setting changes

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;
  void paintEvent(QPaintEvent *event) override;
  void timerEvent(QTimerEvent *event) override;
  void showEvent(QShowEvent *event) override;
  void hideEvent(QHideEvent *event) override;

private:
  struct Flake { qreal x, y, radius, speed, phase; int alpha; };
  QPointF position(const Flake &flake) const;
  void populate();

  QPointer<QWidget> avoid_;
  QVector<Flake> flakes_; // x and y are 0..1, so resizing keeps the spread
  QBasicTimer timer_;
  QElapsedTimer clock_;
};

} // namespace lazycoder::snow
