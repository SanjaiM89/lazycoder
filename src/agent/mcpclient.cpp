#include "agent/mcpclient.h"

#include "core/logger.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QUrl>

namespace lazycoder {

namespace {

QJsonObject rpcErrorMessage(const QJsonValue &id, const QString &message)
{
  return QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                     {QStringLiteral("id"), id},
                     {QStringLiteral("error"),
                      QJsonObject{{QStringLiteral("code"), -32000},
                                  {QStringLiteral("message"), message}}}};
}

QJsonObject rpcErrorForId(int id, const QString &message)
{
  return rpcErrorMessage(QJsonValue(id), message);
}

} // namespace

namespace {

QStringList lowercaseWords(const QString &text)
{
  QStringList out;
  static const QRegularExpression nonAlnum(QStringLiteral("[^a-z0-9]+"));
  for (const QString &word : text.toLower().split(nonAlnum, Qt::SkipEmptyParts))
    out << word;
  return out;
}

bool hasAny(const QStringList &words, std::initializer_list<const char *> candidates)
{
  for (const char *candidate : candidates) {
    if (words.contains(QString::fromLatin1(candidate))) return true;
  }
  return false;
}

bool hasAnyIn(const QStringList &words, const QStringList &candidates)
{
  for (const QString &candidate : candidates) {
    if (words.contains(candidate)) return true;
  }
  return false;
}

bool containsAnySubstring(const QString &text, std::initializer_list<const char *> needles)
{
  for (const char *needle : needles) {
    if (text.contains(QString::fromLatin1(needle))) return true;
  }
  return false;
}

} // namespace

McpToolCapabilities classifyMcpTool(const McpTool &tool)
{
  McpToolCapabilities caps;
  const QString toolName = tool.name.trimmed();
  const QString lowerName = toolName.toLower();
  const QString lowerDesc = tool.description.toLower();
  const QString lowerServer = tool.server.toLower();
  const QStringList nameWords = lowercaseWords(lowerName);
  const QStringList serverWords = lowercaseWords(lowerServer);
  const QStringList descWords = lowercaseWords(lowerDesc);

  // Read-only: only clearly prefixed introspection names qualify. Any
  // mutation verb anywhere in the name disqualifies it. Server hints are not
  // consulted; unknown tools stay state-changing by default.
  static const QStringList readPrefixes{
      QStringLiteral("list"), QStringLiteral("get"), QStringLiteral("read"),
      QStringLiteral("search"), QStringLiteral("find"), QStringLiteral("describe"),
      QStringLiteral("show"), QStringLiteral("status"), QStringLiteral("info"),
      QStringLiteral("fetch"), QStringLiteral("inspect"), QStringLiteral("view"),
      QStringLiteral("lookup"), QStringLiteral("screenshot"), QStringLiteral("snapshot"),
      QStringLiteral("tree"), QStringLiteral("logs"), QStringLiteral("log"),
      QStringLiteral("ping"), QStringLiteral("health"), QStringLiteral("version"),
      QStringLiteral("whoami"), QStringLiteral("browse"), QStringLiteral("help"),
      QStringLiteral("capabilities"), QStringLiteral("schema"), QStringLiteral("explain")};
  static const QStringList mutationWords{
      QStringLiteral("create"), QStringLiteral("write"), QStringLiteral("update"),
      QStringLiteral("delete"), QStringLiteral("remove"), QStringLiteral("set"),
      QStringLiteral("put"), QStringLiteral("post"), QStringLiteral("patch"),
      QStringLiteral("insert"), QStringLiteral("replace"), QStringLiteral("move"),
      QStringLiteral("rename"), QStringLiteral("edit"), QStringLiteral("add"),
      QStringLiteral("upload"), QStringLiteral("save"), QStringLiteral("execute"),
      QStringLiteral("exec"), QStringLiteral("run"), QStringLiteral("eval"),
      QStringLiteral("render"), QStringLiteral("generate"), QStringLiteral("launch"),
      QStringLiteral("start"), QStringLiteral("stop"), QStringLiteral("kill"),
      QStringLiteral("open"), QStringLiteral("close"), QStringLiteral("send"),
      QStringLiteral("install"), QStringLiteral("uninstall"), QStringLiteral("purchase"),
      QStringLiteral("buy"), QStringLiteral("pay"), QStringLiteral("submit"),
      QStringLiteral("commit"), QStringLiteral("push"), QStringLiteral("apply"),
      QStringLiteral("modify"), QStringLiteral("clear"), QStringLiteral("reset"),
      QStringLiteral("import"), QStringLiteral("export"), QStringLiteral("share"),
      QStringLiteral("publish"), QStringLiteral("deploy"), QStringLiteral("trigger"),
      QStringLiteral("invoke"), QStringLiteral("call"), QStringLiteral("sync"),
      QStringLiteral("purge"), QStringLiteral("drop"), QStringLiteral("truncate"),
      QStringLiteral("append"), QStringLiteral("copy"), QStringLiteral("merge"),
      QStringLiteral("assign"), QStringLiteral("enable"), QStringLiteral("disable"),
      QStringLiteral("approve"), QStringLiteral("reject"), QStringLiteral("cancel"),
      QStringLiteral("connect"), QStringLiteral("disconnect"), QStringLiteral("login"),
      QStringLiteral("logout")};
  const bool startsRead = !nameWords.isEmpty()
      && (readPrefixes.contains(nameWords.first())
          || (nameWords.size() > 1 && readPrefixes.contains(nameWords.last())));
  bool nameMutates = false;
  for (const QString &word : nameWords) {
    if (mutationWords.contains(word)) {
      nameMutates = true;
      break;
    }
  }
  caps.readOnly = startsRead && !nameMutates;
  caps.changesState = !caps.readOnly;

  // Spending money/credits: explicit payment verbs, or media generation verbs
  // paired with media nouns. A balance lookup (get_credits) is not spending.
  const QStringList allWords = nameWords + serverWords + descWords;
  const bool paymentVerb = hasAny(allWords, {"purchase", "buy", "pay", "checkout",
      "subscribe", "subscription", "order", "charge", "refund", "spend", "topup", "billing"});
  const bool mediaVerb = hasAny(allWords, {"generate", "generation", "render", "rendering",
      "upscale", "synthesize", "animate", "animation"});
  const bool mediaNoun = hasAny(allWords, {"image", "images", "video", "videos", "audio",
      "music", "speech", "voice", "texture", "textures", "mesh", "3d", "avatar", "photo",
      "media", "clip", "film", "movie"});
  const bool mediaAction = mediaVerb && (mediaNoun || hasAny(allWords, {"credits", "credit"}));
  caps.spendsMoneyOrCredits = paymentVerb || mediaAction
      || containsAnySubstring(lowerName, {"buy_", "pay_", "purchase_", "checkout", "billing"});

  // Running code inside another application / script evaluation.
  static const QStringList codeActionWords{
      QStringLiteral("run"), QStringLiteral("execute"), QStringLiteral("exec"),
      QStringLiteral("eval"), QStringLiteral("evaluate"), QStringLiteral("invoke"),
      QStringLiteral("apply"), QStringLiteral("start")};
  static const QStringList codeWords{
      QStringLiteral("python"), QStringLiteral("py"), QStringLiteral("lua"),
      QStringLiteral("script"), QStringLiteral("scripts"), QStringLiteral("code"),
      QStringLiteral("snippet"), QStringLiteral("shell"), QStringLiteral("terminal"),
      QStringLiteral("bash"), QStringLiteral("powershell"), QStringLiteral("console"),
      QStringLiteral("javascript"), QStringLiteral("csharp"), QStringLiteral("blueprint")};
  static const QStringList appWords{
      QStringLiteral("blender"), QStringLiteral("unity"), QStringLiteral("unreal"),
      QStringLiteral("unrealengine"), QStringLiteral("godot"), QStringLiteral("roblox"),
      QStringLiteral("maya"), QStringLiteral("houdini"), QStringLiteral("photoshop"),
      QStringLiteral("editor"), QStringLiteral("aftereffects"), QStringLiteral("premiere"),
      QStringLiteral("spreadsheet"), QStringLiteral("browser")};
  const bool codeName = hasAny(nameWords, {"exec", "execute", "eval", "evaluate"})
      || (hasAnyIn(nameWords, codeActionWords) && hasAnyIn(nameWords, codeWords))
      || hasAny(nameWords, {"run_python", "run_script", "execute_script", "eval_code"})
      || containsAnySubstring(lowerName, {"run_python", "run_script", "execute_script",
                                          "execute_python", "eval_code", "exec_code",
                                          "run_lua", "execute_lua"});
  const bool appContext = hasAnyIn(nameWords + serverWords + descWords, appWords);
  const bool engineCode = appContext && hasAnyIn(nameWords, codeWords)
      && hasAnyIn(nameWords + descWords, codeActionWords);
  caps.runsCodeInAnotherApp = codeName || engineCode;

  return caps;
}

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
    config.url = entry.value(QStringLiteral("url")).toString().trimmed();
    config.headers = entry.value(QStringLiteral("headers")).toObject();
    if (!config.command.isEmpty() || !config.url.isEmpty()) configs.append(config);
  }
  return configs;
}

McpClient::McpClient(McpServerConfig config, QObject *parent) : QObject(parent), config_(std::move(config))
{
  if (config_.isHttp()) return;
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
  if (config_.isHttp()) {
    if (httpStarted_) return;
    httpStarted_ = true;
    stopping_ = false;
    ready_ = false;
    initialized_ = false;
    if (!network_) network_ = new QNetworkAccessManager(this);
    request(QStringLiteral("initialize"),
            QJsonObject{{QStringLiteral("protocolVersion"), QStringLiteral("2024-11-05")},
                        {QStringLiteral("capabilities"), QJsonObject{}},
                        {QStringLiteral("clientInfo"),
                         QJsonObject{{QStringLiteral("name"), QStringLiteral("LazyCode")},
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
    return;
  }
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
                       QJsonObject{{QStringLiteral("name"), QStringLiteral("LazyCode")},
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
  stopping_ = true;
  if (config_.isHttp()) {
    const auto replies = httpReplies_;
    httpReplies_.clear();
    for (QNetworkReply *reply : replies) {
      if (reply) {
        reply->abort();
        reply->deleteLater();
      }
    }
    if (initialized_ || ready_ || !pending_.isEmpty()) {
      ready_ = false;
      initialized_ = false;
      emit readyChanged(config_.name, false);
      failAllPending(QStringLiteral("MCP server stopped"));
    }
    httpStarted_ = false;
    return;
  }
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
  if (!config_.isHttp() && process_.state() != QProcess::Running) return -2;
  if (config_.isHttp() && !network_) network_ = new QNetworkAccessManager(this);
  const auto holder = std::make_shared<int>(-1);
  const int id = request(
      QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), tool}, {QStringLiteral("arguments"), arguments}},
      [this, tool, holder](const QJsonObject &result) {
        QStringList text;
        QByteArray imageData;
        QString imageMime;
        for (const QJsonValue &value : result.value(QStringLiteral("content")).toArray()) {
          const QJsonObject block = value.toObject();
          const QString type = block.value(QStringLiteral("type")).toString();
          if (type == QStringLiteral("text")) {
            text << block.value(QStringLiteral("text")).toString();
          } else if (type == QStringLiteral("image") && imageData.isEmpty()) {
            imageData = QByteArray::fromBase64(block.value(QStringLiteral("data")).toString().toLatin1());
            imageMime = block.value(QStringLiteral("mimeType")).toString();
            if (imageMime.isEmpty()) imageMime = QStringLiteral("image/png");
          }
        }
        const bool error = result.value(QStringLiteral("isError")).toBool(false);
        emit toolResult(config_.name, tool, text.join(QLatin1Char('\n')), !error, *holder,
                        imageData, imageMime);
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
                    false, id, QByteArray(), QString());
  } else {
    emit failed(config_.name, QStringLiteral("MCP request timed out"));
  }
}

void McpClient::send(const QJsonObject &message)
{
  if (config_.isHttp()) {
    sendHttp(message);
    return;
  }
  if (process_.state() != QProcess::Running) return;
  process_.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
}

void McpClient::sendHttp(const QJsonObject &message)
{
  if (!network_) return;
  QNetworkRequest request(QUrl(config_.url));
  request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
  request.setRawHeader("Accept", "application/json, text/event-stream");
  request.setRawHeader("MCP-Protocol-Version", "2024-11-05");
  if (!httpSessionId_.isEmpty()) request.setRawHeader("Mcp-Session-Id", httpSessionId_.toUtf8());
  for (auto it = config_.headers.constBegin(); it != config_.headers.constEnd(); ++it) {
    if (it.value().isString()) request.setRawHeader(it.key().toUtf8(), it.value().toString().toUtf8());
  }
  QNetworkReply *reply =
      network_->post(request, QJsonDocument(message).toJson(QJsonDocument::Compact));
  httpReplies_.insert(reply);
  connect(reply, &QNetworkReply::finished, this, [this, reply, message] {
    httpReplies_.remove(reply);
    const QByteArray session = reply->rawHeader("Mcp-Session-Id");
    if (!session.isEmpty()) httpSessionId_ = QString::fromUtf8(session);
    const bool hasId = message.contains(QStringLiteral("id"));
    if (hasId && !stopping_) {
      handleHttpFinished(message.value(QStringLiteral("id")).toInt(), reply);
    } else {
      reply->deleteLater();
    }
  });
}

void McpClient::handleHttpFinished(int requestId, QNetworkReply *reply)
{
  const QByteArray body = reply->readAll();
  const QByteArray contentType = reply->header(QNetworkRequest::ContentTypeHeader).toString().toLatin1().toLower();
  const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  const QString networkError = reply->error() == QNetworkReply::NoError ? QString() : reply->errorString();
  reply->deleteLater();
  if (status >= 400) {
    QString detail = QString::fromUtf8(body).trimmed().left(300);
    handleMessage(rpcErrorForId(requestId,
                                detail.isEmpty()
                                    ? QStringLiteral("MCP HTTP request failed (status %1)").arg(status)
                                    : QStringLiteral("MCP HTTP request failed (status %1): %2").arg(status).arg(detail)));
    return;
  }
  if (!networkError.isEmpty()) {
    handleMessage(rpcErrorForId(requestId, QStringLiteral("MCP HTTP request failed: ") + networkError));
    return;
  }
  const int before = pending_.size();
  handleJsonPayload(body, contentType);
  if (pending_.contains(requestId)) {
    // A 202/empty response to a request that expected a result.
    handleMessage(rpcErrorForId(requestId,
                                body.trimmed().isEmpty()
                                    ? QStringLiteral("MCP HTTP server returned an empty response")
                                    : QStringLiteral("MCP HTTP response did not contain a JSON-RPC result")));
  }
  Q_UNUSED(before);
}

void McpClient::handleJsonValue(const QJsonValue &value)
{
  if (value.isObject()) {
    handleMessage(value.toObject());
  } else if (value.isArray()) {
    for (const QJsonValue &entry : value.toArray()) handleJsonValue(entry);
  }
}

void McpClient::handleJsonPayload(const QByteArray &payload, const QByteArray &contentType)
{
  const QByteArray trimmed = payload.trimmed();
  if (trimmed.isEmpty()) return;
  if (contentType.contains("text/event-stream") || trimmed.startsWith("data:")
      || trimmed.contains("\ndata:")) {
    QString data;
    const auto flush = [this, &data] {
      if (data.trimmed().isEmpty()) {
        data.clear();
        return;
      }
      const QJsonDocument doc = QJsonDocument::fromJson(data.trimmed().toUtf8());
      data.clear();
      if (doc.isObject()) handleMessage(doc.object());
      else if (doc.isArray()) handleJsonValue(doc.array());
    };
    const QList<QByteArray> lines = trimmed.split('\n');
    for (QByteArray line : lines) {
      if (line.endsWith('\r')) line.chop(1);
      if (line.isEmpty()) {
        flush();
      } else if (line.startsWith("data:")) {
        if (!data.isEmpty()) data += QLatin1Char('\n');
        data += QString::fromUtf8(line.mid(5)).trimmed();
      }
    }
    flush();
    return;
  }
  const QJsonDocument doc = QJsonDocument::fromJson(trimmed);
  if (doc.isObject()) handleMessage(doc.object());
  else if (doc.isArray()) handleJsonValue(doc.array());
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
    emit toolResult(config_.name, it.value(), reason, false, it.key(), QByteArray(), QString());
  }
}

int McpClient::request(const QString &method, const QJsonObject &params,
                       std::function<void(const QJsonObject &)> callback, int timeoutMs)
{
  if (config_.isHttp()) {
    if (!network_) network_ = new QNetworkAccessManager(this);
  } else if (process_.state() != QProcess::Running) {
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
  const QJsonValue idValue = message.value(QStringLiteral("id"));
  const int id = idValue.isString() ? idValue.toString().toInt() : idValue.toInt();
  const auto callback = pending_.take(id);
  settleRequestTimer(id);
  if (message.contains(QStringLiteral("error"))) {
    const QString error = message.value(QStringLiteral("error")).toObject()
                              .value(QStringLiteral("message")).toString();
    const QString tool = pendingTools_.take(id);
    if (!tool.isEmpty()) emit toolResult(config_.name, tool, error, false, id, QByteArray(), QString());
    else emit failed(config_.name, error);
    return;
  }
  pendingTools_.remove(id);
  if (callback) callback(message.value(QStringLiteral("result")).toObject());
}

} // namespace lazycoder
