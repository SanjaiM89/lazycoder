#include "authcli.h"

#include "core/logger.h"
#include "core/paths.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUuid>
#include <QUrlQuery>

namespace lazycoder {

bool parseLoopbackAuthCallbackCli(const QUrl &url, const QString &expectedState, QString *token)
{
  const QUrlQuery query(url);
  const QString state = query.queryItemValue(QStringLiteral("state"));
  if (!expectedState.isEmpty() && state != expectedState) return false;
  for (const char *key : {"token", "access_token", "auth_token", "code"}) {
    const QString value = query.queryItemValue(QLatin1String(key)).trimmed();
    if (!value.isEmpty()) {
      if (token) *token = value;
      return true;
    }
  }
  return false;
}

bool decodeWebsiteTokenIdentityCli(const QString &token, QString *name, QString *email,
                                   QString *photoUrl)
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

void applyWebsiteTokenIdentityCli(AppSettings &settings, bool overwrite)
{
  const QString token = SecretStore::get(QStringLiteral("websiteToken"), paths::secretsFile());
  if (token.isEmpty()) return;
  QString name, email, photoUrl;
  if (!decodeWebsiteTokenIdentityCli(token, &name, &email, &photoUrl)) return;
  if (!name.isEmpty() && (overwrite || settings.profileName.isEmpty())) settings.profileName = name;
  if (!email.isEmpty() && (overwrite || settings.profileEmail.isEmpty())) settings.profileEmail = email;
  if (!photoUrl.isEmpty() && (overwrite || settings.profilePhotoUrl.isEmpty())) {
    settings.profilePhotoUrl = photoUrl;
  }
}

QString websiteSignInUrl(int port, const QString &nonce)
{
  QUrl siteUrl(QStringLiteral("https://lazycoder.lazyconverter.space/login"));
  if (port > 0) {
    const QString callback =
        QStringLiteral("http://127.0.0.1:%1/auth/callback?state=%2").arg(port).arg(nonce);
    QUrlQuery siteQuery;
    siteQuery.addQueryItem(QStringLiteral("callback"), callback);
    siteUrl.setQuery(siteQuery);
  }
  return siteUrl.toString();
}

// ------------------------------------------------------------------ sign-in

WebsiteSignIn::WebsiteSignIn(QObject *parent) : QObject(parent)
{
  server_ = new QTcpServer(this);
  timeout_ = new QTimer(this);
  timeout_->setSingleShot(true);
  timeout_->setInterval(5 * 60 * 1000);
  connect(server_, &QTcpServer::newConnection, this, &WebsiteSignIn::handleConnection);
  connect(timeout_, &QTimer::timeout, this, [this] {
    cancel();
    emit failed(QStringLiteral("Sign-in timed out waiting for the browser callback. "
                               "Run /login to try again, or paste a token with /login paste."));
  });
}

WebsiteSignIn::~WebsiteSignIn() = default;

void WebsiteSignIn::start()
{
  cancel();
  nonce_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
  active_ = true;
  if (!server_->listen(QHostAddress::LocalHost, 0)) {
    active_ = false;
    url_ = QUrl(websiteSignInUrl(-1, nonce_));
    emit ready(url_);
    emit failed(QStringLiteral("Could not open a local sign-in port. Open the sign-in page and "
                               "paste the returned token with /login paste."));
    return;
  }
  url_ = QUrl(websiteSignInUrl(server_->serverPort(), nonce_));
  logInfo(QStringLiteral("sign-in loopback listening on 127.0.0.1:%1").arg(server_->serverPort()));
  timeout_->start();
  emit ready(url_);
}

void WebsiteSignIn::cancel()
{
  active_ = false;
  timeout_->stop();
  server_->close();
}

void WebsiteSignIn::handleConnection()
{
  while (server_->hasPendingConnections()) {
    QTcpSocket *socket = server_->nextPendingConnection();
    if (!socket) break;
    // Always reclaim the socket on drop, even if the client never finishes headers.
    connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
    auto request = std::make_shared<QByteArray>();
    auto handled = std::make_shared<bool>(false);
    connect(socket, &QTcpSocket::readyRead, this, [this, socket, request, handled] {
      *request += socket->readAll();
      if (*handled) return;
      if (!request->contains("\r\n\r\n") && request->size() < 16384) return;
      *handled = true;
      const QString firstLine = QString::fromLatin1(*request).section(QLatin1Char('\n'), 0, 0);
      const QStringList parts = firstLine.split(QLatin1Char(' '));
      const QString method = parts.value(0);
      const QString target = parts.value(1);
      const QUrl url(QStringLiteral("http://127.0.0.1") + target);
      const auto respond = [socket](const QByteArray &response) {
        socket->write(response);
        socket->flush();
        socket->disconnectFromHost();
      };
      QString token;
      if (method == QStringLiteral("GET") && url.path() == QStringLiteral("/auth/callback")
          && parseLoopbackAuthCallbackCli(url, nonce_, &token)) {
        logInfo(QStringLiteral("sign-in loopback: token received"));
        respond("HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
                "Connection: close\r\n\r\n"
                "<html><body style=\"font-family:sans-serif;"
                "text-align:center;margin-top:80px\">"
                "<h2>Signed in to LazyCoder</h2>"
                "<p>You can close this tab and return to the terminal.</p>"
                "</body></html>");
        cancel();
        emit succeeded(token);
      } else {
        respond("HTTP/1.1 404 Not Found\r\nConnection: close\r\n\r\nWaiting for sign-in…");
      }
    });
  }
}

} // namespace lazycoder
