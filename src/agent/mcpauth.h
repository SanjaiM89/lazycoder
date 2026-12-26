// MCP authorization support: protected-resource + authorization-server
// discovery (RFC 9728 / RFC 8414), PKCE authorization-code flow with a
// loopback redirect (RFC 8252), refresh tokens, and secret storage keyed by
// issuer. Implements the client behaviour required by the MCP authorization
// specification without reusing any other application's client IDs.
#pragma once

#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;
class QTcpServer;
class QTcpSocket;
class QTimer;

namespace lazycoder {

struct McpProtectedResourceMetadata {
  QString resource;
  QStringList authorizationServers;
  QStringList scopesSupported;
  bool valid = false;
};

struct McpAuthorizationServerMetadata {
  QString issuer;
  QString authorizationEndpoint;
  QString tokenEndpoint;
  QString registrationEndpoint;
  QStringList codeChallengeMethods;
  bool issuerInResponseSupported = false;
  bool valid = false;
};

struct McpOAuthTokens {
  QString issuer;
  QString resource;
  QString serverName;
  QString accessToken;
  QString refreshToken;
  QString tokenType = QStringLiteral("Bearer");
  QString scope;
  QString clientId;
  QString clientSecret;
  QString tokenEndpoint;
  QString tokenAuthMethod;
  qint64 expiresAtMs = 0;

  bool valid() const { return !accessToken.isEmpty(); }
  bool expired(qint64 nowMs = 0) const;
};

// Parses a WWW-Authenticate Bearer challenge for resource_metadata="...".
QUrl parseResourceMetadataUrlFromHeader(const QString &wwwAuthenticate);

// Normalizes an OAuth resource identifier (scheme/host case, default ports,
// trailing slash) for audience / metadata comparisons.
QString normalizeResourceUrl(const QString &url);

// SecretStore-backed MCP secrets. Everything lives under one SecretStore key
// ("mcpSecrets"): OAuth tokens keyed by issuer, API keys keyed by server name,
// and migrated sensitive headers keyed by server name + header.
class McpOAuthStore {
public:
  explicit McpOAuthStore(const QString &secretsFile = QString());

  QString secretsFile() const { return secretsFile_; }

  McpOAuthTokens tokensForIssuer(const QString &issuer) const;
  McpOAuthTokens tokensForResource(const QString &resource) const;
  bool saveTokens(const McpOAuthTokens &tokens) const;
  bool removeIssuer(const QString &issuer) const;
  // Removes OAuth tokens, API key, and migrated header secrets for a server.
  bool removeServerSecrets(const QString &serverName, const QString &resourceUrl = QString()) const;

  QString apiKeyForServer(const QString &serverName) const;
  bool setApiKeyForServer(const QString &serverName, const QString &apiKey) const;
  QString secretHeaderForServer(const QString &serverName, const QString &headerName) const;
  bool setSecretHeaderForServer(const QString &serverName, const QString &headerName,
                                const QString &value) const;
  QJsonObject secretHeadersForServer(const QString &serverName) const;

  // Moves plaintext API keys and sensitive header values out of server
  // entries into SecretStore. Returns true when the entries were changed.
  bool migratePlaintextSecrets(QJsonObject *servers, QStringList *warnings = nullptr) const;

private:
  QString secretsFile_;
};

// Interactive OAuth flow and silent token refresh. All network operations are
// asynchronous and report through finished().
class McpOAuthFlow : public QObject {
  Q_OBJECT
public:
  struct Options {
    QString serverName;
    QString serverUrl;
    QString wwwAuthenticate;
    QString transport;
    QString secretsFile; // empty -> paths::secretsFile()
    QString clientMetadataUrl = QStringLiteral(
        "https://mcp.lazyconverter.space/oauth/client-metadata.json");
    QString redirectPath = QStringLiteral("/callback");
    quint16 redirectPort = 0; // 0 picks an ephemeral loopback port
    int callbackTimeoutMs = 180000;
    QString preRegisteredClientId;
    QString preRegisteredClientSecret;
    QStringList scopes;
    // Opens the authorization URL in the system browser. Tests inject a
    // handler that drives the loopback redirect directly.
    std::function<void(const QUrl &)> openBrowser;
  };

  explicit McpOAuthFlow(QObject *parent = nullptr);
  ~McpOAuthFlow() override;

  void start(const Options &options);
  void cancel();

  // Refreshes an existing token grant silently. Emits finished() with the
  // rotated tokens or an error.
  void refresh(const Options &options, const McpOAuthTokens &tokens);

signals:
  void finished(bool ok, const McpOAuthTokens &tokens, const QString &error);

private:
  struct Response {
    int status = 0;
    QByteArray body;
    QByteArray contentType;
    QByteArray location;
    QString networkError;
    bool ok() const { return networkError.isEmpty() && status >= 200 && status < 300; }
  };

  void fail(const QString &error);
  void succeed(const McpOAuthTokens &tokens);
  void resetState();
  bool startLoopback(QString *error);
  void closeLoopback();
  void discoverProtectedResource(const QList<QUrl> &candidates, int index);
  void onProtectedResource(const Response &response, const QList<QUrl> &candidates, int index);
  void discoverAuthorizationServer(const QStringList &issuers, int index);
  void tryAuthorizationMetadata(const QStringList &issuers, int issuerIndex,
                                const QList<QUrl> &candidates, int candidateIndex);
  void onAuthorizationServer(const Response &response, const QStringList &issuers,
                             int issuerIndex, const QList<QUrl> &candidates,
                             int candidateIndex);
  void resolveClient(const McpProtectedResourceMetadata &resource,
                     const McpAuthorizationServerMetadata &metadata);
  void onClientMetadata(const Response &response, const McpProtectedResourceMetadata &resource,
                        const McpAuthorizationServerMetadata &metadata);
  void registerClient(const McpProtectedResourceMetadata &resource,
                      const McpAuthorizationServerMetadata &metadata);
  void onRegisteredClient(const Response &response, const McpProtectedResourceMetadata &resource,
                          const McpAuthorizationServerMetadata &metadata);
  void beginAuthorization(const McpProtectedResourceMetadata &resource,
                          const McpAuthorizationServerMetadata &metadata,
                          const QString &clientId, const QString &clientSecret);
  void onLoopbackConnection();
  void onLoopbackRequest(QTcpSocket *socket);
  void handleAuthorizationCallback(const QUrl &callbackUrl);
  void exchangeCode(const QString &code);
  void sendTokenRequest(const QByteArray &body, bool refreshFlow);
  void onTokenResponse(const Response &response, bool refreshFlow);
  void validateAndSaveTokens(const Response &response, bool refreshFlow);

  void sendJsonRequest(const QByteArray &method, const QUrl &url, const QByteArray &body,
                       const QByteArray &contentType, int timeoutMs,
                       std::function<void(const Response &)> callback,
                       const QByteArray &authorization = QByteArray());

  Options options_;
  McpOAuthStore store_;
  McpProtectedResourceMetadata resourceMetadata_;
  McpAuthorizationServerMetadata serverMetadata_;
  McpOAuthTokens existingTokens_;
  QNetworkAccessManager *network_ = nullptr;
  QTcpServer *loopback_ = nullptr;
  QTimer *callbackTimer_ = nullptr;
  QPointer<QNetworkReply> activeReply_;
  QPointer<QTcpSocket> callbackSocket_;
  QString clientId_;
  QString clientSecret_;
  QString clientAuthMethod_ = QStringLiteral("none");
  QString codeVerifier_;
  QString state_;
  QString redirectUri_;
  bool refreshFlow_ = false;
  bool completed_ = false;
};

} // namespace lazycoder
