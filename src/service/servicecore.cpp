#include "service/servicecore.h"

#include "agent/skills.h"
#include "core/paths.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QRegularExpression>
#include <QTimer>
#include <QUuid>

namespace lazycoder::service {
namespace {

constexpr int kApprovalSweepMs = 3000;
constexpr int kScheduleSweepMs = 15000;

QString newTaskId()
{
  return QStringLiteral("task-") + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
}

QString firstLine(const QString &text, int maxLen = 60)
{
  const QString line = text.trimmed().section(QLatin1Char('\n'), 0, 0).trimmed();
  return line.left(maxLen);
}

QString slugify(const QString &text)
{
  QString out;
  for (const QChar ch : text.toLower()) {
    if (ch.isLetterOrNumber()) out += ch;
    else if (!out.isEmpty() && !out.endsWith(QLatin1Char('-'))) out += QLatin1Char('-');
  }
  while (out.endsWith(QLatin1Char('-'))) out.chop(1);
  return out.left(48).isEmpty() ? QStringLiteral("suggested-skill") : out.left(48);
}

} // namespace

QString serviceSocketName()
{
  const QString dir = QDir::cleanPath(paths::userDataDir());
  return QStringLiteral("lazycoderd-") + QString::number(qHash(dir), 16);
}

ServiceCore::ServiceCore(const QString &dbPath, QObject *parent) : QObject(parent)
{
  const QString path = dbPath.isEmpty()
      ? paths::userDataDir() + QStringLiteral("/service/lazycoderd.sqlite")
      : dbPath;
  store_ = std::make_unique<ServiceStore>(path);
  socketName_ = serviceSocketName();
}

ServiceCore::~ServiceCore()
{
  stop();
}

bool ServiceCore::start(QString *error)
{
  if (!store_->open(error)) return false;
  store_->recoverInterrupted();

  runner_ = std::make_unique<ServiceTaskRunner>(store_.get(), this);
  telegram_ = std::make_unique<TelegramConnector>(store_.get(), this);

  connect(runner_.get(), &ServiceTaskRunner::taskUpdated, this, [this](const QJsonObject &task) {
    notifyTask(task);
  });
  connect(runner_.get(), &ServiceTaskRunner::approvalRequested, this, [this](const QJsonObject &approval) {
    broadcastEvent(QStringLiteral("approval"), QJsonObject{{QStringLiteral("approval"), approval}});
    notifyInbox();
    const QJsonObject task = store_->task(approval.value(QStringLiteral("task_id")).toString());
    if (task.value(QStringLiteral("deliver")).toString() == QStringLiteral("telegram") ||
        task.value(QStringLiteral("origin")).toString() == QStringLiteral("telegram")) {
      const QString id = approval.value(QStringLiteral("id")).toString();
      const QJsonArray keyboard{
          QJsonArray{QJsonObject{{QStringLiteral("text"), QStringLiteral("Approve once")},
                                 {QStringLiteral("callback_data"), QStringLiteral("approve:") + id}},
                     QJsonObject{{QStringLiteral("text"), QStringLiteral("Deny")},
                                 {QStringLiteral("callback_data"), QStringLiteral("deny:") + id}}}};
      telegram_->broadcast(
          QStringLiteral("Task #%1 wants to %2:\n%3\n%4")
              .arg(task.value(QStringLiteral("id")).toString().right(4),
                   approval.value(QStringLiteral("kind")).toString(),
                   approval.value(QStringLiteral("description")).toString(),
                   approval.value(QStringLiteral("id")).toString()),
          keyboard);
    }
  });
  connect(runner_.get(), &ServiceTaskRunner::approvalResolved, this, [this](const QJsonObject &approval) {
    broadcastEvent(QStringLiteral("approval_resolved"), QJsonObject{{QStringLiteral("approval"), approval}});
  });
  connect(runner_.get(), &ServiceTaskRunner::logAdded, this,
          [this](const QString &taskId, const QString &level, const QString &message) {
            broadcastEvent(QStringLiteral("log"),
                           QJsonObject{{QStringLiteral("task_id"), taskId},
                                       {QStringLiteral("level"), level},
                                       {QStringLiteral("message"), message}});
          });
  connect(runner_.get(), &ServiceTaskRunner::taskFinished, this, [this](const QJsonObject &task) {
    const QJsonObject stored = store_->task(task.value(QStringLiteral("id")).toString());
    notifyTask(stored);
    notifyInbox();
    maybeSuggestSkill(stored);
    scheduleAfterRun(stored);
    notifyTelegramResult(stored);
    pumpQueue();
  });

  telegram_->onRunTask = [this](const QString &prompt, const QString &project, const QString &origin) {
    QJsonObject result = runTask(QJsonObject{{QStringLiteral("prompt"), prompt},
                                             {QStringLiteral("project"), project},
                                             {QStringLiteral("origin"), origin},
                                             {QStringLiteral("deliver"), QStringLiteral("telegram")}});
    return result;
  };
  telegram_->onStatusText = [this] {
    QStringList lines;
    for (const QJsonObject &task : store_->tasks(QStringLiteral("all"))) {
      if (lines.size() >= 6) break;
      lines << QStringLiteral("#%1 %2 — %3")
                   .arg(task.value(QStringLiteral("id")).toString().right(4),
                        task.value(QStringLiteral("title")).toString(),
                        task.value(QStringLiteral("status")).toString());
    }
    return lines.isEmpty() ? QStringLiteral("No tasks yet.") : lines.join(QLatin1Char('\n'));
  };
  telegram_->onProjectsText = [this] {
    const QStringList projects = store_->knownProjects();
    if (projects.isEmpty()) return QStringLiteral("No projects yet.");
    QStringList lines;
    for (const QString &root : projects) {
      const QString check = store_->projectCheck(root);
      lines << (check.isEmpty() ? root : root + QStringLiteral(" — check: ") + check);
    }
    return lines.join(QLatin1Char('\n'));
  };
  telegram_->onStopAll = [this] {
    const int stopped = stopAll();
    return stopped > 0 ? QStringLiteral("Stopped %1 task(s).").arg(stopped) : QStringLiteral("Nothing is running.");
  };
  telegram_->onApproval = [this](const QString &id, bool approve, const QString &by) {
    return answerApproval(id, approve, by);
  };

  server_ = new QLocalServer(this);
  server_->setSocketOptions(QLocalServer::UserAccessOption);
  QLocalServer::removeServer(socketName_);
  if (!server_->listen(socketName_)) {
    if (error) *error = server_->errorString();
    return false;
  }
  connect(server_, &QLocalServer::newConnection, this, &ServiceCore::onNewConnection);

  queueTimer_ = new QTimer(this);
  queueTimer_->setInterval(500);
  connect(queueTimer_, &QTimer::timeout, this, [this] { pumpQueue(); });
  queueTimer_->start();

  approvalTimer_ = new QTimer(this);
  approvalTimer_->setInterval(kApprovalSweepMs);
  connect(approvalTimer_, &QTimer::timeout, this,
          [this] { expireApprovals(QDateTime::currentMSecsSinceEpoch()); });
  approvalTimer_->start();

  scheduleTimer_ = new QTimer(this);
  scheduleTimer_->setInterval(kScheduleSweepMs);
  connect(scheduleTimer_, &QTimer::timeout, this,
          [this] { tickSchedules(QDateTime::currentMSecsSinceEpoch()); });
  scheduleTimer_->start();
  tickSchedules(QDateTime::currentMSecsSinceEpoch());

  if (telegram_->configured()) telegram_->start();
  pumpQueue();
  return true;
}

void ServiceCore::stop()
{
  if (queueTimer_) queueTimer_->stop();
  if (approvalTimer_) approvalTimer_->stop();
  if (scheduleTimer_) scheduleTimer_->stop();
  if (telegram_) telegram_->stop();
  if (server_) {
    server_->close();
    QLocalServer::removeServer(socketName_);
  }
  for (QLocalSocket *socket : buffers_.keys()) {
    if (socket) socket->disconnectFromServer();
  }
  buffers_.clear();
  store_->close();
}

bool ServiceCore::isListening() const
{
  return server_ && server_->isListening();
}

int ServiceCore::inboxCount() const
{
  int count = 0;
  for (const QJsonObject &task : store_->tasks(QStringLiteral("inbox"))) {
    const QString status = task.value(QStringLiteral("status")).toString();
    if (status == QStringLiteral("waiting_approval") ||
        task.value(QStringLiteral("unread")).toInt() != 0)
      ++count;
  }
  return count;
}

// ------------------------------------------------------------------- IPC
void ServiceCore::onNewConnection()
{
  while (QLocalSocket *socket = server_->nextPendingConnection()) {
    buffers_.insert(socket, QByteArray());
    connect(socket, &QLocalSocket::readyRead, this, [this, socket] { onReadyRead(socket); });
    connect(socket, &QLocalSocket::disconnected, this, [this, socket] {
      buffers_.remove(socket);
      socket->deleteLater();
    });
  }
}

void ServiceCore::onReadyRead(QLocalSocket *socket)
{
  QByteArray &buffer = buffers_[socket];
  buffer += socket->readAll();
  int newline;
  while ((newline = buffer.indexOf('\n')) >= 0) {
    const QByteArray line = buffer.left(newline).trimmed();
    buffer.remove(0, newline + 1);
    if (line.isEmpty()) continue;
    const QJsonObject request = QJsonDocument::fromJson(line).object();
    const QJsonValue id = request.value(QStringLiteral("id"));
    const QString op = request.value(QStringLiteral("op")).toString();
    const QJsonObject args = request.value(QStringLiteral("args")).toObject();
    QJsonObject result = handleOp(op, args);
    const bool ok = result.value(QStringLiteral("ok")).toBool(true);
    QJsonObject response{{QStringLiteral("id"), id}, {QStringLiteral("ok"), ok}};
    if (ok) response[QStringLiteral("result")] = result;
    else response[QStringLiteral("error")] = result.value(QStringLiteral("error")).toString(
             QStringLiteral("Request failed"));
    send(socket, response);
  }
}

void ServiceCore::send(QLocalSocket *socket, const QJsonObject &message)
{
  if (!socket || socket->state() != QLocalSocket::ConnectedState) return;
  socket->write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
  socket->flush();
}

void ServiceCore::broadcastEvent(const QString &name, const QJsonObject &payload)
{
  QJsonObject message{{QStringLiteral("event"), name}};
  for (auto it = payload.constBegin(); it != payload.constEnd(); ++it)
    message[it.key()] = it.value();
  for (QLocalSocket *socket : buffers_.keys()) send(socket, message);
  emit event(name, payload);
}

void ServiceCore::notifyTask(const QJsonObject &task)
{
  broadcastEvent(QStringLiteral("task"), QJsonObject{{QStringLiteral("task"), task}});
}

void ServiceCore::notifyInbox()
{
  broadcastEvent(QStringLiteral("inbox"), QJsonObject{{QStringLiteral("count"), inboxCount()}});
}

// ---------------------------------------------------------------- protocol
QJsonObject ServiceCore::handleOp(const QString &op, const QJsonObject &args)
{
  if (op == QStringLiteral("status")) {
    QJsonObject counts;
    for (const QJsonObject &task : store_->tasks(QStringLiteral("all"))) {
      const QString status = task.value(QStringLiteral("status")).toString();
      counts[status] = counts.value(status).toInt() + 1;
    }
    return QJsonObject{{QStringLiteral("ok"), true},
                       {QStringLiteral("version"), QStringLiteral(LAZYCODER_VERSION)},
                       {QStringLiteral("socket"), socketName_},
                       {QStringLiteral("tasks"), counts},
                       {QStringLiteral("pending_approvals"), store_->approvals(QStringLiteral("pending")).size()},
                       {QStringLiteral("inbox"), inboxCount()},
                       {QStringLiteral("running_task"), runner_ ? runner_->currentTaskId() : QString()},
                       {QStringLiteral("telegram"), telegram_ ? telegram_->status() : QJsonObject()}};
  }
  if (op == QStringLiteral("shutdown")) {
    QTimer::singleShot(60, qApp, [] { QCoreApplication::quit(); });
    return QJsonObject{{QStringLiteral("ok"), true}};
  }
  if (op == QStringLiteral("list_tasks") || op == QStringLiteral("inbox")) {
    const QString filter = op == QStringLiteral("inbox")
        ? QStringLiteral("inbox")
        : args.value(QStringLiteral("filter")).toString(QStringLiteral("all"));
    const QString project = args.value(QStringLiteral("project")).toString();
    QJsonArray tasks;
    for (const QJsonObject &task : store_->tasks(filter, project)) tasks.append(task);
    return QJsonObject{{QStringLiteral("ok"), true},
                       {QStringLiteral("tasks"), tasks},
                       {QStringLiteral("count"), inboxCount()}};
  }
  if (op == QStringLiteral("get_task")) {
    const QJsonObject task = store_->task(args.value(QStringLiteral("id")).toString());
    if (task.isEmpty()) return QJsonObject{{QStringLiteral("ok"), false},
                                           {QStringLiteral("error"), QStringLiteral("Task not found")}};
    QJsonArray logs;
    for (const QJsonObject &log : store_->logs(args.value(QStringLiteral("id")).toString(), 200))
      logs.append(log);
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("task"), task},
                       {QStringLiteral("logs"), logs}};
  }
  if (op == QStringLiteral("run_task")) return runTask(args);
  if (op == QStringLiteral("cancel_task")) {
    const bool ok = cancelTask(args.value(QStringLiteral("id")).toString());
    return QJsonObject{{QStringLiteral("ok"), ok},
                       {QStringLiteral("error"), ok ? QString() : QStringLiteral("Task is not active")}};
  }
  if (op == QStringLiteral("stop_all")) {
    const int stopped = stopAll();
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("stopped"), stopped}};
  }
  if (op == QStringLiteral("mark_read")) {
    const QString id = args.value(QStringLiteral("id")).toString();
    store_->updateTask(id, QJsonObject{{QStringLiteral("unread"), 0}});
    notifyInbox();
    return QJsonObject{{QStringLiteral("ok"), true}};
  }
  if (op == QStringLiteral("list_approvals")) {
    const QString status = args.value(QStringLiteral("status")).toString(QStringLiteral("pending"));
    QJsonArray list;
    for (const QJsonObject &approval : store_->approvals(status)) list.append(approval);
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("approvals"), list}};
  }
  if (op == QStringLiteral("answer_approval")) {
    const QString id = args.value(QStringLiteral("id")).toString();
    const QString decision = args.value(QStringLiteral("decision")).toString();
    const QString by = args.value(QStringLiteral("by")).toString(QStringLiteral("desktop"));
    const bool ok = answerApproval(id, decision == QStringLiteral("approve") ||
                                           decision == QStringLiteral("approved"), by);
    return QJsonObject{{QStringLiteral("ok"), ok},
                       {QStringLiteral("error"), ok ? QString()
                                                    : QStringLiteral("Already decided or not found")}};
  }
  if (op == QStringLiteral("schedule_list")) {
    QJsonArray list;
    for (const QJsonObject &schedule : store_->schedules()) {
      QJsonObject row = schedule;
      row[QStringLiteral("label")] = scheduleLabel(schedule.value(QStringLiteral("schedule")).toString());
      list.append(row);
    }
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("schedules"), list}};
  }
  if (op == QStringLiteral("schedule_save")) {
    const QJsonObject saved = store_->saveSchedule(args);
    if (saved.isEmpty()) return QJsonObject{{QStringLiteral("ok"), false},
                                            {QStringLiteral("error"), QStringLiteral("Could not save schedule")}};
    broadcastEvent(QStringLiteral("schedule"), QJsonObject{{QStringLiteral("schedule"), saved}});
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("schedule"), saved}};
  }
  if (op == QStringLiteral("schedule_delete")) {
    const bool ok = store_->deleteSchedule(args.value(QStringLiteral("id")).toString());
    return QJsonObject{{QStringLiteral("ok"), ok}};
  }
  if (op == QStringLiteral("schedule_toggle")) {
    const QString id = args.value(QStringLiteral("id")).toString();
    const QJsonObject existing = store_->schedule(id);
    if (existing.isEmpty()) return QJsonObject{{QStringLiteral("ok"), false},
                                               {QStringLiteral("error"), QStringLiteral("Schedule not found")}};
    const bool enabled = !existing.value(QStringLiteral("enabled")).toBool(true);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qint64 next = enabled ? computeNextRun(existing.value(QStringLiteral("schedule")).toString(), now) : 0;
    store_->updateSchedule(id, QJsonObject{{QStringLiteral("enabled"), enabled ? 1 : 0},
                                           {QStringLiteral("next_run"), double(next)}});
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("schedule"), store_->schedule(id)}};
  }
  if (op == QStringLiteral("schedule_run")) {
    const QJsonObject schedule = store_->schedule(args.value(QStringLiteral("id")).toString());
    if (schedule.isEmpty()) return QJsonObject{{QStringLiteral("ok"), false},
                                               {QStringLiteral("error"), QStringLiteral("Schedule not found")}};
    QJsonObject taskArgs = schedule;
    taskArgs[QStringLiteral("title")] = schedule.value(QStringLiteral("name")).toString();
    taskArgs[QStringLiteral("origin")] = QStringLiteral("schedule");
    taskArgs[QStringLiteral("schedule_id")] = schedule.value(QStringLiteral("id")).toString();
    QJsonObject result = runTask(taskArgs);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    store_->updateSchedule(schedule.value(QStringLiteral("id")).toString(),
                           QJsonObject{{QStringLiteral("last_run"), double(now)},
                                       {QStringLiteral("next_run"),
                                        double(computeNextRun(schedule.value(QStringLiteral("schedule")).toString(), now))}});
    return result;
  }
  if (op == QStringLiteral("agent_list")) {
    QJsonArray list;
    for (const QJsonObject &agent : store_->agents()) list.append(agent);
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("agents"), list}};
  }
  if (op == QStringLiteral("agent_save")) {
    const QJsonObject saved = store_->saveAgent(args);
    return QJsonObject{{QStringLiteral("ok"), !saved.isEmpty()},
                       {QStringLiteral("agent"), saved},
                       {QStringLiteral("error"), saved.isEmpty()
                            ? QStringLiteral("Could not save agent") : QString()}};
  }
  if (op == QStringLiteral("agent_delete")) {
    return QJsonObject{{QStringLiteral("ok"), store_->deleteAgent(args.value(QStringLiteral("id")).toString())}};
  }
  if (op == QStringLiteral("fact_list")) {
    QJsonArray list;
    for (const QJsonObject &fact : store_->facts(args.value(QStringLiteral("project")).toString()))
      list.append(fact);
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("facts"), list}};
  }
  if (op == QStringLiteral("fact_save")) {
    QJsonObject fields = args;
    if (fields.value(QStringLiteral("text")).toString().trimmed().isEmpty())
      return QJsonObject{{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("Fact text is required")}};
    if (fields.value(QStringLiteral("source")).toString().isEmpty())
      fields[QStringLiteral("source")] = QStringLiteral("user");
    const QJsonObject saved = store_->saveFact(fields);
    return QJsonObject{{QStringLiteral("ok"), !saved.isEmpty()}, {QStringLiteral("fact"), saved}};
  }
  if (op == QStringLiteral("fact_delete")) {
    return QJsonObject{{QStringLiteral("ok"), store_->deleteFact(args.value(QStringLiteral("id")).toString())}};
  }
  if (op == QStringLiteral("skill_suggestions")) {
    QJsonArray list;
    for (const QJsonObject &s : store_->skillSuggestions(args.value(QStringLiteral("status")).toString()))
      list.append(s);
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("suggestions"), list}};
  }
  if (op == QStringLiteral("skill_suggestion_decide")) {
    const QString id = args.value(QStringLiteral("id")).toString();
    const bool accept = args.value(QStringLiteral("accept")).toBool();
    QJsonObject target;
    for (const QJsonObject &s : store_->skillSuggestions()) {
      if (s.value(QStringLiteral("id")).toString() == id) { target = s; break; }
    }
    if (target.isEmpty()) return QJsonObject{{QStringLiteral("ok"), false},
                                             {QStringLiteral("error"), QStringLiteral("Suggestion not found")}};
    if (!accept) {
      store_->setSkillSuggestionStatus(id, QStringLiteral("rejected"));
      return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("status"), QStringLiteral("rejected")}};
    }
    const QString slug = slugify(target.value(QStringLiteral("title")).toString());
    const QString folder = paths::userDataDir() + QStringLiteral("/skills/") + slug;
    QDir().mkpath(folder);
    QFile file(folder + QStringLiteral("/SKILL.md"));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
      return QJsonObject{{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("Could not write the skill file")}};
    }
    const QString body = target.value(QStringLiteral("body")).toString();
    file.write(QStringLiteral("---\nname: %1\ndescription: %2\n---\n\n%3\n")
                   .arg(slug, target.value(QStringLiteral("title")).toString(), body)
                   .toUtf8());
    file.close();
    store_->setSkillSuggestionStatus(id, QStringLiteral("accepted"));
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("status"), QStringLiteral("accepted")},
                       {QStringLiteral("path"), folder + QStringLiteral("/SKILL.md")}};
  }
  if (op == QStringLiteral("project_check_get")) {
    const QString root = args.value(QStringLiteral("root")).toString();
    return QJsonObject{{QStringLiteral("ok"), true},
                       {QStringLiteral("root"), root},
                       {QStringLiteral("check_command"), store_->projectCheck(root)}};
  }
  if (op == QStringLiteral("project_check_set")) {
    const QString root = args.value(QStringLiteral("root")).toString();
    store_->setProjectCheck(root, args.value(QStringLiteral("command")).toString().trimmed());
    return QJsonObject{{QStringLiteral("ok"), true},
                       {QStringLiteral("check_command"), store_->projectCheck(root)}};
  }
  if (op == QStringLiteral("logs")) {
    QJsonArray list;
    for (const QJsonObject &log : store_->logs(args.value(QStringLiteral("task_id")).toString(),
                                               args.value(QStringLiteral("limit")).toInt(200)))
      list.append(log);
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("logs"), list}};
  }
  if (op == QStringLiteral("telegram_status")) {
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("telegram"), telegram_->status()}};
  }
  if (op == QStringLiteral("telegram_set_token")) {
    telegram_->setToken(args.value(QStringLiteral("token")).toString());
    if (telegram_->configured()) telegram_->start();
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("telegram"), telegram_->status()}};
  }
  if (op == QStringLiteral("telegram_pair_code")) {
    const QString code = telegram_->generatePairingCode();
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("code"), code},
                       {QStringLiteral("telegram"), telegram_->status()}};
  }
  if (op == QStringLiteral("telegram_test")) {
    QString error;
    const bool ok = telegram_->sendTestMessage(&error);
    return QJsonObject{{QStringLiteral("ok"), ok}, {QStringLiteral("error"), error}};
  }
  if (op == QStringLiteral("telegram_revoke")) {
    const bool ok = telegram_->removeChat(args.value(QStringLiteral("chat_id")).toString());
    return QJsonObject{{QStringLiteral("ok"), ok}, {QStringLiteral("telegram"), telegram_->status()}};
  }
  return QJsonObject{{QStringLiteral("ok"), false},
                     {QStringLiteral("error"), QStringLiteral("Unknown op: %1").arg(op)}};
}

QJsonObject ServiceCore::runTask(const QJsonObject &args)
{
  const QString prompt = args.value(QStringLiteral("prompt")).toString().trimmed();
  if (prompt.isEmpty())
    return QJsonObject{{QStringLiteral("ok"), false},
                       {QStringLiteral("error"), QStringLiteral("Prompt is required")}};
  QString project = args.value(QStringLiteral("project")).toString().trimmed();
  if (project.isEmpty()) project = store_->meta(QStringLiteral("last_project"));
  if (project.isEmpty()) project = QDir::currentPath();
  if (QFileInfo(project).isDir()) project = QDir(project).absolutePath();
  QJsonObject fields = args;
  fields[QStringLiteral("id")] = newTaskId();
  fields[QStringLiteral("prompt")] = prompt;
  fields[QStringLiteral("project")] = project;
  fields[QStringLiteral("status")] = QStringLiteral("queued");
  if (fields.value(QStringLiteral("title")).toString().trimmed().isEmpty())
    fields[QStringLiteral("title")] = firstLine(prompt);
  if (!args.contains(QStringLiteral("check_command")) && store_->projectCheck(project).isEmpty())
    fields[QStringLiteral("check_command")] = QString();
  QJsonObject task = store_->createTask(fields);
  if (task.isEmpty())
    return QJsonObject{{QStringLiteral("ok"), false},
                       {QStringLiteral("error"), QStringLiteral("Could not store the task")}};
  store_->setMeta(QStringLiteral("last_project"), project);
  store_->addLog(task.value(QStringLiteral("id")).toString(), QStringLiteral("info"),
                 QStringLiteral("Queued (%1)").arg(task.value(QStringLiteral("origin")).toString()));
  notifyTask(task);
  notifyInbox();
  pumpQueue();
  return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("task"), task}};
}

void ServiceCore::pumpQueue()
{
  if (!runner_ || runner_->busy()) return;
  QJsonObject next;
  const QVector<QJsonObject> tasks = store_->tasks(QStringLiteral("all"));
  for (int i = tasks.size() - 1; i >= 0; --i) {
    if (tasks.at(i).value(QStringLiteral("status")).toString() == QStringLiteral("queued")) {
      next = tasks.at(i);
      break;
    }
  }
  if (next.isEmpty()) return;
  if (!runner_->startTask(next)) return;
  notifyInbox();
}

bool ServiceCore::answerApproval(const QString &id, bool approve, const QString &by)
{
  const QJsonObject approval = store_->approval(id);
  if (approval.isEmpty()) return false;
  const QString status = approve ? QStringLiteral("approved") : QStringLiteral("denied");
  if (!store_->decideApproval(id, status, by, QDateTime::currentMSecsSinceEpoch())) return false;
  const QJsonObject updated = store_->approval(id);
  broadcastEvent(QStringLiteral("approval_resolved"), QJsonObject{{QStringLiteral("approval"), updated}});
  if (runner_) runner_->answerApproval(id, approve);
  return true;
}

void ServiceCore::expireApprovals(qint64 nowMs)
{
  for (const QJsonObject &approval : store_->approvals(QStringLiteral("pending"))) {
    const qint64 expires = qint64(approval.value(QStringLiteral("expires_at")).toDouble());
    if (expires <= 0 || expires > nowMs) continue;
    const QString id = approval.value(QStringLiteral("id")).toString();
    if (!store_->decideApproval(id, QStringLiteral("denied"), QStringLiteral("expired"), nowMs)) continue;
    const QJsonObject updated = store_->approval(id);
    broadcastEvent(QStringLiteral("approval_resolved"), QJsonObject{{QStringLiteral("approval"), updated}});
    if (runner_) runner_->answerApproval(id, false);
    const QString taskId = approval.value(QStringLiteral("task_id")).toString();
    store_->addLog(taskId, QStringLiteral("warn"), QStringLiteral("Approval expired — denied"));
  }
}

bool ServiceCore::cancelTask(const QString &id)
{
  const QJsonObject task = store_->task(id);
  if (task.isEmpty()) return false;
  const QString status = task.value(QStringLiteral("status")).toString();
  if (status == QStringLiteral("queued")) {
    store_->updateTask(id, QJsonObject{{QStringLiteral("status"), QStringLiteral("cancelled")},
                                       {QStringLiteral("error"), QStringLiteral("Cancelled")}});
    notifyTask(store_->task(id));
    notifyInbox();
    return true;
  }
  if (status != QStringLiteral("running") && status != QStringLiteral("waiting_approval") &&
      status != QStringLiteral("checking"))
    return false;
  for (const QJsonObject &approval : store_->approvals(QStringLiteral("pending"))) {
    if (approval.value(QStringLiteral("task_id")).toString() != id) continue;
    const QString approvalId = approval.value(QStringLiteral("id")).toString();
    if (store_->decideApproval(approvalId, QStringLiteral("denied"), QStringLiteral("cancelled"),
                               QDateTime::currentMSecsSinceEpoch()))
      broadcastEvent(QStringLiteral("approval_resolved"),
                     QJsonObject{{QStringLiteral("approval"), store_->approval(approvalId)}});
  }
  if (runner_ && runner_->currentTaskId() == id) {
    runner_->cancelCurrent();
  } else {
    store_->updateTask(id, QJsonObject{{QStringLiteral("status"), QStringLiteral("cancelled")},
                                       {QStringLiteral("error"), QStringLiteral("Cancelled")}});
  }
  notifyTask(store_->task(id));
  notifyInbox();
  pumpQueue();
  return true;
}

int ServiceCore::stopAll()
{
  int stopped = 0;
  for (const QJsonObject &task : store_->tasks(QStringLiteral("all"))) {
    const QString status = task.value(QStringLiteral("status")).toString();
    if (status == QStringLiteral("queued") || status == QStringLiteral("running") ||
        status == QStringLiteral("waiting_approval") || status == QStringLiteral("checking")) {
      if (cancelTask(task.value(QStringLiteral("id")).toString())) ++stopped;
    }
  }
  return stopped;
}

void ServiceCore::scheduleAfterRun(const QJsonObject &task)
{
  const QString scheduleId = task.value(QStringLiteral("schedule_id")).toString();
  if (scheduleId.isEmpty()) return;
  const QJsonObject schedule = store_->schedule(scheduleId);
  if (schedule.isEmpty()) return;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  store_->updateSchedule(scheduleId,
                         QJsonObject{{QStringLiteral("last_run"), double(now)},
                                     {QStringLiteral("next_run"),
                                      double(computeNextRun(schedule.value(QStringLiteral("schedule")).toString(), now))}});
  broadcastEvent(QStringLiteral("schedule"),
                 QJsonObject{{QStringLiteral("schedule"), store_->schedule(scheduleId)}});
}

void ServiceCore::tickSchedules(qint64 nowMs)
{
  for (const QJsonObject &schedule : store_->dueSchedules(nowMs)) {
    const QString id = schedule.value(QStringLiteral("id")).toString();
    QJsonObject taskArgs = schedule;
    taskArgs[QStringLiteral("title")] = schedule.value(QStringLiteral("name")).toString();
    taskArgs[QStringLiteral("origin")] = QStringLiteral("schedule");
    taskArgs[QStringLiteral("schedule_id")] = id;
    // Missed runs happen at most once after restart, then the schedule is
    // re-anchored to now.
    store_->updateSchedule(id, QJsonObject{{QStringLiteral("next_run"),
                                            double(computeNextRun(schedule.value(QStringLiteral("schedule")).toString(), nowMs))}});
    runTask(taskArgs);
    broadcastEvent(QStringLiteral("schedule"), QJsonObject{{QStringLiteral("schedule"), store_->schedule(id)}});
  }
}

void ServiceCore::maybeSuggestSkill(const QJsonObject &task)
{
  if (task.value(QStringLiteral("status")).toString() != QStringLiteral("done")) return;
  if (!runner_ || !runner_->conversations()) return;
  const Session *session = runner_->conversations()->find(task.value(QStringLiteral("session_id")).toString());
  if (!session) return;
  QStringList tools;
  for (const Message &message : session->messages) {
    for (const ToolCall &call : message.toolCalls) {
      if (!call.name.isEmpty() && !tools.contains(call.name)) tools << call.name;
    }
  }
  if (tools.size() < 2) return;
  const QString taskId = task.value(QStringLiteral("id")).toString();
  for (const QJsonObject &existing : store_->skillSuggestions()) {
    if (existing.value(QStringLiteral("task_id")).toString() == taskId) return;
  }
  const QString title = task.value(QStringLiteral("title")).toString();
  QStringList steps;
  for (const QString &tool : tools) steps << QStringLiteral("- Use `%1`").arg(tool);
  const QString body = QStringLiteral("Routine from task: %1\n\nSteps observed:\n%2\n\nPrompt:\n%3")
                           .arg(title, steps.join(QLatin1Char('\n')),
                                task.value(QStringLiteral("prompt")).toString().left(1500));
  store_->addSkillSuggestion(QJsonObject{{QStringLiteral("task_id"), taskId},
                                          {QStringLiteral("title"), title.isEmpty()
                                               ? QStringLiteral("Suggested skill") : title},
                                          {QStringLiteral("body"), body},
                                          {QStringLiteral("status"), QStringLiteral("pending")}});
  broadcastEvent(QStringLiteral("skill_suggestion"), QJsonObject{{QStringLiteral("task_id"), taskId}});
}

QString ServiceCore::summaryForTask(const QJsonObject &task) const
{
  const QString status = task.value(QStringLiteral("status")).toString();
  const int files = task.value(QStringLiteral("files_changed")).toInt();
  if (status == QStringLiteral("done")) {
    if (task.value(QStringLiteral("verified")).toInt() == 1)
      return QStringLiteral("✓ Done. Tests passed. %1 file(s) changed.").arg(files);
    return QStringLiteral("✓ Finished, not verified. %1 file(s) changed.").arg(files);
  }
  if (status == QStringLiteral("failed"))
    return QStringLiteral("✕ Task failed: %1")
        .arg(task.value(QStringLiteral("error")).toString(QStringLiteral("unknown error")).left(300));
  if (status == QStringLiteral("cancelled")) return QStringLiteral("■ Task cancelled.");
  return QStringLiteral("Task status: %1").arg(status);
}

void ServiceCore::notifyTelegramResult(const QJsonObject &task)
{
  if (!telegram_ || !telegram_->configured()) return;
  const QString deliver = task.value(QStringLiteral("deliver")).toString();
  if (deliver != QStringLiteral("telegram") &&
      task.value(QStringLiteral("origin")).toString() != QStringLiteral("telegram"))
    return;
  telegram_->broadcast(QStringLiteral("Task #%1 — %2")
                           .arg(task.value(QStringLiteral("id")).toString().right(4),
                                summaryForTask(task)));
}

} // namespace lazycoder::service
