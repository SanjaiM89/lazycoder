#include "agent/agentloop.h"
#include "agent/mcpclient.h"
#include "agent/mcpmanager.h"
#include "core/conversationstore.h"
#include "core/paths.h"
#include "core/settings.h"

#include <QtTest>
#include <QDir>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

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
    const QByteArray arguments = QJsonDocument(calls[i].second).toJson(QJsonDocument::Compact);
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

class MockLlmServer : public QObject {
public:
  struct Reply {
    QByteArray sse;
  };
  using Handler = std::function<Reply(const QJsonObject &)>;

  explicit MockLlmServer(Handler handler, QObject *parent = nullptr)
      : QObject(parent), handler_(std::move(handler))
  {
    connect(&server_, &QTcpServer::newConnection, this, [this] {
      while (QTcpSocket *socket = server_.nextPendingConnection()) {
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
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
    socket->write(head + reply.sse);
    socket->disconnectFromHost();
  }

  QTcpServer server_;
  Handler handler_;
  QHash<QTcpSocket *, QByteArray> buffers_;
  QSet<QTcpSocket *> responded_;
};

bool hasToolResultSinceLastUser(const QJsonObject &request)
{
  const QJsonArray messages = request.value(QStringLiteral("messages")).toArray();
  for (int i = messages.size() - 1; i >= 0; --i) {
    const QString role = messages.at(i).toObject().value(QStringLiteral("role")).toString();
    if (role == QStringLiteral("user")) return false;
    if (role == QStringLiteral("tool")) return true;
  }
  return false;
}

QStringList toolNames(const QJsonObject &request)
{
  QStringList names;
  for (const QJsonValue &value : request.value(QStringLiteral("tools")).toArray()) {
    names.append(value.toObject().value(QStringLiteral("function")).toObject()
                     .value(QStringLiteral("name")).toString());
  }
  return names;
}

QString lastToolOutput(const ConversationStore &store, const QString &sessionId,
                       const QString &toolName)
{
  const Session *session = store.find(sessionId);
  if (!session) return {};
  for (int m = session->messages.size() - 1; m >= 0; --m) {
    const QVector<ToolCall> &calls = session->messages.at(m).toolCalls;
    for (int c = calls.size() - 1; c >= 0; --c) {
      if (calls.at(c).name == toolName) return calls.at(c).output;
    }
  }
  return {};
}

QString lastToolStatus(const ConversationStore &store, const QString &sessionId,
                       const QString &toolName)
{
  const Session *session = store.find(sessionId);
  if (!session) return {};
  for (int m = session->messages.size() - 1; m >= 0; --m) {
    const QVector<ToolCall> &calls = session->messages.at(m).toolCalls;
    for (int c = calls.size() - 1; c >= 0; --c) {
      if (calls.at(c).name == toolName) return calls.at(c).status;
    }
  }
  return {};
}

AgentLoop::Request makeRequest(const QString &sessionId, const QString &requestId,
                               const QString &content, const QString &baseUrl)
{
  AgentLoop::Request request;
  request.sessionId = sessionId;
  request.requestId = requestId;
  request.content = content;
  request.model.baseUrl = baseUrl;
  request.model.apiKey = QStringLiteral("test-key");
  request.model.model = QStringLiteral("mock-model");
  request.model.contextLimit = 32768;
  return request;
}

} // namespace

// Drives the MCP client against tests/fixtures/mcp-mock-server.sh: the whole
// initialize -> tools/list -> tools/call exchange runs over a real process.
class TestMcp : public QObject {
  Q_OBJECT
private slots:
  void listsAndCallsTools()
  {
    const QString script = QFINDTESTDATA("fixtures/mcp-mock-server.sh");
    QVERIFY2(!script.isEmpty(), "mock MCP server not found");

    McpServerConfig config;
    config.name = QStringLiteral("mock");
    config.command = script;
    McpClient client(config);

    QVector<McpTool> tools;
    bool gotTools = false;
    connect(&client, &McpClient::toolsListed, this,
            [&](const QString &, const QVector<McpTool> &list) {
              tools = list;
              gotTools = true;
            });
    QString output;
    bool gotResult = false;
    bool resultOk = false;
    connect(&client, &McpClient::toolResult, this,
            [&](const QString &, const QString &, const QString &text, bool ok, int,
                const QByteArray &, const QString &) {
              output = text;
              resultOk = ok;
              gotResult = true;
            });
    connect(&client, &McpClient::failed, this,
            [&](const QString &, const QString &message) {
              qWarning("mcp failed: %s", qPrintable(message));
            });

    client.start();
    QTRY_VERIFY_WITH_TIMEOUT(gotTools, 8000);
    QCOMPARE(tools.size(), 1);
    QCOMPARE(tools.first().name, QStringLiteral("echo"));
    QCOMPARE(tools.first().qualifiedName(), QStringLiteral("mock__echo"));

    client.callTool(QStringLiteral("echo"),
                    QJsonObject{{QStringLiteral("text"), QStringLiteral("hi")}});
    QTRY_VERIFY_WITH_TIMEOUT(gotResult, 8000);
    QVERIFY(resultOk);
    QCOMPARE(output, QStringLiteral("pong"));
    client.stop();
  }

  void classifiesToolsConservatively()
  {
    McpTool tool;
    tool.server = QStringLiteral("github");

    tool.name = QStringLiteral("list_issues");
    tool.description = QStringLiteral("List issues; delete is not performed");
    McpToolCapabilities caps = classifyMcpTool(tool);
    QVERIFY(caps.readOnly);
    QVERIFY(!caps.changesState);
    QVERIFY(!caps.alwaysRequiresConfirmation());

    tool.name = QStringLiteral("list_and_delete_issues");
    caps = classifyMcpTool(tool);
    QVERIFY(!caps.readOnly);
    QVERIFY(caps.changesState);

    tool.name = QStringLiteral("create_issue");
    caps = classifyMcpTool(tool);
    QVERIFY(!caps.readOnly);
    QVERIFY(caps.changesState);
    QVERIFY(!caps.alwaysRequiresConfirmation());

    tool.name = QStringLiteral("get_credits");
    tool.description = QStringLiteral("Read the remaining credit balance");
    caps = classifyMcpTool(tool);
    QVERIFY(caps.readOnly);
    QVERIFY(!caps.spendsMoneyOrCredits);
    QVERIFY(!caps.alwaysRequiresConfirmation());

    tool.server = QStringLiteral("higgsfield");
    tool.name = QStringLiteral("generate_image");
    tool.description = QStringLiteral("Generate an image and video");
    caps = classifyMcpTool(tool);
    QVERIFY(caps.spendsMoneyOrCredits);
    QVERIFY(caps.alwaysRequiresConfirmation());

    tool.server = QStringLiteral("blender");
    tool.name = QStringLiteral("run_python");
    tool.description = QStringLiteral("Execute Python inside Blender");
    caps = classifyMcpTool(tool);
    QVERIFY(caps.runsCodeInAnotherApp);
    QVERIFY(caps.alwaysRequiresConfirmation());
  }

  void localApprovalsModesAndAlwaysAllow()
  {
    const QString script = QFINDTESTDATA("fixtures/mcp-mock-safety.sh");
    QVERIFY2(!script.isEmpty(), "safety mock MCP server not found");

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    settings.mcpAlwaysAllow.clear();

    QJsonObject servers;
    servers[QStringLiteral("mock")] = QJsonObject{{QStringLiteral("command"), script}};
    McpManager manager(servers);
    manager.start();
    QTRY_VERIFY_WITH_TIMEOUT(manager.knows(QStringLiteral("mock__echo")), 8000);

    AgentLoop loop(&store, &settings);
    loop.setMcpManager(&manager);

    QString toolToCall = QStringLiteral("mock__echo");
    QStringList lastTools;
    QSet<QString> finishedRequests;
    connect(&loop, &AgentLoop::turnFinished, this,
            [&](const QString &, const QString &rid) { finishedRequests.insert(rid); });
    connect(&loop, &AgentLoop::turnFailed, this,
            [&](const QString &, const QString &rid, const QString &, bool) {
              finishedRequests.insert(rid);
            });
    QSignalSpy approvalSpy(&loop, &AgentLoop::approvalRequested);

    MockLlmServer server([&](const QJsonObject &request) -> MockLlmServer::Reply {
      lastTools = toolNames(request);
      if (!hasToolResultSinceLastUser(request)) {
        return {toolCallsSse({{toolToCall, QJsonObject{{QStringLiteral("text"),
                                                        QStringLiteral("hi")}}}})};
      }
      return {textSse(QStringLiteral("done"))};
    });
    QVERIFY(server.listen());
    const auto waitFinished = [&](const QString &rid) {
      return QTest::qWaitFor([&] { return finishedRequests.contains(rid); }, 8000);
    };

    // Default ask, Allow for this task grants only this task.
    const QString sidA = store.create(QStringLiteral("A"), dir.path(),
                                      QStringLiteral("agent")).id;
    QVERIFY(loop.start(makeRequest(sidA, QStringLiteral("r-a1"),
                                   QStringLiteral("work"), server.baseUrl())));
    QTRY_VERIFY_WITH_TIMEOUT(approvalSpy.count() >= 1, 8000);
    QCOMPARE(approvalSpy.at(0).at(2).toString(), QStringLiteral("mcp"));
    QVERIFY(approvalSpy.at(0).at(3).toString().contains(QStringLiteral("mock__echo")));
    loop.answerApproval(approvalSpy.at(0).at(1).toString(),
                        AgentLoop::ApprovalDecision::AllowSession);
    QVERIFY(waitFinished(QStringLiteral("r-a1")));
    QCOMPARE(lastToolOutput(store, sidA, QStringLiteral("mock__echo")),
             QStringLiteral("pong"));
    QCOMPARE(approvalSpy.count(), 1);

    QVERIFY(loop.start(makeRequest(sidA, QStringLiteral("r-a2"),
                                   QStringLiteral("again"), server.baseUrl())));
    QVERIFY(waitFinished(QStringLiteral("r-a2")));
    QCOMPARE(approvalSpy.count(), 1); // task grant reused, no new prompt

    // A new task asks again; Always allow persists to settings.
    const QString sidB = store.create(QStringLiteral("B"), dir.path(),
                                      QStringLiteral("agent")).id;
    QVERIFY(loop.start(makeRequest(sidB, QStringLiteral("r-b1"),
                                   QStringLiteral("work"), server.baseUrl())));
    QTRY_VERIFY_WITH_TIMEOUT(approvalSpy.count() >= 2, 8000);
    loop.answerApproval(approvalSpy.at(1).at(1).toString(),
                        AgentLoop::ApprovalDecision::AlwaysAllow);
    QVERIFY(waitFinished(QStringLiteral("r-b1")));
    QVERIFY(settings.mcpAlwaysAllow.contains(QStringLiteral("mock__echo")));
    const AppSettings persisted = AppSettings::load(paths::settingsFile());
    QVERIFY(persisted.mcpAlwaysAllow.contains(QStringLiteral("mock__echo")));
    QCOMPARE(approvalSpy.count(), 2);

    QVERIFY(loop.start(makeRequest(sidB, QStringLiteral("r-b2"),
                                   QStringLiteral("again"), server.baseUrl())));
    QVERIFY(waitFinished(QStringLiteral("r-b2")));
    QCOMPARE(approvalSpy.count(), 2);

    // Ask and plan modes never offer state-changing MCP tools and block a
    // hallucinated call outright; read-only MCP tools stay available.
    for (const QString &mode : {QStringLiteral("ask"), QStringLiteral("plan")}) {
      const QString sid = store.create(mode, dir.path(), mode).id;
      const QString rid = QStringLiteral("r-") + mode;
      QVERIFY(loop.start(makeRequest(sid, rid, QStringLiteral("explore"),
                                     server.baseUrl())));
      QVERIFY(waitFinished(rid));
      QCOMPARE(approvalSpy.count(), 2);
      QCOMPARE(lastToolStatus(store, sid, QStringLiteral("mock__echo")),
               QStringLiteral("failed"));
      const QString output = lastToolOutput(store, sid, QStringLiteral("mock__echo"));
      QVERIFY2(output.contains(mode == QStringLiteral("plan")
                                   ? QStringLiteral("Plan mode is read-only")
                                   : QStringLiteral("Ask mode is read-only")),
               qPrintable(output));
      QVERIFY(lastTools.contains(QStringLiteral("mock__read_data")));
      QVERIFY(!lastTools.contains(QStringLiteral("mock__echo")));
    }

    // Credit-spending tools always confirm, even if a caller passes a
    // session/always decision: no grant is recorded or reused.
    toolToCall = QStringLiteral("mock__generate_image");
    const int beforeSensitive = approvalSpy.count();
    const QString sidS = store.create(QStringLiteral("S"), dir.path(),
                                      QStringLiteral("agent")).id;
    QVERIFY(loop.start(makeRequest(sidS, QStringLiteral("r-s1"),
                                   QStringLiteral("image"), server.baseUrl())));
    QTRY_VERIFY_WITH_TIMEOUT(approvalSpy.count() > beforeSensitive, 8000);
    QCOMPARE(approvalSpy.at(beforeSensitive).at(2).toString(),
             QStringLiteral("mcp-sensitive"));
    loop.answerApproval(approvalSpy.at(beforeSensitive).at(1).toString(),
                        AgentLoop::ApprovalDecision::AlwaysAllow);
    QVERIFY(waitFinished(QStringLiteral("r-s1")));
    QCOMPARE(lastToolOutput(store, sidS, QStringLiteral("mock__generate_image")),
             QStringLiteral("generated"));
    QVERIFY(!settings.mcpAlwaysAllow.contains(QStringLiteral("mock__generate_image")));

    QVERIFY(loop.start(makeRequest(sidS, QStringLiteral("r-s2"),
                                   QStringLiteral("again"), server.baseUrl())));
    QTRY_VERIFY_WITH_TIMEOUT(approvalSpy.count() > beforeSensitive + 1, 8000);
    QCOMPARE(approvalSpy.at(beforeSensitive + 1).at(2).toString(),
             QStringLiteral("mcp-sensitive"));
    loop.answerApproval(approvalSpy.at(beforeSensitive + 1).at(1).toString(),
                        AgentLoop::ApprovalDecision::AllowOnce);
    QVERIFY(waitFinished(QStringLiteral("r-s2")));
  }
};

QTEST_MAIN(TestMcp)
#include "test_mcp.moc"
