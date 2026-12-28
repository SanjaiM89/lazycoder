#include "service/servicestore.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QUuid>
#include <QVariant>

namespace lazycoder::service {
namespace {

QString newId(const QString &prefix)
{
  return prefix + QLatin1Char('-') +
         QUuid::createUuid().toString(QUuid::WithoutBraces).left(12);
}

QJsonObject rowToJson(const QSqlQuery &q)
{
  QJsonObject out;
  const QSqlRecord rec = q.record();
  for (int i = 0; i < rec.count(); ++i) {
    const QVariant v = q.value(i);
    const QString name = rec.fieldName(i);
    if (!v.isValid() || v.isNull()) {
      out[name] = QJsonValue();
    } else if (v.typeId() == QMetaType::LongLong || v.typeId() == QMetaType::Int) {
      out[name] = double(v.toLongLong());
    } else if (v.typeId() == QMetaType::Double) {
      out[name] = v.toDouble();
    } else {
      out[name] = v.toString();
    }
  }
  return out;
}

void bindFields(QSqlQuery &q, const QJsonObject &fields, const QStringList &columns)
{
  for (const QString &col : columns) {
    if (!fields.contains(col)) {
      q.addBindValue(QVariant());
      continue;
    }
    const QJsonValue v = fields.value(col);
    if (v.isBool()) q.addBindValue(v.toBool() ? 1 : 0);
    else if (v.isDouble()) q.addBindValue(qint64(v.toDouble()));
    else if (v.isNull() || v.isUndefined()) q.addBindValue(QVariant());
    else q.addBindValue(v.toString());
  }
}

const QStringList kTaskColumns{
    QStringLiteral("title"), QStringLiteral("prompt"), QStringLiteral("project"),
    QStringLiteral("status"), QStringLiteral("session_id"), QStringLiteral("result"),
    QStringLiteral("error"), QStringLiteral("check_command"), QStringLiteral("check_output"),
    QStringLiteral("attempts"), QStringLiteral("created_at"), QStringLiteral("updated_at"),
    QStringLiteral("started_at"), QStringLiteral("finished_at"), QStringLiteral("origin"),
    QStringLiteral("agent_id"), QStringLiteral("schedule_id"), QStringLiteral("time_limit_sec"),
    QStringLiteral("deliver"), QStringLiteral("unread"), QStringLiteral("verified"),
    QStringLiteral("files_changed")};

const QStringList kApprovalColumns{
    QStringLiteral("task_id"), QStringLiteral("session_id"), QStringLiteral("kind"),
    QStringLiteral("description"), QStringLiteral("detail"), QStringLiteral("created_at"),
    QStringLiteral("expires_at"), QStringLiteral("status"), QStringLiteral("decided_by"),
    QStringLiteral("decided_at")};

const QStringList kScheduleColumns{
    QStringLiteral("name"), QStringLiteral("prompt"), QStringLiteral("project"),
    QStringLiteral("schedule"), QStringLiteral("enabled"), QStringLiteral("check_command"),
    QStringLiteral("time_limit_sec"), QStringLiteral("deliver"), QStringLiteral("agent_id"),
    QStringLiteral("last_run"), QStringLiteral("next_run"), QStringLiteral("created_at"),
    QStringLiteral("updated_at")};

const QStringList kAgentColumns{
    QStringLiteral("name"), QStringLiteral("instructions"), QStringLiteral("model"),
    QStringLiteral("tools"), QStringLiteral("time_limit_sec"), QStringLiteral("cost_limit_usd"),
    QStringLiteral("created_at"), QStringLiteral("updated_at")};

} // namespace

ServiceStore::ServiceStore(const QString &dbPath)
    : dbPath_(dbPath), connectionName_(QStringLiteral("lazycoderd-") +
                                       QUuid::createUuid().toString(QUuid::WithoutBraces))
{
}

ServiceStore::~ServiceStore()
{
  close();
}

QSqlDatabase ServiceStore::db() const
{
  return QSqlDatabase::database(connectionName_, false);
}

bool ServiceStore::exec(const QString &sql, QString *error)
{
  QSqlQuery q(db());
  if (q.exec(sql)) return true;
  if (error) *error = q.lastError().text();
  return false;
}

bool ServiceStore::open(QString *error)
{
  if (open_) return true;
  const QFileInfo info(dbPath_);
  if (info.absolutePath() != QLatin1String(":memory:") && !info.absolutePath().isEmpty())
    QDir().mkpath(info.absolutePath());
  QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName_);
  database.setDatabaseName(dbPath_);
  if (!database.open()) {
    if (error) *error = database.lastError().text();
    return false;
  }
  const QStringList schema{
      QStringLiteral("PRAGMA journal_mode=WAL"),
      QStringLiteral("CREATE TABLE IF NOT EXISTS tasks ("
                     "id TEXT PRIMARY KEY, title TEXT, prompt TEXT, project TEXT, status TEXT,"
                     "session_id TEXT, result TEXT, error TEXT, check_command TEXT,"
                     "check_output TEXT, attempts INTEGER DEFAULT 0, created_at INTEGER,"
                     "updated_at INTEGER, started_at INTEGER DEFAULT 0, finished_at INTEGER DEFAULT 0,"
                     "origin TEXT DEFAULT 'desktop', agent_id TEXT, schedule_id TEXT,"
                     "time_limit_sec INTEGER DEFAULT 0, deliver TEXT DEFAULT 'inbox',"
                     "unread INTEGER DEFAULT 1, verified INTEGER DEFAULT 0,"
                     "files_changed INTEGER DEFAULT 0)"),
      QStringLiteral("CREATE TABLE IF NOT EXISTS approvals ("
                     "id TEXT PRIMARY KEY, task_id TEXT, session_id TEXT, kind TEXT,"
                     "description TEXT, detail TEXT, created_at INTEGER, expires_at INTEGER,"
                     "status TEXT DEFAULT 'pending', decided_by TEXT, decided_at INTEGER DEFAULT 0)"),
      QStringLiteral("CREATE TABLE IF NOT EXISTS schedules ("
                     "id TEXT PRIMARY KEY, name TEXT, prompt TEXT, project TEXT, schedule TEXT,"
                     "enabled INTEGER DEFAULT 1, check_command TEXT, time_limit_sec INTEGER DEFAULT 0,"
                     "deliver TEXT DEFAULT 'inbox', agent_id TEXT, last_run INTEGER DEFAULT 0,"
                     "next_run INTEGER DEFAULT 0, created_at INTEGER, updated_at INTEGER)"),
      QStringLiteral("CREATE TABLE IF NOT EXISTS agents ("
                     "id TEXT PRIMARY KEY, name TEXT, instructions TEXT, model TEXT, tools TEXT,"
                     "time_limit_sec INTEGER DEFAULT 0, cost_limit_usd REAL DEFAULT 0,"
                     "created_at INTEGER, updated_at INTEGER)"),
      QStringLiteral("CREATE TABLE IF NOT EXISTS facts ("
                     "id TEXT PRIMARY KEY, project TEXT, text TEXT, source TEXT,"
                     "created_at INTEGER, updated_at INTEGER)"),
      QStringLiteral("CREATE TABLE IF NOT EXISTS skill_suggestions ("
                     "id TEXT PRIMARY KEY, task_id TEXT, title TEXT, body TEXT,"
                     "status TEXT DEFAULT 'pending', created_at INTEGER)"),
      QStringLiteral("CREATE TABLE IF NOT EXISTS projects ("
                     "root TEXT PRIMARY KEY, check_command TEXT, updated_at INTEGER)"),
      QStringLiteral("CREATE TABLE IF NOT EXISTS logs ("
                     "id INTEGER PRIMARY KEY AUTOINCREMENT, task_id TEXT, level TEXT,"
                     "message TEXT, at INTEGER)"),
      QStringLiteral("CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT)"),
      QStringLiteral("CREATE TABLE IF NOT EXISTS telegram_chats ("
                     "chat_id TEXT PRIMARY KEY, label TEXT, added_at INTEGER)"),
  };
  for (const QString &sql : schema) {
    QString e;
    if (!exec(sql, &e)) {
      if (error) *error = e;
      return false;
    }
  }
  open_ = true;
  return true;
}

void ServiceStore::close()
{
  if (!open_) return;
  open_ = false;
  {
    QSqlDatabase database = db();
    if (database.isOpen()) database.close();
  }
  QSqlDatabase::removeDatabase(connectionName_);
}

QString ServiceStore::meta(const QString &key, const QString &fallback) const
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("SELECT value FROM meta WHERE key=?"));
  q.addBindValue(key);
  if (!q.exec() || !q.next()) return fallback;
  return q.value(0).toString();
}

void ServiceStore::setMeta(const QString &key, const QString &value)
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("INSERT INTO meta(key,value) VALUES(?,?) "
                           "ON CONFLICT(key) DO UPDATE SET value=excluded.value"));
  q.addBindValue(key);
  q.addBindValue(value);
  q.exec();
}

// ------------------------------------------------------------------- tasks
QJsonObject ServiceStore::createTask(const QJsonObject &fields)
{
  QJsonObject row = fields;
  if (row.value(QStringLiteral("id")).toString().isEmpty())
    row[QStringLiteral("id")] = newId(QStringLiteral("task"));
  if (row.value(QStringLiteral("created_at")).toDouble() <= 0)
    row[QStringLiteral("created_at")] = double(QDateTime::currentMSecsSinceEpoch());
  row[QStringLiteral("updated_at")] = double(QDateTime::currentMSecsSinceEpoch());
  if (!row.contains(QStringLiteral("status")) || row.value(QStringLiteral("status")).toString().isEmpty())
    row[QStringLiteral("status")] = QStringLiteral("queued");
  if (!row.contains(QStringLiteral("unread"))) row[QStringLiteral("unread")] = 1;
  if (!row.contains(QStringLiteral("verified"))) row[QStringLiteral("verified")] = 0;
  if (!row.contains(QStringLiteral("attempts"))) row[QStringLiteral("attempts")] = 0;
  if (!row.contains(QStringLiteral("origin"))) row[QStringLiteral("origin")] = QStringLiteral("desktop");
  if (!row.contains(QStringLiteral("deliver"))) row[QStringLiteral("deliver")] = QStringLiteral("inbox");

  QStringList columns{QStringLiteral("id")};
  for (const QString &col : kTaskColumns) columns << col;
  QStringList placeholders;
  for (int i = 0; i < columns.size(); ++i) placeholders << QStringLiteral("?");
  QSqlQuery q(db());
  q.prepare(QStringLiteral("INSERT INTO tasks(%1) VALUES(%2)")
                .arg(columns.join(QStringLiteral(",")), placeholders.join(QStringLiteral(","))));
  bindFields(q, row, columns);
  if (!q.exec()) return {};
  return task(row.value(QStringLiteral("id")).toString());
}

QJsonObject ServiceStore::task(const QString &id) const
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("SELECT * FROM tasks WHERE id=?"));
  q.addBindValue(id);
  if (!q.exec() || !q.next()) return {};
  return rowToJson(q);
}

QVector<QJsonObject> ServiceStore::tasks(const QString &filter, const QString &project) const
{
  QSqlQuery q(db());
  QString sql = QStringLiteral("SELECT * FROM tasks");
  QStringList where;
  if (!project.isEmpty()) where << QStringLiteral("project=?");
  if (filter == QStringLiteral("inbox")) {
    where << QStringLiteral("(status IN ('waiting_approval','done','failed','cancelled','paused') "
                            "OR unread=1)");
  } else if (filter == QStringLiteral("waiting")) {
    where << QStringLiteral("status='waiting_approval'");
  } else if (filter == QStringLiteral("finished")) {
    where << QStringLiteral("status IN ('done','failed','cancelled','paused')");
  } else if (filter == QStringLiteral("active")) {
    where << QStringLiteral("status IN ('queued','running','waiting_approval','checking')");
  }
  if (!where.isEmpty()) sql += QStringLiteral(" WHERE ") + where.join(QStringLiteral(" AND "));
  sql += QStringLiteral(" ORDER BY updated_at DESC LIMIT 200");
  q.prepare(sql);
  if (!project.isEmpty()) q.addBindValue(project);
  QVector<QJsonObject> out;
  if (!q.exec()) return out;
  while (q.next()) out.append(rowToJson(q));
  return out;
}

bool ServiceStore::updateTask(const QString &id, const QJsonObject &fields)
{
  QJsonObject row = fields;
  if (!row.contains(QStringLiteral("updated_at")))
    row[QStringLiteral("updated_at")] = double(QDateTime::currentMSecsSinceEpoch());
  QStringList sets;
  QStringList cols;
  for (const QString &col : kTaskColumns) {
    if (!row.contains(col)) continue;
    sets << col + QStringLiteral("=?");
    cols << col;
  }
  if (sets.isEmpty()) return false;
  QSqlQuery q(db());
  q.prepare(QStringLiteral("UPDATE tasks SET %1 WHERE id=?").arg(sets.join(QStringLiteral(","))));
  bindFields(q, row, cols);
  q.addBindValue(id);
  return q.exec() && q.numRowsAffected() > 0;
}

int ServiceStore::recoverInterrupted()
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("UPDATE tasks SET status='paused', updated_at=?, "
                           "error='Paused when the service restarted' "
                           "WHERE status IN ('running','checking','waiting_approval')"));
  q.addBindValue(double(QDateTime::currentMSecsSinceEpoch()));
  if (!q.exec()) return 0;
  return q.numRowsAffected();
}

// --------------------------------------------------------------- approvals
QJsonObject ServiceStore::addApproval(const QJsonObject &fields)
{
  QJsonObject row = fields;
  if (row.value(QStringLiteral("id")).toString().isEmpty())
    row[QStringLiteral("id")] = newId(QStringLiteral("approval"));
  if (row.value(QStringLiteral("created_at")).toDouble() <= 0)
    row[QStringLiteral("created_at")] = double(QDateTime::currentMSecsSinceEpoch());
  if (!row.contains(QStringLiteral("status"))) row[QStringLiteral("status")] = QStringLiteral("pending");
  QStringList columns{QStringLiteral("id")};
  for (const QString &col : kApprovalColumns) columns << col;
  QStringList placeholders;
  for (int i = 0; i < columns.size(); ++i) placeholders << QStringLiteral("?");
  QSqlQuery q(db());
  q.prepare(QStringLiteral("INSERT INTO approvals(%1) VALUES(%2)")
                .arg(columns.join(QStringLiteral(",")), placeholders.join(QStringLiteral(","))));
  bindFields(q, row, columns);
  if (!q.exec()) return {};
  return approval(row.value(QStringLiteral("id")).toString());
}

QJsonObject ServiceStore::approval(const QString &id) const
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("SELECT * FROM approvals WHERE id=?"));
  q.addBindValue(id);
  if (!q.exec() || !q.next()) return {};
  return rowToJson(q);
}

QVector<QJsonObject> ServiceStore::approvals(const QString &status) const
{
  QSqlQuery q(db());
  if (status.isEmpty())
    q.prepare(QStringLiteral("SELECT * FROM approvals ORDER BY created_at DESC LIMIT 200"));
  else {
    q.prepare(QStringLiteral("SELECT * FROM approvals WHERE status=? ORDER BY created_at DESC LIMIT 200"));
    q.addBindValue(status);
  }
  QVector<QJsonObject> out;
  if (!q.exec()) return out;
  while (q.next()) out.append(rowToJson(q));
  return out;
}

bool ServiceStore::decideApproval(const QString &id, const QString &status, const QString &by, qint64 now)
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("UPDATE approvals SET status=?, decided_by=?, decided_at=? "
                           "WHERE id=? AND status='pending'"));
  q.addBindValue(status);
  q.addBindValue(by);
  q.addBindValue(double(now));
  q.addBindValue(id);
  return q.exec() && q.numRowsAffected() > 0;
}

int ServiceStore::expireApprovals(qint64 now)
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("UPDATE approvals SET status='denied', decided_by='expired', decided_at=? "
                           "WHERE status='pending' AND expires_at>0 AND expires_at<=?"));
  q.addBindValue(double(now));
  q.addBindValue(double(now));
  if (!q.exec()) return 0;
  return q.numRowsAffected();
}

// --------------------------------------------------------------- schedules
QJsonObject ServiceStore::saveSchedule(const QJsonObject &fields)
{
  QJsonObject row = fields;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (row.value(QStringLiteral("id")).toString().isEmpty())
    row[QStringLiteral("id")] = newId(QStringLiteral("schedule"));
  const bool existing = !schedule(row.value(QStringLiteral("id")).toString()).isEmpty();
  if (!existing) {
    row[QStringLiteral("created_at")] = double(now);
    if (!row.contains(QStringLiteral("next_run")))
      row[QStringLiteral("next_run")] = double(computeNextRun(row.value(QStringLiteral("schedule")).toString(),
                                                              now));
  }
  row[QStringLiteral("updated_at")] = double(now);
  if (!existing) {
    QStringList columns{QStringLiteral("id")};
    for (const QString &col : kScheduleColumns) columns << col;
    QStringList placeholders;
    for (int i = 0; i < columns.size(); ++i) placeholders << QStringLiteral("?");
    QSqlQuery q(db());
    q.prepare(QStringLiteral("INSERT INTO schedules(%1) VALUES(%2)")
                  .arg(columns.join(QStringLiteral(",")), placeholders.join(QStringLiteral(","))));
    bindFields(q, row, columns);
    if (!q.exec()) return {};
  } else {
    updateSchedule(row.value(QStringLiteral("id")).toString(), row);
  }
  return schedule(row.value(QStringLiteral("id")).toString());
}

QJsonObject ServiceStore::schedule(const QString &id) const
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("SELECT * FROM schedules WHERE id=?"));
  q.addBindValue(id);
  if (!q.exec() || !q.next()) return {};
  return rowToJson(q);
}

QVector<QJsonObject> ServiceStore::schedules() const
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("SELECT * FROM schedules ORDER BY created_at DESC"));
  QVector<QJsonObject> out;
  if (!q.exec()) return out;
  while (q.next()) out.append(rowToJson(q));
  return out;
}

bool ServiceStore::updateSchedule(const QString &id, const QJsonObject &fields)
{
  QJsonObject row = fields;
  if (!row.contains(QStringLiteral("updated_at")))
    row[QStringLiteral("updated_at")] = double(QDateTime::currentMSecsSinceEpoch());
  QStringList sets;
  QStringList cols;
  for (const QString &col : kScheduleColumns) {
    if (!row.contains(col)) continue;
    sets << col + QStringLiteral("=?");
    cols << col;
  }
  if (sets.isEmpty()) return false;
  QSqlQuery q(db());
  q.prepare(QStringLiteral("UPDATE schedules SET %1 WHERE id=?").arg(sets.join(QStringLiteral(","))));
  bindFields(q, row, cols);
  q.addBindValue(id);
  return q.exec() && q.numRowsAffected() > 0;
}

bool ServiceStore::deleteSchedule(const QString &id)
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("DELETE FROM schedules WHERE id=?"));
  q.addBindValue(id);
  return q.exec() && q.numRowsAffected() > 0;
}

QVector<QJsonObject> ServiceStore::dueSchedules(qint64 now) const
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("SELECT * FROM schedules WHERE enabled=1 AND next_run>0 AND next_run<=? "
                           "ORDER BY next_run ASC"));
  q.addBindValue(double(now));
  QVector<QJsonObject> out;
  if (!q.exec()) return out;
  while (q.next()) out.append(rowToJson(q));
  return out;
}

// ------------------------------------------------------------------ agents
QJsonObject ServiceStore::saveAgent(const QJsonObject &fields)
{
  QJsonObject row = fields;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (row.value(QStringLiteral("id")).toString().isEmpty())
    row[QStringLiteral("id")] = newId(QStringLiteral("agent"));
  const bool existing = !agent(row.value(QStringLiteral("id")).toString()).isEmpty();
  if (!existing) row[QStringLiteral("created_at")] = double(now);
  row[QStringLiteral("updated_at")] = double(now);
  if (!existing) {
    QStringList columns{QStringLiteral("id")};
    for (const QString &col : kAgentColumns) columns << col;
    QStringList placeholders;
    for (int i = 0; i < columns.size(); ++i) placeholders << QStringLiteral("?");
    QSqlQuery q(db());
    q.prepare(QStringLiteral("INSERT INTO agents(%1) VALUES(%2)")
                  .arg(columns.join(QStringLiteral(",")), placeholders.join(QStringLiteral(","))));
    bindFields(q, row, columns);
    if (!q.exec()) return {};
  } else {
    QStringList sets;
    QStringList cols;
    for (const QString &col : kAgentColumns) {
      if (!row.contains(col)) continue;
      sets << col + QStringLiteral("=?");
      cols << col;
    }
    if (!sets.isEmpty()) {
      QSqlQuery q(db());
      q.prepare(QStringLiteral("UPDATE agents SET %1 WHERE id=?").arg(sets.join(QStringLiteral(","))));
      bindFields(q, row, cols);
      q.addBindValue(row.value(QStringLiteral("id")).toString());
      q.exec();
    }
  }
  return agent(row.value(QStringLiteral("id")).toString());
}

QJsonObject ServiceStore::agent(const QString &id) const
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("SELECT * FROM agents WHERE id=?"));
  q.addBindValue(id);
  if (!q.exec() || !q.next()) return {};
  return rowToJson(q);
}

QVector<QJsonObject> ServiceStore::agents() const
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("SELECT * FROM agents ORDER BY name COLLATE NOCASE"));
  QVector<QJsonObject> out;
  if (!q.exec()) return out;
  while (q.next()) out.append(rowToJson(q));
  return out;
}

bool ServiceStore::deleteAgent(const QString &id)
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("DELETE FROM agents WHERE id=?"));
  q.addBindValue(id);
  return q.exec() && q.numRowsAffected() > 0;
}

// ------------------------------------------------------------------- facts
QJsonObject ServiceStore::saveFact(const QJsonObject &fields)
{
  QJsonObject row = fields;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (row.value(QStringLiteral("id")).toString().isEmpty()) {
    row[QStringLiteral("id")] = newId(QStringLiteral("fact"));
    row[QStringLiteral("created_at")] = double(now);
  }
  row[QStringLiteral("updated_at")] = double(now);
  QSqlQuery q(db());
  q.prepare(QStringLiteral("INSERT INTO facts(id,project,text,source,created_at,updated_at) "
                           "VALUES(?,?,?,?,?,?) ON CONFLICT(id) DO UPDATE SET "
                           "project=excluded.project, text=excluded.text, source=excluded.source, "
                           "updated_at=excluded.updated_at"));
  q.addBindValue(row.value(QStringLiteral("id")).toString());
  q.addBindValue(row.value(QStringLiteral("project")).toString());
  q.addBindValue(row.value(QStringLiteral("text")).toString());
  q.addBindValue(row.value(QStringLiteral("source")).toString());
  q.addBindValue(row.value(QStringLiteral("created_at")).toDouble());
  q.addBindValue(row.value(QStringLiteral("updated_at")).toDouble());
  if (!q.exec()) return {};
  QSqlQuery sel(db());
  sel.prepare(QStringLiteral("SELECT * FROM facts WHERE id=?"));
  sel.addBindValue(row.value(QStringLiteral("id")).toString());
  if (sel.exec() && sel.next()) return rowToJson(sel);
  return {};
}

QVector<QJsonObject> ServiceStore::facts(const QString &project) const
{
  QSqlQuery q(db());
  if (project.isEmpty())
    q.prepare(QStringLiteral("SELECT * FROM facts ORDER BY updated_at DESC LIMIT 500"));
  else {
    q.prepare(QStringLiteral("SELECT * FROM facts WHERE project=? OR project='' "
                             "ORDER BY updated_at DESC LIMIT 500"));
    q.addBindValue(project);
  }
  QVector<QJsonObject> out;
  if (!q.exec()) return out;
  while (q.next()) out.append(rowToJson(q));
  return out;
}

bool ServiceStore::deleteFact(const QString &id)
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("DELETE FROM facts WHERE id=?"));
  q.addBindValue(id);
  return q.exec() && q.numRowsAffected() > 0;
}

// --------------------------------------------------------- skill suggestions
QJsonObject ServiceStore::addSkillSuggestion(const QJsonObject &fields)
{
  QJsonObject row = fields;
  if (row.value(QStringLiteral("id")).toString().isEmpty())
    row[QStringLiteral("id")] = newId(QStringLiteral("skill"));
  if (row.value(QStringLiteral("created_at")).toDouble() <= 0)
    row[QStringLiteral("created_at")] = double(QDateTime::currentMSecsSinceEpoch());
  if (!row.contains(QStringLiteral("status"))) row[QStringLiteral("status")] = QStringLiteral("pending");
  QSqlQuery q(db());
  q.prepare(QStringLiteral("INSERT INTO skill_suggestions(id,task_id,title,body,status,created_at) "
                           "VALUES(?,?,?,?,?,?)"));
  q.addBindValue(row.value(QStringLiteral("id")).toString());
  q.addBindValue(row.value(QStringLiteral("task_id")).toString());
  q.addBindValue(row.value(QStringLiteral("title")).toString());
  q.addBindValue(row.value(QStringLiteral("body")).toString());
  q.addBindValue(row.value(QStringLiteral("status")).toString());
  q.addBindValue(row.value(QStringLiteral("created_at")).toDouble());
  if (!q.exec()) return {};
  QSqlQuery sel(db());
  sel.prepare(QStringLiteral("SELECT * FROM skill_suggestions WHERE id=?"));
  sel.addBindValue(row.value(QStringLiteral("id")).toString());
  if (sel.exec() && sel.next()) return rowToJson(sel);
  return {};
}

QVector<QJsonObject> ServiceStore::skillSuggestions(const QString &status) const
{
  QSqlQuery q(db());
  if (status.isEmpty())
    q.prepare(QStringLiteral("SELECT * FROM skill_suggestions ORDER BY created_at DESC LIMIT 200"));
  else {
    q.prepare(QStringLiteral("SELECT * FROM skill_suggestions WHERE status=? "
                             "ORDER BY created_at DESC LIMIT 200"));
    q.addBindValue(status);
  }
  QVector<QJsonObject> out;
  if (!q.exec()) return out;
  while (q.next()) out.append(rowToJson(q));
  return out;
}

bool ServiceStore::setSkillSuggestionStatus(const QString &id, const QString &status)
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("UPDATE skill_suggestions SET status=? WHERE id=?"));
  q.addBindValue(status);
  q.addBindValue(id);
  return q.exec() && q.numRowsAffected() > 0;
}

// ---------------------------------------------------------------- projects
QString ServiceStore::projectCheck(const QString &root) const
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("SELECT check_command FROM projects WHERE root=?"));
  q.addBindValue(root);
  if (!q.exec() || !q.next()) return {};
  return q.value(0).toString();
}

void ServiceStore::setProjectCheck(const QString &root, const QString &command)
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("INSERT INTO projects(root,check_command,updated_at) VALUES(?,?,?) "
                           "ON CONFLICT(root) DO UPDATE SET check_command=excluded.check_command, "
                           "updated_at=excluded.updated_at"));
  q.addBindValue(root);
  q.addBindValue(command);
  q.addBindValue(double(QDateTime::currentMSecsSinceEpoch()));
  q.exec();
}

QStringList ServiceStore::knownProjects() const
{
  QStringList out;
  QSqlQuery q(db());
  if (q.exec(QStringLiteral("SELECT root FROM projects UNION SELECT DISTINCT project FROM tasks "
                            "WHERE project IS NOT NULL AND project != '' ORDER BY root"))) {
    while (q.next()) out << q.value(0).toString();
  }
  return out;
}

// -------------------------------------------------------------------- logs
void ServiceStore::addLog(const QString &taskId, const QString &level, const QString &message)
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("INSERT INTO logs(task_id,level,message,at) VALUES(?,?,?,?)"));
  q.addBindValue(taskId);
  q.addBindValue(level);
  q.addBindValue(message);
  q.addBindValue(double(QDateTime::currentMSecsSinceEpoch()));
  q.exec();
}

QVector<QJsonObject> ServiceStore::logs(const QString &taskId, int limit) const
{
  QSqlQuery q(db());
  if (taskId.isEmpty()) {
    q.prepare(QStringLiteral("SELECT * FROM logs ORDER BY id DESC LIMIT ?"));
    q.addBindValue(limit);
  } else {
    q.prepare(QStringLiteral("SELECT * FROM logs WHERE task_id=? ORDER BY id DESC LIMIT ?"));
    q.addBindValue(taskId);
    q.addBindValue(limit);
  }
  QVector<QJsonObject> out;
  if (!q.exec()) return out;
  while (q.next()) out.append(rowToJson(q));
  return out;
}

// ----------------------------------------------------------------- telegram
QVector<QJsonObject> ServiceStore::telegramChats() const
{
  QSqlQuery q(db());
  QVector<QJsonObject> out;
  if (!q.exec(QStringLiteral("SELECT * FROM telegram_chats ORDER BY added_at ASC"))) return out;
  while (q.next()) out.append(rowToJson(q));
  return out;
}

bool ServiceStore::addTelegramChat(const QString &chatId, const QString &label)
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("INSERT INTO telegram_chats(chat_id,label,added_at) VALUES(?,?,?) "
                           "ON CONFLICT(chat_id) DO UPDATE SET label=excluded.label"));
  q.addBindValue(chatId);
  q.addBindValue(label);
  q.addBindValue(double(QDateTime::currentMSecsSinceEpoch()));
  return q.exec();
}

bool ServiceStore::removeTelegramChat(const QString &chatId)
{
  QSqlQuery q(db());
  q.prepare(QStringLiteral("DELETE FROM telegram_chats WHERE chat_id=?"));
  q.addBindValue(chatId);
  return q.exec() && q.numRowsAffected() > 0;
}

// ------------------------------------------------------------------ helpers
qint64 computeNextRun(const QString &schedule, qint64 nowMs)
{
  const QString expr = schedule.trimmed().toLower();
  if (expr.isEmpty() || expr == QStringLiteral("manual") || expr == QStringLiteral("on demand"))
    return 0;
  const QDateTime now = QDateTime::fromMSecsSinceEpoch(nowMs);
  if (expr == QStringLiteral("hourly")) {
    QDateTime next = now;
    next.setTime(QTime(now.time().hour() + 1, 0));
    return next.toMSecsSinceEpoch();
  }
  if (expr == QStringLiteral("daily")) {
    QDateTime next(now.date(), QTime(2, 0));
    if (next <= now) next = next.addDays(1);
    return next.toMSecsSinceEpoch();
  }
  if (expr == QStringLiteral("weekly")) {
    QDateTime next(now.date(), QTime(9, 0));
    int days = (8 - now.date().dayOfWeek()) % 7; // next Monday
    if (days == 0 && next <= now) days = 7;
    next = next.addDays(days);
    return next.toMSecsSinceEpoch();
  }
  if (expr.startsWith(QStringLiteral("every "))) {
    QString rest = expr.mid(6).trimmed();
    rest.remove(QStringLiteral("minutes"));
    rest.remove(QStringLiteral("minute"));
    rest.remove(QStringLiteral("min"));
    rest.remove(QLatin1Char('m'));
    bool ok = false;
    const int minutes = rest.trimmed().toInt(&ok);
    if (ok && minutes > 0) return nowMs + qint64(minutes) * 60 * 1000;
  }
  return 0;
}

QString scheduleLabel(const QString &schedule)
{
  const QString expr = schedule.trimmed().toLower();
  if (expr.isEmpty() || expr == QStringLiteral("manual")) return QStringLiteral("Manual");
  if (expr == QStringLiteral("hourly")) return QStringLiteral("Hourly");
  if (expr == QStringLiteral("daily")) return QStringLiteral("Daily 02:00");
  if (expr == QStringLiteral("weekly")) return QStringLiteral("Weekly Mon 09:00");
  if (expr.startsWith(QStringLiteral("every "))) return schedule.trimmed();
  return schedule;
}

} // namespace lazycoder::service
