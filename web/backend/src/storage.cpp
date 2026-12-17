#include "storage.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QEventLoop>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QTimer>
#include <QUuid>

namespace lcweb {

namespace {

QString nowIso()
{
  return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}

QString newId()
{
  return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QString hashPassword(const QString &salt, const QString &password)
{
  QByteArray data = (salt + QLatin1Char(u'\x1f') + password).toUtf8();
  for (int i = 0; i < 1000; ++i)
    data = QCryptographicHash::hash(data, QCryptographicHash::Sha256);
  return QString::fromLatin1(data.toHex());
}

QString hashToken(const QString &token)
{
  return QString::fromLatin1(
      QCryptographicHash::hash(token.toUtf8(), QCryptographicHash::Sha256).toHex());
}

QNetworkAccessManager &neo4jNetwork()
{
  static QNetworkAccessManager manager;
  return manager;
}

// Best-effort synchronous Neo4j HTTP query; {} on any failure. Memory must
// never stall a chat, hence the short timeout.
QJsonObject neo4jQuery(const QString &url, const QString &auth, const QString &statement,
                       const QJsonObject &params)
{
  if (url.isEmpty() || auth.isEmpty()) return {};
  QNetworkRequest request{QUrl(url + QStringLiteral("/db/neo4j/tx/commit"))};
  request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
  request.setRawHeader("Authorization", "Basic " + auth.toUtf8().toBase64());
  const QJsonObject body{{QStringLiteral("statements"),
                          QJsonArray{QJsonObject{{QStringLiteral("statement"), statement},
                                                 {QStringLiteral("parameters"), params}}}}};
  QNetworkReply *reply = neo4jNetwork().post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
  QEventLoop loop;
  QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
  QTimer::singleShot(2500, &loop, &QEventLoop::quit);
  loop.exec();
  const QJsonObject result = QJsonDocument::fromJson(reply->readAll()).object();
  reply->deleteLater();
  return result;
}

QJsonArray neo4jRows(const QJsonObject &result)
{
  QJsonArray rows;
  const QJsonArray results = result.value(QStringLiteral("results")).toArray();
  if (results.isEmpty()) return rows;
  for (const QJsonValue &row : results.first().toObject().value(QStringLiteral("data")).toArray())
    rows.append(row.toObject().value(QStringLiteral("row")).toArray());
  return rows;
}

bool execSql(QSqlDatabase db, const QString &sql)
{
  QSqlQuery query(db);
  if (!query.exec(sql)) {
    qWarning("lazycoder-web-backend: SQL failed (%s): %s",
             qPrintable(sql.left(80)), qPrintable(query.lastError().text()));
    return false;
  }
  return true;
}

void ensureColumn(QSqlDatabase db, const QString &table, const QString &column,
                  const QString &decl, bool isPostgres)
{
  if (isPostgres) {
    execSql(db, QStringLiteral("ALTER TABLE %1 ADD COLUMN IF NOT EXISTS %2 %3")
                  .arg(table, column, decl));
    return;
  }
  QSqlQuery query(db);
  query.prepare(QStringLiteral("PRAGMA table_info(%1)").arg(table));
  if (!query.exec()) return;
  const QSqlRecord record = query.record();
  while (query.next()) {
    if (query.value(1).toString() == column) return;
  }
  Q_UNUSED(record);
  execSql(db, QStringLiteral("ALTER TABLE %1 ADD COLUMN %2 %3").arg(table, column, decl));
}

void createSchema(QSqlDatabase db, bool isPostgres)
{
  const QStringList tables = {
      QStringLiteral("CREATE TABLE IF NOT EXISTS users ("
                     "id TEXT PRIMARY KEY, name TEXT, email TEXT UNIQUE, pass_salt TEXT, "
                     "pass_hash TEXT, created_at TEXT)"),
      QStringLiteral("CREATE TABLE IF NOT EXISTS auth_tokens ("
                     "token_hash TEXT PRIMARY KEY, user_id TEXT REFERENCES users(id) ON DELETE CASCADE, "
                     "created_at TEXT)"),
      QStringLiteral("CREATE TABLE IF NOT EXISTS projects ("
                     "id TEXT PRIMARY KEY, user_id TEXT, name TEXT, description TEXT, "
                     "created_at TEXT, updated_at TEXT)"),
      QStringLiteral("CREATE TABLE IF NOT EXISTS sessions ("
                     "id TEXT PRIMARY KEY, user_id TEXT, project_id TEXT, title TEXT, model TEXT, "
                     "starred INTEGER DEFAULT 0, created_at TEXT, updated_at TEXT)"),
      QStringLiteral("CREATE TABLE IF NOT EXISTS messages ("
                     "id TEXT PRIMARY KEY, session_id TEXT REFERENCES sessions(id) ON DELETE CASCADE, "
                     "role TEXT, content TEXT, model TEXT, created_at TEXT)"),
      QStringLiteral("CREATE TABLE IF NOT EXISTS skills ("
                     "user_id TEXT, name TEXT, description TEXT, body TEXT, updated_at TEXT, "
                     "PRIMARY KEY (user_id, name))"),
      QStringLiteral("CREATE TABLE IF NOT EXISTS mcp_servers ("
                     "id TEXT PRIMARY KEY, user_id TEXT, name TEXT, transport TEXT, command TEXT, "
                     "args_json TEXT, url TEXT, env_json TEXT, enabled INTEGER DEFAULT 1, "
                     "created_at TEXT, updated_at TEXT)"),
      QStringLiteral("CREATE TABLE IF NOT EXISTS artifacts ("
                     "id TEXT PRIMARY KEY, user_id TEXT, session_id TEXT, title TEXT, kind TEXT, "
                     "content TEXT, created_at TEXT, updated_at TEXT)"),
      QStringLiteral("CREATE TABLE IF NOT EXISTS files ("
                     "id TEXT PRIMARY KEY, user_id TEXT, session_id TEXT, name TEXT, mime TEXT, "
                     "data BYTEA, created_at TEXT)"),
      QStringLiteral("CREATE TABLE IF NOT EXISTS memory_facts ("
                     "user_id TEXT, fact TEXT, created_at TEXT)"),
  };
  for (const QString &sql : tables) execSql(db, sql);
  // Tolerate databases created by the original starter schema.
  ensureColumn(db, QStringLiteral("sessions"), QStringLiteral("user_id"), QStringLiteral("TEXT"), isPostgres);
  ensureColumn(db, QStringLiteral("sessions"), QStringLiteral("project_id"), QStringLiteral("TEXT"), isPostgres);
  ensureColumn(db, QStringLiteral("sessions"), QStringLiteral("model"), QStringLiteral("TEXT"), isPostgres);
  ensureColumn(db, QStringLiteral("sessions"), QStringLiteral("starred"), QStringLiteral("INTEGER DEFAULT 0"), isPostgres);
  ensureColumn(db, QStringLiteral("sessions"), QStringLiteral("updated_at"), QStringLiteral("TEXT"), isPostgres);
  ensureColumn(db, QStringLiteral("messages"), QStringLiteral("model"), QStringLiteral("TEXT"), isPostgres);
  ensureColumn(db, QStringLiteral("skills"), QStringLiteral("description"), QStringLiteral("TEXT"), isPostgres);
}

QJsonObject rowToSession(QSqlQuery &query)
{
  return QJsonObject{{QStringLiteral("id"), query.value(0).toString()},
                     {QStringLiteral("user_id"), query.value(1).toString()},
                     {QStringLiteral("project_id"), query.value(2).toString()},
                     {QStringLiteral("title"), query.value(3).toString()},
                     {QStringLiteral("model"), query.value(4).toString()},
                     {QStringLiteral("starred"), query.value(5).toInt() != 0},
                     {QStringLiteral("created_at"), query.value(6).toString()},
                     {QStringLiteral("updated_at"), query.value(7).toString()}};
}

const char *kSessionCols =
    "id, user_id, project_id, title, model, starred, created_at, updated_at";

} // namespace

Storage::Storage()
{
  QString pg = qEnvironmentVariable("LAZYCODER_WEB_PG").trimmed();
  bool isPostgres = false;
  connectionName_ = QStringLiteral("lazycoderweb-") + newId();

  auto openDb = [&](const QString &driver, const QString &databaseName,
                      const std::function<void(QSqlDatabase &)> &configure) {
    QSqlDatabase db = QSqlDatabase::addDatabase(driver, connectionName_);
    db.setDatabaseName(databaseName);
    configure(db);
    if (!db.open()) {
      qWarning("lazycoder-web-backend: cannot open %s database: %s",
               qPrintable(driver), qPrintable(db.lastError().text()));
      return QSqlDatabase();
    }
    return db;
  };

  if (!pg.isEmpty() && QSqlDatabase::drivers().contains(QStringLiteral("QPSQL"))) {
    // Accept either "host=… port=… dbname=… user=… password=…" or a URL.
    if (pg.startsWith(QStringLiteral("postgres://")) || pg.startsWith(QStringLiteral("postgresql://"))) {
      const QUrl url(pg);
      const QString host = url.host();
      const int port = url.port() > 0 ? url.port() : 5432;
      const QString dbName = url.path().mid(1).isEmpty() ? QStringLiteral("lazycoderweb") : url.path().mid(1);
      const QString user = url.userName();
      const QString pass = url.password();
      QSqlDatabase db = openDb(QStringLiteral("QPSQL"), dbName, [&](QSqlDatabase &d) {
        d.setHostName(host);
        d.setPort(port);
        d.setUserName(user);
        d.setPassword(pass);
      });
      if (db.isValid()) { sqlReady_ = true; isPostgres = true; driverName_ = QStringLiteral("QPSQL"); }
    } else {
      QString dbName = QStringLiteral("lazycoderweb");
      QHash<QString, QString> fields;
      for (const QString &part : pg.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        const int eq = part.indexOf(QLatin1Char('='));
        if (eq > 0) fields[part.left(eq)] = part.mid(eq + 1);
      }
      if (fields.value(QStringLiteral("dbname")).isEmpty())
        fields[QStringLiteral("dbname")] = dbName;
      QSqlDatabase db = openDb(QStringLiteral("QPSQL"), fields.value(QStringLiteral("dbname")),
                              [&](QSqlDatabase &d) {
        d.setHostName(fields.value(QStringLiteral("host"), QStringLiteral("localhost")));
        d.setPort(fields.value(QStringLiteral("port"), QStringLiteral("5432")).toInt());
        d.setUserName(fields.value(QStringLiteral("user")));
        d.setPassword(fields.value(QStringLiteral("password")));
      });
      if (db.isValid()) { sqlReady_ = true; isPostgres = true; driverName_ = QStringLiteral("QPSQL"); }
    }
    if (!sqlReady_)
      QSqlDatabase::removeDatabase(connectionName_);
  } else if (!pg.isEmpty()) {
    qWarning("lazycoder-web-backend: LAZYCODER_WEB_PG set but QPSQL driver unavailable; "
             "falling back to SQLite (install libqt6sql6-psql for PostgreSQL)");
  }

  if (!sqlReady_) {
    const QString sqlitePath = qEnvironmentVariable("LAZYCODER_WEB_SQLITE", QStringLiteral("lazycoderweb.sqlite"));
    QSqlDatabase db = openDb(QStringLiteral("QSQLITE"), sqlitePath, [](QSqlDatabase &) {});
    if (db.isValid()) {
      sqlReady_ = true;
      driverName_ = QStringLiteral("QSQLITE");
      execSql(db, QStringLiteral("PRAGMA foreign_keys = ON"));
    } else {
      QSqlDatabase::removeDatabase(connectionName_);
      connectionName_ += QStringLiteral("-mem");
      QSqlDatabase mem = openDb(QStringLiteral("QSQLITE"), QStringLiteral(":memory:"), [](QSqlDatabase &) {});
      if (mem.isValid()) {
        sqlReady_ = true;
        driverName_ = QStringLiteral("QSQLITE-memory");
      }
    }
  }

  if (sqlReady_)
    createSchema(QSqlDatabase::database(connectionName_), isPostgres);

  neo4jUrl_ = qEnvironmentVariable("LAZYCODER_WEB_NEO4J_URL").trimmed();
  while (neo4jUrl_.endsWith(QLatin1Char('/'))) neo4jUrl_.chop(1);
  neo4jAuth_ = qEnvironmentVariable("LAZYCODER_WEB_NEO4J_AUTH");
  // Accept "user:password" or "neo4j:password" given as NEO4J_USER/_PASSWORD too.
  if (neo4jAuth_.isEmpty()) {
    const QString user = qEnvironmentVariable("LAZYCODER_WEB_NEO4J_USER", QStringLiteral("neo4j"));
    const QString pass = qEnvironmentVariable("LAZYCODER_WEB_NEO4J_PASSWORD");
    if (!pass.isEmpty()) neo4jAuth_ = user + QLatin1Char(':') + pass;
  }
  neo4jReady_ = !neo4jUrl_.isEmpty() && !neo4jAuth_.isEmpty();
  qInfo("lazycoder-web-backend: storage driver=%s sql=%d neo4j=%d",
        qPrintable(driverName_), int(sqlReady_), int(neo4jReady_));
}

Storage::~Storage()
{
  if (!connectionName_.isEmpty() && QSqlDatabase::contains(connectionName_)) {
    { QSqlDatabase db = QSqlDatabase::database(connectionName_, false); db.close(); }
    QSqlDatabase::removeDatabase(connectionName_);
  }
}

QString Storage::status() const
{
  return QStringLiteral("sql: ") + driverName_
      + QStringLiteral(" · memory: ") + (neo4jReady_ ? QStringLiteral("neo4j") : QStringLiteral("sql"));
}

QJsonObject Storage::statusJson() const
{
  return QJsonObject{{QStringLiteral("sql_ready"), sqlReady_},
                     {QStringLiteral("driver"), driverName_},
                     {QStringLiteral("database"), driverName_ == QLatin1String("QPSQL")
                                                     ? QStringLiteral("lazycoderweb") : driverName_},
                     {QStringLiteral("neo4j"), neo4jReady_}};
}

// --- users -------------------------------------------------------------------

QJsonObject Storage::registerUser(const QString &name, const QString &email, const QString &password)
{
  if (!sqlReady_) return QJsonObject{{QStringLiteral("error"), QStringLiteral("storage unavailable")}};
  const QString cleanEmail = email.trimmed().toLower();
  if (cleanEmail.isEmpty() || password.isEmpty())
    return QJsonObject{{QStringLiteral("error"), QStringLiteral("email and password are required")}};
  const QString id = newId();
  const QString salt = newId();
  QSqlDatabase db = QSqlDatabase::database(connectionName_);
  QSqlQuery query(db);
  query.prepare(QStringLiteral("INSERT INTO users (id, name, email, pass_salt, pass_hash, created_at) "
                               "VALUES (:id, :n, :e, :s, :h, :c)"));
  query.bindValue(QStringLiteral(":id"), id);
  query.bindValue(QStringLiteral(":n"), name.trimmed().isEmpty() ? cleanEmail : name.trimmed());
  query.bindValue(QStringLiteral(":e"), cleanEmail);
  query.bindValue(QStringLiteral(":s"), salt);
  query.bindValue(QStringLiteral(":h"), hashPassword(salt, password));
  query.bindValue(QStringLiteral(":c"), nowIso());
  if (!query.exec())
    return QJsonObject{{QStringLiteral("error"), QStringLiteral("email already registered")}};
  const QString token = newId() + newId();
  QSqlQuery tokenQuery(db);
  tokenQuery.prepare(QStringLiteral("INSERT INTO auth_tokens (token_hash, user_id, created_at) VALUES (:t, :u, :c)"));
  tokenQuery.bindValue(QStringLiteral(":t"), hashToken(token));
  tokenQuery.bindValue(QStringLiteral(":u"), id);
  tokenQuery.bindValue(QStringLiteral(":c"), nowIso());
  tokenQuery.exec();
  QJsonObject user = userForToken(token);
  user[QStringLiteral("token")] = token;
  return user;
}

QJsonObject Storage::loginUser(const QString &email, const QString &password)
{
  if (!sqlReady_) return QJsonObject{{QStringLiteral("error"), QStringLiteral("storage unavailable")}};
  QSqlDatabase db = QSqlDatabase::database(connectionName_);
  QSqlQuery query(db);
  query.prepare(QStringLiteral("SELECT id, pass_salt, pass_hash FROM users WHERE email = :e"));
  query.bindValue(QStringLiteral(":e"), email.trimmed().toLower());
  if (!query.exec() || !query.next())
    return QJsonObject{{QStringLiteral("error"), QStringLiteral("invalid email or password")}};
  const QString id = query.value(0).toString();
  if (hashPassword(query.value(1).toString(), password) != query.value(2).toString())
    return QJsonObject{{QStringLiteral("error"), QStringLiteral("invalid email or password")}};
  const QString token = newId() + newId();
  QSqlQuery tokenQuery(db);
  tokenQuery.prepare(QStringLiteral("INSERT INTO auth_tokens (token_hash, user_id, created_at) VALUES (:t, :u, :c)"));
  tokenQuery.bindValue(QStringLiteral(":t"), hashToken(token));
  tokenQuery.bindValue(QStringLiteral(":u"), id);
  tokenQuery.bindValue(QStringLiteral(":c"), nowIso());
  tokenQuery.exec();
  QJsonObject user = userForToken(token);
  user[QStringLiteral("token")] = token;
  return user;
}

QJsonObject Storage::userForToken(const QString &token) const
{
  if (!sqlReady_ || token.trimmed().isEmpty()) return {};
  QSqlDatabase db = QSqlDatabase::database(connectionName_);
  QSqlQuery query(db);
  query.prepare(QStringLiteral("SELECT u.id, u.name, u.email FROM auth_tokens t "
                               "JOIN users u ON u.id = t.user_id WHERE t.token_hash = :t"));
  query.bindValue(QStringLiteral(":t"), hashToken(token.trimmed()));
  if (query.exec() && query.next()) {
    return QJsonObject{{QStringLiteral("id"), query.value(0).toString()},
                       {QStringLiteral("name"), query.value(1).toString()},
                       {QStringLiteral("email"), query.value(2).toString()}};
  }
  return {};
}

void Storage::logoutToken(const QString &token)
{
  if (!sqlReady_) return;
  QSqlQuery query(QSqlDatabase::database(connectionName_));
  query.prepare(QStringLiteral("DELETE FROM auth_tokens WHERE token_hash = :t"));
  query.bindValue(QStringLiteral(":t"), hashToken(token.trimmed()));
  query.exec();
}

// --- sessions / messages -------------------------------------------------------

bool Storage::ensureSession(const QString &id, const QString &userId, const QString &projectId,
                            const QString &title, const QString &model)
{
  if (!sqlReady_ || id.isEmpty()) return false;
  QSqlDatabase db = QSqlDatabase::database(connectionName_);
  QSqlQuery check(db);
  check.prepare(QStringLiteral("SELECT id FROM sessions WHERE id = :id"));
  check.bindValue(QStringLiteral(":id"), id);
  if (check.exec() && check.next()) {
    QSqlQuery touch(db);
    touch.prepare(QStringLiteral("UPDATE sessions SET updated_at = :c WHERE id = :id"));
    touch.bindValue(QStringLiteral(":c"), nowIso());
    touch.bindValue(QStringLiteral(":id"), id);
    touch.exec();
    return true;
  }
  QSqlQuery query(db);
  query.prepare(QStringLiteral("INSERT INTO sessions (id, user_id, project_id, title, model, starred, "
                               "created_at, updated_at) VALUES (:id, :u, :p, :t, :m, 0, :c, :c)"));
  query.bindValue(QStringLiteral(":id"), id);
  query.bindValue(QStringLiteral(":u"), userId);
  query.bindValue(QStringLiteral(":p"), projectId.isEmpty() ? QVariant() : projectId);
  query.bindValue(QStringLiteral(":t"), title.left(80));
  query.bindValue(QStringLiteral(":m"), model);
  query.bindValue(QStringLiteral(":c"), nowIso());
  return query.exec();
}

QJsonArray Storage::sessions(const QString &userId, const QString &projectId, const QString &search,
                             int limit) const
{
  QJsonArray out;
  if (!sqlReady_) return out;
  QSqlDatabase db = QSqlDatabase::database(connectionName_);
  QSqlQuery query(db);
  QString sql = QStringLiteral("SELECT ") + QLatin1String(kSessionCols)
      + QStringLiteral(" FROM sessions WHERE user_id = :u");
  if (projectId == QLatin1String("*none*"))
    sql += QStringLiteral(" AND (project_id IS NULL OR project_id = '')");
  else if (!projectId.isEmpty())
    sql += QStringLiteral(" AND project_id = :p");
  if (!search.trimmed().isEmpty())
    sql += QStringLiteral(" AND LOWER(title) LIKE :s");
  sql += QStringLiteral(" ORDER BY starred DESC, updated_at DESC LIMIT :limit");
  query.prepare(sql);
  query.bindValue(QStringLiteral(":u"), userId);
  if (!projectId.isEmpty() && projectId != QLatin1String("*none*"))
    query.bindValue(QStringLiteral(":p"), projectId);
  if (!search.trimmed().isEmpty())
    query.bindValue(QStringLiteral(":s"), QStringLiteral("%") + search.trimmed().toLower() + QLatin1Char('%'));
  query.bindValue(QStringLiteral(":limit"), limit);
  if (query.exec()) {
    while (query.next()) out.append(rowToSession(query));
  }
  return out;
}

QJsonObject Storage::session(const QString &id, const QString &userId) const
{
  if (!sqlReady_) return {};
  QSqlDatabase db = QSqlDatabase::database(connectionName_);
  QSqlQuery query(db);
  query.prepare(QStringLiteral("SELECT ") + QLatin1String(kSessionCols)
                + QStringLiteral(" FROM sessions WHERE id = :id AND user_id = :u"));
  query.bindValue(QStringLiteral(":id"), id);
  query.bindValue(QStringLiteral(":u"), userId);
  if (!query.exec() || !query.next()) return {};
  QJsonObject object = rowToSession(query);
  QJsonArray messages;
  QSqlQuery msg(db);
  msg.prepare(QStringLiteral("SELECT role, content, model, created_at FROM messages "
                             "WHERE session_id = :id ORDER BY created_at ASC"));
  msg.bindValue(QStringLiteral(":id"), id);
  if (msg.exec()) {
    while (msg.next()) {
      messages.append(QJsonObject{{QStringLiteral("role"), msg.value(0).toString()},
                                  {QStringLiteral("content"), msg.value(1).toString()},
                                  {QStringLiteral("model"), msg.value(2).toString()},
                                  {QStringLiteral("created_at"), msg.value(3).toString()}});
    }
  }
  object[QStringLiteral("messages")] = messages;
  return object;
}

bool Storage::updateSession(const QString &id, const QString &userId, const QJsonObject &patch)
{
  if (!sqlReady_) return false;
  QSqlDatabase db = QSqlDatabase::database(connectionName_);
  const QStringList keys = {QStringLiteral("title"), QStringLiteral("model"), QStringLiteral("project_id")};
  for (const QString &key : keys) {
    if (!patch.contains(key)) continue;
    QSqlQuery query(db);
    query.prepare(QStringLiteral("UPDATE sessions SET %1 = :v, updated_at = :c WHERE id = :id AND user_id = :u").arg(key));
    const QVariant value = patch.value(key).isNull() ? QVariant() : patch.value(key).toVariant();
    query.bindValue(QStringLiteral(":v"), value);
    query.bindValue(QStringLiteral(":c"), nowIso());
    query.bindValue(QStringLiteral(":id"), id);
    query.bindValue(QStringLiteral(":u"), userId);
    if (!query.exec()) return false;
  }
  if (patch.contains(QStringLiteral("starred"))) {
    QSqlQuery query(db);
    query.prepare(QStringLiteral("UPDATE sessions SET starred = :v, updated_at = :c WHERE id = :id AND user_id = :u"));
    query.bindValue(QStringLiteral(":v"), patch.value(QStringLiteral("starred")).toBool() ? 1 : 0);
    query.bindValue(QStringLiteral(":c"), nowIso());
    query.bindValue(QStringLiteral(":id"), id);
    query.bindValue(QStringLiteral(":u"), userId);
    if (!query.exec()) return false;
  }
  return true;
}

bool Storage::deleteSession(const QString &id, const QString &userId)
{
  if (!sqlReady_) return false;
  QSqlDatabase db = QSqlDatabase::database(connectionName_);
  QSqlQuery del(db);
  del.prepare(QStringLiteral("DELETE FROM messages WHERE session_id = :id"));
  del.bindValue(QStringLiteral(":id"), id);
  del.exec();
  QSqlQuery query(db);
  query.prepare(QStringLiteral("DELETE FROM sessions WHERE id = :id AND user_id = :u"));
  query.bindValue(QStringLiteral(":id"), id);
  query.bindValue(QStringLiteral(":u"), userId);
  return query.exec();
}

void Storage::appendMessage(const QString &sessionId, const QString &role, const QString &content,
                            const QString &model)
{
  if (!sqlReady_ || sessionId.isEmpty()) return;
  // Ensure the parent row exists (starter DBs / FK on): a message for an
  // unknown session creates a stub session rather than failing silently.
  ensureSession(sessionId, QStringLiteral("local"), QString(), QString(), model);
  QSqlDatabase db = QSqlDatabase::database(connectionName_);
  QSqlQuery query(db);
  query.prepare(QStringLiteral("INSERT INTO messages (id, session_id, role, content, model, created_at) "
                               "VALUES (:id, :s, :r, :c, :m, :t)"));
  query.bindValue(QStringLiteral(":id"), newId());
  query.bindValue(QStringLiteral(":s"), sessionId);
  query.bindValue(QStringLiteral(":r"), role);
  query.bindValue(QStringLiteral(":c"), content);
  query.bindValue(QStringLiteral(":m"), model);
  query.bindValue(QStringLiteral(":t"), nowIso());
  query.exec();
  QSqlQuery touch(db);
  touch.prepare(QStringLiteral("UPDATE sessions SET updated_at = :c WHERE id = :id"));
  touch.bindValue(QStringLiteral(":c"), nowIso());
  touch.bindValue(QStringLiteral(":id"), sessionId);
  touch.exec();
}

// --- projects --------------------------------------------------------------------

QJsonArray Storage::projects(const QString &userId) const
{
  QJsonArray out;
  if (!sqlReady_) return out;
  QSqlQuery query(QSqlDatabase::database(connectionName_));
  query.prepare(QStringLiteral("SELECT id, name, description, created_at, updated_at FROM projects "
                               "WHERE user_id = :u ORDER BY updated_at DESC"));
  query.bindValue(QStringLiteral(":u"), userId);
  if (query.exec()) {
    while (query.next()) {
      out.append(QJsonObject{{QStringLiteral("id"), query.value(0).toString()},
                             {QStringLiteral("name"), query.value(1).toString()},
                             {QStringLiteral("description"), query.value(2).toString()},
                             {QStringLiteral("created_at"), query.value(3).toString()},
                             {QStringLiteral("updated_at"), query.value(4).toString()}});
    }
  }
  return out;
}

QString Storage::createProject(const QString &userId, const QString &name, const QString &description)
{
  if (!sqlReady_ || name.trimmed().isEmpty()) return QString();
  const QString id = newId();
  QSqlQuery query(QSqlDatabase::database(connectionName_));
  query.prepare(QStringLiteral("INSERT INTO projects (id, user_id, name, description, created_at, updated_at) "
                               "VALUES (:id, :u, :n, :d, :c, :c)"));
  query.bindValue(QStringLiteral(":id"), id);
  query.bindValue(QStringLiteral(":u"), userId);
  query.bindValue(QStringLiteral(":n"), name.trimmed());
  query.bindValue(QStringLiteral(":d"), description);
  query.bindValue(QStringLiteral(":c"), nowIso());
  return query.exec() ? id : QString();
}

bool Storage::deleteProject(const QString &id, const QString &userId)
{
  if (!sqlReady_) return false;
  QSqlDatabase db = QSqlDatabase::database(connectionName_);
  QSqlQuery detach(db);
  detach.prepare(QStringLiteral("UPDATE sessions SET project_id = NULL WHERE project_id = :id AND user_id = :u"));
  detach.bindValue(QStringLiteral(":id"), id);
  detach.bindValue(QStringLiteral(":u"), userId);
  detach.exec();
  QSqlQuery query(db);
  query.prepare(QStringLiteral("DELETE FROM projects WHERE id = :id AND user_id = :u"));
  query.bindValue(QStringLiteral(":id"), id);
  query.bindValue(QStringLiteral(":u"), userId);
  return query.exec();
}

// --- skills ------------------------------------------------------------------------

QVector<StoredSkill> Storage::skills(const QString &userId) const
{
  QVector<StoredSkill> out;
  if (!sqlReady_) return out;
  QSqlQuery query(QSqlDatabase::database(connectionName_));
  query.prepare(QStringLiteral("SELECT name, description, body FROM skills WHERE user_id = :u "
                               "ORDER BY name ASC"));
  query.bindValue(QStringLiteral(":u"), userId);
  if (query.exec()) {
    while (query.next())
      out.append({query.value(0).toString(), query.value(1).toString(), query.value(2).toString()});
  }
  return out;
}

bool Storage::upsertSkill(const QString &userId, const QString &name, const QString &description,
                          const QString &body)
{
  if (!sqlReady_ || name.trimmed().isEmpty()) return false;
  QSqlQuery query(QSqlDatabase::database(connectionName_));
  query.prepare(QStringLiteral("INSERT INTO skills (user_id, name, description, body, updated_at) "
                               "VALUES (:u, :n, :d, :b, :c) "
                               "ON CONFLICT (user_id, name) DO UPDATE SET description = :d, "
                               "body = :b, updated_at = :c"));
  query.bindValue(QStringLiteral(":u"), userId);
  query.bindValue(QStringLiteral(":n"), name.trimmed());
  query.bindValue(QStringLiteral(":d"), description);
  query.bindValue(QStringLiteral(":b"), body);
  query.bindValue(QStringLiteral(":c"), nowIso());
  return query.exec();
}

bool Storage::removeSkill(const QString &userId, const QString &name)
{
  if (!sqlReady_) return false;
  QSqlQuery query(QSqlDatabase::database(connectionName_));
  query.prepare(QStringLiteral("DELETE FROM skills WHERE user_id = :u AND name = :n"));
  query.bindValue(QStringLiteral(":u"), userId);
  query.bindValue(QStringLiteral(":n"), name);
  return query.exec();
}

// --- MCP configs ---------------------------------------------------------------------

QJsonArray Storage::mcpServers(const QString &userId) const
{
  QJsonArray out;
  for (const StoredMcpServer &server : mcpServerList(userId)) {
    QJsonArray args;
    for (const QString &arg : server.args) args.append(arg);
    out.append(QJsonObject{{QStringLiteral("id"), server.id},
                           {QStringLiteral("name"), server.name},
                           {QStringLiteral("transport"), server.transport},
                           {QStringLiteral("command"), server.command},
                           {QStringLiteral("args"), args},
                           {QStringLiteral("url"), server.url},
                           {QStringLiteral("env"), server.env},
                           {QStringLiteral("enabled"), server.enabled}});
  }
  return out;
}

QVector<StoredMcpServer> Storage::mcpServerList(const QString &userId) const
{
  QVector<StoredMcpServer> out;
  if (!sqlReady_) return out;
  QSqlQuery query(QSqlDatabase::database(connectionName_));
  query.prepare(QStringLiteral("SELECT id, name, transport, command, args_json, url, env_json, enabled "
                               "FROM mcp_servers WHERE user_id = :u ORDER BY created_at ASC"));
  query.bindValue(QStringLiteral(":u"), userId);
  if (query.exec()) {
    while (query.next()) {
      StoredMcpServer server;
      server.id = query.value(0).toString();
      server.userId = userId;
      server.name = query.value(1).toString();
      server.transport = query.value(2).toString();
      server.command = query.value(3).toString();
      const QJsonArray args = QJsonDocument::fromJson(query.value(4).toByteArray()).array();
      for (const QJsonValue &arg : args) server.args.append(arg.toString());
      server.url = query.value(5).toString();
      server.env = QJsonDocument::fromJson(query.value(6).toByteArray()).object();
      server.enabled = query.value(7).toInt() != 0;
      out.append(server);
    }
  }
  return out;
}

QJsonObject Storage::upsertMcpServer(const QString &userId, const QJsonObject &config)
{
  if (!sqlReady_) return QJsonObject{{QStringLiteral("error"), QStringLiteral("storage unavailable")}};
  QString id = config.value(QStringLiteral("id")).toString();
  if (id.isEmpty()) id = newId();
  QJsonArray args;
  for (const QJsonValue &arg : config.value(QStringLiteral("args")).toArray()) args.append(arg.toString());
  QSqlQuery query(QSqlDatabase::database(connectionName_));
  query.prepare(QStringLiteral("INSERT INTO mcp_servers (id, user_id, name, transport, command, args_json, "
                               "url, env_json, enabled, created_at, updated_at) "
                               "VALUES (:id, :u, :n, :t, :c, :a, :url, :e, :en, :now, :now) "
                               "ON CONFLICT (id) DO UPDATE SET name = :n, transport = :t, command = :c, "
                               "args_json = :a, url = :url, env_json = :e, enabled = :en, updated_at = :now"));
  query.bindValue(QStringLiteral(":id"), id);
  query.bindValue(QStringLiteral(":u"), userId);
  query.bindValue(QStringLiteral(":n"), config.value(QStringLiteral("name")).toString());
  query.bindValue(QStringLiteral(":t"), config.value(QStringLiteral("transport")).toString(QStringLiteral("stdio")));
  query.bindValue(QStringLiteral(":c"), config.value(QStringLiteral("command")).toString());
  query.bindValue(QStringLiteral(":a"), QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact)));
  query.bindValue(QStringLiteral(":url"), config.value(QStringLiteral("url")).toString());
  query.bindValue(QStringLiteral(":e"), QString::fromUtf8(QJsonDocument(config.value(QStringLiteral("env")).toObject()).toJson(QJsonDocument::Compact)));
  query.bindValue(QStringLiteral(":en"), config.value(QStringLiteral("enabled")).toBool(true) ? 1 : 0);
  query.bindValue(QStringLiteral(":now"), nowIso());
  if (!query.exec()) return QJsonObject{{QStringLiteral("error"), QStringLiteral("could not save MCP server")}};
  QJsonObject saved = config;
  saved[QStringLiteral("id")] = id;
  return saved;
}

bool Storage::removeMcpServer(const QString &id, const QString &userId)
{
  if (!sqlReady_) return false;
  QSqlQuery query(QSqlDatabase::database(connectionName_));
  query.prepare(QStringLiteral("DELETE FROM mcp_servers WHERE id = :id AND user_id = :u"));
  query.bindValue(QStringLiteral(":id"), id);
  query.bindValue(QStringLiteral(":u"), userId);
  return query.exec();
}

// --- artifacts -------------------------------------------------------------------------

QJsonArray Storage::artifacts(const QString &userId, const QString &sessionId) const
{
  QJsonArray out;
  if (!sqlReady_) return out;
  QSqlDatabase db = QSqlDatabase::database(connectionName_);
  QSqlQuery query(db);
  QString sql = QStringLiteral("SELECT id, session_id, title, kind, content, created_at, updated_at "
                               "FROM artifacts WHERE user_id = :u");
  if (!sessionId.isEmpty()) sql += QStringLiteral(" AND session_id = :s");
  sql += QStringLiteral(" ORDER BY updated_at DESC");
  query.prepare(sql);
  query.bindValue(QStringLiteral(":u"), userId);
  if (!sessionId.isEmpty()) query.bindValue(QStringLiteral(":s"), sessionId);
  if (query.exec()) {
    while (query.next()) {
      out.append(QJsonObject{{QStringLiteral("id"), query.value(0).toString()},
                             {QStringLiteral("session_id"), query.value(1).toString()},
                             {QStringLiteral("title"), query.value(2).toString()},
                             {QStringLiteral("kind"), query.value(3).toString()},
                             {QStringLiteral("content"), query.value(4).toString()},
                             {QStringLiteral("created_at"), query.value(5).toString()},
                             {QStringLiteral("updated_at"), query.value(6).toString()}});
    }
  }
  return out;
}

QJsonObject Storage::upsertArtifact(const QString &userId, const QJsonObject &artifact)
{
  if (!sqlReady_) return QJsonObject{{QStringLiteral("error"), QStringLiteral("storage unavailable")}};
  QString id = artifact.value(QStringLiteral("id")).toString();
  if (id.isEmpty()) id = newId();
  QSqlQuery query(QSqlDatabase::database(connectionName_));
  query.prepare(QStringLiteral("INSERT INTO artifacts (id, user_id, session_id, title, kind, content, created_at, updated_at) "
                               "VALUES (:id, :u, :s, :t, :k, :c, :now, :now) "
                               "ON CONFLICT (id) DO UPDATE SET session_id = :s, title = :t, kind = :k, "
                               "content = :c, updated_at = :now"));
  query.bindValue(QStringLiteral(":id"), id);
  query.bindValue(QStringLiteral(":u"), userId);
  query.bindValue(QStringLiteral(":s"), artifact.value(QStringLiteral("session_id")).toString());
  query.bindValue(QStringLiteral(":t"), artifact.value(QStringLiteral("title")).toString());
  query.bindValue(QStringLiteral(":k"), artifact.value(QStringLiteral("kind")).toString());
  query.bindValue(QStringLiteral(":c"), artifact.value(QStringLiteral("content")).toString());
  query.bindValue(QStringLiteral(":now"), nowIso());
  if (!query.exec()) return QJsonObject{{QStringLiteral("error"), QStringLiteral("could not save artifact")}};
  QJsonObject saved = artifact;
  saved[QStringLiteral("id")] = id;
  return saved;
}

bool Storage::removeArtifact(const QString &id, const QString &userId)
{
  if (!sqlReady_) return false;
  QSqlQuery query(QSqlDatabase::database(connectionName_));
  query.prepare(QStringLiteral("DELETE FROM artifacts WHERE id = :id AND user_id = :u"));
  query.bindValue(QStringLiteral(":id"), id);
  query.bindValue(QStringLiteral(":u"), userId);
  return query.exec();
}

// --- files --------------------------------------------------------------------------------

QString Storage::saveFile(const StoredFile &file)
{
  if (!sqlReady_) return QString();
  const QString id = file.id.isEmpty() ? newId() : file.id;
  QSqlQuery query(QSqlDatabase::database(connectionName_));
  query.prepare(QStringLiteral("INSERT INTO files (id, user_id, session_id, name, mime, data, created_at) "
                               "VALUES (:id, :u, :s, :n, :m, :d, :c)"));
  query.bindValue(QStringLiteral(":id"), id);
  query.bindValue(QStringLiteral(":u"), file.userId);
  query.bindValue(QStringLiteral(":s"), file.sessionId.isEmpty() ? QVariant() : file.sessionId);
  query.bindValue(QStringLiteral(":n"), file.name);
  query.bindValue(QStringLiteral(":m"), file.mime);
  query.bindValue(QStringLiteral(":d"), file.bytes);
  query.bindValue(QStringLiteral(":c"), nowIso());
  return query.exec() ? id : QString();
}

bool Storage::fileBytes(const QString &id, const QString &userId, StoredFile *out) const
{
  if (!sqlReady_) return false;
  QSqlQuery query(QSqlDatabase::database(connectionName_));
  query.prepare(QStringLiteral("SELECT id, user_id, session_id, name, mime, data FROM files "
                               "WHERE id = :id AND user_id = :u"));
  query.bindValue(QStringLiteral(":id"), id);
  query.bindValue(QStringLiteral(":u"), userId);
  if (!query.exec() || !query.next()) return false;
  out->id = query.value(0).toString();
  out->userId = query.value(1).toString();
  out->sessionId = query.value(2).toString();
  out->name = query.value(3).toString();
  out->mime = query.value(4).toString();
  out->bytes = query.value(5).toByteArray();
  return true;
}

QJsonArray Storage::files(const QString &userId, const QString &sessionId) const
{
  QJsonArray out;
  if (!sqlReady_) return out;
  QSqlQuery query(QSqlDatabase::database(connectionName_));
  query.prepare(QStringLiteral("SELECT id, session_id, name, mime, created_at FROM files "
                               "WHERE user_id = :u AND session_id = :s ORDER BY created_at ASC"));
  query.bindValue(QStringLiteral(":u"), userId);
  query.bindValue(QStringLiteral(":s"), sessionId);
  if (query.exec()) {
    while (query.next()) {
      out.append(QJsonObject{{QStringLiteral("id"), query.value(0).toString()},
                             {QStringLiteral("session_id"), query.value(1).toString()},
                             {QStringLiteral("name"), query.value(2).toString()},
                             {QStringLiteral("mime"), query.value(3).toString()},
                             {QStringLiteral("created_at"), query.value(4).toString()}});
    }
  }
  return out;
}

// --- memory ---------------------------------------------------------------------------------

void Storage::rememberFact(const QString &userId, const QString &fact)
{
  const QString clean = fact.trimmed().left(500);
  if (clean.isEmpty()) return;
  if (neo4jReady_) {
    // Facts are scoped to their owner: the fact node key includes the user,
    // so one user's memory can never surface in another user's chat.
    neo4jQuery(neo4jUrl_, neo4jAuth_,
               QStringLiteral("MERGE (u:User {id: $user}) "
                              "MERGE (f:Fact {user: $user, text: $fact}) "
                              "ON CREATE SET f.created_at = datetime() "
                              "MERGE (u)-[:REMEMBERS]->(f)"),
               QJsonObject{{QStringLiteral("user"), userId}, {QStringLiteral("fact"), clean}});
    return;
  }
  if (!sqlReady_) return;
  QSqlQuery query(QSqlDatabase::database(connectionName_));
  query.prepare(QStringLiteral("INSERT INTO memory_facts (user_id, fact, created_at) VALUES (:u, :f, :c)"));
  query.bindValue(QStringLiteral(":u"), userId);
  query.bindValue(QStringLiteral(":f"), clean);
  query.bindValue(QStringLiteral(":c"), nowIso());
  query.exec();
}

QJsonArray Storage::memoryFacts(const QString &userId) const
{
  QJsonArray out;
  if (neo4jReady_) {
    const QJsonObject result = neo4jQuery(neo4jUrl_, neo4jAuth_,
        QStringLiteral("MATCH (u:User {id: $user})-[:REMEMBERS]->(f:Fact) "
                       "RETURN f.text AS text ORDER BY f.created_at DESC LIMIT 50"),
        QJsonObject{{QStringLiteral("user"), userId}});
    for (const QJsonValue &row : neo4jRows(result)) {
      if (!row.toArray().isEmpty()) out.append(row.toArray().first().toString());
    }
    return out;
  }
  if (!sqlReady_) return out;
  QSqlQuery query(QSqlDatabase::database(connectionName_));
  query.prepare(QStringLiteral("SELECT fact FROM memory_facts WHERE user_id = :u "
                               "ORDER BY created_at DESC LIMIT 50"));
  query.bindValue(QStringLiteral(":u"), userId);
  if (query.exec()) {
    while (query.next()) out.append(query.value(0).toString());
  }
  return out;
}

bool Storage::removeFact(const QString &userId, const QString &fact)
{
  if (neo4jReady_) {
    neo4jQuery(neo4jUrl_, neo4jAuth_,
               QStringLiteral("MATCH (u:User {id: $user})-[:REMEMBERS]->(f:Fact {user: $user, text: $fact}) "
                              "DETACH DELETE f"),
               QJsonObject{{QStringLiteral("user"), userId}, {QStringLiteral("fact"), fact}});
    return true;
  }
  if (!sqlReady_) return false;
  QSqlQuery query(QSqlDatabase::database(connectionName_));
  query.prepare(QStringLiteral("DELETE FROM memory_facts WHERE user_id = :u AND fact = :f"));
  query.bindValue(QStringLiteral(":u"), userId);
  query.bindValue(QStringLiteral(":f"), fact);
  return query.exec();
}

void Storage::clearFacts(const QString &userId)
{
  if (neo4jReady_) {
    neo4jQuery(neo4jUrl_, neo4jAuth_,
               QStringLiteral("MATCH (u:User {id: $user})-[:REMEMBERS]->(f:Fact) DETACH DELETE f"),
               QJsonObject{{QStringLiteral("user"), userId}});
  }
  if (sqlReady_) {
    QSqlQuery query(QSqlDatabase::database(connectionName_));
    query.prepare(QStringLiteral("DELETE FROM memory_facts WHERE user_id = :u"));
    query.bindValue(QStringLiteral(":u"), userId);
    query.exec();
  }
}

} // namespace lcweb
