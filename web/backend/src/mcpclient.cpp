#include "mcpclient.h"

#include <QEventLoop>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QTimer>

namespace lcweb {

namespace {

QJsonObject rpcError(const QString &message)
{
  return QJsonObject{{QStringLiteral("error"),
                      QJsonObject{{QStringLiteral("message"), message}}}};
}

QString flattenToolResult(const QJsonObject &result)
{
  QStringList parts;
  for (const QJsonValue &item : result.value(QStringLiteral("content")).toArray()) {
    const QJsonObject content = item.toObject();
    parts << (content.contains(QStringLiteral("text"))
                  ? content.value(QStringLiteral("text")).toString()
                  : QJsonDocument(content).toJson(QJsonDocument::Compact));
  }
  if (parts.isEmpty())
    parts << QJsonDocument(result).toJson(QJsonDocument::Compact);
  return parts.join(QLatin1Char('\n'));
}

} // namespace

McpManager::McpManager(QObject *parent) : QObject(parent)
{
}

McpManager::~McpManager()
{
  for (Client *client : clients_) {
    if (client->process) {
      client->process->terminate();
      client->process->deleteLater();
    }
    delete client;
  }
}

void McpManager::setServers(const QVector<StoredMcpServer> &servers)
{
  // Cheap fingerprint: identical configs keep their running processes.
  QStringList signature;
  for (const StoredMcpServer &server : servers)
    signature << server.id + QLatin1Char('|') + server.name + QLatin1Char('|') + server.command
        + QLatin1Char('|') + server.url + QLatin1Char('|') + QString::number(server.enabled);
  static thread_local QString lastSignature;
  const QString joined = signature.join(QLatin1Char(';'));
  if (joined == lastSignature) return;
  lastSignature = joined;

  for (Client *client : clients_) {
    if (client->process) {
      client->process->terminate();
      client->process->deleteLater();
    }
    delete client;
  }
  clients_.clear();
  errors_.clear();
  for (const StoredMcpServer &server : servers) {
    if (!server.enabled) continue;
    auto *client = new Client;
    client->config = server;
    clients_.append(client);
  }
}

void McpManager::sendStdio(Client *client, const QJsonObject &message)
{
  if (!client->process) return;
  client->process->write(QJsonDocument(message).toJson(QJsonDocument::Compact) + "\n");
}

void McpManager::pumpStdio(Client *client)
{
  if (!client->process) return;
  client->buffer.append(client->process->readAllStandardOutput());
  int newline = -1;
  while ((newline = client->buffer.indexOf('\n')) >= 0) {
    const QByteArray line = client->buffer.left(newline);
    client->buffer.remove(0, newline + 1);
    if (line.trimmed().isEmpty()) continue;
    const QJsonObject message = QJsonDocument::fromJson(line).object();
    const int id = message.value(QStringLiteral("id")).toInt(-1);
    if (id > 0) client->responses.insert(id, message);
    // Notifications and server-initiated requests are ignored by design:
    // LazyCoder never calls sampling/roots back into a web MCP server.
  }
}

QJsonObject McpManager::rpc(Client *client, const QString &method, const QJsonObject &params,
                            int timeoutMs)
{
  if (client->config.transport == QLatin1String("http"))
    return rpcHttp(client, method, params, timeoutMs);

  if (!client->process || client->process->state() != QProcess::Running)
    return rpcError(QStringLiteral("MCP server '%1' is not running").arg(client->config.name));
  const int id = client->nextId++;
  sendStdio(client, QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                                {QStringLiteral("id"), id},
                                {QStringLiteral("method"), method},
                                {QStringLiteral("params"), params}});
  QEventLoop loop;
  QTimer timer;
  timer.setSingleShot(true);
  connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  connect(client->process, &QProcess::readyReadStandardOutput, &loop, [&]() {
    pumpStdio(client);
    if (client->responses.contains(id)) loop.quit();
  });
  timer.start(timeoutMs);
  loop.exec();
  disconnect(client->process, &QProcess::readyReadStandardOutput, &loop, nullptr);
  pumpStdio(client);
  if (client->responses.contains(id)) return client->responses.take(id);
  return rpcError(QStringLiteral("MCP server '%1' timed out on %2")
                      .arg(client->config.name, method));
}

QJsonObject McpManager::rpcHttp(Client *client, const QString &method, const QJsonObject &params,
                                int timeoutMs)
{
  static QNetworkAccessManager manager;
  const int id = client->nextId++;
  QNetworkRequest request{QUrl(client->config.url)};
  request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
  request.setRawHeader("Accept", "application/json, text/event-stream");
  if (!client->sessionId.isEmpty())
    request.setRawHeader("Mcp-Session-Id", client->sessionId.toUtf8());
  const QJsonObject body{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                         {QStringLiteral("id"), id},
                         {QStringLiteral("method"), method},
                         {QStringLiteral("params"), params}};
  QNetworkReply *reply = manager.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
  QEventLoop loop;
  QTimer timer;
  timer.setSingleShot(true);
  connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
  timer.start(timeoutMs);
  loop.exec();
  const QByteArray session = reply->rawHeader("Mcp-Session-Id");
  if (!session.isEmpty()) client->sessionId = QString::fromUtf8(session);
  const QByteArray data = reply->readAll();
  const bool failed = reply->error() != QNetworkReply::NoError;
  reply->deleteLater();
  if (failed) return rpcError(QStringLiteral("MCP HTTP request failed"));
  QJsonObject parsed = QJsonDocument::fromJson(data).object();
  if (parsed.isEmpty()) {
    // SSE-framed response: take the last data: payload.
    for (const QByteArray &line : data.split('\n')) {
      if (!line.trimmed().startsWith("data:")) continue;
      const QJsonObject candidate = QJsonDocument::fromJson(line.mid(5).trimmed()).object();
      if (!candidate.isEmpty()) parsed = candidate;
    }
  }
  return parsed.isEmpty() ? rpcError(QStringLiteral("empty MCP HTTP response")) : parsed;
}

bool McpManager::ensureStarted(Client *client, int timeoutMs)
{
  if (client->ready) return true;
  errors_.removeAll(QStringLiteral("MCP '%1' failed").arg(client->config.name));

  if (client->config.transport != QLatin1String("http")) {
    if (client->config.command.trimmed().isEmpty()) {
      client->error = QStringLiteral("no command configured");
      return false;
    }
    if (!client->process) {
      client->process = new QProcess(this);
      client->process->setProcessChannelMode(QProcess::SeparateChannels);
      QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
      for (auto it = client->config.env.constBegin(); it != client->config.env.constEnd(); ++it)
        env.insert(it.key(), it.value().toVariant().toString());
      client->process->setProcessEnvironment(env);
    }
    if (client->process->state() == QProcess::NotRunning) {
      client->process->start(client->config.command, client->config.args);
      if (!client->process->waitForStarted(timeoutMs)) {
        client->error = QStringLiteral("could not start: %1")
                            .arg(client->process->errorString());
        errors_ << QStringLiteral("MCP '%1': %2").arg(client->config.name, client->error);
        return false;
      }
    }
  }

  const QJsonObject init = rpc(client, QStringLiteral("initialize"),
      QJsonObject{{QStringLiteral("protocolVersion"), QStringLiteral("2024-11-05")},
                  {QStringLiteral("capabilities"), QJsonObject{}},
                  {QStringLiteral("clientInfo"), QJsonObject{{QStringLiteral("name"), QStringLiteral("lazycoder-web")},
                                                              {QStringLiteral("version"), QStringLiteral("0.2.0")}}}},
      timeoutMs);
  if (init.contains(QStringLiteral("error"))) {
    client->error = init.value(QStringLiteral("error")).toObject()
                        .value(QStringLiteral("message")).toString();
    errors_ << QStringLiteral("MCP '%1' failed").arg(client->config.name);
    if (client->process) client->process->terminate();
    return false;
  }
  if (client->config.transport != QLatin1String("http")) {
    sendStdio(client, QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                                  {QStringLiteral("method"), QStringLiteral("notifications/initialized")},
                                  {QStringLiteral("params"), QJsonObject{}}});
  }
  client->ready = true;
  client->started = true;
  return true;
}

QVector<McpToolInfo> McpManager::tools(int timeoutMs)
{
  QVector<McpToolInfo> out;
  const int perServer = clients_.isEmpty() ? timeoutMs : qMax(1000, timeoutMs / clients_.size());
  for (Client *client : clients_) {
    if (!ensureStarted(client, perServer)) continue;
    if (client->toolCache.isEmpty()) {
      const QJsonObject reply = rpc(client, QStringLiteral("tools/list"), QJsonObject{}, perServer);
      if (reply.contains(QStringLiteral("error"))) {
        errors_ << QStringLiteral("MCP '%1' tools/list failed").arg(client->config.name);
        continue;
      }
      const QJsonObject result = reply.value(QStringLiteral("result")).toObject();
      for (const QJsonValue &value : result.value(QStringLiteral("tools")).toArray()) {
        const QJsonObject tool = value.toObject();
        McpToolInfo info;
        info.server = client->config.name;
        info.name = tool.value(QStringLiteral("name")).toString();
        info.description = tool.value(QStringLiteral("description")).toString();
        info.inputSchema = tool.value(QStringLiteral("inputSchema")).toObject();
        if (!info.name.isEmpty()) client->toolCache.append(info);
      }
    }
    out += client->toolCache;
  }
  return out;
}

QJsonArray McpManager::toolsJson(int timeoutMs)
{
  QJsonArray out;
  for (const McpToolInfo &tool : tools(timeoutMs)) {
    out.append(QJsonObject{{QStringLiteral("server"), tool.server},
                           {QStringLiteral("name"), tool.name},
                           {QStringLiteral("qualified_name"), tool.qualifiedName()},
                           {QStringLiteral("description"), tool.description},
                           {QStringLiteral("input_schema"), tool.inputSchema}});
  }
  return out;
}

QJsonArray McpManager::openAiTools(int timeoutMs)
{
  QJsonArray out;
  for (const McpToolInfo &tool : tools(timeoutMs)) {
    QJsonObject schema = tool.inputSchema;
    if (schema.isEmpty())
      schema = QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                           {QStringLiteral("properties"), QJsonObject{}}};
    out.append(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("function")},
        {QStringLiteral("function"),
         QJsonObject{{QStringLiteral("name"), tool.qualifiedName()},
                     {QStringLiteral("description"),
                      tool.description.isEmpty() ? tool.name : tool.description},
                     {QStringLiteral("parameters"), schema}}}});
  }
  return out;
}

QString McpManager::callTool(const QString &qualifiedName, const QJsonObject &arguments, bool *ok,
                             int timeoutMs)
{
  if (ok) *ok = false;
  const int separator = qualifiedName.indexOf(QStringLiteral("__"));
  if (separator < 0) return QStringLiteral("invalid tool name");
  const QString serverName = qualifiedName.left(separator);
  const QString toolName = qualifiedName.mid(separator + 2);
  for (Client *client : clients_) {
    if (client->config.name != serverName) continue;
    if (!ensureStarted(client, timeoutMs)) return client->error;
    const QJsonObject reply = rpc(client, QStringLiteral("tools/call"),
                                  QJsonObject{{QStringLiteral("name"), toolName},
                                              {QStringLiteral("arguments"), arguments}},
                                  timeoutMs);
    if (reply.contains(QStringLiteral("error")))
      return reply.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
    const QJsonObject result = reply.value(QStringLiteral("result")).toObject();
    if (ok) *ok = !result.value(QStringLiteral("isError")).toBool(false);
    return flattenToolResult(result);
  }
  return QStringLiteral("unknown MCP server '%1'").arg(serverName);
}

} // namespace lcweb
