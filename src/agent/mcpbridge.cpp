#include "agent/mcpbridge.h"

#include "agent/tools.h"
#include "core/logger.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>

#include <iostream>
#include <string>

namespace lazycoder {

namespace {

constexpr int kMaxBridgeLine = 4 * 1024 * 1024;
// Tool results can carry a base64 PNG screenshot; allow larger reply lines.
constexpr int kMaxBridgeReply = 32 * 1024 * 1024;

QJsonArray teamToolDefinitions()
{
  const auto stringProp = [](const QString &description) {
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("description"), description}};
  };
  const QJsonObject stringList{
      {QStringLiteral("type"), QStringLiteral("array")},
      {QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}}};
  const auto enumProp = [](const QStringList &values) {
    QJsonArray options;
    for (const QString &value : values) options.append(value);
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("enum"), options}};
  };

  QJsonObject ticketProperties;
  ticketProperties[QStringLiteral("id")] = stringProp(QStringLiteral("Ticket id such as T1"));
  ticketProperties[QStringLiteral("title")] = stringProp(QStringLiteral("Short title"));
  ticketProperties[QStringLiteral("goal")] = stringProp(QStringLiteral("Concrete goal for the owner"));
  ticketProperties[QStringLiteral("files")] = stringList;
  ticketProperties[QStringLiteral("dependencies")] = stringList;
  ticketProperties[QStringLiteral("check")] =
      stringProp(QStringLiteral("Shell check command, or 'none'"));
  ticketProperties[QStringLiteral("owner")] = stringProp(QStringLiteral("Owner role name or id"));

  QJsonObject ticketItem;
  ticketItem[QStringLiteral("type")] = QStringLiteral("object");
  ticketItem[QStringLiteral("properties")] = ticketProperties;
  ticketItem[QStringLiteral("required")] =
      QJsonArray{QStringLiteral("title"), QStringLiteral("owner")};

  QJsonObject planSchema;
  planSchema[QStringLiteral("type")] = QStringLiteral("object");
  planSchema[QStringLiteral("properties")] =
      QJsonObject{{QStringLiteral("tickets"),
                   QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
                               {QStringLiteral("items"), ticketItem}}}};
  planSchema[QStringLiteral("required")] = QJsonArray{QStringLiteral("tickets")};

  QJsonObject planTickets;
  planTickets[QStringLiteral("name")] = QStringLiteral("plan_tickets");
  planTickets[QStringLiteral("description")] =
      QStringLiteral("Team Mode planner: submit the complete ticket plan for the project. "
                     "Call once with every ticket, then end your turn.");
  planTickets[QStringLiteral("inputSchema")] = planSchema;

  QJsonObject resultSchema;
  resultSchema[QStringLiteral("type")] = QStringLiteral("object");
  resultSchema[QStringLiteral("properties")] =
      QJsonObject{{QStringLiteral("status"),
                   enumProp({QStringLiteral("done"), QStringLiteral("no_change_needed")})},
                  {QStringLiteral("summary"), stringProp(QStringLiteral("What changed and why"))},
                  {QStringLiteral("files"), stringList},
                  {QStringLiteral("evidence"),
                   stringProp(QStringLiteral("Diff/check details proving the goal"))}};
  resultSchema[QStringLiteral("required")] = QJsonArray{QStringLiteral("summary")};

  QJsonObject submitResult;
  submitResult[QStringLiteral("name")] = QStringLiteral("submit_result");
  submitResult[QStringLiteral("description")] =
      QStringLiteral("Team Mode ticket owner: submit the completed ticket result for application "
                     "verification. Call once, then end your turn.");
  submitResult[QStringLiteral("inputSchema")] = resultSchema;

  QJsonObject reviewSchema;
  reviewSchema[QStringLiteral("type")] = QStringLiteral("object");
  reviewSchema[QStringLiteral("properties")] =
      QJsonObject{{QStringLiteral("verdict"),
                   enumProp({QStringLiteral("approve"), QStringLiteral("changes")})},
                  {QStringLiteral("reasons"),
                   stringProp(QStringLiteral("Why the verdict was chosen"))},
                  {QStringLiteral("evidence"), stringList}};
  reviewSchema[QStringLiteral("required")] =
      QJsonArray{QStringLiteral("verdict"), QStringLiteral("reasons"), QStringLiteral("evidence")};

  QJsonObject submitReview;
  submitReview[QStringLiteral("name")] = QStringLiteral("submit_review");
  submitReview[QStringLiteral("description")] =
      QStringLiteral("Team Mode reviewer: submit the structured review verdict. Call once, then "
                     "end your turn.");
  submitReview[QStringLiteral("inputSchema")] = reviewSchema;

  QJsonObject renderSchema;
  renderSchema[QStringLiteral("type")] = QStringLiteral("object");
  QJsonObject renderProps;
  renderProps[QStringLiteral("type")] = enumProp({QStringLiteral("card"), QStringLiteral("board"),
                                                  QStringLiteral("project-status"), QStringLiteral("stats"),
                                                  QStringLiteral("table"), QStringLiteral("list"),
                                                  QStringLiteral("timeline"), QStringLiteral("progress"),
                                                  QStringLiteral("chart")});
  renderProps[QStringLiteral("title")] = stringProp(QStringLiteral("Card title"));
  renderProps[QStringLiteral("subtitle")] = stringProp(QStringLiteral("Short subtitle"));
  renderProps[QStringLiteral("body")] = stringProp(QStringLiteral("Body text"));
  renderProps[QStringLiteral("tone")] = stringProp(QStringLiteral("info | success | warning | danger | neutral"));
  renderProps[QStringLiteral("items")] = QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
                                                      {QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}}}};
  renderProps[QStringLiteral("columns")] = stringList;
  renderProps[QStringLiteral("rows")] = QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
                                                     {QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")}}}};
  renderProps[QStringLiteral("actions")] = QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
                                                        {QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}}}};
  renderProps[QStringLiteral("ui")] = QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                                                   {QStringLiteral("description"), QStringLiteral("Nested UI spec (type/title/items/...)")}};
  renderSchema[QStringLiteral("properties")] = renderProps;
  QJsonObject renderUi;
  renderUi[QStringLiteral("name")] = QStringLiteral("render_ui");
  renderUi[QStringLiteral("description")] =
      QStringLiteral("Team Mode generative UI: render a declarative card/board/table/stats/list/chart "
                     "inside the team chat. Use for project status, plans, summaries or any UI the user needs.");
  renderUi[QStringLiteral("inputSchema")] = renderSchema;

  QJsonObject botSchema;
  botSchema[QStringLiteral("type")] = QStringLiteral("object");
  botSchema[QStringLiteral("properties")] =
      QJsonObject{{QStringLiteral("name"), stringProp(QStringLiteral("New bot name (unique)"))},
                  {QStringLiteral("kind"), enumProp({QStringLiteral("junior"), QStringLiteral("senior"),
                                                     QStringLiteral("lead"), QStringLiteral("manager")})},
                  {QStringLiteral("prompt"), stringProp(QStringLiteral("System prompt / responsibilities"))},
                  {QStringLiteral("model"), stringProp(QStringLiteral("Optional model id; inherits yours when omitted"))}};
  botSchema[QStringLiteral("required")] = QJsonArray{QStringLiteral("name"), QStringLiteral("prompt")};
  QJsonObject createBot;
  createBot[QStringLiteral("name")] = QStringLiteral("create_bot");
  createBot[QStringLiteral("description")] =
      QStringLiteral("Team Mode: create a sub-bot that works for you (PM and every role can create their "
                     "own bots). The new bot appears in the team chat and sidebar.");
  createBot[QStringLiteral("inputSchema")] = botSchema;

  QJsonObject messageSchema;
  messageSchema[QStringLiteral("type")] = QStringLiteral("object");
  messageSchema[QStringLiteral("properties")] =
      QJsonObject{{QStringLiteral("to"), stringProp(QStringLiteral("Target bot name or role id"))},
                  {QStringLiteral("text"), stringProp(QStringLiteral("Message for the other bot"))},
                  {QStringLiteral("message"), stringProp(QStringLiteral("Alias for text"))}};
  messageSchema[QStringLiteral("required")] = QJsonArray{QStringLiteral("to")};
  QJsonObject messageBot;
  messageBot[QStringLiteral("name")] = QStringLiteral("message_bot");
  messageBot[QStringLiteral("description")] =
      QStringLiteral("Team Mode: send a direct message to another bot (visible in the shared team chat). "
                     "Use it to coordinate, ask questions or hand over work without resending the whole chat.");
  messageBot[QStringLiteral("inputSchema")] = messageSchema;

  return QJsonArray{planTickets, submitResult, submitReview, renderUi, createBot, messageBot};
}

// mcp-tools.js mcpToolDefinitions: OpenAI-style definitions -> MCP tools.
QJsonArray mcpToolDefinitions()
{
  QJsonArray out;
  QVector<ToolSchema> definitions = ToolRegistry::schemas();
  definitions.append(ToolRegistry::goalCompleteSchema());
  // Memory tools are gated by the per-workspace memory setting at execution
  // time; exposing them through the bridge lets OpenCode call them directly.
  definitions.append(ToolRegistry::memoryRecallSchema());
  definitions.append(ToolRegistry::memorySaveSchema());
  definitions.append(ToolRegistry::memoryForgetSchema());
  for (const ToolSchema &definition : definitions) {
    out.append(QJsonObject{{QStringLiteral("name"), definition.name},
                           {QStringLiteral("description"), definition.description},
                           {QStringLiteral("inputSchema"), definition.parameters}});
  }
  for (const QJsonValue &teamTool : teamToolDefinitions()) out.append(teamTool);
  return out;
}

} // namespace

McpBridge::McpBridge(ExecuteFn execute, QObject *parent)
    : QObject(parent), execute_(std::move(execute)), server_(new QTcpServer(this))
{
  connect(server_, &QTcpServer::newConnection, this, &McpBridge::onNewConnection);
  if (!server_->listen(QHostAddress::LocalHost, 0)) {
    logWarn(QStringLiteral("mcp bridge: ") + server_->errorString());
    return;
  }
  port_ = server_->serverPort();
  logInfo(QStringLiteral("mcp bridge listening on 127.0.0.1:%1").arg(port_));
}

McpBridge::~McpBridge()
{
  for (QTcpSocket *socket : buffers_.keys()) socket->disconnectFromHost();
  server_->close();
}

QString McpBridge::tokenFor(const QString &sessionId)
{
  for (auto it = sessionsByToken_.constBegin(); it != sessionsByToken_.constEnd(); ++it) {
    if (it.value() == sessionId) return it.key();
  }
  const QString token = QUuid::createUuid().toString(QUuid::WithoutBraces);
  sessionsByToken_.insert(token, sessionId);
  return token;
}

void McpBridge::revokeSession(const QString &sessionId)
{
  const QStringList tokens = sessionsByToken_.keys(sessionId);
  for (const QString &token : tokens) sessionsByToken_.remove(token);
}

QJsonObject McpBridge::mcpServerFor(const QString &sessionId)
{
  if (port_ <= 0) return QJsonObject();
  return QJsonObject{
      {QStringLiteral("name"), QStringLiteral("lazycoder")},
      {QStringLiteral("command"), QCoreApplication::applicationFilePath()},
      {QStringLiteral("args"), QJsonArray{QStringLiteral("--mcp-bridge")}},
      {QStringLiteral("env"),
       QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("LAZYCODER_MCP_PORT")},
                              {QStringLiteral("value"), QString::number(port_)}},
                  QJsonObject{{QStringLiteral("name"), QStringLiteral("LAZYCODER_MCP_TOKEN")},
                              {QStringLiteral("value"), tokenFor(sessionId)}}}}};
}

void McpBridge::onNewConnection()
{
  while (server_->hasPendingConnections()) {
    QTcpSocket *socket = server_->nextPendingConnection();
    buffers_[socket] = QByteArray();
    connect(socket, &QTcpSocket::readyRead, this, [this, socket] { onSocketData(socket); });
    connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
      buffers_.remove(socket);
      socket->deleteLater();
    });
  }
}

void McpBridge::onSocketData(QTcpSocket *socket)
{
  QByteArray &stored = buffers_[socket];
  stored += socket->readAll();
  if (stored.size() > kMaxBridgeLine) {
    socket->disconnectFromHost();
    return;
  }
  // Detach the buffered bytes before executing: replies may disconnect the
  // socket, which removes its buffer entry mid-loop. Preserve any trailing
  // partial line until the next TCP chunk arrives.
  const QByteArray buffer = stored;
  stored.clear();

  int offset = 0;
  int index = 0;
  while ((index = int(buffer.indexOf('\n', offset))) >= 0) {
    const QString line = QString::fromUtf8(buffer.mid(offset, index - offset)).trimmed();
    offset = index + 1;
    if (line.isEmpty()) continue;
    const QJsonDocument doc = QJsonDocument::fromJson(line.toUtf8());
    if (!doc.isObject()) continue;
    const QJsonObject request = doc.object();
    const QString sessionId = sessionsByToken_.value(request.value(QStringLiteral("token")).toString());
    if (sessionId.isEmpty()) {
      socket->write(QJsonDocument(QJsonObject{{QStringLiteral("error"),
                                                QStringLiteral("Unknown tool bridge token")}})
                        .toJson(QJsonDocument::Compact)
                    + '\n');
      socket->disconnectFromHost();
      return;
    }
    if (request.value(QStringLiteral("listTools")).toBool()) {
      QJsonArray tools = mcpToolDefinitions();
      if (extraTools_) {
        for (const QJsonValue &extra : extraTools_()) tools.append(extra);
      }
      socket->write(QJsonDocument(QJsonObject{{QStringLiteral("tools"), tools}})
                        .toJson(QJsonDocument::Compact)
                    + '\n');
      socket->disconnectFromHost();
      return;
    }
    const QString name = request.value(QStringLiteral("name")).toString();
    const QJsonObject args = request.value(QStringLiteral("args")).toObject();
    QPointer<QTcpSocket> guard(socket);
    execute_(sessionId, name, args, [guard](const QString &text, bool ok,
                                            const QByteArray &imageData,
                                            const QString &imageMime) {
      if (!guard) return;
      QJsonObject reply = ok ? QJsonObject{{QStringLiteral("text"), text}}
                             : QJsonObject{{QStringLiteral("error"), text}};
      if (ok && !imageData.isEmpty()) {
        reply[QStringLiteral("image")] =
            QJsonObject{{QStringLiteral("mime"), imageMime.isEmpty()
                                                    ? QStringLiteral("image/png")
                                                    : imageMime},
                        {QStringLiteral("data"), QString::fromLatin1(imageData.toBase64())}};
      }
      guard->write(QJsonDocument(reply).toJson(QJsonDocument::Compact) + '\n');
      guard->disconnectFromHost();
    });
  }
  if (offset < buffer.size()) {
    if (auto it = buffers_.find(socket); it != buffers_.end()) {
      it.value() = buffer.mid(offset) + it.value();
    }
  }
}

// ------------------------------------------------------------------- client
// One synchronous loopback request for the current tool list. Returns an
// empty array when the app is unavailable so the caller keeps the static
// built-ins instead of exposing no tools at all.
QJsonArray queryBridgeTools(int port, const QString &token)
{
  if (port <= 0 || token.isEmpty()) return {};
  QTcpSocket socket;
  socket.connectToHost(QHostAddress::LocalHost, quint16(port));
  if (!socket.waitForConnected(3000)) return {};
  socket.write(QJsonDocument(QJsonObject{{QStringLiteral("token"), token},
                                          {QStringLiteral("listTools"), true}})
                   .toJson(QJsonDocument::Compact)
               + '\n');
  QByteArray reply;
  while (reply.size() <= kMaxBridgeReply) {
    if (socket.bytesAvailable() > 0) {
      reply += socket.readAll();
      if (reply.contains('\n')) break;
    } else if (!socket.waitForReadyRead(3000)) {
      break;
    }
  }
  const int newline = reply.indexOf('\n');
  const QJsonDocument doc =
      QJsonDocument::fromJson(reply.left(newline < 0 ? reply.size() : newline));
  return doc.object().value(QStringLiteral("tools")).toArray();
}

// mcp-tools.js serverSource: newline-delimited JSON-RPC over stdio, one TCP
// round-trip per tool call (180s timeout, 4 MiB line cap).
int runMcpBridgeClient()
{
  const int port = qEnvironmentVariableIntValue("LAZYCODER_MCP_PORT");
  const QString token = qEnvironmentVariable("LAZYCODER_MCP_TOKEN");
  const QJsonArray staticTools = mcpToolDefinitions();

  const auto writeLine = [](const QJsonObject &message) {
    std::cout << QJsonDocument(message).toJson(QJsonDocument::Compact).constData() << '\n';
    std::cout.flush();
  };

  std::string rawLine;
  while (std::getline(std::cin, rawLine)) {
    const QString line = QString::fromStdString(rawLine).trimmed();
    if (line.isEmpty()) continue;
    const QJsonDocument doc = QJsonDocument::fromJson(line.toUtf8());
    if (!doc.isObject()) continue;
    const QJsonObject message = doc.object();
    const QString method = message.value(QStringLiteral("method")).toString();
    const bool hasId = message.contains(QStringLiteral("id")) && !message.value(QStringLiteral("id")).isNull();
    const QJsonValue id = message.value(QStringLiteral("id"));
    const QJsonObject params = message.value(QStringLiteral("params")).toObject();

    QJsonObject result;
    QString errorMessage;
    bool handled = true;

    if (method == QStringLiteral("initialize")) {
      const QString protocol = params.value(QStringLiteral("protocolVersion")).toString();
      result = QJsonObject{
          {QStringLiteral("protocolVersion"), protocol.isEmpty() ? QStringLiteral("2024-11-05") : protocol},
          {QStringLiteral("capabilities"),
           QJsonObject{{QStringLiteral("tools"), QJsonObject()},
                       {QStringLiteral("resources"), QJsonObject()},
                       {QStringLiteral("prompts"), QJsonObject()}}},
          {QStringLiteral("serverInfo"),
           QJsonObject{{QStringLiteral("name"), QStringLiteral("lazycoder-tools")},
                       {QStringLiteral("version"), QStringLiteral("1.0.0")}}},
      };
    } else if (method == QStringLiteral("notifications/initialized")
               || method == QStringLiteral("notifications/cancelled")) {
      handled = false;
    } else if (method == QStringLiteral("ping")) {
      result = QJsonObject();
    } else if (method == QStringLiteral("tools/list")) {
      QJsonArray listed = queryBridgeTools(port, token);
      if (listed.isEmpty()) listed = staticTools;
      result = QJsonObject{{QStringLiteral("tools"), listed}};
    } else if (method == QStringLiteral("resources/list")) {
      result = QJsonObject{{QStringLiteral("resources"), QJsonArray{}}};
    } else if (method == QStringLiteral("prompts/list")) {
      result = QJsonObject{{QStringLiteral("prompts"), QJsonArray{}}};
    } else if (method == QStringLiteral("tools/call")) {
      const QString name = params.value(QStringLiteral("name")).toString();
      const QJsonObject args = params.value(QStringLiteral("arguments")).toObject();
      QString text;
      QByteArray imageData;
      QString imageMime;
      bool ok = false;
      if (port <= 0 || token.isEmpty()) {
        text = QStringLiteral("The LazyCode tool bridge is not configured.");
      } else {
        QTcpSocket socket;
        socket.connectToHost(QHostAddress::LocalHost, quint16(port));
        if (!socket.waitForConnected(5000)) {
          text = QStringLiteral("Tool bridge timed out.");
        } else {
          socket.write(QJsonDocument(QJsonObject{{QStringLiteral("token"), token},
                                                  {QStringLiteral("name"), name},
                                                  {QStringLiteral("args"), args}})
                           .toJson(QJsonDocument::Compact)
                       + '\n');
          socket.waitForReadyRead(180000);
          QString replyText;
          while (socket.bytesAvailable() > 0 || socket.state() == QAbstractSocket::ConnectedState) {
            const QByteArray chunk = socket.readAll();
            if (chunk.isEmpty()) break;
            replyText += QString::fromUtf8(chunk);
            if (replyText.size() > kMaxBridgeReply) break;
            if (replyText.contains(QLatin1Char('\n'))) break;
            if (!socket.waitForReadyRead(180000)) break;
          }
          const int newline = replyText.indexOf(QLatin1Char('\n'));
          const QJsonDocument replyDoc =
              QJsonDocument::fromJson(replyText.left(newline < 0 ? replyText.size() : newline).toUtf8());
          const QJsonObject reply = replyDoc.object();
          if (reply.value(QStringLiteral("error")).isString() && !reply.value(QStringLiteral("error")).toString().isEmpty()) {
            text = reply.value(QStringLiteral("error")).toString();
          } else if (replyDoc.isObject()) {
            ok = true;
            text = reply.value(QStringLiteral("text")).toString();
            const QJsonObject image = reply.value(QStringLiteral("image")).toObject();
            if (!image.isEmpty()) {
              imageMime = image.value(QStringLiteral("mime")).toString();
              if (imageMime.isEmpty()) imageMime = QStringLiteral("image/png");
              imageData = QByteArray::fromBase64(
                  image.value(QStringLiteral("data")).toString().toLatin1());
            }
          } else {
            text = QStringLiteral("Tool bridge timed out.");
          }
        }
      }
      QJsonArray content;
      content.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                 {QStringLiteral("text"), text}});
      if (!imageData.isEmpty()) {
        content.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("image")},
                                   {QStringLiteral("data"),
                                    QString::fromLatin1(imageData.toBase64())},
                                   {QStringLiteral("mimeType"), imageMime}});
      }
      result = QJsonObject{{QStringLiteral("content"), content},
                           {QStringLiteral("isError"), !ok}};
    } else {
      errorMessage = QStringLiteral("Unsupported method: ") + method;
    }

    if (!hasId) continue;
    if (!errorMessage.isEmpty()) {
      writeLine(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                            {QStringLiteral("id"), id},
                            {QStringLiteral("error"),
                             QJsonObject{{QStringLiteral("code"), -32601},
                                         {QStringLiteral("message"), errorMessage}}}});
    } else if (handled) {
      writeLine(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                            {QStringLiteral("id"), id},
                            {QStringLiteral("result"), result}});
    }
  }
  return 0;
}

} // namespace lazycoder
