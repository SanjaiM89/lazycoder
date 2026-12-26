#include "agent/mcpauth.h"

#include "core/logger.h"
#include "core/paths.h"
#include "core/settings.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrlQuery>

namespace lazycoder {

namespace {

constexpr const char *kMcpSecretsKey = "mcpSecrets";

QString base64Url(const QByteArray &input)
{
  QString out = QString::fromLatin1(input.toBase64(QByteArray::Base64UrlEncoding
                                                   | QByteArray::OmitTrailingEquals));
  return out;
}

QByteArray base64UrlDecode(const QString &input)
{
  QByteArray data = input.toLatin1();
  data.replace('-', '+');
  data.replace('_', '/');
  while (data.size() % 4 != 0) data.append('=');
  return QByteArray::fromBase64(data);
}

QString randomToken(int bytes = 32)
{
  QByteArray data(bytes, Qt::Uninitialized);
  for (int i = 0; i < bytes; ++i)
    data[i] = static_cast<char>(QRandomGenerator::system()->bounded(256));
  return base64Url(data);
}

bool loopbackHost(const QUrl &url)
{
  const QString host = url.host().toLower();
  return host == QStringLiteral("localhost") || host == QStringLiteral("127.0.0.1")
      || host == QStringLiteral("::1") || host.startsWith(QStringLiteral("127."));
}

bool acceptableEndpoint(const QUrl &url)
{
  if (!url.isValid() || url.host().isEmpty()) return false;
  const QString scheme = url.scheme().toLower();
  if (scheme == QStringLiteral("https")) return true;
  return scheme == QStringLiteral("http") && loopbackHost(url);
}

QJsonObject parseJsonObject(const QByteArray &body, QString *error = nullptr)
{
  QJsonParseError parseError;
  const QJsonDocument doc = QJsonDocument::fromJson(body, &parseError);
  if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
    if (error) {
      *error = parseError.error != QJsonParseError::NoError
          ? parseError.errorString()
          : QStringLiteral("expected a JSON object");
    }
    return {};
  }
  return doc.object();
}

QString responseError(const QByteArray &body, int status)
{
  QString detail;
  const QJsonObject obj = parseJsonObject(body);
  if (!obj.isEmpty()) {
    detail = obj.value(QStringLiteral("error_description")).toString();
    if (detail.isEmpty()) detail = obj.value(QStringLiteral("error")).toString();
    if (detail.isEmpty()) detail = obj.value(QStringLiteral("message")).toString();
  }
  if (detail.isEmpty()) detail = QString::fromUtf8(body).trimmed().left(200);
  if (detail.isEmpty()) return QStringLiteral("HTTP %1").arg(status);
  return QStringLiteral("HTTP %1: %2").arg(status).arg(detail);
}

QString originOf(const QUrl &url)
{
  QString out = url.scheme().toLower() + QStringLiteral("://") + url.host().toLower();
  const int defaultPort = url.scheme().toLower() == QStringLiteral("https") ? 443 : 80;
  if (url.port() > 0 && url.port() != defaultPort)
    out += QLatin1Char(':') + QString::number(url.port());
  return out;
}

QString cleanedPath(const QUrl &url)
{
  QString path = url.path();
  while (path.size() > 1 && path.endsWith(QLatin1Char('/'))) path.chop(1);
  if (path == QStringLiteral("/")) path.clear();
  return path;
}

bool sensitiveHeaderName(const QString &name)
{
  const QString lower = name.trimmed().toLower();
  if (lower == QStringLiteral("authorization") || lower == QStringLiteral("proxy-authorization")
      || lower == QStringLiteral("x-api-key") || lower == QStringLiteral("api-key")) {
    return true;
  }
  return lower.contains(QStringLiteral("token")) || lower.contains(QStringLiteral("secret"))
      || lower.contains(QStringLiteral("password")) || lower.contains(QStringLiteral("apikey"))
      || lower.contains(QStringLiteral("api-key")) || lower.contains(QStringLiteral("credential"));
}

QString jsonString(const QJsonObject &object, const char *key)
{
  const QJsonValue value = object.value(QLatin1String(key));
  return value.isString() ? value.toString() : QString();
}

bool validateJwtClaims(const QString &jwt, const QString &expectedAudience,
                       const QString &expectedIssuer, bool requireAudience, QString *error)
{
  if (jwt.isEmpty()) return true;
  const QStringList parts = jwt.split(QLatin1Char('.'));
  if (parts.size() != 3) return true; // opaque token
  const QJsonObject payload = parseJsonObject(base64UrlDecode(parts.at(1)));
  if (payload.isEmpty()) return true;
  if (payload.contains(QStringLiteral("iss")) && !expectedIssuer.isEmpty()) {
    const QString iss = payload.value(QStringLiteral("iss")).toString();
    if (normalizeResourceUrl(iss) != normalizeResourceUrl(expectedIssuer)) {
      if (error) *error = QStringLiteral("token issuer does not match authorization server");
      return false;
    }
  }
  if (payload.contains(QStringLiteral("aud")) && !expectedAudience.isEmpty()) {
    const QJsonValue aud = payload.value(QStringLiteral("aud"));
    QStringList audiences;
    if (aud.isString()) audiences << aud.toString();
    else if (aud.isArray()) {
      for (const QJsonValue &v : aud.toArray())
        if (v.isString()) audiences << v.toString();
    }
    bool match = false;
    for (const QString &entry : audiences) {
      if (normalizeResourceUrl(entry) == normalizeResourceUrl(expectedAudience)) match = true;
    }
    if (!match) {
      if (error) *error = QStringLiteral("token audience does not match this MCP server");
      return false;
    }
  } else if (requireAudience && !payload.contains(QStringLiteral("aud"))) {
    // Not every access token is a JWT with an audience; only enforce when present.
  }
  return true;
}

} // namespace

bool McpOAuthTokens::expired(qint64 nowMs) const
{
  if (expiresAtMs <= 0) return false;
  const qint64 now = nowMs > 0 ? nowMs : QDateTime::currentMSecsSinceEpoch();
  return now >= expiresAtMs;
}

QUrl parseResourceMetadataUrlFromHeader(const QString &wwwAuthenticate)
{
  static const QRegularExpression quoted(
      QStringLiteral("resource_metadata\\s*=\\s*\"([^\"]+)\""),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression bare(
      QStringLiteral("resource_metadata\\s*=\\s*([^,\\s]+)"),
      QRegularExpression::CaseInsensitiveOption);
  QRegularExpressionMatch match = quoted.match(wwwAuthenticate);
  if (!match.hasMatch()) match = bare.match(wwwAuthenticate);
  if (!match.hasMatch()) return {};
  QUrl url(match.captured(1).trimmed());
  if (!url.isValid() || url.host().isEmpty()) return {};
  const QString scheme = url.scheme().toLower();
  if (scheme != QStringLiteral("https")
      && !(scheme == QStringLiteral("http") && loopbackHost(url))) return {};
  return url;
}

QString normalizeResourceUrl(const QString &url)
{
  const QString trimmed = url.trimmed();
  if (trimmed.isEmpty()) return {};
  QUrl parsed(trimmed, QUrl::StrictMode);
  if (!parsed.isValid() || parsed.scheme().isEmpty() || parsed.host().isEmpty())
    return trimmed;
  parsed.setScheme(parsed.scheme().toLower());
  parsed.setHost(parsed.host().toLower());
  parsed.setUserInfo(QString());
  parsed.setFragment(QString());
  const QString scheme = parsed.scheme();
  if ((scheme == QStringLiteral("http") && parsed.port() == 80)
      || (scheme == QStringLiteral("https") && parsed.port() == 443)) {
    parsed.setPort(-1);
  }
  QString path = parsed.path();
  while (path.size() > 1 && path.endsWith(QLatin1Char('/'))) path.chop(1);
  if (path == QStringLiteral("/")) path.clear();
  parsed.setPath(path);
  return parsed.toString(QUrl::FullyEncoded);
}

McpOAuthStore::McpOAuthStore(const QString &secretsFile)
    : secretsFile_(secretsFile.isEmpty() ? paths::secretsFile() : secretsFile)
{
}

namespace {

QJsonObject loadMcpSecrets(const QString &file)
{
  return SecretStore::load(file).value(QLatin1String(kMcpSecretsKey)).toObject();
}

bool saveMcpSecrets(const QString &file, const QJsonObject &mcpSecrets)
{
  QJsonObject all = SecretStore::load(file);
  if (SecretStore::vaultExists(file) && !SecretStore::vaultUnlocked(file)) return false;
  if (mcpSecrets.isEmpty()) all.remove(QLatin1String(kMcpSecretsKey));
  else all[QLatin1String(kMcpSecretsKey)] = mcpSecrets;
  return SecretStore::save(all, file);
}

QJsonObject tokensToJson(const McpOAuthTokens &tokens)
{
  return QJsonObject{
      {QStringLiteral("issuer"), tokens.issuer},
      {QStringLiteral("resource"), tokens.resource},
      {QStringLiteral("serverName"), tokens.serverName},
      {QStringLiteral("accessToken"), tokens.accessToken},
      {QStringLiteral("refreshToken"), tokens.refreshToken},
      {QStringLiteral("tokenType"), tokens.tokenType},
      {QStringLiteral("scope"), tokens.scope},
      {QStringLiteral("clientId"), tokens.clientId},
      {QStringLiteral("clientSecret"), tokens.clientSecret},
      {QStringLiteral("tokenEndpoint"), tokens.tokenEndpoint},
      {QStringLiteral("tokenAuthMethod"), tokens.tokenAuthMethod},
      {QStringLiteral("expiresAtMs"), static_cast<double>(tokens.expiresAtMs)}};
}

McpOAuthTokens tokensFromJson(const QJsonObject &obj)
{
  McpOAuthTokens tokens;
  tokens.issuer = jsonString(obj, "issuer");
  tokens.resource = jsonString(obj, "resource");
  tokens.serverName = jsonString(obj, "serverName");
  tokens.accessToken = jsonString(obj, "accessToken");
  tokens.refreshToken = jsonString(obj, "refreshToken");
  tokens.tokenType = jsonString(obj, "tokenType");
  if (tokens.tokenType.isEmpty()) tokens.tokenType = QStringLiteral("Bearer");
  tokens.scope = jsonString(obj, "scope");
  tokens.clientId = jsonString(obj, "clientId");
  tokens.clientSecret = jsonString(obj, "clientSecret");
  tokens.tokenEndpoint = jsonString(obj, "tokenEndpoint");
  tokens.tokenAuthMethod = jsonString(obj, "tokenAuthMethod");
  tokens.expiresAtMs = static_cast<qint64>(obj.value(QStringLiteral("expiresAtMs")).toDouble());
  return tokens;
}

QJsonObject authObject(const QJsonObject &root)
{
  return root.value(QStringLiteral("oauth")).toObject();
}

} // namespace

McpOAuthTokens McpOAuthStore::tokensForIssuer(const QString &issuer) const
{
  if (issuer.isEmpty()) return {};
  const QJsonObject oauth = authObject(loadMcpSecrets(secretsFile_));
  if (oauth.contains(issuer)) return tokensFromJson(oauth.value(issuer).toObject());
  const QString wanted = normalizeResourceUrl(issuer);
  for (auto it = oauth.constBegin(); it != oauth.constEnd(); ++it) {
    const McpOAuthTokens tokens = tokensFromJson(it.value().toObject());
    if (normalizeResourceUrl(tokens.issuer) == wanted) return tokens;
  }
  return {};
}

McpOAuthTokens McpOAuthStore::tokensForResource(const QString &resource) const
{
  if (resource.isEmpty()) return {};
  const QString wanted = normalizeResourceUrl(resource);
  const QJsonObject oauth = authObject(loadMcpSecrets(secretsFile_));
  McpOAuthTokens best;
  for (auto it = oauth.constBegin(); it != oauth.constEnd(); ++it) {
    McpOAuthTokens tokens = tokensFromJson(it.value().toObject());
    if (normalizeResourceUrl(tokens.resource) != wanted) continue;
    if (!best.valid() || tokens.expiresAtMs > best.expiresAtMs) best = tokens;
  }
  return best;
}

bool McpOAuthStore::saveTokens(const McpOAuthTokens &tokens) const
{
  if (tokens.issuer.isEmpty() || tokens.resource.isEmpty() || tokens.accessToken.isEmpty())
    return false;
  QJsonObject root = loadMcpSecrets(secretsFile_);
  QJsonObject oauth = authObject(root);
  oauth.insert(tokens.issuer, tokensToJson(tokens));
  root[QStringLiteral("oauth")] = oauth;
  return saveMcpSecrets(secretsFile_, root);
}

bool McpOAuthStore::removeIssuer(const QString &issuer) const
{
  if (issuer.isEmpty()) return false;
  QJsonObject root = loadMcpSecrets(secretsFile_);
  QJsonObject oauth = authObject(root);
  if (!oauth.contains(issuer)) return false;
  oauth.remove(issuer);
  if (oauth.isEmpty()) root.remove(QStringLiteral("oauth"));
  else root[QStringLiteral("oauth")] = oauth;
  return saveMcpSecrets(secretsFile_, root);
}

bool McpOAuthStore::removeServerSecrets(const QString &serverName,
                                        const QString &resourceUrl) const
{
  QJsonObject root = loadMcpSecrets(secretsFile_);
  bool changed = false;
  QJsonObject apiKeys = root.value(QStringLiteral("apiKeys")).toObject();
  if (apiKeys.contains(serverName)) {
    apiKeys.remove(serverName);
    changed = true;
  }
  QJsonObject headers = root.value(QStringLiteral("headers")).toObject();
  if (headers.contains(serverName)) {
    headers.remove(serverName);
    changed = true;
  }
  QJsonObject oauth = authObject(root);
  const QString normalizedResource = normalizeResourceUrl(resourceUrl);
  for (auto it = oauth.begin(); it != oauth.end();) {
    const McpOAuthTokens tokens = tokensFromJson(it.value().toObject());
    const bool byServer = !serverName.isEmpty() && tokens.serverName == serverName;
    const bool byResource = !normalizedResource.isEmpty()
        && normalizeResourceUrl(tokens.resource) == normalizedResource;
    if (byServer || byResource) {
      it = oauth.erase(it);
      changed = true;
    } else {
      ++it;
    }
  }
  if (!changed) return false;
  if (apiKeys.isEmpty()) root.remove(QStringLiteral("apiKeys"));
  else root[QStringLiteral("apiKeys")] = apiKeys;
  if (headers.isEmpty()) root.remove(QStringLiteral("headers"));
  else root[QStringLiteral("headers")] = headers;
  if (oauth.isEmpty()) root.remove(QStringLiteral("oauth"));
  else root[QStringLiteral("oauth")] = oauth;
  return saveMcpSecrets(secretsFile_, root);
}

QString McpOAuthStore::apiKeyForServer(const QString &serverName) const
{
  return loadMcpSecrets(secretsFile_).value(QStringLiteral("apiKeys")).toObject()
      .value(serverName).toString();
}

bool McpOAuthStore::setApiKeyForServer(const QString &serverName, const QString &apiKey) const
{
  if (serverName.isEmpty()) return false;
  QJsonObject root = loadMcpSecrets(secretsFile_);
  QJsonObject apiKeys = root.value(QStringLiteral("apiKeys")).toObject();
  if (apiKey.isEmpty()) apiKeys.remove(serverName);
  else apiKeys.insert(serverName, apiKey);
  if (apiKeys.isEmpty()) root.remove(QStringLiteral("apiKeys"));
  else root[QStringLiteral("apiKeys")] = apiKeys;
  return saveMcpSecrets(secretsFile_, root);
}

QString McpOAuthStore::secretHeaderForServer(const QString &serverName,
                                             const QString &headerName) const
{
  return loadMcpSecrets(secretsFile_).value(QStringLiteral("headers")).toObject()
      .value(serverName).toObject().value(headerName).toString();
}

bool McpOAuthStore::setSecretHeaderForServer(const QString &serverName, const QString &headerName,
                                             const QString &value) const
{
  if (serverName.isEmpty() || headerName.isEmpty()) return false;
  QJsonObject root = loadMcpSecrets(secretsFile_);
  QJsonObject headers = root.value(QStringLiteral("headers")).toObject();
  QJsonObject entry = headers.value(serverName).toObject();
  if (value.isEmpty()) entry.remove(headerName);
  else entry.insert(headerName, value);
  if (entry.isEmpty()) headers.remove(serverName);
  else headers.insert(serverName, entry);
  if (headers.isEmpty()) root.remove(QStringLiteral("headers"));
  else root[QStringLiteral("headers")] = headers;
  return saveMcpSecrets(secretsFile_, root);
}

QJsonObject McpOAuthStore::secretHeadersForServer(const QString &serverName) const
{
  return loadMcpSecrets(secretsFile_).value(QStringLiteral("headers")).toObject()
      .value(serverName).toObject();
}

bool McpOAuthStore::migratePlaintextSecrets(QJsonObject *servers, QStringList *warnings) const
{
  if (!servers) return false;
  QJsonObject root = loadMcpSecrets(secretsFile_);
  QJsonObject apiKeys = root.value(QStringLiteral("apiKeys")).toObject();
  QJsonObject headersRoot = root.value(QStringLiteral("headers")).toObject();
  bool changed = false;
  QJsonObject updated = *servers;
  for (auto it = updated.begin(); it != updated.end(); ++it) {
    if (!it.value().isObject()) continue;
    const QString serverName = it.key();
    QJsonObject entry = it.value().toObject();
    bool entryChanged = false;

    QString apiKey = entry.value(QStringLiteral("apiKey")).toString();
    if (entry.contains(QStringLiteral("apiKey"))) {
      entry.remove(QStringLiteral("apiKey"));
      entryChanged = true;
      if (!apiKey.isEmpty()) {
        apiKeys.insert(serverName, apiKey);
        if (!entry.contains(QStringLiteral("authType")))
          entry.insert(QStringLiteral("authType"), QStringLiteral("api-key"));
        if (warnings) warnings->append(QStringLiteral("Moved API key for \"%1\" to the secret store.").arg(serverName));
      }
    }
    if (entry.value(QStringLiteral("auth")).isObject()) {
      QJsonObject auth = entry.value(QStringLiteral("auth")).toObject();
      const QString key = auth.value(QStringLiteral("key")).toString();
      if (auth.contains(QStringLiteral("key"))) {
        auth.remove(QStringLiteral("key"));
        if (!key.isEmpty()) {
          apiKeys.insert(serverName, key);
          if (!entry.contains(QStringLiteral("authType")))
            entry.insert(QStringLiteral("authType"), QStringLiteral("api-key"));
          if (warnings) warnings->append(QStringLiteral("Moved auth key for \"%1\" to the secret store.").arg(serverName));
        }
        entryChanged = true;
        if (auth.isEmpty()) entry.remove(QStringLiteral("auth"));
        else entry.insert(QStringLiteral("auth"), auth);
      }
    }

    QJsonObject headers = entry.value(QStringLiteral("headers")).toObject();
    QStringList recorded;
    for (const QJsonValue &v : entry.value(QStringLiteral("secretHeaders")).toArray()) {
      if (v.isString()) recorded << v.toString();
    }
    QJsonObject secretHeaders = headersRoot.value(serverName).toObject();
    for (auto headerIt = headers.begin(); headerIt != headers.end();) {
      if (!headerIt.value().isString() || !sensitiveHeaderName(headerIt.key())) {
        ++headerIt;
        continue;
      }
      const QString headerName = headerIt.key();
      const QString value = headerIt.value().toString();
      if (!value.isEmpty()) secretHeaders.insert(headerName, value);
      if (!recorded.contains(headerName)) recorded << headerName;
      headerIt = headers.erase(headerIt);
      entryChanged = true;
      if (warnings) {
        warnings->append(QStringLiteral("Moved header \"%1\" for \"%2\" to the secret store.")
                             .arg(headerName, serverName));
      }
    }
    if (entryChanged) {
      if (!headers.isEmpty()) entry[QStringLiteral("headers")] = headers;
      else entry.remove(QStringLiteral("headers"));
      if (!secretHeaders.isEmpty()) {
        headersRoot[serverName] = secretHeaders;
        if (!recorded.isEmpty())
          entry[QStringLiteral("secretHeaders")] = QJsonArray::fromStringList(recorded);
      }
    }
    if (entryChanged) {
      it.value() = entry;
      changed = true;
    }
  }
  if (!changed) return false;
  if (!apiKeys.isEmpty()) root[QStringLiteral("apiKeys")] = apiKeys;
  if (!headersRoot.isEmpty()) root[QStringLiteral("headers")] = headersRoot;
  if (!saveMcpSecrets(secretsFile_, root)) return false;
  *servers = updated;
  return true;
}

McpOAuthFlow::McpOAuthFlow(QObject *parent)
    : QObject(parent), store_(QString()), network_(new QNetworkAccessManager(this))
{
}

McpOAuthFlow::~McpOAuthFlow()
{
  closeLoopback();
  if (activeReply_) {
    activeReply_->disconnect(this);
    activeReply_->abort();
  }
}

void McpOAuthFlow::resetState()
{
  completed_ = false;
  closeLoopback();
  if (activeReply_) {
    QNetworkReply *reply = activeReply_;
    activeReply_ = nullptr;
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
  }
  if (!network_) network_ = new QNetworkAccessManager(this);
  resourceMetadata_ = {};
  serverMetadata_ = {};
  existingTokens_ = {};
  clientId_.clear();
  clientSecret_.clear();
  clientAuthMethod_ = QStringLiteral("none");
  codeVerifier_.clear();
  state_.clear();
  redirectUri_.clear();
  refreshFlow_ = false;
}

bool McpOAuthFlow::startLoopback(QString *error)
{
  if (loopback_ && loopback_->isListening()) return true;
  loopback_ = new QTcpServer(this);
  connect(loopback_, &QTcpServer::newConnection, this, &McpOAuthFlow::onLoopbackConnection);
  if (!loopback_->listen(QHostAddress::LocalHost, options_.redirectPort)) {
    if (error) *error = QStringLiteral("Could not start local OAuth callback listener: %1")
                            .arg(loopback_->errorString());
    loopback_->deleteLater();
    loopback_ = nullptr;
    return false;
  }
  QString path = options_.redirectPath.trimmed();
  if (path.isEmpty()) path = QStringLiteral("/callback");
  if (!path.startsWith(QLatin1Char('/'))) path.prepend(QLatin1Char('/'));
  redirectUri_ = QStringLiteral("http://127.0.0.1:%1%2")
                     .arg(loopback_->serverPort())
                     .arg(path);
  if (!callbackTimer_) {
    callbackTimer_ = new QTimer(this);
    callbackTimer_->setSingleShot(true);
    connect(callbackTimer_, &QTimer::timeout, this, [this] {
      if (!completed_) fail(QStringLiteral("Timed out waiting for OAuth sign-in"));
    });
  }
  callbackTimer_->start(qMax(1000, options_.callbackTimeoutMs));
  return true;
}

void McpOAuthFlow::closeLoopback()
{
  if (callbackTimer_) {
    callbackTimer_->stop();
    callbackTimer_->deleteLater();
    callbackTimer_ = nullptr;
  }
  if (callbackSocket_) {
    callbackSocket_->disconnect(this);
    callbackSocket_->close();
    callbackSocket_ = nullptr;
  }
  if (loopback_) {
    loopback_->close();
    loopback_->deleteLater();
    loopback_ = nullptr;
  }
}

void McpOAuthFlow::fail(const QString &error)
{
  if (completed_) return;
  completed_ = true;
  closeLoopback();
  emit finished(false, McpOAuthTokens{}, error.isEmpty() ? QStringLiteral("OAuth failed") : error);
}

void McpOAuthFlow::succeed(const McpOAuthTokens &tokens)
{
  if (completed_) return;
  completed_ = true;
  closeLoopback();
  emit finished(true, tokens, QString());
}

void McpOAuthFlow::cancel()
{
  if (completed_) return;
  fail(QStringLiteral("OAuth sign-in cancelled"));
}

void McpOAuthFlow::sendJsonRequest(const QByteArray &method, const QUrl &url,
                                   const QByteArray &body, const QByteArray &contentType,
                                   int timeoutMs, std::function<void(const Response &)> callback,
                                   const QByteArray &authorization)
{
  if (!acceptableEndpoint(url)) {
    Response response;
    response.networkError = QStringLiteral("Unsupported endpoint: %1").arg(url.toString());
    if (callback) callback(response);
    return;
  }
  if (!network_) network_ = new QNetworkAccessManager(this);
  QNetworkRequest request(url);
  request.setRawHeader("Accept", "application/json");
  if (!contentType.isEmpty()) request.setHeader(QNetworkRequest::ContentTypeHeader,
                                                QString::fromLatin1(contentType));
  if (!authorization.isEmpty()) request.setRawHeader("Authorization", authorization);
  request.setTransferTimeout(qMax(1000, timeoutMs));
  QNetworkReply *reply = method.compare("POST", Qt::CaseInsensitive) == 0
      ? network_->post(request, body)
      : network_->get(request);
  activeReply_ = reply;
  connect(reply, &QNetworkReply::finished, this, [this, reply, callback] {
    Response response;
    response.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    response.body = reply->readAll();
    response.contentType = reply->header(QNetworkRequest::ContentTypeHeader).toString().toLower().toLatin1();
    response.location = reply->rawHeader("Location");
    if (reply->error() != QNetworkReply::NoError) response.networkError = reply->errorString();
    if (activeReply_ == reply) activeReply_ = nullptr;
    reply->deleteLater();
    if (completed_) return;
    if (callback) callback(response);
  });
}

void McpOAuthFlow::start(const Options &options)
{
  resetState();
  options_ = options;
  store_ = McpOAuthStore(options.secretsFile);
  const QUrl serverUrl(options.serverUrl);
  if (!acceptableEndpoint(serverUrl)) {
    fail(QStringLiteral("OAuth requires an https:// MCP server URL (http is allowed only for localhost)."));
    return;
  }
  QList<QUrl> candidates;
  QSet<QString> seen;
  const auto addCandidate = [&candidates, &seen](const QUrl &url) {
    const QString key = url.toString();
    if (url.isValid() && !url.host().isEmpty() && !seen.contains(key)) {
      seen.insert(key);
      candidates.append(url);
    }
  };
  const QUrl headerMetadata = parseResourceMetadataUrlFromHeader(options.wwwAuthenticate);
  if (headerMetadata.isValid()) addCandidate(headerMetadata);
  const QString origin = originOf(serverUrl);
  const QString path = cleanedPath(serverUrl);
  addCandidate(QUrl(origin + QStringLiteral("/.well-known/oauth-protected-resource") + path));
  addCandidate(QUrl(origin + QStringLiteral("/.well-known/oauth-protected-resource")));
  if (candidates.isEmpty()) {
    fail(QStringLiteral("No OAuth protected-resource metadata endpoint could be derived."));
    return;
  }
  discoverProtectedResource(candidates, 0);
}

void McpOAuthFlow::refresh(const Options &options, const McpOAuthTokens &tokens)
{
  resetState();
  options_ = options;
  store_ = McpOAuthStore(options.secretsFile);
  refreshFlow_ = true;
  existingTokens_ = tokens;
  if (tokens.refreshToken.isEmpty()) {
    fail(QStringLiteral("No refresh token is available. Sign in again."));
    return;
  }
  QUrl tokenUrl(tokens.tokenEndpoint);
  if (!acceptableEndpoint(tokenUrl)) {
    fail(QStringLiteral("The token endpoint for this server is missing or not secure."));
    return;
  }
  serverMetadata_.issuer = tokens.issuer;
  serverMetadata_.tokenEndpoint = tokens.tokenEndpoint;
  resourceMetadata_.resource = !tokens.resource.isEmpty() ? tokens.resource : options.serverUrl;
  clientId_ = !options.preRegisteredClientId.isEmpty() ? options.preRegisteredClientId
                                                       : tokens.clientId;
  clientSecret_ = !options.preRegisteredClientSecret.isEmpty()
      ? options.preRegisteredClientSecret : tokens.clientSecret;
  clientAuthMethod_ = !tokens.tokenAuthMethod.isEmpty()
      ? tokens.tokenAuthMethod
      : (clientSecret_.isEmpty() ? QStringLiteral("none") : QStringLiteral("client_secret_basic"));
  if (clientId_.isEmpty()) {
    fail(QStringLiteral("The stored OAuth session is missing its client ID. Sign in again."));
    return;
  }
  QUrlQuery form;
  form.addQueryItem(QStringLiteral("grant_type"), QStringLiteral("refresh_token"));
  form.addQueryItem(QStringLiteral("refresh_token"), tokens.refreshToken);
  form.addQueryItem(QStringLiteral("client_id"), clientId_);
  if (!resourceMetadata_.resource.isEmpty())
    form.addQueryItem(QStringLiteral("resource"), resourceMetadata_.resource);
  sendTokenRequest(form.toString(QUrl::FullyEncoded).toUtf8(), true);
}

void McpOAuthFlow::discoverProtectedResource(const QList<QUrl> &candidates, int index)
{
  if (completed_) return;
  if (index >= candidates.size()) {
    // A server may not publish RFC 9728 metadata yet; fall back to treating
    // its origin as the authorization server when no explicit metadata URL
    // was supplied in WWW-Authenticate (older MCP implementations).
    if (parseResourceMetadataUrlFromHeader(options_.wwwAuthenticate).isValid()) {
      fail(QStringLiteral("Could not load MCP OAuth protected resource metadata."));
      return;
    }
    const QUrl serverUrl(options_.serverUrl);
    resourceMetadata_ = {};
    resourceMetadata_.resource = options_.serverUrl;
    resourceMetadata_.authorizationServers << originOf(serverUrl);
    resourceMetadata_.valid = true;
    discoverAuthorizationServer(resourceMetadata_.authorizationServers, 0);
    return;
  }
  const QUrl url = candidates.at(index);
  sendJsonRequest("GET", url, {}, {}, 15000, [this, candidates, index](const Response &response) {
    onProtectedResource(response, candidates, index);
  });
}

void McpOAuthFlow::onProtectedResource(const Response &response, const QList<QUrl> &candidates,
                                       int index)
{
  if (completed_) return;
  auto next = [this, candidates, index] {
    discoverProtectedResource(candidates, index + 1);
  };
  if (!response.ok()) {
    next();
    return;
  }
  QString parseError;
  const QJsonObject obj = parseJsonObject(response.body, &parseError);
  if (obj.isEmpty()) {
    next();
    return;
  }
  const QString resource = jsonString(obj, "resource");
  if (resource.isEmpty() || normalizeResourceUrl(resource) != normalizeResourceUrl(options_.serverUrl)) {
    fail(QStringLiteral("Protected resource metadata does not match the MCP server URL."));
    return;
  }
  McpProtectedResourceMetadata metadata;
  metadata.resource = resource;
  for (const QJsonValue &value : obj.value(QStringLiteral("authorization_servers")).toArray()) {
    if (value.isString() && !value.toString().trimmed().isEmpty())
      metadata.authorizationServers << value.toString().trimmed();
  }
  for (const QJsonValue &value : obj.value(QStringLiteral("scopes_supported")).toArray()) {
    if (value.isString() && !value.toString().isEmpty()) metadata.scopesSupported << value.toString();
  }
  if (metadata.authorizationServers.isEmpty()) {
    fail(QStringLiteral("Protected resource metadata has no authorization_servers."));
    return;
  }
  metadata.valid = true;
  resourceMetadata_ = metadata;
  discoverAuthorizationServer(metadata.authorizationServers, 0);
}

void McpOAuthFlow::discoverAuthorizationServer(const QStringList &issuers, int index)
{
  if (completed_) return;
  if (index >= issuers.size()) {
    fail(QStringLiteral("Could not discover OAuth authorization server metadata."));
    return;
  }
  const QString issuer = issuers.at(index).trimmed();
  const QUrl issuerUrl(issuer);
  if (!acceptableEndpoint(issuerUrl)) {
    discoverAuthorizationServer(issuers, index + 1);
    return;
  }
  const QString origin = originOf(issuerUrl);
  const QString path = cleanedPath(issuerUrl);
  QList<QUrl> candidates;
  QSet<QString> seen;
  const auto add = [&candidates, &seen](const QString &text) {
    const QUrl url(text);
    if (url.isValid() && !url.host().isEmpty() && !seen.contains(text)) {
      seen.insert(text);
      candidates.append(url);
    }
  };
  if (!path.isEmpty()) {
    add(origin + QStringLiteral("/.well-known/oauth-authorization-server") + path);
    add(origin + QStringLiteral("/.well-known/openid-configuration") + path);
  }
  add(origin + QStringLiteral("/.well-known/oauth-authorization-server"));
  add(origin + QStringLiteral("/.well-known/openid-configuration"));
  tryAuthorizationMetadata(issuers, index, candidates, 0);
}

void McpOAuthFlow::tryAuthorizationMetadata(const QStringList &issuers, int issuerIndex,
                                            const QList<QUrl> &candidates, int candidateIndex)
{
  if (completed_) return;
  if (candidateIndex >= candidates.size()) {
    discoverAuthorizationServer(issuers, issuerIndex + 1);
    return;
  }
  const QUrl url = candidates.at(candidateIndex);
  const QString expectedIssuer = issuers.at(issuerIndex).trimmed();
  sendJsonRequest("GET", url, {}, {}, 15000,
                  [this, issuers, issuerIndex, candidates, candidateIndex, expectedIssuer](
                      const Response &response) {
                    onAuthorizationServer(response, issuers, issuerIndex, candidates,
                                          candidateIndex);
                  });
}

void McpOAuthFlow::onAuthorizationServer(const Response &response, const QStringList &issuers,
                                         int issuerIndex, const QList<QUrl> &candidates,
                                         int candidateIndex)
{
  if (completed_) return;
  auto next = [this, issuers, issuerIndex, candidates, candidateIndex] {
    tryAuthorizationMetadata(issuers, issuerIndex, candidates, candidateIndex + 1);
  };
  if (!response.ok()) {
    next();
    return;
  }
  const QJsonObject obj = parseJsonObject(response.body);
  if (obj.isEmpty()) {
    next();
    return;
  }
  const QString expectedIssuer = issuers.at(issuerIndex).trimmed();
  const QString issuer = jsonString(obj, "issuer");
  if (issuer.isEmpty()
      || normalizeResourceUrl(issuer) != normalizeResourceUrl(expectedIssuer)) {
    next();
    return;
  }
  const QUrl authEndpoint(jsonString(obj, "authorization_endpoint"));
  const QUrl tokenEndpoint(jsonString(obj, "token_endpoint"));
  if (!acceptableEndpoint(authEndpoint) || !acceptableEndpoint(tokenEndpoint)) {
    next();
    return;
  }
  QUrl registrationEndpoint;
  const QString registrationText = jsonString(obj, "registration_endpoint");
  if (!registrationText.isEmpty()) {
    registrationEndpoint = QUrl(registrationText);
    if (!acceptableEndpoint(registrationEndpoint)) {
      next();
      return;
    }
  }
  McpAuthorizationServerMetadata metadata;
  metadata.issuer = issuer;
  metadata.authorizationEndpoint = authEndpoint.toString();
  metadata.tokenEndpoint = tokenEndpoint.toString();
  metadata.registrationEndpoint = registrationEndpoint.toString();
  for (const QJsonValue &value : obj.value(QStringLiteral("code_challenge_methods_supported")).toArray()) {
    if (value.isString()) metadata.codeChallengeMethods << value.toString();
  }
  if (!metadata.codeChallengeMethods.isEmpty()
      && !metadata.codeChallengeMethods.contains(QStringLiteral("S256"))) {
    // MCP OAuth requires PKCE with S256.
    next();
    return;
  }
  metadata.issuerInResponseSupported =
      obj.value(QStringLiteral("authorization_response_iss_parameter_supported")).toBool(false);
  metadata.valid = true;
  serverMetadata_ = metadata;

  QString loopbackError;
  if (!startLoopback(&loopbackError)) {
    fail(loopbackError);
    return;
  }
  resolveClient(resourceMetadata_, serverMetadata_);
}

void McpOAuthFlow::resolveClient(const McpProtectedResourceMetadata &resource,
                                 const McpAuthorizationServerMetadata &metadata)
{
  if (completed_) return;
  if (!options_.preRegisteredClientId.trimmed().isEmpty()) {
    clientId_ = options_.preRegisteredClientId.trimmed();
    clientSecret_ = options_.preRegisteredClientSecret;
    clientAuthMethod_ = clientSecret_.isEmpty() ? QStringLiteral("none")
                                                : QStringLiteral("client_secret_post");
    beginAuthorization(resource, metadata, clientId_, clientSecret_);
    return;
  }
  const McpOAuthTokens stored = store_.tokensForResource(resource.resource);
  if (!stored.clientId.isEmpty()) {
    clientId_ = stored.clientId;
    clientSecret_ = stored.clientSecret;
    clientAuthMethod_ = !stored.tokenAuthMethod.isEmpty()
        ? stored.tokenAuthMethod
        : (clientSecret_.isEmpty() ? QStringLiteral("none")
                                   : QStringLiteral("client_secret_basic"));
    beginAuthorization(resource, metadata, clientId_, clientSecret_);
    return;
  }
  if (!options_.clientMetadataUrl.trimmed().isEmpty()) {
    const QUrl metadataUrl(options_.clientMetadataUrl);
    if (acceptableEndpoint(metadataUrl)) {
      sendJsonRequest("GET", metadataUrl, {}, {}, 15000,
                      [this, resource, metadata](const Response &response) {
                        onClientMetadata(response, resource, metadata);
                      });
      return;
    }
  }
  registerClient(resource, metadata);
}

void McpOAuthFlow::onClientMetadata(const Response &response,
                                    const McpProtectedResourceMetadata &resource,
                                    const McpAuthorizationServerMetadata &metadata)
{
  if (completed_) return;
  const QJsonObject obj = response.ok() ? parseJsonObject(response.body) : QJsonObject{};
  if (!obj.isEmpty()) {
    QString id = jsonString(obj, "client_id");
    if (id.isEmpty()) id = options_.clientMetadataUrl.trimmed();
    if (!id.isEmpty()) {
      clientId_ = id;
      clientSecret_.clear();
      clientAuthMethod_ = QStringLiteral("none");
      beginAuthorization(resource, metadata, clientId_, clientSecret_);
      return;
    }
  }
  registerClient(resource, metadata);
}

void McpOAuthFlow::registerClient(const McpProtectedResourceMetadata &resource,
                                  const McpAuthorizationServerMetadata &metadata)
{
  if (completed_) return;
  const QUrl registrationUrl(metadata.registrationEndpoint);
  if (metadata.registrationEndpoint.isEmpty() || !acceptableEndpoint(registrationUrl)) {
    fail(QStringLiteral("This OAuth server does not support dynamic client registration. "
                        "Configure a pre-registered client ID or try again later."));
    return;
  }
  const QJsonObject body{
      {QStringLiteral("client_name"), QStringLiteral("LazyCode")},
      {QStringLiteral("client_uri"), QStringLiteral("https://lazyconverter.space")},
      {QStringLiteral("redirect_uris"), QJsonArray{redirectUri_}},
      {QStringLiteral("grant_types"),
       QJsonArray{QStringLiteral("authorization_code"), QStringLiteral("refresh_token")}},
      {QStringLiteral("response_types"), QJsonArray{QStringLiteral("code")}},
      {QStringLiteral("token_endpoint_auth_method"), QStringLiteral("none")},
      {QStringLiteral("software_id"), QStringLiteral("lazycode-mcp")},
      {QStringLiteral("software_version"), QStringLiteral(LAZYCODER_VERSION)}};
  sendJsonRequest("POST", registrationUrl, QJsonDocument(body).toJson(QJsonDocument::Compact),
                  "application/json", 20000,
                  [this, resource, metadata](const Response &response) {
                    onRegisteredClient(response, resource, metadata);
                  });
}

void McpOAuthFlow::onRegisteredClient(const Response &response,
                                      const McpProtectedResourceMetadata &resource,
                                      const McpAuthorizationServerMetadata &metadata)
{
  if (completed_) return;
  if (!response.ok()) {
    fail(QStringLiteral("OAuth client registration failed (%1).")
             .arg(responseError(response.body, response.status)));
    return;
  }
  const QJsonObject obj = parseJsonObject(response.body);
  const QString clientId = jsonString(obj, "client_id");
  if (clientId.isEmpty()) {
    fail(QStringLiteral("OAuth client registration did not return a client_id."));
    return;
  }
  clientId_ = clientId;
  clientSecret_ = jsonString(obj, "client_secret");
  clientAuthMethod_ = jsonString(obj, "token_endpoint_auth_method");
  if (clientAuthMethod_.isEmpty())
    clientAuthMethod_ = clientSecret_.isEmpty() ? QStringLiteral("none")
                                                : QStringLiteral("client_secret_basic");
  beginAuthorization(resource, metadata, clientId_, clientSecret_);
}

void McpOAuthFlow::beginAuthorization(const McpProtectedResourceMetadata &resource,
                                      const McpAuthorizationServerMetadata &metadata,
                                      const QString &clientId, const QString &clientSecret)
{
  Q_UNUSED(clientSecret);
  if (completed_) return;
  if (!loopback_ || !loopback_->isListening() || redirectUri_.isEmpty()) {
    QString error;
    if (!startLoopback(&error)) {
      fail(error);
      return;
    }
  }
  codeVerifier_ = randomToken(48);
  const QByteArray challenge =
      QCryptographicHash::hash(codeVerifier_.toLatin1(), QCryptographicHash::Sha256);
  state_ = randomToken(32);
  QUrl url(metadata.authorizationEndpoint);
  QUrlQuery query(url);
  query.addQueryItem(QStringLiteral("response_type"), QStringLiteral("code"));
  query.addQueryItem(QStringLiteral("client_id"), clientId);
  query.addQueryItem(QStringLiteral("redirect_uri"), redirectUri_);
  query.addQueryItem(QStringLiteral("code_challenge"), base64Url(challenge));
  query.addQueryItem(QStringLiteral("code_challenge_method"), QStringLiteral("S256"));
  query.addQueryItem(QStringLiteral("state"), state_);
  if (!resource.resource.isEmpty())
    query.addQueryItem(QStringLiteral("resource"), resource.resource);
  QStringList scopes = options_.scopes;
  if (scopes.isEmpty()) scopes = resource.scopesSupported;
  scopes.removeAll(QString());
  if (!scopes.isEmpty()) query.addQueryItem(QStringLiteral("scope"), scopes.join(QLatin1Char(' ')));
  url.setQuery(query);
  if (options_.openBrowser) {
    options_.openBrowser(url);
  } else if (!QDesktopServices::openUrl(url)) {
    fail(QStringLiteral("Could not open the system browser for OAuth sign-in."));
  }
}

void McpOAuthFlow::onLoopbackConnection()
{
  if (!loopback_) return;
  while (QTcpSocket *socket = loopback_->nextPendingConnection()) {
    callbackSocket_ = socket;
    connect(socket, &QTcpSocket::readyRead, this, [this, socket] { onLoopbackRequest(socket); });
    connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    if (socket->bytesAvailable() > 0) onLoopbackRequest(socket);
  }
}

void McpOAuthFlow::onLoopbackRequest(QTcpSocket *socket)
{
  if (!socket) return;
  QByteArray buffer = socket->property("oauthHttpBuffer").toByteArray();
  buffer += socket->readAll();
  socket->setProperty("oauthHttpBuffer", buffer);
  const int headerEnd = buffer.indexOf("\r\n\r\n");
  if (headerEnd < 0) return;
  const QByteArray requestLine = buffer.left(buffer.indexOf("\r\n"));
  const QList<QByteArray> parts = requestLine.split(' ');
  const QByteArray target = parts.size() >= 2 ? parts.at(1) : QByteArray("/");
  const QString targetText = QString::fromUtf8(target);
  const int queryAt = targetText.indexOf(QLatin1Char('?'));
  QString path = queryAt >= 0 ? targetText.left(queryAt) : targetText;
  QString expectedPath = options_.redirectPath.trimmed();
  if (expectedPath.isEmpty()) expectedPath = QStringLiteral("/callback");
  if (!expectedPath.startsWith(QLatin1Char('/'))) expectedPath.prepend(QLatin1Char('/'));
  const auto respond = [socket](int status, const QByteArray &body) {
    QByteArray response = "HTTP/1.1 " + QByteArray::number(status) + " "
        + (status == 200 ? QByteArray("OK") : QByteArray("Bad Request")) + "\r\n";
    response += "Content-Type: text/html; charset=utf-8\r\nContent-Length: "
        + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    socket->write(response);
    socket->flush();
    socket->disconnectFromHost();
  };
  if (path != expectedPath) {
    respond(404, "<html><body>Not found</body></html>");
    socket->setProperty("oauthHttpBuffer", QByteArray());
    return;
  }
  const QString base = QStringLiteral("http://127.0.0.1:%1").arg(
      loopback_ ? loopback_->serverPort() : 0);
  const QUrl callbackUrl(base + targetText);
  socket->setProperty("oauthHttpBuffer", QByteArray());
  respond(200, "<html><body><h3>LazyCode sign-in complete</h3>"
               "<p>You can close this tab and return to LazyCode.</p></body></html>");
  handleAuthorizationCallback(callbackUrl);
}

void McpOAuthFlow::handleAuthorizationCallback(const QUrl &callbackUrl)
{
  if (completed_) return;
  const QUrlQuery query(callbackUrl);
  const QString state = query.queryItemValue(QStringLiteral("state"), QUrl::FullyDecoded);
  if (state_.isEmpty() || state != state_) {
    fail(QStringLiteral("OAuth state mismatch. Sign-in was rejected."));
    return;
  }
  const QString iss = query.queryItemValue(QStringLiteral("iss"), QUrl::FullyDecoded);
  if (!iss.isEmpty()) {
    if (normalizeResourceUrl(iss) != normalizeResourceUrl(serverMetadata_.issuer)) {
      fail(QStringLiteral("OAuth callback issuer mismatch. Sign-in was rejected."));
      return;
    }
  } else if (serverMetadata_.issuerInResponseSupported) {
    fail(QStringLiteral("OAuth callback is missing the required issuer parameter."));
    return;
  }
  const QString error = query.queryItemValue(QStringLiteral("error"), QUrl::FullyDecoded);
  if (!error.isEmpty()) {
    const QString description =
        query.queryItemValue(QStringLiteral("error_description"), QUrl::FullyDecoded);
    fail(description.isEmpty() ? QStringLiteral("Authorization failed: %1").arg(error)
                               : QStringLiteral("Authorization failed: %1 (%2)").arg(error, description));
    return;
  }
  const QString code = query.queryItemValue(QStringLiteral("code"), QUrl::FullyDecoded);
  if (code.isEmpty()) {
    fail(QStringLiteral("OAuth callback did not include an authorization code."));
    return;
  }
  // Close the loopback listener as soon as the one-time code is captured.
  if (callbackTimer_) callbackTimer_->stop();
  if (loopback_) {
    loopback_->close();
    loopback_->deleteLater();
    loopback_ = nullptr;
  }
  exchangeCode(code);
}

void McpOAuthFlow::exchangeCode(const QString &code)
{
  if (completed_) return;
  QUrlQuery form;
  form.addQueryItem(QStringLiteral("grant_type"), QStringLiteral("authorization_code"));
  form.addQueryItem(QStringLiteral("code"), code);
  form.addQueryItem(QStringLiteral("redirect_uri"), redirectUri_);
  form.addQueryItem(QStringLiteral("code_verifier"), codeVerifier_);
  form.addQueryItem(QStringLiteral("client_id"), clientId_);
  if (!resourceMetadata_.resource.isEmpty())
    form.addQueryItem(QStringLiteral("resource"), resourceMetadata_.resource);
  sendTokenRequest(form.toString(QUrl::FullyEncoded).toUtf8(), false);
}

void McpOAuthFlow::sendTokenRequest(const QByteArray &body, bool refreshFlow)
{
  if (completed_) return;
  QByteArray tokenBody = body;
  QByteArray authorization;
  if (!clientSecret_.isEmpty()) {
    if (clientAuthMethod_ == QStringLiteral("client_secret_basic")) {
      const QByteArray encodedId = QUrl::toPercentEncoding(clientId_);
      const QByteArray encodedSecret = QUrl::toPercentEncoding(clientSecret_);
      authorization = "Basic " + (encodedId + ':' + encodedSecret).toBase64();
    } else {
      tokenBody += '&' + QUrl::toPercentEncoding(QStringLiteral("client_secret")) + '='
          + QUrl::toPercentEncoding(clientSecret_);
      if (clientAuthMethod_ == QStringLiteral("none"))
        clientAuthMethod_ = QStringLiteral("client_secret_post");
    }
  }
  const QUrl tokenUrl(serverMetadata_.tokenEndpoint);
  sendJsonRequest("POST", tokenUrl, tokenBody, "application/x-www-form-urlencoded", 20000,
                  [this, refreshFlow](const Response &response) {
                    onTokenResponse(response, refreshFlow);
                  },
                  authorization);
}

void McpOAuthFlow::onTokenResponse(const Response &response, bool refreshFlow)
{
  Q_UNUSED(refreshFlow);
  if (completed_) return;
  if (!response.ok()) {
    fail(QStringLiteral("OAuth token request failed (%1).")
             .arg(responseError(response.body, response.status)));
    return;
  }
  validateAndSaveTokens(response, refreshFlow);
}

void McpOAuthFlow::validateAndSaveTokens(const Response &response, bool refreshFlow)
{
  if (completed_) return;
  const QJsonObject obj = parseJsonObject(response.body);
  if (obj.isEmpty()) {
    fail(QStringLiteral("OAuth token endpoint returned an invalid response."));
    return;
  }
  const QString accessToken = jsonString(obj, "access_token");
  if (accessToken.isEmpty()) {
    fail(QStringLiteral("OAuth token response did not include an access token."));
    return;
  }
  const QString expectedResource = resourceMetadata_.resource.isEmpty()
      ? options_.serverUrl : resourceMetadata_.resource;
  const QString expectedIssuer = serverMetadata_.issuer.isEmpty()
      ? existingTokens_.issuer : serverMetadata_.issuer;
  if (obj.contains(QStringLiteral("resource"))) {
    const QString resource = jsonString(obj, "resource");
    if (resource.isEmpty()
        || normalizeResourceUrl(resource) != normalizeResourceUrl(expectedResource)) {
      fail(QStringLiteral("OAuth token response was issued for a different resource."));
      return;
    }
  }
  if (obj.contains(QStringLiteral("iss"))) {
    const QString issuer = jsonString(obj, "iss");
    if (issuer.isEmpty()
        || normalizeResourceUrl(issuer) != normalizeResourceUrl(expectedIssuer)) {
      fail(QStringLiteral("OAuth token response issuer does not match."));
      return;
    }
  }
  QString tokenError;
  if (!validateJwtClaims(accessToken, expectedResource, expectedIssuer, true, &tokenError)) {
    fail(tokenError);
    return;
  }
  const QString idToken = jsonString(obj, "id_token");
  if (!idToken.isEmpty() && !clientId_.isEmpty()) {
    if (!validateJwtClaims(idToken, clientId_, expectedIssuer, true, &tokenError)) {
      fail(QStringLiteral("ID token validation failed: %1").arg(tokenError));
      return;
    }
  }
  McpOAuthTokens tokens;
  tokens.issuer = expectedIssuer;
  tokens.resource = expectedResource;
  tokens.serverName = options_.serverName;
  tokens.accessToken = accessToken;
  tokens.refreshToken = jsonString(obj, "refresh_token");
  if (tokens.refreshToken.isEmpty() && refreshFlow)
    tokens.refreshToken = existingTokens_.refreshToken;
  tokens.tokenType = jsonString(obj, "token_type");
  if (tokens.tokenType.isEmpty()) tokens.tokenType = QStringLiteral("Bearer");
  tokens.scope = jsonString(obj, "scope");
  if (tokens.scope.isEmpty() && refreshFlow) tokens.scope = existingTokens_.scope;
  tokens.clientId = clientId_;
  tokens.clientSecret = clientSecret_;
  tokens.tokenEndpoint = serverMetadata_.tokenEndpoint;
  tokens.tokenAuthMethod = clientAuthMethod_;
  const QJsonValue expires = obj.value(QStringLiteral("expires_in"));
  if (expires.isDouble() && expires.toDouble() > 0) {
    tokens.expiresAtMs = QDateTime::currentMSecsSinceEpoch()
        + static_cast<qint64>(expires.toDouble() * 1000.0);
  }
  if (!store_.saveTokens(tokens)) {
    fail(QStringLiteral("Could not store the OAuth token in the secret store."));
    return;
  }
  succeed(tokens);
}

} // namespace lazycoder
