#include "agent/agentloop.h"
#include "core/settings.h"

#include <QtTest>
#include <QDateTime>
#include <QTemporaryDir>

using namespace lazycoder;

class TestAgentLoop : public QObject {
  Q_OBJECT
private slots:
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
