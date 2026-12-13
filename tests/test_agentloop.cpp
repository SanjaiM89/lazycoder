#include "agent/agentloop.h"
#include "core/settings.h"

#include <QtTest>
#include <QDateTime>
#include <QTemporaryDir>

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

  void memoryIndexInjectedIntoSystemPrompt()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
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

  void compactSessionResetsEngineSessions()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    AgentLoop loop(&store, &settings);

    Session &session = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent"));
    const QString id = session.id;
    for (int i = 0; i < 10; ++i) {
      Message message;
      message.role = i % 2 ? QStringLiteral("assistant") : QStringLiteral("user");
      message.content = QStringLiteral("message %1").arg(i);
      store.append(id, message);
    }
    Session *stored = store.find(id);
    stored->extra[QStringLiteral("claudeSessionId")] = QStringLiteral("c1");
    stored->extra[QStringLiteral("opencodeSessionId")] = QStringLiteral("o1");
    stored->extra[QStringLiteral("antigravitySessionId")] = QStringLiteral("a1");
    stored->extra[QStringLiteral("opencodeAcpSessionId")] = QStringLiteral("oa1");
    stored->extra[QStringLiteral("antigravityAcpSessionId")] = QStringLiteral("aa1");

    // No API key: compaction is extractive and completes synchronously.
    ModelConfig model;
    bool doneFired = false;
    bool compacted = false;
    int removed = 0;
    loop.compactSession(id, model, true, [&](bool did, int count, bool) {
      doneFired = true;
      compacted = did;
      removed = count;
    });
    QVERIFY(doneFired);
    QVERIFY(compacted);
    QCOMPARE(removed, 8);
    QCOMPARE(store.find(id)->messages.size(), 3); // note + last user turn pair

    // The CLI/ACP engines must not resume their pre-compaction sessions:
    // every engine id is forgotten so the next turn starts from the
    // compacted prefix instead of the engine's own bloated history.
    const QJsonObject extra = store.find(id)->extra;
    QVERIFY(!extra.contains(QStringLiteral("claudeSessionId")));
    QVERIFY(!extra.contains(QStringLiteral("opencodeSessionId")));
    QVERIFY(!extra.contains(QStringLiteral("antigravitySessionId")));
    QVERIFY(!extra.contains(QStringLiteral("opencodeAcpSessionId")));
    QVERIFY(!extra.contains(QStringLiteral("antigravityAcpSessionId")));
  }

  void compactionRestoreBringsShadowedMessagesBack()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    AgentLoop loop(&store, &settings);

    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
    for (int i = 0; i < 10; ++i) {
      Message message;
      message.role = i % 2 ? QStringLiteral("assistant") : QStringLiteral("user");
      message.content = QStringLiteral("message %1").arg(i);
      store.append(id, message);
    }
    loop.compactSession(id, ModelConfig{}, true);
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
    ConversationStore store(dir.path());
    AppSettings settings;
    AgentLoop loop(&store, &settings);

    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
    const auto appendRange = [&store, id](int from, int to) {
      for (int i = from; i < to; ++i) {
        Message message;
        message.role = i % 2 ? QStringLiteral("assistant") : QStringLiteral("user");
        message.content = QStringLiteral("message %1").arg(i);
        store.append(id, message);
      }
    };
    appendRange(0, 10);
    loop.compactSession(id, ModelConfig{}, true);
    QCOMPARE(store.find(id)->messages.size(), 3);

    appendRange(10, 18);
    QCOMPARE(store.find(id)->messages.size(), 11);
    loop.compactSession(id, ModelConfig{}, true);
    QCOMPARE(store.find(id)->messages.size(), 3);
    QVERIFY(store.find(id)->extra.contains(QStringLiteral("compactionArchiveStack")));

    // First undo: back to the post-first-compaction transcript (11 messages,
    // headed by the first compaction note), archive stack still available.
    QCOMPARE(loop.restoreLastCompaction(id), 9);
    QCOMPARE(store.find(id)->messages.size(), 11);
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

  void goalArmingDefaultsOff()
  {
    QTemporaryDir dir;
    ConversationStore store(dir.path());
    AppSettings settings;
    AgentLoop loop(&store, &settings);
    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
    QVERIFY(!loop.goalArmed(id)); // nothing armed at startup (DSH disarm-on-load)
    loop.setGoalArmed(id, true);
    QVERIFY(loop.goalArmed(id));
    loop.setGoalArmed(id, false);
    QVERIFY(!loop.goalArmed(id));
  }
};

QTEST_MAIN(TestAgentLoop)
#include "test_agentloop.moc"
