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
  McpTool tool(const QString &qualifiedName) const { return byName_.value(qualifiedName); }

  void callTool(const QString &qualifiedName, const QJsonObject &arguments, ToolDone callback);

signals:
  void toolsChanged();
  void serverFailed(const QString &server, const QString &message);

private:
  void onToolsListed(const QString &server, const QVector<McpTool> &tools);
  void onToolResult(const QString &server, const QString &tool, const QString &output, bool ok,
                    int requestId, const QByteArray &imageData, const QString &imageMime);

  QHash<QString, McpClient *> clients_;
  QVector<McpTool> tools_;
  QHash<QString, McpTool> byName_;
  QHash<QString, ToolDone> callbacks_;
};

} // namespace lazycoder
