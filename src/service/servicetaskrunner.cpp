#include "service/servicetaskrunner.h"

#include "core/modelpresets.h"

#include "core/paths.h"
#include "core/tokens.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QTimer>
#include <QUuid>

namespace lazycoder::service {
namespace {

constexpr int kDefaultCheckTimeoutMs = 120000;
constexpr int kMaxRepairAttempts = 3;

QString taskTitleFor(const QString &prompt)
{
  const QString first = prompt.trimmed().section(QLatin1Char('\n'), 0, 0).trimmed();
  return first.left(60).isEmpty() ? QStringLiteral("Task") : first.left(60);
}

} // namespace

ServiceTaskRunner::ServiceTaskRunner(ServiceStore *store, QObject *parent)
    : QObject(parent), store_(store)
{
  settings_ = AppSettings::load(paths::settingsFile());
  // Background, remote and scheduled tasks always ask before writing files or
  // running commands: the approval queue is the only gate.
  settings_.permissionRead = true;
  settings_.permissionWrite = false;
  settings_.permissionCommands = false;

  conversations_ = std::make_unique<ConversationStore>(paths::userDataDir());
  conversations_->load();
  mcp_ = std::make_unique<McpManager>(settings_.mcpServers, this);
  agent_ = std::make_unique<AgentLoop>(conversations_.get(), &settings_, this);
  agent_->setMcpManager(mcp_.get());
  agent_->setModelProvider([this] { return modelConfig(); });
  QTimer::singleShot(0, this, [this] { if (mcp_) mcp_->start(); });

  connect(agent_.get(), &AgentLoop::turnFinished, this, &ServiceTaskRunner::onTurnFinished);
  connect(agent_.get(), &AgentLoop::turnFailed, this, &ServiceTaskRunner::onTurnFailed);

  connect(agent_.get(), &AgentLoop::approvalRequested, this,
          [this](const QString &sessionId, const QString &toolCallId, const QString &kind,
                 const QString &description) {
            if (sessionId != sessionId_ || taskId_.isEmpty()) return;
            qint64 ttl = 300000;
            if (qEnvironmentVariableIsSet("LAZYCODER_APPROVAL_TTL_MS"))
              ttl = qMax<qint64>(50, qEnvironmentVariableIntValue("LAZYCODER_APPROVAL_TTL_MS"));
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            QJsonObject approval = store_->addApproval(
                QJsonObject{{QStringLiteral("id"), toolCallId},
                            {QStringLiteral("task_id"), taskId_},
                            {QStringLiteral("session_id"), sessionId_},
                            {QStringLiteral("kind"), kind},
                            {QStringLiteral("description"), description},
                            {QStringLiteral("detail"), description},
                            {QStringLiteral("created_at"), double(now)},
                            {QStringLiteral("expires_at"), double(now + ttl)},
                            {QStringLiteral("status"), QStringLiteral("pending")}});
            updateTask(QJsonObject{{QStringLiteral("status"), QStringLiteral("waiting_approval")},
                                   {QStringLiteral("error"), QString()}});
            log(QStringLiteral("warn"),
                QStringLiteral("Approval needed (%1): %2").arg(kind, description));
            if (!approval.isEmpty()) emit approvalRequested(approval);
          });

  // Background tasks cannot host interactive plan/question panels: settle
  // them so the turn never hangs forever.
  connect(agent_.get(), &AgentLoop::questionAsked, this,
          [this](const QString &sessionId, const QString &toolCallId, const QJsonArray &) {
            if (sessionId != sessionId_) return;
            agent_->answerQuestion(toolCallId, QJsonObject(), true);
            log(QStringLiteral("info"), QStringLiteral("A question was dismissed (no UI attached)"));
          });
  connect(agent_.get(), &AgentLoop::planProposed, this,
          [this](const QString &sessionId, const QString &toolCallId, const QString &) {
            if (sessionId != sessionId_) return;
            agent_->answerPlan(toolCallId, false,
                               QStringLiteral("Plan approval is not available in background tasks."));
          });
  connect(agent_.get(), &AgentLoop::systemNote, this,
          [this](const QString &sessionId, const QString &text) {
            if (sessionId == sessionId_ && !text.trimmed().isEmpty())
              log(QStringLiteral("info"), text.left(400));
          });
}

ServiceTaskRunner::~ServiceTaskRunner()
{
  if (mcp_) mcp_->stop();
  if (checkProcess_) {
    checkProcess_->kill();
    checkProcess_->waitForFinished(500);
  }
}

ModelConfig ServiceTaskRunner::modelConfig() const
{
  ModelConfig config;
  config.baseUrl = settings_.baseUrl;
  config.apiKey = settings_.baseUrl.contains(QStringLiteral("chat.lazyconverter.space")) ||
                          settings_.baseUrl.contains(QStringLiteral("127.0.0.1:8787"))
                      ? SecretStore::get(QStringLiteral("websiteToken"), paths::secretsFile())
                      : SecretStore::get(QStringLiteral("apiKey"), paths::secretsFile());
  if (config.apiKey.trimmed().isEmpty()
      && settings_.baseUrl.contains(QStringLiteral("chat.lazyconverter.space"))) {
    config.apiKey = defaultLazyCodeApiKey();
  }
  config.model = settings_.model;
  config.providerHint = settings_.baseUrl.contains(QStringLiteral("anthropic"))
                            ? QStringLiteral("anthropic")
                            : QStringLiteral("openai");
  config.temperature = settings_.temperature;
  config.maxTokens = settings_.maxTokens;
  return config;
}

QStringList ServiceTaskRunner::projectFacts() const
{
  if (!store_ || project_.isEmpty()) return {};
  QStringList out;
  for (const QJsonObject &fact : store_->facts(project_)) {
    const QString text = fact.value(QStringLiteral("text")).toString().trimmed();
    if (!text.isEmpty()) out << text;
  }
  return out;
}

void ServiceTaskRunner::applyAgent(const QJsonObject &agent)
{
  const QString model = agent.value(QStringLiteral("model")).toString().trimmed();
  if (model.isEmpty()) return;
  if (model.contains(QLatin1Char('/')) && model.startsWith(QStringLiteral("opencode/"))) {
    settings_.agentEngine = QStringLiteral("opencode");
    settings_.opencodeModel = model;
  } else if (model.startsWith(QStringLiteral("claude"))) {
    settings_.agentEngine = QStringLiteral("claude");
    settings_.claudeModel = model;
  } else {
    settings_.agentEngine = QStringLiteral("local");
    settings_.model = model;
  }
}

void ServiceTaskRunner::log(const QString &level, const QString &message)
{
  if (taskId_.isEmpty()) return;
  if (store_) store_->addLog(taskId_, level, message);
  emit logAdded(taskId_, level, message);
}

void ServiceTaskRunner::updateTask(const QJsonObject &fields)
{
  if (!store_ || taskId_.isEmpty()) return;
  store_->updateTask(taskId_, fields);
  emit taskUpdated(store_->task(taskId_));
}

bool ServiceTaskRunner::startTask(const QJsonObject &task)
{
  if (busy_) return false;
  taskId_ = task.value(QStringLiteral("id")).toString();
  if (taskId_.isEmpty()) return false;
  project_ = task.value(QStringLiteral("project")).toString();
  if (project_.isEmpty()) project_ = settings_.lastWorkspace;
  if (project_.isEmpty() || !QFileInfo(project_).isDir())
    project_ = QDir::currentPath();
  attempts_ = task.value(QStringLiteral("attempts")).toInt();
  cancelled_ = false;
  pendingResult_.clear();
  sessionId_ = task.value(QStringLiteral("session_id")).toString();
  startedMs_ = QDateTime::currentMSecsSinceEpoch();

  agentDef_ = QJsonObject();
  const QString agentId = task.value(QStringLiteral("agent_id")).toString();
  if (!agentId.isEmpty() && store_) {
    agentDef_ = store_->agent(agentId);
    if (!agentDef_.isEmpty()) applyAgent(agentDef_);
  }

  QString content = task.value(QStringLiteral("prompt")).toString();
  const QString instructions = agentDef_.value(QStringLiteral("instructions")).toString().trimmed();
  if (!instructions.isEmpty())
    content = QStringLiteral("Agent instructions (follow these for this task):\n%1\n\n%2")
                  .arg(instructions, content);
  const QStringList facts = projectFacts();
  if (!facts.isEmpty()) {
    content = QStringLiteral("Known project facts (context only, may be stale):\n- %1\n\n%2")
                  .arg(facts.join(QStringLiteral("\n- ")), content);
  }

  checkCommand_ = task.value(QStringLiteral("check_command")).toString().trimmed();
  if (checkCommand_.isEmpty() && store_ && !project_.isEmpty())
    checkCommand_ = store_->projectCheck(project_);

  const QString title = task.value(QStringLiteral("title")).toString().isEmpty()
      ? taskTitleFor(task.value(QStringLiteral("prompt")).toString())
      : task.value(QStringLiteral("title")).toString();
  if (sessionId_.isEmpty() || !conversations_->find(sessionId_)) {
    Session &session = conversations_->create(title, project_, QStringLiteral("agent"),
                                              settings_.model);
    sessionId_ = session.id;
    conversations_->save();
  }

  busy_ = true;
  updateTask(QJsonObject{{QStringLiteral("status"), QStringLiteral("running")},
                         {QStringLiteral("session_id"), sessionId_},
                         {QStringLiteral("project"), project_},
                         {QStringLiteral("started_at"), double(startedMs_)},
                         {QStringLiteral("error"), QString()},
                         {QStringLiteral("check_command"), checkCommand_},
                         {QStringLiteral("attempts"), attempts_}});
  log(QStringLiteral("info"),
      QStringLiteral("Task started in %1%2")
          .arg(project_, checkCommand_.isEmpty()
                              ? QStringLiteral(" (no check command)")
                              : QStringLiteral(" — check: ") + checkCommand_));

  const int limitSec = task.value(QStringLiteral("time_limit_sec")).toInt();
  const int effectiveLimit = limitSec > 0
      ? limitSec
      : agentDef_.value(QStringLiteral("time_limit_sec")).toInt();
  if (effectiveLimit > 0) {
    if (!limitTimer_) {
      limitTimer_ = new QTimer(this);
      limitTimer_->setSingleShot(true);
      connect(limitTimer_, &QTimer::timeout, this, [this] {
        if (!busy_) return;
        log(QStringLiteral("error"), QStringLiteral("Time limit exceeded"));
        if (checkProcess_) checkProcess_->kill();
        agent_->cancelSession(sessionId_);
        finishTask(QStringLiteral("failed"), QString(), QStringLiteral("Time limit exceeded"), false);
      });
    }
    limitTimer_->start(effectiveLimit * 1000);
  }

  startTurn(content);
  return true;
}

void ServiceTaskRunner::startTurn(const QString &content)
{
  AgentLoop::Request request;
  request.sessionId = sessionId_;
  request.requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
  request.content = content;
  request.mode = QStringLiteral("agent");
  request.model = modelConfig();
  requestId_ = request.requestId;
  updateTask(QJsonObject{{QStringLiteral("status"), QStringLiteral("running")}});
  if (!agent_->start(request)) {
    finishTask(QStringLiteral("failed"), QString(), QStringLiteral("Could not start the task"), false);
  }
}

void ServiceTaskRunner::onTurnFinished(const QString &sessionId, const QString &requestId)
{
  if (!busy_ || sessionId != sessionId_) return;
  if (!requestId.isEmpty() && requestId != requestId_) return;
  if (cancelled_) return;
  const QString summary = sessionSummary();
  pendingResult_ = summary;
  if (checkCommand_.isEmpty()) {
    // No check command: the result is explicitly unverified.
    finishTask(QStringLiteral("done"), summary, QString(), false);
    return;
  }
  updateTask(QJsonObject{{QStringLiteral("status"), QStringLiteral("checking")}});
  runCheck(summary);
}

void ServiceTaskRunner::onTurnFailed(const QString &sessionId, const QString &requestId,
                                     const QString &message, bool aborted)
{
  if (!busy_ || sessionId != sessionId_) return;
  if (!requestId.isEmpty() && requestId != requestId_) return;
  if (cancelled_ || aborted) return;
  finishTask(QStringLiteral("failed"), sessionSummary(), message, false);
}

QString ServiceTaskRunner::sessionSummary() const
{
  const Session *session = conversations_->find(sessionId_);
  if (!session) return QString();
  for (int i = session->messages.size() - 1; i >= 0; --i) {
    const Message &m = session->messages.at(i);
    if (m.isAssistant() && !m.content.trimmed().isEmpty()) return m.content.trimmed();
  }
  return QString();
}

double ServiceTaskRunner::sessionCost() const
{
  const Session *session = conversations_->find(sessionId_);
  if (!session) return 0;
  double total = 0;
  for (const Message &m : session->messages)
    total += m.usage.value(QStringLiteral("costUsd")).toDouble();
  return total;
}

void ServiceTaskRunner::runCheck(const QString &summary)
{
  if (!checkProcess_) {
    checkProcess_ = new QProcess(this);
    checkProcess_->setProcessChannelMode(QProcess::MergedChannels);
    connect(checkProcess_, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this](int exitCode, QProcess::ExitStatus status) {
              QString output = QString::fromUtf8(checkProcess_->readAllStandardOutput());
              if (status == QProcess::CrashExit)
                output += QStringLiteral("\n[check command crashed]");
              onCheckFinished(exitCode, output);
            });
    connect(checkProcess_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
      if (error != QProcess::FailedToStart) return;
      onCheckFinished(-1, QStringLiteral("Could not start check command: ") +
                              checkProcess_->errorString());
    });
  }
  if (!checkTimer_) {
    checkTimer_ = new QTimer(this);
    checkTimer_->setSingleShot(true);
    connect(checkTimer_, &QTimer::timeout, this, [this] {
      if (checkProcess_ && checkProcess_->state() != QProcess::NotRunning) {
        checkProcess_->kill();
        onCheckFinished(-1, QStringLiteral("Check command timed out after %1s")
                                .arg(kDefaultCheckTimeoutMs / 1000));
      }
    });
  }
  const QString remaining = pendingResult_.isEmpty() ? QString() : pendingResult_;
  Q_UNUSED(remaining);
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("LAZYCODER_TASK_ID"), taskId_);
  checkProcess_->setProcessEnvironment(env);
  checkProcess_->setWorkingDirectory(project_);
  log(QStringLiteral("info"), QStringLiteral("Running check: %1").arg(checkCommand_));
#ifdef Q_OS_WIN
  checkProcess_->start(QStringLiteral("cmd"), {QStringLiteral("/c"), checkCommand_});
#else
  checkProcess_->start(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), checkCommand_});
#endif
  checkTimer_->start(kDefaultCheckTimeoutMs);
  Q_UNUSED(summary);
}

void ServiceTaskRunner::onCheckFinished(int exitCode, const QString &output)
{
  if (!busy_ || cancelled_) return;
  if (checkTimer_ && checkTimer_->isActive()) checkTimer_->stop();
  const QString trimmed = output.trimmed().right(6000);
  if (exitCode == 0) {
    log(QStringLiteral("info"), QStringLiteral("Check passed"));
    updateTask(QJsonObject{{QStringLiteral("check_output"), trimmed}});
    finishTask(QStringLiteral("done"), pendingResult_, QString(), true);
    return;
  }
  if (attempts_ >= kMaxRepairAttempts) {
    updateTask(QJsonObject{{QStringLiteral("check_output"), trimmed}});
    finishTask(QStringLiteral("failed"), pendingResult_,
               QStringLiteral("Check failed after %1 repair attempts").arg(kMaxRepairAttempts),
               false);
    return;
  }
  ++attempts_;
  updateTask(QJsonObject{{QStringLiteral("attempts"), attempts_},
                         {QStringLiteral("check_output"), trimmed}});
  log(QStringLiteral("warn"),
      QStringLiteral("Check failed (exit %1) — repair attempt %2 of %3")
          .arg(exitCode).arg(attempts_).arg(kMaxRepairAttempts));
  const QString repair = QStringLiteral(
      "The project check command failed (repair attempt %1 of %2).\n"
      "Command: %3\n"
      "Output:\n%4\n\n"
      "Fix the cause in the project. Do not change the check command or weaken the tests.")
      .arg(attempts_).arg(kMaxRepairAttempts).arg(checkCommand_, trimmed);
  startTurn(repair);
}

void ServiceTaskRunner::finishTask(const QString &status, const QString &result,
                                   const QString &error, bool verified)
{
  if (!busy_) return;
  busy_ = false;
  if (limitTimer_ && limitTimer_->isActive()) limitTimer_->stop();
  if (checkTimer_ && checkTimer_->isActive()) checkTimer_->stop();
  const Session *session = conversations_->find(sessionId_);
  const int filesChanged = session ? session->changes.size() : 0;
  double cost = sessionCost();
  QString finalError = error;
  QString finalStatus = status;
  const double costLimit = agentDef_.value(QStringLiteral("cost_limit_usd")).toDouble();
  if (costLimit > 0 && cost > costLimit) {
    finalStatus = QStringLiteral("failed");
    finalError = QStringLiteral("Spend limit exceeded ($%1 of $%2)")
                     .arg(cost, 0, 'f', 4).arg(costLimit, 0, 'f', 2);
  }
  const QString task = taskId_;
  updateTask(QJsonObject{{QStringLiteral("status"), finalStatus},
                         {QStringLiteral("result"), result.left(4000)},
                         {QStringLiteral("error"), finalError},
                         {QStringLiteral("verified"), verified ? 1 : 0},
                         {QStringLiteral("attempts"), attempts_},
                         {QStringLiteral("files_changed"), filesChanged},
                         {QStringLiteral("finished_at"), double(QDateTime::currentMSecsSinceEpoch())},
                         {QStringLiteral("unread"), 1}});
  conversations_->save();
  log(finalStatus == QStringLiteral("failed") ? QStringLiteral("error") : QStringLiteral("info"),
      finalStatus == QStringLiteral("done")
          ? (verified ? QStringLiteral("Done — check passed")
                      : QStringLiteral("Finished, not verified (no check command)"))
          : (finalError.isEmpty() ? finalStatus : finalError));
  const QJsonObject finished = store_->task(task);
  taskId_.clear();
  sessionId_.clear();
  requestId_.clear();
  cancelled_ = false;
  emit taskFinished(finished);
}

void ServiceTaskRunner::cancelCurrent()
{
  if (!busy_) return;
  cancelled_ = true;
  if (limitTimer_ && limitTimer_->isActive()) limitTimer_->stop();
  if (checkProcess_ && checkProcess_->state() != QProcess::NotRunning) checkProcess_->kill();
  if (agent_ && !sessionId_.isEmpty()) agent_->cancelSession(sessionId_);
  // Give the loop one event-loop turn to settle, then force the terminal state
  // so a cancel is never lost if the engine ignores it.
  const QString task = taskId_;
  QTimer::singleShot(1500, this, [this, task] {
    if (busy_ && taskId_ == task) {
      cancelled_ = true;
      finishTask(QStringLiteral("cancelled"), sessionSummary(), QStringLiteral("Cancelled"), false);
    }
  });
  finishTask(QStringLiteral("cancelled"), QString(), QStringLiteral("Cancelled"), false);
}

void ServiceTaskRunner::answerApproval(const QString &approvalId, bool approve)
{
  if (!agent_) return;
  agent_->answerApproval(approvalId, approve ? AgentLoop::ApprovalDecision::AllowOnce
                                             : AgentLoop::ApprovalDecision::Deny);
  if (busy_ && store_) {
    updateTask(QJsonObject{{QStringLiteral("status"), QStringLiteral("running")}});
  }
  if (store_) {
    const QJsonObject resolved = store_->approval(approvalId);
    if (!resolved.isEmpty()) emit approvalResolved(resolved);
  }
}

} // namespace lazycoder::service
