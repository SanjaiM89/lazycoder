#include "ui/vaultprompt.h"
#include "ui/glass_surfaces.h"

#include "core/paths.h"
#include "core/settings.h"
#include "core/theme.h"
#include "ui/authwindow.h"
#include "ui/glassbutton.h"
#include "ui/glasspaint.h"
#include "ui/widgets.h"

#include <QApplication>
#include <QDateTime>
#include <QEasingCurve>
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QDesktopServices>
#include <QPainter>
#include <QPushButton>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>
#include <QScreen>
#include <QVariantAnimation>
#include <QWindow>
#include <QVBoxLayout>

namespace lazycoder {

VaultPromptPopup::VaultPromptPopup(bool create, bool mandatory, const QString &title,
                                   QWidget *parent, bool showForgot,
                                   const QString &descriptionOverride,
                                   const QString &passwordPlaceholder, const QString &acceptLabel,
                                   const QString &initialError, bool verifying)
    : QWidget(parent,
              // Qt::Popup only when a parent widget is supplied (not used
              // today: parentless/dummy-parented popups get closed or
              // grab-lost by the compositor at the startup gate). Plain
              // Tool windows show reliably; the zero margin below keeps
              // the compositor shadow hugging the card edge.
              (parent ? Qt::Popup : Qt::Tool) | Qt::FramelessWindowHint
                  | Qt::WindowStaysOnTopHint | Qt::NoDropShadowWindowHint),
      create_(create),
      mandatory_(mandatory),
      verifyMode_(verifying)
{
  setAttribute(Qt::WA_TranslucentBackground);
  setAttribute(Qt::WA_NoSystemBackground);
  setFocusPolicy(Qt::StrongFocus);
  setWindowTitle(title);
  setFixedSize(420, create ? 312 : (verifying ? 272 : (showForgot ? 288 : 260)));
  {
    // Clip the surface shape to the card's rounded corners: without a
    // mask the compositor's shadow silhouette is the full rectangle, so
    // its square corners peek out beyond the card's rounded ones.
    QPainterPath clip;
    clip.addRoundedRect(QRectF(rect()), 22, 22);
    setMask(QRegion(clip.toFillPolygon().toPolygon()));
  }

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(kMargin + 22, kMargin + 20, kMargin + 22, kMargin + 16);
  layout->setSpacing(8);

  auto *titleLabel = new QLabel(title, this);
  titleLabel_ = titleLabel;
  titleLabel->setAutoFillBackground(false);
  titleLabel->setFont(uiFont(15, QFont::DemiBold));
  titleLabel->setAlignment(Qt::AlignCenter);
  {
    QPalette palette = titleLabel->palette();
    palette.setColor(QPalette::WindowText, theme().textPrimary);
    titleLabel->setPalette(palette);
  }
  layout->addWidget(titleLabel);

  auto *descLabel = new QLabel(
      !descriptionOverride.isEmpty()
          ? descriptionOverride
          : create
          ? QStringLiteral("Your API keys and website sign-in token will be encrypted with "
                           "this password in LazyCode's own keychain — never stored in "
                           "plain text. LazyCode needs the password to unlock your secrets "
                           "each time it starts, so the app stays locked until you set one. "
                           "There is no recovery if you forget it.")
          : QStringLiteral("Enter your master password to unlock your encrypted secrets "
                           "(API keys and sign-in token). LazyCode stays locked until the "
                           "correct password is entered."),
      this);
  descLabel->setAutoFillBackground(false);
  descLabel->setFont(uiFont(11));
  descLabel->setAlignment(Qt::AlignCenter);
  descLabel->setWordWrap(true);
  {
    QPalette palette = descLabel->palette();
    palette.setColor(QPalette::WindowText, theme().textSecondary);
    descLabel->setPalette(palette);
  }
  layout->addWidget(descLabel);
  descLabel_ = descLabel;

  passwordEdit_ = new QLineEdit(this);
  passwordEdit_->setEchoMode(QLineEdit::Password);
  passwordEdit_->setPlaceholderText(passwordPlaceholder);
  passwordEdit_->setFont(uiFont(13));
  layout->addWidget(passwordEdit_);
  passwordEdit_->setVisible(!verifying);
  confirmEdit_ = new QLineEdit(this);
  confirmEdit_->setEchoMode(QLineEdit::Password);
  confirmEdit_->setPlaceholderText(QStringLiteral("Confirm master password"));
  confirmEdit_->setFont(uiFont(13));
  layout->addWidget(confirmEdit_);
  confirmEdit_->setVisible(create_ && !verifying);
  errorLabel_ = new QLabel(this);
  errorLabel_->setAutoFillBackground(false);
  errorLabel_->setFont(uiFont(11));
  errorLabel_->setWordWrap(true);
  errorLabel_->hide();
  {
    QPalette palette = errorLabel_->palette();
    palette.setColor(QPalette::WindowText, theme().danger);
    errorLabel_->setPalette(palette);
  }
  layout->addWidget(errorLabel_);

  if (verifying) {
    verifyRow_ = new QWidget(this);
    auto *verifyLayout = new QHBoxLayout(verifyRow_);
    verifyLayout->setContentsMargins(0, 4, 0, 0);
    verifyLayout->setSpacing(10);
    spinner_ = new Spinner(Spinner::Size::Lg, verifyRow_);
    {
      QPalette palette = spinner_->palette();
      palette.setColor(QPalette::WindowText, theme().accent);
      spinner_->setPalette(palette);
    }
    verifyLayout->addWidget(spinner_);
    spinner_->start();
    verifyStatusLabel_ = new QLabel(
        QStringLiteral("Verifying your account in your browser…"), verifyRow_);
    verifyStatusLabel_->setAutoFillBackground(false);
    verifyStatusLabel_->setFont(uiFont(11));
    verifyStatusLabel_->setWordWrap(true);
    {
      QPalette palette = verifyStatusLabel_->palette();
      palette.setColor(QPalette::WindowText, theme().textSecondary);
      verifyStatusLabel_->setPalette(palette);
    }
    verifyLayout->addWidget(verifyStatusLabel_, 1);
    layout->addWidget(verifyRow_);
    auto *openSignIn = new QPushButton(QStringLiteral("Open sign-in page"), this);
    openSignIn->setFlat(true);
    openSignIn->setCursor(Qt::PointingHandCursor);
    openSignIn->setFont(uiFont(11));
    layout->addWidget(openSignIn, 0, Qt::AlignLeft);
    connect(openSignIn, &QPushButton::clicked, this, [this] { emit verifyRetryRequested(); });
  }

  if (showForgot && !verifying) {
    auto *forgot = new QPushButton(QStringLiteral("Forgot your master password?"), this);
    forgot->setFlat(true);
    forgot->setCursor(Qt::PointingHandCursor);
    forgot->setFont(uiFont(11));
    layout->addWidget(forgot, 0, Qt::AlignLeft);
    connect(forgot, &QPushButton::clicked, this, [this] { emit forgotRequested(); });
  }
  auto *buttons = new QHBoxLayout;
  buttons->setContentsMargins(0, 6, 0, 0);
  buttons->setSpacing(8);
  buttons->addStretch(1);
  auto *cancelBtn = new GlassButton(QStringLiteral("Cancel"), this);
  auto *okBtn = new GlassButton(
      !acceptLabel.isEmpty() ? acceptLabel
                             : (create ? QStringLiteral("Create keychain")
                                       : QStringLiteral("Unlock")),
      this);
  if (acceptLabel == QLatin1String("Erase keychain"))
    okBtn->setDestructive(true);
  buttons->addWidget(cancelBtn);
  buttons->addWidget(okBtn);
  okButton_ = okBtn;
  okBtn->setVisible(!verifying);
  layout->addLayout(buttons);

  connect(okBtn, &QAbstractButton::clicked, this, [this] { tryAccept(); });
  connect(cancelBtn, &QAbstractButton::clicked, this, [this] { finish(false, QString()); });
  connect(passwordEdit_, &QLineEdit::returnPressed, this, [this] { tryAccept(); });
  if (confirmEdit_)
    connect(confirmEdit_, &QLineEdit::returnPressed, this, [this] { tryAccept(); });

  anim_ = new QVariantAnimation(this);
  connect(anim_, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
    progress_ = v.toReal();
    update();
  });
  connect(anim_, &QVariantAnimation::finished, this, [this] {
    if (closing_)
      hide();
  });
  pulse_ = new QVariantAnimation(this);
  pulse_->setDuration(300);
  pulse_->setEasingCurve(QEasingCurve::InOutSine);
  pulse_->setKeyValueAt(0.0, 0.0);
  pulse_->setKeyValueAt(0.35, 1.0);
  pulse_->setKeyValueAt(1.0, 0.0);
  connect(pulse_, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
    pulseValue_ = v.toReal();
    update();
  });
  connect(pulse_, &QVariantAnimation::finished, this, [this] {
    pulseValue_ = 0;
    update();
  });

  if (!initialError.isEmpty()) {
    errorShown_ = true;
    errorLabel_->setText(initialError);
    errorLabel_->show();
    setFixedSize(width(), height() + 44);
  }
}

void VaultPromptPopup::dismissForForgot()
{
  finish(false, QString());
}

void VaultPromptPopup::enterResetMode(const QString &title, const QString &description,
                                      const QString &acceptLabel)
{
  verifyMode_ = false;
  create_ = true;
  if (titleLabel_)
    titleLabel_->setText(title);
  if (descLabel_)
    descLabel_->setText(description);
  if (verifyRow_)
    verifyRow_->hide();
  if (passwordEdit_) {
    passwordEdit_->setPlaceholderText(QStringLiteral("New master password"));
    passwordEdit_->clear();
    passwordEdit_->show();
  }
  if (confirmEdit_) {
    confirmEdit_->clear();
    confirmEdit_->show();
  }
  if (okButton_) {
    okButton_->setText(acceptLabel);
    okButton_->setDestructive(acceptLabel == QLatin1String("Erase and set new password"));
    okButton_->show();
  }
  if (errorLabel_)
    errorLabel_->hide();
  errorShown_ = false;
  setFixedSize(420, 312);
  if (passwordEdit_)
    passwordEdit_->setFocus();
}

void VaultPromptPopup::setVerifyStatus(const QString &text)
{
  if (verifyStatusLabel_)
    verifyStatusLabel_->setText(text);
}

void VaultPromptPopup::setVerifyError(const QString &text)
{
  if (!errorLabel_)
    return;
  errorLabel_->setText(text);
  if (!errorShown_) {
    errorShown_ = true;
    setFixedSize(width(), height() + 44);
  }
  errorLabel_->show();
}

void VaultPromptPopup::openPopup()
{
  if (const QScreen *screen = QGuiApplication::primaryScreen()) {
    const QRect av = screen->availableGeometry();
    QPoint target = av.center() - rect().center();
    // move() is parent-relative; the popup is parented (active window or
    // the 1x1 dummy at the origin), so convert screen coords accordingly.
    if (parentWidget()) target = parentWidget()->mapFromGlobal(target);
    move(target);
  }
  show();
  raise();
  setFocus();
  passwordEdit_->setFocus();
  QEasingCurve spring(QEasingCurve::OutBack);
  spring.setOvershoot(1.0);
  anim_->stop();
  anim_->setDuration(240);
  anim_->setEasingCurve(spring);
  anim_->setStartValue(0.0);
  anim_->setEndValue(1.0);
  progress_ = 0;
  anim_->start();
}

void VaultPromptPopup::paintEvent(QPaintEvent *)
{
  QPainter p(this);
  p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
  p.setOpacity(qBound(0.0, progress_ * 1.8, 1.0));
  const QPointF center = rect().center();
  const qreal scale = 0.92 + 0.08 * progress_ + 0.01 * pulseValue_;
  p.translate(center);
  p.scale(scale, scale);
  p.translate(-center);
  const QRectF body(kMargin, kMargin, width() - 2 * kMargin, height() - 2 * kMargin);
  // Near-opaque fill + small shadow: over arbitrary bright backgrounds the
  // default translucent glass washed out ("faded") and the wide layered
  // shadow read as a ghost duplicate card around it.
  if (!(backdrop::active() && backdrop::surface(this, p, body, 22, backdrop::Level::Popup)))
    glass::paintGlass(p, body, 22, QPixmap(), QPointF(), theme().dark, 0, 252);
}

void VaultPromptPopup::mousePressEvent(QMouseEvent *event)
{
  const QRectF body(kMargin, kMargin, width() - 2 * kMargin, height() - 2 * kMargin);
  if (!body.contains(event->position())) {
    if (mandatory_)
      nudge();
    else
      finish(false, QString());
    event->accept();
    return;
  }
  QWidget::mousePressEvent(event);
}

void VaultPromptPopup::keyPressEvent(QKeyEvent *event)
{
  if (event->key() == Qt::Key_Escape) {
    if (mandatory_)
      nudge();
    else
      finish(false, QString());
    event->accept();
    return;
  }
  QWidget::keyPressEvent(event);
}

void VaultPromptPopup::hideEvent(QHideEvent *event)
{
  if (qEnvironmentVariableIsSet("LAZYCODER_DEBUG"))
    qWarning() << "vaultprompt: hideEvent, closing_=" << closing_;
  QWidget::hideEvent(event);
  if (!closedEmitted_) {
    closedEmitted_ = true;
    emit closed();
  }
}

void VaultPromptPopup::tryAccept()
{
  const QString password = passwordEdit_->text();
  const auto fail = [this](const QString &msg) {
    errorLabel_->setText(msg);
    if (!errorShown_) {
      errorShown_ = true;
      // Grow the card for the error line instead of squeezing fields.
      setFixedSize(width(), height() + 44);
      if (const QScreen *screen = QGuiApplication::primaryScreen()) {
        const QRect av = screen->availableGeometry();
        move(av.center() - rect().center());
      }
    }
    errorLabel_->show();
  };
  if (create_) {
    if (password.size() < 8) {
      fail(QStringLiteral("Password must be at least 8 characters."));
      return;
    }
    if (confirmEdit_ && confirmEdit_->text() != password) {
      fail(QStringLiteral("Passwords do not match."));
      return;
    }
  } else if (password.isEmpty()) {
    fail(QStringLiteral("Enter your master password."));
    return;
  }
  finish(true, password);
}

void VaultPromptPopup::finish(bool accepted, const QString &password)
{
  if (closing_)
    return;
  closing_ = true;
  emit finished(accepted, password);
  anim_->stop();
  anim_->setDuration(130);
  anim_->setEasingCurve(QEasingCurve::InCubic);
  anim_->setStartValue(progress_);
  anim_->setEndValue(0.0);
  anim_->start();
}

void VaultPromptPopup::nudge()
{
  if (!pulse_ || pulse_->state() == QAbstractAnimation::Running)
    return;
  pulse_->start();
}

bool runVaultPrompt(bool create, bool mandatory, const QString &title, QString *out)
{
  // Theme the prompt from settings.json directly (the normal settings load
  // is what triggers this prompt, so it cannot be reused here).
  static bool preset = false;
  static QString presetEmail;
  if (!preset) {
    preset = true;
    QString themeName = QStringLiteral("charcoal-dark");
    QFile settingsFile(paths::settingsFile());
    if (settingsFile.open(QIODevice::ReadOnly)) {
      const QJsonObject raw = QJsonDocument::fromJson(settingsFile.readAll()).object();
      const QString saved = raw.value(QStringLiteral("theme")).toString();
      if (!saved.isEmpty())
        themeName = saved;
      presetEmail = raw.value(QStringLiteral("profileEmail")).toString().trimmed();
    }
    ThemeManager::instance().setTheme(themeName);
    applyApplicationPalette(ThemeManager::instance().theme());
  }

  const QString secretsFile = paths::secretsFile();
  const bool hasTokenReset = !create && SecretStore::vaultHasWebsiteTokenReset(secretsFile);

  bool accepted = false;
  QString password;
  // NOTE: Qt::Popup parenting was tried here (dummy toplevel parent) —
  // Wayland compositors position toplevels themselves and close/grab-
  // lose such popups at the startup gate, aborting the unlock. The
  // unparented Tool popup (ctor fallback) is the reliable shape; the
  // zero-margin card keeps the compositor shadow hugging the card edge.
  while (true) {
    bool forgotClicked = false;
    accepted = false;
    password.clear();
    {
      // The forgot link shows whenever this is an unlock prompt: with a
      // token linked it runs the lossless reset; without one (legacy
      // vault) the same link leads to the verified erase+recreate path.
      VaultPromptPopup popup(create, mandatory, title, nullptr, !create);
      QObject::connect(&popup, &VaultPromptPopup::finished, &popup,
                       [&accepted, &password](bool ok, const QString &pw) {
                         accepted = ok;
                         password = pw;
                       });
      QObject::connect(&popup, &VaultPromptPopup::forgotRequested, &popup, [&] {
        forgotClicked = true;
        popup.dismissForForgot();
      });
      QEventLoop loop;
      QObject::connect(&popup, &VaultPromptPopup::closed, &loop, &QEventLoop::quit);
      QObject::connect(&popup, &QObject::destroyed, &loop, &QEventLoop::quit);
      popup.openPopup();
      loop.exec();
    }
    if (forgotClicked) {
      // Browser sign-in verification (loopback callback, same flow as the
      // sign-in dialog): the popup shows a spinner while the user signs
      // in on the website, then morphs IN PLACE into new-password mode
      // once the token checks out. No separate confirmations anywhere.
      const bool linked = hasTokenReset;
      const QString nonce = QUuid::createUuid().toString(QUuid::WithoutBraces);
      QTcpServer server;
      const bool listening = server.listen(QHostAddress::LocalHost, 0);
      QUrl siteUrl(QStringLiteral("https://lazycode.lazyconverter.space/login"));
      if (listening) {
        const QString callback = QStringLiteral("http://127.0.0.1:%1/auth/callback?state=%2")
                                     .arg(server.serverPort())
                                     .arg(nonce);
        QUrlQuery siteQuery;
        siteQuery.addQueryItem(QStringLiteral("callback"), callback);
        siteUrl.setQuery(siteQuery);
      }
      QString verifiedToken;
      bool resetAccepted = false;
      QString newPassword;
      bool resetPhase = false;
      bool tokenUnlocks = false;
      {
        VaultPromptPopup verifyPopup(
            false, false, QStringLiteral("Reset master password"), nullptr, false,
            QStringLiteral("Sign in to your LazyCode account in the browser to verify it's "
                           "you. This window continues automatically when you finish "
                           "signing in."),
            QStringLiteral("Master password"), QString(), QString(), true);
        QObject::connect(&verifyPopup, &VaultPromptPopup::finished, &verifyPopup,
                         [&resetAccepted, &newPassword](bool ok, const QString &pw) {
                           resetAccepted = ok;
                           newPassword = pw;
                         });
        QObject::connect(&verifyPopup, &VaultPromptPopup::verifyRetryRequested, &verifyPopup,
                         [siteUrl] { QDesktopServices::openUrl(siteUrl); });
        if (listening) {
          QObject::connect(
              &server, &QTcpServer::newConnection, &verifyPopup,
              [&server, &verifyPopup, &verifiedToken, &resetPhase, &tokenUnlocks, nonce, linked,
               secretsFile] {
                while (server.hasPendingConnections()) {
                  QTcpSocket *socket = server.nextPendingConnection();
                  if (!socket)
                    break;
                  auto request = std::make_shared<QByteArray>();
                  auto handled = std::make_shared<bool>(false);
                  QObject::connect(
                      socket, &QTcpSocket::readyRead, &verifyPopup,
                      [socket, request, handled, &verifyPopup, &verifiedToken, &resetPhase,
                       &tokenUnlocks, nonce, linked, secretsFile] {
                        *request += socket->readAll();
                        if (*handled)
                          return;
                        if (!request->contains("\r\n\r\n") && request->size() < 16384)
                          return;
                        *handled = true;
                        const QString firstLine =
                            QString::fromLatin1(*request).section(QLatin1Char('\n'), 0, 0);
                        const QString target = firstLine.split(QLatin1Char(' ')).value(1);
                        const QUrl url(QStringLiteral("http://127.0.0.1") + target);
                        auto respond = [socket](const QByteArray &response) {
                          socket->write(response);
                          socket->flush();
                          socket->disconnectFromHost();
                          QObject::connect(socket, &QTcpSocket::disconnected, socket,
                                           &QObject::deleteLater);
                        };
                        QString token;
                        if (!parseLoopbackAuthCallback(url, nonce, &token)) {
                          respond("HTTP/1.1 404 Not Found\r\nConnection: close\r\n\r\n"
                                  "Waiting for sign-in…");
                          return;
                        }
                        respond("HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
                                "Connection: close\r\n\r\n"
                                "<html><body style=\"font-family:sans-serif;text-align:center;"
                                "margin-top:80px\"><h2>Signed in to LazyCode</h2>"
                                "<p>You can close this tab and return to the app.</p>"
                                "</body></html>");
                        QString email;
                        qint64 expiresAtSec = 0;
                        if (!decodeWebsiteTokenClaims(token, &email, &expiresAtSec)
                            || expiresAtSec <= QDateTime::currentSecsSinceEpoch()) {
                          verifyPopup.setVerifyError(
                              QStringLiteral("That sign-in token is invalid or expired — "
                                             "please try signing in again."));
                          return;
                        }
                        if (!email.isEmpty() && !presetEmail.isEmpty()
                            && email.compare(presetEmail, Qt::CaseInsensitive) != 0) {
                          verifyPopup.setVerifyError(
                              QStringLiteral("That account does not match this keychain's "
                                             "account."));
                          return;
                        }
                        verifiedToken = token;
                        resetPhase = true;
                        tokenUnlocks = linked && SecretStore::vaultTokenUnwrapWorks(
                                                     secretsFile, token);
                        verifyPopup.enterResetMode(
                            QStringLiteral("Set a new master password"),
                            tokenUnlocks
                                ? QStringLiteral("Account verified. Choose a new master "
                                                 "password — your stored secrets stay "
                                                 "encrypted and untouched.")
                                : QStringLiteral("Account verified. This keychain's stored "
                                                 "secrets cannot be carried over with a fresh "
                                                 "sign-in, so setting a new password will "
                                                 "erase them and start fresh."),
                            tokenUnlocks ? QStringLiteral("Set new password")
                                         : QStringLiteral("Erase and set new password"));
                      });
                }
              });
        }
        QEventLoop loop;
        QObject::connect(&verifyPopup, &VaultPromptPopup::closed, &loop, &QEventLoop::quit);
        QObject::connect(&verifyPopup, &QObject::destroyed, &loop, &QEventLoop::quit);
        verifyPopup.openPopup();
        if (!listening) {
          verifyPopup.setVerifyError(
              QStringLiteral("Could not open a local port for the sign-in callback on this "
                             "machine, so verification is unavailable right now."));
        } else {
          QTimer::singleShot(250, &verifyPopup,
                             [siteUrl] { QDesktopServices::openUrl(siteUrl); });
        }
        loop.exec();
      }
      if (resetPhase && resetAccepted) {
        if (tokenUnlocks
            && SecretStore::resetVaultPasswordWithWebsiteToken(secretsFile, verifiedToken,
                                                               newPassword)) {
          *out = newPassword;
          return true;
        }
        // Legacy vault (no token wrap), or the fresh sign-in token differs
        // from the linked one (token rotation): the verified account
        // still authorizes starting over — erase + recreate, then link
        // the fresh token so future resets work.
        SecretStore::eraseVault(secretsFile);
        if (!SecretStore::createVault(secretsFile, newPassword))
          return false;
        SecretStore::put(QStringLiteral("websiteToken"), verifiedToken, secretsFile);
        *out = newPassword;
        return true;
      }
      continue; // back to the unlock popup
    }
    break;
  }
  if (accepted)
    *out = password;
  return accepted;
}

} // namespace lazycoder
