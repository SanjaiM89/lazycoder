#pragma once

#include <QWidget>

namespace lazycoder {

class IconButton;
class MenuBarTrack;

// 40px title bar: the File / Edit / View / Help menu labels, a drag area
// and the window controls (28x28, 2px gaps, radius 16).
class TitleBar : public QWidget {
  Q_OBJECT
public:
  explicit TitleBar(QWidget *parent = nullptr);
  void setCanGoBack(bool value);
  void setCanGoForward(bool value);
  // Highlight the menu that is currently open (thumb rests there until
  // the menu closes); empty name clears.
  void setOpenMenu(const QString &name);
  // Background service state: "running", "stopped" or "error".
  void setServiceState(const QString &state);
  void setInboxCount(int count);
  void setIdeActive(bool active);
  QString serviceState() const { return serviceState_; }

signals:
  void backRequested();
  void forwardRequested();
  void menuRequested(const QString &menu, const QPoint &globalPosition);
  void sidebarToggleRequested();
  void serviceRequested(const QPoint &globalPosition);
  void inboxRequested();
  void ideRequested();

protected:
  void paintEvent(QPaintEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
  MenuBarTrack *menuBar_ = nullptr;
  QWidget *servicePill_ = nullptr;
  QWidget *inboxPill_ = nullptr;
  QWidget *idePill_ = nullptr;
  bool ideActive_ = false;
  QString serviceState_ = QStringLiteral("stopped");
};

} // namespace lazycoder
