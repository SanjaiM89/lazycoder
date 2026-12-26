// Two travelling crescents echo the LazyCode mark.
#pragma once

#include <QElapsedTimer>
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
  QElapsedTimer clock_;
  bool running_ = false;
};

} // namespace lazycoder
