// Owns one MCP client per configured server, merges their tool lists and
// routes tool calls back to the right server.
#pragma once

#include "agent/mcpclient.h"

#include <QHash>
#include <QObject>

#include <functional>

namespace lazycoder {

class McpManager : public QObject {
  Q_OBJECT
public:
  explicit McpManager(const QJsonObject &servers, QObject *parent = nullptr);
  ~McpManager() override;

  void start();
  void stop();

  QVector<McpTool> tools() const { return tools_; }
  bool knows(const QString &qualifiedName) const { return byName_.contains(qualifiedName); }

  void callTool(const QString &qualifiedName, const QJsonObject &arguments,
                std::function<void(const QString &output, bool ok)> callback);

signals:
  void toolsChanged();
  void serverFailed(const QString &server, const QString &message);

private:
  void onToolsListed(const QString &server, const QVector<McpTool> &tools);
  void onToolResult(const QString &server, const QString &tool, const QString &output, bool ok,
                    int requestId);

  QHash<QString, McpClient *> clients_;
  QVector<McpTool> tools_;
  QHash<QString, McpTool> byName_;
  QHash<QString, std::function<void(const QString &, bool)>> callbacks_;
};

} // namespace lazycoder
