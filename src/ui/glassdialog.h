#pragma once
// Glisse-style Dialog for Qt 6 (Widgets).
// A card of glass that asks or says one thing, and holds the page until it's answered.

#include <QContextMenuEvent>
#include <QList>
#include <QMouseEvent>
#include <QPixmap>
#include <QPointer>
#include <QWheelEvent>
#include <QWidget>

class QVariantAnimation;

namespace lazycoder {

class GlassButton;
class DialogCard;

// The dialog covers `host` (normally your top-level window) with a dimmed scrim and a glass card.
//
//   <Dialog open onOpenChange title description actions dismissible />
//   dlg->setOpen(true) / openChangeRequested(bool) / setTitle / setDescription / setActions /
//   setDismissible
class GlassDialog : public QWidget {
  Q_OBJECT
public:
  explicit GlassDialog(QWidget *host);

  // title: what it asks or says, in a line. Names the dialog.
  void setTitle(const QString &title);
  QString title() const { return title_; }

  // description: more about it, under the title.
  void setDescription(const QString &description);

  // actions: the buttons along its bottom edge. The dialog takes ownership.
  // Two actions sit side by side; more than two stack.
  void setActions(const QList<GlassButton *> &actions);

  // Optional middle content (e.g. password fields), between the
  // description and the actions. The dialog takes ownership.
  void setContentWidget(QWidget *content);

  // Optional wider glass card for rich content (default 320 px glass).
  // Clamped to the host width so it never overflows the window.
  void setCardWidth(int width);

  // dismissible: whether Escape or a press outside closes it.
  // When it isn't, it's an alert dialog (an outside press just nudges the card).
  void setDismissible(bool dismissible) { dismissible_ = dismissible; }
  bool dismissible() const { return dismissible_; }

  // Controlled mode (React's `open` + `onOpenChange`): the dialog never closes itself,
  // it only emits openChangeRequested() and you call setOpen().
  // Uncontrolled (default): it closes itself too.
  void setControlled(bool controlled) { controlled_ = controlled; }

  bool isOpen() const { return open_; }

public slots:
  void setOpen(bool open);
  void open() { setOpen(true); }

signals:
  // onOpenChange: called as it asks to open or close (Escape, press outside).
  void openChangeRequested(bool open);
  // Emitted whenever the open state actually changes.
  void openChanged(bool open);

protected:
  void paintEvent(QPaintEvent *) override;
  void mousePressEvent(QMouseEvent *) override;
  // the dialog holds the page: swallow everything that isn't for the card
  void mouseReleaseEvent(QMouseEvent *e) override { e->accept(); }
  void mouseDoubleClickEvent(QMouseEvent *e) override { e->accept(); }
  void contextMenuEvent(QContextMenuEvent *e) override { e->accept(); }
  void wheelEvent(QWheelEvent *e) override { e->accept(); }
  void keyPressEvent(QKeyEvent *) override;
  bool focusNextPrevChild(bool next) override;
  bool eventFilter(QObject *obj, QEvent *ev) override;

private:
  void prepare();
  void beginAnimating();
  void endAnimating();
  void settle();
  void animateTo(qreal target);
  void requestClose();
  void nudge();
  void cycleFocus(bool forward);
  QRect glassRect() const;

  QWidget *host_ = nullptr;
  DialogCard *card_ = nullptr;
  QList<GlassButton *> actions_;

  QString title_;
  bool open_ = false;
  bool dismissible_ = true;
  bool controlled_ = false;
  bool dark_ = false;
  bool presented_ = false; // the overlay is on screen (opening, open or closing)

  // animation: while animating, the card is hidden and a snapshot of it is painted
  QVariantAnimation *anim_ = nullptr;
  QVariantAnimation *pulse_ = nullptr;
  QPixmap snapshot_;
  int cardWidth_ = 0;
  bool animating_ = false;
  qreal progress_ = 0;
  qreal pulseValue_ = 0;

  QPointer<QWidget> prevFocus_;
  QPointer<QWidget> lastFocus_;
};

} // namespace lazycoder
