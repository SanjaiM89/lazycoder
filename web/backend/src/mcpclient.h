// MCP (Model Context Protocol) client/manager for the web backend.
//
// Supports stdio servers (command + args + env, newline-framed JSON-RPC 2.0,
// the same shape the desktop app uses) and HTTP servers (JSON-RPC POSTs,
// Streamable HTTP style). Calls are synchronous with a timeout: the chat
// proxy drives its tool-calling loop from them, and a slow or dead server
// degrades to an error string instead of hanging a chat.
#pragma once

#include "storage.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QVector>

class QProcess;

namespace lcweb {

struct McpToolInfo {
  QString server;
  QString name;
  QString description;
  QJsonObject inputSchema;
  QString qualifiedName() const { return server + QStringLiteral("__") + name; }
};

class McpManager : public QObject {
  Q_OBJECT
public:
  explicit McpManager(QObject *parent = nullptr);
  ~McpManager() override;

  // Replaces the configured servers (per-user configs from Storage).
  void setServers(const QVector<StoredMcpServer> &servers);

  // Starts servers if needed and returns their tools. `timeoutMs` bounds the
  // total wait across all servers.
  QVector<McpToolInfo> tools(int timeoutMs = 8000);
  QJsonArray toolsJson(int timeoutMs = 8000);
  // OpenAI-style function tool definitions for the chat upstream.
  QJsonArray openAiTools(int timeoutMs = 8000);

  // Calls `server__tool`; returns flattened text output. Sets *ok.
  QString callTool(const QString &qualifiedName, const QJsonObject &arguments, bool *ok,
                   int timeoutMs = 30000);

  QStringList lastErrors() const { return errors_; }

private:
  struct Client {
    StoredMcpServer config;
    QProcess *process = nullptr;
    QByteArray buffer;
    QHash<int, QJsonObject> responses;
    int nextId = 1;
    bool started = false;
    bool ready = false;
    QString sessionId;
    QString error;
    QVector<McpToolInfo> toolCache;
  };

  bool ensureStarted(Client *client, int timeoutMs);
  QJsonObject rpc(Client *client, const QString &method, const QJsonObject &params, int timeoutMs);
  void sendStdio(Client *client, const QJsonObject &message);
  void pumpStdio(Client *client);
  QJsonObject rpcHttp(Client *client, const QString &method, const QJsonObject &params, int timeoutMs);

  QVector<Client *> clients_;
  QStringList errors_;
};

} // namespace lcweb
