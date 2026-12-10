#pragma once

#include <QWidget>

namespace lazycoder {

class IconButton;

// 40px title bar of the Electron build (styles.css .titlebar): back/forward
// nav buttons, the File / Edit / View / Help menu labels, a drag area and the
// window controls (28x28, 2px gaps, radius 16).
class TitleBar : public QWidget {
  Q_OBJECT
public:
  explicit TitleBar(QWidget *parent = nullptr);
  void setCanGoBack(bool value);
  void setCanGoForward(bool value);

signals:
  void backRequested();
  void forwardRequested();
  void menuRequested(const QString &menu, const QPoint &globalPosition);

protected:
  void paintEvent(QPaintEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
  IconButton *back_ = nullptr;
  IconButton *forward_ = nullptr;
};

} // namespace lazycoder
