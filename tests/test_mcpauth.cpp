#include "agent/mcpauth.h"
#include "agent/mcpclient.h"
#include "agent/mcpmanager.h"
#include "core/settings.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QMap>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

#include <functional>
#include <memory>

using namespace lazycoder;

namespace {

QString b64Url(const QByteArray &data)
{
  return QString::fromLatin1(data.toBase64(QByteArray::Base64UrlEncoding
                                           | QByteArray::OmitTrailingEquals));
}

QByteArray sha256(const QByteArray &data)
{
  return QCryptographicHash::hash(data, QCryptographicHash::Sha256);
}

QString makeJwt(const QString &issuer, const QString &audience)
{
  const QJsonObject header{{QStringLiteral("alg"), QStringLiteral("none")},
                           {QStringLiteral("typ"), QStringLiteral("JWT")}};
  const QJsonObject payload{
      {QStringLiteral("iss"), issuer},
      {QStringLiteral("aud"), audience},
      {QStringLiteral("exp"), static_cast<double>(QDateTime::currentSecsSinceEpoch() + 3600)}};
  return b64Url(QJsonDocument(header).toJson(QJsonDocument::Compact)) + QLatin1Char('.')
      + b64Url(QJsonDocument(payload).toJson(QJsonDocument::Compact)) + QLatin1Char('.');
}

QByteArray jsonBytes(const QJsonObject &object)
{
  return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

class MockHttpServer : public QObject {
  Q_OBJECT
public:
  struct Request {
    QByteArray method;
    QByteArray target;
    QUrl url;
    QMap<QByteArray, QByteArray> headers;
    QByteArray body;
  };
  struct Response {
    int status = 200;
    QByteArray reason = "OK";
    QByteArray contentType = "application/json";
    QByteArray body = "{}";
    QMap<QByteArray, QByteArray> headers;
  };
  using Handler = std::function<Response(const Request &)>;

  explicit MockHttpServer(Handler handler, QObject *parent = nullptr)
      : QObject(parent), handler_(std::move(handler))
  {
    connect(&server_, &QTcpServer::newConnection, this, &MockHttpServer::accept);
  }

  bool listen() { return server_.listen(QHostAddress::LocalHost, 0); }
  quint16 port() const { return server_.serverPort(); }
  QString baseUrl() const
  {
    return QStringLiteral("http://127.0.0.1:%1").arg(port());
  }
  QVector<Request> requests;

private:
  void accept()
  {
    while (QTcpSocket *socket = server_.nextPendingConnection()) {
      connect(socket, &QTcpSocket::readyRead, this, [this, socket] { process(socket); });
      connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
      if (socket->bytesAvailable() > 0) process(socket);
    }
  }

  void process(QTcpSocket *socket)
  {
    QByteArray buffer = socket->property("httpBuffer").toByteArray();
    buffer += socket->readAll();
    socket->setProperty("httpBuffer", buffer);
    const int headerEnd = buffer.indexOf("\r\n\r\n");
    if (headerEnd < 0) return;
    const QList<QByteArray> lines = buffer.left(headerEnd).split('\n');
    if (lines.isEmpty()) return;
    const QList<QByteArray> requestLine = lines.first().trimmed().split(' ');
    if (requestLine.size() < 2) return;
    Request request;
    request.method = requestLine.at(0).toUpper();
    request.target = requestLine.at(1);
    for (int i = 1; i < lines.size(); ++i) {
      const QByteArray line = lines.at(i).trimmed();
      const int colon = line.indexOf(':');
      if (colon > 0)
        request.headers.insert(line.left(colon).trimmed().toLower(),
                               line.mid(colon + 1).trimmed());
    }
    const int contentLength = request.headers.value("content-length").toInt();
    const int bodyStart = headerEnd + 4;
    if (buffer.size() < bodyStart + contentLength) return;
    request.body = buffer.mid(bodyStart, contentLength);
    if (request.target.startsWith("http://") || request.target.startsWith("https://")) {
      request.url = QUrl(QString::fromLatin1(request.target));
    } else {
      request.url = QUrl(baseUrl() + QString::fromLatin1(request.target));
    }
    socket->setProperty("httpBuffer", QByteArray());
    requests.append(request);
    const Response response = handler_(request);
    QByteArray out = "HTTP/1.1 " + QByteArray::number(response.status) + " "
        + response.reason + "\r\n";
    out += "Content-Type: " + response.contentType + "\r\n";
    out += "Content-Length: " + QByteArray::number(response.body.size()) + "\r\n";
    for (auto it = response.headers.constBegin(); it != response.headers.constEnd(); ++it)
      out += it.key() + ": " + it.value() + "\r\n";
    out += "Connection: close\r\n\r\n";
    out += response.body;
    socket->write(out);
    socket->flush();
    socket->disconnectFromHost();
  }

  QTcpServer server_;
  Handler handler_;
};

struct OAuthMcpState {
  QString baseUrl;
  QString resource;
  QString issuer;
  QStringList acceptedTokens;
  QString code;
  QString codeChallenge;
  QString redirectUri;
  QString lastState;
  QString lastClientId;
  QString lastAuth;
  QString initialAccess = QStringLiteral("access-1");
  QString refreshAccess = QStringLiteral("access-2");
  int registerCount = 0;
  int tokenCount = 0;
  int refreshCount = 0;
  int mcpRequests = 0;
  bool metadataResourceMismatch = false;
  bool tokenWrongResource = false;
  bool tokenWrongIssuer = false;
  bool tokenWrongAudience = false;
};

void initOAuthMcpState(const std::shared_ptr<OAuthMcpState> &state, const MockHttpServer &server)
{
  state->baseUrl = server.baseUrl();
  state->resource = state->baseUrl + QStringLiteral("/mcp");
  state->issuer = state->baseUrl;
}

MockHttpServer::Handler makeOAuthMcpHandler(const std::shared_ptr<OAuthMcpState> &state)
{
  return [state](const MockHttpServer::Request &request) {
    MockHttpServer::Response response;
    const QString path = request.url.path();
    const QByteArray authorization = request.headers.value("authorization");
    if (path.startsWith(QStringLiteral("/.well-known/oauth-protected-resource"))) {
      const QString resource = state->metadataResourceMismatch
          ? state->baseUrl + QStringLiteral("/other")
          : state->resource;
      response.body = jsonBytes(
          QJsonObject{{QStringLiteral("resource"), resource},
                      {QStringLiteral("authorization_servers"),
                       QJsonArray{state->issuer}},
                      {QStringLiteral("scopes_supported"),
                       QJsonArray{QStringLiteral("mcp:tools")}}});
      return response;
    }
    if (path.contains(QStringLiteral("oauth-authorization-server"))
        || path.contains(QStringLiteral("openid-configuration"))) {
      response.body = jsonBytes(
          QJsonObject{{QStringLiteral("issuer"), state->issuer},
                      {QStringLiteral("authorization_endpoint"),
                       state->baseUrl + QStringLiteral("/authorize")},
                      {QStringLiteral("token_endpoint"),
                       state->baseUrl + QStringLiteral("/token")},
                      {QStringLiteral("registration_endpoint"),
                       state->baseUrl + QStringLiteral("/register")},
                      {QStringLiteral("code_challenge_methods_supported"),
                       QJsonArray{QStringLiteral("S256")}},
                      {QStringLiteral("authorization_response_iss_parameter_supported"), true}});
      return response;
    }
    if (path == QStringLiteral("/oauth/client-metadata.json")) {
      response.body = jsonBytes(QJsonObject{{QStringLiteral("client_id"),
                                             QStringLiteral("cimd-client")}});
      return response;
    }
    if (path == QStringLiteral("/register") && request.method == QByteArrayLiteral("POST")) {
      ++state->registerCount;
      response.status = 201;
      response.reason = "Created";
      response.body = jsonBytes(
          QJsonObject{{QStringLiteral("client_id"), QStringLiteral("dcr-client")},
                      {QStringLiteral("token_endpoint_auth_method"), QStringLiteral("none")}});
      return response;
    }
    if (path == QStringLiteral("/token") && request.method == QByteArrayLiteral("POST")) {
      ++state->tokenCount;
      const QUrlQuery form(QString::fromLatin1(request.body));
      const QString grant = form.queryItemValue(QStringLiteral("grant_type"));
      QString accessToken = state->initialAccess;
      QString returnedRefresh = QStringLiteral("refresh-1");
      if (grant == QStringLiteral("refresh_token")) {
        ++state->refreshCount;
        if (form.queryItemValue(QStringLiteral("refresh_token")) != QStringLiteral("refresh-1")) {
          response.status = 400;
          response.reason = "Bad Request";
          response.body = jsonBytes(QJsonObject{{QStringLiteral("error"),
                                                 QStringLiteral("invalid_grant")}});
          return response;
        }
        accessToken = state->refreshAccess;
        returnedRefresh.clear(); // omit to verify the existing refresh token is kept
        if (form.queryItemValue(QStringLiteral("client_id")) != state->lastClientId
            && !form.queryItemValue(QStringLiteral("client_id")).isEmpty()) {
          // client id from stored tokens is fine as long as it is one we issued.
          if (form.queryItemValue(QStringLiteral("client_id"))
              != QStringLiteral("dcr-client")) {
            response.status = 400;
            response.body = jsonBytes(QJsonObject{{QStringLiteral("error"),
                                                   QStringLiteral("invalid_client")}});
            return response;
          }
        }
      } else {
        if (state->code.isEmpty() || form.queryItemValue(QStringLiteral("code")) != state->code) {
          response.status = 400;
          response.body = jsonBytes(QJsonObject{{QStringLiteral("error"),
                                                 QStringLiteral("invalid_grant")}});
          return response;
        }
        const QByteArray verifier = form.queryItemValue(
            QStringLiteral("code_verifier")).toLatin1();
        if (state->codeChallenge.isEmpty()
            || b64Url(sha256(verifier)) != state->codeChallenge) {
          response.status = 400;
          response.body = jsonBytes(QJsonObject{{QStringLiteral("error"),
                                                 QStringLiteral("invalid_grant")},
                                                {QStringLiteral("error_description"),
                                                 QStringLiteral("PKCE verification failed")}});
          return response;
        }
        if (!state->redirectUri.isEmpty()
            && form.queryItemValue(QStringLiteral("redirect_uri")) != state->redirectUri) {
          response.status = 400;
          response.body = jsonBytes(QJsonObject{{QStringLiteral("error"),
                                                 QStringLiteral("invalid_grant")}});
          return response;
        }
      }
      QJsonObject body{
          {QStringLiteral("access_token"), accessToken},
          {QStringLiteral("token_type"), QStringLiteral("Bearer")},
          {QStringLiteral("expires_in"), 3600},
          {QStringLiteral("resource"), state->resource},
          {QStringLiteral("iss"), state->issuer}};
      if (!returnedRefresh.isEmpty()) body[QStringLiteral("refresh_token")] = returnedRefresh;
      if (state->tokenWrongResource)
        body[QStringLiteral("resource")] = state->baseUrl + QStringLiteral("/wrong");
      if (state->tokenWrongIssuer)
        body[QStringLiteral("iss")] = QStringLiteral("http://127.0.0.1:1/bad");
      if (state->tokenWrongAudience)
        body[QStringLiteral("access_token")] = makeJwt(state->issuer,
                                                       state->baseUrl + QStringLiteral("/wrong"));
      response.body = jsonBytes(body);
      return response;
    }
    if (path == QStringLiteral("/mcp")) {
      ++state->mcpRequests;
      state->lastAuth = QString::fromLatin1(authorization);
      if (!state->acceptedTokens.contains(QString::fromLatin1(authorization))) {
        response.status = 401;
        response.reason = "Unauthorized";
        response.headers.insert("WWW-Authenticate",
            "Bearer resource_metadata=\"" + state->baseUrl.toLatin1()
                + "/.well-known/oauth-protected-resource\"");
        response.body = jsonBytes(QJsonObject{{QStringLiteral("error"),
                                               QStringLiteral("unauthorized")}});
        return response;
      }
      QJsonParseError parseError;
      const QJsonDocument doc = QJsonDocument::fromJson(request.body, &parseError);
      if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        response.status = 400;
        response.body = jsonBytes(QJsonObject{{QStringLiteral("error"),
                                               QStringLiteral("bad json")}});
        return response;
      }
      const QJsonObject message = doc.object();
      const QString method = message.value(QStringLiteral("method")).toString();
      if (!message.contains(QStringLiteral("id"))) {
        response.status = 202;
        response.reason = "Accepted";
        response.body.clear();
        return response;
      }
      QJsonObject result;
      if (method == QStringLiteral("server/discover")) {
        result = QJsonObject{
            {QStringLiteral("protocolVersion"), QStringLiteral("2026-07-28")},
            {QStringLiteral("capabilities"), QJsonObject{{QStringLiteral("tools"), QJsonObject{}}}},
            {QStringLiteral("serverInfo"),
             QJsonObject{{QStringLiteral("name"), QStringLiteral("mock")},
                         {QStringLiteral("version"), QStringLiteral("1.0")}}}};
      } else if (method == QStringLiteral("tools/list")) {
        result = QJsonObject{{QStringLiteral("tools"),
                              QJsonArray{QJsonObject{
                                  {QStringLiteral("name"), QStringLiteral("echo")},
                                  {QStringLiteral("description"), QStringLiteral("Echo input")},
                                  {QStringLiteral("inputSchema"),
                                   QJsonObject{{QStringLiteral("type"),
                                                QStringLiteral("object")}}}}}}};
      } else {
        result = QJsonObject{};
      }
      response.body = jsonBytes(
          QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                      {QStringLiteral("id"), message.value(QStringLiteral("id"))},
                      {QStringLiteral("result"), result}});
      return response;
    }
    response.status = 404;
    response.reason = "Not Found";
    response.body = jsonBytes(QJsonObject{{QStringLiteral("error"), QStringLiteral("not found")}});
    return response;
  };
}

void driveAuthorization(const QUrl &url, OAuthMcpState *state, bool wrongState = false,
                        bool wrongIssuer = false)
{
  const QUrlQuery query(url);
  state->lastClientId = query.queryItemValue(QStringLiteral("client_id"));
  state->lastState = query.queryItemValue(QStringLiteral("state"));
  state->codeChallenge =
      query.queryItemValue(QStringLiteral("code_challenge"));
  state->redirectUri = query.queryItemValue(QStringLiteral("redirect_uri"));
  state->code = QStringLiteral("code-123");
  QUrl callback(state->redirectUri);
  QUrlQuery callbackQuery;
  callbackQuery.addQueryItem(QStringLiteral("code"), state->code);
  callbackQuery.addQueryItem(QStringLiteral("state"),
                             wrongState ? QStringLiteral("bad-state") : state->lastState);
  callbackQuery.addQueryItem(QStringLiteral("iss"),
                             wrongIssuer ? QStringLiteral("http://127.0.0.1:1/bad")
                                         : state->issuer);
  callback.setQuery(callbackQuery);
  auto *network = new QNetworkAccessManager();
  QObject::connect(network, &QNetworkAccessManager::finished, network,
                   &QObject::deleteLater);
  network->get(QNetworkRequest(callback));
}

McpOAuthFlow::Options baseFlowOptions(const QString &serverUrl, const QString &secretsFile)
{
  McpOAuthFlow::Options options;
  options.serverName = QStringLiteral("remote");
  options.serverUrl = serverUrl;
  options.secretsFile = secretsFile;
  options.clientMetadataUrl.clear();
  options.callbackTimeoutMs = 5000;
  return options;
}

struct FlowRun {
  bool done = false;
  bool ok = false;
  McpOAuthTokens tokens;
  QString error;
};

void startFlow(McpOAuthFlow &flow, const QUrl &url, OAuthMcpState *state,
               const McpOAuthFlow::Options &options, FlowRun *run, bool wrongState = false,
               bool wrongIssuer = false)
{
  McpOAuthFlow::Options opts = options;
  opts.openBrowser = [state, wrongState, wrongIssuer](const QUrl &authUrl) {
    driveAuthorization(authUrl, state, wrongState, wrongIssuer);
  };
  QObject::connect(&flow, &McpOAuthFlow::finished, &flow,
                   [run](bool ok, const McpOAuthTokens &tokens, const QString &error) {
                     run->done = true;
                     run->ok = ok;
                     run->tokens = tokens;
                     run->error = error;
                   });
  flow.start(opts);
}

} // namespace

class TestMcpAuth : public QObject {
  Q_OBJECT
private slots:
  void parsesChallengesAndNormalizesResources()
  {
    const QUrl quoted = parseResourceMetadataUrlFromHeader(
        QStringLiteral("Bearer resource_metadata=\"https://example.test/.well-known/oauth-protected-resource\""));
    QCOMPARE(quoted.toString(),
             QStringLiteral("https://example.test/.well-known/oauth-protected-resource"));
    const QUrl bare = parseResourceMetadataUrlFromHeader(
        QStringLiteral("Bearer realm=\"x\", resource_metadata=https://example.test/meta"));
    QCOMPARE(bare.toString(), QStringLiteral("https://example.test/meta"));
    // Plain http is only accepted for loopback resources.
    QVERIFY(!parseResourceMetadataUrlFromHeader(
                 QStringLiteral("Bearer resource_metadata=\"http://example.test/meta\"")).isValid());
    QVERIFY(parseResourceMetadataUrlFromHeader(
                QStringLiteral("Bearer resource_metadata=\"http://127.0.0.1:8080/meta\"")).isValid());
    QCOMPARE(normalizeResourceUrl(QStringLiteral("HTTPS://Example.TEST:443/mcp/")),
             QStringLiteral("https://example.test/mcp"));
    QCOMPARE(normalizeResourceUrl(QStringLiteral("http://127.0.0.1:80/mcp")),
             QStringLiteral("http://127.0.0.1/mcp"));
  }

  void migrationAndSecretResolution()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString secretsFile = dir.filePath(QStringLiteral("secrets.json"));
    // Preserve unrelated secrets across writes.
    SecretStore::put(QStringLiteral("otherKey"), QStringLiteral("keep-me"), secretsFile);

    McpOAuthStore store(secretsFile);
    QJsonObject servers;
    servers.insert(QStringLiteral("a"),
                   QJsonObject{{QStringLiteral("url"), QStringLiteral("https://a.test/mcp")},
                               {QStringLiteral("apiKey"), QStringLiteral("sk-a")},
                               {QStringLiteral("headers"),
                                QJsonObject{{QStringLiteral("Authorization"),
                                             QStringLiteral("Bearer direct")},
                                            {QStringLiteral("X-API-Key"),
                                             QStringLiteral("key-2")},
                                            {QStringLiteral("X-Custom"),
                                             QStringLiteral("plain")}}}});
    servers.insert(QStringLiteral("b"),
                   QJsonObject{{QStringLiteral("url"), QStringLiteral("https://b.test/mcp")},
                               {QStringLiteral("auth"),
                                QJsonObject{{QStringLiteral("type"), QStringLiteral("api-key")},
                                            {QStringLiteral("header"), QStringLiteral("X-API-Key")},
                                            {QStringLiteral("key"), QStringLiteral("sk-b")}}}});
    QStringList warnings;
    QVERIFY(store.migratePlaintextSecrets(&servers, &warnings));
    QVERIFY(!warnings.isEmpty());

    const QJsonObject a = servers.value(QStringLiteral("a")).toObject();
    QVERIFY(!a.contains(QStringLiteral("apiKey")));
    QCOMPARE(a.value(QStringLiteral("authType")).toString(), QStringLiteral("api-key"));
    const QJsonObject aHeaders = a.value(QStringLiteral("headers")).toObject();
    QVERIFY(!aHeaders.contains(QStringLiteral("Authorization")));
    QVERIFY(!aHeaders.contains(QStringLiteral("X-API-Key")));
    QCOMPARE(aHeaders.value(QStringLiteral("X-Custom")).toString(), QStringLiteral("plain"));
    QVERIFY(a.value(QStringLiteral("secretHeaders")).toArray().contains(
        QStringLiteral("Authorization")));
    QCOMPARE(store.apiKeyForServer(QStringLiteral("a")), QStringLiteral("sk-a"));
    QCOMPARE(store.secretHeaderForServer(QStringLiteral("a"), QStringLiteral("Authorization")),
             QStringLiteral("Bearer direct"));
    QCOMPARE(store.secretHeaderForServer(QStringLiteral("a"), QStringLiteral("X-API-Key")),
             QStringLiteral("key-2"));

    const QJsonObject b = servers.value(QStringLiteral("b")).toObject();
    const QJsonObject bAuth = b.value(QStringLiteral("auth")).toObject();
    QVERIFY(!bAuth.contains(QStringLiteral("key")));
    QCOMPARE(bAuth.value(QStringLiteral("type")).toString(), QStringLiteral("api-key"));
    QCOMPARE(store.apiKeyForServer(QStringLiteral("b")), QStringLiteral("sk-b"));

    // Resolved configs augment direct headers with stored secrets and api keys.
    const QVector<McpServerConfig> configs = McpServerConfig::fromSettings(servers, secretsFile);
    QCOMPARE(configs.size(), 2);
    const McpServerConfig configA = configs.first();
    QCOMPARE(configA.headers.value(QStringLiteral("X-Custom")).toString(),
             QStringLiteral("plain"));
    QCOMPARE(configA.headers.value(QStringLiteral("X-API-Key")).toString(),
             QStringLiteral("key-2"));
    QCOMPARE(configA.headers.value(QStringLiteral("Authorization")).toString(),
             QStringLiteral("Bearer sk-a"));
    const McpServerConfig configB = configs.last();
    QCOMPARE(configB.headers.value(QStringLiteral("X-API-Key")).toString(),
             QStringLiteral("sk-b"));

    // Explicit header/prefix and OAuth token resolution.
    McpServerConfig custom;
    custom.name = QStringLiteral("c");
    custom.url = QStringLiteral("https://c.test/mcp");
    custom.authType = QStringLiteral("api-key");
    custom.apiKeyHeader = QStringLiteral("Authorization");
    custom.apiKeyPrefix = QStringLiteral("Token ");
    QVERIFY(store.setApiKeyForServer(QStringLiteral("c"), QStringLiteral("abc")));
    custom.resolveSecrets(secretsFile);
    QCOMPARE(custom.headers.value(QStringLiteral("Authorization")).toString(),
             QStringLiteral("Token abc"));

    McpOAuthTokens tokens;
    tokens.issuer = QStringLiteral("https://auth.test");
    tokens.resource = QStringLiteral("https://c.test/mcp");
    tokens.serverName = QStringLiteral("c");
    tokens.accessToken = QStringLiteral("oauth-token");
    tokens.refreshToken = QStringLiteral("refresh");
    tokens.tokenEndpoint = QStringLiteral("https://auth.test/token");
    QVERIFY(store.saveTokens(tokens));
    McpServerConfig oauthConfig;
    oauthConfig.name = QStringLiteral("c");
    oauthConfig.url = QStringLiteral("https://c.test/mcp");
    oauthConfig.authType = QStringLiteral("oauth");
    oauthConfig.resolveSecrets(secretsFile);
    QCOMPARE(oauthConfig.oauthTokens.accessToken, QStringLiteral("oauth-token"));
    QCOMPARE(oauthConfig.headers.value(QStringLiteral("Authorization")).toString(),
             QStringLiteral("Bearer oauth-token"));
    QVERIFY(McpOAuthTokens{}.expired(1000) == false);
    tokens.expiresAtMs = 100;
    QVERIFY(tokens.expired(1000));

    // Removal clears OAuth tokens, API keys and secret headers without
    // touching unrelated servers or secrets.
    QVERIFY(store.setSecretHeaderForServer(QStringLiteral("c"), QStringLiteral("X-Secret"),
                                           QStringLiteral("hidden")));
    QVERIFY(store.setApiKeyForServer(QStringLiteral("keep"), QStringLiteral("keep-key")));
    QVERIFY(store.removeServerSecrets(QStringLiteral("c"),
                                      QStringLiteral("https://c.test/mcp")));
    QVERIFY(store.tokensForResource(QStringLiteral("https://c.test/mcp")).accessToken.isEmpty());
    QVERIFY(store.apiKeyForServer(QStringLiteral("c")).isEmpty());
    QVERIFY(store.secretHeaderForServer(QStringLiteral("c"), QStringLiteral("X-Secret")).isEmpty());
    QCOMPARE(store.apiKeyForServer(QStringLiteral("keep")), QStringLiteral("keep-key"));
    QCOMPARE(SecretStore::get(QStringLiteral("otherKey"), secretsFile),
             QStringLiteral("keep-me"));
  }

  void oauthFlowRegistrationOrderPkceRefreshAndValidation()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString secretsFile = dir.filePath(QStringLiteral("secrets.json"));
    auto state = std::make_shared<OAuthMcpState>();
    MockHttpServer server(makeOAuthMcpHandler(state));
    QVERIFY(server.listen());
    initOAuthMcpState(state, server);

    // 1. DCR -> PKCE S256 -> loopback callback -> token exchange.
    {
      McpOAuthFlow flow;
      FlowRun run;
      startFlow(flow, QUrl(state->resource), state.get(),
                baseFlowOptions(state->resource, secretsFile), &run);
      QTRY_VERIFY_WITH_TIMEOUT(run.done, 8000);
      QVERIFY2(run.ok, qPrintable(run.error));
      QCOMPARE(state->registerCount, 1);
      QCOMPARE(state->lastClientId, QStringLiteral("dcr-client"));
      QCOMPARE(state->tokenCount, 1);
      QCOMPARE(run.tokens.accessToken, QStringLiteral("access-1"));
      QCOMPARE(run.tokens.refreshToken, QStringLiteral("refresh-1"));
      QCOMPARE(run.tokens.issuer, state->issuer);
      QCOMPARE(run.tokens.resource, state->resource);
      QVERIFY(run.tokens.expiresAtMs > QDateTime::currentMSecsSinceEpoch());
      QVERIFY(!state->codeChallenge.isEmpty());
      McpOAuthStore store(secretsFile);
      QCOMPARE(store.tokensForResource(state->resource).accessToken, QStringLiteral("access-1"));
      QCOMPARE(store.tokensForIssuer(state->issuer).refreshToken, QStringLiteral("refresh-1"));
    }

    // 2. Silent refresh rotates the access token and keeps the refresh token.
    {
      McpOAuthStore store(secretsFile);
      const McpOAuthTokens stored = store.tokensForResource(state->resource);
      McpOAuthFlow flow;
      FlowRun run;
      QObject::connect(&flow, &McpOAuthFlow::finished, &flow,
                       [&run](bool ok, const McpOAuthTokens &tokens, const QString &error) {
                         run.done = true;
                         run.ok = ok;
                         run.tokens = tokens;
                         run.error = error;
                       });
      flow.refresh(baseFlowOptions(state->resource, secretsFile), stored);
      QTRY_VERIFY_WITH_TIMEOUT(run.done, 8000);
      QVERIFY2(run.ok, qPrintable(run.error));
      QCOMPARE(state->refreshCount, 1);
      QCOMPARE(run.tokens.accessToken, QStringLiteral("access-2"));
      QCOMPARE(run.tokens.refreshToken, QStringLiteral("refresh-1"));
      QCOMPARE(store.tokensForResource(state->resource).accessToken, QStringLiteral("access-2"));
      QCOMPARE(state->registerCount, 1);
    }

    // 3. Stored client is reused before CIMD/DCR.
    {
      McpOAuthFlow flow;
      FlowRun run;
      startFlow(flow, QUrl(state->resource), state.get(),
                baseFlowOptions(state->resource, secretsFile), &run);
      QTRY_VERIFY_WITH_TIMEOUT(run.done, 8000);
      QVERIFY2(run.ok, qPrintable(run.error));
      QCOMPARE(state->registerCount, 1);
      QCOMPARE(state->lastClientId, QStringLiteral("dcr-client"));
    }

    // 4. Client metadata document (CIMD) is preferred over DCR.
    {
      state->registerCount = 0;
      QDir().mkpath(dir.filePath(QStringLiteral("cimd")));
      const QString cimdSecrets =
          dir.filePath(QStringLiteral("cimd/secrets.json"));
      McpOAuthFlow::Options options =
          baseFlowOptions(state->resource, cimdSecrets);
      options.clientMetadataUrl = state->baseUrl + QStringLiteral("/oauth/client-metadata.json");
      McpOAuthFlow flow;
      FlowRun run;
      startFlow(flow, QUrl(state->resource), state.get(), options, &run);
      QTRY_VERIFY_WITH_TIMEOUT(run.done, 8000);
      QVERIFY2(run.ok, qPrintable(run.error));
      QCOMPARE(state->registerCount, 0);
      QCOMPARE(state->lastClientId, QStringLiteral("cimd-client"));
    }

    // 5. Pre-registered client ID wins over everything else.
    {
      state->registerCount = 0;
      QDir().mkpath(dir.filePath(QStringLiteral("pre")));
      const QString preSecrets = dir.filePath(QStringLiteral("pre/secrets.json"));
      McpOAuthFlow::Options options = baseFlowOptions(state->resource, preSecrets);
      options.clientMetadataUrl = state->baseUrl + QStringLiteral("/oauth/client-metadata.json");
      options.preRegisteredClientId = QStringLiteral("pre-client");
      McpOAuthFlow flow;
      FlowRun run;
      startFlow(flow, QUrl(state->resource), state.get(), options, &run);
      QTRY_VERIFY_WITH_TIMEOUT(run.done, 8000);
      QVERIFY2(run.ok, qPrintable(run.error));
      QCOMPARE(state->registerCount, 0);
      QCOMPARE(state->lastClientId, QStringLiteral("pre-client"));
    }

    // 6. Validation failures: state mismatch, issuer mismatch, metadata
    // resource mismatch, token resource/issuer/audience mismatch.
    const auto expectFailure = [&](const QString &label, const QString &secretsName,
                                   const std::function<void(McpOAuthFlow::Options &)> &configure,
                                   bool wrongState, bool wrongIssuer, bool metadataMismatch,
                                   bool tokenWrongResource, bool tokenWrongIssuer,
                                   bool tokenWrongAudience, const QString &errorNeedle) {
      state->metadataResourceMismatch = metadataMismatch;
      state->tokenWrongResource = tokenWrongResource;
      state->tokenWrongIssuer = tokenWrongIssuer;
      state->tokenWrongAudience = tokenWrongAudience;
      const QString subdir = dir.filePath(QStringLiteral("case-") + label);
      QDir().mkpath(subdir);
      McpOAuthFlow::Options options =
          baseFlowOptions(state->resource, subdir + QStringLiteral("/secrets.json"));
      if (configure) configure(options);
      McpOAuthFlow flow;
      FlowRun run;
      startFlow(flow, QUrl(state->resource), state.get(), options, &run, wrongState, wrongIssuer);
      QTRY_VERIFY_WITH_TIMEOUT(run.done, 8000);
      QVERIFY2(!run.ok, qPrintable(label));
      QVERIFY2(!run.error.isEmpty(), qPrintable(label));
      QVERIFY2(run.error.contains(errorNeedle, Qt::CaseInsensitive),
               qPrintable(label + QStringLiteral(": ") + run.error));
    };
    expectFailure(QStringLiteral("state"), QStringLiteral("state-secrets.json"), {}, true, false,
                  false, false, false, false, QStringLiteral("state"));
    expectFailure(QStringLiteral("issuer"), QStringLiteral("iss-secrets.json"), {}, false, true,
                  false, false, false, false, QStringLiteral("issuer"));
    expectFailure(QStringLiteral("metadata"), QStringLiteral("meta-secrets.json"), {}, false,
                  false, true, false, false, false, QStringLiteral("Protected resource"));
    state->metadataResourceMismatch = false;
    expectFailure(QStringLiteral("token resource"), QStringLiteral("res-secrets.json"), {}, false,
                  false, false, true, false, false, QStringLiteral("different resource"));
    expectFailure(QStringLiteral("token issuer"), QStringLiteral("tiss-secrets.json"), {}, false,
                  false, false, false, true, false, QStringLiteral("issuer does not match"));
    expectFailure(QStringLiteral("token audience"), QStringLiteral("aud-secrets.json"), {}, false,
                  false, false, false, false, true, QStringLiteral("audience does not match"));
  }

  void managerRefreshesOn401AndRemovesSecrets()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString secretsFile = dir.filePath(QStringLiteral("secrets.json"));
    auto state = std::make_shared<OAuthMcpState>();
    state->acceptedTokens << QStringLiteral("Bearer access-2");
    MockHttpServer server(makeOAuthMcpHandler(state));
    QVERIFY(server.listen());
    initOAuthMcpState(state, server);

    McpOAuthStore store(secretsFile);
    McpOAuthTokens tokens;
    tokens.issuer = state->issuer;
    tokens.resource = state->resource;
    tokens.serverName = QStringLiteral("remote");
    tokens.accessToken = QStringLiteral("stale-token");
    tokens.refreshToken = QStringLiteral("refresh-1");
    tokens.tokenEndpoint = state->issuer + QStringLiteral("/token");
    tokens.clientId = QStringLiteral("dcr-client");
    tokens.tokenAuthMethod = QStringLiteral("none");
    tokens.expiresAtMs = QDateTime::currentMSecsSinceEpoch() + 3600000;
    QVERIFY(store.saveTokens(tokens));
    QVERIFY(store.setApiKeyForServer(QStringLiteral("remote"), QStringLiteral("key-1")));
    QVERIFY(store.setSecretHeaderForServer(QStringLiteral("remote"), QStringLiteral("X-Secret"),
                                           QStringLiteral("hidden")));
    QVERIFY(store.setApiKeyForServer(QStringLiteral("other"), QStringLiteral("keep")));

    McpManager manager(QJsonObject{{QStringLiteral("remote"),
                                   QJsonObject{{QStringLiteral("url"), state->resource},
                                               {QStringLiteral("authType"),
                                                QStringLiteral("oauth")}}}});
    manager.setSecretsFile(secretsFile);
    manager.setClientMetadataUrl(QString());
    manager.start();
    QTRY_VERIFY_WITH_TIMEOUT(manager.serverStatus(QStringLiteral("remote"))
                                 == QStringLiteral("ready"),
                             10000);
    QTRY_VERIFY_WITH_TIMEOUT(manager.knows(QStringLiteral("remote__echo")), 10000);
    QCOMPARE(state->refreshCount, 1);
    QCOMPARE(state->lastAuth, QStringLiteral("Bearer access-2"));
    QCOMPARE(store.tokensForResource(state->resource).accessToken, QStringLiteral("access-2"));
    QVERIFY(manager.client(QStringLiteral("remote")) != nullptr);

    manager.setServers(QJsonObject{});
    QTRY_VERIFY_WITH_TIMEOUT(!manager.serverNames().contains(QStringLiteral("remote")), 5000);
    QVERIFY(store.tokensForResource(state->resource).accessToken.isEmpty());
    QVERIFY(store.apiKeyForServer(QStringLiteral("remote")).isEmpty());
    QVERIFY(store.secretHeaderForServer(QStringLiteral("remote"), QStringLiteral("X-Secret")).isEmpty());
    QCOMPARE(store.apiKeyForServer(QStringLiteral("other")), QStringLiteral("keep"));
    manager.stop();
  }

  void managerInteractiveSignInOnNeedsAuth()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString secretsFile = dir.filePath(QStringLiteral("secrets.json"));
    auto state = std::make_shared<OAuthMcpState>();
    state->acceptedTokens << QStringLiteral("Bearer access-1");
    MockHttpServer server(makeOAuthMcpHandler(state));
    QVERIFY(server.listen());
    initOAuthMcpState(state, server);

    McpManager manager(QJsonObject{{QStringLiteral("remote"),
                                    QJsonObject{{QStringLiteral("url"), state->resource},
                                                {QStringLiteral("authType"),
                                                 QStringLiteral("oauth")}}}});
    manager.setSecretsFile(secretsFile);
    manager.setClientMetadataUrl(QString());
    manager.setBrowserOpener([state](const QUrl &url) {
      driveAuthorization(url, state.get());
    });
    manager.start();
    QTRY_COMPARE_WITH_TIMEOUT(manager.serverStatus(QStringLiteral("remote")),
                              QStringLiteral("needs-auth"), 8000);
    QVERIFY(manager.serverError(QStringLiteral("remote")).isEmpty() || true);
    QVERIFY(manager.knows(QStringLiteral("remote__echo")) == false);

    bool authDone = false;
    bool authOk = false;
    QString authError;
    connect(&manager, &McpManager::authFinished, this,
            [&](const QString &server, bool ok, const QString &error) {
              if (server != QStringLiteral("remote")) return;
              authDone = true;
              authOk = ok;
              authError = error;
            });
    manager.authenticateServer(QStringLiteral("remote"));
    QTRY_VERIFY_WITH_TIMEOUT(authDone, 10000);
    QVERIFY2(authOk, qPrintable(authError));
    QCOMPARE(state->registerCount, 1);
    QCOMPARE(state->tokenCount, 1);
    QTRY_VERIFY_WITH_TIMEOUT(manager.serverStatus(QStringLiteral("remote"))
                                 == QStringLiteral("ready"),
                             10000);
    QTRY_VERIFY_WITH_TIMEOUT(manager.knows(QStringLiteral("remote__echo")), 10000);
    McpOAuthStore store(secretsFile);
    QCOMPARE(store.tokensForResource(state->resource).accessToken, QStringLiteral("access-1"));
    manager.stop();
  }

  void managerApiKeyAuthAndPerServerResolution()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString secretsFile = dir.filePath(QStringLiteral("secrets.json"));
    auto state = std::make_shared<OAuthMcpState>();
    state->acceptedTokens << QStringLiteral("Bearer secret-key");
    MockHttpServer server(makeOAuthMcpHandler(state));
    QVERIFY(server.listen());
    initOAuthMcpState(state, server);

    McpOAuthStore store(secretsFile);
    QVERIFY(store.setApiKeyForServer(QStringLiteral("remote"), QStringLiteral("secret-key")));
    McpManager manager(QJsonObject{{QStringLiteral("remote"),
                                    QJsonObject{{QStringLiteral("url"), state->resource},
                                                {QStringLiteral("authType"),
                                                 QStringLiteral("api-key")}}}});
    manager.setSecretsFile(secretsFile);
    manager.start();
    QTRY_VERIFY_WITH_TIMEOUT(manager.serverStatus(QStringLiteral("remote"))
                                 == QStringLiteral("ready"),
                             10000);
    QTRY_VERIFY_WITH_TIMEOUT(manager.knows(QStringLiteral("remote__echo")), 10000);
    QCOMPARE(state->lastAuth, QStringLiteral("Bearer secret-key"));
    manager.stop();
  }

  void clientEmitsAuthRequiredOn401()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString secretsFile = dir.filePath(QStringLiteral("secrets.json"));
    auto state = std::make_shared<OAuthMcpState>();
    MockHttpServer server(makeOAuthMcpHandler(state));
    QVERIFY(server.listen());
    initOAuthMcpState(state, server);

    McpServerConfig config;
    config.name = QStringLiteral("unauth");
    config.url = state->resource;
    config.authType = QStringLiteral("oauth");
    config.resolveSecrets(secretsFile);
    McpClient client(config);
    QString challenge;
    bool authSignal = false;
    int failedCalls = 0;
    connect(&client, &McpClient::authRequired, this,
            [&](const QString &server, const QString &value) {
              if (server != QStringLiteral("unauth")) return;
              authSignal = true;
              challenge = value;
            });
    connect(&client, &McpClient::failed, this, [&](const QString &, const QString &) {
      ++failedCalls;
    });
    client.start();
    QTRY_VERIFY_WITH_TIMEOUT(authSignal, 8000);
    QVERIFY(challenge.contains(QStringLiteral("resource_metadata=")));
    QCOMPARE(client.status(), QStringLiteral("needs-auth"));
    QVERIFY(!client.ready());
    // No legacy fallback loop: only the discovery request hit the server.
    QCOMPARE(state->mcpRequests, 1);
    QCOMPARE(failedCalls, 0);
    client.stop();
  }

  void settingsLoadMigratesPlaintextMcpSecrets()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QByteArray previous = qgetenv("LAZYCODER_USER_DATA");
    qputenv("LAZYCODER_USER_DATA", dir.path().toUtf8());
    const auto restore = [&] {
      if (previous.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
      else qputenv("LAZYCODER_USER_DATA", previous);
    };
    const QString settingsFile = dir.filePath(QStringLiteral("settings.json"));
    QFile file(settingsFile);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(jsonBytes(QJsonObject{
        {QStringLiteral("mcpServers"),
         QJsonObject{{QStringLiteral("remote"),
                      QJsonObject{{QStringLiteral("url"), QStringLiteral("https://r.test/mcp")},
                                  {QStringLiteral("apiKey"), QStringLiteral("sk-plain")},
                                  {QStringLiteral("headers"),
                                   QJsonObject{{QStringLiteral("Authorization"),
                                                QStringLiteral("Bearer h")}}}}}}}}));
    file.close();
    const AppSettings loaded = AppSettings::load(settingsFile);
    restore();
    const QJsonObject entry = loaded.mcpServers.value(QStringLiteral("remote")).toObject();
    QVERIFY(!entry.contains(QStringLiteral("apiKey")));
    QVERIFY(!entry.value(QStringLiteral("headers")).toObject().contains(
        QStringLiteral("Authorization")));
    McpOAuthStore store(dir.filePath(QStringLiteral("secrets.json")));
    QCOMPARE(store.apiKeyForServer(QStringLiteral("remote")), QStringLiteral("sk-plain"));
    QCOMPARE(store.secretHeaderForServer(QStringLiteral("remote"), QStringLiteral("Authorization")),
             QStringLiteral("Bearer h"));
  }
};

QTEST_GUILESS_MAIN(TestMcpAuth)
#include "test_mcpauth.moc"
