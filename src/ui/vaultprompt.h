#pragma once
// Master-password popup for the app keychain: a single always-on-top
// glass card floating over whatever is behind it (no host window, no
// scrim rectangle). While it is up the caller blocks in a nested loop;
// `mandatory` (startup gate) makes Escape/outside presses nudge instead
// of dismissing, so the app stays locked until a password is set/entered.

#include <QString>
#include <QWidget>

class QLabel;
class QLineEdit;
class QVariantAnimation;

namespace lazycoder {

class VaultPromptPopup : public QWidget {
  Q_OBJECT
public:
  VaultPromptPopup(bool create, bool mandatory, const QString &title, QWidget *parent = nullptr);
  void openPopup();

signals:
  void finished(bool accepted, const QString &password);
  void closed();

protected:
  void paintEvent(QPaintEvent *) override;
  void mousePressEvent(QMouseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void hideEvent(QHideEvent *event) override;

private:
  static constexpr int kMargin = 36; // transparent shadow margin around the card

  void tryAccept();
  void finish(bool accepted, const QString &password);
  void nudge();

  bool create_ = false;
  bool mandatory_ = false;
  bool closing_ = false;
  bool closedEmitted_ = false;
  bool errorShown_ = false;
  qreal progress_ = 0;
  qreal pulseValue_ = 0;
  QLineEdit *passwordEdit_ = nullptr;
  QLineEdit *confirmEdit_ = nullptr;
  QLabel *errorLabel_ = nullptr;
  QVariantAnimation *anim_ = nullptr;
  QVariantAnimation *pulse_ = nullptr;
};

// Modal prompt loop: shows the popup, blocks until answered, returns the
// entered password via *out on acceptance.
bool runVaultPrompt(bool create, bool mandatory, const QString &title, QString *out);

} // namespace lazycoder
