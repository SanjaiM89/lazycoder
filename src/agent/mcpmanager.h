// Owns one MCP client per configured server, merges their tool lists with
// unique sanitized names and routes calls back to the right server. Supports
// live add/remove/enable/disable/reconfigure without restarting the app.
#pragma once

#include "agent/mcpauth.h"
#include "agent/mcpclient.h"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QUrl>

#include <functional>

namespace lazycoder {

class McpManager : public QObject {
  Q_OBJECT
public:
  explicit McpManager(const QJsonObject &servers, QObject *parent = nullptr);
  ~McpManager() override;

  void start();
  void stop();
  // Live reconfiguration from settings. New/changed servers start when the
  // manager is running; removed/disabled servers stop and disappear at once.
  void setServers(const QJsonObject &servers);
  QJsonObject servers() const { return serverEntries_; }

  QVector<McpTool> tools() const { return tools_; }
  bool knows(const QString &qualifiedName) const;
  McpTool tool(const QString &qualifiedName) const;
  QVector<McpTool> searchTools(const QString &query, int limit = 20) const;
  QJsonObject searchToolsResult(const QString &query, int limit = 20) const;

  // Meta-tools exposed instead of the raw catalog when the catalog exceeds
  // the search threshold, keeping model schemas bounded.
  static QString searchToolName();
  static QString callToolName();
  static bool isMetaTool(const QString &name);
  static ToolSchema searchToolSchema();
  static ToolSchema callToolSchema();
  // Parses mcp_call_tool input. `arguments` is optional and may be given as
  // a JSON object or as a JSON-encoded object string.
  static bool parseToolCallInput(const QJsonObject &input, QString *name,
                                 QJsonObject *arguments, QString *error);

  QString serverStatus(const QString &server) const { return status_.value(server); }
  QString serverError(const QString &server) const { return errors_.value(server); }
  int serverToolCount(const QString &server) const { return rawToolsByServer_.value(server).size(); }
  QStringList serverNames() const { return clients_.keys(); }
  McpClient *client(const QString &server) const { return clients_.value(server); }

  // Starts an interactive OAuth sign-in (system browser + loopback callback)
  // for an HTTP server entry. Tokens are stored under the issuer and the
  // client reconnects automatically when the flow succeeds.
  void authenticateServer(const QString &server);
  // Starts an isolated client for the supplied server entry, waits for its
  // tools/list response, then stops it. Never calls tools or spends credits.
  void testConnection(const QJsonObject &serverConfig, const QString &serverName,
                      std::function<void(bool ok, const QString &message, int toolCount)> callback);
  bool isAuthenticating(const QString &server) const { return authFlows_.contains(server); }
  // Test hooks: override the browser launch and client-metadata endpoint.
  void setBrowserOpener(std::function<void(const QUrl &)> opener)
  {
    browserOpener_ = std::move(opener);
  }
  void setClientMetadataUrl(const QString &url) { clientMetadataUrl_ = url; }
  void setSecretsFile(const QString &file)
  {
    if (secretsFile_ == file) return;
    secretsFile_ = file;
    if (!serverEntries_.isEmpty()) setServers(serverEntries_);
  }

  // Model exposure switches to search meta-tools above this many MCP tools.
  void setToolSearchThreshold(int threshold) { toolSearchThreshold_ = qMax(1, threshold); }
  int toolSearchThreshold() const { return toolSearchThreshold_; }
  bool toolSearchActive() const { return tools_.size() > toolSearchThreshold_; }

  void callTool(const QString &qualifiedName, const QJsonObject &arguments, ToolDone callback);

signals:
  void toolsChanged();
  void serversChanged();
  void serverFailed(const QString &server, const QString &message);
  void serverStatusChanged(const QString &server, const QString &status, const QString &detail);
  // Emitted when an interactive sign-in or silent token refresh finishes.
  void authFinished(const QString &server, bool ok, const QString &error);

private:
  void createClient(const McpServerConfig &config, bool startNow);
  void removeClient(const QString &server);
  void onToolsListed(const QString &server, const QVector<McpTool> &tools);
  void onToolResult(const QString &server, const QString &tool, const QString &output, bool ok,
                    int requestId, const QByteArray &imageData, const QString &imageMime);
  void onAuthRequired(const QString &server, const QString &wwwAuthenticate);
  void beginTokenRefresh(const QString &server, const McpServerConfig &config);
  void beginInteractiveAuth(const QString &server, const McpServerConfig &config);
  void removeAuthFlow(const QString &server);
  McpServerConfig configForServer(const QString &server) const;
  void rebuildTools();

  QHash<QString, McpClient *> clients_;
  QJsonObject serverEntries_; // raw settings entries keyed by name
  QHash<QString, QJsonObject> activeEntries_; // effective enabled entries
  QHash<QString, QString> activeFingerprints_; // resolved config signatures (auth included)
  QHash<QString, QString> activeUrls_; // last active server URL per name
  QHash<QString, QVector<McpTool>> rawToolsByServer_;
  QHash<QString, QString> status_;
  QHash<QString, QString> errors_;
  QVector<McpTool> tools_;
  QHash<QString, McpTool> byName_;
  QHash<QString, ToolDone> callbacks_;
  QHash<QString, QString> authChallenges_;
  QHash<QString, bool> refreshAttempted_;
  QHash<QString, McpOAuthFlow *> authFlows_;
  std::function<void(const QUrl &)> browserOpener_;
  QString clientMetadataUrl_ = QStringLiteral(
      "https://mcp.lazyconverter.space/oauth/client-metadata.json");
  QString secretsFile_;
  bool started_ = false;
  int toolSearchThreshold_ = 64;
};

} // namespace lazycoder
