// MCP client: JSON-RPC 2.0 over stdio, Streamable HTTP and legacy HTTP+SSE.
// Speaks the stateless 2026-07-28 protocol when a server supports it and
// falls back to 2025-11-25 and older initialize-based servers. Used to bring
// external tool servers into the native agent without any JavaScript runtime.
#pragma once

#include "agent/mcpauth.h"
#include "agent/tools.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QProcess>
#include <QSet>
#include <QTimer>

#include <functional>
#include <memory>

class QNetworkAccessManager;
class QNetworkReply;

namespace lazycoder {

struct McpServerConfig {
  QString name;
  QString command;
  QStringList args;
  QJsonObject env;
  // HTTP transport: when url is set the stdio process is not used.
  QString url;
  QJsonObject headers;
  QString transport; // "", "stdio", "http", "streamable-http", "sse"
  QString cwd;

  // Authorization settings. Secrets (API keys, sensitive headers, OAuth
  // tokens) never need to live in settings.json; resolveSecrets() augments
  // `headers` from the SecretStore while preserving direct header values.
  QString authType; // "", "oauth", "api-key", "bearer", "none"
  QString apiKeyHeader;
  QString apiKeyPrefix;
  QStringList secretHeaders;
  QString legacyApiKey; // plaintext fallback for configs not yet migrated
  QString oauthClientId;
  QString oauthClientSecret;
  QStringList oauthScopes;
  QString oauthVendor;
  QString oauthRegistrationUrl;
  bool oauthClientApprovalRequired = false;
  QString apiKeyUrl;
  McpOAuthTokens oauthTokens;

  bool isHttp() const { return !url.trimmed().isEmpty(); }
  bool isSse() const
  {
    const QString mode = transport.trimmed().toLower();
    return isHttp() && (mode == QStringLiteral("sse") || mode == QStringLiteral("http+sse"));
  }
  void resolveSecrets(const QString &secretsFile = QString());
  static QVector<McpServerConfig> fromSettings(const QJsonObject &servers,
                                               const QString &secretsFile = QString());
};

struct McpTool {
  QString server;
  QString name;
  // Unique, sanitized name exposed to models and the bridge. Empty until
  // McpManager assigns one; qualifiedName() falls back to server__name.
  QString exposedName;
  QString title;
  QString description;
  QJsonObject inputSchema;
  QJsonObject outputSchema;

  QString qualifiedName() const
  {
    return exposedName.isEmpty() ? server + QStringLiteral("__") + name : exposedName;
  }
};

struct McpResource {
  QString uri;
  QString name;
  QString title;
  QString description;
  QString mimeType;
};

struct McpResourceTemplate {
  QString uriTemplate;
  QString name;
  QString title;
  QString description;
  QString mimeType;
};

struct McpPromptArgument {
  QString name;
  QString description;
  bool required = false;
};

struct McpPrompt {
  QString name;
  QString description;
  QVector<McpPromptArgument> arguments;
};

// Conservative, client-side tool classification. Server-supplied hints such
// as annotations.readOnlyHint are untrusted and deliberately ignored.
struct McpToolCapabilities {
  bool readOnly = false;
  bool changesState = true;
  bool spendsMoneyOrCredits = false;
  bool runsCodeInAnotherApp = false;

  // Tools that spend credits or execute code in another application always
  // require fresh confirmation; session/persistent grants never apply.
  bool alwaysRequiresConfirmation() const
  {
    return spendsMoneyOrCredits || runsCodeInAnotherApp;
  }
};
McpToolCapabilities classifyMcpTool(const McpTool &tool);

class McpClient : public QObject {
  Q_OBJECT
public:
  static inline const QString kModernProtocolVersion = QStringLiteral("2026-07-28");
  static inline const QString kLegacyProtocolVersion = QStringLiteral("2025-11-25");

  explicit McpClient(McpServerConfig config, QObject *parent = nullptr);
  ~McpClient() override;

  QString name() const { return config_.name; }
  bool ready() const { return ready_; }
  QString protocolVersion() const { return protocolVersion_; }
  bool modernProtocol() const { return modern_; }
  QString status() const { return status_; }

  void start();
  void stop();
  void requestTools();
  void requestResources();
  void requestResourceTemplates();
  void requestPrompts();
  int readResource(const QString &uri);
  int getPrompt(const QString &name, const QJsonObject &arguments = {});
  // Returns the JSON-RPC request id, or -1 (not ready) / -2 (process not
  // running) when the call is refused synchronously without emitting
  // toolResult — callers settle their callback directly in that case.
  int callTool(const QString &tool, const QJsonObject &arguments);
  void cancelRequest(int requestId, const QString &reason = QString());
  void subscribeResource(const QString &uri);
  void unsubscribeResource(const QString &uri);
  // Answer a server-initiated request (elicitation/create, sampling/createMessage,
  // roots/list) or a modern multi-round-trip input request. `requestId` is the
  // local id delivered through serverRequest(). Pass a non-empty error object
  // to return a JSON-RPC error.
  void respondServerRequest(int requestId, const QJsonObject &result,
                            const QJsonObject &error = {});
  void respondElicitation(int requestId, const QString &action,
                          const QJsonObject &content = {});
  void setRoots(const QJsonArray &roots);

signals:
  void toolsListed(const QString &server, const QVector<McpTool> &tools);
  // requestId correlates the result with one specific callTool invocation,
  // so concurrent calls to the same tool never cross-deliver.
  void toolResult(const QString &server, const QString &tool, const QString &output, bool ok,
                  int requestId, const QByteArray &imageData, const QString &imageMime);
  // Full MCP content blocks plus structuredContent (image/audio/resource/link).
  void toolContent(const QString &server, const QString &tool, const QJsonArray &content,
                   const QJsonValue &structuredContent, int requestId, bool ok);
  void resourcesListed(const QString &server, const QVector<McpResource> &resources);
  void resourceTemplatesListed(const QString &server,
                               const QVector<McpResourceTemplate> &templates);
  void promptsListed(const QString &server, const QVector<McpPrompt> &prompts);
  void resourceRead(const QString &server, const QString &uri, const QString &text,
                    const QString &mimeType, const QByteArray &blob, bool ok, int requestId);
  void promptResult(const QString &server, const QString &name, const QString &description,
                    const QJsonArray &messages, bool ok, int requestId);
  void progress(const QString &server, const QString &progressToken, double value, double total,
                const QString &message);
  void logMessage(const QString &server, const QString &level, const QString &message);
  void listChanged(const QString &server, const QString &kind);
  void serverRequest(const QString &server, int requestId, const QString &method,
                     const QJsonObject &params);
  void elicitationCompleted(const QString &server, const QString &elicitationId);
  void failed(const QString &server, const QString &message);
  // An HTTP request was rejected with 401; the payload is the raw
  // WWW-Authenticate challenge used for protected-resource discovery.
  void authRequired(const QString &server, const QString &wwwAuthenticate);
  void readyChanged(const QString &server, bool ready);
  void statusChanged(const QString &server, const QString &status, const QString &detail);

private:
  enum class Transport { Stdio, StreamableHttp, Sse };
  enum class Lifecycle { Idle, Starting, Probing, Initializing, Ready, Stopped };
  using RpcCallback = std::function<void(bool, const QJsonObject &, const QString &)>;

  struct PendingRequest {
    RpcCallback callback;
    QTimer *timer = nullptr;
    QString method;
    QJsonObject originalParams;
    bool addProgress = false;
    int retries = 0;
    bool longLived = false;
  };
  struct ServerRequestState {
    QString method;
    QJsonObject params;
    QJsonValue legacyId;
    bool legacy = false;
    std::function<void(bool, const QJsonObject &, const QJsonObject &)> completion;
  };
  struct HttpContext {
    bool sseStream = false;
    bool legacySseStream = false;
    bool gotJson = false;
    QByteArray sseBuffer;
    QByteArray sseEvent;
    QByteArray sseData;
    int requestId = -1;
    bool expectsResponse = false;
  };

  void startProcess();
  void startHttpModernProbe();
  void startSseStream();
  void probeDiscover();
  void fallbackToLegacy();
  void sendLegacyInitialize();
  void onTransportReady(const QJsonObject &initResult);
  void setStatus(const QString &status, const QString &detail = QString());
  void setReady(bool ready);
  void scheduleRestart();
  void stopProcessTree();
  bool resolveCommand(QString *program, QStringList *args) const;
  QString currentHttpUrl() const;

  int sendRequest(const QString &method, const QJsonObject &params, RpcCallback callback,
                  int timeoutMs = 120000, bool addProgress = false, bool retryable = true,
                  bool longLived = false);
  void sendPrepared(int id, PendingRequest pending, const QJsonObject &params,
                    int timeoutMs);
  void transmit(const QJsonObject &message);
  void transmitHttp(const QJsonObject &message, bool expectsResponse, int requestId,
                    bool legacySseStream);
  void openLegacyHttpGet();
  void openModernSubscriptions();
  void finishPending(int id, bool ok, const QJsonObject &result, const QString &error);
  void settleTimer(PendingRequest &pending);
  void onRequestTimeout(int id);
  void failAllPending(const QString &reason);
  void parseStdout();
  void handleLine(const QByteArray &line);
  void handleJsonPayload(const QByteArray &payload, const QByteArray &contentType);
  void handleJsonValue(const QJsonValue &value);
  void handleMessage(const QJsonObject &message);
  void handleInputRequired(int originalId, const PendingRequest &pending,
                           const QJsonObject &result);
  void dispatchServerRequest(const QString &method, const QJsonObject &params,
                             std::function<void(bool, const QJsonObject &, const QJsonObject &)>
                                 completion);
  void handleHttpReadyRead(QNetworkReply *reply);
  void handleHttpFinished(QNetworkReply *reply);
  void handleUnauthorized(const QByteArray &challenge);
  void processSseEvent(HttpContext &ctx);
  QJsonObject clientCapabilities() const;
  QJsonObject decorateParams(const QString &method, const QJsonObject &params,
                             bool addProgress, const QString &progressToken) const;
  QString principalName(const QString &method, const QJsonObject &params) const;

  McpServerConfig config_;
  Transport transport_ = Transport::Stdio;
  Lifecycle lifecycle_ = Lifecycle::Idle;
  QProcess process_;
  QNetworkAccessManager *network_ = nullptr;
  QHash<QNetworkReply *, HttpContext> httpReplies_;
  QNetworkReply *sseStreamReply_ = nullptr;
  QNetworkReply *modernSubscriptionReply_ = nullptr;
  QString httpSessionId_;
  QString postUrl_;
  QByteArray buffer_;
  int nextId_ = 1;
  int nextServerRequestId_ = -1000;
  QHash<int, PendingRequest> pending_;
  QHash<int, ServerRequestState> serverRequests_;
  QSet<QString> subscribedResources_;
  QStringList roots_;
  QJsonArray rootObjects_;
  QTimer *restartTimer_ = nullptr;
  int restartAttempt_ = 0;
  bool httpStarted_ = false;
  bool stopping_ = false;
  bool ready_ = false;
  bool modern_ = false;
  bool initialized_ = false;
  bool probingFallback_ = false;
  bool legacyHttpGetOpened_ = false;
  bool subscriptionsOpened_ = false;
  bool legacyInitializeStarted_ = false;
  bool startedOnce_ = false;
  int subscriptionRequestId_ = -1;
  QString protocolVersion_ = kModernProtocolVersion;
  QString status_ = QStringLiteral("stopped");
  QJsonObject serverCapabilities_;
  QString authChallenge_;
  bool authNotified_ = false;
};

} // namespace lazycoder
