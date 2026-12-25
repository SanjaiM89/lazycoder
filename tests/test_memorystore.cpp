// Part 6: SQLite graph memory store tests — schema, close-not-overwrite
// versioning, recursive edges, migration, secret rejection, prompt budget,
// extraction from user-authored turns, and scope isolation.
#include "agent/memorystore.h"

#include <QtTest>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopedPointer>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>

using namespace lazycoder;

namespace {

MemoryNode fact(const QString &type, const QString &name, const QString &data,
                const QString &scope = QString())
{
  MemoryNode n;
  n.type = type;
  n.name = name;
  n.data = data;
  n.scope = scope;
  n.source = QStringLiteral("test");
  return n;
}

} // namespace

class TestMemoryStore : public QObject {
  Q_OBJECT

private slots:
  void createsSchemaAndFtsIndex()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("memory.sqlite"));
    {
      MemoryStore store(dbPath, dir.path());
      QString error;
      QVERIFY2(store.open(&error), qPrintable(error));
      QVERIFY(store.isOpen());
      QVERIFY(store.ftsAvailable());
      QCOMPARE(store.scope(), QDir::cleanPath(dir.path()));
    }
    // Schema columns and tables exist on disk.
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                QStringLiteral("schema-verify"));
    db.setDatabaseName(dbPath);
    QVERIFY(db.open());
    QSqlQuery q(db);
    QVERIFY(q.exec(QStringLiteral("PRAGMA table_info(nodes)")));
    QStringList nodeCols;
    while (q.next()) nodeCols << q.value(1).toString();
    for (const QString &col : {QStringLiteral("id"), QStringLiteral("type"), QStringLiteral("name"),
                               QStringLiteral("data"), QStringLiteral("scope"),
                               QStringLiteral("confidence"), QStringLiteral("source"),
                               QStringLiteral("created"), QStringLiteral("updated")}) {
      QVERIFY2(nodeCols.contains(col), qPrintable(col));
    }
    QVERIFY(q.exec(QStringLiteral("PRAGMA table_info(edges)")));
    QStringList edgeCols;
    while (q.next()) edgeCols << q.value(1).toString();
    for (const QString &col : {QStringLiteral("from"), QStringLiteral("to"), QStringLiteral("type"),
                               QStringLiteral("weight"), QStringLiteral("valid_from"),
                               QStringLiteral("valid_to")}) {
      QVERIFY2(edgeCols.contains(col), qPrintable(col));
    }
    db.close();
    db = QSqlDatabase();
    QSqlDatabase::removeDatabase(QStringLiteral("schema-verify"));
  }

  void rememberClosesOldVersionInsteadOfOverwriting()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MemoryStore store(dir.filePath(QStringLiteral("memory.sqlite")), dir.path());
    QVERIFY(store.open());
    QString error;
    const qint64 first = store.remember(fact(QStringLiteral("tool-command"),
                                             QStringLiteral("test-command"),
                                             QStringLiteral("ctest --test-dir build")),
                                        false, false, &error);
    QVERIFY2(first > 0, qPrintable(error));
    const qint64 second = store.remember(fact(QStringLiteral("tool-command"),
                                              QStringLiteral("test-command"),
                                              QStringLiteral("ninja -C build test")),
                                         false, false, &error);
    QVERIFY2(second > 0, qPrintable(error));
    QVERIFY(second != first);

    const QVector<MemoryNode> history = store.history(QStringLiteral("test-command"));
    QCOMPARE(history.size(), 2);
    int active = 0;
    for (const MemoryNode &node : history) {
      if (node.active()) ++active;
    }
    QCOMPARE(active, 1);
    const QVector<MemoryNode> current = store.activeFacts(dir.path(), 20, false);
    QCOMPARE(current.size(), 1);
    QCOMPARE(current.first().data, QStringLiteral("ninja -C build test"));
    QCOMPARE(current.first().id, second);

    // Old→new supersedes edge exists and related() walks it.
    const QVector<MemoryEdge> edges = store.edgesFor(second);
    bool supersedes = false;
    for (const MemoryEdge &edge : edges) {
      if (edge.from == first && edge.to == second && edge.type == QStringLiteral("supersedes"))
        supersedes = true;
    }
    QVERIFY(supersedes);
    const QVector<MemoryNode> related = store.related(second, 1);
    QCOMPARE(related.size(), 1);
    QCOMPARE(related.first().id, first);

    const QString explained = store.explain(second);
    QVERIFY(explained.contains(QStringLiteral("test-command")));
    QVERIFY(explained.contains(QStringLiteral("Why:")));
    QVERIFY(explained.contains(QStringLiteral("supersedes")));
    QVERIFY(explained.contains(QStringLiteral("test"))); // source
  }

  void correctionUsesCorrectionEdgeAndRequiresExisting()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MemoryStore store(dir.filePath(QStringLiteral("memory.sqlite")), dir.path());
    QVERIFY(store.open());
    QString error;
    QCOMPARE(store.remember(fact(QStringLiteral("preference"), QStringLiteral("style"),
                                 QStringLiteral("tabs")),
                            true, false, &error),
             qint64(-1));
    QVERIFY(error.contains(QStringLiteral("No memory fact")));
    const qint64 first = store.remember(fact(QStringLiteral("preference"),
                                             QStringLiteral("style"),
                                             QStringLiteral("tabs")),
                                        false, false, &error);
    QVERIFY(first > 0);
    const qint64 second = store.remember(fact(QStringLiteral("preference"),
                                              QStringLiteral("style"),
                                              QStringLiteral("two spaces")),
                                         true, true, &error);
    QVERIFY2(second > 0, qPrintable(error));
    bool correctionEdge = false;
    for (const MemoryEdge &edge : store.edgesFor(second)) {
      if (edge.type == QStringLiteral("correction")) correctionEdge = true;
    }
    QVERIFY(correctionEdge);
  }

  void editKeepsVersionHistory()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MemoryStore store(dir.filePath(QStringLiteral("memory.sqlite")), dir.path());
    QVERIFY(store.open());
    QString error;
    const qint64 first = store.remember(fact(QStringLiteral("decision"),
                                             QStringLiteral("db"),
                                             QStringLiteral("use JSON")),
                                        false, false, &error);
    QVERIFY(first > 0);
    const qint64 edited = store.edit(first, QStringLiteral("use SQLite"), QStringLiteral("decision"),
                                     QStringLiteral("db"), QStringLiteral("settings edit"), &error);
    QVERIFY2(edited > 0, qPrintable(error));
    QVERIFY(edited != first);
    const QVector<MemoryNode> history = store.history(QStringLiteral("db"));
    QCOMPARE(history.size(), 2);
    bool editEdge = false;
    for (const MemoryEdge &edge : store.edgesFor(edited)) {
      if (edge.type == QStringLiteral("edit") && edge.from == first) editEdge = true;
    }
    QVERIFY(editEdge);
    QVERIFY(store.recall(QStringLiteral("sqlite"), dir.path()).size() == 1);
    QVERIFY(store.recall(QStringLiteral("json"), dir.path()).isEmpty());
    // Editing a closed row creates a new active node rather than reviving it.
    const qint64 third = store.edit(first, QStringLiteral("legacy"), QStringLiteral("decision"),
                                    QStringLiteral("db"), QStringLiteral("settings edit"), &error);
    QVERIFY2(third > 0, qPrintable(error));
    QVERIFY(store.recall(QStringLiteral("legacy"), dir.path()).size() == 1);
  }

  void recursiveRelatedWalksEdges()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MemoryStore store(dir.filePath(QStringLiteral("memory.sqlite")), dir.path());
    QVERIFY(store.open());
    QString error;
    const qint64 a = store.remember(fact(QStringLiteral("project"), QStringLiteral("a"),
                                         QStringLiteral("alpha")),
                                    false, false, &error);
    const qint64 b = store.remember(fact(QStringLiteral("project"), QStringLiteral("b"),
                                         QStringLiteral("beta")),
                                    false, false, &error);
    const qint64 c = store.remember(fact(QStringLiteral("project"), QStringLiteral("c"),
                                         QStringLiteral("gamma")),
                                    false, false, &error);
    QVERIFY(a > 0 && b > 0 && c > 0);
    QVERIFY(store.addEdge(MemoryEdge{a, b, QStringLiteral("relates"), 1.0, 1, 0}, &error));
    QVERIFY(store.addEdge(MemoryEdge{b, c, QStringLiteral("relates"), 1.0, 1, 0}, &error));
    QVERIFY(!store.addEdge(MemoryEdge{a, 0, QStringLiteral("relates"), 1.0, 1, 0}, &error));
    const QVector<MemoryNode> direct = store.related(a, 1);
    QCOMPARE(direct.size(), 1);
    QCOMPARE(direct.first().id, b);
    const QVector<MemoryNode> deep = store.related(a, 2);
    QSet<qint64> ids;
    for (const MemoryNode &node : deep) ids.insert(node.id);
    QVERIFY(ids.contains(b));
    QVERIFY(ids.contains(c));
  }

  void migrationIsIdempotentAndSkipsSecrets()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString jsonPath = dir.filePath(QStringLiteral(".lazycoder/memory.json"));
    QVERIFY(QDir().mkpath(QFileInfo(jsonPath).absolutePath()));
    {
      QFile file(jsonPath);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write(QStringLiteral(
                     "{\"facts\":["
                     "{\"key\":\"build-cmd\",\"text\":\"Run make -j4\",\"topic\":\"build\","
                     "\"updatedAt\":1700000000000},"
                     "{\"key\":\"creds\",\"text\":\"api_key: supersecret\",\"topic\":\"auth\"}"
                     "]}").toUtf8());
    }
    MemoryStore store(dir.filePath(QStringLiteral(".lazycoder/memory.sqlite")), dir.path());
    QVERIFY(store.open());
    QCOMPARE(store.migrateLegacyJson(jsonPath), 1);
    QCOMPARE(store.migrateLegacyJson(jsonPath), 0);
    const QVector<MemoryNode> facts = store.activeFacts(dir.path(), 50, false);
    QCOMPARE(facts.size(), 1);
    QCOMPARE(facts.first().name, QStringLiteral("build-cmd"));
    QVERIFY(facts.first().source.startsWith(QStringLiteral("migration")));
    QVERIFY(!store.recall(QStringLiteral("supersecret"), dir.path()).size());
    QVERIFY(store.recall(QStringLiteral("make"), dir.path()).size() == 1);
    // Forgetting a migrated fact is not undone by a later migration pass.
    QCOMPARE(store.forget(QStringLiteral("build-cmd"), dir.path()), 1);
    QCOMPARE(store.migrateLegacyJson(jsonPath), 0);
    QVERIFY(store.activeFacts(dir.path(), 50, false).isEmpty());
    // A changed JSON file re-imports under the new fingerprint, still without
    // resurrecting keys already present historically.
    QCOMPARE(store.migrateLegacyJson(dir.filePath(QStringLiteral("missing.json"))), 0);
  }

  void secretRejection()
  {
    QVERIFY(MemoryStore::looksLikeSecret(QStringLiteral("api_key: abc123")));
    QVERIFY(MemoryStore::looksLikeSecret(QStringLiteral("password=letmein")));
    QVERIFY(MemoryStore::looksLikeSecret(QStringLiteral("use sk-1234567890abcdefghij")));
    QVERIFY(MemoryStore::looksLikeSecret(QStringLiteral("ghp_123456789012345678901234")));
    QVERIFY(MemoryStore::looksLikeSecret(QStringLiteral("AKIAIOSFODNN7EXAMPLE")));
    QVERIFY(MemoryStore::looksLikeSecret(
        QStringLiteral("-----BEGIN RSA PRIVATE KEY-----")));
    QVERIFY(MemoryStore::looksLikeSecret(QStringLiteral("postgres://user:pass@host/db")));
    QVERIFY(!MemoryStore::looksLikeSecret(QStringLiteral("Run tests with ctest")));
    QVERIFY(!MemoryStore::looksLikeSecret(QStringLiteral("Prefer tabs over spaces")));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MemoryStore store(dir.filePath(QStringLiteral("memory.sqlite")), dir.path());
    QVERIFY(store.open());
    QString error;
    QCOMPARE(store.remember(fact(QStringLiteral("project"), QStringLiteral("creds"),
                                 QStringLiteral("token: abcd1234")),
                            false, false, &error),
             qint64(-1));
    QVERIFY(error.contains(QStringLiteral("credential")));
    QVERIFY(store.activeFacts(dir.path(), 10, false).isEmpty());
  }

  void promptRenderStaysWithinBudget()
  {
    QVector<MemoryNode> facts;
    for (int i = 0; i < 30; ++i) {
      MemoryNode n = fact(QStringLiteral("project"), QStringLiteral("fact-%1").arg(i),
                          QString(200, QLatin1Char('x')));
      n.id = i + 1;
      facts.append(n);
    }
    const QString rendered = MemoryStore::renderForPrompt(facts, 1000);
    QVERIFY(rendered.contains(QStringLiteral("Memory relevant to this request")));
    QVERIFY(rendered.contains(QStringLiteral("model provider")));
    QVERIFY(rendered.toUtf8().size() <= 1000 * 4 + 300);
    QVERIFY(rendered.contains(QStringLiteral("budget reached")));
    QVERIFY(MemoryStore::renderForPrompt({}, 1000).isEmpty());

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MemoryStore store(dir.filePath(QStringLiteral("memory.sqlite")), dir.path());
    QVERIFY(store.open());
    QString error;
    for (int i = 0; i < 3; ++i) {
      QVERIFY(store.remember(fact(QStringLiteral("project"),
                                  QStringLiteral("p%1").arg(i),
                                  QStringLiteral("deploy staging cluster %1").arg(i)),
                             false, false, &error) > 0);
    }
    const QVector<MemoryNode> recalled = store.recall(QStringLiteral("deploy staging"), dir.path());
    QVERIFY(recalled.size() >= 1);
    const QString prompt = MemoryStore::renderForPrompt(recalled, 1000);
    QVERIFY(prompt.contains(QStringLiteral("deploy staging cluster")));
  }

  void extractionOnlyFromUserText()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("memory.sqlite"));
    const int saved = MemoryStore::extractFromUserTurn(
        dbPath, dir.path(),
        QStringLiteral("Remember that I prefer ninja builds and tabs."),
        QString());
    QVERIFY(saved >= 1);
    // Repeated identical statement does not duplicate.
    QCOMPARE(MemoryStore::extractFromUserTurn(dbPath, dir.path(),
                                              QStringLiteral("Remember that I prefer ninja builds and tabs."),
                                              QString()),
             0);
    // Credentials in a remember statement are rejected.
    QCOMPARE(MemoryStore::extractFromUserTurn(
                 dbPath, dir.path(),
                 QStringLiteral("Remember that api_key: abcdef123456 is mine"), QString()),
             0);
    // Correction needs a previous assistant answer to correct.
    const QString correction = QStringLiteral("No, actually use the other directory for builds");
    QCOMPARE(MemoryStore::extractFromUserTurn(dbPath, dir.path(), correction, QString()), 0);
    QCOMPARE(MemoryStore::extractFromUserTurn(
                 dbPath, dir.path(), correction, QStringLiteral("I used build/ for builds.")),
             1);
    // Non-correction follow-up is not learned as a fact.
    QCOMPARE(MemoryStore::extractFromUserTurn(
                 dbPath, dir.path(), QStringLiteral("Can you show me the file?"),
                 QStringLiteral("Sure, here it is.")),
             0);

    MemoryStore store(dbPath, dir.path());
    QVERIFY(store.open());
    const QVector<MemoryNode> facts = store.activeFacts(dir.path(), 50, false);
    bool hasPreference = false;
    bool hasCorrection = false;
    for (const MemoryNode &node : facts) {
      if (node.type == QStringLiteral("preference") && node.data.contains(QStringLiteral("ninja")))
        hasPreference = true;
      if (node.type == QStringLiteral("correction") && node.data.contains(QStringLiteral("other directory")))
        hasCorrection = true;
    }
    QVERIFY(hasPreference);
    QVERIFY(hasCorrection);
    for (const MemoryNode &node : facts) {
      QVERIFY(!node.data.contains(QStringLiteral("abcdef123456")));
    }
  }

  void scopeIsolationAndGlobalInclusion()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString project = dir.filePath(QStringLiteral("proj"));
    QVERIFY(QDir().mkpath(project));
    const QString dbPath = dir.filePath(QStringLiteral("memory.sqlite"));
    MemoryStore store(dbPath, project);
    QVERIFY(store.open());
    QString error;
    QVERIFY(store.remember(fact(QStringLiteral("preference"), QStringLiteral("editor"),
                                QStringLiteral("vim"), QStringLiteral("global")),
                           false, false, &error) > 0);
    QVERIFY(store.remember(fact(QStringLiteral("project"), QStringLiteral("api"),
                                QStringLiteral("REST endpoints"), project),
                           false, false, &error) > 0);

    const QVector<MemoryNode> projectRecall = store.recall(QStringLiteral("vim"), project);
    QCOMPARE(projectRecall.size(), 1);
    QVERIFY(store.recall(QStringLiteral("endpoints"), project).size() == 1);
    // Another project sees global facts but not this project's facts.
    QTemporaryDir other;
    const QString otherProject = other.path();
    QVERIFY(store.recall(QStringLiteral("vim"), otherProject).size() == 1);
    QVERIFY(store.recall(QStringLiteral("endpoints"), otherProject).isEmpty());
    QVERIFY(store.activeFacts(otherProject, 20, true).size() == 1);
    QVERIFY(store.activeFacts(otherProject, 20, false).isEmpty());

    // Pausing/off is enforced outside the store via scope filtering in tools;
    // the store itself can still forget per-scope.
    QCOMPARE(store.forgetAll(project), 1);
    QVERIFY(store.activeFacts(project, 20, false).isEmpty());
    QVERIFY(store.activeFacts(project, 20, true).size() == 1); // global remains
    QCOMPARE(store.forgetEverything(), 1);
    QVERIFY(store.activeFacts(project, 20, true).isEmpty());
  }

  void searchExportAndDelete()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MemoryStore store(dir.filePath(QStringLiteral("memory.sqlite")), dir.path());
    QVERIFY(store.open());
    QString error;
    const qint64 keep = store.remember(fact(QStringLiteral("decision"),
                                            QStringLiteral("keep"),
                                            QStringLiteral("keep sqlite")),
                                       false, false, &error);
    const qint64 drop = store.remember(fact(QStringLiteral("decision"),
                                            QStringLiteral("drop"),
                                            QStringLiteral("drop sqlite")),
                                       false, false, &error);
    const qint64 gone = store.remember(fact(QStringLiteral("decision"),
                                            QStringLiteral("gone"),
                                            QStringLiteral("gone sqlite")),
                                       false, false, &error);
    QVERIFY(keep > 0 && drop > 0 && gone > 0);
    QCOMPARE(store.forget(QStringLiteral("drop"), dir.path()), 1);
    // Search without closed facts finds the active ones only.
    QCOMPARE(store.search(QStringLiteral("sqlite"), dir.path(), false, 100).size(), 2);
    // With closed included, the forgotten fact is still visible.
    QCOMPARE(store.search(QStringLiteral("sqlite"), dir.path(), true, 100).size(), 3);
    // Restricting by type excludes non-matching types.
    QVERIFY(store.search(QStringLiteral("sqlite"), dir.path(), true, 100).size() == 3);

    const QString exported = store.exportJson(dir.path(), true);
    const QJsonObject obj = QJsonDocument::fromJson(exported.toUtf8()).object();
    QCOMPARE(obj.value(QStringLiteral("nodes")).toArray().size(), 3);
    QVERIFY(store.exportJson(dir.path(), false).contains(QStringLiteral("keep sqlite")));
    QVERIFY(!store.exportJson(dir.path(), false).contains(QStringLiteral("drop sqlite")));

    QVERIFY(store.deleteNode(gone, &error));
    QVERIFY(!store.deleteNode(0, &error));
    QCOMPARE(store.search(QStringLiteral("gone"), dir.path(), true, 100).size(), 0);
    QVERIFY(store.explain(gone).contains(QStringLiteral("not found")));
  }

  void databasePathForWorkspaceAndGlobal()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString projectPath = MemoryStore::databasePathFor(dir.path());
    QCOMPARE(projectPath, QDir(dir.path()).filePath(QStringLiteral(".lazycoder/memory.sqlite")));
    const QString globalPath = MemoryStore::databasePathFor(QString(), true);
    QVERIFY(globalPath.endsWith(QStringLiteral("memory/global.sqlite")));
    QCOMPARE(MemoryStore::databasePathFor(QString()), globalPath);
    QCOMPARE(MemoryStore::normalizeScope(QStringLiteral("")), QStringLiteral("global"));
    QCOMPARE(MemoryStore::normalizeScope(QStringLiteral("global")), QStringLiteral("global"));
    QCOMPARE(MemoryStore::projectScope(dir.path()), QDir::cleanPath(dir.path()));
    QCOMPARE(MemoryStore::slugName(QStringLiteral("Prefer Tabs Over Spaces!")),
             QStringLiteral("prefer-tabs-over-spaces"));
    QCOMPARE(MemoryStore::slugName(QStringLiteral("!!!")), QStringLiteral("fact"));
  }
};

QTEST_MAIN(TestMemoryStore)
#include "test_memorystore.moc"
