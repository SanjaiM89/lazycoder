// Minimal MCP client over stdio (JSON-RPC 2.0, newline framed): initializes a
// server, lists its tools and calls them. Used to bring external tool servers
// into the native agent without any JavaScript runtime.
#pragma once

#include "agent/chatclient.h"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QProcess>

#include <functional>

namespace lazycoder {

struct McpServerConfig {
  QString name;
  QString command;
  QStringList args;
  QJsonObject env;

  static QVector<McpServerConfig> fromSettings(const QJsonObject &servers);
};

struct McpTool {
  QString server;
  QString name;
  QString description;
  QJsonObject inputSchema;

  QString qualifiedName() const { return server + QStringLiteral("__") + name; }
};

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
  void callTool(const QString &tool, const QJsonObject &arguments);

signals:
  void toolsListed(const QString &server, const QVector<McpTool> &tools);
  void toolResult(const QString &server, const QString &tool, const QString &output, bool ok);
  void failed(const QString &server, const QString &message);
  void readyChanged(const QString &server, bool ready);

private:
  void send(const QJsonObject &message);
  void request(const QString &method, const QJsonObject &params,
               std::function<void(const QJsonObject &)> callback);
  void handleLine(const QByteArray &line);
  void handleMessage(const QJsonObject &message);
  // Server died/stopped: settle every outstanding request as an error and
  // clear the maps, so callers never hang and callbacks are not retained.
  void failAllPending(const QString &reason);

  McpServerConfig config_;
  QProcess process_;
  QByteArray buffer_;
  int nextId_ = 1;
  QHash<int, std::function<void(const QJsonObject &)>> pending_;
  QHash<int, QString> pendingTools_;
  bool ready_ = false;
  bool initialized_ = false;
};

} // namespace lazycoder
