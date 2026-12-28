// SQLite persistence for lazycoderd: tasks, approvals, schedules, named
// agents, project facts, skill suggestions, logs and remote pairings.
// One connection per store instance; all timestamps are milliseconds.
#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class QSqlDatabase;

namespace lazycoder::service {

class ServiceStore {
public:
  explicit ServiceStore(const QString &dbPath);
  ~ServiceStore();
  ServiceStore(const ServiceStore &) = delete;
  ServiceStore &operator=(const ServiceStore &) = delete;

  bool open(QString *error = nullptr);
  void close();
  bool isOpen() const { return open_; }
  QString path() const { return dbPath_; }

  QString meta(const QString &key, const QString &fallback = QString()) const;
  void setMeta(const QString &key, const QString &value);

  // ---- tasks -----------------------------------------------------------
  QJsonObject createTask(const QJsonObject &fields);
  QJsonObject task(const QString &id) const;
  QVector<QJsonObject> tasks(const QString &filter = QStringLiteral("all"),
                             const QString &project = QString()) const;
  bool updateTask(const QString &id, const QJsonObject &fields);
  // running/checking/waiting_approval -> paused (never auto-resumed).
  int recoverInterrupted();

  // ---- approvals -------------------------------------------------------
  QJsonObject addApproval(const QJsonObject &fields);
  QJsonObject approval(const QString &id) const;
  QVector<QJsonObject> approvals(const QString &status = QStringLiteral("pending")) const;
  // First answer wins: only a pending row transitions. Returns false when
  // another client already decided (or the row does not exist).
  bool decideApproval(const QString &id, const QString &status, const QString &by, qint64 now);
  int expireApprovals(qint64 now);

  // ---- schedules -------------------------------------------------------
  QJsonObject saveSchedule(const QJsonObject &fields);
  QJsonObject schedule(const QString &id) const;
  QVector<QJsonObject> schedules() const;
  bool updateSchedule(const QString &id, const QJsonObject &fields);
  bool deleteSchedule(const QString &id);
  QVector<QJsonObject> dueSchedules(qint64 now) const;

  // ---- named agents ----------------------------------------------------
  QJsonObject saveAgent(const QJsonObject &fields);
  QJsonObject agent(const QString &id) const;
  QVector<QJsonObject> agents() const;
  bool deleteAgent(const QString &id);

  // ---- project facts ---------------------------------------------------
  QJsonObject saveFact(const QJsonObject &fields);
  QVector<QJsonObject> facts(const QString &project = QString()) const;
  bool deleteFact(const QString &id);

  // ---- skill suggestions ----------------------------------------------
  QJsonObject addSkillSuggestion(const QJsonObject &fields);
  QVector<QJsonObject> skillSuggestions(const QString &status = QString()) const;
  bool setSkillSuggestionStatus(const QString &id, const QString &status);

  // ---- projects (check command) ---------------------------------------
  QString projectCheck(const QString &root) const;
  void setProjectCheck(const QString &root, const QString &command);
  QStringList knownProjects() const;

  // ---- logs ------------------------------------------------------------
  void addLog(const QString &taskId, const QString &level, const QString &message);
  QVector<QJsonObject> logs(const QString &taskId = QString(), int limit = 200) const;

  // ---- telegram allowed chats -----------------------------------------
  QVector<QJsonObject> telegramChats() const;
  bool addTelegramChat(const QString &chatId, const QString &label);
  bool removeTelegramChat(const QString &chatId);

private:
  QSqlDatabase db() const;
  bool exec(const QString &sql, QString *error = nullptr);
  QString dbPath_;
  QString connectionName_;
  bool open_ = false;
};

// Next run timestamp for an automation expression, relative to `now`:
// manual -> 0; hourly -> next top of hour; daily -> next local 02:00;
// weekly -> next Monday 09:00; "every N minutes" -> now + N minutes.
qint64 computeNextRun(const QString &schedule, qint64 nowMs);
QString scheduleLabel(const QString &schedule);

} // namespace lazycoder::service
