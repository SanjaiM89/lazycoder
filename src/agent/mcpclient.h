// Minimal MCP client: JSON-RPC 2.0 over stdio (newline framed) or Streamable
// HTTP. Initializes a server, lists its tools and calls them. Used to bring
// external tool servers into the native agent without any JavaScript runtime.
#pragma once

#include "agent/tools.h"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QSet>
#include <QTimer>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;

namespace lazycoder {

struct McpServerConfig {
  QString name;
  QString command;
  QStringList args;
  QJsonObject env;
  // Streamable HTTP transport: when url is set the stdio process is not used.
  QString url;
  QJsonObject headers;

  bool isHttp() const { return !url.trimmed().isEmpty(); }
  static QVector<McpServerConfig> fromSettings(const QJsonObject &servers);
};

struct McpTool {
  QString server;
  QString name;
  QString description;
  QJsonObject inputSchema;

  QString qualifiedName() const { return server + QStringLiteral("__") + name; }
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
  explicit McpClient(McpServerConfig config, QObject *parent = nullptr);
  ~McpClient() override;

  QString name() const { return config_.name; }
  bool ready() const { return ready_; }

  void start();
  void stop();
  void requestTools();
  // Returns the JSON-RPC request id, or -1 (not initialized) / -2 (process
  // not running) when the call is refused synchronously without emitting
  // toolResult — callers settle their callback directly in that case.
  int callTool(const QString &tool, const QJsonObject &arguments);

signals:
  void toolsListed(const QString &server, const QVector<McpTool> &tools);
  // requestId correlates the result with one specific callTool invocation,
  // so concurrent calls to the same tool never cross-deliver.
  void toolResult(const QString &server, const QString &tool, const QString &output, bool ok,
                  int requestId, const QByteArray &imageData, const QString &imageMime);
  void failed(const QString &server, const QString &message);
  void readyChanged(const QString &server, bool ready);

private:
  void send(const QJsonObject &message);
  void sendHttp(const QJsonObject &message);
  void handleHttpFinished(int requestId, QNetworkReply *reply);
  void handleJsonPayload(const QByteArray &payload, const QByteArray &contentType);
  void handleJsonValue(const QJsonValue &value);
  int request(const QString &method, const QJsonObject &params,
              std::function<void(const QJsonObject &)> callback, int timeoutMs = 120000);
  void settleRequestTimer(int id);
  void onRequestTimeout(int id);
  void handleLine(const QByteArray &line);
  void handleMessage(const QJsonObject &message);
  // Server died/stopped: settle every outstanding request as an error and
  // clear the maps, so callers never hang and callbacks are not retained.
  void failAllPending(const QString &reason);

  McpServerConfig config_;
  QProcess process_;
  QNetworkAccessManager *network_ = nullptr;
  QSet<QNetworkReply *> httpReplies_;
  QString httpSessionId_;
  bool httpStarted_ = false;
  bool stopping_ = false;
  QByteArray buffer_;
  int nextId_ = 1;
  QHash<int, std::function<void(const QJsonObject &)>> pending_;
  QHash<int, QString> pendingTools_;
  QHash<int, QTimer *> pendingTimers_;
  bool ready_ = false;
  bool initialized_ = false;
};

} // namespace lazycoder
