#include "agent/mcpclient.h"

#include "core/logger.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QProcessEnvironment>

namespace lazycoder {

QVector<McpServerConfig> McpServerConfig::fromSettings(const QJsonObject &servers)
{
  QVector<McpServerConfig> configs;
  for (auto it = servers.constBegin(); it != servers.constEnd(); ++it) {
    const QJsonObject entry = it.value().toObject();
    if (entry.value(QStringLiteral("disabled")).toBool()) continue;
    McpServerConfig config;
    config.name = it.key();
    config.command = entry.value(QStringLiteral("command")).toString();
    for (const QJsonValue &value : entry.value(QStringLiteral("args")).toArray()) {
      if (value.isString()) config.args << value.toString();
    }
    config.env = entry.value(QStringLiteral("env")).toObject();
    if (!config.command.isEmpty()) configs.append(config);
  }
  return configs;
}

McpClient::McpClient(McpServerConfig config, QObject *parent) : QObject(parent), config_(std::move(config))
{
  process_.setProcessChannelMode(QProcess::SeparateChannels);
  connect(&process_, &QProcess::readyReadStandardOutput, this, [this] {
    buffer_.append(process_.readAllStandardOutput());
    if (buffer_.size() > 8 * 1024 * 1024) {
      // A server spewing without newlines must not grow memory unboundedly.
      logWarn(QStringLiteral("mcp[%1]: oversized line dropped").arg(config_.name));
      buffer_.clear();
      return;
    }
    int offset = 0;
    int newline = buffer_.indexOf('\n', offset);
    while (newline >= 0) {
      const QByteArray line = buffer_.mid(offset, newline - offset).trimmed();
      offset = newline + 1;
      if (!line.isEmpty()) handleLine(line);
      newline = buffer_.indexOf('\n', offset);
    }
    if (offset > 0) buffer_.remove(0, offset);
  });
  connect(&process_, &QProcess::readyReadStandardError, this, [this] {
    const QString error = QString::fromUtf8(process_.readAllStandardError()).trimmed();
    if (!error.isEmpty()) logWarn(QStringLiteral("mcp[%1]: %2").arg(config_.name, error.left(400)));
  });
  connect(&process_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) {
    ready_ = false;
    initialized_ = false;
    emit readyChanged(config_.name, false);
    failAllPending(QStringLiteral("MCP server exited (code %1)").arg(code));
    if (code != 0) emit failed(config_.name, QStringLiteral("MCP server exited with code %1").arg(code));
  });
  connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
    if (error == QProcess::FailedToStart || error == QProcess::Crashed) {
      failAllPending(process_.errorString());
    }
    emit failed(config_.name, process_.errorString());
  });
}

McpClient::~McpClient()
{
  stop();
}

void McpClient::start()
{
  if (process_.state() != QProcess::NotRunning) return;
  QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
  for (auto it = config_.env.constBegin(); it != config_.env.constEnd(); ++it) {
    environment.insert(it.key(), it.value().toString());
  }
  process_.setProcessEnvironment(environment);
  process_.setProgram(config_.command);
  process_.setArguments(config_.args);
  process_.start();
  if (!process_.waitForStarted(5000)) {
    emit failed(config_.name, QStringLiteral("Could not start %1").arg(config_.command));
    return;
  }
  request(QStringLiteral("initialize"),
          QJsonObject{{QStringLiteral("protocolVersion"), QStringLiteral("2024-11-05")},
                      {QStringLiteral("capabilities"), QJsonObject{}},
                      {QStringLiteral("clientInfo"),
                       QJsonObject{{QStringLiteral("name"), QStringLiteral("LazyCoder")},
                                   {QStringLiteral("version"), QStringLiteral(LAZYCODER_VERSION)}}}},
          [this](const QJsonObject &) {
            initialized_ = true;
            ready_ = true;
            emit readyChanged(config_.name, true);
            send(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                             {QStringLiteral("method"), QStringLiteral("notifications/initialized")}});
            requestTools();
          },
          30000);
}

void McpClient::stop()
{
  if (process_.state() == QProcess::NotRunning) return;
  process_.terminate();
  if (!process_.waitForFinished(1500)) process_.kill();
}

void McpClient::requestTools()
{
  if (!initialized_) return;
  request(QStringLiteral("tools/list"), QJsonObject{}, [this](const QJsonObject &result) {
    QVector<McpTool> tools;
    for (const QJsonValue &value : result.value(QStringLiteral("tools")).toArray()) {
      const QJsonObject entry = value.toObject();
      McpTool tool;
      tool.server = config_.name;
      tool.name = entry.value(QStringLiteral("name")).toString();
      tool.description = entry.value(QStringLiteral("description")).toString();
      tool.inputSchema = entry.value(QStringLiteral("inputSchema")).toObject();
      if (!tool.name.isEmpty()) tools.append(tool);
    }
    emit toolsListed(config_.name, tools);
  },
                30000);
}

int McpClient::callTool(const QString &tool, const QJsonObject &arguments)
{
  if (!initialized_) return -1;
  if (process_.state() != QProcess::Running) return -2;
  const auto holder = std::make_shared<int>(-1);
  const int id = request(QStringLiteral("tools/call"),
                         QJsonObject{{QStringLiteral("name"), tool}, {QStringLiteral("arguments"), arguments}},
                         [this, tool, holder](const QJsonObject &result) {
    QStringList text;
    for (const QJsonValue &value : result.value(QStringLiteral("content")).toArray()) {
      const QJsonObject block = value.toObject();
      if (block.value(QStringLiteral("type")).toString() == QStringLiteral("text")) {
        text << block.value(QStringLiteral("text")).toString();
      }
    }
    const bool error = result.value(QStringLiteral("isError")).toBool(false);
    emit toolResult(config_.name, tool, text.join(QLatin1Char('\n')), !error, *holder);
                         });
  *holder = id;
  if (id >= 0) pendingTools_.insert(id, tool);
  return id;
}

void McpClient::settleRequestTimer(int id)
{
  if (QTimer *timer = pendingTimers_.take(id)) timer->deleteLater();
}

void McpClient::onRequestTimeout(int id)
{
  pending_.remove(id);
  settleRequestTimer(id);
  const QString tool = pendingTools_.take(id);
  if (!tool.isEmpty()) {
    emit toolResult(config_.name, tool, QStringLiteral("MCP server timed out waiting for a response"),
                    false, id);
  } else {
    emit failed(config_.name, QStringLiteral("MCP request timed out"));
  }
}

void McpClient::send(const QJsonObject &message)
{
  if (process_.state() != QProcess::Running) return;
  process_.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
}

void McpClient::failAllPending(const QString &reason)
{
  const QHash<int, QString> tools = pendingTools_;
  pendingTools_.clear();
  pending_.clear();
  for (auto it = pendingTimers_.constBegin(); it != pendingTimers_.constEnd(); ++it)
    it.value()->deleteLater();
  pendingTimers_.clear();
  buffer_.clear();
  for (auto it = tools.constBegin(); it != tools.constEnd(); ++it) {
    emit toolResult(config_.name, it.value(), reason, false, it.key());
  }
}

int McpClient::request(const QString &method, const QJsonObject &params,
                       std::function<void(const QJsonObject &)> callback, int timeoutMs)
{
  if (process_.state() != QProcess::Running) {
    // Settle immediately instead of stranding the callback in pending_.
    QJsonObject block;
    block[QStringLiteral("type")] = QStringLiteral("text");
    block[QStringLiteral("text")] = QStringLiteral("MCP server is not running");
    QJsonObject errorResult;
    errorResult[QStringLiteral("isError")] = true;
    errorResult[QStringLiteral("content")] = QJsonArray{block};
    callback(errorResult);
    return -1;
  }
  const int id = nextId_++;
  pending_.insert(id, std::move(callback));
  auto *timer = new QTimer(this);
  timer->setSingleShot(true);
  timer->setInterval(qMax(1000, timeoutMs));
  connect(timer, &QTimer::timeout, this, [this, id] { onRequestTimeout(id); });
  pendingTimers_.insert(id, timer);
  timer->start();
  send(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                   {QStringLiteral("id"), id},
                   {QStringLiteral("method"), method},
                   {QStringLiteral("params"), params}});
  return id;
}

void McpClient::handleLine(const QByteArray &line)
{
  const QJsonDocument document = QJsonDocument::fromJson(line);
  if (!document.isObject()) return;
  handleMessage(document.object());
}

void McpClient::handleMessage(const QJsonObject &message)
{
  if (!message.contains(QStringLiteral("id"))) return; // notification
  const int id = message.value(QStringLiteral("id")).toInt();
  const auto callback = pending_.take(id);
  settleRequestTimer(id);
  if (message.contains(QStringLiteral("error"))) {
    const QString error = message.value(QStringLiteral("error")).toObject()
                              .value(QStringLiteral("message")).toString();
    const QString tool = pendingTools_.take(id);
    if (!tool.isEmpty()) emit toolResult(config_.name, tool, error, false, id);
    else emit failed(config_.name, error);
    return;
  }
  pendingTools_.remove(id);
  if (callback) callback(message.value(QStringLiteral("result")).toObject());
}

} // namespace lazycoder
