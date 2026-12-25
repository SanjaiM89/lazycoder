// End-to-end swarm fan-out through the real AgentLoop and the local
// OpenAI-compatible chat client, against a scripted in-process LLM server.
#include "agent/agentloop.h"
#include "core/conversationstore.h"
#include "core/settings.h"

#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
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
        {QStringLiteral("id"), QStringLiteral("call_%1").arg(i)},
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

class MockLlmServer : public QObject {
public:
  struct Reply {
    QByteArray sse;
    int delayMs = 0;
  };
  using Handler = std::function<Reply(const QJsonObject &)>;

  MockLlmServer(Handler handler, QObject *parent = nullptr)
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
    const QByteArray head =
        "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n";
    if (reply.delayMs > 0) {
      QPointer<QTcpSocket> guard(socket);
      QTimer::singleShot(reply.delayMs, this, [guard, head, sse = reply.sse] {
        if (!guard) return;
        guard->write(head + sse);
        guard->disconnectFromHost();
      });
    } else {
      socket->write(head + reply.sse);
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

QString systemPrompt(const QJsonObject &request)
{
  const QJsonArray messages = request.value(QStringLiteral("messages")).toArray();
  return messages.isEmpty() ? QString()
                            : messages.first().toObject().value(QStringLiteral("content")).toString();
}

bool hasToolResult(const QJsonObject &request)
{
  for (const QJsonValue &value : request.value(QStringLiteral("messages")).toArray()) {
    if (value.toObject().value(QStringLiteral("role")).toString() == QStringLiteral("tool")) return true;
  }
  return false;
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

QString lastUserText(const QJsonObject &request)
{
  const QJsonArray messages = request.value(QStringLiteral("messages")).toArray();
  for (int i = messages.size() - 1; i >= 0; --i) {
    const QJsonObject message = messages[i].toObject();
    if (message.value(QStringLiteral("role")).toString() == QStringLiteral("user")) {
      return message.value(QStringLiteral("content")).toString();
    }
  }
  return QString();
}

} // namespace

class TestSwarmIntegration : public QObject {
  Q_OBJECT
private slots:
  void sameTurnSpawnsRunConcurrentlyInOrder()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString roleDir = QDir(dir.path()).filePath(QStringLiteral(".lazycoder/agents"));
    QVERIFY(QDir().mkpath(roleDir));
    QFile role(QDir(roleDir).filePath(QStringLiteral("itest.md")));
    QVERIFY(role.open(QIODevice::WriteOnly | QIODevice::Text));
    role.write("---\nname: itest\ndescription: integration worker\ntools: [read_file]\n"
               "max_turns: 4\n---\nReturn a short test result.\n");
    role.close();
    QFile notes(QDir(dir.path()).filePath(QStringLiteral("notes.txt")));
    QVERIFY(notes.open(QIODevice::WriteOnly | QIODevice::Text));
    notes.write("swarm notes\n");
    notes.close();

    int activeChildren = 0;
    int maxActiveChildren = 0;
    bool sawSpawnTool = false;
    int requestCount = 0;
    int workerRequests = 0;
    MockLlmServer *serverPtr = nullptr;
    MockLlmServer server([&](const QJsonObject &request) -> MockLlmServer::Reply {
      ++requestCount;
      const QString system = systemPrompt(request);
      const bool worker = system.contains(QStringLiteral("worker sub-agent"));
      if (worker) ++workerRequests;
      if (!worker) sawSpawnTool = sawSpawnTool || toolNames(request).contains(QStringLiteral("spawn_agent"));
      if (worker) {
        ++activeChildren;
        maxActiveChildren = qMax(maxActiveChildren, activeChildren);
        const QString task = lastUserText(request);
        // Decrement when the delayed response is about to be sent.
        QTimer::singleShot(120, serverPtr, [&activeChildren] { --activeChildren; });
        return {textSse(QStringLiteral("child result: ") + task), 120};
      }
      if (!hasToolResult(request)) {
        QVector<QPair<QString, QJsonObject>> calls;
        for (const QString &task : {QStringLiteral("alpha"), QStringLiteral("beta"), QStringLiteral("gamma")}) {
          calls.append({QStringLiteral("spawn_agent"),
                        QJsonObject{{QStringLiteral("role"), QStringLiteral("itest")},
                                    {QStringLiteral("label"), task},
                                    {QStringLiteral("task"),
                                     QStringLiteral("Inspect %1 and report one line.").arg(task)}}});
        }
        // A registry tool after the spawns: the scheduler must re-fetch the
        // parent session (child creation can reallocate the store).
        calls.append({QStringLiteral("read_file"),
                      QJsonObject{{QStringLiteral("path"), QStringLiteral("notes.txt")}}});
        return {toolCallsSse(calls), 0};
      }
      return {textSse(QStringLiteral("swarm complete")), 0};
    });
    serverPtr = &server;
    QVERIFY(server.listen());

    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    settings.swarmEnabled = true;
    settings.subagents = false;
    settings.swarmMaxConcurrent = 4;
    settings.swarmMaxDepth = 1;
    settings.swarmTokenBudget = 1000000;
    AgentLoop loop(&store, &settings);

    const QString parentId = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent")).id;
    AgentLoop::Request request;
    request.sessionId = parentId;
    request.requestId = QStringLiteral("req-swarm-integration");
    request.content = QStringLiteral("fan out three inspections");
    request.mode = QStringLiteral("agent");
    request.model.baseUrl = server.baseUrl();
    request.model.model = QStringLiteral("mock-model");
    bool parentDone = false;
    connect(&loop, &AgentLoop::turnFinished, this,
            [&](const QString &sessionId, const QString &requestId) {
              if (sessionId == parentId && requestId == request.requestId) parentDone = true;
            });
    QVERIFY(loop.start(request));
    QElapsedTimer wait;
    wait.start();
    while (!parentDone && wait.elapsed() < 8000) QTest::qWait(50);
    if (!parentDone) {
      QStringList calls;
      if (const Session *parent = store.find(parentId)) {
        for (const Message &message : parent->messages) {
          for (const ToolCall &call : message.toolCalls) {
            calls.append(call.name + QLatin1Char(':') + call.status + QLatin1Char(':')
                         + call.output.left(160));
          }
        }
      }
      qWarning() << "requests" << requestCount << "workers" << workerRequests
                 << "sessions" << store.sessions().size() << "calls" << calls;
    }
    QVERIFY(parentDone);

    QVERIFY(sawSpawnTool);
    QCOMPARE(maxActiveChildren, 3);

    const Session *parent = store.find(parentId);
    QVERIFY(parent);
    QVector<ToolCall> spawns;
    bool readSucceeded = false;
    for (const Message &message : parent->messages) {
      for (const ToolCall &call : message.toolCalls) {
        if (call.name == QStringLiteral("spawn_agent")) spawns.append(call);
        if (call.name == QStringLiteral("read_file") && call.status == QStringLiteral("done")
            && call.output.contains(QStringLiteral("swarm notes"))) {
          readSucceeded = true;
        }
      }
    }
    QCOMPARE(spawns.size(), 3);
    QVERIFY(readSucceeded);
    QVERIFY(spawns[0].output.startsWith(QStringLiteral("child result: Inspect alpha and report one line.")));
    QVERIFY(spawns[1].output.startsWith(QStringLiteral("child result: Inspect beta and report one line.")));
    QVERIFY(spawns[2].output.startsWith(QStringLiteral("child result: Inspect gamma and report one line.")));
    for (const ToolCall &call : spawns) {
      QCOMPARE(call.status, QStringLiteral("done"));
      QVERIFY(!call.extra.value(QStringLiteral("subagentSessionId")).toString().isEmpty());
    }
  }

  void workerApprovalIsRoutedToParent()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString roleDir = QDir(dir.path()).filePath(QStringLiteral(".lazycoder/agents"));
    QVERIFY(QDir().mkpath(roleDir));
    QFile role(QDir(roleDir).filePath(QStringLiteral("writer.md")));
    QVERIFY(role.open(QIODevice::WriteOnly | QIODevice::Text));
    role.write("---\nname: writer\ndescription: writes one file\ntools: [read_file, write_file]\n"
               "can_write: true\nmax_turns: 5\n---\nWrite the requested file.\n");
    role.close();

    MockLlmServer server([&](const QJsonObject &request) -> MockLlmServer::Reply {
      const bool worker = systemPrompt(request).contains(QStringLiteral("worker sub-agent"));
      if (worker) {
        if (!hasToolResult(request)) {
          return {toolCallsSse({{QStringLiteral("write_file"),
                                 QJsonObject{{QStringLiteral("path"), QStringLiteral("approval.txt")},
                                             {QStringLiteral("content"), QStringLiteral("approved\n")}}}}),
                  0};
        }
        return {textSse(QStringLiteral("wrote approval.txt")), 0};
      }
      if (!hasToolResult(request)) {
        return {toolCallsSse({{QStringLiteral("spawn_agent"),
                               QJsonObject{{QStringLiteral("role"), QStringLiteral("writer")},
                                           {QStringLiteral("label"), QStringLiteral("writer")},
                                           {QStringLiteral("task"), QStringLiteral("write approval.txt")},
                                           {QStringLiteral("workspace"), QStringLiteral("shared")},
                                           {QStringLiteral("write_paths"),
                                            QJsonArray{QStringLiteral("approval.txt")}}}}}),
                0};
      }
      return {textSse(QStringLiteral("parent done")), 0};
    });
    QVERIFY(server.listen());

    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    settings.swarmEnabled = true;
    settings.subagents = false;
    settings.permissionWrite = false; // write must ask
    settings.swarmTokenBudget = 1000000;
    AgentLoop loop(&store, &settings);
    const QString parentId = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent")).id;

    bool approvalSeen = false;
    QString approvalSession;
    QString approvalDescription;
    connect(&loop, &AgentLoop::approvalRequested, this,
            [&](const QString &sessionId, const QString &toolCallId, const QString &, const QString &description) {
              approvalSeen = true;
              approvalSession = sessionId;
              approvalDescription = description;
              QTimer::singleShot(0, &loop, [&loop, toolCallId] {
                loop.answerApproval(toolCallId, AgentLoop::ApprovalDecision::AllowOnce);
              });
            });

    AgentLoop::Request request;
    request.sessionId = parentId;
    request.requestId = QStringLiteral("req-swarm-approval");
    request.content = QStringLiteral("delegate one write");
    request.mode = QStringLiteral("agent");
    request.model.baseUrl = server.baseUrl();
    request.model.model = QStringLiteral("mock-model");
    bool parentDone = false;
    connect(&loop, &AgentLoop::turnFinished, this,
            [&](const QString &sessionId, const QString &requestId) {
              if (sessionId == parentId && requestId == request.requestId) parentDone = true;
            });
    QVERIFY(loop.start(request));
    QTRY_VERIFY_WITH_TIMEOUT(parentDone, 15000);

    QVERIFY(approvalSeen);
    QCOMPARE(approvalSession, parentId);
    QVERIFY(approvalDescription.startsWith(QStringLiteral("[writer]")));
    QFile written(QDir(dir.path()).filePath(QStringLiteral("approval.txt")));
    QVERIFY(written.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromUtf8(written.readAll()), QStringLiteral("approved\n"));
  }

  void reviewAgentSpawnsAReadOnlyReviewer()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    bool sawReviewTool = false;
    bool sawReviewer = false;
    MockLlmServer server([&](const QJsonObject &request) -> MockLlmServer::Reply {
      const QString system = systemPrompt(request);
      const bool worker = system.contains(QStringLiteral("worker sub-agent"));
      if (worker) {
        if (system.contains(QStringLiteral("role: reviewer"))) {
          sawReviewer = true;
          return {textSse(QStringLiteral("review: looks good")), 0};
        }
        return {textSse(QStringLiteral("worker done")), 0};
      }
      QString agentId;
      bool reviewReturned = false;
      for (const QString &content : toolResultContents(request)) {
        if (content.contains(QStringLiteral("review: looks good"))) reviewReturned = true;
        const QString marker = QStringLiteral("agent_id: ");
        const int at = content.indexOf(marker);
        if (at >= 0) {
          const QString rest = content.mid(at + marker.size());
          int end = 0;
          while (end < rest.size() && !rest.at(end).isSpace() && rest.at(end) != QLatin1Char(']')) ++end;
          agentId = rest.left(end);
        }
      }
      if (reviewReturned) return {textSse(QStringLiteral("parent done")), 0};
      if (!agentId.isEmpty()) {
        sawReviewTool = true;
        return {toolCallsSse({{QStringLiteral("review_agent"),
                               QJsonObject{{QStringLiteral("agent_id"), agentId}}}}),
                0};
      }
      return {toolCallsSse({{QStringLiteral("spawn_agent"),
                             QJsonObject{{QStringLiteral("role"), QStringLiteral("explorer")},
                                         {QStringLiteral("label"), QStringLiteral("explorer")},
                                         {QStringLiteral("task"), QStringLiteral("find something")}}}}),
              0};
    });
    QVERIFY(server.listen());

    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    settings.swarmEnabled = true;
    settings.subagents = false;
    settings.swarmTokenBudget = 1000000;
    AgentLoop loop(&store, &settings);
    const QString parentId = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent")).id;
    AgentLoop::Request request;
    request.sessionId = parentId;
    request.requestId = QStringLiteral("req-swarm-review");
    request.content = QStringLiteral("delegate then review");
    request.model.baseUrl = server.baseUrl();
    request.model.model = QStringLiteral("mock-model");
    bool parentDone = false;
    connect(&loop, &AgentLoop::turnFinished, this,
            [&](const QString &sessionId, const QString &requestId) {
              if (sessionId == parentId && requestId == request.requestId) parentDone = true;
            });
    QVERIFY(loop.start(request));
    QTRY_VERIFY_WITH_TIMEOUT(parentDone, 15000);
    QVERIFY(sawReviewTool);
    QVERIFY(sawReviewer);
    bool reviewSettled = false;
    if (const Session *parent = store.find(parentId)) {
      for (const Message &message : parent->messages) {
        for (const ToolCall &call : message.toolCalls) {
          if (call.name == QStringLiteral("review_agent") && call.status == QStringLiteral("done")
              && call.output.contains(QStringLiteral("looks good"))) {
            reviewSettled = true;
          }
        }
      }
    }
    QVERIFY(reviewSettled);
  }

  void spawnToolIsNotOfferedWhenDisabled()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    bool sawSpawnTool = false;
    MockLlmServer server([&](const QJsonObject &request) -> MockLlmServer::Reply {
      sawSpawnTool = sawSpawnTool || toolNames(request).contains(QStringLiteral("spawn_agent"));
      return {textSse(QStringLiteral("plain answer")), 0};
    });
    QVERIFY(server.listen());

    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    settings.swarmEnabled = false;
    AgentLoop loop(&store, &settings);
    const QString sessionId = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
    AgentLoop::Request request;
    request.sessionId = sessionId;
    request.requestId = QStringLiteral("req-no-swarm");
    request.content = QStringLiteral("hello");
    request.model.baseUrl = server.baseUrl();
    request.model.model = QStringLiteral("mock-model");
    bool done = false;
    connect(&loop, &AgentLoop::turnFinished, this,
            [&](const QString &id, const QString &requestId) {
              if (id == sessionId && requestId == request.requestId) done = true;
            });
    QVERIFY(loop.start(request));
    QTRY_VERIFY_WITH_TIMEOUT(done, 10000);
    QVERIFY(!sawSpawnTool);
  }
};

QTEST_MAIN(TestSwarmIntegration)
#include "test_swarmintegration.moc"
