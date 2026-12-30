#include "core/conversationstore.h"
#include "core/settings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QtTest>
#include <QTemporaryDir>

using namespace lazycoder;

class TestStore : public QObject {
  Q_OBJECT
private slots:
  void createsAndPersistsSessions()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    {
      ConversationStore store(dir.path());
      Session &session = store.create(QStringLiteral("Fix the build"), QStringLiteral("/tmp/ws"),
                                      QStringLiteral("agent"), QStringLiteral("model-x"));
      QVERIFY(!session.id.isEmpty());

      Message user;
      user.role = QStringLiteral("user");
      user.content = QStringLiteral("Please fix");
      Message *stored = store.append(session.id, user);
      QVERIFY(stored);
      QVERIFY(!stored->id.isEmpty());
    }
    ConversationStore reloaded(dir.path());
    QCOMPARE(reloaded.sessions().size(), 1);
    const Session &session = reloaded.sessions().first();
    QCOMPARE(session.title, QStringLiteral("Fix the build"));
    QCOMPARE(session.workspace, QStringLiteral("/tmp/ws"));
    QCOMPARE(session.mode, QStringLiteral("agent"));
    QCOMPARE(session.messages.size(), 1);
    QCOMPARE(session.messages.first().role, QStringLiteral("user"));
  }

  void persistsAllComposerModes()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    {
      ConversationStore store(dir.path());
      for (const char *mode : {"agent", "plan", "ask", "debug"}) {
        store.create(QStringLiteral("Task %1").arg(QString::fromLatin1(mode)), dir.path(),
                     QString::fromLatin1(mode));
      }
      store.save();
    }
    ConversationStore reloaded(dir.path());
    QStringList modes;
    for (const Session &session : reloaded.sessions()) modes << session.mode;
    modes.sort();
    QCOMPARE(modes, (QStringList{QStringLiteral("agent"), QStringLiteral("ask"),
                                 QStringLiteral("debug"), QStringLiteral("plan")}));

    // Unknown persisted values never leak into the composer.
    QJsonObject raw;
    raw[QStringLiteral("id")] = QStringLiteral("s1");
    raw[QStringLiteral("mode")] = QStringLiteral("turbo");
    QCOMPARE(Session::fromJson(raw).mode, QStringLiteral("agent"));
    raw[QStringLiteral("mode")] = QStringLiteral("debug");
    QCOMPARE(Session::fromJson(raw).mode, QStringLiteral("debug"));
  }

  void titleComesFromFirstUserMessage()
  {
    QTemporaryDir dir;
    ConversationStore store(dir.path());
    Session &session = store.create(QStringLiteral("New task"), QString(), QStringLiteral("agent"));
    const QString id = session.id;
    Message user;
    user.role = QStringLiteral("user");
    user.content = QStringLiteral("Explain the streaming pipeline in this project please");
    store.append(id, user);
    QCOMPARE(store.find(id)->title,
             QStringLiteral("Explain the streaming pipeline in this project please"));
  }

  void preservesUnknownSchemaFields()
  {
    QTemporaryDir dir;
    const QString file = dir.path() + QStringLiteral("/conversations.json");
    QFile handle(file);
    QVERIFY(handle.open(QIODevice::WriteOnly));
    handle.write(R"({"sessions":[{"id":"s1","title":"Old","workspace":null,"mode":"agent",
      "vendor-only-field":{"kept":true},"messages":[{"id":"m1","role":"user","content":"hi",
      "createdAt":1,"vendor-message-field":7}],"changes":[],"attachments":[]}]})");
    handle.close();

    ConversationStore store(dir.path());
    QCOMPARE(store.sessions().size(), 1);
    store.save();

    QFile again(file);
    QVERIFY(again.open(QIODevice::ReadOnly));
    const QJsonObject root = QJsonDocument::fromJson(again.readAll()).object();
    const QJsonObject session = root.value(QStringLiteral("sessions")).toArray().first().toObject();
    QVERIFY(session.contains(QStringLiteral("vendor-only-field")));
    QCOMPARE(session.value(QStringLiteral("vendor-only-field")).toObject().value(QStringLiteral("kept")).toBool(), true);
    const QJsonObject message = session.value(QStringLiteral("messages")).toArray().first().toObject();
    QCOMPARE(message.value(QStringLiteral("vendor-message-field")).toInt(), 7);
  }

  void revertLastExchangeRestoresFilesAndTruncates()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;

    // File state after the turn: edited.txt modified, created.txt new.
    QFile edited(dir.path() + QStringLiteral("/edited.txt"));
    QVERIFY(edited.open(QIODevice::WriteOnly));
    edited.write("v2");
    edited.close();
    QFile created(dir.path() + QStringLiteral("/created.txt"));
    QVERIFY(created.open(QIODevice::WriteOnly));
    created.write("new");
    created.close();

    Message user;
    user.role = QStringLiteral("user");
    user.content = QStringLiteral("make the change");
    user.createdAt = 1000;
    store.append(id, user);
    Message assistant;
    assistant.role = QStringLiteral("assistant");
    assistant.content = QStringLiteral("done");
    assistant.createdAt = 3000;
    store.append(id, assistant);

    store.addChange(id, QStringLiteral("edited.txt"), QStringLiteral("v1"), QStringLiteral("v2"));
    store.addChange(id, QStringLiteral("created.txt"), QString(), QStringLiteral("new"),
                    QJsonObject{{QStringLiteral("created"), true}});
    Session *session = store.find(id);
    QCOMPARE(session->changes.size(), 2);
    for (Change &change : session->changes) change.at = 2000; // during the exchange

    QCOMPARE(store.revertLastExchange(id), 1); // assistant message removed, user kept
    QCOMPARE(store.find(id)->messages.size(), 1);
    QVERIFY(store.find(id)->messages.first().isUser());

    QFile editedAfter(dir.path() + QStringLiteral("/edited.txt"));
    QVERIFY(editedAfter.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromUtf8(editedAfter.readAll()), QStringLiteral("v1"));
    editedAfter.close();
    QVERIFY(!QFileInfo::exists(dir.path() + QStringLiteral("/created.txt")));
    QVERIFY(store.find(id)->changes[0].reverted);

    // Nothing left to revert (last message is the user message now).
    QCOMPARE(store.revertLastExchange(id), 0);
  }

  void repairsInterruptedTurnsOnLoad()
  {
    QTemporaryDir dir;
    const QString file = dir.path() + QStringLiteral("/conversations.json");
    QFile handle(file);
    QVERIFY(handle.open(QIODevice::WriteOnly));
    handle.write(R"({"sessions":[{"id":"s1","title":"T","mode":"agent","messages":[
      {"id":"m1","role":"assistant","content":"partial","streaming":true,
       "toolCalls":[{"id":"t1","name":"read_file","status":"running"}]}],
      "changes":[],"attachments":[]}]})");
    handle.close();

    ConversationStore store(dir.path());
    const Session &session = store.sessions().first();
    QVERIFY(!session.messages.first().streaming);
    QVERIFY(session.messages.first().canContinue);
    QVERIFY(!session.messages.first().error.isEmpty());
    QCOMPARE(session.messages.first().toolCalls.first().status, QStringLiteral("failed"));
    QVERIFY(session.messages.first().toolCalls.first().output.contains(QStringLiteral("safe to retry")));
  }

  void trimsHistoryInWholeTurns()
  {
    QVector<Message> messages;
    for (int i = 0; i < 12; ++i) {
      Message message;
      message.id = QString::number(i);
      message.role = i % 2 ? QStringLiteral("assistant") : QStringLiteral("user");
      message.content = QStringLiteral("m%1").arg(i);
      messages.append(message);
    }
    const QVector<Message> trimmed = ConversationStore::trimmed(messages, 6);
    QVERIFY(trimmed.size() <= 7);
    QVERIFY(trimmed.first().extra.value(QStringLiteral("trimNote")).toBool());
    QCOMPARE(trimmed.last().content, QStringLiteral("m11"));
    QCOMPARE(trimmed[1].role, QStringLiteral("user"));
  }

  void forksAtLastCompletedTurn()
  {
    QTemporaryDir dir;
    ConversationStore store(dir.path());
    Session &session = store.create(QStringLiteral("Base"), QStringLiteral("/tmp/ws"),
                                    QStringLiteral("agent"));
    const QString id = session.id;
    session.extra[QStringLiteral("opencodeSessionId")] = QStringLiteral("engine-1");
    session.extra[QStringLiteral("compactedArchive")] = QJsonObject{{QStringLiteral("blob"), 1}};

    auto append = [&store, id](const QString &role, const QString &content, qint64 at,
                               bool streaming) {
      Message message;
      message.role = role;
      message.content = content;
      message.createdAt = at;
      message.streaming = streaming;
      return store.append(id, message);
    };
    QVERIFY(append(QStringLiteral("user"), QStringLiteral("first"), 100, false));
    QVERIFY(append(QStringLiteral("assistant"), QStringLiteral("done one"), 200, false));
    QVERIFY(append(QStringLiteral("user"), QStringLiteral("second"), 300, false));
    QVERIFY(append(QStringLiteral("assistant"), QStringLiteral("partial"), 400, true));
    store.addChange(id, QStringLiteral("a.txt"), QString(), QStringLiteral("v1"));
    QVERIFY(!store.find(id)->changes.isEmpty());
    store.find(id)->changes.first().at = 250; // inside the completed prefix

    Session *fork = store.forkSession(id);
    QVERIFY(fork);
    QCOMPARE(fork->title, QStringLiteral("Base (fork)"));
    QCOMPARE(fork->messages.size(), 2); // streaming tail excluded
    QCOMPARE(fork->messages.at(1).content, QStringLiteral("done one"));
    QCOMPARE(fork->extra.value(QStringLiteral("forkedFrom")).toString(), id);
    QCOMPARE(fork->extra.value(QStringLiteral("forkBoundaryMessages")).toInt(), 2);
    QVERIFY(!fork->extra.contains(QStringLiteral("opencodeSessionId")));
    QVERIFY(!fork->extra.contains(QStringLiteral("compactedArchive")));
    QCOMPARE(fork->changes.size(), 1);
    // Source untouched.
    QCOMPARE(store.find(id)->messages.size(), 4);
    QVERIFY(store.forkSession(QStringLiteral("nope")) == nullptr);
  }

  void tracksGoals()
  {
    QTemporaryDir dir;
    ConversationStore store(dir.path());
    const QString id = store.create(QStringLiteral("Task"), QString(), QStringLiteral("agent")).id;
    Message user;
    user.role = QStringLiteral("user");
    user.content = QStringLiteral("start");
    store.append(id, user);
    Goal goal = store.setGoal(id, QStringLiteral("Ship it"), 8);
    QVERIFY(goal.isActive());
    QCOMPARE(goal.objective, QStringLiteral("Ship it"));
    QVERIFY(store.resumeCandidate() != nullptr);

    goal.roundsStarted = 8;
    store.updateGoal(id, goal);
    QVERIFY(store.resumeCandidate() == nullptr);

    store.clearGoal(id);
    QVERIFY(!store.find(id)->hasGoal);
  }

  void goalRevisionBumpsOnEveryMutation()
  {
    QTemporaryDir dir;
    ConversationStore store(dir.path());
    const QString id = store.create(QStringLiteral("Task"), QString(), QStringLiteral("agent")).id;
    Goal goal = store.setGoal(id, QStringLiteral("Ship it"), 8);
    QCOMPARE(goal.revision, 1);

    goal.objective = QStringLiteral("Ship it properly");
    store.updateGoal(id, goal);
    QCOMPARE(store.find(id)->goal.revision, 2);

    // Revision + blocked code survive a JSON round trip.
    Goal blocked = store.find(id)->goal;
    blocked.phase = QStringLiteral("blocked");
    blocked.blockedCode = QStringLiteral("round-limit");
    blocked.blockedReason = QStringLiteral("round-limit: hit the cap.");
    store.updateGoal(id, blocked);
    const Goal restored = Goal::fromJson(store.find(id)->goal.toJson());
    QCOMPARE(restored.revision, 3);
    QCOMPARE(restored.blockedCode, QStringLiteral("round-limit"));
    QCOMPARE(restored.blockedReason, QStringLiteral("round-limit: hit the cap."));
  }

  void saveSoonFlushesWithinIdleGap()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString id;
    {
      ConversationStore store(dir.path());
      id = store.create(QStringLiteral("Task"), QString(), QStringLiteral("agent")).id;
      Message user;
      user.role = QStringLiteral("user");
      user.content = QStringLiteral("persist me");
      store.append(id, user);
      // Simulate the hot path: mutate then coalesce instead of saving now.
      store.find(id)->title = QStringLiteral("Coalesced title");
      store.saveSoon();
    } // destructor flushes pending writes
    ConversationStore reopened(dir.path());
    QVERIFY(reopened.find(id) != nullptr);
    QCOMPARE(reopened.find(id)->title, QStringLiteral("Coalesced title"));
  }

  void secretStoreMigratesLegacyJsonToPerSecretFiles()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString legacy = dir.filePath(QStringLiteral("secrets.json"));
    {
      // A pre-migration single-file store, as written by older builds.
      QFile handle(legacy);
      QVERIFY(handle.open(QIODevice::WriteOnly));
      handle.write(R"({"apiKey":"sk-legacy","proxyPassword":"pw","secrets":{"MY_TOKEN":"tok123"}})");
    }

    const QJsonObject loaded = SecretStore::load(legacy);
    QCOMPARE(loaded.value(QStringLiteral("apiKey")).toString(), QStringLiteral("sk-legacy"));
    QCOMPARE(loaded.value(QStringLiteral("proxyPassword")).toString(), QStringLiteral("pw"));
    QCOMPARE(loaded.value(QStringLiteral("secrets")).toObject().value(QStringLiteral("MY_TOKEN")).toString(),
             QStringLiteral("tok123"));
    // Migrated + legacy removed; per-secret files are owner-only.
    QVERIFY(!QFile::exists(legacy));
    const QString bin = dir.filePath(QStringLiteral("secrets/apiKey.bin"));
    QVERIFY(QFile::exists(bin));
    QVERIFY(QFileInfo(bin).permissions() & QFileDevice::WriteOwner);
    QVERIFY(!(QFileInfo(bin).permissions() & QFileDevice::ReadGroup));
    QVERIFY(!(QFileInfo(bin).permissions() & QFileDevice::ReadOther));

    SecretStore::put(QStringLiteral("apiKey"), QStringLiteral("sk-new"), legacy);
    QCOMPARE(SecretStore::get(QStringLiteral("apiKey"), legacy), QStringLiteral("sk-new"));
    SecretStore::put(QStringLiteral("apiKey"), QString(), legacy);
    QCOMPARE(SecretStore::get(QStringLiteral("apiKey"), legacy), QString());
  }

  void changesDedupeByPath()
  {
    QTemporaryDir dir;
    ConversationStore store(dir.path());
    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
    const Change first = store.addChange(id, QStringLiteral("a.txt"), QStringLiteral("old"), QStringLiteral("new"));
    const Change repeated = store.addChange(id, QStringLiteral("a.txt"), QStringLiteral("old"), QStringLiteral("new"));
    QCOMPARE(first.id, repeated.id);
    QCOMPARE(store.find(id)->changes.size(), 1);
    const Change second = store.addChange(id, QStringLiteral("a.txt"), QStringLiteral("new"), QStringLiteral("newer"));
    QVERIFY(second.id != first.id);
    QCOMPARE(store.find(id)->changes.size(), 1);
  }

  void ordersPinnedFirstThenRecent()
  {
    QTemporaryDir dir;
    ConversationStore store(dir.path());
    const QString a = store.create(QStringLiteral("A"), QString(), QStringLiteral("agent")).id;
    const QString b = store.create(QStringLiteral("B"), QString(), QStringLiteral("agent")).id;
    store.find(a)->pinned = true;
    store.find(a)->updatedAt = 1;
    store.find(b)->updatedAt = 9999;
    const QVector<Session *> ordered = store.ordered();
    QCOMPARE(ordered.first()->id, a);
    QCOMPARE(ordered.at(1)->id, b);
  }

  void persistsChangesInSidecarAndDeletesOnRemove()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString id;
    {
      ConversationStore store(dir.path());
      id = store.create(QStringLiteral("Sidecar"), dir.path(), QStringLiteral("agent")).id;
      store.addChange(id, QStringLiteral("hello.cpp"), QStringLiteral("old"), QStringLiteral("new"));
      store.save();

      QFile mainFile(dir.path() + QStringLiteral("/conversations.json"));
      QVERIFY(mainFile.open(QIODevice::ReadOnly));
      const QJsonObject sess = QJsonDocument::fromJson(mainFile.readAll())
                                   .object().value(QStringLiteral("sessions")).toArray().first().toObject();
      QVERIFY(sess.value(QStringLiteral("changesSidecar")).toBool());
      QVERIFY(sess.value(QStringLiteral("changes")).toArray().isEmpty());
      QVERIFY(QFileInfo::exists(dir.path() + QStringLiteral("/changes/") + id + QStringLiteral(".json")));
    }
    ConversationStore reloaded(dir.path());
    const Session *session = reloaded.find(id);
    QVERIFY(session);
    QCOMPARE(session->changes.size(), 1);
    QCOMPARE(session->changes.first().path, QStringLiteral("hello.cpp"));
    QCOMPARE(session->changes.first().before, QStringLiteral("old"));
    QCOMPARE(session->changes.first().after, QStringLiteral("new"));

    reloaded.remove(id);
    reloaded.save();
    QVERIFY(!QFileInfo::exists(dir.path() + QStringLiteral("/changes/") + id + QStringLiteral(".json")));
  }

  void recoversCorruptStoreFromBackup()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString id;
    {
      ConversationStore store(dir.path());
      id = store.create(QStringLiteral("Recovered"), dir.path(), QStringLiteral("agent")).id;
      Message user;
      user.role = QStringLiteral("user");
      user.content = QStringLiteral("still here");
      store.append(id, user);
      store.save();
    }
    const QString primary = dir.path() + QStringLiteral("/conversations.json");
    QVERIFY(QFileInfo::exists(primary + QStringLiteral(".bak")));
    {
      QFile corrupt(primary);
      QVERIFY(corrupt.open(QIODevice::WriteOnly | QIODevice::Truncate));
      corrupt.write("{\"sessions\": [truncated");
    }
    ConversationStore recovered(dir.path());
    const Session *session = recovered.find(id);
    QVERIFY(session != nullptr);
    QCOMPARE(session->messages.size(), 1);
    QCOMPARE(session->messages.first().content, QStringLiteral("still here"));

    QFile restored(primary);
    QVERIFY(restored.open(QIODevice::ReadOnly));
    QVERIFY(QJsonDocument::fromJson(restored.readAll()).isObject());
    const QStringList quarantined =
        QDir(dir.path()).entryList(QStringList{QStringLiteral("conversations.corrupt-*.json")}, QDir::Files);
    QVERIFY(!quarantined.isEmpty());
  }

  void corruptStoreWithoutBackupIsQuarantined()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString primary = dir.path() + QStringLiteral("/conversations.json");
    {
      QFile corrupt(primary);
      QVERIFY(corrupt.open(QIODevice::WriteOnly | QIODevice::Truncate));
      corrupt.write("not json");
    }
    ConversationStore store(dir.path());
    QVERIFY(store.sessions().isEmpty());
    QVERIFY(!QFileInfo::exists(primary));
    const QStringList quarantined =
        QDir(dir.path()).entryList(QStringList{QStringLiteral("conversations.corrupt-*.json")}, QDir::Files);
    QCOMPARE(quarantined.size(), 1);
  }

  void recoversCorruptChangesSidecarFromBackup()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString id;
    {
      ConversationStore store(dir.path());
      id = store.create(QStringLiteral("Sidecar recovery"), dir.path(), QStringLiteral("agent")).id;
      store.addChange(id, QStringLiteral("a.txt"), QStringLiteral("old"), QStringLiteral("new"));
      store.save();
    }
    const QString sidecar = dir.path() + QStringLiteral("/changes/") + id + QStringLiteral(".json");
    QVERIFY(QFileInfo::exists(sidecar));
    QVERIFY(QFileInfo::exists(sidecar + QStringLiteral(".bak")));
    {
      QFile corrupt(sidecar);
      QVERIFY(corrupt.open(QIODevice::WriteOnly | QIODevice::Truncate));
      corrupt.write("{broken");
    }
    ConversationStore reloaded(dir.path());
    const Session *session = reloaded.find(id);
    QVERIFY(session != nullptr);
    QCOMPARE(session->changes.size(), 1);
    QCOMPARE(session->changes.first().before, QStringLiteral("old"));
    QFile restored(sidecar);
    QVERIFY(restored.open(QIODevice::ReadOnly));
    QVERIFY(QJsonDocument::fromJson(restored.readAll()).isArray());
  }
};

QTEST_MAIN(TestStore)
#include "test_store.moc"
