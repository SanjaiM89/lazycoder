// SQLite-backed graph memory store (Part 6). Replaces the JSON fact file used
// by memoryTool: facts are nodes (type/name/data/scope/confidence/source),
// related facts are edges, old versions are closed with valid_to instead of
// being overwritten, and FTS5 indexes active name/data for recall.
#pragma once

#include <QJsonArray>
#include <QSqlQuery>
#include <QString>
#include <QStringList>
#include <QVector>

namespace lazycoder {

struct MemoryNode {
  qint64 id = 0;
  QString type; // preference | project | tool-command | workflow | correction | decision | file
  QString name;
  QString data;
  QString scope; // "global" or absolute project root
  double confidence = 1.0;
  QString source;
  qint64 created = 0;
  qint64 updated = 0;
  qint64 validFrom = 0;
  qint64 validTo = 0; // 0 = active
  bool active() const { return validTo == 0; }
};

struct MemoryEdge {
  qint64 from = 0;
  qint64 to = 0;
  QString type;
  double weight = 1.0;
  qint64 validFrom = 0;
  qint64 validTo = 0;
};

class MemoryStore {
public:
  explicit MemoryStore(const QString &dbPath, const QString &scope = QStringLiteral("project"));
  ~MemoryStore();

  MemoryStore(const MemoryStore &) = delete;
  MemoryStore &operator=(const MemoryStore &) = delete;

  bool open(QString *error = nullptr);
  void close();
  bool isOpen() const;
  QString path() const { return path_; }
  QString scope() const { return scope_; }
  bool ftsAvailable() const { return fts_; }

  // Imports legacy memory.json facts not yet migrated (idempotent: keyed by
  // file fingerprint in meta). Safe when the JSON file is absent.
  int migrateLegacyJson(const QString &jsonPath, QString *error = nullptr);

  // Creates a new active node. When an active node with the same (type,name,
  // scope) exists it is closed (valid_to set) and a supersedes edge is added.
  // requireExisting mirrors memory_save action=correct.
  qint64 remember(const MemoryNode &node, bool requireExisting, bool isCorrection,
                  QString *error = nullptr);

  // Closes all active nodes matching name (and type if non-empty) in scope.
  // Returns the number closed.
  int forget(const QString &name, const QString &scope, const QString &type = QString(),
             QString *error = nullptr);

  // Active facts ranked by relevance to query (FTS5 bm25 when available,
  // substring fallback otherwise); empty query lists most recently updated.
  QVector<MemoryNode> recall(const QString &query, const QString &scope = QString(),
                             const QString &type = QString(), int limit = 20) const;
  QVector<MemoryNode> activeFacts(const QString &scope = QString(), int limit = 200,
                                  bool includeGlobal = true) const;
  QVector<MemoryNode> search(const QString &query, const QString &scope,
                             bool includeClosed, int limit = 200) const;
  QVector<MemoryNode> history(const QString &name, const QString &scope = QString()) const;
  // Recursive CTE over edges (both directions, depth-limited) returning facts
  // related to `id` transitively.
  QVector<MemoryNode> related(qint64 id, int depth = 2) const;
  QVector<MemoryEdge> edgesFor(qint64 id) const;
  bool addEdge(const MemoryEdge &edge, QString *error = nullptr);

  // Edit closes the existing node and inserts a replacement (keeps history);
  // returns the new id or -1.
  qint64 edit(qint64 id, const QString &newData, const QString &newType,
              const QString &newName, const QString &source, QString *error = nullptr);
  // Hard-deletes a node (and its edges/FTS rows). Used by the Settings UI.
  bool deleteNode(qint64 id, QString *error = nullptr);
  // Closes every active node in scope (forget all).
  int forgetAll(const QString &scope, QString *error = nullptr);
  // Closes every active node in all scopes (global forget all).
  int forgetEverything(QString *error = nullptr);

  QString exportJson(const QString &scope, bool includeClosed = true) const;

  // Machine-checkable explanation for a node: source, created, edges, and
  // whether it superseded/replaced a previous fact.
  QString explain(qint64 id) const;

  // Local-only credential rejection: keys, passwords, tokens and private keys.
  static bool looksLikeSecret(const QString &text);
  static QString normalizeScope(const QString &scope);
  static QStringList memoryTypes();
  static QString typeForTopic(const QString &topic, const QString &name = QString());
  static QString databasePathFor(const QString &workspaceRoot, bool global = false);
  static QString projectScope(const QString &workspaceRoot);
  // Renders facts within a ~1000-token budget (~4 chars/token) for prompt
  // injection. The header states facts are context and may be stale.
  static QString renderForPrompt(const QVector<MemoryNode> &facts, int maxTokens = 1000);
  // Extracts durable facts from an explicitly user-authored turn only:
  // "remember ..." statements and user corrections of the previous answer.
  // Text from tools/pages/files is never passed here. Returns facts saved.
  static int extractFromUserTurn(const QString &dbPath, const QString &scope,
                                 const QString &userText, const QString &previousAssistantText,
                                 const QString &legacyJsonPath = QString());
  static QString slugName(const QString &text);
  static QJsonArray toJsonArray(const QVector<MemoryNode> &nodes, bool includeScope = false);

private:
  bool exec(const QString &sql, QString *error = nullptr) const;
  bool ensureSchema(QString *error);
  QVector<MemoryNode> queryNodes(const QString &sql, const QVariantList &binds) const;
  MemoryNode nodeFromQuery(const QSqlQuery &q) const;
  bool insertFts(qint64 id, const QString &name, const QString &data);
  void removeFts(qint64 id, const QString &name, const QString &data);

  QString path_;
  QString scope_;
  QString connectionName_;
  bool open_ = false;
  bool fts_ = false;
};

} // namespace lazycoder
