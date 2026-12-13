#include "ui/vaultprompt.h"

#include "core/paths.h"
#include "core/theme.h"
#include "ui/glassbutton.h"
#include "ui/glasspaint.h"
#include "ui/widgets.h"

#include <QApplication>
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
#include <QPainter>
#include <QScreen>
#include <QVariantAnimation>
#include <QVBoxLayout>

namespace lazycoder {

VaultPromptPopup::VaultPromptPopup(bool create, bool mandatory, const QString &title,
                                   QWidget *parent)
    : QWidget(parent,
              Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint
                  | Qt::NoDropShadowWindowHint),
      create_(create),
      mandatory_(mandatory)
{
  setAttribute(Qt::WA_TranslucentBackground);
  setAttribute(Qt::WA_NoSystemBackground);
  setFocusPolicy(Qt::StrongFocus);
  setWindowTitle(title);
  setFixedSize(420, create ? 352 : 300);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(kMargin + 22, kMargin + 20, kMargin + 22, kMargin + 16);
  layout->setSpacing(8);

  auto *titleLabel = new QLabel(title, this);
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
      create
          ? QStringLiteral("Your API keys and website sign-in token will be encrypted with "
                           "this password in LazyCoder's own keychain — never stored in "
                           "plain text. LazyCoder needs the password to unlock your secrets "
                           "each time it starts, so the app stays locked until you set one. "
                           "There is no recovery if you forget it.")
          : QStringLiteral("Enter your master password to unlock your encrypted secrets "
                           "(API keys and sign-in token). LazyCoder stays locked until the "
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

  passwordEdit_ = new QLineEdit(this);
  passwordEdit_->setEchoMode(QLineEdit::Password);
  passwordEdit_->setPlaceholderText(QStringLiteral("Master password"));
  passwordEdit_->setFont(uiFont(12.5));
  layout->addWidget(passwordEdit_);
  if (create_) {
    confirmEdit_ = new QLineEdit(this);
    confirmEdit_->setEchoMode(QLineEdit::Password);
    confirmEdit_->setPlaceholderText(QStringLiteral("Confirm master password"));
    confirmEdit_->setFont(uiFont(12.5));
    layout->addWidget(confirmEdit_);
  }
  errorLabel_ = new QLabel(this);
  errorLabel_->setAutoFillBackground(false);
  errorLabel_->setFont(uiFont(10.5));
  errorLabel_->setWordWrap(true);
  errorLabel_->hide();
  {
    QPalette palette = errorLabel_->palette();
    palette.setColor(QPalette::WindowText, theme().danger);
    errorLabel_->setPalette(palette);
  }
  layout->addWidget(errorLabel_);

  auto *buttons = new QHBoxLayout;
  buttons->setContentsMargins(0, 6, 0, 0);
  buttons->setSpacing(8);
  buttons->addStretch(1);
  auto *cancelBtn = new GlassButton(QStringLiteral("Cancel"), this);
  auto *okBtn = new GlassButton(create ? QStringLiteral("Create keychain")
                                       : QStringLiteral("Unlock"),
                                this);
  buttons->addWidget(cancelBtn);
  buttons->addWidget(okBtn);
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
}

void VaultPromptPopup::openPopup()
{
  if (const QScreen *screen = QGuiApplication::primaryScreen()) {
    const QRect av = screen->availableGeometry();
    move(av.center() - rect().center());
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
  const qreal scale = 0.92 + 0.08 * progress_ + 0.035 * pulseValue_;
  p.translate(center);
  p.scale(scale, scale);
  p.translate(-center);
  const QRectF body(kMargin, kMargin, width() - 2 * kMargin, height() - 2 * kMargin);
  glass::paintGlass(p, body, 22, QPixmap(), QPointF(), theme().dark, 18);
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
  if (!preset) {
    preset = true;
    QString themeName = QStringLiteral("quantum-dark");
    QFile settingsFile(paths::settingsFile());
    if (settingsFile.open(QIODevice::ReadOnly)) {
      const QJsonObject raw = QJsonDocument::fromJson(settingsFile.readAll()).object();
      const QString saved = raw.value(QStringLiteral("theme")).toString();
      if (!saved.isEmpty())
        themeName = saved;
    }
    ThemeManager::instance().setTheme(themeName);
    applyApplicationPalette(ThemeManager::instance().theme());
  }

  VaultPromptPopup popup(create, mandatory, title);
  bool accepted = false;
  QString password;
  QObject::connect(&popup, &VaultPromptPopup::finished, &popup,
                   [&accepted, &password](bool ok, const QString &pw) {
                     accepted = ok;
                     password = pw;
                   });
  QEventLoop loop;
  QObject::connect(&popup, &VaultPromptPopup::closed, &loop, &QEventLoop::quit);
  QObject::connect(&popup, &QObject::destroyed, &loop, &QEventLoop::quit);
  popup.openPopup();
  loop.exec();
  if (accepted)
    *out = password;
  return accepted;
}

} // namespace lazycoder
