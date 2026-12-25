// Agent-tool (subagent) coverage through the real AgentLoop and a scripted
// in-process OpenAI-compatible server. No real API calls.
#include "agent/agentloop.h"
#include "agent/swarm.h"
#include "core/conversationstore.h"
#include "core/settings.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

using namespace lazycoder;

namespace {

QByteArray textSse(const QString &text)
{
  const QJsonObject chunk{
      {QStringLiteral("choices"),
       QJsonArray{QJsonObject{{QStringLiteral("delta"),
                               QJsonObject{{QStringLiteral("content"), text}}}}}}};
  return "data: " + QJsonDocument(chunk).toJson(QJsonDocument::Compact) + "\n\n"
      + "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
      + "data: [DONE]\n\n";
}

QByteArray toolCallsSse(const QVector<QPair<QString, QJsonObject>> &calls)
{
  QJsonArray toolCalls;
  for (int i = 0; i < calls.size(); ++i) {
    const QByteArray arguments =
        QJsonDocument(calls[i].second).toJson(QJsonDocument::Compact);
    toolCalls.append(QJsonObject{
        {QStringLiteral("index"), i},
        {QStringLiteral("id"), QStringLiteral("call_%1_%2").arg(i).arg(qHash(arguments) & 0xffff)},
        {QStringLiteral("type"), QStringLiteral("function")},
        {QStringLiteral("function"),
         QJsonObject{{QStringLiteral("name"), calls[i].first},
                     {QStringLiteral("arguments"), QString::fromUtf8(arguments)}}}});
  }
  const QJsonObject chunk{
      {QStringLiteral("choices"),
       QJsonArray{QJsonObject{{QStringLiteral("delta"),
                               QJsonObject{{QStringLiteral("tool_calls"), toolCalls}}}}}}};
  return "data: " + QJsonDocument(chunk).toJson(QJsonDocument::Compact) + "\n\n"
      + "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"tool_calls\"}]}\n\n"
      + "data: [DONE]\n\n";
}

class MockServer : public QObject {
public:
  struct Reply {
    QByteArray sse;
    int delayMs = 0;
    int status = 200;
  };
  using Handler = std::function<Reply(const QJsonObject &)>;

  MockServer(Handler handler, QObject *parent = nullptr)
      : QObject(parent), handler_(std::move(handler))
  {
    connect(&server_, &QTcpServer::newConnection, this, [this] {
      while (QTcpSocket *socket = server_.nextPendingConnection()) {
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
      }
    });
  }

  bool listen() { return server_.listen(QHostAddress::LocalHost); }
  QString baseUrl() const
  {
    return QStringLiteral("http://127.0.0.1:%1/v1").arg(server_.serverPort());
  }

private:
  void read(QTcpSocket *socket)
  {
    if (responded_.contains(socket)) {
      socket->readAll();
      return;
    }
    QByteArray &buffer = buffers_[socket];
    buffer += socket->readAll();
    const int headerEnd = buffer.indexOf("\r\n\r\n");
    if (headerEnd < 0) return;
    const QByteArray lower = buffer.toLower();
    const int lengthAt = lower.indexOf("content-length:");
    if (lengthAt < 0) return;
    const int lengthEnd = buffer.indexOf("\r\n", lengthAt);
    const int bodyLength = buffer.mid(lengthAt + 15, lengthEnd - lengthAt - 15).trimmed().toInt();
    if (buffer.size() - (headerEnd + 4) < bodyLength) return;
    const QJsonObject request =
        QJsonDocument::fromJson(buffer.mid(headerEnd + 4, bodyLength)).object();
    const Reply reply = handler_(request);
    responded_.insert(socket);
    const QByteArray head = reply.status == 200
        ? QByteArray("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n")
        : QByteArray("HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n");
    const QByteArray body = reply.status == 200
        ? reply.sse
        : QByteArray("{\"error\":{\"message\":\"scripted child failure\"}}");
    if (reply.delayMs > 0) {
      QPointer<QTcpSocket> guard(socket);
      QTimer::singleShot(reply.delayMs, this, [guard, head, body] {
        if (!guard) return;
        guard->write(head + body);
        guard->disconnectFromHost();
      });
    } else {
      socket->write(head + body);
      socket->disconnectFromHost();
    }
  }

  QTcpServer server_;
  Handler handler_;
  QHash<QTcpSocket *, QByteArray> buffers_;
  QSet<QTcpSocket *> responded_;
};

QStringList toolNames(const QJsonObject &request)
{
  QStringList names;
  for (const QJsonValue &value : request.value(QStringLiteral("tools")).toArray()) {
    names.append(value.toObject().value(QStringLiteral("function")).toObject()
                     .value(QStringLiteral("name")).toString());
  }
  return names;
}

QStringList toolResultContents(const QJsonObject &request)
{
  QStringList out;
  for (const QJsonValue &value : request.value(QStringLiteral("messages")).toArray()) {
    const QJsonObject message = value.toObject();
    if (message.value(QStringLiteral("role")).toString() == QStringLiteral("tool")) {
      out.append(message.value(QStringLiteral("content")).toString());
    }
  }
  return out;
}

QJsonArray messagesOf(const QJsonObject &request)
{
  return request.value(QStringLiteral("messages")).toArray();
}

QString systemText(const QJsonObject &request)
{
  for (const QJsonValue &value : messagesOf(request)) {
    const QJsonObject message = value.toObject();
    if (message.value(QStringLiteral("role")).toString() == QStringLiteral("system")) {
      return message.value(QStringLiteral("content")).toString();
    }
  }
  return {};
}

QString lastUserText(const QJsonObject &request)
{
  const QJsonArray messages = messagesOf(request);
  for (int i = messages.size() - 1; i >= 0; --i) {
    const QJsonObject message = messages[i].toObject();
    if (message.value(QStringLiteral("role")).toString() == QStringLiteral("user")) {
      return message.value(QStringLiteral("content")).toString();
    }
  }
  return {};
}

bool hasToolResult(const QJsonObject &request)
{
  return !toolResultContents(request).isEmpty();
}

bool hasToolResultSinceLastUser(const QJsonObject &request)
{
  const QJsonArray messages = messagesOf(request);
  for (int i = messages.size() - 1; i >= 0; --i) {
    const QJsonObject message = messages[i].toObject();
    const QString role = message.value(QStringLiteral("role")).toString();
    if (role == QStringLiteral("user")) return false;
    if (role == QStringLiteral("tool")) return true;
  }
  return false;
}

void writeFile(const QString &path, const QString &text)
{
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write(text.toUtf8());
  file.close();
}

void writeRole(const QString &workspace, const QString &fileName, const QString &text)
{
  const QString dir = QDir(workspace).filePath(QStringLiteral(".lazycoder/agents"));
  QVERIFY(QDir().mkpath(dir));
  writeFile(QDir(dir).filePath(fileName), text);
}

bool waitForFinished(AgentLoop *loop, const QString &sessionId, const QString &requestId,
                     int timeoutMs = 8000)
{
  bool done = false;
  QMetaObject::Connection c1 = QObject::connect(loop, &AgentLoop::turnFinished, loop,
                                                [&](const QString &sid, const QString &rid) {
                                                  if (sid == sessionId && rid == requestId) done = true;
                                                });
  QMetaObject::Connection c2 = QObject::connect(loop, &AgentLoop::turnFailed, loop,
                                                [&](const QString &sid, const QString &rid,
                                                    const QString &, bool) {
                                                  if (sid == sessionId && rid == requestId) done = true;
                                                });
  const bool ok = QTest::qWaitFor([&] { return done; }, timeoutMs);
  QObject::disconnect(c1);
  QObject::disconnect(c2);
  return ok;
}

AgentLoop::Request makeRequest(const QString &sessionId, const QString &requestId,
                               const QString &content, const QString &baseUrl)
{
  AgentLoop::Request request;
  request.sessionId = sessionId;
  request.requestId = requestId;
  request.content = content;
  request.model.baseUrl = baseUrl;
  request.model.model = QStringLiteral("mock-model");
  return request;
}

} // namespace

class TestTaskAgent : public QObject {
  Q_OBJECT
private slots:
  void definitionsBuiltinsValidationAndSessionFile()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    writeRole(dir.path(), QStringLiteral("reviewer2.md"),
              QStringLiteral("---\nname: reviewer2\ndescription: Reviews code\ntools: [Read, Grep]\n"
                             "disallowedTools: [Grep]\nmodel: strong\npermissionMode: plan\n"
                             "max_turns: 7\nbackground: true\n---\nYou are a reviewer.\n"));
    writeRole(dir.path(), QStringLiteral("broken.md"),
              QStringLiteral("---\nname: broken\ntools: [Read]\n---\nNo description.\n"));
    const RoleRegistry roles = RoleRegistry::load(dir.path());
    QVERIFY(roles.contains(QStringLiteral("general-purpose")));
    QVERIFY(roles.contains(QStringLiteral("explore")));
    QVERIFY(roles.contains(QStringLiteral("plan")));
    const AgentRole custom = roles.role(QStringLiteral("reviewer2"));
    QCOMPARE(custom.description, QStringLiteral("Reviews code"));
    QCOMPARE(custom.allowedTools, (QStringList{QStringLiteral("Read"), QStringLiteral("Grep")}));
    QCOMPARE(custom.disallowedTools, (QStringList{QStringLiteral("Grep")}));
    QCOMPARE(custom.model, QStringLiteral("strong"));
    QCOMPARE(custom.permissionMode, QStringLiteral("plan"));
    QCOMPARE(custom.maxTurns, 7);
    QVERIFY(custom.background);
    QVERIFY2(roles.warnings().size() == 1, qPrintable(roles.warnings().join(QStringLiteral(" | "))));
    QVERIFY(roles.warnings().first().contains(QStringLiteral("broken.md")));
    QVERIFY(roles.warnings().first().contains(QStringLiteral("description")));

    // Session-only JSON definitions: valid entry added, invalid entry skipped
    // with a warning naming the file and reason.
    QVector<AgentRole> sessionRoles;
    const QStringList warnings = parseAgentDefinitionsJson(
        QStringLiteral("[{\"name\":\"auditor\",\"description\":\"Checks code\","
                       "\"prompt\":\"Audit only.\",\"tools\":[\"read_file\"]},"
                       "{\"name\":\"\",\"description\":\"no name\"}]"),
        QStringLiteral("/tmp/session-agents.json"), &sessionRoles);
    QCOMPARE(sessionRoles.size(), 1);
    QCOMPARE(sessionRoles.first().name, QStringLiteral("auditor"));
    QCOMPARE(sessionRoles.first().systemPrompt, QStringLiteral("Audit only."));
    QVERIFY(warnings.size() == 1);
    QVERIFY(warnings.first().contains(QStringLiteral("/tmp/session-agents.json")));

    const RoleRegistry merged = RoleRegistry::load(dir.path(), sessionRoles);
    QVERIFY(merged.contains(QStringLiteral("auditor")));

    // A session definition file loads through the loop and reports bad files.
    QTemporaryDir jsonDir;
    QVERIFY(jsonDir.isValid());
    const QString jsonPath = QDir(jsonDir.path()).filePath(QStringLiteral("agents.json"));
    writeFile(jsonPath, QStringLiteral("{\"name\":\"solo\",\"description\":\"Solo agent\","
                                       "\"prompt\":\"Work alone.\",\"tools\":[\"read_file\"]}"));
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    AgentLoop loop(&store, &settings);
    QVERIFY(loop.setSessionAgentDefinitionsFile(jsonPath).isEmpty());
    QVERIFY(loop.agentDefinitions(dir.path()).contains(QStringLiteral("solo")));
    const QStringList bad = loop.setSessionAgentDefinitionsFile(
        QDir(jsonDir.path()).filePath(QStringLiteral("missing.json")));
    QVERIFY(!bad.isEmpty());
    QVERIFY(bad.first().contains(QStringLiteral("missing.json")));
  }

  void childContextIsolationToolRestrictionAndResultShape()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    writeRole(dir.path(), QStringLiteral("probe.md"),
              QStringLiteral("---\nname: probe\ndescription: Probe agent\ntools: [Read]\n"
                             "can_write: false\n---\nPROBE_PROMPT_SENTINEL read and report.\n"));
    QJsonObject childFirstRequest;
    QJsonObject childSecondRequest;
    int childRequests = 0;
    MockServer server([&](const QJsonObject &request) -> MockServer::Reply {
      const QString system = systemText(request);
      if (system.contains(QStringLiteral("PROBE_PROMPT_SENTINEL"))) {
        ++childRequests;
        if (!hasToolResult(request)) {
          childFirstRequest = request;
          // The model asks for write_file even though the role only allows Read.
          return {toolCallsSse({{QStringLiteral("write_file"),
                                 QJsonObject{{QStringLiteral("path"), QStringLiteral("x.txt")},
                                             {QStringLiteral("content"), QStringLiteral("no")}}}}), 0, 200};
        }
        childSecondRequest = request;
        return {textSse(QStringLiteral("report: ok")), 0, 200};
      }
      if (!hasToolResult(request)) {
        return {toolCallsSse({{QStringLiteral("task"),
                               QJsonObject{{QStringLiteral("description"), QStringLiteral("probe work")},
                                           {QStringLiteral("prompt"), QStringLiteral("CHILD_PROMPT_SENTINEL inspect")},
                                           {QStringLiteral("subagent_type"), QStringLiteral("probe")}}}}), 0, 200};
      }
      return {textSse(QStringLiteral("parent done")), 0, 200};
    });
    QVERIFY(server.listen());

    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    settings.swarmEnabled = false;
    settings.permissionWrite = true;
    AgentLoop loop(&store, &settings);
    const QString parentId = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent")).id;
    const AgentLoop::Request request =
        makeRequest(parentId, QStringLiteral("req-iso"), QStringLiteral("PARENT_SECRET_TEXT"), server.baseUrl());
    QVERIFY(loop.start(request));
    QVERIFY(waitForFinished(&loop, parentId, request.requestId));

    QCOMPARE(childRequests, 2);
    // Child context: no parent history, no parent system prompt.
    const QJsonArray childSystemMessages = messagesOf(childFirstRequest);
    int userMessages = 0;
    for (const QJsonValue &value : childSystemMessages) {
      const QJsonObject message = value.toObject();
      if (message.value(QStringLiteral("role")).toString() == QStringLiteral("user")) ++userMessages;
      QVERIFY(!message.value(QStringLiteral("content")).toString().contains(QStringLiteral("PARENT_SECRET_TEXT")));
    }
    QCOMPARE(userMessages, 1);
    QVERIFY(systemText(childFirstRequest).contains(QStringLiteral("PROBE_PROMPT_SENTINEL")));
    QVERIFY(systemText(childFirstRequest).contains(QStringLiteral("Environment:")));
    // Tool list dropped write tools and kept the role's read tool.
    const QStringList childTools = toolNames(childFirstRequest);
    QVERIFY(childTools.contains(QStringLiteral("read_file")));
    QVERIFY(!childTools.contains(QStringLiteral("write_file")));
    QVERIFY(!childTools.contains(QStringLiteral("task")));
    // The hallucinated write_file call was rejected by the role policy.
    const QStringList childResults = toolResultContents(childSecondRequest);
    QVERIFY(!childResults.isEmpty());
    QVERIFY(childResults.first().contains(QStringLiteral("not available to this subagent role")));

    // Parent got a single structured result.
    const Session *parent = store.find(parentId);
    QVERIFY(parent != nullptr);
    QString parentTaskOutput;
    for (const Message &message : parent->messages) {
      for (const ToolCall &call : message.toolCalls) {
        if (call.name == QStringLiteral("task")) parentTaskOutput = call.output;
      }
    }
    QVERIFY(!parentTaskOutput.isEmpty());
    const QJsonObject result = QJsonDocument::fromJson(parentTaskOutput.toUtf8()).object();
    QCOMPARE(result.value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
    QVERIFY(!result.value(QStringLiteral("agent_id")).toString().isEmpty());
    QCOMPARE(result.value(QStringLiteral("report")).toString(), QStringLiteral("report: ok"));
    QVERIFY(result.value(QStringLiteral("duration_ms")).isDouble());
    QVERIFY(result.value(QStringLiteral("usage")).isObject());
  }

  void parallelCallsAllReturnAndOneFailureIsReported()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QJsonObject parentSecondRequest;
    QJsonObject parentFirstRequest;
    int activeChildren = 0;
    int maxActiveChildren = 0;
    MockServer server([&](const QJsonObject &request) -> MockServer::Reply {
      const QString user = lastUserText(request);
      const bool child = user.startsWith(QStringLiteral("P-"));
      if (!child) {
        if (!hasToolResult(request)) {
          parentFirstRequest = request;
          return {toolCallsSse({
                      {QStringLiteral("task"),
                       QJsonObject{{QStringLiteral("description"), QStringLiteral("work A")},
                                   {QStringLiteral("prompt"), QStringLiteral("P-A")},
                                   {QStringLiteral("subagent_type"), QStringLiteral("general-purpose")}}},
                      {QStringLiteral("task"),
                       QJsonObject{{QStringLiteral("description"), QStringLiteral("work B")},
                                   {QStringLiteral("prompt"), QStringLiteral("P-B")},
                                   {QStringLiteral("subagent_type"), QStringLiteral("general-purpose")}}},
                      {QStringLiteral("task"),
                       QJsonObject{{QStringLiteral("description"), QStringLiteral("work FAIL")},
                                   {QStringLiteral("prompt"), QStringLiteral("P-FAIL")},
                                   {QStringLiteral("subagent_type"), QStringLiteral("general-purpose")}}}}),
                  0, 200};
        }
        parentSecondRequest = request;
        return {textSse(QStringLiteral("synthesized")), 0, 200};
      }
      if (user == QStringLiteral("P-FAIL")) {
        return {{}, 80, 400};
      }
      ++activeChildren;
      maxActiveChildren = qMax(maxActiveChildren, activeChildren);
      QTimer::singleShot(200, this, [&] { --activeChildren; });
      return {textSse(QStringLiteral("result for %1").arg(user)), 180, 200};
    });
    QVERIFY(server.listen());

    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    settings.subagents = true;
    settings.maxLiveSubagents = 5;
    AgentLoop loop(&store, &settings);
    const QString parentId = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent")).id;
    const AgentLoop::Request request =
        makeRequest(parentId, QStringLiteral("req-par"), QStringLiteral("do all three"), server.baseUrl());
    QVERIFY(loop.start(request));
    QVERIFY(waitForFinished(&loop, parentId, request.requestId, 10000));

    QVERIFY(maxActiveChildren >= 2);
    const QStringList results = toolResultContents(parentSecondRequest);
    QCOMPARE(results.size(), 3);
    const QJsonObject a = QJsonDocument::fromJson(results.at(0).toUtf8()).object();
    const QJsonObject b = QJsonDocument::fromJson(results.at(1).toUtf8()).object();
    const QJsonObject fail = QJsonDocument::fromJson(results.at(2).toUtf8()).object();
    QCOMPARE(a.value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
    QCOMPARE(a.value(QStringLiteral("description")).toString(), QStringLiteral("work A"));
    QCOMPARE(a.value(QStringLiteral("report")).toString(), QStringLiteral("result for P-A"));
    QCOMPARE(b.value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
    QCOMPARE(b.value(QStringLiteral("report")).toString(), QStringLiteral("result for P-B"));
    QCOMPARE(fail.value(QStringLiteral("status")).toString(), QStringLiteral("failed"));
    QVERIFY(fail.value(QStringLiteral("error")).toString().contains(QStringLiteral("scripted child failure")));
    QVERIFY(!fail.value(QStringLiteral("report")).toString().contains(QStringLiteral("scripted child failure")));
    QVERIFY(!a.value(QStringLiteral("agent_id")).toString().isEmpty());
    QVERIFY(!fail.value(QStringLiteral("agent_id")).toString().isEmpty());
  }

  void parentCancelStopsForegroundChildren()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    int childRequests = 0;
    MockServer server([&](const QJsonObject &request) -> MockServer::Reply {
      const QString user = lastUserText(request);
      if (user.startsWith(QStringLiteral("LONG-"))) {
        ++childRequests;
        return {textSse(QStringLiteral("too late")), 1200, 200};
      }
      if (!hasToolResult(request)) {
        return {toolCallsSse({
                    {QStringLiteral("task"),
                     QJsonObject{{QStringLiteral("description"), QStringLiteral("long A")},
                                 {QStringLiteral("prompt"), QStringLiteral("LONG-A")}}},
                    {QStringLiteral("task"),
                     QJsonObject{{QStringLiteral("description"), QStringLiteral("long B")},
                                 {QStringLiteral("prompt"), QStringLiteral("LONG-B")}}}}),
                0, 200};
      }
      return {textSse(QStringLiteral("unexpected")), 0, 200};
    });
    QVERIFY(server.listen());

    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    AgentLoop loop(&store, &settings);
    const QString parentId = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent")).id;
    const AgentLoop::Request request =
        makeRequest(parentId, QStringLiteral("req-cancel"), QStringLiteral("start long"), server.baseUrl());
    QVERIFY(loop.start(request));
    QVERIFY(QTest::qWaitFor([&] { return childRequests >= 2; }, 4000));
    QStringList childIds;
    for (const Session &session : store.sessions()) {
      if (session.extra.value(QStringLiteral("subagentParent")).toString() == parentId) {
        childIds.append(session.id);
      }
    }
    QCOMPARE(childIds.size(), 2);
    loop.cancel(request.requestId);
    QVERIFY(QTest::qWaitFor([&] {
      for (const QString &id : childIds) {
        if (loop.isRunning(id)) return false;
      }
      return true;
    }, 4000));
    for (const QString &id : childIds) {
      const Session *child = store.find(id);
      QVERIFY(child != nullptr);
      QCOMPARE(child->extra.value(QStringLiteral("subagentStatus")).toString(),
               QStringLiteral("cancelled"));
    }
    QVERIFY(!loop.isRunning(parentId));
    QTest::qWait(1500); // let late responses land; nothing should start again
    QVERIFY(!loop.isRunning(parentId));
    for (const QString &id : childIds) QVERIFY(!loop.isRunning(id));
  }

  void childTurnLimitMarksPartialAndDepthBlocksSpawn()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    writeFile(QDir(dir.path()).filePath(QStringLiteral("note.txt")), QStringLiteral("hello\n"));
    writeRole(dir.path(), QStringLiteral("quick.md"),
              QStringLiteral("---\nname: quick\ndescription: Quick child\ntools: [read_file]\n"
                             "max_turns: 1\n---\nQUICK_PROMPT_SENTINEL read then report.\n"));
    int childRequests = 0;
    QStringList childSecondTools;
    MockServer server([&](const QJsonObject &request) -> MockServer::Reply {
      if (systemText(request).contains(QStringLiteral("QUICK_PROMPT_SENTINEL"))) {
        ++childRequests;
        if (childRequests == 1) {
          return {toolCallsSse({{QStringLiteral("read_file"),
                                 QJsonObject{{QStringLiteral("path"), QStringLiteral("note.txt")}}}}), 0, 200};
        }
        childSecondTools = toolNames(request);
        return {textSse(QStringLiteral("partial summary")), 0, 200};
      }
      if (!hasToolResult(request)) {
        return {toolCallsSse({{QStringLiteral("task"),
                               QJsonObject{{QStringLiteral("description"), QStringLiteral("quick work")},
                                           {QStringLiteral("prompt"), QStringLiteral("CHILD_Q")},
                                           {QStringLiteral("subagent_type"), QStringLiteral("quick")}}}}), 0, 200};
      }
      return {textSse(QStringLiteral("parent done")), 0, 200};
    });
    QVERIFY(server.listen());

    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    settings.subagents = true;
    settings.subagentDepth = 1;
    AgentLoop loop(&store, &settings);
    const QString parentId = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent")).id;
    const AgentLoop::Request request =
        makeRequest(parentId, QStringLiteral("req-lim"), QStringLiteral("quick please"), server.baseUrl());
    QVERIFY(loop.start(request));
    QVERIFY(waitForFinished(&loop, parentId, request.requestId));
    QCOMPARE(childRequests, 2); // one tool round + one text-only summary round
    QVERIFY(!childSecondTools.contains(QStringLiteral("task")));
    QVERIFY(!childSecondTools.contains(QStringLiteral("spawn_agent")));
    const Session *parent = store.find(parentId);
    QString output;
    for (const Message &message : parent->messages) {
      for (const ToolCall &call : message.toolCalls) {
        if (call.name == QStringLiteral("task")) output = call.output;
      }
    }
    const QJsonObject result = QJsonDocument::fromJson(output.toUtf8()).object();
    QCOMPARE(result.value(QStringLiteral("status")).toString(), QStringLiteral("partial"));
    QCOMPARE(result.value(QStringLiteral("report")).toString(), QStringLiteral("partial summary"));
  }

  void backgroundReportDeliveredOnceAndSendMessageResumes()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    int backgroundDeliveries = 0;
    QString launchedAgentId;
    QJsonObject childResumeRequest;
    MockServer server([&](const QJsonObject &request) -> MockServer::Reply {
      const QString user = lastUserText(request);
      if (user.startsWith(QStringLiteral("BG_TASK"))) {
        return {textSse(QStringLiteral("background report")), 100, 200};
      }
      if (user.startsWith(QStringLiteral("RESUME_MSG"))) {
        childResumeRequest = request;
        return {textSse(QStringLiteral("second report")), 0, 200};
      }
      if (user.contains(QStringLiteral("[Background task"))) {
        ++backgroundDeliveries;
        return {textSse(QStringLiteral("acknowledged")), 0, 200};
      }
      // Current turn of a new parent request: ask for the next tool call
      // before looking at earlier tool results in the history.
      if (user.contains(QStringLiteral("send followup"))) {
        if (!hasToolResultSinceLastUser(request)) {
          return {toolCallsSse({{QStringLiteral("send_message"),
                                 QJsonObject{{QStringLiteral("to"), launchedAgentId},
                                             {QStringLiteral("message"), QStringLiteral("RESUME_MSG more")}}}}),
                  0, 200};
        }
        return {textSse(QStringLiteral("resumed parent")), 0, 200};
      }
      const QStringList results = toolResultContents(request);
      if (results.isEmpty()) {
        if (user.contains(QStringLiteral("run background"))) {
          return {toolCallsSse({{QStringLiteral("task"),
                                 QJsonObject{{QStringLiteral("description"), QStringLiteral("bg work")},
                                             {QStringLiteral("prompt"), QStringLiteral("BG_TASK work")},
                                             {QStringLiteral("run_in_background"), true}}}}), 0, 200};
        }
        return {textSse(QStringLiteral("plain")), 0, 200};
      }
      if (user.contains(QStringLiteral("send followup"))) {
        return {textSse(QStringLiteral("resumed parent")), 0, 200};
      }
      if (user.contains(QStringLiteral("run background"))) {
        const QJsonObject launched = QJsonDocument::fromJson(results.first().toUtf8()).object();
        if (launched.value(QStringLiteral("status")).toString() == QStringLiteral("launched")) {
          launchedAgentId = launched.value(QStringLiteral("agent_id")).toString();
        }
        return {textSse(QStringLiteral("launched")), 0, 200};
      }
      return {textSse(QStringLiteral("done")), 0, 200};
    });
    QVERIFY(server.listen());

    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    settings.subagents = true;
    AgentLoop loop(&store, &settings);
    const QString parentId = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent")).id;
    AgentLoop::Request bg = makeRequest(parentId, QStringLiteral("req-bg"),
                                        QStringLiteral("run background"), server.baseUrl());
    QVERIFY(loop.start(bg));
    QVERIFY(waitForFinished(&loop, parentId, bg.requestId));
    QVERIFY(QTest::qWaitFor([&] { return !launchedAgentId.isEmpty(); }, 4000));
    // Wait for the automatic follow-up turn that carries the background report.
    QVERIFY(QTest::qWaitFor([&] {
      const Session *parent = store.find(parentId);
      if (!parent) return false;
      for (const Message &message : parent->messages) {
        if (message.extra.value(QStringLiteral("taskResult")).toBool()) return true;
      }
      return false;
    }, 5000));
    QVERIFY(QTest::qWaitFor([&] { return !loop.isRunning(parentId); }, 5000));
    QTest::qWait(400);
    QCOMPARE(backgroundDeliveries, 1);

    AgentLoop::Request follow = makeRequest(parentId, QStringLiteral("req-send"),
                                            QStringLiteral("send followup"), server.baseUrl());
    QVERIFY(loop.start(follow));
    QVERIFY(waitForFinished(&loop, parentId, follow.requestId));
    QVERIFY(!childResumeRequest.isEmpty());
    // The child was resumed with its full history: original prompt + new message.
    QStringList userTexts;
    for (const QJsonValue &value : messagesOf(childResumeRequest)) {
      const QJsonObject message = value.toObject();
      if (message.value(QStringLiteral("role")).toString() == QStringLiteral("user")) {
        userTexts.append(message.value(QStringLiteral("content")).toString());
      }
    }
    QVERIFY(userTexts.size() >= 2);
    QVERIFY(userTexts.first().contains(QStringLiteral("BG_TASK")));
    QVERIFY(userTexts.last().contains(QStringLiteral("RESUME_MSG")));
    const Session *parent = store.find(parentId);
    QString sendOutput;
    for (const Message &message : parent->messages) {
      for (const ToolCall &call : message.toolCalls) {
        if (call.name == QStringLiteral("send_message")) sendOutput = call.output;
      }
    }
    const QJsonObject resumed = QJsonDocument::fromJson(sendOutput.toUtf8()).object();
    QCOMPARE(resumed.value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
    QCOMPARE(resumed.value(QStringLiteral("report")).toString(), QStringLiteral("second report"));
  }

  void unfinishedChildIsMarkedInterruptedAfterRestart()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    const QString parentId = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent")).id;
    Session &child = store.create(QStringLiteral("Child"), dir.path(), QStringLiteral("agent"));
    child.extra[QStringLiteral("subagentParent")] = parentId;
    child.extra[QStringLiteral("subagentStatus")] = QStringLiteral("running");
    store.save();
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    AgentLoop loop(&store, &settings);
    const Session *reloaded = store.find(child.id);
    QVERIFY(reloaded != nullptr);
    QCOMPARE(reloaded->extra.value(QStringLiteral("subagentStatus")).toString(),
             QStringLiteral("interrupted"));
    QVERIFY(reloaded->extra.value(QStringLiteral("subagentInterrupted")).toBool());
    QVERIFY(!loop.isRunning(child.id));
  }
};

QTEST_MAIN(TestTaskAgent)
#include "test_taskagent.moc"
