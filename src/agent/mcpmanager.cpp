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
  for (const McpTool &tool : tools) {
    tools_.append(tool);
    byName_.insert(tool.qualifiedName(), tool);
  }
  emit toolsChanged();
}

void McpManager::callTool(const QString &qualifiedName, const QJsonObject &arguments,
                          std::function<void(const QString &, bool)> callback)
{
  const McpTool tool = byName_.value(qualifiedName);
  McpClient *client = clients_.value(tool.server);
  if (!client) {
    if (callback) callback(QStringLiteral("Unknown MCP server for ") + qualifiedName, false);
    return;
  }
  callbacks_.insert(qualifiedName, std::move(callback));
  client->callTool(tool.name, arguments);
}

void McpManager::onToolResult(const QString &server, const QString &tool, const QString &output, bool ok)
{
  const QString qualified = server + QStringLiteral("__") + tool;
  const auto callback = callbacks_.take(qualified);
  if (callback) callback(output, ok);
}

} // namespace lazycoder
