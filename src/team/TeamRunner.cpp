#include "TeamRunner.h"
#include "Actions.h"
#include "Interfaces.h"
#include "Memory.h"
#include "PromptLoader.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>

#include "agent/externalagent.h"
#include "core/modelpresets.h"
#include "core/tokens.h"
#include "ui/modelcatalog.h"

using namespace lazycoder;

namespace {

QString uuid()
{
  return QUuid::createUuid().toString();
}

QString ownerLabel(const Role& role)
{
  return role.modelLabel.isEmpty() ? role.name : role.name + QStringLiteral(" - ") + role.modelLabel;
}

const Role* findRole(const QVector<Role>& roles, const QString& roleId)
{
  for (const Role& role : roles)
    if (role.id == roleId) return &role;
  return nullptr;
}

const Role* firstJunior(const QVector<Role>& roles)
{
  for (const Role& role : roles)
    if (role.kind == RoleKind::Junior) return &role;
  return roles.isEmpty() ? nullptr : &roles.first();
}

const Role* firstSenior(const QVector<Role>& roles)
{
  for (const Role& role : roles)
    if (role.kind == RoleKind::Senior) return &role;
  for (const Role& role : roles)
    if (role.kind == RoleKind::Lead) return &role;
  return roles.isEmpty() ? nullptr : &roles.first();
}

const Role* leadRole(const QVector<Role>& roles)
{
  for (const Role& role : roles)
    if (role.kind == RoleKind::Lead) return &role;
  return roles.isEmpty() ? nullptr : &roles.first();
}

QString stripRolePrefix(const QString& rolePrompt, const QString& content)
{
  if (rolePrompt.isEmpty() || !content.startsWith(rolePrompt.trimmed())) return content;
  const int sep = content.indexOf(QStringLiteral("\n---\n"), rolePrompt.trimmed().size());
  return sep >= 0 ? content.mid(sep + 5) : content;
}

QString diffLines(const QString& before, const QString& after, int cap)
{
  QStringList removed = before.split(QLatin1Char('\n'));
  QStringList added;
  for (const QString& line : after.split(QLatin1Char('\n'))) {
    const int at = removed.indexOf(line);
    if (at >= 0)
      removed.removeAt(at);
    else
      added.append(line);
  }
  QStringList out;
  int total = 0;
  const auto push = [&out, &total, cap](const QString& line) {
    if (total >= cap) return;
    const QString clipped = line.left(160);
    out.append(clipped);
    total += clipped.size() + 1;
  };
  for (const QString& line : removed)
    if (!line.trimmed().isEmpty()) push(QStringLiteral("- ") + line);
  for (const QString& line : added)
    if (!line.trimmed().isEmpty()) push(QStringLiteral("+ ") + line);
  return out.join(QLatin1Char('\n'));
}

QStringList messageTokens(const QString& text)
{
  static const QSet<QString> kStop{
      QStringLiteral("the"), QStringLiteral("and"), QStringLiteral("with"), QStringLiteral("this"),
      QStringLiteral("that"), QStringLiteral("please"), QStringLiteral("make"), QStringLiteral("change"),
      QStringLiteral("update"), QStringLiteral("would"), QStringLiteral("should"), QStringLiteral("what"),
      QStringLiteral("when"), QStringLiteral("about"), QStringLiteral("your"), QStringLiteral("you"),
      QStringLiteral("currently"), QStringLiteral("working"), QStringLiteral("role"), QStringLiteral("chat"),
  };
  QStringList tokens;
  const QString lower = text.toLower();
  static const QRegularExpression wordRe(QStringLiteral("[a-z0-9]+"));
  for (const QRegularExpressionMatch& m : wordRe.globalMatch(lower)) {
    const QString token = m.captured();
    if (token.size() >= 4 && !kStop.contains(token) && !tokens.contains(token)) tokens.append(token);
  }
  return tokens;
}

bool isStatusQuestion(const QString& text)
{
  const QString lower = text.toLower();
  static const QStringList kStatus{QStringLiteral("what is"), QStringLiteral("what's"),
                                   QStringLiteral("what are"), QStringLiteral("status"),
                                   QStringLiteral("doing"), QStringLiteral("progress"),
                                   QStringLiteral("report"), QStringLiteral("who is working"),
                                   QStringLiteral("where are we"), QStringLiteral("summary"),
                                   QStringLiteral("summarize"), QStringLiteral("summarise")};
  for (const QString& needle : kStatus)
    if (lower.contains(needle)) return true;
  return false;
}

} // namespace

TeamRoleEngine resolveTeamRoleEngine(const Role& role, const ModelPickerData& catalog)
{
  const QString model = role.modelId.trimmed();
  if (model.isEmpty()) return {QStringLiteral("local"), QString()};
  if (const QString upstream = houseUpstreamForDisplay(model); !upstream.isEmpty())
    return {QStringLiteral("opencode"), upstream};
  if (catalog.websiteModels.contains(model)) return {QStringLiteral("opencode"), model};
  if (model.startsWith(QStringLiteral("opencode/"))) return {QStringLiteral("opencode"), model};
  if (catalog.detectedModels.value(QStringLiteral("opencode")).contains(model))
    return {QStringLiteral("opencode"), model};
  if (catalog.detectedModels.value(QStringLiteral("antigravity")).contains(model))
    return {QStringLiteral("antigravity"), model};
  if (catalog.claudeModels.contains(model) || model.startsWith(QStringLiteral("claude-")))
    return {QStringLiteral("claude"), model};
  // Any other endpoint model runs through LazyHarness (the primary engine).
  return {QStringLiteral("langchain"), model};
}

QVector<Ticket> parsePlanTickets(const QString& reply, const QVector<Role>& roles)
{
  QVector<Ticket> tickets;
  const Role* junior = firstJunior(roles);
  // Slice on every "TICKET:" marker, not just line starts: small models
  // often run all tickets together in one paragraph without newlines.
  QStringList slices;
  {
    static const QRegularExpression ticketRe(QStringLiteral("TICKET:"),
                                             QRegularExpression::CaseInsensitiveOption);
    QList<QRegularExpressionMatch> found;
    for (auto it = ticketRe.globalMatch(reply); it.hasNext();) found.append(it.next());
    for (int i = 0; i < found.size(); ++i) {
      const int start = found.at(i).capturedEnd();
      const int end = i + 1 < found.size() ? found.at(i + 1).capturedStart() : reply.size();
      slices.append(reply.mid(start, end - start));
    }
  }
  for (const QString& slice : slices) {
    if (tickets.size() >= 12) break;
    QString line;
    for (const QString& candidate : slice.split(QLatin1Char('\n'))) {
      line = candidate.trimmed();
      if (!line.isEmpty()) break;
    }
    if (line.startsWith(QLatin1Char('-')) || line.startsWith(QLatin1Char('*'))) line = line.mid(1).trimmed();
    const QStringList segments = line.split(QLatin1Char('|'));
    Ticket ticket;
    ticket.id = QStringLiteral("T%1").arg(tickets.size() + 1);
    ticket.title = segments.value(0).trimmed();
    ticket.goal = ticket.title;
    ticket.check = QStringLiteral("none");
    ticket.status = TicketStatus::Waiting;
    ticket.activity = QStringLiteral("Waiting to start");
    ticket.createdAt = QDateTime::currentDateTime();
    ticket.updatedAt = ticket.createdAt;
    QString ownerName;
    for (int i = 1; i < segments.size(); ++i) {
      const QString segment = segments.at(i).trimmed();
      if (segment.startsWith(QStringLiteral("OWNER:"), Qt::CaseInsensitive))
        ownerName = segment.mid(6).trimmed();
      else if (segment.startsWith(QStringLiteral("CHECK:"), Qt::CaseInsensitive))
        ticket.check = segment.mid(6).trimmed();
      else if (segment.startsWith(QStringLiteral("GOAL:"), Qt::CaseInsensitive))
        ticket.goal = segment.mid(5).trimmed();
    }
    const Role* owner = nullptr;
    if (!ownerName.isEmpty()) {
      for (const Role& role : roles) {
        if (role.name.compare(ownerName, Qt::CaseInsensitive) == 0 ||
            ownerName.contains(role.name, Qt::CaseInsensitive) ||
            role.name.contains(ownerName, Qt::CaseInsensitive)) {
          owner = &role;
          break;
        }
      }
    }
    if (!owner) owner = junior;
    if (!owner && !roles.isEmpty()) owner = &roles.first();
    if (!owner) continue;
    if (ticket.title.isEmpty()) ticket.title = ticket.goal;
    if (ticket.title.isEmpty()) continue;
    ticket.roleId = owner->id;
    ticket.owner = ownerLabel(*owner);
    tickets.append(ticket);
  }
  return tickets;
}

int teamTicketMatchScore(const QString& message, const Ticket& ticket)
{
  const QString lower = message.toLower();
  int score = 0;
  if (lower.contains(ticket.id.toLower())) score += 10;
  const QStringList tokens = messageTokens(message);
  const auto hits = [&tokens](const QString& haystack) {
    const QString lowerHaystack = haystack.toLower();
    int found = 0;
    for (const QString& token : tokens)
      if (lowerHaystack.contains(token)) ++found;
    return found;
  };
  score += hits(ticket.title) * 3;
  score += hits(ticket.goal) * 2;
  score += hits(ticket.owner) * 2;
  score += hits(ticket.activity);
  return score;
}

bool teamSeniorApproves(const QString& reply)
{
  const QString lower = reply.toLower();
  if (lower.contains(QStringLiteral("request changes")) || lower.contains(QStringLiteral("reject")) ||
      lower.contains(QStringLiteral("needs changes")) || lower.contains(QStringLiteral("not approved")))
    return false;
  if (lower.contains(QStringLiteral("approve"))) return true;
  return !reply.trimmed().isEmpty();
}

// ------------------------------------------------------------------- runner

TeamRunner::TeamRunner(ConversationStore* store, AppSettings* liveSettings, ModelCatalog* catalog,
                       QObject* parent)
    : QObject(parent), store_(store), live_(liveSettings), catalog_(catalog)
{
  projects_ = TeamProjectStore::load();
  // Roles must exist before resumeRunningProjects() runs at startup (the
  // TeamPage syncs again later, which only updates these entries).
  syncRoles(RoleStore::load());
  if (const Role* pm = roleById(QStringLiteral("pm"))) qInfo() << "[PM-PROMPT] P1 bytes=" << pm->prompt.toUtf8().size();
  qInfo() << "[PM-ROUTER] PM runner = AgentLoop (opencode)";
  watchdog_ = new QTimer(this);
  watchdog_->setInterval(5000);
  connect(watchdog_, &QTimer::timeout, this, &TeamRunner::watchdogTick);
  watchdog_->start();
}

void TeamRunner::setMcpManager(McpManager* manager)
{
  mcp_ = manager;
  for (auto it = agents_.begin(); it != agents_.end(); ++it)
    if (it->loop) it->loop->setMcpManager(manager);
}

void TeamRunner::syncRoles(const QVector<Role>& roles)
{
  roleOrder_.clear();
  for (const Role& role : roles) {
    roleOrder_.append(role.id);
    Role r = role;
    if (r.id == QStringLiteral("pm") && (r.modelId.isEmpty() || r.modelId == QStringLiteral("inherit"))) {
      if (live_ && !live_->opencodeModel.isEmpty()) {
        r.modelId = live_->opencodeModel;
        r.modelLabel = live_->opencodeModel;
      } else if (live_ && !live_->model.isEmpty()) {
        r.modelId = live_->model;
        r.modelLabel = live_->model;
      }
    }
    auto it = agents_.find(role.id);
    if (it == agents_.end()) {
      RoleAgent fresh;
      fresh.role = r;
      agents_.insert(role.id, fresh);
    } else {
      it->role = r;
    }
  }
  // Agents for deleted roles are kept (a loop may be mid-turn) but ignored:
  // the executor only schedules tickets, whose roleIds were resolved when
  // the ticket was created.
  emit boardChanged();
}

QVector<Role> TeamRunner::roles() const
{
  QVector<Role> out;
  for (const QString& id : roleOrder_)
    if (const RoleAgent* a = agent(id)) out.append(a->role);
  return out;
}

const Role* TeamRunner::roleById(const QString& id) const
{
  const RoleAgent* a = agent(id);
  return a ? &a->role : nullptr;
}

TeamRunner::RoleAgent* TeamRunner::agent(const QString& roleId)
{
  auto it = agents_.find(roleId);
  return it == agents_.end() ? nullptr : &it.value();
}

const TeamRunner::RoleAgent* TeamRunner::agent(const QString& roleId) const
{
  auto it = agents_.constFind(roleId);
  return it == agents_.constEnd() ? nullptr : &it.value();
}

bool TeamRunner::createProject(const QString& name, const QString& folder, const QString& prompt,
                               QString* error)
{
  const QString title = name.trimmed();
  const QString dir = QDir(folder.trimmed()).absolutePath();
  if (title.isEmpty()) {
    if (error) *error = QStringLiteral("Enter a workspace name.");
    return false;
  }
  if (!QFileInfo(dir).isDir()) {
    if (error) *error = QStringLiteral("Choose an existing folder for this workspace.");
    return false;
  }
  detachInFlightForNewProject();
  ++projectGeneration_;
  project_ = TeamProject{};
  project_.id = uuid();
  project_.name = title;
  project_.folder = dir;
  project_.prompt = prompt.trimmed();
  hasProject_ = true;
  stage_ = 0;
  paused_ = false;
  phase_ = Phase::None;
  activeTicketId_.clear();
  interruptRequested_ = false;
  seniorRetries_ = 0;
  planRetries_ = 0;

  for (const QString& roleId : roleOrder_) {
    if (RoleAgent* a = agent(roleId)) {
      // A new project must never reuse another project's role/PM chats.
      a->sessionId.clear();
      ensureRoleSession(*a);
    }
  }
  recordActivity(QStringLiteral("Team workspace created — tech lead planning"));
  persist();
  emit projectSaved();
  emit boardChanged();
  emit notifyUser(QStringLiteral("Team workspace “%1” created. Planning with the tech lead…").arg(title));
  makePlan();
  return true;
}

void TeamRunner::makePlan()
{
  if (!hasProject_ || phase_ != Phase::None) return;
  stage_ = 0;
  paused_ = false;
  // Lead planning turn (falls back to a single ticket when unparsable).
  const QVector<Role> allRoles = roles();
  const Role* lead = leadRole(allRoles);
  if (!lead) {
    fallbackPlan();
    return;
  }
  if (RoleAgent* a = agent(lead->id)) a->activity = QStringLiteral("Planning…");
  QStringList juniorNames;
  for (const Role& role : allRoles)
    if (role.kind == RoleKind::Junior) juniorNames.append(role.name);
  const QString content =
      QStringLiteral("Plan this project as tickets for your team.\n\nProject: %1\n\nReply with ONLY one "
                     "line per ticket, in exactly this format:\n"
                     "TICKET: <short title> | OWNER: <%2> | CHECK: <command or none>\nNo other text.")
          .arg(project_.prompt.isEmpty() ? project_.name : project_.prompt,
               juniorNames.isEmpty() ? QStringLiteral("a junior") : juniorNames.join(QStringLiteral(", ")));
  if (!startTurn(lead->id, content, QStringLiteral("ask"), Phase::LeadPlan)) {
    fallbackPlan();
  }
  emit boardChanged();
}

bool TeamRunner::openProject(const QString& projectId)
{
  const TeamProject* found = nullptr;
  for (const TeamProject& candidate : projects_)
    if (candidate.id == projectId) found = &candidate;
  if (!found) return false;
  if (hasProject_ && project_.id == projectId) {
    // Already open (possibly mid-work): never reset executor state under a
    // running turn; just make sure a freed-up executor is kicked again.
    emit boardChanged();
    if (stage_ == 1 && !paused_ && phase_ == Phase::None) kickContinue();
    return true;
  }
  if (hasProject_) persist(); // save the outgoing project's state as-is
  detachInFlightForNewProject();
  ++projectGeneration_;
  project_ = *found;
  hasProject_ = true;
  phase_ = Phase::None;
  phaseRoleId_.clear();
  activeTicketId_.clear();
  seniorRetries_ = 0;
  planRetries_ = 0;
  paused_ = project_.stage == 2;
  stage_ = project_.stage == 2 ? 1 : project_.stage;
  // Migration: choose a reviewer for Review tickets and clear self-waits.
  for (Ticket& ticket : project_.tickets) {
    if (!ticket.createdAt.isValid()) ticket.createdAt = QDateTime::currentDateTime();
    if (!ticket.updatedAt.isValid()) ticket.updatedAt = ticket.createdAt;
    if (ticket.status == TicketStatus::Review) {
      if (ticket.reviewerRoleId.isEmpty()) ticket.reviewerRoleId = pickReviewer(ticket);
      if (ticket.waitingOn == ticket.roleId) ticket.waitingOn.clear();
    }
  }
  // Re-bind role sessions (recreate any the store has since evicted).
  for (const QString& roleId : roleOrder_) {
    RoleAgent* a = agent(roleId);
    if (!a) continue;
    const QString saved = project_.roleSessions.value(roleId);
    if (!saved.isEmpty() && store_->find(saved))
      a->sessionId = saved;
    else
      a->sessionId.clear();
    ensureRoleSession(*a);
  }
  if (project_.stage == 1) {
    // Left Running (app closed, or switched away mid-work): resume at once
    // so the team keeps working whenever the application is running. The
    // interrupted ticket gets one fresh attempt (attempts reset to <=1).
    stage_ = 1;
    paused_ = false;
    for (Ticket& ticket : project_.tickets) {
      if (ticket.status == TicketStatus::Working) {
        ticket.attempts = qMin(ticket.attempts, 1);
        if (activeTicketId_.isEmpty()) activeTicketId_ = ticket.id;
      }
    }
    if (activeTicketId_.isEmpty()) {
      for (const Ticket& ticket : project_.tickets) {
        if (ticket.status == TicketStatus::Review && !ticket.summary.isEmpty()
            && ticket.activity.contains(QStringLiteral("review"), Qt::CaseInsensitive)) {
          activeTicketId_ = ticket.id;
          break;
        }
      }
    }
    QString resumeWhat;
    for (const Ticket& ticket : project_.tickets) {
      if (ticket.status == TicketStatus::Working || ticket.status == TicketStatus::Waiting ||
          ticket.status == TicketStatus::Review) {
        resumeWhat = QStringLiteral("%1 (%2)").arg(ticket.id, ticket.title.left(40));
        break;
      }
    }
    recordActivity(QStringLiteral("Resumed — continuing with %1")
                       .arg(resumeWhat.isEmpty() ? QStringLiteral("the next ticket") : resumeWhat));
    persist();
    emit boardChanged();
    emit notifyUser(QStringLiteral("Resumed team project “%1” — continuing with %2.")
                        .arg(project_.name,
                             resumeWhat.isEmpty() ? QStringLiteral("the next ticket") : resumeWhat));
    kickContinue();
    return true;
  }
  persist();
  emit boardChanged();
  return true;
}

void TeamRunner::resumeRunningProjects()
{
  for (const TeamProject& candidate : projects_) {
    if (candidate.stage == 1) {
      openProject(candidate.id);
      return; // one executor: other Running projects resume when opened
    }
  }
}

void TeamRunner::fallbackPlan()
{
  project_.tickets.clear();
  const QVector<Role> allRoles = roles();
  if (const Role* junior = firstJunior(allRoles)) {
    Ticket ticket;
    ticket.id = QStringLiteral("T1");
    ticket.title = project_.prompt.isEmpty() ? project_.name : project_.prompt.simplified().left(70);
    ticket.goal = project_.prompt;
    ticket.roleId = junior->id;
    ticket.owner = ownerLabel(*junior);
    ticket.status = TicketStatus::Waiting;
    ticket.activity = QStringLiteral("Planned from your prompt (the lead's reply could not be parsed)");
    ticket.createdAt = QDateTime::currentDateTime();
    ticket.updatedAt = ticket.createdAt;
    project_.tickets.append(ticket);
  }
  stage_ = 0;
  phase_ = Phase::None;
  recordActivity(QStringLiteral("Plan fallback created %1 ticket(s)").arg(project_.tickets.size()));
  persist();
  emit boardChanged();
}

AgentLoop* TeamRunner::ensureLoop(const QString& roleId)
{
  RoleAgent* a = agent(roleId);
  if (!a) return nullptr;
  if (a->loop) return a->loop;
  applyRoleSettings(*a);
  a->loop = new AgentLoop(store_, &a->settings, this);
  if (mcp_) a->loop->setMcpManager(mcp_);
  if (previewHandler_) a->loop->setPreviewHandler(previewHandler_);
  a->loop->setModelProvider([this, roleId] {
    RoleAgent* owner = agent(roleId);
    return owner ? modelConfigFor(*owner) : ModelConfig{};
  });
  const QPointer<TeamRunner> alive(this);
  connect(a->loop, &AgentLoop::turnFinished, this, [alive, roleId](const QString&, const QString& requestId) {
    if (alive) alive->finishPhase(roleId, requestId, true, false, QString());
  });
  connect(a->loop, &AgentLoop::turnFailed, this,
          [alive, roleId](const QString&, const QString& requestId, const QString& message, bool aborted) {
            if (alive) alive->finishPhase(roleId, requestId, false, aborted, message);
          });
  connect(a->loop, &AgentLoop::textDelta, this, [alive, roleId](const QString& requestId, const QString& delta) {
    if (!alive) return;
    RoleAgent* a = alive->agent(roleId);
    if (!a || a->currentRequestId != requestId) return;
    if (a->streaming.size() < 64 * 1024) a->streaming += delta;
    if (a->activity.contains(QStringLiteral("Running"))) return;
    a->activity = QStringLiteral("Writing a reply…");
    emit alive->chatChanged(roleId);
  });
  const auto toolActivity = [alive, roleId](const QString& requestId, const ToolCall& call) {
    if (!alive) return;
    RoleAgent* a = alive->agent(roleId);
    if (!a || a->currentRequestId != requestId) return;
    a->activity = call.name.isEmpty() ? QStringLiteral("Using a tool…")
                                      : QStringLiteral("Running ") + call.name + QStringLiteral("…");
    emit alive->chatChanged(roleId);
  };
  connect(a->loop, &AgentLoop::toolStarted, this, toolActivity);
  connect(a->loop, &AgentLoop::toolFinished, this, toolActivity);
  connect(a->loop, &AgentLoop::sessionChanged, this, [alive, roleId](const QString&) {
    if (alive) emit alive->chatChanged(roleId);
  });
  return a->loop;
}

void TeamRunner::applyRoleSettings(RoleAgent& a)
{
  AppSettings clone = live_ ? *live_ : AppSettings{};
  const ModelPickerData snapshot = catalog_ ? catalog_->snapshot() : ModelPickerData{};
  const TeamRoleEngine engine = resolveTeamRoleEngine(a.role, snapshot);
  clone.agentEngine = engine.engine;
  if (engine.engine == QStringLiteral("opencode"))
    clone.opencodeModel = engine.model;
  else if (engine.engine == QStringLiteral("claude"))
    clone.claudeModel = engine.model;
  else if (engine.engine == QStringLiteral("antigravity"))
    clone.antigravityModel = engine.model;
  else {
    clone.model = engine.model.isEmpty() ? clone.model : engine.model;
    if (engine.engine == QStringLiteral("langchain")) clone.langchainModel = clone.model;
  }
  clone.systemPrompt = a.role.prompt.trimmed().isEmpty()
                           ? clone.systemPrompt
                           : (clone.systemPrompt.trimmed().isEmpty()
                                  ? a.role.prompt
                                  : a.role.prompt + QStringLiteral("\n\n") + clone.systemPrompt);
  clone.reasoningEffort = a.role.effort.isEmpty() ? QStringLiteral("auto") : a.role.effort;
  a.settings = clone;
}

ModelConfig TeamRunner::modelConfigFor(const RoleAgent& a) const
{
  ModelConfig config;
  const AppSettings& base = live_ ? *live_ : a.settings;
  config.baseUrl = base.baseUrl;
  config.apiKey = endpointApiKey_ ? endpointApiKey_() : QString();
  const TeamRoleEngine engine =
      resolveTeamRoleEngine(a.role, catalog_ ? catalog_->snapshot() : ModelPickerData{});
  config.model = (engine.engine == QStringLiteral("local")
                  || engine.engine == QStringLiteral("langchain"))
                     && !engine.model.isEmpty()
                     ? engine.model
                     : base.model;
  config.providerHint = engine.engine == QStringLiteral("claude") || base.baseUrl.contains(QStringLiteral("anthropic"))
                            ? QStringLiteral("anthropic")
                            : QStringLiteral("openai");
  config.temperature = base.temperature;
  config.maxTokens = base.maxTokens;
  config.contextLimit = contextLimit_ ? contextLimit_(engine.model) : 0;
  return config;
}

QString TeamRunner::sessionModeFor(const Role& role) const
{
  return role.kind == RoleKind::Junior ? QStringLiteral("agent") : QStringLiteral("ask");
}

QString TeamRunner::ensureRoleSession(RoleAgent& a)
{
  // The open project's own role mapping wins; a cached session id that
  // belongs to another team project must not leak across projects.
  if (hasProject_ && project_.roleSessions.contains(a.role.id)) {
    const QString saved = project_.roleSessions.value(a.role.id);
    if (store_->find(saved)) {
      a.sessionId = saved;
      return saved;
    }
  }
  if (!a.sessionId.isEmpty()) {
    if (const Session* existing = store_->find(a.sessionId)) {
      const QString owner = existing->extra.value(QStringLiteral("teamProjectId")).toString();
      if (!hasProject_ || owner == project_.id) return a.sessionId;
    }
    a.sessionId.clear();
  }
  const TeamRoleEngine engine =
      resolveTeamRoleEngine(a.role, catalog_ ? catalog_->snapshot() : ModelPickerData{});
  Session& session = store_->create(a.role.name,
                                    hasProject_ ? project_.folder : (live_ ? QString() : QString()),
                                    sessionModeFor(a.role), engine.model);
  session.extra[QStringLiteral("teamProjectId")] = project_.id;
  session.extra[QStringLiteral("teamRoleId")] = a.role.id;
  store_->save();
  a.sessionId = session.id;
  if (hasProject_) project_.roleSessions.insert(a.role.id, session.id);
  return a.sessionId;
}

void TeamRunner::drainNotes(RoleAgent& a, QString* prefix)
{
  if (a.pendingNotes.isEmpty()) return;
  *prefix += QStringLiteral("User instruction(s) for you from the team chats:\n");
  for (const QString& note : a.pendingNotes) *prefix += QStringLiteral("- ") + note.simplified() + QLatin1Char('\n');
  *prefix += QLatin1Char('\n');
  // The delivered notes now live in the session as a user message; drop the
  // optimistic chat lines that stood in for them while queued.
  for (const QString& note : a.pendingNotes) {
    for (int i = a.extraLog.size() - 1; i >= 0; --i) {
      const QString& line = a.extraLog.at(i);
      if (line == QStringLiteral("You: ") + note ||
          (line.startsWith(QLatin1Char('[')) && line.endsWith(note)))
        a.extraLog.removeAt(i);
    }
  }
}

bool TeamRunner::startTurn(const QString& roleId, const QString& content, const QString& mode, Phase phase)
{
  RoleAgent* a = agent(roleId);
  if (!a || !store_) return false;
  AgentLoop* loop = ensureLoop(roleId);
  if (!loop) return false;
  const QString sessionId = ensureRoleSession(*a);
  if (loop->isRunning(sessionId)) return false;
  // Runner-tracked in-flight guard: AgentLoop::start registers async, so
  // two startTurn calls in the same tick could both pass isRunning.
  if (!a->currentRequestId.isEmpty()) return false;
  // Role sessions must never free-run AgentLoop goal rounds: the executor
  // owns pacing. Engines reply with GOAL: markers (the external prompt
  // asks for one), which would otherwise arm goals that the main loop's
  // wakeup restore later fires as duplicate turns on these sessions.
  loop->setGoalArmed(sessionId, false);
  loop->cancelGoalWakeup(sessionId);
  if (Session* session = store_->find(sessionId); session && session->hasGoal)
    store_->clearGoal(sessionId);

  applyRoleSettings(*a);
  const TeamRoleEngine engine =
      resolveTeamRoleEngine(a->role, catalog_ ? catalog_->snapshot() : ModelPickerData{});
  QString notes;
  drainNotes(*a, &notes);
  QString finalContent = content;
  if (engine.engine != QStringLiteral("local") && !a->role.prompt.trimmed().isEmpty())
    finalContent = a->role.prompt.trimmed() + QStringLiteral("\n\n---\n") + finalContent;
  if (!notes.isEmpty()) finalContent = notes + finalContent;
  // Shared memory pack (best-effort local).
  if (hasProject_) {
    const QString notesPath = project_.folder + QStringLiteral("/.lazycoder/team/notes.jsonl");
    lazycoder::team::LocalBackend backend(notesPath);
    const QVector<lazycoder::team::Note> all = backend.allNotes();
    if (!all.isEmpty()) {
      finalContent += QStringLiteral("\n\nTEAM NOTES:\n") + lazycoder::team::buildContextPack(all, 6000);
    }
  }

  const QStringList drained = a->pendingNotes;
  a->pendingNotes.clear();
  a->currentRequestId = uuid();
  requestProject_.insert(a->currentRequestId, project_.id);
  requestGeneration_.insert(a->currentRequestId, projectGeneration_);
  a->streaming.clear();
  if (const Session* session = store_->find(sessionId)) a->changesBeforeTurn = session->changes.size();

  AgentLoop::Request request;
  request.sessionId = sessionId;
  request.requestId = a->currentRequestId;
  request.content = finalContent;
  request.mode = mode;
  request.model = modelConfigFor(*a);
  phase_ = phase;
  phaseRoleId_ = roleId;
  a->activity = phase == Phase::LeadPlan    ? QStringLiteral("Planning…")
                : phase == Phase::OwnerWork ? QStringLiteral("Working…")
                : phase == Phase::SeniorReview
                    ? QStringLiteral("Reviewing…")
                    : QStringLiteral("Working…");
  if (!loop->start(request)) {
    phase_ = Phase::None;
    phaseRoleId_.clear();
    requestProject_.remove(a->currentRequestId);
    requestGeneration_.remove(a->currentRequestId);
    a->currentRequestId.clear();
    a->pendingNotes.clear();
    a->pendingNotes.append(drained);
    return false;
  }
  emit chatChanged(roleId);
  return true;
}

void TeamRunner::approveAndStart()
{
  if (!hasProject_ || stage_ != 0) return;
  stage_ = 1;
  paused_ = false;
  recordActivity(QStringLiteral("Team started"));
  persist();
  emit boardChanged();
  emit notifyUser(QStringLiteral("Team started on “%1”.").arg(project_.name));
  kickContinue();
}

void TeamRunner::setPaused(bool paused)
{
  if (!hasProject_) return;
  paused_ = paused;
  if (paused && phase_ != Phase::None) {
    if (RoleAgent* a = agent(phaseRoleId_); a && a->loop && !a->sessionId.isEmpty())
      a->loop->cancelSession(a->sessionId);
  }
  if (!paused) interruptRequested_ = false;
  recordActivity(paused ? QStringLiteral("Team paused") : QStringLiteral("Team resumed"));
  persist();
  emit boardChanged();
  if (!paused) kickContinue();
}

void TeamRunner::interruptRole(const QString& roleId)
{
  RoleAgent* a = agent(roleId);
  if (!a || !a->loop) return;
  const bool onPhase = phaseRoleId_ == roleId && phase_ != Phase::None;
  a->extraLog.append(onPhase ? QStringLiteral("Interrupted by you — retrying automatically.")
                             : QStringLiteral("Interrupted by you."));
  if (!a->sessionId.isEmpty() && a->loop->isRunning(a->sessionId)) {
    // Stop the current turn now; finishPhase retries the same step
    // automatically (bounded), so an interrupt never stalls the team.
    if (onPhase) interruptRequested_ = true;
    a->loop->cancelSession(a->sessionId);
  }
  persist();
  emit boardChanged();
  emit chatChanged(roleId);
}

void TeamRunner::reassignTicket(const QString& ticketId, const QString& roleId)
{
  const int index = ticketIndex(ticketId);
  const Role* role = roleById(roleId);
  if (index < 0 || !role) return;
  Ticket& ticket = project_.tickets[index];
  ticket.roleId = roleId;
  ticket.owner = ownerLabel(*role);
  ticket.activity = QStringLiteral("Reassigned to ") + role->name + QStringLiteral(" by you");
  persist();
  emit boardChanged();
}

void TeamRunner::retryTicket(const QString& ticketId)
{
  const int index = ticketIndex(ticketId);
  if (index < 0) return;
  Ticket& ticket = project_.tickets[index];
  if (ticket.status != TicketStatus::Blocked && ticket.status != TicketStatus::Failed) return;
  ticket.status = TicketStatus::Waiting;
  ticket.attempts = 0;
  ticket.feedback.clear();
  ticket.blockedReason.clear();
  ticket.waitingOn.clear();
  ticket.reviewerRoleId.clear();
  ticket.activity = QStringLiteral("Retrying — queued");
  ticket.updatedAt = QDateTime::currentDateTime();
  if (stage_ == 3) stage_ = 1;
  recordActivity(QStringLiteral("Retry requested for %1: %2").arg(ticket.id, ticket.title));
  persist();
  emit boardChanged();
  if (!paused_ && stage_ == 1 && phase_ == Phase::None) kickContinue();
}

QString TeamRunner::effectiveRoleId(const Ticket& ticket) const
{
  if (!ticket.roleId.isEmpty() && roleById(ticket.roleId)) return ticket.roleId;
  const QString name = ticket.owner.section(QStringLiteral(" - "), 0, 0).trimmed();
  if (!name.isEmpty()) {
    for (const QString& roleId : roleOrder_) {
      if (const Role* role = roleById(roleId);
          role && role->name.compare(name, Qt::CaseInsensitive) == 0)
        return roleId;
    }
  }
  return ticket.roleId;
}

int TeamRunner::ticketIndex(const QString& ticketId) const
{
  for (int i = 0; i < project_.tickets.size(); ++i)
    if (project_.tickets.at(i).id == ticketId) return i;
  return -1;
}

int TeamRunner::nextWaitingIndex() const
{
  for (int i = 0; i < project_.tickets.size(); ++i)
    if (project_.tickets.at(i).status == TicketStatus::Waiting) return i;
  return -1;
}

void TeamRunner::setTicketActivity(int index, const QString& text)
{
  if (index >= 0 && index < project_.tickets.size()) project_.tickets[index].activity = text;
}

void TeamRunner::recordActivity(const QString& text)
{
  if (!hasProject_ || text.trimmed().isEmpty()) return;
  const QString line = QDateTime::currentDateTime().time().toString(QStringLiteral("HH:mm:ss"))
      + QStringLiteral("  ") + text.trimmed();
  project_.activityLog.append(line);
  while (project_.activityLog.size() > 200) project_.activityLog.removeFirst();
}

void TeamRunner::kickContinue()
{
  if (!hasProject_ || paused_ || stage_ != 1 || phase_ != Phase::None) return;
  // Resume an interrupted active ticket first.
  const int active = ticketIndex(activeTicketId_);
  if (active >= 0) {
    Ticket& ticket = project_.tickets[active];
    if (ticket.status == TicketStatus::Working) {
      runOwnerTurn(active);
      return;
    }
    if (ticket.status == TicketStatus::Review && !ticket.summary.isEmpty() &&
        ticket.activity.contains(QStringLiteral("review"), Qt::CaseInsensitive)) {
      runSeniorTurn(active);
      return;
    }
  }
  const int next = nextWaitingIndex();
  if (next < 0) {
    stage_ = 3;
    project_.stage = 3;
    persist();
    emit boardChanged();
    emit notifyUser(QStringLiteral("Team project “%1” finished.").arg(project_.name));
    return;
  }
  runOwnerTurn(next);
}

void TeamRunner::runOwnerTurn(int index)
{
  seniorRetries_ = 0;
  Ticket& ticket = project_.tickets[index];
  const QString roleId = effectiveRoleId(ticket);
  ticket.roleId = roleId;
  ticket.updatedAt = QDateTime::currentDateTime();
  if (!ticket.createdAt.isValid()) ticket.createdAt = ticket.updatedAt;
  if (!roleById(roleId)) {
    ticket.status = TicketStatus::Blocked;
    ticket.blockedReason = QStringLiteral("Owner role no longer exists");
    ticket.activity = ticket.blockedReason;
    ticket.waitingOn.clear();
    recordActivity(QStringLiteral("%1 blocked — %2").arg(ticket.id, ticket.blockedReason));
    persist();
    emit boardChanged();
    kickContinue();
    return;
  }
  ticket.attempts += 1;
  ticket.status = TicketStatus::Working;
  ticket.blockedReason.clear();
  ticket.waitingOn.clear();
  ticket.activity = ticket.attempts > 1 ? QStringLiteral("Reworking (attempt %1 of 2)…").arg(ticket.attempts)
                                       : QStringLiteral("Working…");
  activeTicketId_ = ticket.id;
  QString content = QStringLiteral("Ticket %1: %2\nGoal: %3\n")
                        .arg(ticket.id, ticket.title, ticket.goal.isEmpty() ? ticket.title : ticket.goal);
  if (!ticket.check.isEmpty() && ticket.check.compare(QStringLiteral("none"), Qt::CaseInsensitive) != 0)
    content += QStringLiteral("Check: %1\n").arg(ticket.check);
  if (!ticket.feedback.isEmpty()) content += QStringLiteral("\nSenior feedback:\n") + ticket.feedback + QLatin1Char('\n');
  ticket.feedback.clear();
  content += QStringLiteral("\nImplement this ticket in the workspace. Run the check command if given. "
                            "When done, summarize what changed.");
  if (const Role* role = roleById(roleId))
    recordActivity(QStringLiteral("%1 started %2: %3").arg(role->name, ticket.id, ticket.title));
  persist(); // Working + attempt count survive an app restart mid-turn
  // Divider in the role transcript for this task run.
  if (RoleAgent* a = agent(roleId)) {
    const QString sid = ensureRoleSession(*a);
    if (!sid.isEmpty()) {
      Message divider;
      divider.role = QStringLiteral("system");
      divider.content = QStringLiteral("T%1: %2").arg(ticket.id, ticket.title);
      divider.createdAt = QDateTime::currentMSecsSinceEpoch();
      store_->append(sid, divider);
    }
  }
  emit boardChanged();
  if (!startTurn(roleId, content, QStringLiteral("agent"), Phase::OwnerWork)) {
    ticket.status = TicketStatus::Failed;
    ticket.blockedReason = QStringLiteral("Could not start the owner agent");
    ticket.activity = ticket.blockedReason;
    ticket.updatedAt = QDateTime::currentDateTime();
    recordActivity(QStringLiteral("%1 failed — %2").arg(ticket.id, ticket.blockedReason));
    persist();
    emit boardChanged();
    phase_ = Phase::None;
    kickContinue();
  }
}

QString TeamRunner::pickReviewer(const Ticket& ticket) const
{
  const QString assignee = effectiveRoleId(ticket);
  const QVector<Role> allRoles = roles();
  for (const Role& r : allRoles) {
    if (r.kind != RoleKind::Senior && r.kind != RoleKind::Lead) continue;
    if (r.id == assignee) continue;
    if (!r.name.isEmpty() && r.name == ticket.owner) continue;
    return r.id;
  }
  return QString();
}

void TeamRunner::runSeniorTurn(int index)
{
  Ticket& ticket = project_.tickets[index];
  ticket.updatedAt = QDateTime::currentDateTime();
  const QString reviewerId = pickReviewer(ticket);
  if (reviewerId.isEmpty()) {
    ticket.status = TicketStatus::Blocked;
    ticket.blockedReason = QStringLiteral("No reviewer available");
    ticket.activity = QStringLiteral("Needs reviewer");
    ticket.waitingOn.clear();
    recordActivity(QStringLiteral("%1 blocked — no reviewer available").arg(ticket.id));
    persist();
    emit boardChanged();
    emit notifyUser(QStringLiteral("No reviewer available for %1").arg(ticket.id));
    phase_ = Phase::None;
    kickContinue();
    return;
  }
  QString reviewerName;
  for (const Role& r : roles()) if (r.id == reviewerId) { reviewerName = r.name; break; }
  ticket.status = TicketStatus::Review;
  ticket.reviewerRoleId = reviewerId;
  ticket.reviewStartedAt = QDateTime::currentDateTime();
  ticket.blockedReason.clear();
  ticket.waitingOn = reviewerId;
  ticket.activity = QStringLiteral("%1 is reviewing").arg(reviewerName.isEmpty() ? reviewerId : reviewerName);
  const QString content = QStringLiteral("Review ticket %1 (%2) implemented by %3.\nGoal: %4\nCheck: %5\n\n"
                                         "Owner summary:\n%6\n\nChanges:\n%7\n\nReply with APPROVE if it "
                                         "meets the goal, or REQUEST CHANGES followed by specific fixes.")
                              .arg(ticket.id, ticket.title, ticket.owner,
                                   ticket.goal.isEmpty() ? ticket.title : ticket.goal,
                                   ticket.check.isEmpty() ? QStringLiteral("none") : ticket.check,
                                   ticket.summary.isEmpty() ? QStringLiteral("(no summary)") : ticket.summary,
                                   ticket.diff.isEmpty() ? QStringLiteral("(no recorded changes)") : ticket.diff);
  recordActivity(QStringLiteral("%1 → %2: review of %3")
                     .arg(ticket.owner.section(QStringLiteral(" - "), 0, 0),
                          reviewerName.isEmpty() ? reviewerId : reviewerName, ticket.id));
  persist();
  emit boardChanged();
  if (!startTurn(reviewerId, content, QStringLiteral("ask"), Phase::SeniorReview)) {
    ticket.status = TicketStatus::Blocked;
    ticket.blockedReason = QStringLiteral("Reviewer unavailable — review pending");
    ticket.activity = ticket.blockedReason;
    ticket.updatedAt = QDateTime::currentDateTime();
    recordActivity(QStringLiteral("%1 blocked — %2").arg(ticket.id, ticket.blockedReason));
    persist();
    emit boardChanged();
    phase_ = Phase::None;
    kickContinue();
  }
}

QString TeamRunner::lastAssistantText(const QString& sessionId) const
{
  const Session* session = store_->find(sessionId);
  if (!session) return QString();
  for (int i = session->messages.size() - 1; i >= 0; --i) {
    const Message& message = session->messages.at(i);
    if (message.isAssistant() && !message.content.trimmed().isEmpty()) return message.content;
  }
  return QString();
}

QString TeamRunner::collectDiff(const QString& sessionId, int changesBefore) const
{
  const Session* session = store_->find(sessionId);
  if (!session || changesBefore < 0) return QString();
  QStringList parts;
  int total = 0;
  for (int i = changesBefore; i < session->changes.size() && total < 4000; ++i) {
    const Change& change = session->changes.at(i);
    if (change.reverted) continue;
    parts.append(QStringLiteral("--- ") + change.path);
    const QString body = diffLines(change.before, change.after, 1500);
    if (!body.isEmpty()) parts.append(body);
    total += change.path.size() + body.size();
  }
  return parts.join(QLatin1Char('\n'));
}

void TeamRunner::detachInFlightForNewProject()
{
  // Do not cancel running loops (their processes finish in the background),
  // but detach them from the RoleAgent state used by the newly opened team.
  // Their late turnFinished/turnFailed signals are ignored by project tag.
  for (auto it = agents_.begin(); it != agents_.end(); ++it) {
    RoleAgent& a = it.value();
    a.currentRequestId.clear();
    a.streaming.clear();
    a.pendingNotes.clear();
    a.extraLog.clear();
    a.activity = QStringLiteral("Idle");
    a.changesBeforeTurn = 0;
  }
}

void TeamRunner::finishPhase(const QString& roleId, const QString& requestId, bool ok, bool aborted,
                             const QString& error)
{
  const QString requestProject = requestProject_.take(requestId);
  const quint64 requestGeneration = requestGeneration_.take(requestId);
  if (requestProject.isEmpty() || !hasProject_ || requestProject != project_.id
      || requestGeneration != projectGeneration_)
    return; // late result from a previously open team — never land it in this one
  RoleAgent* a = agent(roleId);
  if (!a) return;
  if (a->currentRequestId != requestId) return; // superseded request for this role
  a->currentRequestId.clear();
  a->streaming.clear();
  // Strip any goal this turn's engine declared (GOAL: marker): role
  // sessions are executor-paced, and a stored active goal would let the
  // main loop's wakeup restore fire duplicate turns on this session.
  if (a->loop && !a->sessionId.isEmpty()) {
    a->loop->setGoalArmed(a->sessionId, false);
    a->loop->cancelGoalWakeup(a->sessionId);
  }
  if (Session* session = store_->find(a->sessionId); session && session->hasGoal)
    store_->clearGoal(a->sessionId);
  if (phaseRoleId_ != roleId || phase_ == Phase::None) {
    emit chatChanged(roleId);
    return;
  }
  const Phase phase = phase_;
  phase_ = Phase::None;
  phaseRoleId_.clear();
  const bool wasInterrupt = interruptRequested_;
  interruptRequested_ = false;

  switch (phase) {
  case Phase::LeadPlan: {
    if (aborted && !paused_ && planRetries_ < 2) {
      planRetries_ += 1;
      emit chatChanged(roleId);
      makePlan();
      return;
    }
    if (aborted && paused_) {
      a->activity = QStringLiteral("Planning paused");
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      return;
    }
    const QString reply = lastAssistantText(a->sessionId);
    QVector<Ticket> parsed = parsePlanTickets(reply, roles());
    if (parsed.isEmpty()) {
      fallbackPlan();
      emit chatChanged(roleId);
      return;
    }
    project_.tickets = parsed;
    stage_ = 0;
    a->activity = QStringLiteral("Idle");
    recordActivity(QStringLiteral("%1 planned %2 ticket(s)").arg(a->role.name).arg(parsed.size()));
    emit notifyUser(QStringLiteral("Plan ready: %1 ticket(s). Approve to start the team.")
                        .arg(parsed.size()));
    persist();
    emit boardChanged();
    emit chatChanged(roleId);
    return;
  }
  case Phase::OwnerWork: {
    const int index = ticketIndex(activeTicketId_);
    if (index < 0) break;
    Ticket& ticket = project_.tickets[index];
    ticket.summary = lastAssistantText(a->sessionId);
    ticket.diff = collectDiff(a->sessionId, a->changesBeforeTurn);
    ticket.updatedAt = QDateTime::currentDateTime();
    ticket.lastOutputAt = ticket.updatedAt;
    if (aborted) {
      if (!paused_ && ticket.attempts < 2) {
        // Interrupted/stalled turn: retry the same ticket automatically.
        ticket.feedback = wasInterrupt
                              ? QStringLiteral("The previous attempt was interrupted by the user; retry it now.")
                              : QStringLiteral("The previous attempt was interrupted; retry it now.");
        emit boardChanged();
        emit chatChanged(roleId);
        runOwnerTurn(index);
        return;
      }
      if (paused_) {
        ticket.status = TicketStatus::Waiting;
        ticket.activity = QStringLiteral("Paused while working");
        ticket.blockedReason.clear();
      } else {
        ticket.status = TicketStatus::Failed;
        ticket.blockedReason = QStringLiteral("Interrupted repeatedly — needs you");
        ticket.activity = ticket.blockedReason;
      }
      ticket.waitingOn.clear();
      recordActivity(QStringLiteral("%1 %2 — %3").arg(ticket.id,
                                                       ticket.status == TicketStatus::Failed ? QStringLiteral("failed") : QStringLiteral("paused"),
                                                       ticket.blockedReason.isEmpty() ? ticket.activity : ticket.blockedReason));
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      if (!paused_) kickContinue();
      return;
    }
    if (!ok) {
      if (ticket.attempts < 2) {
        ticket.feedback = error.isEmpty() ? QStringLiteral("Previous attempt failed.") : error;
        emit boardChanged();
        emit chatChanged(roleId);
        runOwnerTurn(index);
        return;
      }
      ticket.status = TicketStatus::Failed;
      ticket.blockedReason = QStringLiteral("Failed after 2 attempts: %1")
                                 .arg(error.isEmpty() ? QStringLiteral("turn failed") : error.left(140));
      ticket.activity = ticket.blockedReason;
      ticket.waitingOn.clear();
      recordActivity(QStringLiteral("%1 failed — %2").arg(ticket.id, ticket.blockedReason));
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      kickContinue();
      return;
    }
    ticket.status = TicketStatus::Review;
    ticket.activity = QStringLiteral("Waiting for review");
    ticket.waitingOn = QStringLiteral("review");
    recordActivity(QStringLiteral("%1 finished %2 — waiting for review").arg(a->role.name, ticket.id));
    persist();
    emit boardChanged();
    emit chatChanged(roleId);
    runSeniorTurn(index);
    return;
  }
  case Phase::SeniorReview: {
    const int index = ticketIndex(activeTicketId_);
    if (index < 0) break;
    Ticket& ticket = project_.tickets[index];
    ticket.updatedAt = QDateTime::currentDateTime();
    if (aborted) {
      if (!paused_ && seniorRetries_ < 2) {
        seniorRetries_ += 1;
        ticket.activity = QStringLiteral("Review interrupted — retrying automatically");
        emit boardChanged();
        emit chatChanged(roleId);
        runSeniorTurn(index);
        return;
      }
      if (paused_) {
        ticket.status = TicketStatus::Review;
        ticket.activity = QStringLiteral("Review paused");
        ticket.blockedReason.clear();
      } else {
        ticket.status = TicketStatus::Blocked;
        ticket.blockedReason = QStringLiteral("Review interrupted repeatedly — needs you");
        ticket.activity = ticket.blockedReason;
        ticket.waitingOn.clear();
      }
      recordActivity(QStringLiteral("%1 review %2 — %3").arg(ticket.id, paused_ ? QStringLiteral("paused") : QStringLiteral("blocked"),
                                                             ticket.blockedReason.isEmpty() ? ticket.activity : ticket.blockedReason));
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      if (!paused_) kickContinue();
      return;
    }
    const QString reply = lastAssistantText(a->sessionId);
    if (ok && teamSeniorApproves(reply)) {
      ticket.status = TicketStatus::Done;
      ticket.activity = QStringLiteral("Approved by ") + a->role.name;
      ticket.waitingOn.clear();
      ticket.blockedReason.clear();
      recordActivity(QStringLiteral("%1 approved %2").arg(a->role.name, ticket.id));
      persist();
      postPmSystemCard(QStringLiteral("%1 done by %2").arg(ticket.id, a->role.name));
      emit boardChanged();
      emit chatChanged(roleId);
      kickContinue();
      return;
    }
    if (ticket.attempts < 2) {
      ticket.feedback = reply.isEmpty() ? QStringLiteral("Senior requested changes (no detail).") : reply;
      ticket.status = TicketStatus::Working;
      ticket.waitingOn.clear();
      ticket.blockedReason.clear();
      recordActivity(QStringLiteral("%1 requested changes on %2 → rework").arg(a->role.name, ticket.id));
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      runOwnerTurn(index);
      return;
    }
    ticket.status = TicketStatus::Blocked;
    ticket.blockedReason = QStringLiteral("Senior requested changes twice — needs you");
    ticket.activity = ticket.blockedReason;
    ticket.waitingOn.clear();
    recordActivity(QStringLiteral("%1 blocked — %2").arg(ticket.id, ticket.blockedReason));
    persist();
    emit boardChanged();
    emit chatChanged(roleId);
    kickContinue();
    return;
  }
  case Phase::DirectChat:
    if (roleId == QStringLiteral("pm") && !ok) {
      postPmSystemCard(QStringLiteral("PM did not answer: %1").arg(error.isEmpty() ? QStringLiteral("unknown error") : error));
      emit notifyUser(QStringLiteral("PM did not answer: %1").arg(error.isEmpty() ? QStringLiteral("unknown error") : error.left(120)));
    }
    if (roleId == QStringLiteral("pm") && ok) {
      const QString reply = lastAssistantText(a->sessionId);
      QVector<lazycoder::team::PmAction> actions;
      QString err;
      if (lazycoder::team::parseActions(reply, &actions, &err)) {
        QHash<QString, QString> notes;
        bool finished = false;
        for (const lazycoder::team::PmAction& action : actions) {
          QString verr;
          if (!lazycoder::team::validatePmAction(action, &verr)) continue;
          lazycoder::team::executePmAction(action, &project_.tickets, nullptr, &notes, nullptr, &finished, false, &verr);
        }
        recordActivity(QStringLiteral("PM updated the board"));
        persist();
        emit boardChanged();
      }
    }
    a->activity = aborted ? QStringLiteral("Interrupted")
                          : ok ? QStringLiteral("Idle")
                               : QStringLiteral("Last turn failed");
    emit chatChanged(roleId);
    if (!paused_ && stage_ == 1) kickContinue();
    return;
  case Phase::None:
    break;
  }
  emit chatChanged(roleId);
}

int TeamRunner::bestTicketForMessage(const QString& text) const
{
  int best = -1;
  int bestScore = 0;
  for (int i = 0; i < project_.tickets.size(); ++i) {
    const int score = teamTicketMatchScore(text, project_.tickets.at(i));
    if (score > bestScore) {
      bestScore = score;
      best = i;
    }
  }
  return best;
}

void TeamRunner::deliverNote(const QString& targetRoleId, const QString& text, const QString& fromRoleName)
{
  RoleAgent* target = agent(targetRoleId);
  if (!target) return;
  const QString label = fromRoleName.isEmpty() ? QStringLiteral("You (board prompt)")
                                               : QStringLiteral("From %1 chat").arg(fromRoleName);
  target->extraLog.append(QStringLiteral("[%1] %2").arg(label, text));
  bool steered = false;
  if (target->loop && !target->sessionId.isEmpty() && target->loop->isRunning(target->sessionId))
    steered = target->loop->steer(target->sessionId, text, QJsonArray());
  if (!steered) target->pendingNotes.append(text);
  emit chatChanged(targetRoleId);
}

QString TeamRunner::composeStatusReport() const
{
  if (!hasProject_) return QStringLiteral("No team workspace is open.");
  QStringList lines;
  lines.append(QStringLiteral("Team status for “%1”:").arg(project_.name));
  if (project_.tickets.isEmpty()) {
    lines.append(QStringLiteral("No tickets yet."));
  } else {
    for (const Ticket& ticket : project_.tickets) {
      lines.append(QStringLiteral("- %1 %2 — %3: %4 (%5)")
                       .arg(ticket.id, ticket.title, ticket.owner, ticket.activity,
                            QStringLiteral("Waiting Working Review Done").split(QLatin1Char(' '))
                                .value(static_cast<int>(ticket.status))));
    }
  }
  if (phase_ != Phase::None) {
    if (const Role* active = roleById(phaseRoleId_);
        active && phase_ == Phase::OwnerWork)
      lines.append(QStringLiteral("%1 is currently working on %2.").arg(active->name, activeTicketId_));
    else if (active)
      lines.append(QStringLiteral("%1 is currently %2.").arg(active->name, agent(phaseRoleId_)->activity));
  }
  if (paused_) lines.append(QStringLiteral("The team is paused — Resume to continue."));
  return lines.join(QLatin1Char('\n'));
}

QString TeamRunner::submitToRole(const QString& roleId, const QString& rawText, const QString& mode)
{
  const QString text = rawText.trimmed();
  RoleAgent* a = agent(roleId);
  if (!a || text.isEmpty()) return QString();

  if (isStatusQuestion(text)) {
    const QString report = composeStatusReport();
    a->extraLog.append(QStringLiteral("You: ") + text);
    a->extraLog.append(report);
    emit chatChanged(roleId);
    return report.section(QLatin1Char('\n'), 1, 1);
  }

  const int match = bestTicketForMessage(text);
  if (match >= 0) {
    Ticket& ticket = project_.tickets[match];
    const QString targetRoleId = effectiveRoleId(ticket);
    if (!targetRoleId.isEmpty() && targetRoleId != roleId && roleById(targetRoleId)) {
      const Role* target = roleById(targetRoleId);
      a->extraLog.append(QStringLiteral("You: ") + text);
      ticket.activity = QStringLiteral("You asked %1 → handed to %2: %3")
                            .arg(a->role.name, target->name, text.left(110));
      deliverNote(targetRoleId, text, a->role.name);
      const QString reply = QStringLiteral("Handed to %1 (owns %2: %3). %4 continues its current work; "
                                           "the instruction is queued for %5's next step.")
                                .arg(target->name, ticket.id, ticket.title, a->role.name, target->name);
      a->extraLog.append(QStringLiteral("→ ") + reply);
      recordActivity(QStringLiteral("%1 → %2: handed %3 — %4")
                         .arg(a->role.name, target->name, ticket.id, text.left(80)));
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      if (!paused_ && stage_ == 1 && phase_ == Phase::None) kickContinue();
      return reply;
    }
  }

  // No handoff: this role gets the instruction itself.
  bool steered = false;
  if (a->loop && !a->sessionId.isEmpty() && a->loop->isRunning(a->sessionId))
    steered = a->loop->steer(a->sessionId, text, QJsonArray());
  if (steered) {
    // steer() already appended the user message to the session (the chat
    // view shows it); only the routing reply goes to the extra log.
    const QString reply = QStringLiteral("Passed to %1 while it works.").arg(a->role.name);
    a->extraLog.append(QStringLiteral("→ ") + reply);
    emit chatChanged(roleId);
    return reply;
  }
  if (a->loop && !a->sessionId.isEmpty() && a->loop->isRunning(a->sessionId)) {
    a->extraLog.append(QStringLiteral("You: ") + text);
    a->pendingNotes.append(text);
    const QString reply = QStringLiteral("Queued for %1 — delivered at its next step (it is mid-turn).")
                              .arg(a->role.name);
    a->extraLog.append(QStringLiteral("→ ") + reply);
    emit chatChanged(roleId);
    return reply;
  }
  // Idle role: answer with a direct turn now.
  if (phase_ == Phase::None &&
      startTurn(roleId, text, sessionModeFor(a->role), Phase::DirectChat)) {
    const QString reply = QStringLiteral("Asked %1.").arg(a->role.name);
    emit chatChanged(roleId);
    return reply;
  }
  a->extraLog.append(QStringLiteral("You: ") + text);
  a->pendingNotes.append(text);
  const QString reply = QStringLiteral("Queued for %1 — delivered when the team reaches it.").arg(a->role.name);
  a->extraLog.append(QStringLiteral("→ ") + reply);
  emit chatChanged(roleId);
  return reply;
}

void TeamRunner::submitProjectPrompt(const QString& rawText)
{
  qInfo() << "[PM-ROUTE] submitProjectPrompt text=" << rawText;
  const QString text = rawText.trimmed();
  if (!hasProject_ || text.isEmpty()) return;
  submitPmMessage(text);
}

void TeamRunner::submitPmMessage(const QString& text)
{
  if (!hasProject_ || text.trimmed().isEmpty()) return;
  if (!agent(QStringLiteral("pm"))) syncRoles(RoleStore::load());
  if (const Role* pm = roleById(QStringLiteral("pm")); pm && pm->prompt.trimmed().isEmpty()) {
    emit notifyUser(QStringLiteral("PM system prompt is missing; cannot run PM."));
    return;
  }
  if (!startTurn(QStringLiteral("pm"), text.trimmed(), QStringLiteral("ask"), Phase::DirectChat)) {
    emit notifyUser(QStringLiteral("PM did not answer: could not start PM run."));
  }
}

bool TeamRunner::roleRunning(const QString& roleId) const
{
  const RoleAgent* a = agent(roleId);
  return a && a->loop && !a->sessionId.isEmpty() && a->loop->isRunning(a->sessionId);
}

QString TeamRunner::roleActivity(const QString& roleId) const
{
  const RoleAgent* a = agent(roleId);
  if (!a) return QString();
  if (roleRunning(roleId)) return a->activity.isEmpty() ? QStringLiteral("Working…") : a->activity;
  for (const Ticket& ticket : project_.tickets) {
    if (ticket.roleId == roleId && ticket.status == TicketStatus::Working)
      return QStringLiteral("Working on %1").arg(ticket.id);
  }
  if (a->role.kind == RoleKind::Senior || a->role.kind == RoleKind::Lead) {
    for (const Ticket& ticket : project_.tickets)
      if (ticket.status == TicketStatus::Review && ticket.reviewerRoleId == roleId)
        return QStringLiteral("Reviewing %1").arg(ticket.id);
  }
  return QStringLiteral("Idle");
}

QString TeamRunner::roleState(const QString& roleId) const
{
  bool blocked = false;
  for (const Ticket& ticket : project_.tickets) {
    if ((ticket.status == TicketStatus::Blocked || ticket.status == TicketStatus::Failed)
        && (ticket.roleId == roleId || ticket.reviewerRoleId == roleId))
      blocked = true;
  }
  if (roleRunning(roleId)) {
    const RoleAgent* a = agent(roleId);
    const QString activity = a ? a->activity.toLower() : QString();
    if (activity.contains(QStringLiteral("review"))) return QStringLiteral("reviewing");
    return QStringLiteral("working");
  }
  if (blocked) return QStringLiteral("blocked");
  for (const Ticket& ticket : project_.tickets) {
    if (ticket.status == TicketStatus::Review && ticket.reviewerRoleId == roleId)
      return QStringLiteral("reviewing");
  }
  for (const Ticket& ticket : project_.tickets) {
    if (ticket.status == TicketStatus::Working && ticket.roleId == roleId)
      return QStringLiteral("working");
  }
  return QStringLiteral("idle");
}

QString TeamRunner::roleCurrentTicket(const QString& roleId) const
{
  for (const Ticket& ticket : project_.tickets) {
    if ((ticket.status == TicketStatus::Working || ticket.status == TicketStatus::Blocked
         || ticket.status == TicketStatus::Failed)
        && ticket.roleId == roleId)
      return ticket.id + QStringLiteral(" ") + ticket.title;
  }
  for (const Ticket& ticket : project_.tickets) {
    if (ticket.status == TicketStatus::Review && ticket.reviewerRoleId == roleId)
      return ticket.id + QStringLiteral(" ") + ticket.title;
  }
  for (const Ticket& ticket : project_.tickets) {
    if (ticket.status == TicketStatus::Waiting && ticket.roleId == roleId)
      return ticket.id + QStringLiteral(" ") + ticket.title;
  }
  return QString();
}

TeamRoleUsage TeamRunner::roleUsage(const QString& roleId) const
{
  TeamRoleUsage out;
  const RoleAgent* a = agent(roleId);
  if (!a || !store_) return out;
  const Session* session = store_->find(a->sessionId);
  if (!session) return out;
  const QString fallbackModel = a->role.modelId;
  const QJsonObject pricing = live_ ? live_->modelPricing : QJsonObject();
  for (const Message& message : session->messages) {
    if (message.usage.isEmpty()) continue;
    out.inputTokens += qint64(message.usage.value(QStringLiteral("inputTokens")).toDouble());
    out.outputTokens += qint64(message.usage.value(QStringLiteral("outputTokens")).toDouble());
    out.totalTokens += qint64(message.usage.value(QStringLiteral("totalTokens")).toDouble());
    const QString model = message.extra.value(QStringLiteral("model")).toString().trimmed();
    const CostBreakdown cb =
        computeUsageCost(message.usage, pricing, model.isEmpty() ? fallbackModel : model);
    if (cb.known) {
      out.hasCost = true;
      out.cost += cb.total;
    }
  }
  return out;
}

QString TeamRunner::roleSessionId(const QString& roleId) const
{
  const RoleAgent* a = agent(roleId);
  return a ? a->sessionId : QString();
}

AgentLoop* TeamRunner::loopFor(const QString& roleId)
{
  RoleAgent* a = agent(roleId);
  if (!a) return nullptr;
  ensureRoleSession(*a);
  return ensureLoop(roleId);
}

const Session* TeamRunner::roleSession(const QString& roleId) const
{
  const RoleAgent* a = agent(roleId);
  return (a && store_) ? store_->find(a->sessionId) : nullptr;
}

QStringList TeamRunner::extraLog(const QString& roleId) const
{
  const RoleAgent* a = agent(roleId);
  return a ? a->extraLog : QStringList{};
}

QString TeamRunner::streamingText(const QString& roleId) const
{
  const RoleAgent* a = agent(roleId);
  return a ? a->streaming : QString();
}

QString TeamRunner::currentRequestId(const QString& roleId) const
{
  const RoleAgent* a = agent(roleId);
  return a ? a->currentRequestId : QString();
}

QString TeamRunner::transcriptFor(const QString& roleId) const
{
  const RoleAgent* a = agent(roleId);
  if (!a) return QString();
  QStringList lines;
  if (const Session* session = store_->find(a->sessionId)) {
    for (const Message& message : session->messages) {
      if (message.isUser()) {
        lines.append(QStringLiteral("You: ") + stripRolePrefix(a->role.prompt, message.content));
      } else if (message.isAssistant()) {
        if (!message.content.trimmed().isEmpty())
          lines.append(a->role.name + QStringLiteral(": ") + message.content);
        for (const ToolCall& call : message.toolCalls) {
          QString detail = call.input.value(QStringLiteral("path")).toString();
          if (detail.isEmpty()) detail = call.input.value(QStringLiteral("file_path")).toString();
          if (detail.isEmpty()) detail = call.input.value(QStringLiteral("command")).toString();
          lines.append(QStringLiteral("  • %1 %2").arg(call.name, detail).trimmed());
        }
        if (!message.error.isEmpty())
          lines.append(a->role.name + QStringLiteral(": ⚠️ ") + message.error);
      }
    }
  }
  for (const QString& line : a->extraLog) lines.append(line);
  if (!a->streaming.isEmpty())
    lines.append(a->role.name + QStringLiteral(" (writing…): ") + a->streaming);
  QString text = lines.join(QStringLiteral("\n\n"));
  const int cap = 96 * 1024;
  if (text.size() > cap) text = QStringLiteral("… earlier messages omitted …\n") + text.mid(text.size() - cap);
  return text;
}

void TeamRunner::watchdogTick()
{
  // Wait-for cycle detection.
  QHash<QString, QString> waits;
  for (const Ticket& t : project_.tickets) {
    if (t.status == TicketStatus::Review && !t.roleId.isEmpty() && !t.reviewerRoleId.isEmpty())
      waits.insert(t.roleId, t.reviewerRoleId);
  }
  if (lazycoder::detectWaitCycle(waits)) {
    QStringList roles;
    for (auto it = waits.begin(); it != waits.end(); ++it) roles << it.key();
    handlePmEvent(QStringLiteral("deadlock"), QStringLiteral("wait cycle"), roles.join(QStringLiteral(", ")));
  }
  for (int i = 0; i < project_.tickets.size(); ++i) {
    Ticket& t = project_.tickets[i];
    if (t.status == TicketStatus::Review) {
      if (!t.reviewStartedAt.isValid()) t.reviewStartedAt = QDateTime::currentDateTime();
      if (t.reviewStartedAt.secsTo(QDateTime::currentDateTime()) > 60) {
        emit notifyUser(QStringLiteral("No reviewer for %1").arg(t.id));
        handlePmEvent(QStringLiteral("no_reviewer"), QStringLiteral("no reviewer for %1").arg(t.id), t.id);
      }
    }
  }
}

void TeamRunner::handlePmEvent(const QString& type, const QString& details, const QString& affected)
{
  const QString key = type + QLatin1Char('|') + affected;
  const QDateTime now = QDateTime::currentDateTime();
  if (pmEventLastRun_.contains(key) && pmEventLastRun_.value(key).secsTo(now) < 60) return;
  pmEventLastRun_.insert(key, now);
  QHash<QString, QString> vars;
  vars.insert(QStringLiteral("deadlock|no_reviewer|no_output|rate_limited|plateau"), type);
  vars.insert(QStringLiteral("details"), details);
  vars.insert(QStringLiteral("tasks_and_roles"), affected);
  const QString prompt = lazycoder::team::loadPrompt(QStringLiteral("P6.md"), vars);
  submitPmMessage(prompt.isEmpty() ? QStringLiteral("STALL REPORT: type=%1\nDetails: %2\nAffected: %3").arg(type, details, affected) : prompt);
}

void TeamRunner::postPmSystemCard(const QString& text)
{
  if (!hasProject_) return;
  RoleAgent* pm = agent(QStringLiteral("pm"));
  if (!pm) return;
  const QString sessionId = ensureRoleSession(*pm);
  if (sessionId.isEmpty()) return;
  Message msg;
  msg.role = QStringLiteral("system");
  msg.content = text;
  msg.createdAt = QDateTime::currentMSecsSinceEpoch();
  if (store_->append(sessionId, msg)) {
    emit chatChanged(QStringLiteral("pm"));
  }
}

void TeamRunner::persist()
{
  if (!hasProject_) return;
  project_.stage = paused_ ? 2 : stage_;
  bool replaced = false;
  for (TeamProject& candidate : projects_) {
    if (candidate.id == project_.id) {
      candidate = project_;
      replaced = true;
    }
  }
  if (!replaced) projects_.append(project_);
  TeamProjectStore::save(projects_);
  emit projectSaved();
}
