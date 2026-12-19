// Composer banner shown when a turn stops on a provider usage limit: the
// reset time plus the T3 recovery actions - "Resume at reset" (auto-start
// the continuation when the window rolls over) and "Snooze until reset".
#pragma once

#include <QWidget>

#include <functional>

class QLabel;

namespace lazycoder {

class IconButton;
class IconChip;
class PillButton;

class UsageLimitBar : public QWidget {
  Q_OBJECT
public:
  explicit UsageLimitBar(QWidget *parent = nullptr);

  void present(const QString &message, qint64 resetAtMs, qint64 nowMs);
  void setAutoResume(bool on);
  void setSnoozed(bool on);
  void refresh(qint64 nowMs);
  void clear();

  qint64 resetAtMs() const { return resetAtMs_; }
  bool autoResume() const { return autoResume_; }
  bool snoozed() const { return snoozed_; }

  std::function<void()> onResumeToggled;
  std::function<void()> onSnoozeToggled;
  std::function<void()> onDismissed;

protected:
  void paintEvent(QPaintEvent *event) override;

private:
  IconChip *chip_ = nullptr;
  QLabel *title_ = nullptr;
  QLabel *detail_ = nullptr;
  PillButton *resume_ = nullptr;
  PillButton *snooze_ = nullptr;
  IconButton *dismiss_ = nullptr;
  QString message_;
  qint64 resetAtMs_ = 0;
  bool autoResume_ = false;
  bool snoozed_ = false;
};

} // namespace lazycoder
