#include "service/servicecore.h"

#include "platform/notify.h"

#include "agent/skills.h"
#include "core/paths.h"

#include <QCoreApplication>
#include <algorithm>
#include <functional>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>
#include <QUrlQuery>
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

QString verifyEnvBase(const char *name, const QString &fallback)
{
  QString value = QString::fromUtf8(qgetenv(name)).trimmed();
  if (value.isEmpty()) value = fallback;
  while (value.endsWith(QLatin1Char('/'))) value.chop(1);
  return value;
}

QString verifySlackBase()
{
  return verifyEnvBase("LAZYCODER_SLACK_API_URL", QStringLiteral("https://slack.com/api"));
}

QString verifyDiscordBase()
{
  return verifyEnvBase("LAZYCODER_DISCORD_API_URL", QStringLiteral("https://discord.com/api/v10"));
}

QString verifyArattaiBase()
{
  return verifyEnvBase("LAZYCODER_ARATTAI_API_URL", QStringLiteral("https://api.arattai.in/restapi/v4"));
}

QString verifyArattaiTokenUrl()
{
  return verifyEnvBase("LAZYCODER_ARATTAI_TOKEN_URL",
                       QStringLiteral("https://accounts.arattai.in/oauth/v2/token"));
}

QString verifyTelegramBase()
{
  return verifyEnvBase("LAZYCODER_TELEGRAM_API_URL", QStringLiteral("https://api.telegram.org"));
}

QString platformLabel(const QString &platform)
{
  if (platform == QStringLiteral("telegram")) return QStringLiteral("Telegram");
  if (platform == QStringLiteral("slack")) return QStringLiteral("Slack");
  if (platform == QStringLiteral("discord")) return QStringLiteral("Discord");
  if (platform == QStringLiteral("arattai")) return QStringLiteral("Arattai");
  return platform;
}

QString defaultStarterMessage()
{
  return QStringLiteral("LazyCode is connected and ready to help.");
}

bool isPlatform(const QString &platform)
{
  return platform == QStringLiteral("telegram") || platform == QStringLiteral("slack")
      || platform == QStringLiteral("discord") || platform == QStringLiteral("arattai");
}

QString responseError(const QByteArray &data, const QString &fallback)
{
  const QJsonObject obj = QJsonDocument::fromJson(data).object();
  QString message = obj.value(QStringLiteral("error")).toString();
  if (message.isEmpty()) message = obj.value(QStringLiteral("message")).toString();
  if (message.isEmpty()) message = obj.value(QStringLiteral("description")).toString();
  if (message.isEmpty()) message = obj.value(QStringLiteral("error_description")).toString();
  return message.isEmpty() ? fallback : message;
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
  slack_ = std::make_unique<SlackConnector>(store_.get(), this);
  discord_ = std::make_unique<DiscordConnector>(store_.get(), this);
  arattai_ = std::make_unique<ArattaiConnector>(store_.get(), this);

  connect(runner_.get(), &ServiceTaskRunner::taskUpdated, this, [this](const QJsonObject &task) {
    notifyTask(task);
  });
  connect(runner_.get(), &ServiceTaskRunner::approvalRequested, this, [this](const QJsonObject &approval) {
    broadcastEvent(QStringLiteral("approval"), QJsonObject{{QStringLiteral("approval"), approval}});
    notifyInbox();
    const QJsonObject task = store_->task(approval.value(QStringLiteral("task_id")).toString());
    notifyDetached(QStringLiteral("Approval needed"),
                   approval.value(QStringLiteral("description")).toString(), QStringLiteral("warning"));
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
    const QString origin = task.value(QStringLiteral("origin")).toString();
    const QString deliver = task.value(QStringLiteral("deliver")).toString();
    const QString approvalId = approval.value(QStringLiteral("id")).toString();
    const QString approvalText =
        QStringLiteral("Task #%1 wants to %2:\n%3\nReply with /approve %4 or /deny %4")
            .arg(task.value(QStringLiteral("id")).toString().right(4),
                 approval.value(QStringLiteral("kind")).toString(),
                 approval.value(QStringLiteral("description")).toString(), approvalId);
    if (slack_ && slack_->configured()
        && (origin == QStringLiteral("slack") || deliver == QStringLiteral("slack")))
      slack_->broadcast(approvalText);
    if (discord_ && discord_->configured()
        && (origin == QStringLiteral("discord") || deliver == QStringLiteral("discord")))
      discord_->broadcast(approvalText);
    if (arattai_ && arattai_->configured()
        && (origin == QStringLiteral("arattai") || deliver == QStringLiteral("arattai")))
      arattai_->broadcast(approvalText);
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
    const QString status = stored.value(QStringLiteral("status")).toString();
    if ((status == QStringLiteral("done") || status == QStringLiteral("failed") ||
         status == QStringLiteral("cancelled")) &&
        stored.value(QStringLiteral("unread")).toInt() == 1) {
      const QString title = stored.value(QStringLiteral("title")).toString().trimmed();
      notifyDetached(title.isEmpty() ? QStringLiteral("LazyCode") : title, summaryForTask(stored),
                     status == QStringLiteral("failed") ? QStringLiteral("error")
                                                        : QStringLiteral("success"));
    }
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

  attachBotHooks(makeBotHooks());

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
  if (slack_->configured()) slack_->start();
  if (discord_->configured()) discord_->start();
  if (arattai_->configured()) arattai_->start();

  verifyNetwork_ = new QNetworkAccessManager(this);
  verifyTimer_ = new QTimer(this);
  verifyTimer_->setInterval(350);
  connect(verifyTimer_, &QTimer::timeout, this, [this] { pollVerifyJobs(); });
  verifyTimer_->start();
  loadManagedBots();
  pumpQueue();
  return true;
}

void ServiceCore::stop()
{
  if (queueTimer_) queueTimer_->stop();
  if (approvalTimer_) approvalTimer_->stop();
  if (scheduleTimer_) scheduleTimer_->stop();
  if (telegram_) telegram_->stop();
  if (slack_) slack_->stop();
  if (discord_) discord_->stop();
  if (arattai_) arattai_->stop();
  if (verifyTimer_) {
    verifyTimer_->stop();
    verifyTimer_->deleteLater();
    verifyTimer_ = nullptr;
  }
  cleanupVerifyJobs();
  for (auto it = managedBots_.begin(); it != managedBots_.end(); ++it) {
    ManagedBot &bot = it.value();
    if (bot.telegram) { bot.telegram->stop(); delete bot.telegram; bot.telegram = nullptr; }
    if (bot.slack) { bot.slack->stop(); delete bot.slack; bot.slack = nullptr; }
    if (bot.discord) { bot.discord->stop(); delete bot.discord; bot.discord = nullptr; }
    if (bot.arattai) { bot.arattai->stop(); delete bot.arattai; bot.arattai = nullptr; }
  }
  managedBots_.clear();
  if (verifyNetwork_) {
    delete verifyNetwork_;
    verifyNetwork_ = nullptr;
  }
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
                       {QStringLiteral("telegram"), telegram_ ? telegram_->status() : QJsonObject()},
                       {QStringLiteral("integrations"), integrationStatus()}};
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
  if (op == QStringLiteral("integrations_status")) {
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("integrations"), integrationStatus()}};
  }
  if (op == QStringLiteral("integration_save")) {
    const QString platform = args.value(QStringLiteral("platform")).toString().toLower();
    const QString token = args.value(QStringLiteral("token")).toString().trimmed();
    if (platform == QStringLiteral("telegram")) {
      if (!token.isEmpty()) telegram_->setToken(token);
      if (telegram_->configured()) telegram_->start(); else telegram_->stop();
    } else if (platform == QStringLiteral("slack")) {
      if (!token.isEmpty()) slack_->setToken(token);
      if (args.contains(QStringLiteral("channels")))
        slack_->setChannels(parseChannelIds(args.value(QStringLiteral("channels"))));
      if (slack_->configured()) slack_->start(); else slack_->stop();
    } else if (platform == QStringLiteral("discord")) {
      if (!token.isEmpty()) discord_->setToken(token);
      if (args.contains(QStringLiteral("channels")))
        discord_->setChannels(parseChannelIds(args.value(QStringLiteral("channels"))));
      if (discord_->configured()) discord_->start(); else discord_->stop();
    } else if (platform == QStringLiteral("arattai")) {
      if (!token.isEmpty()) arattai_->setAccessToken(token);
      const QString clientId = args.value(QStringLiteral("client_id")).toString().trimmed();
      const QString clientSecret = args.value(QStringLiteral("client_secret")).toString().trimmed();
      if (!clientId.isEmpty() || !clientSecret.isEmpty()) {
        const QString existingId = arattai_->clientId();
        const QString existingSecret = arattai_->clientSecret();
        arattai_->setClientCredentials(clientId.isEmpty() ? existingId : clientId,
                                       clientSecret.isEmpty() ? existingSecret : clientSecret);
      }
      if (args.contains(QStringLiteral("channels")))
        arattai_->setChannels(parseChannelIds(args.value(QStringLiteral("channels"))));
      if (arattai_->configured()) arattai_->start(); else arattai_->stop();
    } else {
      return QJsonObject{{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("Unknown integration: %1").arg(platform)}};
    }
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("integrations"), integrationStatus()}};
  }
  if (op == QStringLiteral("integration_test")) {
    const QString platform = args.value(QStringLiteral("platform")).toString().toLower();
    QString error;
    bool ok = false;
    if (platform == QStringLiteral("telegram")) ok = telegram_->sendTestMessage(&error);
    else if (platform == QStringLiteral("slack")) ok = slack_->sendTestMessage(&error);
    else if (platform == QStringLiteral("discord")) ok = discord_->sendTestMessage(&error);
    else if (platform == QStringLiteral("arattai")) ok = arattai_->sendTestMessage(&error);
    else error = QStringLiteral("Unknown integration: %1").arg(platform);
    return QJsonObject{{QStringLiteral("ok"), ok}, {QStringLiteral("error"), error},
                       {QStringLiteral("integrations"), integrationStatus()}};
  }
  if (op == QStringLiteral("integration_disconnect")) {
    const QString platform = args.value(QStringLiteral("platform")).toString().toLower();
    if (platform == QStringLiteral("telegram")) {
      telegram_->setToken(QString());
    } else if (platform == QStringLiteral("slack")) {
      slack_->clearConfig();
    } else if (platform == QStringLiteral("discord")) {
      discord_->clearConfig();
    } else if (platform == QStringLiteral("arattai")) {
      arattai_->clearConfig();
    } else {
      return QJsonObject{{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("Unknown integration: %1").arg(platform)}};
    }
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("integrations"), integrationStatus()}};
  }
  if (op == QStringLiteral("integration_bots_list")) {
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("bots"), managedBotsJson()}};
  }
  if (op == QStringLiteral("integration_bot_save")) {
    const QString platform = args.value(QStringLiteral("platform")).toString().trimmed().toLower();
    if (!isPlatform(platform))
      return QJsonObject{{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("Unknown integration: %1").arg(platform)}};
    const QString id = args.value(QStringLiteral("id")).toString().trimmed();
    const ManagedBot *existing = id.isEmpty() ? nullptr : findManagedBot(id);
    if (!id.isEmpty() && !existing)
      return QJsonObject{{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("Bot not found")}};
    if (existing && existing->platform != platform)
      return QJsonObject{{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("Bot platform does not match")}};
    QString name = args.value(QStringLiteral("name")).toString().trimmed();
    if (name.isEmpty() && existing) name = existing->name;
    if (name.isEmpty()) name = platformLabel(platform) + QStringLiteral(" bot");
    QString token = args.value(QStringLiteral("token")).toString().trimmed();
    QString clientId = args.value(QStringLiteral("client_id")).toString().trimmed();
    QString clientSecret = args.value(QStringLiteral("client_secret")).toString().trimmed();
    const bool hasChannelsArg = args.contains(QStringLiteral("channels"));
    QStringList channels;
    if (hasChannelsArg) channels = parseChannelIds(args.value(QStringLiteral("channels")));
    QString starter = args.value(QStringLiteral("starter_message")).toString().trimmed();
    if (starter.isEmpty() && existing) starter = existing->starterMessage;
    if (starter.isEmpty()) starter = defaultStarterMessage();
    if (existing) {
      if (platform == QStringLiteral("telegram") && existing->telegram) {
        if (token.isEmpty()) token = existing->telegram->token();
      } else if (platform == QStringLiteral("slack") && existing->slack) {
        if (token.isEmpty()) token = existing->slack->token();
        if (!hasChannelsArg) channels = existing->slack->channels();
      } else if (platform == QStringLiteral("discord") && existing->discord) {
        if (token.isEmpty()) token = existing->discord->token();
        if (!hasChannelsArg) channels = existing->discord->channels();
      } else if (platform == QStringLiteral("arattai") && existing->arattai) {
        if (token.isEmpty()) token = existing->arattai->accessToken();
        if (clientId.isEmpty()) clientId = existing->arattai->clientId();
        if (clientSecret.isEmpty()) clientSecret = existing->arattai->clientSecret();
        if (!hasChannelsArg) channels = existing->arattai->channels();
      }
    }
    QString error;
    if (platform == QStringLiteral("telegram")) {
      if (token.isEmpty()) error = QStringLiteral("Enter your Telegram bot token.");
    } else if (platform == QStringLiteral("slack")) {
      if (token.isEmpty()) error = QStringLiteral("Enter your Slack bot token.");
      else if (channels.isEmpty()) error = QStringLiteral("Add at least one Slack channel ID.");
    } else if (platform == QStringLiteral("discord")) {
      if (token.isEmpty()) error = QStringLiteral("Enter your Discord bot token.");
      else if (channels.isEmpty()) error = QStringLiteral("Add at least one Discord channel ID.");
    } else if (platform == QStringLiteral("arattai")) {
      if (token.isEmpty() && (clientId.isEmpty() || clientSecret.isEmpty()))
        error = QStringLiteral("Enter an Arattai access token or client ID and secret.");
      else if (channels.isEmpty()) error = QStringLiteral("Add at least one Arattai channel.");
    }
    if (!error.isEmpty())
      return QJsonObject{{QStringLiteral("ok"), false}, {QStringLiteral("error"), error}};
    const bool enabled = args.contains(QStringLiteral("enabled"))
        ? args.value(QStringLiteral("enabled")).toBool(true)
        : (existing ? existing->enabled : true);
    const bool verified = args.contains(QStringLiteral("verified"))
        ? args.value(QStringLiteral("verified")).toBool(false)
        : (existing ? existing->verified : false);
    const QString botId = saveManagedBotConfig(platform, id, name, token, channels, clientId,
                                               clientSecret, starter, enabled, verified);
    const ManagedBot *bot = findManagedBot(botId);
    return QJsonObject{{QStringLiteral("ok"), true},
                       {QStringLiteral("id"), botId},
                       {QStringLiteral("bot"), bot ? managedBotJson(*bot) : QJsonObject()},
                       {QStringLiteral("bots"), managedBotsJson()}};
  }
  if (op == QStringLiteral("integration_bot_toggle")) {
    const QString id = args.value(QStringLiteral("id")).toString().trimmed();
    ManagedBot *bot = findManagedBot(id);
    if (!bot)
      return QJsonObject{{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("Bot not found")}};
    bot->enabled = args.value(QStringLiteral("enabled")).toBool(true);
    if (bot->enabled) startManagedBot(*bot);
    else stopManagedBot(*bot);
    persistManagedBots();
    return QJsonObject{{QStringLiteral("ok"), true},
                       {QStringLiteral("bot"), managedBotJson(*bot)},
                       {QStringLiteral("bots"), managedBotsJson()}};
  }
  if (op == QStringLiteral("integration_bot_delete")) {
    const QString id = args.value(QStringLiteral("id")).toString().trimmed();
    if (!findManagedBot(id))
      return QJsonObject{{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("Bot not found")}};
    removeManagedBot(id);
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("bots"), managedBotsJson()}};
  }
  if (op == QStringLiteral("integration_bot_test")) {
    const QString id = args.value(QStringLiteral("id")).toString().trimmed();
    ManagedBot *bot = findManagedBot(id);
    if (!bot)
      return QJsonObject{{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("Bot not found")}};
    QString error;
    bool ok = false;
    if (bot->telegram) ok = bot->telegram->sendTestMessage(&error);
    else if (bot->slack) ok = bot->slack->sendTestMessage(&error);
    else if (bot->discord) ok = bot->discord->sendTestMessage(&error);
    else if (bot->arattai) ok = bot->arattai->sendTestMessage(&error);
    else error = QStringLiteral("Bot is not configured");
    return QJsonObject{{QStringLiteral("ok"), ok},
                       {QStringLiteral("error"), error},
                       {QStringLiteral("bot"), managedBotJson(*bot)},
                       {QStringLiteral("bots"), managedBotsJson()}};
  }
  if (op == QStringLiteral("integration_bot_verify_start")) {
    const QString platform = args.value(QStringLiteral("platform")).toString().trimmed().toLower();
    if (!isPlatform(platform))
      return QJsonObject{{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("Unknown integration: %1").arg(platform)}};
    const QString id = args.value(QStringLiteral("id")).toString().trimmed();
    const ManagedBot *existing = id.isEmpty() ? nullptr : findManagedBot(id);
    if (!id.isEmpty() && !existing)
      return QJsonObject{{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("Bot not found")}};
    if (existing && existing->platform != platform)
      return QJsonObject{{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("Bot platform does not match")}};
    QString name = args.value(QStringLiteral("name")).toString().trimmed();
    if (name.isEmpty() && existing) name = existing->name;
    if (name.isEmpty()) name = platformLabel(platform) + QStringLiteral(" bot");
    QString token = args.value(QStringLiteral("token")).toString().trimmed();
    QString clientId = args.value(QStringLiteral("client_id")).toString().trimmed();
    QString clientSecret = args.value(QStringLiteral("client_secret")).toString().trimmed();
    const bool hasChannelsArg = args.contains(QStringLiteral("channels"));
    QStringList channels;
    if (hasChannelsArg) channels = parseChannelIds(args.value(QStringLiteral("channels")));
    QString starter = args.value(QStringLiteral("starter_message")).toString().trimmed();
    if (starter.isEmpty() && existing) starter = existing->starterMessage;
    if (starter.isEmpty()) starter = defaultStarterMessage();
    if (existing) {
      if (platform == QStringLiteral("telegram") && existing->telegram) {
        if (token.isEmpty()) token = existing->telegram->token();
      } else if (platform == QStringLiteral("slack") && existing->slack) {
        if (token.isEmpty()) token = existing->slack->token();
        if (!hasChannelsArg) channels = existing->slack->channels();
      } else if (platform == QStringLiteral("discord") && existing->discord) {
        if (token.isEmpty()) token = existing->discord->token();
        if (!hasChannelsArg) channels = existing->discord->channels();
      } else if (platform == QStringLiteral("arattai") && existing->arattai) {
        if (token.isEmpty()) token = existing->arattai->accessToken();
        if (clientId.isEmpty()) clientId = existing->arattai->clientId();
        if (clientSecret.isEmpty()) clientSecret = existing->arattai->clientSecret();
        if (!hasChannelsArg) channels = existing->arattai->channels();
      }
    }
    QString error;
    if (platform == QStringLiteral("telegram")) {
      if (token.isEmpty()) error = QStringLiteral("Enter your Telegram bot token.");
    } else if (platform == QStringLiteral("slack")) {
      if (token.isEmpty()) error = QStringLiteral("Enter your Slack bot token.");
      else if (channels.isEmpty()) error = QStringLiteral("Add at least one Slack channel ID.");
    } else if (platform == QStringLiteral("discord")) {
      if (token.isEmpty()) error = QStringLiteral("Enter your Discord bot token.");
      else if (channels.isEmpty()) error = QStringLiteral("Add at least one Discord channel ID.");
    } else if (platform == QStringLiteral("arattai")) {
      if (token.isEmpty() && (clientId.isEmpty() || clientSecret.isEmpty()))
        error = QStringLiteral("Enter an Arattai access token or client ID and secret.");
      else if (channels.isEmpty()) error = QStringLiteral("Add at least one Arattai channel.");
    }
    if (!error.isEmpty())
      return QJsonObject{{QStringLiteral("ok"), false}, {QStringLiteral("error"), error}};

    VerifyJob job;
    job.platform = platform;
    job.botId = id.isEmpty()
        ? platform + QStringLiteral("-") + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8)
        : id;
    job.existing = !id.isEmpty();
    job.name = name;
    job.token = token;
    job.clientId = clientId;
    job.clientSecret = clientSecret;
    job.channels = channels;
    job.starterMessage = starter;
    if (platform == QStringLiteral("arattai")) job.accessToken = token;
    if (platform == QStringLiteral("slack")) {
      job.step = QStringLiteral("Checking your Slack bot token…");
    } else if (platform == QStringLiteral("discord")) {
      job.step = QStringLiteral("Checking your Discord bot token…");
    } else if (platform == QStringLiteral("arattai")) {
      job.step = token.isEmpty() ? QStringLiteral("Requesting an Arattai access token…")
                                 : QStringLiteral("Checking your Arattai connection…");
    } else {
      job.step = QStringLiteral("Checking your Telegram bot token…");
    }
    const QString jobId = startVerifyJob(job);
    const QJsonObject stored = verifyJobJson(verifyJobs_.value(jobId));
    return QJsonObject{{QStringLiteral("ok"), true},
                       {QStringLiteral("verification_id"), jobId},
                       {QStringLiteral("job"), stored},
                       {QStringLiteral("state"), stored.value(QStringLiteral("state"))},
                       {QStringLiteral("step"), stored.value(QStringLiteral("step"))}};
  }
  if (op == QStringLiteral("integration_bot_verify_status")) {
    const QString id = args.value(QStringLiteral("verification_id")).toString().trimmed();
    auto it = verifyJobs_.find(id);
    if (it == verifyJobs_.end())
      return QJsonObject{{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("Verification not found")}};
    const QJsonObject job = verifyJobJson(*it);
    return QJsonObject{{QStringLiteral("ok"), true},
                       {QStringLiteral("job"), job},
                       {QStringLiteral("state"), job.value(QStringLiteral("state"))},
                       {QStringLiteral("step"), job.value(QStringLiteral("step"))},
                       {QStringLiteral("error"), job.value(QStringLiteral("error"))},
                       {QStringLiteral("pairing_code"), job.value(QStringLiteral("pairing_code"))}};
  }
  if (op == QStringLiteral("integration_bot_verify_cancel")) {
    const QString id = args.value(QStringLiteral("verification_id")).toString().trimmed();
    auto it = verifyJobs_.find(id);
    if (it == verifyJobs_.end())
      return QJsonObject{{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("Verification not found")}};
    const VerifyJob job = it.value();
    if (job.platform == QStringLiteral("telegram") && !job.existing) {
      ManagedBot *bot = findManagedBot(job.botId);
      if (bot && !bot->verified) {
        verifyJobs_.erase(it);
        removeManagedBot(job.botId);
        return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("bots"), managedBotsJson()}};
      }
    }
    verifyJobs_.erase(it);
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("bots"), managedBotsJson()}};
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

QJsonObject ServiceCore::integrationStatus() const
{
  return QJsonObject{
      {QStringLiteral("telegram"), telegram_ ? telegram_->status() : QJsonObject()},
      {QStringLiteral("slack"), slack_ ? slack_->status() : QJsonObject()},
      {QStringLiteral("discord"), discord_ ? discord_->status() : QJsonObject()},
      {QStringLiteral("arattai"), arattai_ ? arattai_->status() : QJsonObject()}};
}

BotHooks ServiceCore::makeBotHooks()
{
  BotHooks hooks;
  hooks.onRunTask = [this](const QString &prompt, const QString &project, const QString &origin) {
    return runTask(QJsonObject{{QStringLiteral("prompt"), prompt},
                               {QStringLiteral("project"), project},
                               {QStringLiteral("origin"), origin},
                               {QStringLiteral("deliver"), origin}});
  };
  hooks.onStatusText = [this] {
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
  hooks.onProjectsText = [this] {
    const QStringList projects = store_->knownProjects();
    if (projects.isEmpty()) return QStringLiteral("No projects yet.");
    QStringList lines;
    for (const QString &root : projects) {
      const QString check = store_->projectCheck(root);
      lines << (check.isEmpty() ? root : root + QStringLiteral(" — check: ") + check);
    }
    return lines.join(QLatin1Char('\n'));
  };
  hooks.onStopAll = [this] {
    const int stopped = stopAll();
    return stopped > 0 ? QStringLiteral("Stopped %1 task(s).").arg(stopped) : QStringLiteral("Nothing is running.");
  };
  hooks.onApproval = [this](const QString &id, bool approve, const QString &by) {
    return answerApproval(id, approve, by);
  };
  return hooks;
}

void ServiceCore::attachBotHooks(const BotHooks &hooks)
{
  if (slack_) slack_->hooks = hooks;
  if (discord_) discord_->hooks = hooks;
  if (arattai_) arattai_->hooks = hooks;
  const auto applyTelegram = [&hooks](TelegramConnector *tg) {
    if (!tg) return;
    tg->onRunTask = hooks.onRunTask;
    tg->onStatusText = hooks.onStatusText;
    tg->onProjectsText = hooks.onProjectsText;
    tg->onStopAll = hooks.onStopAll;
    tg->onApproval = hooks.onApproval;
  };
  applyTelegram(telegram_.get());
  for (auto it = managedBots_.begin(); it != managedBots_.end(); ++it) {
    ManagedBot &bot = it.value();
    if (bot.slack) bot.slack->hooks = hooks;
    if (bot.discord) bot.discord->hooks = hooks;
    if (bot.arattai) bot.arattai->hooks = hooks;
    applyTelegram(bot.telegram);
  }
}

QJsonObject ServiceCore::managedBotJson(const ManagedBot &bot) const
{
  QJsonObject status;
  if (bot.platform == QStringLiteral("telegram") && bot.telegram) status = bot.telegram->status();
  else if (bot.platform == QStringLiteral("slack") && bot.slack) status = bot.slack->status();
  else if (bot.platform == QStringLiteral("discord") && bot.discord) status = bot.discord->status();
  else if (bot.platform == QStringLiteral("arattai") && bot.arattai) status = bot.arattai->status();
  const bool configured = status.value(QStringLiteral("configured")).toBool();
  const bool running = status.value(QStringLiteral("running")).toBool()
      || status.value(QStringLiteral("polling")).toBool();
  bool hasToken = status.value(QStringLiteral("has_token")).toBool();
  if (bot.platform == QStringLiteral("telegram") && bot.telegram)
    hasToken = !bot.telegram->token().isEmpty();
  QJsonObject out{
      {QStringLiteral("id"), bot.id},
      {QStringLiteral("platform"), bot.platform},
      {QStringLiteral("name"), bot.name},
      {QStringLiteral("enabled"), bot.enabled},
      {QStringLiteral("verified"), bot.verified},
      {QStringLiteral("configured"), configured},
      {QStringLiteral("running"), running},
      {QStringLiteral("connected"), bot.enabled && bot.verified && configured},
      {QStringLiteral("starter_message"), bot.starterMessage},
      {QStringLiteral("channels"), status.value(QStringLiteral("channels")).toArray()},
      {QStringLiteral("chats"), status.value(QStringLiteral("chats")).toArray()},
      {QStringLiteral("has_token"), hasToken},
      {QStringLiteral("has_client_credentials"), status.value(QStringLiteral("has_client_credentials")).toBool()},
      {QStringLiteral("last_error"), status.value(QStringLiteral("last_error")).toString()},
      {QStringLiteral("last_send_ok"), status.value(QStringLiteral("last_send_ok")).toBool()},
      {QStringLiteral("pairing_code"), status.value(QStringLiteral("pairing_code")).toString()},
      {QStringLiteral("mode"), status.value(QStringLiteral("mode")).toString()},
      {QStringLiteral("status"), status}};
  return out;
}

QJsonArray ServiceCore::managedBotsJson() const
{
  QVector<const ManagedBot *> bots;
  bots.reserve(managedBots_.size());
  for (auto it = managedBots_.constBegin(); it != managedBots_.constEnd(); ++it)
    bots.append(&it.value());
  std::sort(bots.begin(), bots.end(), [](const ManagedBot *a, const ManagedBot *b) {
    if (a->platform != b->platform) return a->platform < b->platform;
    if (a->name != b->name) return a->name < b->name;
    return a->id < b->id;
  });
  QJsonArray out;
  for (const ManagedBot *bot : bots) out.append(managedBotJson(*bot));
  return out;
}

ServiceCore::ManagedBot *ServiceCore::findManagedBot(const QString &id)
{
  auto it = managedBots_.find(id);
  return it == managedBots_.end() ? nullptr : &it.value();
}

const ServiceCore::ManagedBot *ServiceCore::findManagedBot(const QString &id) const
{
  auto it = managedBots_.constFind(id);
  return it == managedBots_.constEnd() ? nullptr : &it.value();
}

void ServiceCore::persistManagedBots()
{
  if (!store_) return;
  QJsonArray array;
  for (auto it = managedBots_.constBegin(); it != managedBots_.constEnd(); ++it) {
    const ManagedBot &bot = it.value();
    QJsonArray channels;
    if (bot.slack) channels = QJsonArray::fromStringList(bot.slack->channels());
    else if (bot.discord) channels = QJsonArray::fromStringList(bot.discord->channels());
    else if (bot.arattai) channels = QJsonArray::fromStringList(bot.arattai->channels());
    array.append(QJsonObject{{QStringLiteral("id"), bot.id},
                             {QStringLiteral("platform"), bot.platform},
                             {QStringLiteral("name"), bot.name},
                             {QStringLiteral("starter_message"), bot.starterMessage},
                             {QStringLiteral("enabled"), bot.enabled},
                             {QStringLiteral("verified"), bot.verified},
                             {QStringLiteral("channels"), channels}});
  }
  store_->setMeta(QStringLiteral("integration_bots"),
                  QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact)));
}

void ServiceCore::loadManagedBots()
{
  managedBots_.clear();
  if (!store_) return;
  const QJsonArray array = QJsonDocument::fromJson(
      store_->meta(QStringLiteral("integration_bots")).toUtf8()).array();
  for (const QJsonValue &value : array) {
    const QJsonObject obj = value.toObject();
    ManagedBot bot;
    bot.id = obj.value(QStringLiteral("id")).toString().trimmed();
    bot.platform = obj.value(QStringLiteral("platform")).toString().trimmed().toLower();
    if (bot.id.isEmpty() || !isPlatform(bot.platform) || managedBots_.contains(bot.id)) continue;
    bot.name = obj.value(QStringLiteral("name")).toString().trimmed();
    if (bot.name.isEmpty()) bot.name = platformLabel(bot.platform) + QStringLiteral(" bot");
    bot.starterMessage = obj.value(QStringLiteral("starter_message")).toString().trimmed();
    if (bot.starterMessage.isEmpty()) bot.starterMessage = defaultStarterMessage();
    bot.enabled = obj.value(QStringLiteral("enabled")).toBool(true);
    bot.verified = obj.value(QStringLiteral("verified")).toBool(false);
    const QStringList channels = parseChannelIds(obj.value(QStringLiteral("channels")));
    if (bot.platform == QStringLiteral("telegram")) {
      bot.telegram = new TelegramConnector(store_.get(), this);
      bot.telegram->setAccountId(bot.id);
      bot.telegram->setDisplayName(bot.name);
    } else if (bot.platform == QStringLiteral("slack")) {
      bot.slack = new SlackConnector(store_.get(), this);
      bot.slack->setAccountId(bot.id);
      bot.slack->setDisplayName(bot.name);
      if (!channels.isEmpty()) bot.slack->setChannels(channels);
    } else if (bot.platform == QStringLiteral("discord")) {
      bot.discord = new DiscordConnector(store_.get(), this);
      bot.discord->setAccountId(bot.id);
      bot.discord->setDisplayName(bot.name);
      if (!channels.isEmpty()) bot.discord->setChannels(channels);
    } else if (bot.platform == QStringLiteral("arattai")) {
      bot.arattai = new ArattaiConnector(store_.get(), this);
      bot.arattai->setAccountId(bot.id);
      bot.arattai->setDisplayName(bot.name);
      if (!channels.isEmpty()) bot.arattai->setChannels(channels);
    }
    managedBots_.insert(bot.id, bot);
  }
  attachBotHooks(makeBotHooks());
  for (auto it = managedBots_.begin(); it != managedBots_.end(); ++it) {
    if (it->enabled) startManagedBot(it.value());
  }
}

void ServiceCore::startManagedBot(ManagedBot &bot)
{
  if (!bot.enabled) return;
  if (bot.telegram && bot.telegram->configured()) bot.telegram->start();
  else if (bot.slack && bot.slack->configured()) bot.slack->start();
  else if (bot.discord && bot.discord->configured()) bot.discord->start();
  else if (bot.arattai && bot.arattai->configured()) bot.arattai->start();
}

void ServiceCore::stopManagedBot(ManagedBot &bot)
{
  if (bot.telegram) bot.telegram->stop();
  if (bot.slack) bot.slack->stop();
  if (bot.discord) bot.discord->stop();
  if (bot.arattai) bot.arattai->stop();
}

QString ServiceCore::saveManagedBotConfig(const QString &platform, const QString &id,
                                          const QString &name, const QString &token,
                                          const QStringList &channels, const QString &clientId,
                                          const QString &clientSecret, const QString &starterMessage,
                                          bool enabled, bool verified)
{
  QString botId = id.trimmed();
  if (botId.isEmpty())
    botId = platform + QStringLiteral("-") + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
  auto it = managedBots_.find(botId);
  if (it == managedBots_.end()) it = managedBots_.insert(botId, ManagedBot{});
  ManagedBot &bot = it.value();
  bot.id = botId;
  bot.platform = platform;
  const QString cleanName = name.trimmed();
  bot.name = cleanName.isEmpty() ? platformLabel(platform) + QStringLiteral(" bot") : cleanName;
  const QString cleanStarter = starterMessage.trimmed();
  bot.starterMessage = cleanStarter.isEmpty() ? defaultStarterMessage() : cleanStarter;
  bot.enabled = enabled;
  bot.verified = verified;

  if (platform == QStringLiteral("telegram")) {
    if (!bot.telegram) bot.telegram = new TelegramConnector(store_.get(), this);
    bot.telegram->setAccountId(botId);
    bot.telegram->setDisplayName(bot.name);
    if (!token.trimmed().isEmpty()) bot.telegram->setToken(token);
  } else if (platform == QStringLiteral("slack")) {
    if (!bot.slack) bot.slack = new SlackConnector(store_.get(), this);
    bot.slack->setAccountId(botId);
    bot.slack->setDisplayName(bot.name);
    if (!token.trimmed().isEmpty()) bot.slack->setToken(token);
    bot.slack->setChannels(channels);
  } else if (platform == QStringLiteral("discord")) {
    if (!bot.discord) bot.discord = new DiscordConnector(store_.get(), this);
    bot.discord->setAccountId(botId);
    bot.discord->setDisplayName(bot.name);
    if (!token.trimmed().isEmpty()) bot.discord->setToken(token);
    bot.discord->setChannels(channels);
  } else if (platform == QStringLiteral("arattai")) {
    if (!bot.arattai) bot.arattai = new ArattaiConnector(store_.get(), this);
    bot.arattai->setAccountId(botId);
    bot.arattai->setDisplayName(bot.name);
    if (!token.trimmed().isEmpty()) bot.arattai->setAccessToken(token);
    if (!clientId.trimmed().isEmpty() || !clientSecret.trimmed().isEmpty()) {
      const QString cid = clientId.trimmed().isEmpty() ? bot.arattai->clientId() : clientId.trimmed();
      const QString csec = clientSecret.trimmed().isEmpty() ? bot.arattai->clientSecret() : clientSecret.trimmed();
      bot.arattai->setClientCredentials(cid, csec);
    }
    bot.arattai->setChannels(channels);
  }
  attachBotHooks(makeBotHooks());
  persistManagedBots();
  if (bot.enabled) startManagedBot(bot);
  else stopManagedBot(bot);
  return botId;
}

void ServiceCore::removeManagedBot(const QString &id)
{
  auto it = managedBots_.find(id);
  if (it == managedBots_.end()) return;
  ManagedBot bot = it.value();
  managedBots_.erase(it);
  if (bot.telegram) { bot.telegram->clearConfig(); delete bot.telegram; }
  if (bot.slack) { bot.slack->clearConfig(); delete bot.slack; }
  if (bot.discord) { bot.discord->clearConfig(); delete bot.discord; }
  if (bot.arattai) { bot.arattai->clearConfig(); delete bot.arattai; }
  for (auto jt = verifyJobs_.begin(); jt != verifyJobs_.end();) {
    if (jt->botId == id) jt = verifyJobs_.erase(jt);
    else ++jt;
  }
  persistManagedBots();
}

QJsonObject ServiceCore::verifyJobJson(const VerifyJob &job) const
{
  QJsonObject out{{QStringLiteral("id"), job.id},
                  {QStringLiteral("platform"), job.platform},
                  {QStringLiteral("bot_id"), job.botId},
                  {QStringLiteral("state"), job.state},
                  {QStringLiteral("step"), job.step},
                  {QStringLiteral("error"), job.error},
                  {QStringLiteral("pairing_code"), job.pairingCode},
                  {QStringLiteral("starter_message"), job.starterMessage},
                  {QStringLiteral("username"), job.username},
                  {QStringLiteral("channels"), QJsonArray::fromStringList(job.channels)}};
  if (!job.botId.isEmpty()) {
    if (const ManagedBot *bot = findManagedBot(job.botId)) out[QStringLiteral("bot")] = managedBotJson(*bot);
  }
  return out;
}

QString ServiceCore::startVerifyJob(VerifyJob job)
{
  job.id = QStringLiteral("verify-") + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
  job.startedAt = QDateTime::currentMSecsSinceEpoch();
  const QString jobId = job.id;
  verifyJobs_.insert(jobId, job);
  QTimer::singleShot(0, this, [this, jobId] { advanceVerifyJob(jobId); });
  return jobId;
}

void ServiceCore::finishVerifyJob(const QString &jobId, bool ok, const QString &error)
{
  auto it = verifyJobs_.find(jobId);
  if (it == verifyJobs_.end()) return;
  it->state = ok ? QStringLiteral("success") : QStringLiteral("failed");
  it->step = ok ? QStringLiteral("Successfully connected") : QStringLiteral("Connection failed");
  it->error = ok ? QString() : (error.isEmpty() ? QStringLiteral("Connection failed") : error);
  if (ok) it->pairingCode.clear();
}

void ServiceCore::cleanupVerifyJobs()
{
  verifyJobs_.clear();
}

void ServiceCore::advanceVerifyJob(const QString &jobId)
{
  auto it = verifyJobs_.find(jobId);
  if (it == verifyJobs_.end() || it->state != QStringLiteral("running")) return;
  if (!verifyNetwork_) verifyNetwork_ = new QNetworkAccessManager(this);
  const VerifyJob job = it.value();
  const auto sendJson = [this](const QNetworkRequest &request, const QByteArray &method,
                               const QByteArray &body,
                               std::function<void(int, const QByteArray &, const QString &)> done) {
    QNetworkReply *reply = method == "GET" ? verifyNetwork_->get(request)
                                           : verifyNetwork_->post(request, body);
    connect(reply, &QNetworkReply::finished, this, [reply, done] {
      const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
      const QByteArray data = reply->readAll();
      const QString netError = reply->error() == QNetworkReply::NoError ? QString() : reply->errorString();
      reply->deleteLater();
      if (done) done(status, data, netError);
    });
  };

  if (job.platform == QStringLiteral("slack")) {
    QNetworkRequest request{QUrl(verifySlackBase() + QStringLiteral("/auth.test"))};
    request.setRawHeader("Authorization", QByteArray("Bearer ") + job.token.toUtf8());
    request.setTransferTimeout(15000);
    sendJson(request, "GET", {}, [this, jobId](int status, const QByteArray &data, const QString &netError) {
      auto jt = verifyJobs_.find(jobId);
      if (jt == verifyJobs_.end() || jt->state != QStringLiteral("running")) return;
      if (status == 0 && !netError.isEmpty()) {
        finishVerifyJob(jobId, false, QStringLiteral("Could not reach Slack: ") + netError);
        return;
      }
      const QJsonObject root = QJsonDocument::fromJson(data).object();
      if (status >= 400 || !root.value(QStringLiteral("ok")).toBool(false)) {
        const QString detail = root.value(QStringLiteral("error")).toString(
            responseError(data, QString::number(status)));
        finishVerifyJob(jobId, false, QStringLiteral("Slack rejected the token: %1").arg(detail));
        return;
      }
      jt->stage = QStringLiteral("starter");
      jt->index = 0;
      jt->step = QStringLiteral("Sending a starter message to Slack…");
      QTimer::singleShot(0, this, [this, jobId] { sendVerifyStarter(jobId); });
    });
    return;
  }

  if (job.platform == QStringLiteral("discord")) {
    QNetworkRequest request{QUrl(verifyDiscordBase() + QStringLiteral("/users/@me"))};
    request.setRawHeader("Authorization", QByteArray("Bot ") + job.token.toUtf8());
    request.setTransferTimeout(15000);
    sendJson(request, "GET", {}, [this, jobId](int status, const QByteArray &data, const QString &netError) {
      auto jt = verifyJobs_.find(jobId);
      if (jt == verifyJobs_.end() || jt->state != QStringLiteral("running")) return;
      if (status == 0 && !netError.isEmpty()) {
        finishVerifyJob(jobId, false, QStringLiteral("Could not reach Discord: ") + netError);
        return;
      }
      const QJsonObject root = QJsonDocument::fromJson(data).object();
      if (status >= 400 || root.value(QStringLiteral("id")).toString().isEmpty()) {
        const QString detail = responseError(data, QString::number(status));
        finishVerifyJob(jobId, false, QStringLiteral("Discord rejected the token: %1").arg(detail));
        return;
      }
      jt->stage = QStringLiteral("starter");
      jt->index = 0;
      jt->step = QStringLiteral("Checking Discord channels…");
      QTimer::singleShot(0, this, [this, jobId] { sendVerifyStarter(jobId); });
    });
    return;
  }

  if (job.platform == QStringLiteral("arattai")) {
    if (!job.accessToken.isEmpty()) {
      it = verifyJobs_.find(jobId);
      if (it == verifyJobs_.end() || it->state != QStringLiteral("running")) return;
      it->stage = QStringLiteral("starter");
      it->index = 0;
      it->step = QStringLiteral("Sending a starter message to Arattai…");
      QTimer::singleShot(0, this, [this, jobId] { sendVerifyStarter(jobId); });
      return;
    }
    QUrl url(verifyArattaiTokenUrl());
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("client_id"), job.clientId);
    query.addQueryItem(QStringLiteral("client_secret"), job.clientSecret);
    query.addQueryItem(QStringLiteral("grant_type"), QStringLiteral("client_credentials"));
    query.addQueryItem(QStringLiteral("scope"), QStringLiteral("Arattai.Channels.READ,Arattai.Messages.CREATE"));
    url.setQuery(query);
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
    request.setTransferTimeout(15000);
    sendJson(request, "POST", QByteArray(), [this, jobId](int status, const QByteArray &data, const QString &netError) {
      auto jt = verifyJobs_.find(jobId);
      if (jt == verifyJobs_.end() || jt->state != QStringLiteral("running")) return;
      if (status == 0 && !netError.isEmpty()) {
        finishVerifyJob(jobId, false, QStringLiteral("Could not reach Arattai: ") + netError);
        return;
      }
      const QJsonObject root = QJsonDocument::fromJson(data).object();
      const QString token = root.value(QStringLiteral("access_token")).toString();
      if (status >= 400 || token.isEmpty()) {
        const QString detail = root.value(QStringLiteral("error")).toString(
            root.value(QStringLiteral("message")).toString(responseError(data, QString::number(status))));
        finishVerifyJob(jobId, false, QStringLiteral("Arattai rejected the credentials: %1").arg(detail));
        return;
      }
      jt->accessToken = token;
      jt->stage = QStringLiteral("starter");
      jt->index = 0;
      jt->step = QStringLiteral("Sending a starter message to Arattai…");
      QTimer::singleShot(0, this, [this, jobId] { sendVerifyStarter(jobId); });
    });
    return;
  }

  if (job.platform == QStringLiteral("telegram")) {
    QNetworkRequest request{QUrl(verifyTelegramBase() + QStringLiteral("/bot%1/getMe").arg(job.token))};
    request.setTransferTimeout(15000);
    sendJson(request, "GET", {}, [this, jobId](int status, const QByteArray &data, const QString &netError) {
      auto jt = verifyJobs_.find(jobId);
      if (jt == verifyJobs_.end() || jt->state != QStringLiteral("running")) return;
      if (status == 0 && !netError.isEmpty()) {
        finishVerifyJob(jobId, false, QStringLiteral("Could not reach Telegram: ") + netError);
        return;
      }
      const QJsonObject root = QJsonDocument::fromJson(data).object();
      if (status >= 400 || !root.value(QStringLiteral("ok")).toBool(false)) {
        const QString detail = root.value(QStringLiteral("description")).toString(
            responseError(data, QString::number(status)));
        finishVerifyJob(jobId, false, QStringLiteral("Telegram rejected the bot token: %1").arg(detail));
        return;
      }
      const QJsonObject result = root.value(QStringLiteral("result")).toObject();
      jt->username = result.value(QStringLiteral("username")).toString();
      const QString botId = saveManagedBotConfig(QStringLiteral("telegram"), jt->botId, jt->name,
                                                 jt->token, {}, {}, {}, jt->starterMessage, true, false);
      ManagedBot *bot = findManagedBot(botId);
      if (bot && bot->telegram) bot->telegram->start();
      QVector<QJsonObject> chats;
      if (bot && bot->telegram) chats = bot->telegram->chats();
      if (chats.isEmpty()) {
        jt->state = QStringLiteral("pairing");
        jt->pairingCode = bot && bot->telegram ? bot->telegram->generatePairingCode() : QString();
        const QString handle = jt->username.isEmpty() ? QStringLiteral("your bot")
                                                      : QStringLiteral("@") + jt->username;
        jt->step = QStringLiteral("Send /pair %1 to %2 in Telegram").arg(jt->pairingCode, handle);
        return;
      }
      QStringList chatIds;
      for (const QJsonObject &row : chats) {
        const QString chatId = row.value(QStringLiteral("chat_id")).toString();
        if (!chatId.isEmpty() && !chatIds.contains(chatId)) chatIds << chatId;
      }
      jt->stage = QStringLiteral("starter");
      jt->channels = chatIds;
      jt->index = 0;
      jt->step = QStringLiteral("Sending a starter message on Telegram…");
      QTimer::singleShot(0, this, [this, jobId] { sendVerifyStarter(jobId); });
    });
    return;
  }

  finishVerifyJob(jobId, false, QStringLiteral("Unknown integration platform"));
}

void ServiceCore::sendVerifyStarter(const QString &jobId)
{
  auto it = verifyJobs_.find(jobId);
  if (it == verifyJobs_.end() || it->state != QStringLiteral("running")) return;
  if (!verifyNetwork_) verifyNetwork_ = new QNetworkAccessManager(this);
  const VerifyJob job = it.value();
  if (job.index >= job.channels.size()) {
    const QString token = job.platform == QStringLiteral("arattai") ? job.accessToken : job.token;
    const QStringList botChannels = job.platform == QStringLiteral("telegram") ? QStringList() : job.channels;
    saveManagedBotConfig(job.platform, job.botId, job.name, token, botChannels, job.clientId,
                         job.clientSecret, job.starterMessage, true, true);
    finishVerifyJob(jobId, true);
    return;
  }
  const QString channel = job.channels.at(job.index);
  const auto sendJson = [this](const QNetworkRequest &request, const QByteArray &method,
                               const QByteArray &body,
                               std::function<void(int, const QByteArray &, const QString &)> done) {
    QNetworkReply *reply = method == "GET" ? verifyNetwork_->get(request)
                                           : verifyNetwork_->post(request, body);
    connect(reply, &QNetworkReply::finished, this, [reply, done] {
      const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
      const QByteArray data = reply->readAll();
      const QString netError = reply->error() == QNetworkReply::NoError ? QString() : reply->errorString();
      reply->deleteLater();
      if (done) done(status, data, netError);
    });
  };
  const auto advance = [this, jobId] {
    auto jt = verifyJobs_.find(jobId);
    if (jt == verifyJobs_.end() || jt->state != QStringLiteral("running")) return;
    jt->index += 1;
    QTimer::singleShot(0, this, [this, jobId] { sendVerifyStarter(jobId); });
  };

  if (job.platform == QStringLiteral("slack")) {
    auto jt = verifyJobs_.find(jobId);
    if (jt != verifyJobs_.end())
      jt->step = QStringLiteral("Sending a starter message to %1…").arg(channel);
    QNetworkRequest request{QUrl(verifySlackBase() + QStringLiteral("/chat.postMessage"))};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json; charset=utf-8"));
    request.setRawHeader("Authorization", QByteArray("Bearer ") + job.token.toUtf8());
    request.setTransferTimeout(15000);
    const QJsonObject body{{QStringLiteral("channel"), channel},
                           {QStringLiteral("text"), job.starterMessage.left(3900)}};
    sendJson(request, "POST", QJsonDocument(body).toJson(QJsonDocument::Compact),
             [this, jobId, channel](int status, const QByteArray &data, const QString &netError) {
      if (status == 0 && !netError.isEmpty()) {
        finishVerifyJob(jobId, false, QStringLiteral("Could not reach Slack: ") + netError);
        return;
      }
      const QJsonObject root = QJsonDocument::fromJson(data).object();
      if (status >= 400 || !root.value(QStringLiteral("ok")).toBool(false)) {
        const QString detail = root.value(QStringLiteral("error")).toString(
            responseError(data, QString::number(status)));
        finishVerifyJob(jobId, false,
                        QStringLiteral("Slack could not post to %1: %2").arg(channel, detail));
        return;
      }
      auto jt = verifyJobs_.find(jobId);
      if (jt == verifyJobs_.end() || jt->state != QStringLiteral("running")) return;
      jt->index += 1;
      QTimer::singleShot(0, this, [this, jobId] { sendVerifyStarter(jobId); });
    });
    return;
  }

  if (job.platform == QStringLiteral("discord")) {
    auto jt = verifyJobs_.find(jobId);
    if (jt != verifyJobs_.end())
      jt->step = QStringLiteral("Checking Discord channel %1…").arg(channel);
    const QString encoded = QString::fromLatin1(QUrl::toPercentEncoding(channel));
    QNetworkRequest request{QUrl(verifyDiscordBase() + QStringLiteral("/channels/") + encoded)};
    request.setRawHeader("Authorization", QByteArray("Bot ") + job.token.toUtf8());
    request.setTransferTimeout(15000);
    sendJson(request, "GET", {}, [this, jobId, channel, encoded, job, sendJson, advance](
                                  int status, const QByteArray &data, const QString &netError) {
      Q_UNUSED(sendJson);
      Q_UNUSED(advance);
      if (status == 0 && !netError.isEmpty()) {
        finishVerifyJob(jobId, false, QStringLiteral("Could not reach Discord: ") + netError);
        return;
      }
      if (status >= 400) {
        const QString detail = responseError(data, QString::number(status));
        finishVerifyJob(jobId, false,
                        QStringLiteral("Discord channel %1 is not accessible: %2").arg(channel, detail));
        return;
      }
      auto jt = verifyJobs_.find(jobId);
      if (jt == verifyJobs_.end() || jt->state != QStringLiteral("running")) return;
      jt->step = QStringLiteral("Sending a starter message to %1…").arg(channel);
      QNetworkRequest post{QUrl(verifyDiscordBase() + QStringLiteral("/channels/") + encoded
                                + QStringLiteral("/messages"))};
      post.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json; charset=utf-8"));
      post.setRawHeader("Authorization", QByteArray("Bot ") + job.token.toUtf8());
      post.setTransferTimeout(15000);
      const QJsonObject body{{QStringLiteral("content"), job.starterMessage.left(2000)}};
      QNetworkReply *reply = verifyNetwork_->post(post, QJsonDocument(body).toJson(QJsonDocument::Compact));
      connect(reply, &QNetworkReply::finished, this, [this, reply, jobId, channel] {
        const int postStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray postData = reply->readAll();
        const QString postError = reply->error() == QNetworkReply::NoError ? QString() : reply->errorString();
        reply->deleteLater();
        if (postStatus == 0 && !postError.isEmpty()) {
          finishVerifyJob(jobId, false, QStringLiteral("Could not reach Discord: ") + postError);
          return;
        }
        const QJsonObject root = QJsonDocument::fromJson(postData).object();
        if (postStatus >= 400 || root.value(QStringLiteral("id")).toString().isEmpty()) {
          const QString detail = responseError(postData, QString::number(postStatus));
          finishVerifyJob(jobId, false,
                          QStringLiteral("Discord could not post to %1: %2").arg(channel, detail));
          return;
        }
        auto jt2 = verifyJobs_.find(jobId);
        if (jt2 == verifyJobs_.end() || jt2->state != QStringLiteral("running")) return;
        jt2->index += 1;
        QTimer::singleShot(0, this, [this, jobId] { sendVerifyStarter(jobId); });
      });
    });
    return;
  }

  if (job.platform == QStringLiteral("arattai")) {
    auto jt = verifyJobs_.find(jobId);
    if (jt != verifyJobs_.end())
      jt->step = QStringLiteral("Sending a starter message to %1…").arg(channel);
    const QString encoded = QString::fromLatin1(QUrl::toPercentEncoding(channel));
    QNetworkRequest request{QUrl(verifyArattaiBase() + QStringLiteral("/channels/") + encoded
                                 + QStringLiteral("/messages"))};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json; charset=utf-8"));
    request.setRawHeader("Authorization", QByteArray("Bearer ") + job.accessToken.toUtf8());
    request.setTransferTimeout(15000);
    const QJsonObject body{{QStringLiteral("text"), job.starterMessage.left(1000000)}};
    sendJson(request, "POST", QJsonDocument(body).toJson(QJsonDocument::Compact),
             [this, jobId, channel](int status, const QByteArray &data, const QString &netError) {
      if (status == 0 && !netError.isEmpty()) {
        finishVerifyJob(jobId, false, QStringLiteral("Could not reach Arattai: ") + netError);
        return;
      }
      const QJsonObject root = QJsonDocument::fromJson(data).object();
      if (status >= 400 || root.contains(QStringLiteral("error"))) {
        const QString detail = responseError(data, QString::number(status));
        finishVerifyJob(jobId, false,
                        QStringLiteral("Arattai could not post to %1: %2").arg(channel, detail));
        return;
      }
      auto jt = verifyJobs_.find(jobId);
      if (jt == verifyJobs_.end() || jt->state != QStringLiteral("running")) return;
      jt->index += 1;
      QTimer::singleShot(0, this, [this, jobId] { sendVerifyStarter(jobId); });
    });
    return;
  }

  if (job.platform == QStringLiteral("telegram")) {
    auto jt = verifyJobs_.find(jobId);
    if (jt != verifyJobs_.end()) jt->step = QStringLiteral("Sending a starter message on Telegram…");
    QNetworkRequest request{QUrl(verifyTelegramBase() + QStringLiteral("/bot%1/sendMessage").arg(job.token))};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json; charset=utf-8"));
    request.setTransferTimeout(15000);
    const QJsonObject body{{QStringLiteral("chat_id"), channel},
                           {QStringLiteral("text"), job.starterMessage.left(3900)},
                           {QStringLiteral("disable_web_page_preview"), true}};
    sendJson(request, "POST", QJsonDocument(body).toJson(QJsonDocument::Compact),
             [this, jobId, channel](int status, const QByteArray &data, const QString &netError) {
      if (status == 0 && !netError.isEmpty()) {
        finishVerifyJob(jobId, false, QStringLiteral("Could not reach Telegram: ") + netError);
        return;
      }
      const QJsonObject root = QJsonDocument::fromJson(data).object();
      if (status >= 400 || !root.value(QStringLiteral("ok")).toBool(false)) {
        const QString detail = root.value(QStringLiteral("description")).toString(
            responseError(data, QString::number(status)));
        finishVerifyJob(jobId, false,
                        QStringLiteral("Telegram could not send to chat %1: %2").arg(channel, detail));
        return;
      }
      auto jt = verifyJobs_.find(jobId);
      if (jt == verifyJobs_.end() || jt->state != QStringLiteral("running")) return;
      jt->index += 1;
      QTimer::singleShot(0, this, [this, jobId] { sendVerifyStarter(jobId); });
    });
    return;
  }

  finishVerifyJob(jobId, false, QStringLiteral("Unknown integration platform"));
}

void ServiceCore::pollVerifyJobs()
{
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  const QStringList ids = verifyJobs_.keys();
  for (const QString &id : ids) {
    auto it = verifyJobs_.find(id);
    if (it == verifyJobs_.end() || it->state != QStringLiteral("pairing")) continue;
    if (now - it->startedAt > 10 * 60 * 1000) {
      finishVerifyJob(id, false, QStringLiteral("Pairing timed out. Generate a new code and try again."));
      continue;
    }
    if (it->platform != QStringLiteral("telegram")) continue;
    ManagedBot *bot = findManagedBot(it->botId);
    if (!bot || !bot->telegram) continue;
    QStringList chatIds;
    const QVector<QJsonObject> chats = bot->telegram->chats();
    for (const QJsonObject &row : chats) {
      const QString chatId = row.value(QStringLiteral("chat_id")).toString();
      if (!chatId.isEmpty() && !chatIds.contains(chatId)) chatIds << chatId;
    }
    if (chatIds.isEmpty()) continue;
    it->state = QStringLiteral("running");
    it->step = QStringLiteral("Sending a starter message on Telegram…");
    it->channels = chatIds;
    it->index = 0;
    QTimer::singleShot(0, this, [this, id] { sendVerifyStarter(id); });
  }
}

void ServiceCore::notifyDetached(const QString &title, const QString &body, const QString &kind)
{
  if (!detachedNotifications_ || !buffers_.isEmpty()) return;
  notify::send(title.trimmed().isEmpty() ? QStringLiteral("LazyCode") : title, body, kind);
}

void ServiceCore::notifyTelegramResult(const QJsonObject &task)
{
  const QString deliver = task.value(QStringLiteral("deliver")).toString();
  const QString origin = task.value(QStringLiteral("origin")).toString();
  const QString text = QStringLiteral("Task #%1 — %2")
                           .arg(task.value(QStringLiteral("id")).toString().right(4),
                                summaryForTask(task));
  if (telegram_ && telegram_->configured()
      && (deliver == QStringLiteral("telegram") || origin == QStringLiteral("telegram")))
    telegram_->broadcast(text);
  if (slack_ && slack_->configured()
      && (deliver == QStringLiteral("slack") || origin == QStringLiteral("slack")))
    slack_->broadcast(text);
  if (discord_ && discord_->configured()
      && (deliver == QStringLiteral("discord") || origin == QStringLiteral("discord")))
    discord_->broadcast(text);
  if (arattai_ && arattai_->configured()
      && (deliver == QStringLiteral("arattai") || origin == QStringLiteral("arattai")))
    arattai_->broadcast(text);
}

} // namespace lazycoder::service
