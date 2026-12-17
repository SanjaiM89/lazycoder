// Persistence for LazyCoder Web.
//
// Chats, projects, skills, MCP server configs, artifacts and files live in a
// SQL database. PostgreSQL database `lazycoderweb` is the production store
// (LAZYCODER_WEB_PG="host=… port=… dbname=lazycoderweb user=… password=…");
// when the QPSQL driver or connection is unavailable the store falls back to
// a local SQLite file (LAZYCODER_WEB_SQLITE=/path/file.sqlite) so a bare
// `cmake --build` still runs. SQL is written portably (ISO timestamps bound
// from the app, UUID text keys) so both drivers accept it.
//
// User memory facts live in Neo4j (LAZYCODER_WEB_NEO4J_URL / _AUTH) when
// configured, otherwise in the SQL store. Facts are always scoped to a user.
#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QVector>

namespace lcweb {

struct StoredSkill {
  QString name;
  QString description;
  QString body;
};

struct StoredMcpServer {
  QString id;
  QString userId;
  QString name;
  QString transport; // "stdio" | "http"
  QString command;
  QStringList args;
  QString url;
  QJsonObject env;
  bool enabled = true;
};

struct StoredFile {
  QString id;
  QString userId;
  QString sessionId;
  QString name;
  QString mime;
  QByteArray bytes;
};

class Storage {
public:
  Storage();
  ~Storage();

  bool sqlReady() const { return sqlReady_; }
  bool neo4jReady() const { return neo4jReady_; }
  QString driverName() const { return driverName_; }
  QString status() const;
  QJsonObject statusJson() const;

  // --- users / tokens (dev-grade auth: salted iterated SHA-256) ----------
  // Returns {ok, userId|error, token?}.
  QJsonObject registerUser(const QString &name, const QString &email, const QString &password);
  QJsonObject loginUser(const QString &email, const QString &password);
  QJsonObject userForToken(const QString &token) const; // {} when unknown
  void logoutToken(const QString &token);

  // --- sessions / messages ------------------------------------------------
  // Creates the row if missing and touches updated_at. Returns false if SQL
  // is unavailable.
  bool ensureSession(const QString &id, const QString &userId, const QString &projectId,
                     const QString &title, const QString &model);
  QJsonArray sessions(const QString &userId, const QString &projectId, const QString &search,
                      int limit = 100) const;
  QJsonObject session(const QString &id, const QString &userId) const; // {} when unknown
  bool updateSession(const QString &id, const QString &userId, const QJsonObject &patch);
  bool deleteSession(const QString &id, const QString &userId);
  void appendMessage(const QString &sessionId, const QString &role, const QString &content,
                     const QString &model = QString());

  // --- projects ------------------------------------------------------------
  QJsonArray projects(const QString &userId) const;
  QString createProject(const QString &userId, const QString &name, const QString &description);
  bool deleteProject(const QString &id, const QString &userId);

  // --- skills (per user; "local" for guests) -------------------------------
  QVector<StoredSkill> skills(const QString &userId) const;
  bool upsertSkill(const QString &userId, const QString &name, const QString &description,
                   const QString &body);
  bool removeSkill(const QString &userId, const QString &name);

  // --- MCP server configs (per user) ---------------------------------------
  QJsonArray mcpServers(const QString &userId) const;
  QJsonObject upsertMcpServer(const QString &userId, const QJsonObject &config);
  bool removeMcpServer(const QString &id, const QString &userId);
  QVector<StoredMcpServer> mcpServerList(const QString &userId) const;

  // --- artifacts -------------------------------------------------------------
  QJsonArray artifacts(const QString &userId, const QString &sessionId) const;
  QJsonObject upsertArtifact(const QString &userId, const QJsonObject &artifact);
  bool removeArtifact(const QString &id, const QString &userId);

  // --- files -----------------------------------------------------------------
  QString saveFile(const StoredFile &file);
  bool fileBytes(const QString &id, const QString &userId, StoredFile *out) const;
  QJsonArray files(const QString &userId, const QString &sessionId) const;

  // --- memory (Neo4j first, SQL fallback) ------------------------------------
  void rememberFact(const QString &userId, const QString &fact);
  QJsonArray memoryFacts(const QString &userId) const;
  bool removeFact(const QString &userId, const QString &fact);
  void clearFacts(const QString &userId);

private:
  QString connectionName_;
  QString driverName_;
  bool sqlReady_ = false;
  bool neo4jReady_ = false;
  QString neo4jUrl_;
  QString neo4jAuth_;

  // In-memory mirrors used only when no SQL driver is available at all, so
  // the server still answers (nothing survives a restart in that mode).
  bool memoryMode_ = false;
  mutable QJsonArray memUsers_;
  mutable QJsonArray memTokens_;
  mutable QJsonArray memSessions_;
  mutable QJsonArray memMessages_;
  mutable QJsonArray memProjects_;
  mutable QJsonArray memSkills_;
  mutable QJsonArray memMcp_;
  mutable QJsonArray memArtifacts_;
  mutable QJsonArray memFiles_;
  mutable QJsonArray memFacts_;
};

} // namespace lcweb
