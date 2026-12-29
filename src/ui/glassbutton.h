#pragma once
// Glisse-style Button for Qt 6: a glass pill with hover / press animation.

#include <QAbstractButton>

class QVariantAnimation;

namespace lazycoder {

class GlassButton : public QAbstractButton {
  Q_OBJECT
public:
  explicit GlassButton(const QString &text = QString(), QWidget *parent = nullptr);

  // destructive: red tint + red label
  void setDestructive(bool destructive);
  bool destructive() const { return destructive_; }
  // primary: accent-filled call to action (confirm / add)
  void setPrimary(bool primary);
  bool primary() const { return primary_; }

  QSize sizeHint() const override;
  QSize minimumSizeHint() const override { return sizeHint(); }

protected:
  void paintEvent(QPaintEvent *) override;
  void enterEvent(QEnterEvent *) override;
  void leaveEvent(QEvent *) override;
  void focusInEvent(QFocusEvent *) override;
  void focusOutEvent(QFocusEvent *) override;
  void keyPressEvent(QKeyEvent *) override;

private:
  void animateHover(qreal to);

  QVariantAnimation *hoverAnim_ = nullptr;
  qreal hover_ = 0;
  bool destructive_ = false;
  bool primary_ = false;
  bool keyboardFocus_ = false; // show the focus ring only for keyboard focus
};

} // namespace lazycoder
