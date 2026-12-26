#include "agent/agentloop.h"
#include "agent/mcpauth.h"
#include "agent/mcpclient.h"
#include "agent/mcpmanager.h"
#include "core/conversationstore.h"
#include "core/paths.h"
#include "core/settings.h"

#include <QtTest>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QProcess>
#include <QScopeGuard>
#include <QSet>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#ifdef Q_OS_UNIX
#include <cerrno>
#include <csignal>
#endif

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

struct MockHttpServer {
  QProcess process;
  int port = 0;

  bool start(const QString &script)
  {
    process.setProgram(QStringLiteral("python3"));
    process.setArguments({script});
    process.start();
    if (!process.waitForStarted(5000)) return false;
    QByteArray line;
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 5000 && !line.contains('\n')) {
      QCoreApplication::processEvents();
      if (process.waitForReadyRead(100)) line += process.readAllStandardOutput();
    }
    port = line.trimmed().toInt();
    return port > 0;
  }

  ~MockHttpServer()
  {
    process.terminate();
    if (!process.waitForFinished(1500)) {
      process.kill();
      process.waitForFinished(500);
    }
  }
};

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

    QString toolToCall = QStringLiteral("mock__echo");
    QStringList lastTools;
    QSet<QString> finishedRequests;
    AgentLoop loop(&store, &settings);
    loop.setMcpManager(&manager);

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

  void modernStdioProtocol()
  {
    const QString script = QFINDTESTDATA("fixtures/mcp-mock-modern.py");
    QVERIFY2(!script.isEmpty(), "modern mock MCP server not found");

    McpServerConfig config;
    config.name = QStringLiteral("modern");
    config.command = QStringLiteral("python3");
    config.args = QStringList{script, QStringLiteral("modern")};
    McpClient client(config);

    QVector<McpTool> tools;
    int toolsListCount = 0;
    QVector<McpResource> resources;
    QVector<McpResourceTemplate> templates;
    QVector<McpPrompt> prompts;
    connect(&client, &McpClient::toolsListed, this,
            [&](const QString &, const QVector<McpTool> &list) {
              tools = list;
              ++toolsListCount;
            });
    connect(&client, &McpClient::resourcesListed, this,
            [&](const QString &, const QVector<McpResource> &list) { resources = list; });
    connect(&client, &McpClient::resourceTemplatesListed, this,
            [&](const QString &, const QVector<McpResourceTemplate> &list) {
              templates = list;
            });
    connect(&client, &McpClient::promptsListed, this,
            [&](const QString &, const QVector<McpPrompt> &list) { prompts = list; });

    bool resultReady = false;
    int resultId = -1;
    bool resultOk = false;
    QString resultOutput;
    QByteArray resultImage;
    bool contentReady = false;
    int contentId = -1;
    bool contentOk = false;
    QJsonArray contentBlocks;
    QJsonValue structured;
    connect(&client, &McpClient::toolResult, this,
            [&](const QString &, const QString &, const QString &output, bool ok, int id,
                const QByteArray &image, const QString &) {
              resultReady = true;
              resultId = id;
              resultOk = ok;
              resultOutput = output;
              resultImage = image;
            });
    connect(&client, &McpClient::toolContent, this,
            [&](const QString &, const QString &, const QJsonArray &content,
                const QJsonValue &structuredContent, int id, bool ok) {
              contentReady = true;
              contentId = id;
              contentOk = ok;
              contentBlocks = content;
              structured = structuredContent;
            });

    bool resourceReady = false;
    bool resourceOk = false;
    QString resourceText;
    QString resourceMime;
    QByteArray resourceBlob;
    int resourceId = -1;
    connect(&client, &McpClient::resourceRead, this,
            [&](const QString &, const QString &, const QString &text, const QString &mime,
                const QByteArray &blob, bool ok, int id) {
              resourceReady = true;
              resourceOk = ok;
              resourceText = text;
              resourceMime = mime;
              resourceBlob = blob;
              resourceId = id;
            });
    bool promptReady = false;
    bool promptOk = false;
    QString promptDescription;
    QJsonArray promptMessages;
    int promptId = -1;
    connect(&client, &McpClient::promptResult, this,
            [&](const QString &, const QString &, const QString &description,
                const QJsonArray &messages, bool ok, int id) {
              promptReady = true;
              promptOk = ok;
              promptDescription = description;
              promptMessages = messages;
              promptId = id;
            });

    QString progressToken;
    double progressValue = -1;
    double progressTotal = -1;
    QString progressMessage;
    QString logLevel;
    QString logText;
    QStringList listChanges;
    int serverRequestId = -1;
    QString serverMethod;
    QJsonObject serverParams;
    connect(&client, &McpClient::progress, this,
            [&](const QString &, const QString &token, double value, double total,
                const QString &message) {
              progressToken = token;
              progressValue = value;
              progressTotal = total;
              progressMessage = message;
            });
    connect(&client, &McpClient::logMessage, this,
            [&](const QString &, const QString &level, const QString &message) {
              logLevel = level;
              logText = message;
            });
    connect(&client, &McpClient::listChanged, this,
            [&](const QString &, const QString &kind) { listChanges << kind; });
    connect(&client, &McpClient::serverRequest, this,
            [&](const QString &, int id, const QString &method, const QJsonObject &params) {
              serverRequestId = id;
              serverMethod = method;
              serverParams = params;
            });

    const auto resetCall = [&] {
      resultReady = false;
      resultId = -1;
      resultOk = false;
      resultOutput.clear();
      resultImage.clear();
      contentReady = false;
      contentId = -1;
      contentOk = false;
      contentBlocks = QJsonArray();
      structured = QJsonValue();
    };

    client.start();
    QTRY_VERIFY_WITH_TIMEOUT(toolsListCount >= 1, 8000);
    QVERIFY(client.ready());
    QVERIFY(client.modernProtocol());
    QCOMPARE(client.protocolVersion(), QStringLiteral("2026-07-28"));
    QCOMPARE(tools.size(), 11);
    QStringList rawNames;
    for (const McpTool &tool : tools) rawNames << tool.name;
    QVERIFY(rawNames.contains(QStringLiteral("echo")));
    QVERIFY(rawNames.contains(QStringLiteral("foo.bar")));
    QVERIFY(rawNames.contains(QStringLiteral("foo_bar")));

    QTRY_COMPARE_WITH_TIMEOUT(resources.size(), 3, 8000);
    QCOMPARE(resources.first().uri, QStringLiteral("file:///a"));
    QCOMPARE(resources.first().title, QStringLiteral("A"));
    QTRY_COMPARE_WITH_TIMEOUT(templates.size(), 2, 8000);
    QCOMPARE(templates.first().uriTemplate, QStringLiteral("file:///{path}"));
    QTRY_COMPARE_WITH_TIMEOUT(prompts.size(), 2, 8000);
    QCOMPARE(prompts.first().arguments.size(), 1);
    QCOMPARE(prompts.first().arguments.first().name, QStringLiteral("text"));
    QVERIFY(prompts.first().arguments.first().required);

    // Full content: text + two images + embedded resource + link, plus
    // structuredContent and progress for the first image.
    resetCall();
    const int echoId = client.callTool(QStringLiteral("echo"),
                                       QJsonObject{{QStringLiteral("text"), QStringLiteral("hi")},
                                                   {QStringLiteral("progress"), true}});
    QVERIFY(echoId > 0);
    QTRY_VERIFY_WITH_TIMEOUT(contentReady && resultReady, 8000);
    QCOMPARE(resultId, echoId);
    QVERIFY(resultOk);
    QVERIFY(resultOutput.contains(QStringLiteral("pong")));
    QVERIFY(resultOutput.contains(QStringLiteral("res-text")));
    QVERIFY(resultOutput.contains(QStringLiteral("Doc")));
    QCOMPARE(resultImage, QByteArray::fromHex("89504e470d0a1a0a"));
    QCOMPARE(contentId, echoId);
    QVERIFY(contentOk);
    QCOMPARE(contentBlocks.size(), 5);
    QCOMPARE(contentBlocks.at(1).toObject().value(QStringLiteral("mimeType")).toString(),
             QStringLiteral("image/png"));
    QCOMPARE(contentBlocks.at(2).toObject().value(QStringLiteral("mimeType")).toString(),
             QStringLiteral("image/jpeg"));
    const QJsonObject structuredObject = structured.toObject();
    QCOMPARE(structuredObject.value(QStringLiteral("echoed")).toString(), QStringLiteral("hi"));
    QCOMPARE(structuredObject.value(QStringLiteral("count")).toInt(), 42);
    QCOMPARE(progressToken, QStringLiteral("lazy-progress-%1").arg(echoId));
    QCOMPARE(progressValue, 50.0);
    QCOMPARE(progressTotal, 100.0);
    QCOMPARE(progressMessage, QStringLiteral("half"));

    resourceReady = false;
    const int readId = client.readResource(QStringLiteral("file:///a"));
    QVERIFY(readId > 0);
    QTRY_VERIFY_WITH_TIMEOUT(resourceReady, 8000);
    QVERIFY(resourceOk);
    QCOMPARE(resourceId, readId);
    QCOMPARE(resourceText, QStringLiteral("alpha"));
    QCOMPARE(resourceMime, QStringLiteral("text/plain"));
    QCOMPARE(resourceBlob, QByteArray("bin"));

    promptReady = false;
    const int promptRequestId =
        client.getPrompt(QStringLiteral("summarize"),
                         QJsonObject{{QStringLiteral("text"), QStringLiteral("abc")}});
    QVERIFY(promptRequestId > 0);
    QTRY_VERIFY_WITH_TIMEOUT(promptReady, 8000);
    QVERIFY(promptOk);
    QCOMPARE(promptId, promptRequestId);
    QCOMPARE(promptDescription, QStringLiteral("Prompt summarize"));
    QCOMPARE(promptMessages.size(), 1);
    QCOMPARE(promptMessages.first().toObject().value(QStringLiteral("content")).toObject()
                 .value(QStringLiteral("text")).toString(),
             QStringLiteral("abc"));

    // list_changed: the client records it and re-fetches tools.
    listChanges.clear();
    const int beforeList = toolsListCount;
    resetCall();
    client.callTool(QStringLiteral("notify_changed"), QJsonObject{});
    QTRY_VERIFY_WITH_TIMEOUT(resultReady, 8000);
    QTRY_VERIFY_WITH_TIMEOUT(toolsListCount > beforeList, 8000);
    QVERIFY(listChanges.contains(QStringLiteral("tools")));

    // log notification.
    logLevel.clear();
    logText.clear();
    resetCall();
    client.callTool(QStringLiteral("log"), QJsonObject{});
    QTRY_VERIFY_WITH_TIMEOUT(resultReady, 8000);
    QTRY_COMPARE_WITH_TIMEOUT(logText, QStringLiteral("hello-log"), 8000);
    QCOMPARE(logLevel, QStringLiteral("info"));

    // progress notification for a direct tool call (with a synthetic token).
    progressMessage.clear();
    progressValue = -1;
    resetCall();
    client.callTool(QStringLiteral("progress"), QJsonObject{});
    QTRY_VERIFY_WITH_TIMEOUT(resultReady, 8000);
    QTRY_COMPARE_WITH_TIMEOUT(progressMessage, QStringLiteral("quarter"), 8000);
    QCOMPARE(progressValue, 25.0);
    QCOMPARE(progressTotal, 100.0);

    // resource updated notification.
    listChanges.clear();
    resetCall();
    client.callTool(QStringLiteral("resource_updated"), QJsonObject{});
    QTRY_VERIFY_WITH_TIMEOUT(resultReady, 8000);
    QTRY_VERIFY_WITH_TIMEOUT(
        listChanges.contains(QStringLiteral("resource:file:///a")), 8000);

    // Legacy server-initiated request (elicitation/create).
    serverRequestId = -1;
    serverMethod.clear();
    resetCall();
    client.callTool(QStringLiteral("ask"), QJsonObject{});
    QTRY_VERIFY_WITH_TIMEOUT(serverMethod == QStringLiteral("elicitation/create"), 8000);
    QVERIFY(serverRequestId < 0);
    QCOMPARE(serverParams.value(QStringLiteral("message")).toString(),
             QStringLiteral("Confirm?"));
    client.respondElicitation(serverRequestId, QStringLiteral("accept"),
                              QJsonObject{{QStringLiteral("name"), QStringLiteral("Ada")}});
    QTRY_VERIFY_WITH_TIMEOUT(resultReady, 8000);
    QVERIFY(resultOutput.contains(QStringLiteral("action=accept name=Ada")));

    // Modern multi-round-trip input_required retried with inputResponses.
    serverRequestId = -1;
    serverMethod.clear();
    resetCall();
    client.callTool(QStringLiteral("mrtr"), QJsonObject{});
    QTRY_VERIFY_WITH_TIMEOUT(serverMethod == QStringLiteral("elicitation/create"), 8000);
    client.respondElicitation(serverRequestId, QStringLiteral("accept"),
                              QJsonObject{{QStringLiteral("name"), QStringLiteral("Ada")}});
    QTRY_VERIFY_WITH_TIMEOUT(resultReady, 8000);
    QVERIFY(resultOutput.startsWith(QStringLiteral("mrtr:")));
    QVERIFY(resultOutput.contains(QStringLiteral("state-1")));
    QVERIFY(resultOutput.contains(QStringLiteral("Ada")));

    // Cancellation sends notifications/cancelled and fails the pending call.
    resetCall();
    const int slowId = client.callTool(QStringLiteral("slow"), QJsonObject{});
    QVERIFY(slowId > 0);
    QVERIFY(!resultReady);
    client.cancelRequest(slowId, QStringLiteral("bye"));
    QTRY_VERIFY_WITH_TIMEOUT(resultReady, 8000);
    QCOMPARE(resultId, slowId);
    QVERIFY(!resultOk);
    QVERIFY(resultOutput.contains(QStringLiteral("bye")));
    resetCall();
    client.callTool(QStringLiteral("was_cancelled"), QJsonObject{});
    QTRY_VERIFY_WITH_TIMEOUT(resultReady, 8000);
    QVERIFY(resultOutput.contains(QStringLiteral("cancelled:true:%1").arg(slowId)));

    // Stateless checks: no initialize, _meta on every request.
    resetCall();
    client.callTool(QStringLiteral("protocol_info"), QJsonObject{});
    QTRY_VERIFY_WITH_TIMEOUT(resultReady, 8000);
    const QJsonObject info = QJsonDocument::fromJson(resultOutput.toUtf8()).object();
    QVERIFY(!info.value(QStringLiteral("initializeSeen")).toBool());
    QVERIFY(info.value(QStringLiteral("discoverSeen")).toBool());
    QCOMPARE(info.value(QStringLiteral("missingMeta")).toInt(), 0);
    QCOMPARE(info.value(QStringLiteral("initializedCount")).toInt(), 0);
    client.stop();
  }

  void legacyVersionFallback()
  {
    const QString script = QFINDTESTDATA("fixtures/mcp-mock-modern.py");
    QVERIFY2(!script.isEmpty(), "legacy mock MCP server not found");

    McpServerConfig config;
    config.name = QStringLiteral("legacy");
    config.command = QStringLiteral("python3");
    config.args = QStringList{script, QStringLiteral("legacy")};
    McpClient client(config);

    QVector<McpTool> tools;
    bool gotTools = false;
    QVector<McpResource> resources;
    QVector<McpPrompt> prompts;
    connect(&client, &McpClient::toolsListed, this,
            [&](const QString &, const QVector<McpTool> &list) {
              tools = list;
              gotTools = true;
            });
    connect(&client, &McpClient::resourcesListed, this,
            [&](const QString &, const QVector<McpResource> &list) { resources = list; });
    connect(&client, &McpClient::promptsListed, this,
            [&](const QString &, const QVector<McpPrompt> &list) { prompts = list; });
    QString output;
    bool gotResult = false;
    connect(&client, &McpClient::toolResult, this,
            [&](const QString &, const QString &, const QString &text, bool, int,
                const QByteArray &, const QString &) {
              output = text;
              gotResult = true;
            });

    client.start();
    QTRY_VERIFY_WITH_TIMEOUT(gotTools, 10000);
    QVERIFY(!client.modernProtocol());
    QCOMPARE(client.protocolVersion(), QStringLiteral("2025-03-26"));
    QCOMPARE(tools.size(), 1);
    QCOMPARE(tools.first().name, QStringLiteral("legacy_echo"));
    QTRY_COMPARE_WITH_TIMEOUT(resources.size(), 1, 8000);
    QTRY_COMPARE_WITH_TIMEOUT(prompts.size(), 1, 8000);

    client.callTool(QStringLiteral("legacy_echo"),
                    QJsonObject{{QStringLiteral("text"), QStringLiteral("x")}});
    QTRY_VERIFY_WITH_TIMEOUT(gotResult, 8000);
    QVERIFY(output.startsWith(QStringLiteral("legacy-pong:x:")));
    const QJsonObject info =
        QJsonDocument::fromJson(output.mid(output.indexOf(QLatin1Char('{'))).toUtf8()).object();
    const QJsonArray offered = info.value(QStringLiteral("offered")).toArray();
    QCOMPARE(offered.size(), 3);
    QCOMPARE(offered.at(0).toString(), QStringLiteral("2025-11-25"));
    QCOMPARE(offered.at(1).toString(), QStringLiteral("2025-06-18"));
    QCOMPARE(offered.at(2).toString(), QStringLiteral("2025-03-26"));
    QCOMPARE(info.value(QStringLiteral("initialized")).toInt(), 1);
    QVERIFY(info.value(QStringLiteral("initializeSeen")).toBool());
    client.stop();
  }

  void httpTransports()
  {
    const QString script = QFINDTESTDATA("fixtures/mcp-mock-http.py");
    QVERIFY2(!script.isEmpty(), "HTTP mock MCP server not found");
    MockHttpServer server;
    QVERIFY(server.start(script));
    const QString base = QStringLiteral("http://127.0.0.1:%1").arg(server.port);

    // Modern Streamable HTTP: stateless JSON + streaming POST SSE.
    {
      McpServerConfig config;
      config.name = QStringLiteral("modern-http");
      config.url = base + QStringLiteral("/modern");
      McpClient client(config);
      QVector<McpTool> tools;
      bool gotTools = false;
      connect(&client, &McpClient::toolsListed, this,
              [&](const QString &, const QVector<McpTool> &list) {
                tools = list;
                gotTools = true;
              });
      QString output;
      bool resultReady = false;
      bool resultOk = false;
      QByteArray image;
      bool contentReady = false;
      QJsonArray content;
      QJsonValue structured;
      connect(&client, &McpClient::toolResult, this,
              [&](const QString &, const QString &, const QString &text, bool ok, int,
                  const QByteArray &data, const QString &) {
                output = text;
                resultOk = ok;
                image = data;
                resultReady = true;
              });
      connect(&client, &McpClient::toolContent, this,
              [&](const QString &, const QString &, const QJsonArray &blocks,
                  const QJsonValue &structuredContent, int, bool) {
                content = blocks;
                structured = structuredContent;
                contentReady = true;
              });
      QString progressMessage;
      connect(&client, &McpClient::progress, this,
              [&](const QString &, const QString &, double, double, const QString &message) {
                progressMessage = message;
              });
      client.start();
      QTRY_VERIFY_WITH_TIMEOUT(gotTools, 8000);
      QVERIFY(client.modernProtocol());
      QCOMPARE(tools.size(), 3);

      resultReady = false;
      client.callTool(QStringLiteral("headers"), QJsonObject{});
      QTRY_VERIFY_WITH_TIMEOUT(resultReady, 8000);
      QVERIFY(resultOk);
      const QJsonObject info = QJsonDocument::fromJson(output.toUtf8()).object();
      QCOMPARE(info.value(QStringLiteral("mcpMethod")).toString(), QStringLiteral("tools/call"));
      QCOMPARE(info.value(QStringLiteral("mcpName")).toString(), QStringLiteral("headers"));
      QCOMPARE(info.value(QStringLiteral("protocol")).toString(), QStringLiteral("2026-07-28"));
      QCOMPARE(info.value(QStringLiteral("metaVersion")).toString(),
               QStringLiteral("2026-07-28"));
      QCOMPARE(info.value(QStringLiteral("session")).toString(), QString());
      QCOMPARE(info.value(QStringLiteral("initializeSeen")).toInt(), 0);
      QCOMPARE(info.value(QStringLiteral("missingMeta")).toInt(), 0);

      resultReady = false;
      contentReady = false;
      progressMessage.clear();
      output.clear();
      image.clear();
      client.callTool(QStringLiteral("sse"), QJsonObject{});
      QTRY_VERIFY_WITH_TIMEOUT(resultReady && contentReady, 8000);
      QVERIFY(resultOk);
      QVERIFY2(output.startsWith(QStringLiteral("sse-pong")), qPrintable(output));
      QCOMPARE(image, QByteArray::fromHex("89504e470d0a1a0a"));
      QCOMPARE(content.size(), 2);
      QVERIFY(structured.toObject().value(QStringLiteral("streamed")).toBool());
      QCOMPARE(progressMessage, QStringLiteral("stream"));
      client.stop();
    }

    // Legacy Streamable HTTP with protocol fallback and Mcp-Session-Id.
    {
      McpServerConfig config;
      config.name = QStringLiteral("legacy-http");
      config.url = base + QStringLiteral("/legacy");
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
      connect(&client, &McpClient::toolResult, this,
              [&](const QString &, const QString &, const QString &text, bool ok, int,
                  const QByteArray &, const QString &) {
                output = text;
                gotResult = ok;
              });
      client.start();
      QTRY_VERIFY_WITH_TIMEOUT(gotTools, 8000);
      QVERIFY(!client.modernProtocol());
      QCOMPARE(client.protocolVersion(), QStringLiteral("2025-06-18"));
      QCOMPARE(tools.size(), 1);
      QCOMPARE(tools.first().name, QStringLiteral("legacy_http"));
      client.callTool(QStringLiteral("legacy_http"),
                      QJsonObject{{QStringLiteral("text"), QStringLiteral("hi")}});
      QTRY_VERIFY_WITH_TIMEOUT(gotResult, 8000);
      QVERIFY2(output.startsWith(QStringLiteral("http-pong:hi:session=sess-abc:get=")),
               qPrintable(output));
      client.stop();
    }

    // Legacy HTTP+SSE transport: endpoint event, POST 202, responses over SSE.
    {
      McpServerConfig config;
      config.name = QStringLiteral("legacy-sse");
      config.url = base + QStringLiteral("/sse");
      config.transport = QStringLiteral("sse");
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
      connect(&client, &McpClient::toolResult, this,
              [&](const QString &, const QString &, const QString &text, bool ok, int,
                  const QByteArray &, const QString &) {
                output = text;
                gotResult = ok;
              });
      client.start();
      QTRY_VERIFY_WITH_TIMEOUT(gotTools, 10000);
      QVERIFY(!client.modernProtocol());
      QCOMPARE(tools.size(), 1);
      QCOMPARE(tools.first().name, QStringLiteral("sse_echo"));
      client.callTool(QStringLiteral("sse_echo"),
                      QJsonObject{{QStringLiteral("text"), QStringLiteral("hi")}});
      QTRY_VERIFY_WITH_TIMEOUT(gotResult, 8000);
      QCOMPARE(output, QStringLiteral("sse-pong:hi"));
      client.stop();
    }
  }

  void managerResolvesStoredSecrets()
  {
    const QString script = QFINDTESTDATA("fixtures/mcp-mock-http.py");
    QVERIFY2(!script.isEmpty(), "HTTP mock MCP server not found");
    MockHttpServer server;
    QVERIFY(server.start(script));
    const QString base = QStringLiteral("http://127.0.0.1:%1").arg(server.port);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString secretsFile = dir.filePath(QStringLiteral("secrets.json"));
    McpOAuthStore store(secretsFile);
    QVERIFY(store.setApiKeyForServer(QStringLiteral("auth-http"),
                                     QStringLiteral("stored-secret")));
    QVERIFY(store.setSecretHeaderForServer(QStringLiteral("auth-http"),
                                           QStringLiteral("X-Extra"),
                                           QStringLiteral("header-value")));

    const QJsonObject servers{
        {QStringLiteral("auth-http"),
         QJsonObject{{QStringLiteral("url"), base + QStringLiteral("/modern")},
                     {QStringLiteral("authType"), QStringLiteral("api-key")},
                     {QStringLiteral("secretHeaders"),
                      QJsonArray{QStringLiteral("X-Extra")}}}}};
    McpManager manager(QJsonObject{});
    manager.setSecretsFile(secretsFile);
    manager.setClientMetadataUrl(QString());
    manager.start();
    QVERIFY(!manager.knows(QStringLiteral("auth-http__headers")));
    // Live addition after start: secrets resolve and the HTTP server connects
    // without restarting LazyCode.
    manager.setServers(servers);
    QTRY_VERIFY_WITH_TIMEOUT(manager.knows(QStringLiteral("auth-http__headers")), 8000);

    QString output;
    bool called = false;
    bool callOk = false;
    manager.callTool(
        QStringLiteral("auth-http__headers"), QJsonObject{},
        [&](const QString &text, bool ok, const QByteArray &, const QString &) {
          output = text;
          callOk = ok;
          called = true;
        });
    QTRY_VERIFY_WITH_TIMEOUT(called, 8000);
    QVERIFY(callOk);
    const QJsonObject info = QJsonDocument::fromJson(output.toUtf8()).object();
    QCOMPARE(info.value(QStringLiteral("authorization")).toString(),
             QStringLiteral("Bearer stored-secret"));
    QCOMPARE(info.value(QStringLiteral("xExtra")).toString(),
             QStringLiteral("header-value"));
    manager.stop();
  }

  void managerTestConnectionAndToolCounts()
  {
    const QString script = QFINDTESTDATA("fixtures/mcp-mock-modern.py");
    QVERIFY2(!script.isEmpty(), "modern mock MCP server not found");

    const QJsonObject config{
        {QStringLiteral("command"), QStringLiteral("python3")},
        {QStringLiteral("args"), QJsonArray{script, QStringLiteral("modern")}}};
    McpManager manager(QJsonObject{{QStringLiteral("modern"), config}});
    manager.start();
    QTRY_VERIFY_WITH_TIMEOUT(manager.knows(QStringLiteral("modern__echo")), 10000);
    QCOMPARE(manager.serverToolCount(QStringLiteral("modern")), 11);
    QCOMPARE(manager.serverToolCount(QStringLiteral("missing")), 0);

    bool done = false;
    bool ok = false;
    QString message;
    int toolCount = -1;
    manager.testConnection(config, QStringLiteral("probe"),
                           [&](bool passed, const QString &text, int tools) {
                             done = true;
                             ok = passed;
                             message = text;
                             toolCount = tools;
                           });
    QTRY_VERIFY_WITH_TIMEOUT(done, 10000);
    QVERIFY2(ok, qPrintable(message));
    QCOMPARE(toolCount, 11);
    QVERIFY(message.contains(QStringLiteral("tool")));
    // Test connection must not add its probe to the managed server list.
    QVERIFY(!manager.serverNames().contains(QStringLiteral("probe")));
    QCOMPARE(manager.tools().size(), 11);

    done = false;
    ok = true;
    message.clear();
    toolCount = -1;
    manager.testConnection(
        QJsonObject{{QStringLiteral("command"),
                     QStringLiteral("/definitely/missing-mcp-server")}},
        QStringLiteral("bad"),
        [&](bool passed, const QString &text, int tools) {
          done = true;
          ok = passed;
          message = text;
          toolCount = tools;
        });
    QTRY_VERIFY_WITH_TIMEOUT(done, 8000);
    QVERIFY(!ok);
    QVERIFY(!message.isEmpty());
    QCOMPARE(toolCount, 0);

    done = false;
    ok = true;
    manager.testConnection(QJsonObject{}, QStringLiteral("empty"),
                           [&](bool passed, const QString &text, int tools) {
                             done = true;
                             ok = passed;
                             message = text;
                             toolCount = tools;
                           });
    QVERIFY(done);
    QVERIFY(!ok);
    QVERIFY(message.contains(QStringLiteral("no command or URL"),
                            Qt::CaseInsensitive));
    QCOMPARE(toolCount, 0);
    manager.stop();
  }

  void restartBackoff()
  {
    const QString script = QFINDTESTDATA("fixtures/mcp-mock-crash.sh");
    QVERIFY2(!script.isEmpty(), "crash mock MCP server not found");
    McpServerConfig config;
    config.name = QStringLiteral("crash");
    config.command = script;
    McpClient client(config);
    QString failure;
    int startingCount = 0;
    bool restarting = false;
    QString restartDetail;
    connect(&client, &McpClient::failed, this,
            [&](const QString &, const QString &message) { failure = message; });
    connect(&client, &McpClient::statusChanged, this,
            [&](const QString &, const QString &status, const QString &detail) {
              if (status == QStringLiteral("starting")) ++startingCount;
              if (status == QStringLiteral("restarting")) {
                restarting = true;
                restartDetail = detail;
              }
            });
    client.start();
    QTRY_VERIFY_WITH_TIMEOUT(!failure.isEmpty(), 5000);
    QVERIFY2(failure.contains(QStringLiteral("7")), qPrintable(failure));
    QTRY_VERIFY_WITH_TIMEOUT(restarting, 5000);
    QVERIFY(restartDetail.contains(QStringLiteral("Retrying in 500 ms")));
    QTRY_VERIFY_WITH_TIMEOUT(startingCount >= 2, 4000);
    client.stop();
  }

  void stopKillsProcessTree()
  {
#ifdef Q_OS_UNIX
    const QString script = QFINDTESTDATA("fixtures/mcp-mock-children.sh");
    QVERIFY2(!script.isEmpty(), "children mock MCP server not found");
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString pidFile = dir.filePath(QStringLiteral("child.pid"));
    McpServerConfig config;
    config.name = QStringLiteral("children");
    config.command = script;
    config.env = QJsonObject{{QStringLiteral("MOCK_CHILD_PID_FILE"), pidFile}};
    McpClient client(config);
    client.start();
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(pidFile)
                                 && QFileInfo(pidFile).size() > 0, 5000);
    QFile file(pidFile);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const qint64 childPid = file.readAll().trimmed().toLongLong();
    file.close();
    QVERIFY(childPid > 1);
    QTRY_VERIFY_WITH_TIMEOUT(client.ready(), 5000);
    client.stop();
    QTRY_VERIFY_WITH_TIMEOUT(::kill(static_cast<pid_t>(childPid), 0) != 0, 3000);
#else
    QSKIP("Process group termination is Unix-specific");
#endif
  }

  void managerNamesSearchAndLiveReload()
  {
    const QString modernScript = QFINDTESTDATA("fixtures/mcp-mock-modern.py");
    const QString legacyScript = QFINDTESTDATA("fixtures/mcp-mock-modern.py");
    const QString crashScript = QFINDTESTDATA("fixtures/mcp-mock-crash.sh");
    QVERIFY(!modernScript.isEmpty() && !legacyScript.isEmpty() && !crashScript.isEmpty());

    const QJsonObject modernEntry{
        {QStringLiteral("command"), QStringLiteral("python3")},
        {QStringLiteral("args"), QJsonArray{modernScript, QStringLiteral("modern")}}};
    const QJsonObject legacyEntry{
        {QStringLiteral("command"), QStringLiteral("python3")},
        {QStringLiteral("args"), QJsonArray{legacyScript, QStringLiteral("legacy")}}};
    QJsonObject servers;
    servers.insert(QStringLiteral("modern"), modernEntry);
    McpManager manager(servers);
    manager.start();
    QTRY_VERIFY_WITH_TIMEOUT(manager.knows(QStringLiteral("modern__echo")), 10000);
    QCOMPARE(manager.tools().size(), 11);
    QTRY_COMPARE_WITH_TIMEOUT(manager.serverStatus(QStringLiteral("modern")),
                              QStringLiteral("ready"), 8000);

    // Sanitized names, collision suffixes, and unambiguous raw-name lookup.
    QString dotted;
    QString underscored;
    for (const McpTool &tool : manager.tools()) {
      QVERIFY(tool.qualifiedName().size() <= 64);
      QVERIFY(!tool.qualifiedName().isEmpty());
      const QChar first = tool.qualifiedName().at(0);
      QVERIFY(first.isLetter() || first == QLatin1Char('_'));
      for (const QChar ch : tool.qualifiedName()) {
        const bool ok = ch.isLetterOrNumber() || ch == QLatin1Char('_')
            || ch == QLatin1Char('-');
        QVERIFY2(ok, qPrintable(tool.qualifiedName()));
      }
      if (tool.qualifiedName() == QStringLiteral("modern__foo_bar")
          && tool.name == QStringLiteral("foo.bar"))
        dotted = tool.qualifiedName();
      if (tool.name == QStringLiteral("foo_bar"))
        underscored = tool.qualifiedName();
    }
    QCOMPARE(dotted, QStringLiteral("modern__foo_bar"));
    QCOMPARE(underscored, QStringLiteral("modern__foo_bar_2"));
    QCOMPARE(manager.tool(QStringLiteral("modern__foo_bar")).name,
             QStringLiteral("foo.bar"));
    QVERIFY(manager.knows(QStringLiteral("echo")));
    QVERIFY(!manager.knows(QStringLiteral("missing")));
    QVERIFY(manager.tool(McpManager::searchToolName()).name.isEmpty());
    QVERIFY(manager.tool(McpManager::callToolName()).name.isEmpty());

    QCOMPARE(manager.searchTools(QStringLiteral("foo"), 20).size(), 2);
    QCOMPARE(manager.searchTools(QStringLiteral("echo"), 20).size(), 1);
    QCOMPARE(manager.searchTools(QStringLiteral("no-such-tool"), 20).size(), 0);
    const QJsonObject search =
        manager.searchToolsResult(QStringLiteral("echo"), 20);
    QCOMPARE(search.value(QStringLiteral("query")).toString(), QStringLiteral("echo"));
    QCOMPARE(search.value(QStringLiteral("count")).toInt(), 1);
    QCOMPARE(search.value(QStringLiteral("total")).toInt(), 11);
    const QJsonObject first =
        search.value(QStringLiteral("tools")).toArray().first().toObject();
    QCOMPARE(first.value(QStringLiteral("name")).toString(), QStringLiteral("modern__echo"));
    QCOMPARE(first.value(QStringLiteral("server")).toString(), QStringLiteral("modern"));
    QVERIFY(first.value(QStringLiteral("inputSchema")).isObject());

    manager.setToolSearchThreshold(2);
    QVERIFY(manager.toolSearchActive());
    manager.setToolSearchThreshold(64);
    QVERIFY(!manager.toolSearchActive());

    QString target;
    QString parseError;
    QJsonObject callArgs;
    QVERIFY(McpManager::parseToolCallInput(
        QJsonObject{{QStringLiteral("name"), QStringLiteral("modern__echo")},
                    {QStringLiteral("arguments"), QStringLiteral("{\"text\":\"a\"}")}},
        &target, &callArgs, &parseError));
    QCOMPARE(target, QStringLiteral("modern__echo"));
    QCOMPARE(callArgs.value(QStringLiteral("text")).toString(), QStringLiteral("a"));
    QVERIFY(McpManager::parseToolCallInput(
        QJsonObject{{QStringLiteral("name"), QStringLiteral("modern__echo")}}, &target,
        &callArgs, &parseError));
    QVERIFY(callArgs.isEmpty());
    QVERIFY(!McpManager::parseToolCallInput(QJsonObject{}, &target, &callArgs, &parseError));
    QVERIFY(!parseError.isEmpty());
    QVERIFY(!McpManager::parseToolCallInput(
        QJsonObject{{QStringLiteral("name"), QStringLiteral("x")},
                    {QStringLiteral("arguments"), QStringLiteral("not json")}},
        &target, &callArgs, &parseError));
    QVERIFY(!McpManager::parseToolCallInput(
        QJsonObject{{QStringLiteral("name"), QStringLiteral("x")},
                    {QStringLiteral("arguments"), 5}},
        &target, &callArgs, &parseError));

    // Live add -> connect without restart; disable -> stops and disappears.
    QJsonObject both = servers;
    both.insert(QStringLiteral("legacy"), legacyEntry);
    manager.setServers(both);
    QTRY_VERIFY_WITH_TIMEOUT(manager.knows(QStringLiteral("legacy__legacy_echo")), 10000);
    QVERIFY(manager.serverNames().contains(QStringLiteral("legacy")));
    QVERIFY(manager.client(QStringLiteral("legacy")));
    QCOMPARE(manager.client(QStringLiteral("legacy"))->protocolVersion(),
             QStringLiteral("2025-03-26"));
    QCOMPARE(manager.tools().size(), 12);

    QJsonObject disabledLegacy = legacyEntry;
    disabledLegacy.insert(QStringLiteral("disabled"), true);
    QJsonObject withDisabled = servers;
    withDisabled.insert(QStringLiteral("legacy"), disabledLegacy);
    manager.setServers(withDisabled);
    QTRY_VERIFY_WITH_TIMEOUT(
        !manager.serverNames().contains(QStringLiteral("legacy")), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!manager.knows(QStringLiteral("legacy__legacy_echo")), 5000);
    QCOMPARE(manager.tools().size(), 11);

    // Failed server records the error and is cleared when removed.
    QJsonObject withBad = servers;
    withBad.insert(QStringLiteral("bad"),
                   QJsonObject{{QStringLiteral("command"), crashScript}});
    manager.setServers(withBad);
    QTRY_VERIFY_WITH_TIMEOUT(manager.serverError(QStringLiteral("bad")).contains(
                                 QStringLiteral("7")), 5000);
    manager.setServers(servers);
    QTRY_VERIFY_WITH_TIMEOUT(!manager.serverNames().contains(QStringLiteral("bad")), 5000);
    QVERIFY(manager.serverError(QStringLiteral("bad")).isEmpty());

    manager.setServers(QJsonObject{});
    QTRY_COMPARE_WITH_TIMEOUT(manager.tools().size(), 0, 5000);
    QVERIFY(manager.serverNames().isEmpty());
    manager.stop();
  }

  void localToolSearchExecutesAndKeepsSafetyGates()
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
    manager.setToolSearchThreshold(2);
    manager.start();
    QTRY_VERIFY_WITH_TIMEOUT(manager.knows(QStringLiteral("mock__echo")), 8000);
    QVERIFY(manager.toolSearchActive());

    // Declared before AgentLoop so the signal lambdas outlive its destructor.
    QString toolToCall;
    QJsonObject toolArgs;
    QStringList lastTools;
    QSet<QString> finishedRequests;

    AgentLoop loop(&store, &settings);
    loop.setMcpManager(&manager);

    connect(&loop, &AgentLoop::turnFinished, this,
            [&](const QString &, const QString &rid) { finishedRequests.insert(rid); });
    connect(&loop, &AgentLoop::turnFailed, this,
            [&](const QString &, const QString &rid, const QString &, bool) {
              finishedRequests.insert(rid);
            });
    QSignalSpy approvalSpy(&loop, &AgentLoop::approvalRequested);

    MockLlmServer server([&](const QJsonObject &request) -> MockLlmServer::Reply {
      lastTools = toolNames(request);
      if (!hasToolResultSinceLastUser(request))
        return {toolCallsSse({{toolToCall, toolArgs}})};
      return {textSse(QStringLiteral("done"))};
    });
    QVERIFY(server.listen());
    const auto waitFinished = [&](const QString &rid) {
      return QTest::qWaitFor([&] { return finishedRequests.contains(rid); }, 8000);
    };

    // Search runs locally with no approval and exposes only the two meta-tools
    // to the model instead of the whole catalog.
    toolToCall = QStringLiteral("mcp_search_tools");
    toolArgs = QJsonObject{{QStringLiteral("query"), QStringLiteral("read")}};
    const QString sidSearch = store.create(QStringLiteral("search"), dir.path(),
                                           QStringLiteral("agent")).id;
    QVERIFY(loop.start(makeRequest(sidSearch, QStringLiteral("r-search"),
                                   QStringLiteral("find"), server.baseUrl())));
    QVERIFY(waitFinished(QStringLiteral("r-search")));
    QCOMPARE(approvalSpy.count(), 0);
    QVERIFY(lastTools.contains(QStringLiteral("mcp_search_tools")));
    QVERIFY(lastTools.contains(QStringLiteral("mcp_call_tool")));
    QVERIFY(!lastTools.contains(QStringLiteral("mock__read_data")));
    QVERIFY(!lastTools.contains(QStringLiteral("mock__echo")));
    const QString searchOutput =
        lastToolOutput(store, sidSearch, QStringLiteral("mcp_search_tools"));
    QVERIFY2(searchOutput.contains(QStringLiteral("mock__read_data")),
             qPrintable(searchOutput));

    // Calling through the meta-tool follows the same MCP approval gate and
    // records the underlying tool name.
    toolToCall = QStringLiteral("mcp_call_tool");
    toolArgs = QJsonObject{{QStringLiteral("name"), QStringLiteral("mock__read_data")}};
    const QString sidCall = store.create(QStringLiteral("call"), dir.path(),
                                         QStringLiteral("agent")).id;
    QVERIFY(loop.start(makeRequest(sidCall, QStringLiteral("r-call"),
                                   QStringLiteral("read"), server.baseUrl())));
    QTRY_VERIFY_WITH_TIMEOUT(approvalSpy.count() >= 1, 8000);
    const int callIdx = approvalSpy.count() - 1;
    QCOMPARE(approvalSpy.at(callIdx).at(2).toString(), QStringLiteral("mcp"));
    QVERIFY(approvalSpy.at(callIdx).at(3).toString().contains(
        QStringLiteral("mock__read_data")));
    loop.answerApproval(approvalSpy.at(callIdx).at(1).toString(),
                        AgentLoop::ApprovalDecision::AllowOnce);
    QVERIFY(waitFinished(QStringLiteral("r-call")));
    QCOMPARE(lastToolOutput(store, sidCall, QStringLiteral("mcp_call_tool")),
             QStringLiteral("read-ok"));

    // Ask/plan still block state-changing tools invoked via mcp_call_tool.
    for (const QString &mode : {QStringLiteral("ask"), QStringLiteral("plan")}) {
      toolToCall = QStringLiteral("mcp_call_tool");
      toolArgs = QJsonObject{
          {QStringLiteral("name"), QStringLiteral("mock__echo")},
          {QStringLiteral("arguments"), QJsonObject{{QStringLiteral("text"),
                                                      QStringLiteral("hi")}}}};
      const QString sid = store.create(mode, dir.path(), mode).id;
      const QString rid = QStringLiteral("r-") + mode;
      const int before = approvalSpy.count();
      QVERIFY(loop.start(makeRequest(sid, rid, QStringLiteral("try"),
                                     server.baseUrl())));
      QVERIFY(waitFinished(rid));
      QCOMPARE(approvalSpy.count(), before);
      QVERIFY(lastTools.contains(QStringLiteral("mcp_call_tool")));
      const QString status = lastToolStatus(store, sid, QStringLiteral("mcp_call_tool"));
      QCOMPARE(status, QStringLiteral("failed"));
      const QString output = lastToolOutput(store, sid, QStringLiteral("mcp_call_tool"));
      const QString expected = mode == QStringLiteral("ask")
          ? QStringLiteral("Ask mode is read-only")
          : QStringLiteral("Plan mode is read-only");
      QVERIFY2(output.contains(expected), qPrintable(output));
    }
  }
};

QTEST_MAIN(TestMcp)
#include "test_mcp.moc"
