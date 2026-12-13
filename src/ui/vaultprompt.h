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
class GlassButton;
class Spinner;
} // namespace lazycoder

namespace lazycoder {

class VaultPromptPopup : public QWidget {
  Q_OBJECT
public:
  VaultPromptPopup(bool create, bool mandatory, const QString &title, QWidget *parent = nullptr,
                   bool showForgot = false,
                   const QString &descriptionOverride = QString(),
                   const QString &passwordPlaceholder = QStringLiteral("Master password"),
                   const QString &acceptLabel = QString(), const QString &initialError = QString(),
                   bool verifying = false);
  void openPopup();
  // Close as if cancelled, for the forgot side flow in runVaultPrompt
  // (which reopens its own popup afterwards).
  void dismissForForgot();
  // Verify mode -> new-password mode, in the same popup (forgot flow):
  // spinner/status hide, password+confirm fields appear.
  void enterResetMode(const QString &title, const QString &description,
                      const QString &acceptLabel);
  void setVerifyStatus(const QString &text);
  void setVerifyError(const QString &text);

signals:
  void finished(bool accepted, const QString &password);
  void closed();
  void forgotRequested();
  void verifyRetryRequested();

protected:
  void paintEvent(QPaintEvent *) override;
  void mousePressEvent(QMouseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void hideEvent(QHideEvent *event) override;

private:
  // No transparent margin: window bounds == card bounds, so the
  // compositor's shadow/border at the surface bounds lands exactly on
  // the card edge instead of floating around it as a ghost rectangle.
  static constexpr int kMargin = 0;

  void tryAccept();
  void finish(bool accepted, const QString &password);
  void nudge();

  bool create_ = false;
  bool mandatory_ = false;
  bool verifyMode_ = false;
  bool closing_ = false;
  bool closedEmitted_ = false;
  bool errorShown_ = false;
  qreal progress_ = 0;
  qreal pulseValue_ = 0;
  QLabel *titleLabel_ = nullptr;
  QLabel *descLabel_ = nullptr;
  QLineEdit *passwordEdit_ = nullptr;
  QLineEdit *confirmEdit_ = nullptr;
  QLabel *errorLabel_ = nullptr;
  QWidget *verifyRow_ = nullptr;
  QLabel *verifyStatusLabel_ = nullptr;
  Spinner *spinner_ = nullptr;
  GlassButton *okButton_ = nullptr;
  QVariantAnimation *anim_ = nullptr;
  QVariantAnimation *pulse_ = nullptr;
};

// Modal prompt loop: shows the popup, blocks until answered, returns the
// entered password via *out on acceptance.
bool runVaultPrompt(bool create, bool mandatory, const QString &title, QString *out);

} // namespace lazycoder
