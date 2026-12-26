#include "agent/agentloop.h"
#include "agent/mcpbridge.h"
#include "agent/mcpmanager.h"
#include "core/conversationstore.h"
#include "core/settings.h"

#include <QtTest>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSet>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

using namespace lazycoder;

class TestMcpBridge : public QObject {
  Q_OBJECT
private slots:
  void clientRoundTripsToolCalls()
  {
    QString seenSession;
    QString seenName;
    McpBridge bridge([&seenSession, &seenName](const QString &sessionId, const QString &name,
                                                const QJsonObject &args,
                                                const McpBridge::DoneFn &done) {
      seenSession = sessionId;
      seenName = name;
      if (args.value(QStringLiteral("image")).toBool()) {
        done(QStringLiteral("captured"), true, QByteArray::fromHex("89504e470d0a1a0a"),
             QStringLiteral("image/png"));
        return;
      }
      done(QStringLiteral("echo:") + args.value(QStringLiteral("text")).toString(), true);
    });
    QVERIFY(bridge.listening());
    const QString token = bridge.tokenFor(QStringLiteral("session-1"));
    QCOMPARE(bridge.tokenFor(QStringLiteral("session-1")), token); // reused

    const QString binary = QCoreApplication::applicationDirPath() + QStringLiteral("/lazycoder");
    QVERIFY2(QFileInfo::exists(binary), qPrintable(binary));

    QProcess client;
    client.setProgram(binary);
    client.setArguments({QStringLiteral("--mcp-bridge")});
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("LAZYCODER_MCP_PORT"), QString::number(bridge.port()));
    env.insert(QStringLiteral("LAZYCODER_MCP_TOKEN"), token);
    client.setProcessEnvironment(env);
    client.start();
    QVERIFY(client.waitForStarted(5000));

    const auto send = [&client](const QJsonObject &message) {
      client.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
    };
    // Pump the event loop while waiting: the bridge server lives in this
    // process, so blocking waits would deadlock against it.
    const auto readLine = [&client]() -> QJsonObject {
      QElapsedTimer timer;
      timer.start();
      while (!client.canReadLine() && timer.elapsed() < 10000) {
        QCoreApplication::processEvents();
        QTest::qWait(10);
      }
      if (!client.canReadLine()) return QJsonObject();
      return QJsonDocument::fromJson(client.readLine()).object();
    };

    send(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                     {QStringLiteral("id"), 1},
                     {QStringLiteral("method"), QStringLiteral("initialize")},
                     {QStringLiteral("params"),
                      QJsonObject{{QStringLiteral("protocolVersion"), QStringLiteral("2024-11-05")}}}});
    const QJsonObject init = readLine();
    QCOMPARE(init.value(QStringLiteral("id")).toDouble(), 1.0);
    QCOMPARE(init.value(QStringLiteral("result")).toObject()
                 .value(QStringLiteral("serverInfo")).toObject().value(QStringLiteral("name")).toString(),
             QStringLiteral("lazycoder-tools"));

    send(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                     {QStringLiteral("id"), 2},
                     {QStringLiteral("method"), QStringLiteral("tools/list")}});
    const QJsonObject listed = readLine();
    const QJsonArray tools = listed.value(QStringLiteral("result")).toObject().value(QStringLiteral("tools")).toArray();
    bool sawReadFile = false;
    QSet<QString> toolNames;
    QHash<QString, QJsonObject> teamTools;
    for (const QJsonValue &value : tools) {
      const QJsonObject tool = value.toObject();
      const QString name = tool.value(QStringLiteral("name")).toString();
      toolNames.insert(name);
      if (name == QStringLiteral("read_file")) sawReadFile = true;
      if (name == QStringLiteral("plan_tickets") || name == QStringLiteral("submit_result")
          || name == QStringLiteral("submit_review")) {
        teamTools.insert(name, tool.value(QStringLiteral("inputSchema")).toObject());
      }
    }
    QVERIFY(sawReadFile);
    for (const char *previewTool : {"preview_open", "preview_list", "preview_navigate",
                                    "preview_snapshot", "preview_act", "preview_evaluate",
                                    "preview_close", "preview_screenshot", "preview_console",
                                    "preview_network", "preview_wait", "preview_scroll",
                                    "preview_key", "preview_select", "preview_viewport"}) {
      QVERIFY2(toolNames.contains(QString::fromLatin1(previewTool)), previewTool);
    }
    QCOMPARE(teamTools.size(), 3);
    QVERIFY(teamTools.value(QStringLiteral("plan_tickets")).value(QStringLiteral("properties")).toObject()
                .contains(QStringLiteral("tickets")));
    QVERIFY(teamTools.value(QStringLiteral("submit_result")).value(QStringLiteral("properties")).toObject()
                .contains(QStringLiteral("summary")));
    QVERIFY(teamTools.value(QStringLiteral("submit_review")).value(QStringLiteral("properties")).toObject()
                .contains(QStringLiteral("verdict")));

    send(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                     {QStringLiteral("id"), 3},
                     {QStringLiteral("method"), QStringLiteral("tools/call")},
                     {QStringLiteral("params"),
                      QJsonObject{{QStringLiteral("name"), QStringLiteral("echo_tool")},
                                  {QStringLiteral("arguments"),
                                   QJsonObject{{QStringLiteral("text"), QStringLiteral("hi")}}}}}});
    const QJsonObject called = readLine();
    const QJsonObject result = called.value(QStringLiteral("result")).toObject();
    QCOMPARE(result.value(QStringLiteral("isError")).toBool(true), false);
    const QJsonArray content = result.value(QStringLiteral("content")).toArray();
    QCOMPARE(content.size(), 1);
    QCOMPARE(content.first().toObject().value(QStringLiteral("text")).toString(),
             QStringLiteral("echo:hi"));
    QCOMPARE(seenSession, QStringLiteral("session-1"));
    QCOMPARE(seenName, QStringLiteral("echo_tool"));

    send(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                     {QStringLiteral("id"), 4},
                     {QStringLiteral("method"), QStringLiteral("tools/call")},
                     {QStringLiteral("params"),
                      QJsonObject{{QStringLiteral("name"), QStringLiteral("preview_screenshot")},
                                  {QStringLiteral("arguments"),
                                   QJsonObject{{QStringLiteral("image"), true}}}}}});
    const QJsonObject imageCalled = readLine();
    const QJsonObject imageResult = imageCalled.value(QStringLiteral("result")).toObject();
    QCOMPARE(imageResult.value(QStringLiteral("isError")).toBool(true), false);
    const QJsonArray imageContent = imageResult.value(QStringLiteral("content")).toArray();
    QCOMPARE(imageContent.size(), 2);
    QCOMPARE(imageContent.at(0).toObject().value(QStringLiteral("type")).toString(),
             QStringLiteral("text"));
    QCOMPARE(imageContent.at(0).toObject().value(QStringLiteral("text")).toString(),
             QStringLiteral("captured"));
    const QJsonObject imageBlock = imageContent.at(1).toObject();
    QCOMPARE(imageBlock.value(QStringLiteral("type")).toString(), QStringLiteral("image"));
    QCOMPARE(imageBlock.value(QStringLiteral("mimeType")).toString(), QStringLiteral("image/png"));
    QCOMPARE(QByteArray::fromBase64(imageBlock.value(QStringLiteral("data")).toString().toLatin1()),
             QByteArray::fromHex("89504e470d0a1a0a"));

    client.closeWriteChannel();
    QVERIFY(client.waitForFinished(5000));
  }

  void bridgeMcpCallsRequireApprovalAndRespectModes()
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
    QVERIFY(loop.bridge());
    QVERIFY(loop.bridge()->listening());
    const int port = loop.bridge()->port();

    QSignalSpy approvalSpy(&loop, &AgentLoop::approvalRequested);
    const auto startCall = [&](const QString &sessionId, const QString &name,
                               const QJsonObject &args) {
      auto *socket = new QTcpSocket(&loop);
      socket->connectToHost(QHostAddress::LocalHost, quint16(port));
      if (!socket->waitForConnected(3000)) return socket;
      socket->write(QJsonDocument(QJsonObject{
                                    {QStringLiteral("token"),
                                     loop.bridge()->tokenFor(sessionId)},
                                    {QStringLiteral("name"), name},
                                    {QStringLiteral("args"), args}})
                        .toJson(QJsonDocument::Compact)
                    + '\n');
      socket->flush();
      return socket;
    };
    const auto readReply = [](QTcpSocket *socket) {
      QElapsedTimer timer;
      timer.start();
      while (!socket->canReadLine() && timer.elapsed() < 8000) {
        QCoreApplication::processEvents();
        QTest::qWait(10);
      }
      QJsonObject reply;
      if (socket->canReadLine())
        reply = QJsonDocument::fromJson(socket->readLine()).object();
      socket->deleteLater();
      return reply;
    };

    const QJsonObject echoArgs{{QStringLiteral("text"), QStringLiteral("hi")}};

    // Default ask on the bridge path; Allow for this task is reused within
    // the same session only.
    const QString sid1 = store.create(QStringLiteral("Bridge A"), dir.path(),
                                      QStringLiteral("agent")).id;
    auto *call = startCall(sid1, QStringLiteral("mock__echo"), echoArgs);
    QTRY_VERIFY_WITH_TIMEOUT(approvalSpy.count() >= 1, 8000);
    const int idx1 = approvalSpy.count() - 1;
    QCOMPARE(approvalSpy.at(idx1).at(2).toString(), QStringLiteral("mcp"));
    QVERIFY(approvalSpy.at(idx1).at(3).toString().contains(QStringLiteral("mock__echo")));
    loop.answerApproval(approvalSpy.at(idx1).at(1).toString(),
                        AgentLoop::ApprovalDecision::AllowSession);
    QJsonObject reply = readReply(call);
    QCOMPARE(reply.value(QStringLiteral("text")).toString(), QStringLiteral("pong"));
    QVERIFY(reply.value(QStringLiteral("error")).toString().isEmpty());

    call = startCall(sid1, QStringLiteral("mock__echo"), echoArgs);
    reply = readReply(call);
    QCOMPARE(reply.value(QStringLiteral("text")).toString(), QStringLiteral("pong"));
    QCOMPARE(approvalSpy.count(), idx1 + 1);

    // A different session asks again; Always allow persists to settings.
    const QString sid2 = store.create(QStringLiteral("Bridge B"), dir.path(),
                                      QStringLiteral("agent")).id;
    call = startCall(sid2, QStringLiteral("mock__echo"), echoArgs);
    QTRY_VERIFY_WITH_TIMEOUT(approvalSpy.count() >= idx1 + 2, 8000);
    const int idx2 = approvalSpy.count() - 1;
    loop.answerApproval(approvalSpy.at(idx2).at(1).toString(),
                        AgentLoop::ApprovalDecision::AlwaysAllow);
    reply = readReply(call);
    QCOMPARE(reply.value(QStringLiteral("text")).toString(), QStringLiteral("pong"));
    QVERIFY(settings.mcpAlwaysAllow.contains(QStringLiteral("mock__echo")));

    call = startCall(sid2, QStringLiteral("mock__echo"), echoArgs);
    reply = readReply(call);
    QCOMPARE(reply.value(QStringLiteral("text")).toString(), QStringLiteral("pong"));
    QCOMPARE(approvalSpy.count(), idx2 + 1);

    // Sensitive MCP tools always ask: Deny blocks, and Allow once executes
    // without recording a reusable grant.
    const QString sid3 = store.create(QStringLiteral("Bridge S"), dir.path(),
                                      QStringLiteral("agent")).id;
    const QJsonObject imageArgs{{QStringLiteral("prompt"), QStringLiteral("cat")}};
    call = startCall(sid3, QStringLiteral("mock__generate_image"), imageArgs);
    QTRY_VERIFY_WITH_TIMEOUT(approvalSpy.count() >= idx2 + 2, 8000);
    const int idx3 = approvalSpy.count() - 1;
    QCOMPARE(approvalSpy.at(idx3).at(2).toString(), QStringLiteral("mcp-sensitive"));
    loop.answerApproval(approvalSpy.at(idx3).at(1).toString(),
                        AgentLoop::ApprovalDecision::Deny);
    reply = readReply(call);
    QVERIFY(reply.value(QStringLiteral("error")).toString().contains(QStringLiteral("denied")));

    call = startCall(sid3, QStringLiteral("mock__generate_image"), imageArgs);
    QTRY_VERIFY_WITH_TIMEOUT(approvalSpy.count() >= idx3 + 2, 8000);
    int idx4 = approvalSpy.count() - 1;
    QCOMPARE(approvalSpy.at(idx4).at(2).toString(), QStringLiteral("mcp-sensitive"));
    loop.answerApproval(approvalSpy.at(idx4).at(1).toString(),
                        AgentLoop::ApprovalDecision::AllowOnce);
    reply = readReply(call);
    QCOMPARE(reply.value(QStringLiteral("text")).toString(), QStringLiteral("generated"));

    // Ask/plan block state-changing MCP tools without prompting; read-only
    // tools remain callable (still through the approval gate).
    for (const QString &mode : {QStringLiteral("ask"), QStringLiteral("plan")}) {
      const QString sid = store.create(mode, dir.path(), mode).id;
      call = startCall(sid, QStringLiteral("mock__echo"), echoArgs);
      reply = readReply(call);
      QVERIFY2(reply.value(QStringLiteral("error")).toString()
                   .contains(mode == QStringLiteral("plan")
                                 ? QStringLiteral("Plan mode is read-only")
                                 : QStringLiteral("Ask mode is read-only")),
               qPrintable(reply.value(QStringLiteral("error")).toString()));
      QCOMPARE(approvalSpy.count(), idx4 + 1);

      call = startCall(sid, QStringLiteral("mock__read_data"), QJsonObject{});
      QTRY_VERIFY_WITH_TIMEOUT(approvalSpy.count() >= idx4 + 2, 8000);
      const int idxRead = approvalSpy.count() - 1;
      QCOMPARE(approvalSpy.at(idxRead).at(2).toString(), QStringLiteral("mcp"));
      loop.answerApproval(approvalSpy.at(idxRead).at(1).toString(),
                          AgentLoop::ApprovalDecision::AllowOnce);
      reply = readReply(call);
      QCOMPARE(reply.value(QStringLiteral("text")).toString(), QStringLiteral("read-ok"));
      // Advance the baseline for the next loop iteration.
      idx4 = idxRead;
    }
  }

  void bridgeSeesLiveServerAdditionsAndAsksApproval()
  {
    const QString script = QFINDTESTDATA("fixtures/mcp-mock-safety.sh");
    QVERIFY2(!script.isEmpty(), "safety mock MCP server not found");

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    settings.mcpAlwaysAllow.clear();

    McpManager manager(QJsonObject{});
    manager.start();
    AgentLoop loop(&store, &settings);
    loop.setMcpManager(&manager);
    QVERIFY(loop.bridge());
    QVERIFY(loop.bridge()->listening());
    const int port = loop.bridge()->port();

    const QString sid = store.create(QStringLiteral("Bridge Live"), dir.path(),
                                     QStringLiteral("agent")).id;
    const auto callEcho = [&]() {
      auto *socket = new QTcpSocket(&loop);
      socket->connectToHost(QHostAddress::LocalHost, quint16(port));
      if (!socket->waitForConnected(3000)) {
        socket->deleteLater();
        return QJsonObject();
      }
      socket->write(QJsonDocument(QJsonObject{
                                    {QStringLiteral("token"), loop.bridge()->tokenFor(sid)},
                                    {QStringLiteral("name"), QStringLiteral("mock__echo")},
                                    {QStringLiteral("args"),
                                     QJsonObject{{QStringLiteral("text"),
                                                  QStringLiteral("live")}}}})
                        .toJson(QJsonDocument::Compact)
                    + '\n');
      socket->flush();
      QElapsedTimer timer;
      timer.start();
      while (!socket->canReadLine() && timer.elapsed() < 8000) {
        QCoreApplication::processEvents();
        QTest::qWait(10);
      }
      QJsonObject reply;
      if (socket->canReadLine())
        reply = QJsonDocument::fromJson(socket->readLine()).object();
      socket->deleteLater();
      return reply;
    };

    // Before the server is added the tool is unknown to the bridge.
    const QJsonObject missing = callEcho();
    QVERIFY(!missing.value(QStringLiteral("error")).toString().isEmpty());

    QJsonObject servers;
    servers[QStringLiteral("mock")] = QJsonObject{{QStringLiteral("command"), script}};
    manager.setServers(servers);
    QTRY_VERIFY_WITH_TIMEOUT(manager.knows(QStringLiteral("mock__echo")), 8000);

    QSignalSpy approvalSpy(&loop, &AgentLoop::approvalRequested);
    auto *socket = new QTcpSocket(&loop);
    socket->connectToHost(QHostAddress::LocalHost, quint16(port));
    QVERIFY(socket->waitForConnected(3000));
    socket->write(QJsonDocument(QJsonObject{
                                  {QStringLiteral("token"), loop.bridge()->tokenFor(sid)},
                                  {QStringLiteral("name"), QStringLiteral("mock__echo")},
                                  {QStringLiteral("args"),
                                   QJsonObject{{QStringLiteral("text"),
                                                QStringLiteral("live")}}}})
                      .toJson(QJsonDocument::Compact)
                  + '\n');
    socket->flush();
    QTRY_VERIFY_WITH_TIMEOUT(approvalSpy.count() >= 1, 8000);
    const int idx = approvalSpy.count() - 1;
    QCOMPARE(approvalSpy.at(idx).at(2).toString(), QStringLiteral("mcp"));
    QVERIFY(approvalSpy.at(idx).at(3).toString().contains(QStringLiteral("mock__echo")));
    loop.answerApproval(approvalSpy.at(idx).at(1).toString(),
                        AgentLoop::ApprovalDecision::AllowOnce);
    QElapsedTimer timer;
    timer.start();
    while (!socket->canReadLine() && timer.elapsed() < 8000) {
      QCoreApplication::processEvents();
      QTest::qWait(10);
    }
    QVERIFY(socket->canReadLine());
    const QJsonObject reply = QJsonDocument::fromJson(socket->readLine()).object();
    QCOMPARE(reply.value(QStringLiteral("text")).toString(), QStringLiteral("pong"));
    QVERIFY(reply.value(QStringLiteral("error")).toString().isEmpty());
    socket->deleteLater();
    manager.stop();
  }

  void bridgeDynamicToolsAndMetaTools()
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
    QVERIFY(loop.bridge());
    QVERIFY(loop.bridge()->listening());
    const QString binary = QCoreApplication::applicationDirPath() + QStringLiteral("/lazycoder");
    QVERIFY2(QFileInfo::exists(binary), qPrintable(binary));

    const QString agentSid = store.create(QStringLiteral("Bridge MCP"), dir.path(),
                                          QStringLiteral("agent")).id;
    const auto spawnClient = [&](int port, const QString &token) {
      auto *client = new QProcess(&loop);
      client->setProgram(binary);
      client->setArguments({QStringLiteral("--mcp-bridge")});
      QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
      env.insert(QStringLiteral("LAZYCODER_MCP_PORT"), QString::number(port));
      env.insert(QStringLiteral("LAZYCODER_MCP_TOKEN"), token);
      client->setProcessEnvironment(env);
      client->start();
      client->waitForStarted(5000);
      return client;
    };
    const auto rpc = [&](QProcess *client, int id, const QString &method,
                         const QJsonObject &params = QJsonObject{}) {
      client->write(QJsonDocument(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                                               {QStringLiteral("id"), id},
                                               {QStringLiteral("method"), method},
                                               {QStringLiteral("params"), params}})
                        .toJson(QJsonDocument::Compact)
                    + '\n');
      QElapsedTimer timer;
      timer.start();
      while (!client->canReadLine() && timer.elapsed() < 10000) {
        QCoreApplication::processEvents();
        QTest::qWait(10);
      }
      if (!client->canReadLine()) return QJsonObject();
      return QJsonDocument::fromJson(client->readLine()).object();
    };
    const auto toolNames = [](const QJsonObject &reply) {
      QStringList names;
      const QJsonArray tools = reply.value(QStringLiteral("result")).toObject()
                                   .value(QStringLiteral("tools")).toArray();
      for (const QJsonValue &value : tools)
        names << value.toObject().value(QStringLiteral("name")).toString();
      return names;
    };

    QProcess *client = spawnClient(loop.bridge()->port(),
                                   loop.bridge()->tokenFor(agentSid));
    QVERIFY(client->waitForStarted(5000));
    QCOMPARE(rpc(client, 1, QStringLiteral("initialize")).value(QStringLiteral("id")).toInt(), 1);

    // All MCP tools are appended when the catalog is below the search threshold.
    const QJsonObject allListed = rpc(client, 2, QStringLiteral("tools/list"));
    const QStringList allNames = toolNames(allListed);
    QVERIFY(allNames.contains(QStringLiteral("read_file")));
    QVERIFY(allNames.contains(QStringLiteral("mock__echo")));
    QVERIFY(allNames.contains(QStringLiteral("mock__read_data")));
    QVERIFY(!allNames.contains(QStringLiteral("mcp_call_tool")));

    // Above the threshold, only the two meta-tools are exposed to the engine.
    manager.setToolSearchThreshold(2);
    QVERIFY(manager.toolSearchActive());
    const QJsonObject metaListed = rpc(client, 3, QStringLiteral("tools/list"));
    const QStringList metaNames = toolNames(metaListed);
    QVERIFY(metaNames.contains(QStringLiteral("read_file")));
    QVERIFY(metaNames.contains(QStringLiteral("mcp_search_tools")));
    QVERIFY(metaNames.contains(QStringLiteral("mcp_call_tool")));
    QVERIFY(!metaNames.contains(QStringLiteral("mock__echo")));

    QSignalSpy approvalSpy(&loop, &AgentLoop::approvalRequested);

    // mcp_search_tools runs locally with no approval.
    const QJsonObject searchReply = rpc(
        client, 4, QStringLiteral("tools/call"),
        QJsonObject{{QStringLiteral("name"), QStringLiteral("mcp_search_tools")},
                    {QStringLiteral("arguments"),
                     QJsonObject{{QStringLiteral("query"), QStringLiteral("echo")}}}});
    const QJsonObject searchResult = searchReply.value(QStringLiteral("result")).toObject();
    QCOMPARE(searchResult.value(QStringLiteral("isError")).toBool(true), false);
    const QString searchText = searchResult.value(QStringLiteral("content")).toArray()
                                   .first().toObject().value(QStringLiteral("text")).toString();
    QVERIFY2(searchText.contains(QStringLiteral("mock__echo")), qPrintable(searchText));
    QCOMPARE(approvalSpy.count(), 0);

    // mcp_call_tool resolves the target and goes through the same approval gate,
    // reporting the underlying MCP tool name.
    client->write(QJsonDocument(QJsonObject{
                      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                      {QStringLiteral("id"), 5},
                      {QStringLiteral("method"), QStringLiteral("tools/call")},
                      {QStringLiteral("params"),
                       QJsonObject{{QStringLiteral("name"), QStringLiteral("mcp_call_tool")},
                                   {QStringLiteral("arguments"),
                                    QJsonObject{{QStringLiteral("name"),
                                                 QStringLiteral("mock__read_data")}}}}}})
                      .toJson(QJsonDocument::Compact)
                  + '\n');
    QTRY_VERIFY_WITH_TIMEOUT(approvalSpy.count() >= 1, 8000);
    const int idx1 = approvalSpy.count() - 1;
    QCOMPARE(approvalSpy.at(idx1).at(2).toString(), QStringLiteral("mcp"));
    QVERIFY(approvalSpy.at(idx1).at(3).toString().contains(QStringLiteral("mock__read_data")));
    loop.answerApproval(approvalSpy.at(idx1).at(1).toString(),
                        AgentLoop::ApprovalDecision::AllowOnce);
    QElapsedTimer timer;
    timer.start();
    while (!client->canReadLine() && timer.elapsed() < 8000) {
      QCoreApplication::processEvents();
      QTest::qWait(10);
    }
    QVERIFY(client->canReadLine());
    const QJsonObject callReply = QJsonDocument::fromJson(client->readLine()).object();
    const QJsonObject callResult = callReply.value(QStringLiteral("result")).toObject();
    QCOMPARE(callResult.value(QStringLiteral("isError")).toBool(true), false);
    QCOMPARE(callResult.value(QStringLiteral("content")).toArray().first().toObject()
                 .value(QStringLiteral("text")).toString(),
             QStringLiteral("read-ok"));

    // Ask/plan sessions block state-changing tools invoked through mcp_call_tool
    // without prompting.
    const int approvalsAfterRead = approvalSpy.count();
    for (const QString &mode : {QStringLiteral("ask"), QStringLiteral("plan")}) {
      const QString sid = store.create(mode, dir.path(), mode).id;
      QProcess *modeClient = spawnClient(loop.bridge()->port(),
                                         loop.bridge()->tokenFor(sid));
      QVERIFY(modeClient->waitForStarted(5000));
      rpc(modeClient, 1, QStringLiteral("initialize"));
      const QJsonObject blocked = rpc(
          modeClient, 2, QStringLiteral("tools/call"),
          QJsonObject{{QStringLiteral("name"), QStringLiteral("mcp_call_tool")},
                      {QStringLiteral("arguments"),
                       QJsonObject{{QStringLiteral("name"), QStringLiteral("mock__echo")},
                                   {QStringLiteral("arguments"),
                                    QJsonObject{{QStringLiteral("text"), QStringLiteral("hi")}}}}}});
      const QJsonObject blockedResult = blocked.value(QStringLiteral("result")).toObject();
      QCOMPARE(blockedResult.value(QStringLiteral("isError")).toBool(), true);
      const QString blockedText = blockedResult.value(QStringLiteral("content")).toArray()
                                      .first().toObject().value(QStringLiteral("text")).toString();
      QVERIFY2(blockedText.contains(mode == QStringLiteral("ask")
                                        ? QStringLiteral("Ask mode is read-only")
                                        : QStringLiteral("Plan mode is read-only")),
               qPrintable(blockedText));
      QCOMPARE(approvalSpy.count(), approvalsAfterRead);
      modeClient->closeWriteChannel();
      modeClient->waitForFinished(5000);
    }
    client->closeWriteChannel();
    QVERIFY(client->waitForFinished(5000));

    // When the app is unreachable, tools/list falls back to the static tools.
    QTcpServer probe;
    QVERIFY(probe.listen(QHostAddress::LocalHost, 0));
    const int deadPort = probe.serverPort();
    probe.close();
    QProcess *offline = spawnClient(deadPort, QStringLiteral("stale-token"));
    QVERIFY(offline->waitForStarted(5000));
    QCOMPARE(rpc(offline, 1, QStringLiteral("initialize")).value(QStringLiteral("id")).toInt(), 1);
    const QJsonObject fallbackListed = rpc(offline, 2, QStringLiteral("tools/list"));
    const QStringList fallbackNames = toolNames(fallbackListed);
    QVERIFY(fallbackNames.contains(QStringLiteral("read_file")));
    QVERIFY(!fallbackNames.contains(QStringLiteral("mock__echo")));
    offline->closeWriteChannel();
    QVERIFY(offline->waitForFinished(5000));
  }
};

QTEST_MAIN(TestMcpBridge)
#include "test_mcpbridge.moc"
