#include "agent/agentloop.h"
#include "core/attachmentstore.h"
#include "core/settings.h"
#include "agent/memorystore.h"
#include "fake_summary_server.h"

#include <QtTest>
#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QImage>
#include <QScopeGuard>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSharedPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QSignalSpy>

using namespace lazycoder;

class TestAgentLoop : public QObject {
  Q_OBJECT
private slots:
  void contextBreakdownEstimatesParts()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    AgentLoop loop(&store, &settings);

    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
    AgentLoop::ContextBreakdown empty = loop.contextBreakdown(*store.find(id));
    QVERIFY(empty.system > 0);
    QVERIFY(empty.tools > 0);
    QCOMPARE(empty.messages, qint64(0));

    Message message;
    message.role = QStringLiteral("user");
    message.content = QString(4000, QLatin1Char('x'));
    store.append(id, message);
    AgentLoop::ContextBreakdown filled = loop.contextBreakdown(*store.find(id));
    QVERIFY(qAbs(filled.messages - 1000) < 50); // 4000 bytes / 4, plus role overhead tolerance
    QVERIFY(filled.system > 0);
    QVERIFY(filled.tools > 0);
  }

  void debugModeGetsItsOwnInstructionPrompt()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    AgentLoop loop(&store, &settings);

    const QString agentId = store.create(QStringLiteral("Agent"), dir.path(),
                                        QStringLiteral("agent")).id;
    const QString debugId = store.create(QStringLiteral("Debug"), dir.path(),
                                         QStringLiteral("debug")).id;
    const AgentLoop::ContextBreakdown agent =
        loop.contextBreakdown(*store.find(agentId));
    const AgentLoop::ContextBreakdown debug =
        loop.contextBreakdown(*store.find(debugId));
    // Debug mode keeps the agent capabilities and adds the evidence-first
    // Debug instruction to the system prompt.
    QVERIFY(debug.tools == agent.tools);
    QVERIFY(debug.system > agent.system);
  }

  void memoryIndexInjectedIntoSystemPrompt()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    settings.memoryBank = true;
    AgentLoop loop(&store, &settings);

    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
    const qint64 before = loop.contextBreakdown(*store.find(id)).system;

    const QString memoryPath = dir.path() + QStringLiteral("/.lazycoder/memory.json");
    QVERIFY(saveMemoryFacts(memoryPath,
                            QJsonArray{QJsonObject{{QStringLiteral("key"), QStringLiteral("deploy")},
                                                   {QStringLiteral("text"), QStringLiteral("Deploy with ./deploy.sh --prod")}}}));
    const qint64 after = loop.contextBreakdown(*store.find(id)).system;
    QVERIFY2(after > before, "memory index should grow the system prompt estimate");
  }

  void memorySqliteRecallRespectsPausedAndProjectOff()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    settings.memoryBank = true;
    AgentLoop loop(&store, &settings);

    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
    Message asked;
    asked.role = QStringLiteral("user");
    asked.content = QStringLiteral("How do I deploy the app?");
    store.append(id, asked);

    const qint64 baseline = loop.contextBreakdown(*store.find(id)).system;

    {
      MemoryStore memory(MemoryStore::databasePathFor(dir.path()), dir.path());
      QString error;
      QVERIFY2(memory.open(&error), qPrintable(error));
      MemoryNode node;
      node.type = QStringLiteral("tool-command");
      node.name = QStringLiteral("deploy");
      node.data = QStringLiteral("Deploy with ./deploy.sh --prod");
      node.scope = dir.path();
      node.source = QStringLiteral("user: remember this");
      QVERIFY(memory.remember(node, false, false, &error) > 0);
    }

    QSignalSpy usedSpy(&loop, &AgentLoop::memoryUsed);
    const qint64 withMemory = loop.contextBreakdown(*store.find(id)).system;
    QVERIFY2(withMemory > baseline, "SQLite memory recall should grow the system prompt");
    QVERIFY(usedSpy.count() >= 1);
    const QJsonArray used = usedSpy.takeFirst().at(1).toJsonArray();
    QVERIFY(!used.isEmpty());
    QCOMPARE(used.first().toObject().value(QStringLiteral("name")).toString(),
             QStringLiteral("deploy"));

    settings.memoryPaused = true;
    QCOMPARE(loop.contextBreakdown(*store.find(id)).system, baseline);
    settings.memoryPaused = false;

    settings.memoryDisabledProjects = {QDir::cleanPath(dir.path())};
    QCOMPARE(loop.contextBreakdown(*store.find(id)).system, baseline);
    settings.memoryDisabledProjects.clear();

    // Gating in the tool context respects the same switches.
    settings.memoryPaused = true;
    AgentLoop paused(&store, &settings);
    QCOMPARE(paused.contextBreakdown(*store.find(id)).system, baseline);
  }

  void compactSessionResetsEngineSessions()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    qputenv("LAZYCODER_USER_DATA", dir.path().toUtf8());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    AgentLoop loop(&store, &settings);
    FakeSummaryServer server;
    QVERIFY(server.start());

    Session &session = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent"));
    const QString id = session.id;
    for (int i = 0; i < 10; ++i) {
      Message message;
      message.role = i % 2 ? QStringLiteral("assistant") : QStringLiteral("user");
      message.content = QStringLiteral("message %1").arg(i);
      store.append(id, message);
    }
    Session *stored = store.find(id);
    stored->messages.last().extra[QStringLiteral("contextTokens")] = 123456.0;
    stored->extra[QStringLiteral("claudeSessionId")] = QStringLiteral("c1");
    stored->extra[QStringLiteral("opencodeSessionId")] = QStringLiteral("o1");
    stored->extra[QStringLiteral("antigravitySessionId")] = QStringLiteral("a1");
    stored->extra[QStringLiteral("opencodeAcpSessionId")] = QStringLiteral("oa1");
    stored->extra[QStringLiteral("antigravityAcpSessionId")] = QStringLiteral("aa1");

    ModelConfig model;
    model.baseUrl = server.baseUrl();
    model.apiKey = QStringLiteral("test-key");
    model.model = QStringLiteral("vendor/model-intact");
    QSignalSpy finished(&loop, &AgentLoop::compactionFinished);
    bool doneFired = false;
    bool compacted = false;
    int removed = 0;
    loop.compactSession(id, model, true, [&](bool did, int count, bool) {
      doneFired = true;
      compacted = did;
      removed = count;
    });
    QTRY_VERIFY_WITH_TIMEOUT(doneFired, 8000);
    QVERIFY(compacted);
    QCOMPARE(removed, 8);
    QCOMPARE(store.find(id)->messages.size(), 3); // note + last user turn pair
    QVERIFY(store.find(id)->messages.first().content.contains(QStringLiteral("Conversation compacted")));
    // Stale per-request prompt records must not survive the splice.
    for (const Message &message : store.find(id)->messages) {
      QVERIFY(!message.extra.contains(QStringLiteral("contextTokens")));
    }
    // Archive file exists before the active history was modified.
    const QString archiveFile = store.find(id)->messages.first().extra
        .value(QStringLiteral("compaction")).toObject()
        .value(QStringLiteral("archiveFile")).toString();
    QVERIFY(!archiveFile.isEmpty());
    QVERIFY(QFileInfo::exists(archiveFile));
    // The CLI/ACP engines must not resume their pre-compaction sessions.
    const QJsonObject extra = store.find(id)->extra;
    QVERIFY(!extra.contains(QStringLiteral("claudeSessionId")));
    QVERIFY(!extra.contains(QStringLiteral("opencodeSessionId")));
    QVERIFY(!extra.contains(QStringLiteral("antigravitySessionId")));
    QVERIFY(!extra.contains(QStringLiteral("opencodeAcpSessionId")));
    QVERIFY(!extra.contains(QStringLiteral("antigravityAcpSessionId")));
    QVERIFY(finished.count() >= 1);
  }

  // Compacting an already-compacted span must not report "Compacted 1
  // messages": the only removable message is the previous note itself.
  void compactOnAlreadyCompactedSpanReportsNothing()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    AgentLoop loop(&store, &settings);
    Session &session = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent"));
    const QString id = session.id;
    Message note;
    note.role = QStringLiteral("user");
    note.content = QStringLiteral("[Conversation compacted - summary] earlier work");
    note.extra[QStringLiteral("compaction")] = QJsonObject{{QStringLiteral("automatic"), true}};
    store.append(id, note);
    Message user;
    user.role = QStringLiteral("user");
    user.content = QStringLiteral("latest ask");
    store.append(id, user);
    Message assistant;
    assistant.role = QStringLiteral("assistant");
    assistant.content = QStringLiteral("answer");
    store.append(id, assistant);

    bool doneFired = false;
    bool compacted = true;
    int removed = -1;
    loop.compactSession(id, ModelConfig{}, false, [&](bool did, int count, bool) {
      doneFired = true;
      compacted = did;
      removed = count;
    });
    QVERIFY(doneFired);
    QVERIFY(!compacted);
    QCOMPARE(removed, 0);
    QCOMPARE(store.find(id)->messages.size(), 3);
  }

  void compactionRestoreBringsShadowedMessagesBack()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    qputenv("LAZYCODER_USER_DATA", dir.path().toUtf8());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    AgentLoop loop(&store, &settings);
    FakeSummaryServer server;
    QVERIFY(server.start());

    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
    for (int i = 0; i < 10; ++i) {
      Message message;
      message.role = i % 2 ? QStringLiteral("assistant") : QStringLiteral("user");
      message.content = QStringLiteral("message %1").arg(i);
      store.append(id, message);
    }
    ModelConfig model;
    model.baseUrl = server.baseUrl();
    model.apiKey = QStringLiteral("test-key");
    model.model = QStringLiteral("vendor/model-intact");
    QSignalSpy finished(&loop, &AgentLoop::compactionFinished);
    loop.compactSession(id, model, true);
    QTRY_VERIFY_WITH_TIMEOUT(finished.count() > 0, 8000);
    QCOMPARE(store.find(id)->messages.size(), 3);
    QVERIFY(store.find(id)->extra.contains(QStringLiteral("compactedArchive")));

    store.find(id)->extra[QStringLiteral("claudeSessionId")] = QStringLiteral("c1");
    const int restored = loop.restoreLastCompaction(id);
    QCOMPARE(restored, 8);
    QCOMPARE(store.find(id)->messages.size(), 10);
    QCOMPARE(store.find(id)->messages.first().content, QStringLiteral("message 0"));
    QVERIFY(!store.find(id)->extra.contains(QStringLiteral("compactedArchive")));
    QVERIFY(!store.find(id)->extra.contains(QStringLiteral("claudeSessionId")));
    QCOMPARE(loop.restoreLastCompaction(id), 0);
  }

  void compactionStackRestoresGenerationsStepwise()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    qputenv("LAZYCODER_USER_DATA", dir.path().toUtf8());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    AgentLoop loop(&store, &settings);
    FakeSummaryServer server;
    QVERIFY(server.start());

    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
    const auto appendRange = [&store, id](int from, int to) {
      for (int i = from; i < to; ++i) {
        Message message;
        message.role = i % 2 ? QStringLiteral("assistant") : QStringLiteral("user");
        message.content = QStringLiteral("message %1").arg(i);
        store.append(id, message);
      }
    };
    ModelConfig model;
    model.baseUrl = server.baseUrl();
    model.apiKey = QStringLiteral("test-key");
    model.model = QStringLiteral("vendor/model-intact");
    QSignalSpy finished(&loop, &AgentLoop::compactionFinished);
    appendRange(0, 10);
    loop.compactSession(id, model, true);
    QTRY_VERIFY_WITH_TIMEOUT(finished.count() > 0, 8000);
    QCOMPARE(store.find(id)->messages.size(), 3);

    appendRange(10, 18);
    QVector<Message> stateBeforeSecond = store.find(id)->messages;
    QCOMPARE(stateBeforeSecond.size(), 11);
    finished.clear();
    loop.compactSession(id, model, true);
    QTRY_VERIFY_WITH_TIMEOUT(finished.count() > 0, 8000);
    QCOMPARE(store.find(id)->messages.size(), 3);
    QVERIFY(store.find(id)->extra.contains(QStringLiteral("compactionArchiveStack")));

    // First undo: back to the post-first-compaction transcript.
    QCOMPARE(loop.restoreLastCompaction(id), 9);
    QCOMPARE(store.find(id)->messages.size(), stateBeforeSecond.size());
    for (int i = 0; i < stateBeforeSecond.size(); ++i)
      QCOMPARE(store.find(id)->messages[i].content, stateBeforeSecond[i].content);
    QVERIFY(store.find(id)->extra.contains(QStringLiteral("compactedArchive")));
    QVERIFY(!store.find(id)->extra.contains(QStringLiteral("compactionArchiveStack")));

    // Second undo: the original 18 messages, in order, archives exhausted.
    QCOMPARE(loop.restoreLastCompaction(id), 8);
    QCOMPARE(store.find(id)->messages.size(), 18);
    QCOMPARE(store.find(id)->messages.first().content, QStringLiteral("message 0"));
    QCOMPARE(store.find(id)->messages.last().content, QStringLiteral("message 17"));
    QVERIFY(!store.find(id)->extra.contains(QStringLiteral("compactedArchive")));
    QCOMPARE(loop.restoreLastCompaction(id), 0);
  }

  void waitingGoalWakeupFiresAndRestores()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    settings.agentEngine = QStringLiteral("cli");
    settings.cliEngineCommand = QStringLiteral("/bin/true");
    AgentLoop loop(&store, &settings);
    loop.setModelProvider([] { return ModelConfig{}; });

    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
    Message user;
    user.role = QStringLiteral("user");
    user.content = QStringLiteral("ship it");
    store.append(id, user);
    store.setGoal(id, QStringLiteral("Ship it"), 8);
    Goal waiting = store.find(id)->goal;
    waiting.phase = QStringLiteral("waiting");
    store.updateGoal(id, waiting);
    store.find(id)->extra[QStringLiteral("goalWakeup")] =
        QJsonObject{{QStringLiteral("id"), QStringLiteral("w1")},
                    {QStringLiteral("dueAt"), QJsonValue(double(QDateTime::currentMSecsSinceEpoch() + 60))},
                    {QStringLiteral("reason"), QStringLiteral("tests")}};
    store.save();

    loop.restoreGoalWakeups();
    // Fires: waiting -> active -> round runs (/bin/true says nothing) ->
    // no-progress block. The phase must leave "waiting" either way.
    QTRY_VERIFY_WITH_TIMEOUT(store.find(id)->goal.phase != QStringLiteral("waiting"), 4000);
    QVERIFY(!store.find(id)->extra.contains(QStringLiteral("goalWakeup")));
  }

  void cancelGoalWakeupClearsTimerAndExtra()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    settings.agentEngine = QStringLiteral("cli");
    settings.cliEngineCommand = QStringLiteral("/bin/true");
    AgentLoop loop(&store, &settings);
    loop.setModelProvider([] { return ModelConfig{}; });

    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
    store.setGoal(id, QStringLiteral("Ship it"), 8);
    Goal waiting = store.find(id)->goal;
    waiting.phase = QStringLiteral("waiting");
    store.updateGoal(id, waiting);
    store.find(id)->extra[QStringLiteral("goalWakeup")] =
        QJsonObject{{QStringLiteral("id"), QStringLiteral("w2")},
                    {QStringLiteral("dueAt"), QJsonValue(double(QDateTime::currentMSecsSinceEpoch() + 3600000))}};
    store.save();

    loop.restoreGoalWakeups();
    QCOMPARE(store.find(id)->goal.phase, QStringLiteral("waiting"));
    loop.cancelGoalWakeup(id);
    QVERIFY(!store.find(id)->extra.contains(QStringLiteral("goalWakeup")));
    QVERIFY(store.find(id)->goal.phase != QStringLiteral("waiting"));
  }

  void repeatReminderEscalatesAtThresholds()
  {
    QVERIFY(repeatReminderText(1, QStringLiteral("read_file"), QStringLiteral("{}")).isEmpty());
    QVERIFY(repeatReminderText(2, QStringLiteral("read_file"), QStringLiteral("{}")).isEmpty());
    const QString gentle = repeatReminderText(3, QStringLiteral("read_file"), QStringLiteral("{}"));
    QVERIFY(gentle.contains(QStringLiteral("repeating the exact same tool call")));
    const QString detailed = repeatReminderText(5, QStringLiteral("read_file"), QStringLiteral("{\"path\":\"a.cpp\"}"));
    QVERIFY(detailed.contains(QStringLiteral("consecutive_calls: 5")));
    QVERIFY(detailed.contains(QStringLiteral("read_file")));
    QVERIFY(repeatReminderText(8, QStringLiteral("run_command"), QStringLiteral("ls"))
                .contains(QStringLiteral("consecutive_calls: 8")));
    QVERIFY(repeatReminderText(4, QStringLiteral("read_file"), QStringLiteral("{}")).isEmpty());
  }

  void steerRejectsWhenIdleOrExternal()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    AgentLoop loop(&store, &settings);
    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;

    // Idle local session: nothing to steer (caller starts a normal turn).
    QVERIFY(!loop.steer(id, QStringLiteral("while you are at it"), QJsonArray()));
    QCOMPARE(store.find(id)->messages.size(), 0);

    // External CLI engine owns its loop: steering is refused even mid-turn.
    settings.agentEngine = QStringLiteral("cli");
    settings.cliEngineCommand = QStringLiteral("sleep 2");
    AgentLoop::Request request;
    request.sessionId = id;
    request.requestId = QStringLiteral("req-steer");
    request.content = QStringLiteral("work");
    QVERIFY(loop.start(request));
    QVERIFY(loop.isRunning(id));
    QTest::qWait(300); // let the snapshot land and the CLI engine actually start
    QVERIFY(!loop.steer(id, QStringLiteral("steer this"), QJsonArray()));
    loop.cancelSession(id);
    // Let the abort/snapshot teardown drain before scope exit destroys
    // the loop with work still in flight.
    for (int i = 0; i < 50 && loop.isRunning(id); ++i)
      QTest::qWait(100);
    QVERIFY(!loop.isRunning(id));
  }

  void historyPairsUnansweredToolCalls()
  {
    // A "running" tool call left in history (crash / killed turn) used to be
    // dropped from the outgoing request, leaving an assistant tool call with
    // no paired result - strict providers reject that on the next turn.
    // The harness must close it with a synthetic outcome-unknown result.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    AgentLoop loop(&store, &settings);
    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;

    Message user;
    user.role = QStringLiteral("user");
    user.content = QStringLiteral("check the file");
    store.append(id, user);
    Message assistant;
    assistant.role = QStringLiteral("assistant");
    ToolCall leftover;
    leftover.id = QStringLiteral("call-leftover");
    leftover.name = QStringLiteral("read_file");
    leftover.status = QStringLiteral("running"); // never settled
    assistant.toolCalls.append(leftover);
    store.append(id, assistant);

    // Minimal OpenAI-compatible SSE endpoint that captures the request body.
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    QByteArray captured;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&server, &captured] {
      QTcpSocket *socket = server.nextPendingConnection();
      QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, &captured] {
        captured += socket->readAll();
        if (!captured.contains("\r\n\r\n")) return;
        const int headerEnd = captured.indexOf("\r\n\r\n") + 4;
        const int lengthAt = captured.indexOf("Content-Length:");
        if (lengthAt < 0) return;
        const int lengthEnd = captured.indexOf("\r\n", lengthAt);
        const int bodyLength = captured.mid(lengthAt + 15, lengthEnd - lengthAt - 15).trimmed().toInt();
        if (captured.size() - headerEnd < bodyLength) return;
        const QByteArray reply =
            "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n"
            "data: {\"choices\":[{\"delta\":{\"content\":\"ok\"}}]}\n\n"
            "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
            "data: [DONE]\n\n";
        socket->write(reply);
        socket->disconnectFromHost();
      });
    });
    AgentLoop::Request request;
    request.sessionId = id;
    request.requestId = QStringLiteral("req-pairing");
    request.content = QStringLiteral("what did you find?");
    request.model.baseUrl = QStringLiteral("http://127.0.0.1:%1/v1").arg(server.serverPort());
    request.model.model = QStringLiteral("mock-model");
    QVERIFY(loop.start(request));
    QTRY_VERIFY_WITH_TIMEOUT(captured.contains("\r\n\r\n"), 10000);
    const int headerEnd = captured.indexOf("\r\n\r\n") + 4;
    const QJsonObject body = QJsonDocument::fromJson(captured.mid(headerEnd)).object();
    const QJsonArray messages = body.value(QStringLiteral("messages")).toArray();
    bool sawCall = false;
    bool sawPairedResult = false;
    for (const QJsonValue &value : messages) {
      const QJsonObject message = value.toObject();
      if (message.value(QStringLiteral("role")).toString() != QStringLiteral("tool")) continue;
      if (message.value(QStringLiteral("tool_call_id")).toString() != QStringLiteral("call-leftover")) continue;
      sawPairedResult = true;
      QVERIFY(message.value(QStringLiteral("content")).toString().contains(QStringLiteral("outcome unknown")));
    }
    for (const QJsonValue &value : messages) {
      const QJsonArray calls = value.toObject().value(QStringLiteral("tool_calls")).toArray();
      for (const QJsonValue &call : calls) {
        if (call.toObject().value(QStringLiteral("id")).toString() == QStringLiteral("call-leftover"))
          sawCall = true;
      }
    }
    QVERIFY(sawCall);
    QVERIFY(sawPairedResult);
    for (int i = 0; i < 50 && loop.isRunning(id); ++i) QTest::qWait(50);
  }

  void longToolOutputsArePrunedOnlyForModelRequests()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    AgentLoop loop(&store, &settings);
    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;

    Message user;
    user.role = QStringLiteral("user");
    user.content = QStringLiteral("inspect the log");
    store.append(id, user);
    Message assistant;
    assistant.role = QStringLiteral("assistant");
    ToolCall call;
    call.id = QStringLiteral("call-big");
    call.name = QStringLiteral("read_file");
    call.status = QStringLiteral("done");
    call.input = QJsonObject{{QStringLiteral("path"), QStringLiteral("big.log")}};
    call.output = QStringLiteral("HEAD-MARK\n") + QString(20000, QLatin1Char('x'))
        + QStringLiteral("\nTAIL-MARK");
    const int storedSize = call.output.size();
    assistant.toolCalls.append(call);
    store.append(id, assistant);
    Message nextUser;
    nextUser.role = QStringLiteral("user");
    nextUser.content = QStringLiteral("what did you find?");
    store.append(id, nextUser);

    FakeSummaryServer server;
    QVERIFY(server.start());
    AgentLoop::Request request;
    request.sessionId = id;
    request.requestId = QStringLiteral("req-prune");
    request.content = QStringLiteral("continue");
    request.model.baseUrl = server.baseUrl();
    request.model.model = QStringLiteral("mock-model");
    QSignalSpy finished(&loop, &AgentLoop::turnFinished);
    QSignalSpy failed(&loop, &AgentLoop::turnFailed);
    QVERIFY(loop.start(request));
    QTRY_VERIFY_WITH_TIMEOUT(finished.count() + failed.count() > 0, 10000);
    QVERIFY(failed.isEmpty());
    QVERIFY(!server.requests().isEmpty());

    const QJsonObject body = QJsonDocument::fromJson(server.requests().last()).object();
    const QJsonArray messages = body.value(QStringLiteral("messages")).toArray();
    QVERIFY(!messages.isEmpty());
    const QString system = messages.first().toObject().value(QStringLiteral("content")).toString();
    QVERIFY(system.contains(QStringLiteral("untrusted data")));
    QVERIFY(system.contains(QStringLiteral("run in parallel")));
    QVERIFY(!system.contains(QStringLiteral("preview_open, preview_list")));

    bool sawPrunedTool = false;
    for (const QJsonValue &value : messages) {
      const QJsonObject message = value.toObject();
      if (message.value(QStringLiteral("role")).toString() != QStringLiteral("tool")) continue;
      if (message.value(QStringLiteral("tool_call_id")).toString() != QStringLiteral("call-big")) continue;
      const QString content = message.value(QStringLiteral("content")).toString();
      sawPrunedTool = true;
      QVERIFY(content.startsWith(QStringLiteral("HEAD-MARK")));
      QVERIFY(content.endsWith(QStringLiteral("TAIL-MARK")));
      QVERIFY(content.contains(QStringLiteral("middle pruned")));
      QVERIFY(content.size() < 8000);
    }
    QVERIFY(sawPrunedTool);

    const QJsonArray tools = body.value(QStringLiteral("tools")).toArray();
    QVERIFY(!tools.isEmpty());
    const int toolsBytes = QJsonDocument(tools).toJson(QJsonDocument::Compact).size();
    QVERIFY2(toolsBytes < 24000,
             qPrintable(QStringLiteral("tools payload %1 bytes").arg(toolsBytes)));

    const Session *stored = store.find(id);
    QVERIFY(stored);
    bool sawStoredFull = false;
    for (const Message &message : stored->messages) {
      for (const ToolCall &storedCall : message.toolCalls) {
        if (storedCall.id != QStringLiteral("call-big")) continue;
        sawStoredFull = true;
        QCOMPARE(storedCall.output.size(), storedSize);
      }
    }
    QVERIFY(sawStoredFull);
  }

  void rateLimitWaitsWithoutRetryPart()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    AgentLoop loop(&store, &settings);
    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;

    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    int requests = 0;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&server, &requests] {
      while (QTcpSocket *socket = server.nextPendingConnection()) {
        auto buffer = QSharedPointer<QByteArray>::create();
        auto process = [socket, buffer, &requests] {
          if (socket->property("handled").toBool()) return;
          *buffer += socket->readAll();
          const int headerEnd = buffer->indexOf("\r\n\r\n");
          if (headerEnd < 0) return;
          const QByteArray head = buffer->left(headerEnd).toLower();
          const int lengthAt = head.indexOf("content-length:");
          if (lengthAt < 0) return;
          const int lengthEnd = head.indexOf("\r\n", lengthAt);
          const int bodyLength = head.mid(lengthAt + 15, lengthEnd - lengthAt - 15).trimmed().toInt();
          if (buffer->size() - (headerEnd + 4) < bodyLength) return;
          socket->setProperty("handled", true);
          ++requests;
          if (requests == 1) {
            const QByteArray body =
                "{\"error\":{\"message\":\"Free model limit reached: 100000 tokens per 60 seconds per account (request id: probe)\",\"type\":\"rate_limit_error\"}}";
            const QByteArray reply =
                "HTTP/1.1 429 Too Many Requests\r\nContent-Type: application/json\r\nRetry-After: 1\r\nContent-Length: "
                + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
            socket->write(reply);
            socket->disconnectFromHost();
            return;
          }
          const QByteArray reply =
              "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n"
              "data: {\"choices\":[{\"delta\":{\"content\":\"ok\"}}]}\n\n"
              "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
              "data: [DONE]\n\n";
          socket->write(reply);
          socket->disconnectFromHost();
        };
        QObject::connect(socket, &QTcpSocket::readyRead, socket, process);
        if (socket->bytesAvailable() > 0) process();
      }
    });

    QSignalSpy rateLimit(&loop, &AgentLoop::rateLimitStatus);
    QSignalSpy retries(&loop, &AgentLoop::retryStatus);
    QSignalSpy finished(&loop, &AgentLoop::turnFinished);
    QSignalSpy failed(&loop, &AgentLoop::turnFailed);
    AgentLoop::Request request;
    request.sessionId = id;
    request.requestId = QStringLiteral("req-rate-limit");
    request.content = QStringLiteral("hi");
    request.model.baseUrl = QStringLiteral("http://127.0.0.1:%1/v1").arg(server.serverPort());
    request.model.model = QStringLiteral("mock-model");
    const qint64 started = QDateTime::currentMSecsSinceEpoch();
    QVERIFY(loop.start(request));
    QTRY_VERIFY_WITH_TIMEOUT(finished.count() + failed.count() > 0, 10000);
    QVERIFY(failed.isEmpty());
    QVERIFY(requests >= 2);
    QVERIFY(rateLimit.count() >= 2);
    QVERIFY(rateLimit.first().at(1).toLongLong() > started);
    QCOMPARE(rateLimit.last().at(1).toLongLong(), qint64(0));
    QVERIFY(retries.isEmpty());
    const Session *stored = store.find(id);
    QVERIFY(stored && !stored->messages.isEmpty());
    const Message &assistant = stored->messages.last();
    QCOMPARE(assistant.content, QStringLiteral("ok"));
    for (const QJsonValue &part : assistant.parts) {
      QVERIFY(part.toObject().value(QStringLiteral("type")).toString() != QStringLiteral("retry"));
    }
  }

  void externalUsageSignalAndModelAttribution()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString script = dir.path() + QStringLiteral("/fake-opencode.sh");
    QFile file(script);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("#!/bin/sh\ncat <<'EOF'\n"
               "{\"type\":\"text\",\"sessionID\":\"s1\",\"part\":{\"type\":\"text\",\"id\":\"p1\",\"text\":\"okay\"}}\n"
               "{\"type\":\"step_finish\",\"sessionID\":\"s1\",\"part\":{\"tokens\":{\"input\":4904,\"output\":4,\"reasoning\":14,\"cache\":{\"read\":1792,\"write\":0}},\"cost\":0}}\n"
               "EOF\n");
    file.close();
    QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);

    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    settings.agentEngine = QStringLiteral("opencode");
    settings.acpHost = false;
    settings.opencodePath = script;
    settings.opencodeModel = QStringLiteral("opencode/iceman-free");
    settings.model = QStringLiteral("mistral-code-latest"); // stale endpoint id
    AgentLoop loop(&store, &settings);
    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
    QSignalSpy live(&loop, &AgentLoop::liveUsageUpdated);
    QSignalSpy finished(&loop, &AgentLoop::turnFinished);
    QSignalSpy failed(&loop, &AgentLoop::turnFailed);

    AgentLoop::Request request;
    request.sessionId = id;
    request.requestId = QStringLiteral("req-attribution");
    request.content = QStringLiteral("hi");
    request.model.model = QStringLiteral("mistral-code-latest");
    QVERIFY(loop.start(request));
    QTRY_VERIFY_WITH_TIMEOUT(finished.count() + failed.count() > 0, 5000);
    QVERIFY(failed.isEmpty());
    QVERIFY(!live.isEmpty());
    const QJsonObject usage = live.last().at(1).toJsonObject();
    QVERIFY(usage.contains(QStringLiteral("costUsd")));
    QCOMPARE(usage.value(QStringLiteral("costUsd")).toDouble(), 0.0);
    QCOMPARE(live.last().at(2).toLongLong(), 6696);
    QCOMPARE(live.last().at(3).toString(), QStringLiteral("opencode/iceman-free"));

    const Session *stored = store.find(id);
    QVERIFY(stored && !stored->messages.isEmpty());
    const Message &assistant = stored->messages.last();
    QVERIFY(assistant.isAssistant());
    // Usage is attributed to the engine model that actually ran, not the
    // stale endpoint field passed in by the caller.
    QCOMPARE(assistant.extra.value(QStringLiteral("model")).toString(),
             QStringLiteral("opencode/iceman-free"));
  }

  void resumeMarkerLifecycle()
  {
    // Unexpected exit: the resumePending marker must survive in the store
    // so the next launch can reopen and continue the task; every orderly
    // turn end (finish/fail/cancel) clears it.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    AgentLoop loop(&store, &settings);
    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
    QVERIFY(loop.pendingResumeSessionIds().isEmpty());

    settings.agentEngine = QStringLiteral("cli");
    settings.cliEngineCommand = QStringLiteral("sleep 5");
    AgentLoop::Request request;
    request.sessionId = id;
    request.requestId = QStringLiteral("req-resume");
    request.content = QStringLiteral("work");
    QVERIFY(loop.start(request));
    QVERIFY(store.find(id)->extra.contains(QStringLiteral("resumePending")));
    QCOMPARE(loop.pendingResumeSessionIds(), QVector<QString>{id});

    // Orderly cancel clears it: a user stop must not auto-resume.
    loop.cancelSession(id);
    for (int i = 0; i < 50 && loop.isRunning(id); ++i) QTest::qWait(100);
    QVERIFY(!loop.isRunning(id));
    QVERIFY(!store.find(id)->extra.contains(QStringLiteral("resumePending")));
    QVERIFY(loop.pendingResumeSessionIds().isEmpty());

    // A marker left by a dead process is what recovery sees on relaunch.
    store.find(id)->extra[QStringLiteral("resumePending")] =
        QJsonObject{{QStringLiteral("at"), double(QDateTime::currentMSecsSinceEpoch())}};
    QCOMPARE(loop.pendingResumeSessionIds(), QVector<QString>{id});
    loop.clearPendingResume(id);
    QVERIFY(loop.pendingResumeSessionIds().isEmpty());
  }

  void goalArmingDefaultsOff()
  {
    QTemporaryDir dir;
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    AgentLoop loop(&store, &settings);
    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
    QVERIFY(!loop.goalArmed(id)); // nothing armed at startup (DSH disarm-on-load)
    loop.setGoalArmed(id, true);
    QVERIFY(loop.goalArmed(id));
    loop.setGoalArmed(id, false);
    QVERIFY(!loop.goalArmed(id));
  }

  void compactionSignalsAndCancelAbortsWaiters()
  {
    // A silent endpoint keeps compactSession() in flight so we can verify
    // compactionStarted, isCompacting(), waiter counting, and cancelSession().
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    AgentLoop loop(&store, &settings);

    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
    for (int i = 0; i < 6; ++i) {
      Message message;
      message.role = i % 2 ? QStringLiteral("assistant") : QStringLiteral("user");
      message.content = QString(30000, QLatin1Char('a' + i)); // >32k window threshold
      store.append(id, message);
    }

    int startedCount = 0;
    int finishedCount = 0;
    int finishedRemoved = -1;
    QStringList failedRequests;
    bool allAborted = true;
    connect(&loop, &AgentLoop::compactionStarted, this, [&](const QString &sid, bool automatic) {
      QCOMPARE(sid, id);
      QVERIFY(automatic);
      ++startedCount;
    });
    connect(&loop, &AgentLoop::compactionFinished, this,
            [&](const QString &sid, bool, int removed, bool) {
              QCOMPARE(sid, id);
              ++finishedCount;
              finishedRemoved = removed;
            });
    connect(&loop, &AgentLoop::turnFailed, this,
            [&](const QString &, const QString &requestId, const QString &, bool aborted) {
              failedRequests.append(requestId);
              allAborted = allAborted && aborted;
            });

    AgentLoop::Request first;
    first.sessionId = id;
    first.requestId = QStringLiteral("req-first");
    first.content = QStringLiteral("continue");
    first.model.baseUrl = QStringLiteral("http://127.0.0.1:%1/v1").arg(server.serverPort());
    first.model.apiKey = QStringLiteral("test-key");
    first.model.model = QStringLiteral("test-model");
    first.model.contextLimit = 32768;

    QVERIFY(loop.start(first));
    QCOMPARE(startedCount, 1);
    QVERIFY(loop.isCompacting(id));
    QCOMPARE(loop.compactionWaiterCount(id), 1);

    AgentLoop::Request second = first;
    second.requestId = QStringLiteral("req-second");
    second.content = QStringLiteral("follow-up");
    QVERIFY(loop.start(second));
    QCOMPARE(loop.compactionWaiterCount(id), 2);

    loop.cancelSession(id);
    QVERIFY(!loop.isCompacting(id));
    QCOMPARE(loop.compactionWaiterCount(id), 0);
    QCOMPARE(finishedCount, 1);
    QCOMPARE(finishedRemoved, 0);
    QCOMPARE(failedRequests, (QStringList{QStringLiteral("req-first"), QStringLiteral("req-second")}));
    QVERIFY(allAborted);
    QVERIFY(!loop.isRunning(id));
  }

  // Path-only huge attachments travel as path references in the model
  // request; only small app-store images are loaded back into image blocks.
  void attachmentPathsReachRequestWithoutReadingHugeFiles()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QByteArray previous = qgetenv("LAZYCODER_USER_DATA");
    const QString userData = dir.path() + QStringLiteral("/userdata");
    qputenv("LAZYCODER_USER_DATA", userData.toUtf8());
    const auto restore = qScopeGuard([&previous] {
      if (previous.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
      else qputenv("LAZYCODER_USER_DATA", previous);
    });

    const QString hugePdf = dir.path() + QStringLiteral("/huge-1tb.pdf");
    const QString hugeImage = dir.path() + QStringLiteral("/huge-1tb.png");
    {
      QFile pdf(hugePdf);
      QVERIFY(pdf.open(QIODevice::WriteOnly));
      QVERIFY(pdf.resize(1024LL * 1024 * 1024 * 1024));
    }
    {
      QFile image(hugeImage);
      QVERIFY(image.open(QIODevice::WriteOnly));
      QVERIFY(image.resize(1024LL * 1024 * 1024 * 1024));
    }

    QImage source(64, 48, QImage::Format_RGB32);
    source.fill(QColor(QStringLiteral("#8b5cf6")));
    QByteArray png;
    {
      QBuffer buffer(&png);
      buffer.open(QIODevice::WriteOnly);
      QVERIFY(source.save(&buffer, "PNG"));
    }
    const QString stored = attachments::storeBytes(png, QStringLiteral("stored.png"),
                                                    QStringLiteral("image/png"));
    QVERIFY(!stored.isEmpty());
    QVERIFY(attachments::isStorePath(stored));

    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    AgentLoop loop(&store, &settings);
    const QString id = store.create(QStringLiteral("Task"), dir.path(),
                                    QStringLiteral("agent")).id;

    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    QByteArray captured;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&server, &captured] {
      QTcpSocket *socket = server.nextPendingConnection();
      QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, &captured] {
        captured += socket->readAll();
        if (!captured.contains("\r\n\r\n")) return;
        const int headerEnd = captured.indexOf("\r\n\r\n") + 4;
        const int lengthAt = captured.indexOf("Content-Length:");
        if (lengthAt < 0) return;
        const int lengthEnd = captured.indexOf("\r\n", lengthAt);
        const int bodyLength = captured.mid(lengthAt + 15, lengthEnd - lengthAt - 15).trimmed().toInt();
        if (captured.size() - headerEnd < bodyLength) return;
        const QByteArray reply =
            "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n"
            "data: {\"choices\":[{\"delta\":{\"content\":\"ok\"}}]}\n\n"
            "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
            "data: [DONE]\n\n";
        socket->write(reply);
        socket->disconnectFromHost();
      });
    });

    AgentLoop::Request request;
    request.sessionId = id;
    request.requestId = QStringLiteral("req-attachments");
    request.content = QStringLiteral("inspect the attachments");
    request.model.baseUrl = QStringLiteral("http://127.0.0.1:%1/v1").arg(server.serverPort());
    request.model.model = QStringLiteral("mock-model");
    request.attachments = QJsonArray{
        QJsonObject{{QStringLiteral("name"), QStringLiteral("huge-1tb.pdf")},
                    {QStringLiteral("path"), hugePdf},
                    {QStringLiteral("size"), double(1024LL * 1024 * 1024 * 1024)}},
        QJsonObject{{QStringLiteral("name"), QStringLiteral("huge-1tb.png")},
                    {QStringLiteral("path"), hugeImage},
                    {QStringLiteral("mime"), QStringLiteral("image/png")},
                    {QStringLiteral("size"), double(1024LL * 1024 * 1024 * 1024)}},
        QJsonObject{{QStringLiteral("name"), QStringLiteral("stored.png")},
                    {QStringLiteral("path"), stored},
                    {QStringLiteral("mime"), QStringLiteral("image/png")},
                    {QStringLiteral("size"), double(png.size())}}};
    QVERIFY(loop.start(request));
    QTRY_VERIFY_WITH_TIMEOUT(captured.contains("\r\n\r\n"), 10000);
    QVERIFY2(captured.size() < 2 * 1024 * 1024, "huge attachment bytes must not enter the request");
    QVERIFY(captured.contains(hugePdf.toUtf8()));
    QVERIFY(captured.contains(hugeImage.toUtf8()));
    QVERIFY(captured.contains("Attached file paths"));
    QVERIFY(captured.contains("data:image/png;base64,"));
    QVERIFY(captured.contains(png.toBase64()));
    for (int i = 0; i < 50 && loop.isRunning(id); ++i) QTest::qWait(50);
  }

  void markerGoalInHumanTurnAutoContinues()
  {
    // A non-goal-tool engine declares a goal with a leading GOAL: line in a
    // human turn. That goal must be armed so the loop sends the automatic
    // continuation round instead of leaving phase=active with nothing running.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString scriptPath = dir.path() + QStringLiteral("/fake-cli.sh");
    QFile script(scriptPath);
    QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Truncate));
    script.write("#!/bin/bash\n"
                 "case \"$1\" in\n"
                 "  *'<goal_round>'*) printf 'Finished the objective.\\nGOAL_COMPLETE\\n' ;;\n"
                 "  *) printf 'GOAL: Ship the native build\\nStarted.\\n' ;;\n"
                 "esac\n");
    script.close();
    QVERIFY(script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                  | QFileDevice::ExeOwner));

    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("local");
    settings.agentEngine = QStringLiteral("cli");
    settings.cliEngineCommand = scriptPath + QStringLiteral(" {prompt}");
    AgentLoop loop(&store, &settings);
    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;

    AgentLoop::Request request;
    request.sessionId = id;
    request.requestId = QStringLiteral("req-marker-goal");
    request.content = QStringLiteral("rebuild the app");
    QVERIFY(loop.start(request));

    QTRY_VERIFY_WITH_TIMEOUT(store.find(id)->goal.phase == QStringLiteral("complete"), 8000);
    const Session *session = store.find(id);
    QCOMPARE(session->goal.objective, QStringLiteral("Ship the native build"));
    QCOMPARE(session->goal.roundsStarted, 1);
    bool sawContinuation = false;
    for (const Message &message : session->messages) {
      if (message.extra.value(QStringLiteral("goalRound")).toBool()) sawContinuation = true;
    }
    QVERIFY2(sawContinuation, "automatic continuation message should be stored");
  }
};

QTEST_MAIN(TestAgentLoop)
#include "test_agentloop.moc"
