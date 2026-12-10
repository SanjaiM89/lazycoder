#include "agent/agentloop.h"
#include "core/settings.h"

#include <QtTest>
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
