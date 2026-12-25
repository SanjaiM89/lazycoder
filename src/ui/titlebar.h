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

signals:
  void backRequested();
  void forwardRequested();
  void menuRequested(const QString &menu, const QPoint &globalPosition);
  void sidebarToggleRequested();

protected:
  void paintEvent(QPaintEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
  MenuBarTrack *menuBar_ = nullptr;
};

} // namespace lazycoder
