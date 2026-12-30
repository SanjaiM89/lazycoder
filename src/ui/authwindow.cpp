#include "ui/authwindow.h"

#include "core/logger.h"
#include "core/paths.h"
#include "core/settings.h"
#include "core/theme.h"
#include "ui/glass_surfaces.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include "ui/glasscontextmenu.h"

#include <QComboBox>
#include <QDesktopServices>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDialogButtonBox>
#include <QUrl>
#include <QUrlQuery>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUuid>
#include <QIcon>
#include <QFontMetrics>
#include <QFormLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextOption>
#include <QVBoxLayout>
#include <QVariantAnimation>
#include <QWindow>

#include <memory>

namespace lazycoder {

namespace {

// styles.css: .auth-card { width: min(690px, ...); min-height: 446px;
// padding: 40px 24px 24px 36px; border-radius: 12px; border: 0; }
constexpr qreal kCardWidth = 690;
constexpr qreal kCardHeight = 446;
constexpr qreal kCardRadius = 12;
constexpr qreal kLeftPadding = 36;
constexpr qreal kRightPadding = 24;
constexpr qreal kTopPadding = 40;
constexpr qreal kBottomPadding = 24;
constexpr qreal kLogoSize = 38;
constexpr qreal kTitleHeight = 32;
constexpr qreal kLineHeight = 20;
constexpr qreal kArtWidth = 352;
constexpr qreal kArtInset = 16;
constexpr qreal kArtRadius = 8;
constexpr qreal kControlSize = 28;
constexpr qreal kControlInset = 4;
constexpr qreal kControlGap = 2;
constexpr qreal kButtonHeight = 28;
constexpr qreal kLinkHeight = 28;
constexpr qreal kFieldGap = 8;
constexpr qreal kLangGap = 6;
constexpr qreal kCaretSize = 12;

QColor mix(const QColor &a, const QColor &b, qreal amount)
{
  return QColor(int(a.red() + (b.red() - a.red()) * amount),
                int(a.green() + (b.green() - a.green()) * amount),
                int(a.blue() + (b.blue() - a.blue()) * amount),
                int(a.alpha() + (b.alpha() - a.alpha()) * amount));
}

QPixmap tinted(const QPixmap &source, const QColor &color)
{
  if (source.isNull()) return QPixmap();
  QPixmap out(source.size());
  out.setDevicePixelRatio(source.devicePixelRatio());
  out.fill(Qt::transparent);
  QPainter painter(&out);
  painter.drawPixmap(0, 0, source);
  painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
  painter.fillRect(out.rect(), color);
  painter.end();
  return out;
}

QPixmap coverPixmap(const QPixmap &source, const QSize &target, qreal ratio)
{
  if (source.isNull() || target.isEmpty()) return QPixmap();
  const QSize scaled = source.size().scaled(target * ratio, Qt::KeepAspectRatioByExpanding);
  QPixmap scaledPixmap = source.scaled(scaled, Qt::KeepAspectRatioByExpanding,
                                       Qt::SmoothTransformation);
  scaledPixmap.setDevicePixelRatio(ratio);
  const int x = (scaledPixmap.width() / ratio - target.width()) / 2;
  const int y = (scaledPixmap.height() / ratio - target.height()) / 2;
  return scaledPixmap.copy(int(x * ratio), int(y * ratio), int(target.width() * ratio),
                           int(target.height() * ratio));
}

// CSS line-height 20px: QTextDocument with a fixed line height.
qreal drawText(QPainter &painter, const QRectF &rect, const QString &text, const QFont &font,
               const QColor &color, qreal lineHeight = kLineHeight)
{
  QTextDocument doc;
  doc.setDocumentMargin(0);
  doc.setDefaultFont(font);
  QTextOption option;
  option.setWrapMode(QTextOption::WordWrap);
  doc.setDefaultTextOption(option);
  doc.setPlainText(text);
  QTextCursor cursor(&doc);
  cursor.select(QTextCursor::Document);
  QTextBlockFormat format;
  format.setLineHeight(lineHeight, QTextBlockFormat::FixedHeight);
  cursor.mergeBlockFormat(format);
  QTextCharFormat charFormat;
  charFormat.setForeground(color);
  cursor.mergeCharFormat(charFormat);
  doc.setTextWidth(rect.width());
  if (painter.isActive()) {
    painter.save();
    painter.translate(rect.topLeft());
    doc.drawContents(&painter);
    painter.restore();
  }
  return doc.size().height();
}

void applyDialogPalette(QDialog &dialog)
{
  const Theme &t = ThemeManager::instance().theme();
  QPalette palette = dialog.palette();
  palette.setColor(QPalette::Window, t.bgContainer);
  palette.setColor(QPalette::WindowText, t.textPrimary);
  palette.setColor(QPalette::Base, t.bgSubtle);
  palette.setColor(QPalette::Text, t.textPrimary);
  palette.setColor(QPalette::ButtonText, t.textPrimary);
  dialog.setPalette(palette);
}

QLabel *mutedCopy(const QString &text, QWidget *parent)
{
  auto *label = new QLabel(text, parent);
  label->setWordWrap(true);
  label->setFont(uiFont(12));
  QPalette palette = label->palette();
  palette.setColor(QPalette::WindowText, ThemeManager::instance().theme().textTertiary);
  label->setPalette(palette);
  return label;
}

} // namespace

// ------------------------------------------------------------------- labels
LoginLabels LoginLabels::forLanguage(const QString &)
{
  LoginLabels labels;
  labels.title = QStringLiteral("Welcome, my friend 👋🏻");
  labels.lede = QStringLiteral("Agentic Coding Platform for Everyone\nLazyCode is all you need.");
  labels.signIn = QStringLiteral("Sign in");
  labels.language = QStringLiteral("English");
  labels.feedback = QStringLiteral("Can’t sign in? Send feedback");
  labels.networkSettings = QStringLiteral("Network settings");
  labels.noticeTitle = QStringLiteral("Sign in to LazyCode");
  labels.noticeBodyOne = QStringLiteral(
      "Hosted LazyCode models need a website account. Open lazycode.lazyconverter.space, sign in "
      "(or create an account), then paste your access token into LazyCode via the Sign in button.");
  labels.noticeBodyTwo = QStringLiteral(
      "Your own engines keep working either way: OpenCode, Claude, Antigravity, or any "
      "OpenAI-compatible endpoint you connect yourself.");
  labels.connectModel = QStringLiteral("Connect a model");
  labels.signInWebsite = QStringLiteral("Sign in with website");
  return labels;
}

// --------------------------------------------------------------- model form
bool promptForModel(QWidget *parent, AppSettings &settings, QString *apiKey)
{
  QDialog dialog(parent);
  dialog.setWindowTitle(QStringLiteral("Sign in to LazyCode"));
  dialog.setModal(true);
  dialog.setMinimumWidth(460);
  applyDialogPalette(dialog);

  auto *layout = new QVBoxLayout(&dialog);
  layout->setContentsMargins(24, 22, 24, 18);
  layout->setSpacing(12);

  auto *title = new QLabel(QStringLiteral("Connect a model"), &dialog);
  title->setFont(uiFont(17, QFont::DemiBold));
  layout->addWidget(title);
  layout->addWidget(mutedCopy(
      QStringLiteral("LazyCode runs on the model endpoint you choose. Enter an "
                     "OpenAI-compatible or Anthropic endpoint to sign in."),
      &dialog));

  auto *form = new QFormLayout;
  form->setSpacing(8);
  form->setLabelAlignment(Qt::AlignLeft);
  auto *endpoint = new QLineEdit(settings.baseUrl, &dialog);
  endpoint->setPlaceholderText(QStringLiteral("https://chat.lazyconverter.space/v1"));
  auto *model = new QLineEdit(settings.model, &dialog);
  model->setPlaceholderText(QStringLiteral("gpt-4o-mini"));
  auto *key = new QLineEdit(apiKey ? *apiKey : QString(), &dialog);
  key->setEchoMode(QLineEdit::Password);
  key->setPlaceholderText(QStringLiteral("sk-..."));
  for (QLineEdit *field : {endpoint, model, key}) {
    field->setFont(uiFont(13));
    field->setMinimumHeight(30);
  }
  form->addRow(QStringLiteral("Endpoint"), endpoint);
  form->addRow(QStringLiteral("Model"), model);
  form->addRow(QStringLiteral("API key"), key);
  layout->addLayout(form);

  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
  auto *signIn = buttons->addButton(QStringLiteral("Sign in"), QDialogButtonBox::AcceptRole);
  signIn->setDefault(true);
  layout->addWidget(buttons);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  QObject::connect(signIn, &QPushButton::clicked, &dialog, [&] {
    if (endpoint->text().trimmed().isEmpty()) {
      endpoint->setFocus();
      return;
    }
    dialog.accept();
  });

  if (dialog.exec() != QDialog::Accepted) return false;
  settings.baseUrl = endpoint->text().trimmed();
  settings.model = model->text().trimmed();
  if (apiKey) *apiKey = key->text();
  return true;
}

bool parseLoopbackAuthCallback(const QUrl &url, const QString &expectedState, QString *token)
{
  const QUrlQuery query(url);
  const QString state = query.queryItemValue(QStringLiteral("state"));
  if (!expectedState.isEmpty() && !state.isEmpty() && state != expectedState) return false;
  for (const char *key : {"token", "access_token", "auth_token", "code"}) {
    const QString value = query.queryItemValue(QLatin1String(key)).trimmed();
    if (!value.isEmpty()) {
      if (token) *token = value;
      return true;
    }
  }
  return false;
}

bool decodeWebsiteTokenClaims(const QString &token, QString *email, qint64 *expiresAtSec)
{
  const QStringList parts = token.split(QLatin1Char('.'));
  if (parts.size() < 2) return false;
  QString encoded = parts.at(1);
  while (encoded.size() % 4 != 0) encoded += QLatin1Char('=');
  const QByteArray payload =
      QByteArray::fromBase64Encoding(encoded.toLatin1(), QByteArray::Base64UrlEncoding).decoded;
  if (payload.isEmpty()) return false;
  const QJsonObject claims = QJsonDocument::fromJson(payload).object();
  if (claims.isEmpty()) return false;
  if (email) *email = claims.value(QStringLiteral("email")).toString().trimmed();
  if (expiresAtSec) *expiresAtSec = qint64(claims.value(QStringLiteral("exp")).toDouble());
  return true;
}

bool decodeWebsiteTokenIdentity(const QString &token, QString *name, QString *email,
                                QString *photoUrl)
{
  const QStringList parts = token.split(QLatin1Char('.'));
  if (parts.size() < 2) return false;
  QString encoded = parts.at(1);
  while (encoded.size() % 4 != 0) encoded += QLatin1Char('='); // JWT segments are unpadded
  const QByteArray payload =
      QByteArray::fromBase64Encoding(encoded.toLatin1(), QByteArray::Base64UrlEncoding).decoded;
  if (payload.isEmpty()) return false;
  const QJsonObject claims = QJsonDocument::fromJson(payload).object();
  if (claims.isEmpty()) return false;
  QString decodedName = claims.value(QStringLiteral("name")).toString().trimmed();
  if (decodedName.isEmpty()) {
    const QString given = claims.value(QStringLiteral("given_name")).toString().trimmed();
    const QString family = claims.value(QStringLiteral("family_name")).toString().trimmed();
    decodedName = (given + QLatin1Char(' ') + family).trimmed();
  }
  if (name) *name = decodedName;
  if (email) *email = claims.value(QStringLiteral("email")).toString().trimmed();
  if (photoUrl) *photoUrl = claims.value(QStringLiteral("picture")).toString().trimmed();
  return true;
}

void applyWebsiteTokenIdentity(AppSettings &settings, bool overwrite)
{
  const QString token =
      SecretStore::get(QStringLiteral("websiteToken"), paths::secretsFile());
  if (token.isEmpty()) return;
  QString name, email, photoUrl;
  if (!decodeWebsiteTokenIdentity(token, &name, &email, &photoUrl)) return;
  if (!name.isEmpty() && (overwrite || settings.profileName.isEmpty()))
    settings.profileName = name;
  if (!email.isEmpty() && (overwrite || settings.profileEmail.isEmpty()))
    settings.profileEmail = email;
  if (!photoUrl.isEmpty() && (overwrite || settings.profilePhotoUrl.isEmpty()))
    settings.profilePhotoUrl = photoUrl;
}

bool promptForWebsiteToken(QWidget *parent, AppSettings &settings)
{
  // Already signed in (e.g. returning user, or the browser session is
  // still valid): never reopen the browser flow.
  if (settings.signedIn
      && !SecretStore::get(QStringLiteral("websiteToken"), paths::secretsFile()).isEmpty()) {
    applyWebsiteTokenIdentity(settings, false);
    return true;
  }
  QDialog dialog(parent);
  dialog.setWindowTitle(QStringLiteral("Sign in to LazyCode"));
  dialog.setModal(true);
  dialog.setMinimumWidth(480);
  applyDialogPalette(dialog);

  auto *layout = new QVBoxLayout(&dialog);
  layout->setContentsMargins(24, 22, 24, 18);
  layout->setSpacing(12);

  auto *title = new QLabel(QStringLiteral("Sign in with your LazyCode account"), &dialog);
  title->setFont(uiFont(17, QFont::DemiBold));
  layout->addWidget(title);
  layout->addWidget(mutedCopy(
      QStringLiteral("Your browser opens the LazyCode sign-in page. Sign in there and you will be "
                     "returned here automatically — no token to copy.\n"
                     "Hosted models unlock with sign-in; your own engines (OpenCode, Claude, "
                     "Antigravity, custom endpoints) keep working either way."),
      &dialog));

  // Loopback callback: the website redirects to 127.0.0.1:<port> with the
  // token after sign-in, so no manual copy/paste is needed.
  const QString nonce = QUuid::createUuid().toString(QUuid::WithoutBraces);
  QTcpServer server(&dialog);
  const bool listening = server.listen(QHostAddress::LocalHost, 0);
  QUrl siteUrl(QStringLiteral("https://lazycode.lazyconverter.space/login"));
  if (listening) {
    const QString callback = QStringLiteral("http://127.0.0.1:%1/auth/callback?state=%2")
                                 .arg(server.serverPort())
                                 .arg(nonce);
    // Only `callback` (state rides inside it): a top-level redirect_uri
    // pointing at 127.0.0.1 makes Firebase's auth handler reject the flow
    // ("The requested action is invalid") since localhost is not an
    // authorized redirect domain for the project.
    QUrlQuery siteQuery;
    siteQuery.addQueryItem(QStringLiteral("callback"), callback);
    siteUrl.setQuery(siteQuery);
  }

  auto *statusLabel = mutedCopy(
      listening ? QStringLiteral("Waiting for sign-in in your browser…")
                : QStringLiteral("Automatic sign-in unavailable (could not open a local port) — paste a token below."),
      &dialog);
  layout->addWidget(statusLabel);

  auto *openSite = new QPushButton(QStringLiteral("Open sign-in page"), &dialog);
  QObject::connect(openSite, &QPushButton::clicked, &dialog, [siteUrl] {
    QDesktopServices::openUrl(siteUrl);
  });
  layout->addWidget(openSite, 0, Qt::AlignLeft);

  QString capturedToken;
  if (listening) {
    logInfo(QStringLiteral("sign-in loopback listening on 127.0.0.1:%1")
                .arg(server.serverPort()));
    QObject::connect(&server, &QTcpServer::newConnection, &dialog,
                     [&server, &dialog, &capturedToken, nonce] {
                       while (server.hasPendingConnections()) {
                         QTcpSocket *socket = server.nextPendingConnection();
                         if (!socket) break;
                         // Buffer until the header block is complete: a
                         // request line split across packets must not be
                         // parsed (and 404'd) half-way, which would lose
                         // the callback and leave the dialog waiting.
                         auto request = std::make_shared<QByteArray>();
                         auto handled = std::make_shared<bool>(false);
                         QObject::connect(
                             socket, &QTcpSocket::readyRead, &dialog,
                             [socket, request, handled, &dialog, &capturedToken, nonce] {
                               *request += socket->readAll();
                               if (*handled) return;
                               if (!request->contains("\r\n\r\n") && request->size() < 16384) return;
                               *handled = true;
                               const QString firstLine =
                                   QString::fromLatin1(*request).section(QLatin1Char('\n'), 0, 0);
                               const QString target = firstLine.split(QLatin1Char(' ')).value(1);
                               const QUrl url(QStringLiteral("http://127.0.0.1") + target);
                               const QString replyPath = url.path().isEmpty()
                                                             ? QStringLiteral("(unknown path)")
                                                             : url.path();
                               auto respond = [socket](const QByteArray &response) {
                                 socket->write(response);
                                 socket->flush();
                                 socket->disconnectFromHost();
                                 QObject::connect(socket, &QTcpSocket::disconnected, socket,
                                                  &QObject::deleteLater);
                               };
                               QString token;
                               if (parseLoopbackAuthCallback(url, nonce, &token)) {
                                 logInfo(QStringLiteral("sign-in loopback: %1 token received")
                                             .arg(replyPath));
                                 respond("HTTP/1.1 200 OK\r\nContent-Type: text/html; "
                                         "charset=utf-8\r\nConnection: close\r\n\r\n"
                                         "<html><body style=\"font-family:sans-serif;"
                                         "text-align:center;margin-top:80px\">"
                                         "<h2>Signed in to LazyCode</h2>"
                                                 "<p>You can close this tab and return to the app.</p>"
                                         "</body></html>");
                                 capturedToken = token;
                                 QTimer::singleShot(50, &dialog, &QDialog::accept);
                               } else {
                                 logInfo(QStringLiteral("sign-in loopback: %1 (no token yet)")
                                             .arg(replyPath));
                                 respond("HTTP/1.1 404 Not Found\r\nConnection: close\r\n\r\n"
                                         "Waiting for sign-in…");
                               }
                             });
                       }
                     });
    auto *timeout = new QTimer(&dialog);
    timeout->setSingleShot(true);
    timeout->setInterval(5 * 60 * 1000);
    QObject::connect(timeout, &QTimer::timeout, &dialog, [&server, &dialog, statusLabel] {
      server.close();
      logWarn(QStringLiteral("sign-in loopback: timed out waiting for the website callback"));
      statusLabel->setText(
          QStringLiteral("Still waiting — the browser tab may be behind this window. "
                         "Finish Google sign-in there, or reopen the sign-in page / paste a token below."));
      dialog.raise();
      dialog.activateWindow();
    });
    timeout->start();
    QTimer::singleShot(0, &dialog, [siteUrl] { QDesktopServices::openUrl(siteUrl); });
  }

  layout->addWidget(mutedCopy(QStringLiteral("Or paste a token manually:"), &dialog));

  auto *token = new QLineEdit(&dialog);
  token->setEchoMode(QLineEdit::Password);
  token->setFont(uiFont(13));
  token->setMinimumHeight(30);
  token->setPlaceholderText(QStringLiteral("Paste your access token"));
  layout->addWidget(token);

  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
  auto *signIn = buttons->addButton(QStringLiteral("Sign in"), QDialogButtonBox::AcceptRole);
  signIn->setDefault(true);
  signIn->setEnabled(false);
  QObject::connect(token, &QLineEdit::textChanged, &dialog, [signIn, token] {
    signIn->setEnabled(!token->text().trimmed().isEmpty());
  });
  layout->addWidget(buttons);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  QObject::connect(signIn, &QPushButton::clicked, &dialog, [&] {
    if (token->text().trimmed().isEmpty()) {
      token->setFocus();
      return;
    }
    dialog.accept();
  });

  if (dialog.exec() != QDialog::Accepted) return false;
  const QString effectiveToken = capturedToken.isEmpty() ? token->text().trimmed() : capturedToken;
  if (effectiveToken.isEmpty()) return false;
  SecretStore::put(QStringLiteral("websiteToken"), effectiveToken, paths::secretsFile());
  // The caller owns persisting settings (AuthWindow saves on accept;
  // SettingsDialog applies its draft on Save).
  settings.signedIn = true;
  applyWebsiteTokenIdentity(settings, true);
  return true;
}

// --------------------------------------------------------------- auth window
AuthWindow::AuthWindow(AppSettings *settings, QWidget *parent)
    : QDialog(parent), settings_(settings)
{
  setWindowTitle(QStringLiteral("LazyCode"));
  setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
  setWindowIcon(QIcon(QStringLiteral(":/resources/app.png")));
  setMinimumSize(760, 560);
  resize(1360, 860);
  setMouseTracking(true);
  repaintOnThemeChange(this);

  if (settings_) {
    ThemeManager::instance().setTheme(settings_->theme);
    backdrop::setLook(settings_->backgroundBlur, settings_->backgroundDim);
    backdrop::load(settings_->customBackground);
    if (backdrop::active()) backdrop::setRoot(this);
    ThemeManager::instance().applyCustom(settings_->theme);
    applyApplicationPalette(ThemeManager::instance().theme());
  }

  mark_ = QPixmap(QStringLiteral(":/resources/mark.png"));
  artwork_ = QPixmap(QStringLiteral(":/resources/login-art.png"));

  hover_ = new QVariantAnimation(this);
  hover_->setDuration(150);
  hover_->setEasingCurve(QEasingCurve::OutCubic);
  connect(hover_, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
    hoverAmount_ = value.toReal();
    update();
  });
}

void AuthWindow::animateHover(qreal target)
{
  if (!uiAnimationsEnabled()) { hoverAmount_ = target; update(); return; }
  if (!uiAnimationsEnabled()) { hoverAmount_ = target; update(); return; }
  if (qFuzzyCompare(hoverAmount_ + 1.0, target + 1.0)) return;
  hover_->stop();
  hover_->setStartValue(hoverAmount_);
  hover_->setEndValue(target);
  hover_->start();
}

// ---- geometry
QRectF AuthWindow::cardRect() const
{
  return QRectF((width() - kCardWidth) / 2.0, (height() - kCardHeight) / 2.0, kCardWidth,
                kCardHeight);
}

QRectF AuthWindow::logoRect() const
{
  const QRectF card = cardRect();
  return QRectF(card.left() + kLeftPadding, card.top() + kTopPadding, kLogoSize, kLogoSize);
}

QRectF AuthWindow::titleRect() const
{
  const QRectF card = cardRect();
  return QRectF(card.left() + kLeftPadding, logoRect().bottom() + 16, kCardWidth - kLeftPadding -
                                                                       kRightPadding - kArtWidth,
                kTitleHeight);
}

QRectF AuthWindow::ledeRect() const
{
  const QRectF card = cardRect();
  const qreal width = qMin<qreal>(270, kCardWidth - kLeftPadding - kRightPadding - kArtWidth);
  return QRectF(card.left() + kLeftPadding, titleRect().bottom() + kFieldGap, width,
                kLineHeight * 2);
}

QRectF AuthWindow::signInRect() const
{
  const QRectF card = cardRect();
  const QRectF lang = languageRect();
  return QRectF(card.left() + kLeftPadding, lang.top(), lang.left() - kFieldGap - card.left() -
                                                             kLeftPadding, kButtonHeight);
}

QRectF AuthWindow::languageRect() const
{
  const QRectF card = cardRect();
  const qreal columnWidth = kCardWidth - kLeftPadding - kRightPadding - kArtWidth;
  const qreal right = card.left() + kLeftPadding + columnWidth;
  const qreal textWidth =
      QFontMetrics(uiFont(13, QFont::Medium)).horizontalAdvance(LoginLabels::forLanguage({}).language);
  const qreal pill = 8 + textWidth + kLangGap + kCaretSize + 8;
  // .auth-links sits 8px below the row and is 28px tall; the row is 28px tall.
  const qreal linksTop = card.bottom() - kBottomPadding - kLinkHeight;
  return QRectF(right - pill, linksTop - kFieldGap - kButtonHeight, pill, kButtonHeight);
}

QRectF AuthWindow::feedbackRect() const
{
  const QRectF card = cardRect();
  const QString text = LoginLabels::forLanguage({}).feedback;
  const qreal width = QFontMetrics(uiFont(12)).horizontalAdvance(text) + 2;
  return QRectF(card.left() + kLeftPadding, card.bottom() - kBottomPadding - kLinkHeight, width,
                kLinkHeight);
}

QRectF AuthWindow::networkRect() const
{
  const QRectF card = cardRect();
  const QString text = LoginLabels::forLanguage({}).networkSettings;
  const qreal width = QFontMetrics(uiFont(12, QFont::Medium)).horizontalAdvance(text) + 2;
  const qreal right = card.left() + kLeftPadding + (kCardWidth - kLeftPadding - kRightPadding -
                                                     kArtWidth);
  return QRectF(right - width, card.bottom() - kBottomPadding - kLinkHeight, width, kLinkHeight);
}

QRectF AuthWindow::artFrameRect() const
{
  const QRectF card = cardRect();
  return QRectF(card.right() - kArtWidth, card.top() + kArtInset, kArtWidth - kArtInset,
                card.height() - 2 * kArtInset);
}

QRectF AuthWindow::controlRect(int index) const
{
  const qreal right = width() - kControlInset;
  const qreal x = right - kControlSize - (1 - index) * (kControlSize + kControlGap);
  return QRectF(x, kControlInset, kControlSize, kControlSize);
}

QRectF AuthWindow::noticeRect() const
{
  const LoginLabels labels = LoginLabels::forLanguage({});
  const qreal dialogWidth = qMin<qreal>(480, width() - 48);
  const qreal inner = dialogWidth - 48;
  const qreal bodyOne = QFontMetricsF(uiFont(13)).boundingRect(
                            QRectF(0, 0, inner, 400), Qt::TextWordWrap, labels.noticeBodyOne)
                            .height();
  const qreal bodyTwo = QFontMetricsF(uiFont(13)).boundingRect(
                            QRectF(0, 0, inner, 400), Qt::TextWordWrap, labels.noticeBodyTwo)
                            .height();
  const qreal dialogHeight = 24 + 24 + 10 + bodyOne + 10 + bodyTwo + 10 + 18 + 30 + 20;
  return QRectF((width() - dialogWidth) / 2.0, (height() - dialogHeight) / 2.0, dialogWidth,
                dialogHeight);
}

QRectF AuthWindow::connectRect() const
{
  const QRectF dialog = noticeRect();
  const QString text = LoginLabels::forLanguage({}).connectModel;
  const qreal width = QFontMetrics(uiFont(13, QFont::Medium)).horizontalAdvance(text) + 26;
  return QRectF(dialog.right() - 24 - width, dialog.bottom() - 20 - 30, width, 30);
}

QRectF AuthWindow::offlineRect() const
{
  const QRectF connect = connectRect();
  const QString text = LoginLabels::forLanguage({}).signInWebsite;
  const qreal width = QFontMetrics(uiFont(13, QFont::Medium)).horizontalAdvance(text) + 26;
  return QRectF(connect.left() - 8 - width, connect.top(), width, 30);
}

QRectF AuthWindow::skipRect() const
{
  const QRectF card = cardRect();
  const QRectF lede = ledeRect();
  const QString text = QStringLiteral("Skip for now — continue without an account");
  const qreal width = QFontMetrics(uiFont(12, QFont::Medium)).horizontalAdvance(text) + 2;
  return QRectF(card.left() + kLeftPadding, lede.bottom() + 18, width, kLinkHeight);
}

// ---- painting
void AuthWindow::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setRenderHint(QPainter::TextAntialiasing, true);
  const Theme &t = theme();
  const LoginLabels labels = LoginLabels::forLanguage({});

  // .onboarding { background: var(--bg-base); } — the rebuild paints bg-layout
  // under the card in its window.
  const bool glass = backdrop::active();
  if (glass) backdrop::paintWindow(this, painter);
  if (!glass) painter.fillRect(rect(), t.bgLayout);
  const QRectF card = cardRect();
  if (!glass || !backdrop::surface(this, painter, card, kCardRadius, backdrop::Level::Popup)) {
    painter.setPen(Qt::NoPen);
    painter.setBrush(t.bgContainer);
    painter.drawRoundedRect(card, kCardRadius, kCardRadius);
  }

  // .auth-logo: 38px mark, re-tinted to the text colour.
  if (!mark_.isNull()) {
    painter.drawPixmap(logoRect().toRect(), tinted(mark_, t.textPrimary));
  }

  painter.setFont(uiFont(20, QFont::Medium));
  painter.setPen(t.textPrimary);
  painter.drawText(titleRect(), Qt::AlignLeft | Qt::AlignVCenter, labels.title);

  drawText(painter, ledeRect(), labels.lede, uiFont(13), t.textTertiary);

  // Optional sign-in: the app and the embedded IDE work signed out; a website
  // account can be added at any time from the account button/menu.
  const QRectF skip = skipRect();
  painter.setFont(uiFont(12, QFont::Medium));
  painter.setPen(overSkip_ ? t.textPrimary : t.textSecondary);
  painter.drawText(skip, Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("Skip for now — continue without an account"));

  // .btn.auth-signin — 28px pill, radius 16, primary fill.
  const QRectF signIn = signInRect();
  painter.setPen(Qt::NoPen);
  painter.setBrush(mix(t.primary, t.primaryHover, hoverAmount_));
  painter.drawRoundedRect(signIn, 16, 16);
  painter.setFont(uiFont(13, QFont::Medium));
  painter.setPen(t.primaryFg);
  painter.drawText(signIn, Qt::AlignCenter, labels.signIn);

  // .auth-lang — 28px pill with a 1px border and a 12px caret.
  const QRectF lang = languageRect();
  if (!glass || !backdrop::surface(this, painter, lang, 16, backdrop::Level::Control)) {
    painter.setPen(QPen(t.border, 1));
    painter.setBrush(t.bgContainer);
    painter.drawRoundedRect(lang.adjusted(0.5, 0.5, -0.5, -0.5), 16, 16);
  }
  painter.setFont(uiFont(13, QFont::Medium));
  painter.setPen(t.textPrimary);
  const QRectF langText(lang.left() + 8, lang.top(), lang.width() - 8 - 8 - kLangGap - kCaretSize,
                        lang.height());
  painter.drawText(langText, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("EN"));
  paintIcon(painter, QStringLiteral("chevron-down"),
            QRectF(lang.right() - 8 - kCaretSize, lang.center().y() - kCaretSize / 2, kCaretSize,
                   kCaretSize),
            t.textSecondary, 1.5);

  // .auth-links — space-between row of two 12px links; step down a point
  // when the localized labels would otherwise collide in the narrow column.
  const QRectF feedback = feedbackRect();
  const QRectF network = networkRect();
  const qreal columnWidth = kCardWidth - kLeftPadding - kRightPadding - kArtWidth;
  QFont feedbackFont = uiFont(12);
  QFont networkFont = uiFont(12, QFont::Medium);
  if (QFontMetrics(feedbackFont).horizontalAdvance(labels.feedback)
          + QFontMetrics(networkFont).horizontalAdvance(labels.networkSettings) > columnWidth) {
    feedbackFont = uiFont(11);
    networkFont = uiFont(11, QFont::Medium);
  }
  painter.setFont(feedbackFont);
  painter.setPen(t.textSecondary);
  painter.drawText(feedback, Qt::AlignLeft | Qt::AlignVCenter, labels.feedback);
  painter.setFont(networkFont);
  painter.drawText(network, Qt::AlignRight | Qt::AlignVCenter, labels.networkSettings);

  // .auth-art-frame — 8px radius, fill-secondary, poster with object-fit cover.
  const QRectF frame = artFrameRect();
  QPainterPath clip;
  clip.addRoundedRect(frame, kArtRadius, kArtRadius);
  painter.save();
  painter.setClipPath(clip);
  painter.fillRect(frame, t.fillSecondary);
  if (!artwork_.isNull()) {
    const qreal ratio = devicePixelRatioF();
    const QPixmap cover = coverPixmap(artwork_, frame.size().toSize(), ratio);
    if (!cover.isNull()) {
      painter.drawPixmap(frame.topLeft(), cover);
    }
  }
  painter.restore();

  // .onboarding-controls — two 28px buttons at top: 4px right, 2px gap.
  for (int index = 0; index < 2; ++index) {
    const QRectF bounds = controlRect(index);
    paintIcon(painter, index == 0 ? QStringLiteral("window-minimize")
                                  : QStringLiteral("window-close"),
              bounds.adjusted(8, 8, -8, -8), t.textPrimary, 1.4);
  }

  if (!notice_) return;

  // .signin-notice — scrim #0f11104d over the whole window.
  painter.fillRect(rect(), QColor(15, 17, 16, 77));
  const QRectF dialog = noticeRect();
  // box-shadow: var(--shadow-lg).
  for (int step = 8; step >= 1; --step) {
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(16, 19, 17, 4));
    painter.drawRoundedRect(dialog.adjusted(-step, -step + 3, step, step + 3), kCardRadius + step,
                            kCardRadius + step);
  }
  if (!glass || !backdrop::surface(this, painter, dialog, kCardRadius, backdrop::Level::Popup)) {
    painter.setPen(QPen(t.borderTertiary, 1));
    painter.setBrush(t.bgContainer);
    painter.drawRoundedRect(dialog.adjusted(0.5, 0.5, -0.5, -0.5), kCardRadius, kCardRadius);
  }

  const qreal inner = dialog.width() - 48;
  qreal y = dialog.top() + 24;
  painter.setFont(uiFont(16, QFont::DemiBold));
  painter.setPen(t.textPrimary);
  painter.drawText(QRectF(dialog.left() + 24, y, inner, 24), Qt::AlignLeft | Qt::AlignVCenter,
                   labels.noticeTitle);
  y += 24 + 10;
  const qreal bodyOne = drawText(painter, QRectF(dialog.left() + 24, y, inner, 200),
                                 labels.noticeBodyOne, uiFont(13), t.textSecondary);
  y += bodyOne + 10;
  const qreal bodyTwo = drawText(painter, QRectF(dialog.left() + 24, y, inner, 200),
                                 labels.noticeBodyTwo, uiFont(13), t.textSecondary);
  y += bodyTwo;

  // .signin-actions .btn { height: 30px; font-size: 12.5px; }
  const QRectF connect = connectRect();
  painter.setPen(Qt::NoPen);
  painter.setBrush(t.primary);
  painter.drawRoundedRect(connect, 8, 8);
  painter.setFont(uiFont(13, QFont::Medium));
  painter.setPen(t.primaryFg);
  painter.drawText(connect, Qt::AlignCenter, labels.connectModel);

  const QRectF offline = offlineRect();
  if (overOffline_) {
    if (!glass || !backdrop::surface(this, painter, offline, 8, backdrop::Level::Control)) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.bgHover);
      painter.drawRoundedRect(offline, 8, 8);
    }
  }
  painter.setFont(uiFont(13, QFont::Medium));
  painter.setPen(overOffline_ ? t.textPrimary : t.textSecondary);
  painter.drawText(offline, Qt::AlignCenter, labels.signInWebsite);
}

// ---- input
void AuthWindow::mouseMoveEvent(QMouseEvent *event)
{
  const QPointF position = event->position();
  const bool signIn = signInRect().contains(position);
  if (signIn != overSignIn_) {
    overSignIn_ = signIn;
    animateHover(signIn ? 1.0 : 0.0);
  }
  overLanguage_ = languageRect().contains(position);
  const bool connect = notice_ && connectRect().contains(position);
  const bool offline = notice_ && offlineRect().contains(position);
  const bool skip = !notice_ && skipRect().contains(position);
  if (connect != overConnect_ || offline != overOffline_ || skip != overSkip_) {
    overConnect_ = connect;
    overOffline_ = offline;
    overSkip_ = skip;
    update();
  }
  setCursor((signIn || overLanguage_ || connect || offline || skip) ? Qt::PointingHandCursor
                                                                    : Qt::ArrowCursor);
  QDialog::mouseMoveEvent(event);
}

void AuthWindow::leaveEvent(QEvent *event)
{
  overSignIn_ = false;
  overLanguage_ = false;
  overConnect_ = false;
  overOffline_ = false;
  overSkip_ = false;
  animateHover(0);
  QDialog::leaveEvent(event);
}

void AuthWindow::mousePressEvent(QMouseEvent *event)
{
  if (event->button() != Qt::LeftButton) {
    QDialog::mousePressEvent(event);
    return;
  }
  const QPointF position = event->position();

  if (notice_) {
    if (connectRect().contains(position)) {
      openModelSettings();
      return;
    }
    if (offlineRect().contains(position)) {
      websiteSignIn();
      return;
    }
    // #signin-notice click on the scrim closes the dialog.
    if (!noticeRect().contains(position)) showNotice(false);
    return;
  }

  if (controlRect(0).contains(position)) {
    showMinimized();
    return;
  }
  if (controlRect(1).contains(position)) {
    close();
    return;
  }
  if (skipRect().contains(position)) {
    skipped_ = true;
    accept();
    return;
  }
  if (signInRect().contains(position)) {
    signIn();
    return;
  }
  if (languageRect().contains(position)) {
    showLanguageMenu();
    return;
  }
  if (feedbackRect().contains(position)) {
    // #ob-feedback opens the same notice as #ob-signin.
    showNotice(true);
    return;
  }
  if (networkRect().contains(position)) {
    // #ob-network -> openAppSettings('models').
    openModelSettings();
    return;
  }
  if (position.y() < metrics::titlebarHeight) {
    if (windowHandle()) windowHandle()->startSystemMove();
  }
  QDialog::mousePressEvent(event);
}

void AuthWindow::keyPressEvent(QKeyEvent *event)
{
  if (event->key() == Qt::Key_Escape && notice_) {
    showNotice(false);
    return;
  }
  QDialog::keyPressEvent(event);
}

// ---- behaviour
void AuthWindow::showNotice(bool visible)
{
  notice_ = visible;
  overConnect_ = false;
  overOffline_ = false;
  setCursor(Qt::ArrowCursor);
  update();
}

void AuthWindow::signIn()
{
  if (!settings_) return;
  websiteSignIn();
}

void AuthWindow::websiteSignIn()
{
  if (!settings_) return;
  showNotice(false);
  if (promptForWebsiteToken(this, *settings_)) {
    settings_->save(paths::settingsFile());
    accept();
  }
}

void AuthWindow::openModelSettings()
{
  if (!settings_) return;
  showNotice(false);
  QString key = SecretStore::get(QStringLiteral("apiKey"), paths::secretsFile());
  if (!promptForModel(this, *settings_, &key)) return;
  if (!key.isEmpty()) SecretStore::put(QStringLiteral("apiKey"), key, paths::secretsFile());
  settings_->save(paths::settingsFile());
  // Connecting a model endpoint is not a sign-in: every user signs in with
  // the LazyCode website account before entering the shell.
}



void AuthWindow::showLanguageMenu()
{
  QVector<GlassMenuItem> items;
  GlassMenuItem english;
  english.label = QStringLiteral("English");
  english.shortcut = QStringLiteral("\u2713");
  english.disabled = true;
  GlassMenuItem note;
  note.label = QStringLiteral("More languages are not part of this build");
  note.disabled = true;
  items << english << GlassMenuItem::separator() << note;
  showGlassMenu(this, items, languageRect().bottomLeft().toPoint() + QPoint(0, 6),
                QStringLiteral("Language"));
}

} // namespace lazycoder
