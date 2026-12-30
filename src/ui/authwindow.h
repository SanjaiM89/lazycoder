// Signed-out login window, ported from qoder-rebuild (LazyCode 0.6.3).
//
// Source evidence: qoder-rebuild/src/renderer/index.html lines 20-63 (the
// .auth-card markup and the #signin-notice dialog) and styles.css lines
// 440-514 (geometry, colours and transitions). The card is 690x446 on
// bg-container with a 12px radius and no border, 36/24/24/40 padding, a 38px
// mark, a 20/32 title, a 13/20 lede, a 28px primary pill with a 28px language
// pill, a 12px footer row (space-between) and a 352px art column.
//
// Behaviour: every user signs in with the LazyCode website account (token
// pasted back into the app) before the shell opens - there is no offline
// bypass. "Can't sign in? Send feedback" opens the notice fallback and
// "Network settings" opens the model form.
#pragma once

#include <QDialog>
#include <QString>
#include <QUrl>

class QVariantAnimation;

namespace lazycoder {

class AppSettings;

// Copy of the login card and its notice. The rebuild ships English only.
struct LoginLabels {
  QString title;
  QString lede;
  QString signIn;
  QString language;
  QString feedback;
  QString networkSettings;
  QString noticeTitle;
  QString noticeBodyOne;
  QString noticeBodyTwo;
  QString connectModel;
  QString signInWebsite;

  static LoginLabels forLanguage(const QString &code);
};

// Native model form used by the notice and by Settings -> Models.
bool promptForModel(QWidget *parent, AppSettings &settings, QString *apiKey);

// Website sign-in (lazycode.lazyconverter.space): opens the site in the
// browser, takes the access token the user pastes back, stores it in the
// secrets store and marks the settings signed in. Returns true on success.
bool promptForWebsiteToken(QWidget *parent, AppSettings &settings);

// Parses a loopback OAuth-style callback URL from the website sign-in:
// accepts token/access_token/auth_token/code query params and, when the
// URL carries a state that differs from expectedState, rejects it.
bool parseLoopbackAuthCallback(const QUrl &url, const QString &expectedState, QString *token);

// Email + expiry claims of a website JWT (for token verification flows
// such as the keychain password reset). False when not a decodable JWT.
bool decodeWebsiteTokenClaims(const QString &token, QString *email, qint64 *expiresAtSec);
// Decodes the display identity (Google name/email/profile picture) from a
// website ID token's claims. Display only - the token itself is already
// trusted as the user's own credential from the loopback/paste sign-in.
// Returns false when the token is not a JWT with a JSON payload.
bool decodeWebsiteTokenIdentity(const QString &token, QString *name, QString *email,
                                QString *photoUrl);

// Fills settings profile fields from the stored websiteToken claims.
// With overwrite=false only empty fields are filled (startup backfill for
// users signed in before identity capture); a fresh sign-in overwrites.
void applyWebsiteTokenIdentity(AppSettings &settings, bool overwrite);

// Proxy dialog kept from the vendor profile schema (Settings -> Network).

class AuthWindow : public QDialog {
  Q_OBJECT
public:
  explicit AuthWindow(AppSettings *settings, QWidget *parent = nullptr);

  void showNotice(bool visible);
  bool noticeVisible() const { return notice_; }
  bool skipped() const { return skipped_; }
  QRectF skipButtonRect() const { return skipRect(); }

protected:
  void paintEvent(QPaintEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void leaveEvent(QEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;

private:
  QRectF cardRect() const;
  QRectF logoRect() const;
  QRectF titleRect() const;
  QRectF ledeRect() const;
  QRectF signInRect() const;
  QRectF languageRect() const;
  QRectF feedbackRect() const;
  QRectF networkRect() const;
  QRectF artFrameRect() const;
  QRectF controlRect(int index) const; // 0 minimize, 1 close
  QRectF noticeRect() const;
  QRectF connectRect() const;
  QRectF offlineRect() const;
  QRectF skipRect() const;

  void signIn();
  void websiteSignIn();
  void openModelSettings();
  void showLanguageMenu();
  void animateHover(qreal target);

  AppSettings *settings_ = nullptr;
  bool notice_ = false;
  bool overSignIn_ = false;
  bool overConnect_ = false;
  bool overOffline_ = false;
  bool overSkip_ = false;
  bool skipped_ = false;
  bool overLanguage_ = false;
  QVariantAnimation *hover_ = nullptr;
  qreal hoverAmount_ = 0;
  QPixmap mark_;
  QPixmap artwork_;
};

} // namespace lazycoder
