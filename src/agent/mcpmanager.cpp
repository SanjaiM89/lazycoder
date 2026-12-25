#include "agent/mcpmanager.h"

#include <QJsonArray>

namespace lazycoder {

McpManager::McpManager(const QJsonObject &servers, QObject *parent) : QObject(parent)
{
  for (const McpServerConfig &config : McpServerConfig::fromSettings(servers)) {
    auto *client = new McpClient(config, this);
    connect(client, &McpClient::toolsListed, this, &McpManager::onToolsListed);
    connect(client, &McpClient::toolResult, this, &McpManager::onToolResult);
    connect(client, &McpClient::failed, this, [this](const QString &server, const QString &message) {
      emit serverFailed(server, message);
    });
    clients_.insert(config.name, client);
  }
}

McpManager::~McpManager() = default;

void McpManager::start()
{
  for (McpClient *client : clients_) client->start();
}

void McpManager::stop()
{
  for (McpClient *client : clients_) client->stop();
}

void McpManager::onToolsListed(const QString &server, const QVector<McpTool> &tools)
{
  tools_.erase(std::remove_if(tools_.begin(), tools_.end(),
                             [&server](const McpTool &tool) { return tool.server == server; }),
               tools_.end());
  for (auto it = byName_.begin(); it != byName_.end();) {
    if (it.value().server == server) it = byName_.erase(it);
    else ++it;
  }
  for (const McpTool &tool : tools) {
    tools_.append(tool);
    byName_.insert(tool.qualifiedName(), tool);
  }
  emit toolsChanged();
}

void McpManager::callTool(const QString &qualifiedName, const QJsonObject &arguments,
                          ToolDone callback)
{
  const McpTool tool = byName_.value(qualifiedName);
  McpClient *client = clients_.value(tool.server);
  if (!client) {
    if (callback) callback(QStringLiteral("Unknown MCP server for ") + qualifiedName, false);
    return;
  }
  const int id = client->callTool(tool.name, arguments);
  if (id < 0) {
    if (callback) {
      callback(id == -2 ? QStringLiteral("MCP server is not running")
                        : QStringLiteral("MCP server is not ready"),
               false);
    }
    return;
  }
  // Keyed by (server, request id): concurrent calls to the same tool each
  // keep their own callback instead of overwriting one another.
  callbacks_.insert(client->name() + QLatin1Char('#') + QString::number(id), std::move(callback));
}

void McpManager::onToolResult(const QString &server, const QString &tool, const QString &output, bool ok,
                              int requestId, const QByteArray &imageData, const QString &imageMime)
{
  Q_UNUSED(tool);
  const QString key = server + QLatin1Char('#') + QString::number(requestId);
  const auto callback = callbacks_.take(key);
  if (callback) callback(output, ok, imageData, imageMime);
}

} // namespace lazycoder
