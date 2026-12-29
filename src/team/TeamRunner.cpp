#include "TeamRunner.h"
#include "Actions.h"
#include "Interfaces.h"
#include "Memory.h"
#include "PromptLoader.h"
#include "GenerativeUi.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QScopeGuard>
#include <QUuid>

#include "agent/externalagent.h"
#include "core/modelpresets.h"
#include "core/tokens.h"
#include "agent/tools.h"
#include "team/Evaluator.h"
#include "team/Goal.h"
#include "team/PmRunner.h"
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

struct MentionHit {
  int start = 0;
  int length = 0;
  QString roleId;
  bool all = false;
};

QVector<MentionHit> findMentionHits(const QString& text, const QVector<Role>& roles)
{
  QVector<MentionHit> hits;
  if (!text.contains(QLatin1Char('@')) || roles.isEmpty()) return hits;
  struct Key {
    QString token;
    QString roleId;
    bool all = false;
  };
  QVector<Key> keys;
  keys.append(Key{QStringLiteral("@all"), QString(), true});
  keys.append(Key{QStringLiteral("@everyone"), QString(), true});
  for (const Role& role : roles) {
    if (!role.active) continue;
    if (!role.name.trimmed().isEmpty()) keys.append(Key{QStringLiteral("@") + role.name.trimmed().toLower(), role.id});
    if (!role.id.trimmed().isEmpty()) keys.append(Key{QStringLiteral("@") + role.id.trimmed().toLower(), role.id});
  }
  std::sort(keys.begin(), keys.end(), [](const Key& a, const Key& b) { return a.token.size() > b.token.size(); });
  const QString lower = text.toLower();
  int pos = 0;
  while (pos < lower.size()) {
    const int at = lower.indexOf(QLatin1Char('@'), pos);
    if (at < 0) break;
    bool matched = false;
    for (const Key& key : keys) {
      if (!lower.mid(at, key.token.size()).startsWith(key.token)) continue;
      const int end = at + key.token.size();
      if (end < lower.size()) {
        const QChar next = lower.at(end);
        if (next.isLetterOrNumber() || next == QLatin1Char('_')) continue;
      }
      MentionHit hit;
      hit.start = at;
      hit.length = key.token.size();
      hit.roleId = key.roleId;
      hit.all = key.all;
      hits.append(hit);
      pos = end;
      matched = true;
      break;
    }
    if (!matched) ++pos;
  }
  return hits;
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
  // Any other endpoint model runs through the native local C++ loop.
  return {QStringLiteral("local"), model};
}

namespace {

QString extractStructuredJson(const QString& reply)
{
    static const QRegularExpression fence(
        QStringLiteral("```(?:json)?\\s*([\\{\\[][\\s\\S]*?[\\}\\]])\\s*```"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = fence.match(reply);
    if (!m.hasMatch()) return {};
    return m.captured(1).trimmed();
}

QStringList jsonStringList(const QJsonValue& value)
{
    QStringList out;
    if (value.isArray()) {
        for (const QJsonValue& v : value.toArray()) {
            const QString s = v.toString().trimmed();
            if (!s.isEmpty()) out.append(s);
        }
    } else if (value.isString()) {
        for (const QString& part : value.toString().split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            const QString s = part.trimmed();
            if (!s.isEmpty()) out.append(s);
        }
    }
    return out;
}

} // namespace

QVector<Ticket> parsePlanTickets(const QString& reply, const QVector<Role>& roles, QString* error)
{
    if (error) error->clear();
    const QString json = extractStructuredJson(reply);
    if (json.isEmpty()) {
        if (error) *error = QStringLiteral("no fenced JSON plan_tickets block found");
        return {};
    }
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8(), &pe);
    if (pe.error != QJsonParseError::NoError) {
        if (error) *error = QStringLiteral("invalid JSON: ") + pe.errorString();
        return {};
    }
    QJsonArray arr;
    if (doc.isArray()) arr = doc.array();
    else {
        const QJsonObject root = doc.object();
        const QString tool = root.value(QStringLiteral("tool")).toString(root.value(QStringLiteral("type")).toString());
        if (!tool.isEmpty() && tool != QStringLiteral("plan_tickets")) {
            if (error) *error = QStringLiteral("expected tool=plan_tickets, got '%1'").arg(tool);
            return {};
        }
        arr = root.value(QStringLiteral("tickets")).toArray();
    }
    if (arr.isEmpty()) {
        if (error) *error = QStringLiteral("plan_tickets contains no tickets array");
        return {};
    }
    const Role* junior = firstJunior(roles);
    QVector<Ticket> tickets;
    QStringList ids;
    for (int i = 0; i < arr.size() && tickets.size() < 24; ++i) {
        if (!arr.at(i).isObject()) {
            if (error) *error = QStringLiteral("ticket %1 is not an object").arg(i + 1);
            return {};
        }
        const QJsonObject o = arr.at(i).toObject();
        Ticket ticket;
        ticket.id = o.value(QStringLiteral("id")).toString().trimmed();
        if (ticket.id.isEmpty()) ticket.id = QStringLiteral("T%1").arg(tickets.size() + 1);
        if (ids.contains(ticket.id)) {
            if (error) *error = QStringLiteral("duplicate ticket id '%1'").arg(ticket.id);
            return {};
        }
        ticket.title = o.value(QStringLiteral("title")).toString().trimmed();
        ticket.goal = o.value(QStringLiteral("goal")).toString().trimmed();
        ticket.check = o.value(QStringLiteral("check")).toString().trimmed();
        if (ticket.check.isEmpty()) ticket.check = QStringLiteral("none");
        ticket.files = jsonStringList(o.value(QStringLiteral("files")));
        ticket.dependencies = jsonStringList(o.value(QStringLiteral("dependencies")));
        const QString ownerName = o.value(QStringLiteral("owner")).toString().trimmed();
        if (ticket.title.isEmpty() || ownerName.isEmpty()) {
            if (error) *error = QStringLiteral("ticket '%1' missing title or owner").arg(ticket.id);
            return {};
        }
        const Role* owner = nullptr;
        for (const Role& role : roles) {
            if (role.id.compare(ownerName, Qt::CaseInsensitive) == 0
                || role.name.compare(ownerName, Qt::CaseInsensitive) == 0) {
                owner = &role;
                break;
            }
        }
        if (!owner) {
            if (error) *error = QStringLiteral("ticket '%1' names unknown owner '%2'").arg(ticket.id, ownerName);
            return {};
        }
        if (!ticket.goal.isEmpty() && ticket.goal != ticket.title) { /* keep */ }
        if (ticket.goal.isEmpty()) ticket.goal = ticket.title;
        ticket.roleId = owner->id;
        ticket.owner = ownerLabel(*owner);
        ticket.status = TicketStatus::Waiting;
        ticket.activity = QStringLiteral("Waiting to start");
        ticket.createdAt = QDateTime::currentDateTime();
        ticket.updatedAt = ticket.createdAt;
        ids.append(ticket.id);
        tickets.append(ticket);
    }
    for (const Ticket& t : tickets) {
        for (const QString& dep : t.dependencies) {
            if (!ids.contains(dep)) {
                if (error) *error = QStringLiteral("ticket '%1' depends on unknown ticket '%2'").arg(t.id, dep);
                return {};
            }
        }
    }
    Q_UNUSED(junior);
    if (tickets.isEmpty()) {
        if (error) *error = QStringLiteral("plan contains no usable tickets");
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

SeniorVerdict parseSeniorVerdict(const QString& reply)
{
    SeniorVerdict out;
    const QString json = extractStructuredJson(reply);
    if (json.isEmpty()) return out;
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) return out;
    const QJsonObject o = doc.object();
    const QString tool = o.value(QStringLiteral("tool")).toString(o.value(QStringLiteral("type")).toString());
    if (!tool.isEmpty() && tool != QStringLiteral("submit_review")) return out;
    const QString verdict = o.value(QStringLiteral("verdict")).toString().trimmed().toLower();
    if (verdict != QStringLiteral("approve") && verdict != QStringLiteral("changes")) return out;
    QString reasons;
    QJsonValue rv = o.value(QStringLiteral("reasons"));
    if (rv.isArray()) {
        QStringList parts;
        for (const QJsonValue& v : rv.toArray()) if (!v.toString().trimmed().isEmpty()) parts.append(v.toString().trimmed());
        reasons = parts.join(QStringLiteral("; "));
    } else {
        reasons = rv.toString().trimmed();
    }
    if (reasons.isEmpty()) return out;
    QStringList evidence = jsonStringList(o.value(QStringLiteral("evidence")));
    if (evidence.isEmpty()) return out;
    out.parsed = true;
    out.verdict = verdict;
    out.approve = verdict == QStringLiteral("approve");
    out.reasons = reasons;
    out.evidence = evidence;
    return out;
}

bool teamSeniorApproves(const QString& reply)
{
    const SeniorVerdict verdict = parseSeniorVerdict(reply);
    return verdict.parsed && verdict.approve;
}

struct OwnerSubmission {
    bool parsed = false;
    QString status;
    QString summary;
    QStringList files;
    QString evidence;
    QString parseError;
};

OwnerSubmission parseOwnerSubmission(const QString& reply)
{
    OwnerSubmission out;
    const QString json = extractStructuredJson(reply);
    if (json.isEmpty()) {
        out.parseError = QStringLiteral("no fenced JSON submit_result block found");
        return out;
    }
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        out.parseError = QStringLiteral("invalid JSON: ") + pe.errorString();
        return out;
    }
    const QJsonObject o = doc.object();
    const QString tool = o.value(QStringLiteral("tool")).toString(o.value(QStringLiteral("type")).toString());
    if (tool != QStringLiteral("submit_result")) {
        out.parseError = tool.isEmpty() ? QStringLiteral("missing tool='submit_result'")
                                        : QStringLiteral("expected tool='submit_result', got '%1'").arg(tool);
        return out;
    }
    out.status = o.value(QStringLiteral("status")).toString(QStringLiteral("done")).trimmed().toLower();
    out.summary = o.value(QStringLiteral("summary")).toString().trimmed();
    out.files = jsonStringList(o.value(QStringLiteral("files")));
    out.evidence = o.value(QStringLiteral("evidence")).toString().trimmed();
    if (out.summary.isEmpty()) {
        out.parseError = QStringLiteral("submit_result.summary is empty");
        return out;
    }
    if (out.status != QStringLiteral("done") && out.status != QStringLiteral("no_change_needed")) {
        out.parseError = QStringLiteral("submit_result.status must be 'done' or 'no_change_needed'");
        return out;
    }
    out.parsed = true;
    return out;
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
  if (!roleOrder_.contains(id)) return nullptr;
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

QString TeamRunner::roleNameFor(const QString& roleId) const
{
  if (const Role* role = roleById(roleId)) return role->name;
  if (roleId == QStringLiteral("pm")) return QStringLiteral("Project Manager");
  if (roleId.isEmpty()) return QStringLiteral("Team");
  return roleId;
}

QStringList TeamRunner::mentionedRoleIds(const QString& text) const
{
  const QVector<Role> all = roles();
  QStringList out;
  for (const MentionHit& hit : findMentionHits(text, all)) {
    if (hit.all) {
      for (const Role& role : all) {
        if (role.active && !out.contains(role.id)) out.append(role.id);
      }
    } else if (!hit.roleId.isEmpty() && !out.contains(hit.roleId)) {
      out.append(hit.roleId);
    }
  }
  return out;
}

QStringList TeamRunner::mentionTokens(const QString& text) const
{
  const QVector<Role> all = roles();
  QStringList out;
  for (const MentionHit& hit : findMentionHits(text, all))
    out.append(text.mid(hit.start, hit.length));
  return out;
}

QString TeamRunner::stripMentionTokens(const QString& text, const QStringList&) const
{
  QString out = text;
  const QVector<MentionHit> hits = findMentionHits(text, roles());
  for (int i = hits.size() - 1; i >= 0; --i)
    out.remove(hits.at(i).start, hits.at(i).length);
  out.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" "));
  return out.trimmed();
}

QString TeamRunner::appendChatEvent(const QString& kind, const QString& senderRoleId,
                                    const QString& senderName, const QString& targetRoleId,
                                    const QString& text, const QString& channel,
                                    const QJsonObject& data, const QString& replyToId)
{
  if (!hasProject_) return QString();
  TeamChatEvent event;
  event.id = uuid();
  event.kind = kind;
  event.senderRoleId = senderRoleId;
  event.senderName = senderName.trimmed().isEmpty()
      ? (senderRoleId.isEmpty() ? QStringLiteral("LazyCoder Team") : roleNameFor(senderRoleId))
      : senderName.trimmed();
  event.targetRoleId = targetRoleId;
  event.replyToId = replyToId;
  event.text = text;
  event.channel = channel.isEmpty() ? QStringLiteral("general") : channel;
  event.timestamp = QDateTime::currentMSecsSinceEpoch();
  event.data = data;
  project_.chatEvents.append(event);
  while (project_.chatEvents.size() > 600) project_.chatEvents.removeFirst();
  return event.id;
}

void TeamRunner::postSystemChat(const QString& text, const QString& roleId)
{
  if (!hasProject_ || text.trimmed().isEmpty()) return;
  appendChatEvent(QStringLiteral("system"), roleId, roleId.isEmpty() ? QStringLiteral("LazyCoder Team") : roleNameFor(roleId),
                  QString(), text.trimmed(), QStringLiteral("general"));
}

QString TeamRunner::buildSharedContext(RoleAgent& a)
{
  if (!hasProject_) return QString();
  const bool first = a.lastContextEventCount == 0 && a.lastNoteCount == 0;
  QStringList parts;
  if (first) {
    QString brief = QStringLiteral("Project: %1\nFolder: %2\nGoal: %3")
                        .arg(project_.name, project_.folder,
                             project_.goal.isEmpty() ? project_.prompt : project_.goal);
    if (!a.role.parentId.isEmpty())
      brief += QStringLiteral("\nYou are a sub-bot created by %1.").arg(roleNameFor(a.role.parentId));
    if (!project_.tickets.isEmpty()) {
      QStringList lines;
      for (int i = 0; i < project_.tickets.size() && i < 14; ++i) {
        const Ticket& t = project_.tickets.at(i);
        lines << QStringLiteral("- %1 [%2] %3 — %4")
                     .arg(t.id, QStringLiteral("Waiting Working Review Done Blocked Failed").split(QLatin1Char(' '))
                                    .value(static_cast<int>(t.status)), t.title, t.owner);
      }
      brief += QStringLiteral("\nTickets:\n") + lines.join(QLatin1Char('\n'));
    }
    parts << brief.left(1400);
  }
  const int eventStart = qBound(0, a.lastContextEventCount, project_.chatEvents.size());
  if (eventStart < project_.chatEvents.size()) {
    QStringList lines;
    int chars = 0;
    const int begin = qMax(eventStart, project_.chatEvents.size() - 14);
    for (int i = begin; i < project_.chatEvents.size(); ++i) {
      const TeamChatEvent& e = project_.chatEvents.at(i);
      if (!a.role.id.isEmpty() && e.senderRoleId == a.role.id) continue;
      QString text = e.text.simplified();
      if (e.kind == QStringLiteral("genui")) text = QStringLiteral("UI card: ") + text;
      if (text.isEmpty()) continue;
      QString line = QStringLiteral("- %1%2: %3")
                         .arg(e.senderName,
                              e.targetRoleId.isEmpty() ? QString() : QStringLiteral(" → ") + roleNameFor(e.targetRoleId),
                              text.left(220));
      if (chars + line.size() > 1400) break;
      lines << line;
      chars += line.size() + 1;
    }
    if (!lines.isEmpty()) parts << QStringLiteral("Recent team chat:\n") + lines.join(QLatin1Char('\n'));
  }
  const QString notesPath = project_.folder + QStringLiteral("/.lazycoder/team/notes.jsonl");
  lazycoder::team::LocalBackend backend(notesPath);
  const QVector<lazycoder::team::Note> notes = backend.allNotes();
  const int noteStart = qBound(0, a.lastNoteCount, notes.size());
  QVector<lazycoder::team::Note> fresh;
  if (first) {
    for (int i = qMax(0, notes.size() - 6); i < notes.size(); ++i) fresh.append(notes.at(i));
  } else {
    for (int i = noteStart; i < notes.size(); ++i) fresh.append(notes.at(i));
  }
  if (!fresh.isEmpty()) {
    const QString pack = lazycoder::team::buildContextPack(fresh, 1200);
    if (!pack.trimmed().isEmpty()) parts << QStringLiteral("Shared notes (new):\n") + pack.trimmed();
    if (!sharedContextReported_.contains(a.role.id)) {
      sharedContextReported_.insert(a.role.id);
      recordActivity(QStringLiteral("Shared context → %1: %2 team note%3")
                         .arg(a.role.name).arg(fresh.size())
                         .arg(fresh.size() == 1 ? QString() : QStringLiteral("s")));
    }
  }
  a.lastContextEventCount = project_.chatEvents.size();
  a.lastNoteCount = notes.size();
  if (parts.isEmpty()) return QString();
  return QStringLiteral("SHARED TEAM CONTEXT (compact delta — do not ask for the whole chat):\n")
      + parts.join(QStringLiteral("\n\n")).left(3200);
}

QString TeamRunner::renderUi(const QJsonObject& ui, const QString& roleId)
{
  if (!hasProject_ || ui.isEmpty()) return QString();
  GenUiSpec spec = parseGenUiSpec(ui);
  if (!spec.valid) return QString();
  const QJsonObject stored = genUiSpecToJson(spec);
  const QString id = appendChatEvent(QStringLiteral("genui"), roleId,
                                     roleId.isEmpty() ? QStringLiteral("LazyCoder Team") : roleNameFor(roleId),
                                     QString(), spec.title.isEmpty() ? spec.subtitle : spec.title,
                                     QStringLiteral("general"), stored);
  recordActivity(QStringLiteral("Generated UI card: %1").arg(spec.title.isEmpty() ? spec.type : spec.title));
  persist();
  emit boardChanged();
  if (!roleId.isEmpty()) emit chatChanged(roleId);
  return id;
}

QString TeamRunner::createBot(const QString& name, RoleKind kind, const QString& prompt,
                              const QString& modelId, const QString& createdBy, const QString& parentId)
{
  const QString botName = name.trimmed();
  const QString botPrompt = prompt.trimmed();
  if (botName.isEmpty() || botPrompt.isEmpty()) return QString();
  QVector<Role> all = roles();
  for (const Role& r : all) {
    if (r.name.compare(botName, Qt::CaseInsensitive) == 0) return QString();
  }
  const Role* parent = parentId.isEmpty() ? nullptr : roleById(parentId);
  Role bot = makeRole(botName, kind, botPrompt);
  bot.createdBy = createdBy.trimmed().isEmpty() ? QStringLiteral("user") : createdBy.trimmed();
  bot.parentId = parentId.trimmed();
  bot.modelId = modelId.trimmed();
  if (bot.modelId.isEmpty() && parent && !parent->modelId.isEmpty()) bot.modelId = parent->modelId;
  if (bot.modelId.isEmpty() && live_ && !live_->opencodeModel.isEmpty()) bot.modelId = live_->opencodeModel;
  if (bot.modelId.isEmpty() && live_ && !live_->model.isEmpty()) bot.modelId = live_->model;
  bot.modelLabel = bot.modelId;
  if (bot.modelLabel.isEmpty()) bot.modelLabel = QStringLiteral("inherit");
  all.append(bot);
  RoleStore::save(all);
  syncRoles(all);
  if (hasProject_) {
    appendChatEvent(QStringLiteral("bot-created"),
                    parent ? parent->id : QString(),
                    parent ? parent->name : (createdBy == QStringLiteral("user") ? QStringLiteral("You") : createdBy),
                    bot.id,
                    QStringLiteral("created %1 bot %2").arg(roleKindName(kind), botName),
                    QStringLiteral("general"),
                    QJsonObject{{QStringLiteral("botId"), bot.id},
                                {QStringLiteral("name"), botName},
                                {QStringLiteral("kind"), roleKindName(kind)}});
    recordActivity(QStringLiteral("%1 created %2 bot %3").arg(parent ? parent->name : QStringLiteral("User"), roleKindName(kind), botName));
    persist();
  }
  emit boardChanged();
  emit chatChanged(bot.id);
  return bot.id;
}

bool TeamRunner::sendBotMessage(const QString& fromRoleId, const QString& toRoleId, const QString& text,
                                const QString& replyToId)
{
  if (!hasProject_ || text.trimmed().isEmpty()) return false;
  const Role* from = roleById(fromRoleId);
  const Role* to = roleById(toRoleId);
  if (!to) return false;
  const QString eventId = appendChatEvent(QStringLiteral("bot"), fromRoleId,
                  from ? from->name : (fromRoleId.isEmpty() ? QStringLiteral("LazyCoder Team") : fromRoleId),
                  toRoleId, text.trimmed(), QStringLiteral("general"),
                  QJsonObject{{QStringLiteral("botMessage"), true}}, replyToId);
  deliverNote(toRoleId, text.trimmed(), from ? from->name : QStringLiteral("Team"));
  if (RoleAgent* targetAgent = agent(toRoleId)) targetAgent->pendingReplyToId = eventId;
  recordActivity(QStringLiteral("%1 → %2: %3")
                     .arg(from ? from->name : QStringLiteral("Team"), to->name, text.trimmed().left(100)));
  persist();
  emit boardChanged();
  emit chatChanged(toRoleId);
  emit chatChanged(fromRoleId);
  if (autonomousRetry_ && !paused_ && stage_ == 1 && from && !fromRoleId.isEmpty()
      && !roleExec_.contains(toRoleId) && !roleRunning(toRoleId)) {
    const QString nudge = QStringLiteral("A message from %1 just arrived in the team chat. "
                                         "Read it and respond (use message_bot if you need to reply to another bot).")
                              .arg(from->name);
    if (startTurn(toRoleId, nudge, sessionModeFor(*to), Phase::DirectChat)) {
      // The target bot picks up the message immediately on its own session.
    }
  }
  return true;
}

QString TeamRunner::submitTeamMessage(const QString& text, const QString& replyToRoleId,
                                      const QString& replyToMessageId, const QString& channel)
{
  const QString raw = text.trimmed();
  if (!hasProject_ || raw.isEmpty()) return QString();
  const QString channelName = channel.isEmpty() ? QStringLiteral("general") : channel;
  const QVector<Role> all = roles();
  QStringList targets;
  if (!replyToRoleId.isEmpty() && roleById(replyToRoleId)) targets.append(replyToRoleId);
  if (targets.isEmpty()) targets = mentionedRoleIds(raw);
  if (targets.isEmpty()) {
    // Plain messages continue to route to the PM, exactly like before.
    submitPmMessage(raw);
    return QStringLiteral("Sent to Project Manager.");
  }
  QString replyToName;
  if (!replyToMessageId.isEmpty()) {
    for (const TeamChatEvent& e : project_.chatEvents) {
      if (e.id == replyToMessageId) { replyToName = e.senderName; break; }
    }
  }
  if (replyToName.isEmpty() && !replyToRoleId.isEmpty()) replyToName = roleNameFor(replyToRoleId);
  const QString eventId = appendChatEvent(QStringLiteral("user"), QString(), QStringLiteral("You"),
                                          targets.size() == 1 ? targets.first() : QString(), raw,
                                          channelName,
                                          QJsonObject{{QStringLiteral("replyTo"), replyToMessageId},
                                                      {QStringLiteral("replyToName"), replyToName},
                                                      {QStringLiteral("targets"), QJsonArray::fromStringList(targets)}},
                                          replyToMessageId);
  const QString clean = stripMentionTokens(raw, mentionTokens(raw));
  const QString prompt = clean.isEmpty() ? raw : clean;
  QStringList results;
  for (const QString& roleId : targets) {
    const Role* role = roleById(roleId);
    if (!role) continue;
    RoleAgent* a = agent(roleId);
    if (!a) continue;
    a->pendingReplyToId = eventId;
    const bool running = roleRunning(roleId) || roleExec_.contains(roleId);
    if (running) {
      bool steered = false;
      if (a->loop && !a->sessionId.isEmpty() && a->loop->isRunning(a->sessionId))
        steered = a->loop->steer(a->sessionId, prompt, QJsonArray());
      if (!steered) a->pendingNotes.append(prompt);
      a->pendingDirectReply = true;
      a->extraLog.append(QStringLiteral("You: ") + raw);
      a->extraLog.append(QStringLiteral("→ Message received while working; I'll reply after this step."));
      results << QStringLiteral("%1 (notified while working)").arg(role->name);
      emit chatChanged(roleId);
      continue;
    }
    const QString retryKey = roleId;
    directRetryPrompts_[retryKey] = prompt;
    if (startTurn(roleId, prompt, sessionModeFor(*role), Phase::DirectChat)) {
      results << role->name;
      emit chatChanged(roleId);
    } else {
      a->pendingNotes.append(prompt);
      a->extraLog.append(QStringLiteral("You: ") + raw);
      results << QStringLiteral("%1 (queued)").arg(role->name);
      emit chatChanged(roleId);
    }
  }
  persist();
  emit boardChanged();
  return results.join(QStringLiteral(", "));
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
  sharedContextReported_.clear();
  ++projectGeneration_;
  project_ = TeamProject{};
  project_.id = uuid();
  project_.name = title;
  project_.folder = dir;
  project_.prompt = prompt.trimmed();
  hasProject_ = true;
  stage_ = 0;
  paused_ = false;
  roleExec_.clear();
  interruptRequested_ = false;
  seniorRetries_ = 0;
  planRetries_ = 0;
  planNudges_ = 0;
  project_.goal = project_.prompt;
  if (autonomousRetry_) project_.maxIterations = 0;
  autonomousRetryCounts_.clear();
  autonomousRetryPending_.clear();
  directRetryPrompts_.clear();
  lastPmReplanPrompt_.clear();

  for (const QString& roleId : roleOrder_) {
    if (RoleAgent* a = agent(roleId)) {
      // A new project must never reuse another project's role/PM chats.
      a->sessionId.clear();
      a->lastContextEventCount = 0;
      a->lastNoteCount = 0;
      a->pendingReplyToId.clear();
      a->pendingDirectReply = false;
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
  if (!hasProject_ || hasAnyExecution()) return;
  stage_ = 0;
  paused_ = false;
  planNudges_ = 0;
  planRetries_ = 0;
  const QVector<Role> allRoles = roles();
  const Role* lead = leadRole(allRoles);
  if (!lead) {
    project_.stopReason = QStringLiteral("No tech lead role is configured for planning");
    recordActivity(project_.stopReason);
    persist();
    emit boardChanged();
    return;
  }
  if (RoleAgent* a = agent(lead->id)) a->activity = QStringLiteral("Planning…");
  QStringList roleNames;
  for (const Role& role : allRoles) roleNames.append(QStringLiteral("%1 (%2)").arg(role.name, role.id));
  QString content =
      QStringLiteral("Plan this project as structured tickets for your team.\n\nGoal: %1\n")
          .arg(project_.goal.isEmpty() ? project_.prompt : project_.goal);
  if (!project_.lockedChecks.isEmpty())
    content += QStringLiteral("Locked acceptance checks (do NOT change):\n- %1\n")
                   .arg(project_.lockedChecks.join(QStringLiteral("\n- ")));
  content += QStringLiteral(
      "\nRoles: %1\n\n"
      "If the MCP tool `plan_tickets` is available, call it once with the ticket list and then end "
      "your turn. Otherwise reply with ONE fenced JSON block and nothing else:\n"
      "```json\n"
      "{\"tool\":\"plan_tickets\",\"tickets\":[{\"id\":\"T1\",\"title\":\"...\","
      "\"goal\":\"...\",\"files\":[\"path\"],\"dependencies\":[],\"check\":\"command or none\","
      "\"owner\":\"role name or id\"}]}\n"
      "```\nTickets must cover the goal, have concrete owners and check commands where useful.\n")
          .arg(roleNames.join(QStringLiteral(", ")));
  if (!startTurn(lead->id, content, QStringLiteral("ask"), Phase::LeadPlan)) {
    project_.stopReason = QStringLiteral("Could not start the tech lead planning turn");
    recordActivity(project_.stopReason);
    persist();
    emit boardChanged();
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
    if (stage_ == 1 && !paused_ && !hasAnyExecution()) kickContinue();
    return true;
  }
  if (hasProject_) persist(); // save the outgoing project's state as-is
  detachInFlightForNewProject();
  sharedContextReported_.clear();
  ++projectGeneration_;
  project_ = *found;
  hasProject_ = true;
  roleExec_.clear();
  seniorRetries_ = 0;
  planRetries_ = 0;
  planNudges_ = 0;
  autonomousRetryCounts_.clear();
  autonomousRetryPending_.clear();
  directRetryPrompts_.clear();
  lastPmReplanPrompt_.clear();
  for (auto it = agents_.begin(); it != agents_.end(); ++it) {
    it->lastContextEventCount = 0;
    it->lastNoteCount = 0;
    it->pendingReplyToId.clear();
    it->pendingDirectReply = false;
  }
  paused_ = project_.stage == 2;
  if (project_.goal.isEmpty()) project_.goal = project_.prompt;
  {
    team::GoalSpec savedGoal;
    if (team::loadGoal(project_.folder + QStringLiteral("/.lazycoder/team/goal.json"), &savedGoal)) {
      if (project_.goal.isEmpty()) project_.goal = savedGoal.text;
      if (project_.maxIterations == 20 && savedGoal.maxIterations > 0)
        project_.maxIterations = savedGoal.maxIterations;
    }
  }
  if (project_.startedAt.isValid() == false && project_.stage == 1)
    project_.startedAt = QDateTime::currentDateTime();
  project_.maxConcurrency = qBound(1, project_.maxConcurrency, 3);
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
    // so the team keeps working whenever the application is running. Working
    // tickets get one fresh attempt; the scheduler re-dispatches them.
    stage_ = 1;
    paused_ = false;
    if (!project_.startedAt.isValid()) project_.startedAt = QDateTime::currentDateTime();
    project_.stopReason.clear();
    for (Ticket& ticket : project_.tickets) {
      if (ticket.status == TicketStatus::Working && ticket.attempts > 0)
        ticket.attempts = qMin(ticket.attempts, 1);
      if (autonomousRetry_ &&
          (ticket.status == TicketStatus::Blocked || ticket.status == TicketStatus::Failed)) {
        ticket.status = TicketStatus::Waiting;
        ticket.attempts = 0;
        ticket.blockedReason.clear();
        ticket.feedback.clear();
        ticket.activity = QStringLiteral("Auto-resuming after restart");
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
  // Deliberately no vague junior ticket: an unreadable plan is a stop
  // condition with the parse error preserved for the user.
  project_.stopReason = QStringLiteral("Tech lead could not produce a readable plan");
  recordActivity(project_.stopReason);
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
  a->loop->setBridgeToolHandler(
      [this, roleId](const QString& sessionId, const QString& name, const QJsonObject& args,
                     const lazycoder::AgentLoop::BridgeDone& done) {
        return handleBridgeTool(roleId, sessionId, name, args, done);
      });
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
    a->lastActivityAt = QDateTime::currentMSecsSinceEpoch();
    if (a->streaming.size() < 64 * 1024) a->streaming += delta;
    auto execIt = alive->roleExec_.find(roleId);
    if (execIt != alive->roleExec_.end() && !execIt->ticketId.isEmpty()) {
      const int ti = alive->ticketIndex(execIt->ticketId);
      if (ti >= 0) alive->project_.tickets[ti].lastOutputAt = QDateTime::currentDateTime();
    }
    if (a->activity.contains(QStringLiteral("Running"))) return;
    a->activity = QStringLiteral("Writing a reply…");
    emit alive->chatChanged(roleId);
  });
  const auto toolActivity = [alive, roleId](const QString& requestId, const ToolCall& call) {
    if (!alive) return;
    RoleAgent* a = alive->agent(roleId);
    if (!a || a->currentRequestId != requestId) return;
    a->lastActivityAt = QDateTime::currentMSecsSinceEpoch();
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
  config.model = engine.engine == QStringLiteral("local") && !engine.model.isEmpty()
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

bool TeamRunner::startTurn(const QString& roleId, const QString& content, const QString& mode, Phase phase,
                           const QString& ticketId)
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
  if (hasProject_) {
    const QString shared = buildSharedContext(*a);
    if (!shared.isEmpty()) finalContent += QStringLiteral("\n\n") + shared;
  }
  if (hasProject_) {
    finalContent += QStringLiteral(
        "\n\nTEAM RUNTIME:\n"
        "- You share one compact context with the team. Use message_bot to talk to another bot instead of resending history.\n"
        "- You may create your own helper bots with create_bot; they appear in the team chat and sidebar.\n"
        "- To draw a UI card in the team chat, call render_ui or include one fenced ```ui JSON block.\n"
        "- Interruptions and failed calls are auto-resumed and retried until the goal is reached."); 
  }

  const QStringList drained = a->pendingNotes;
  a->pendingNotes.clear();
  a->currentRequestId = uuid();
  requestProject_.insert(a->currentRequestId, project_.id);
  requestGeneration_.insert(a->currentRequestId, projectGeneration_);
  a->streaming.clear();
  bridgeToolResults_.remove(roleId);
  bridgeDirectiveSignatures_.remove(roleId);
  if (const Session* session = store_->find(sessionId)) a->changesBeforeTurn = session->changes.size();

  AgentLoop::Request request;
  request.sessionId = sessionId;
  request.requestId = a->currentRequestId;
  request.content = finalContent;
  request.mode = mode;
  request.model = modelConfigFor(*a);
  roleExec_.insert(roleId, RoleExecution{ticketId, a->currentRequestId, phase,
                                         roleById(roleId) ? 0 : 0});
  a->lastActivityAt = QDateTime::currentMSecsSinceEpoch();
  a->activity = phase == Phase::LeadPlan    ? QStringLiteral("Planning…")
                : phase == Phase::OwnerWork ? QStringLiteral("Working…")
                : phase == Phase::SeniorReview
                    ? QStringLiteral("Reviewing…")
                    : QStringLiteral("Working…");
  if (!loop->start(request)) {
    roleExec_.remove(roleId);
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
  project_.stopReason.clear();
  if (!project_.startedAt.isValid()) project_.startedAt = QDateTime::currentDateTime();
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
  if (paused) {
    const QStringList activeRoles = roleExec_.keys();
    for (const QString& roleId : activeRoles) {
      if (RoleAgent* a = agent(roleId); a && a->loop && !a->sessionId.isEmpty())
        a->loop->cancelSession(a->sessionId);
    }
    project_.stopReason = QStringLiteral("Paused by user");
  } else {
    interruptRequested_ = false;
    if (project_.stopReason == QStringLiteral("Paused by user")) project_.stopReason.clear();
  }
  recordActivity(paused ? QStringLiteral("Team paused") : QStringLiteral("Team resumed"));
  persist();
  emit boardChanged();
  if (!paused) kickContinue();
}

void TeamRunner::interruptRole(const QString& roleId)
{
  RoleAgent* a = agent(roleId);
  if (!a || !a->loop) return;
  const bool onPhase = roleExec_.contains(roleId);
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
  if (stage_ == 3) { stage_ = 1; project_.stopReason.clear(); }
  recordActivity(QStringLiteral("Retry requested for %1: %2").arg(ticket.id, ticket.title));
  persist();
  emit boardChanged();
  if (!paused_ && stage_ == 1) kickContinue();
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
  project_.timeline.append(line);
  while (project_.timeline.size() > 400) project_.timeline.removeFirst();
}

bool TeamRunner::anyRolePhase(Phase phase) const
{
  for (auto it = roleExec_.constBegin(); it != roleExec_.constEnd(); ++it)
    if (it->phase == phase) return true;
  return false;
}

QString TeamRunner::executionTicketForRole(const QString& roleId) const
{
  return roleExec_.value(roleId).ticketId;
}

bool TeamRunner::executeCheckCommand(const QString& command, QString* output) const
{
  if (output) output->clear();
  const QString cmd = command.trimmed();
  if (cmd.isEmpty() || cmd.compare(QStringLiteral("none"), Qt::CaseInsensitive) == 0)
    return true;
  ToolContext ctx;
  ctx.workspaceRoot = hasProject_ ? project_.folder : QDir::currentPath();
  ctx.sessionId = QStringLiteral("team-check-") + (hasProject_ ? project_.id : QStringLiteral("project"));
  ctx.allowRead = live_ ? live_->permissionRead : true;
  ctx.allowWrite = live_ ? live_->permissionWrite : false;
  ctx.allowCommands = live_ ? live_->permissionCommands : true;
  ctx.sandbox = live_ ? live_->sandbox : false;
  ctx.sandboxMasks = live_ ? live_->sandboxMasks : QStringList{};
  ToolRegistry registry(ctx);
  ToolResult result = registry.execute(QStringLiteral("run_command"),
                                       QJsonObject{{QStringLiteral("command"), cmd},
                                                   {QStringLiteral("timeout_ms"), 120000}});
  const QString text = result.output.trimmed();
  if (output) *output = text.isEmpty() ? (result.ok ? QStringLiteral("(no output)") : QStringLiteral("command failed")) : text;
  return result.ok;
}

bool TeamRunner::runTicketCheck(Ticket& ticket)
{
  if (ticket.check.trimmed().isEmpty()
      || ticket.check.trimmed().compare(QStringLiteral("none"), Qt::CaseInsensitive) == 0) {
    ticket.checkOutput = QStringLiteral("(no check command configured)");
    ticket.checkPassed = true;
    return true;
  }
  QString output;
  const bool ok = executeCheckCommand(ticket.check, &output);
  ticket.checkOutput = QStringLiteral("$ %1\n%2").arg(ticket.check, output);
  ticket.checkPassed = ok;
  ticket.updatedAt = QDateTime::currentDateTime();
  return ok;
}

bool TeamRunner::runAcceptanceChecks(QString* failureSummary)
{
  if (failureSummary) failureSummary->clear();
  const QStringList checks = !project_.lockedChecks.isEmpty() ? project_.lockedChecks
                                                             : project_.acceptanceChecks;
  if (project_.checksApproved && !checks.isEmpty()) {
    const QString teamDir = project_.folder + QStringLiteral("/.lazycoder/team");
    const QString expectedHash = QString::fromLatin1(
        QCryptographicHash::hash(checks.join(QStringLiteral("\n")).toUtf8(),
                                 QCryptographicHash::Sha256).toHex());
    const QString lockFile = teamDir + QStringLiteral("/evaluator.lock");
    if (QFileInfo::exists(lockFile) && !team::verifyEvaluatorLock(lockFile, expectedHash)) {
      const QString msg = QStringLiteral("Evaluator lock mismatch — locked acceptance checks were modified");
      project_.checkResults.append(QStringLiteral("FAIL  ACCEPTANCE LOCK\n%1").arg(msg));
      if (failureSummary) *failureSummary = msg;
      recordActivity(msg);
      return false;
    }
  }
  bool allOk = true;
  QStringList failures;
  for (const QString& check : checks) {
    if (check.trimmed().isEmpty()) continue;
    QString output;
    const bool ok = executeCheckCommand(check, &output);
    const QString line = QStringLiteral("%1  ACCEPTANCE %2\n%3")
                             .arg(ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"), check, output);
    project_.checkResults.append(line);
    project_.timeline.append(QStringLiteral("%1 iter %2: acceptance check %3 — %4")
                                 .arg(QDateTime::currentDateTime().toString(Qt::ISODate))
                                 .arg(project_.iteration).arg(check, ok ? QStringLiteral("PASS") : QStringLiteral("FAIL")));
    if (!ok) {
      allOk = false;
      failures.append(QStringLiteral("Check failed: %1\nActual output:\n%2").arg(check, output));
    }
  }
  if (failureSummary) *failureSummary = failures.join(QStringLiteral("\n\n"));
  return allOk;
}

void TeamRunner::finishWorkIteration()
{
  if (!hasProject_ || paused_) return;
  bool allDone = true;
  for (const Ticket& ticket : project_.tickets)
    if (ticket.status != TicketStatus::Done) allDone = false;
  if (!allDone) {
    bool hasOpenWork = false;
    QStringList unfinished;
    for (const Ticket& ticket : project_.tickets) {
      if (ticket.status != TicketStatus::Done) unfinished.append(QStringLiteral("%1 (%2)").arg(ticket.id, ticket.title));
      if (ticket.status == TicketStatus::Waiting || ticket.status == TicketStatus::Working
          || ticket.status == TicketStatus::Review)
        hasOpenWork = true;
    }
    if (!hasOpenWork && !hasAnyExecution()) {
      project_.stopReason = QStringLiteral("Blocked or failed tickets remain; PM replan or Retry is required: ")
          + unfinished.join(QStringLiteral(", "));
      project_.waitingReason = project_.stopReason;
      recordActivity(project_.stopReason);
      persist();
      emit boardChanged();
    }
    return;
  }
  QString failures;
  const bool checksOk = runAcceptanceChecks(&failures);
  if (checksOk) {
    stage_ = 3;
    project_.waitingReason.clear();
    project_.stopReason = QStringLiteral("Completed: all tickets done and locked acceptance checks passed");
    recordActivity(QStringLiteral("Iteration %1 — all locked acceptance checks passed").arg(project_.iteration));
    postSystemChat(QStringLiteral("Project “%1” finished — all locked acceptance checks passed.").arg(project_.name));
    if (autonomousRetry_) {
      renderUi(genUiSpecToJson(genUiProjectStatusSpec(project_, true)), QStringLiteral("pm"));
    }
    persist();
    emit boardChanged();
    emit chatChanged(QStringLiteral("pm"));
    emit notifyUser(QStringLiteral("Team project “%1” finished: all checks passed.").arg(project_.name));
    if (autonomousRetry_) resumeNextRunningProject();
    return;
  }
  // Never report success while any check fails. Keep an improvement counter.
  const int passed = qMax(0, project_.checkResults.size());
  Q_UNUSED(passed);
  project_.iteration += 1;
  if (project_.iteration > 0) {
    // Compare with previous iteration's pass count recorded in waitingReason.
    const QString countTag = QStringLiteral("<=>");
    Q_UNUSED(countTag);
  }
  int currentPassed = 0;
  int totalChecks = 0;
  {
    const QStringList checks = !project_.lockedChecks.isEmpty() ? project_.lockedChecks : project_.acceptanceChecks;
    totalChecks = int(checks.size());
    const int tail = totalChecks > 0 ? qMin(totalChecks, int(project_.checkResults.size())) : 0;
    for (int i = int(project_.checkResults.size()) - tail; i < project_.checkResults.size(); ++i)
      if (project_.checkResults.at(i).startsWith(QStringLiteral("PASS"))) ++currentPassed;
  }
  if (project_.lastCheckPassCount == currentPassed && project_.lastCheckTotal == totalChecks)
    project_.noImproveIterations += 1;
  else
    project_.noImproveIterations = 0;
  project_.lastCheckPassCount = currentPassed;
  project_.lastCheckTotal = totalChecks;

  recordActivity(QStringLiteral("Iteration %1: acceptance checks failed (%2/%3 passed). %4")
                     .arg(project_.iteration).arg(currentPassed).arg(totalChecks).arg(failures.left(200)));
  project_.timeline.append(QStringLiteral("%1 iter %2: acceptance failure → replan")
                               .arg(QDateTime::currentDateTime().toString(Qt::ISODate))
                               .arg(project_.iteration));
  if (project_.noImproveIterations >= 3) {
    if (!autonomousRetry_) {
      project_.stopReason = QStringLiteral("No improvement in acceptance checks for 3 consecutive iterations");
      recordActivity(project_.stopReason);
      persist();
      emit boardChanged();
      emit notifyUser(project_.stopReason);
      return;
    }
    project_.noImproveIterations = 0;
    postSystemChat(QStringLiteral("Acceptance checks have not improved yet — auto-resuming with a fresh plan."));
    recordActivity(QStringLiteral("No improvement after 3 iterations — autonomous retry"));
  }
  if (project_.maxIterations > 0 && project_.iteration >= project_.maxIterations) {
    if (!autonomousRetry_) {
      project_.stopReason = QStringLiteral("Maximum iterations reached (%1 of %2)").arg(project_.iteration).arg(project_.maxIterations);
      recordActivity(project_.stopReason);
      persist();
      emit boardChanged();
      emit notifyUser(project_.stopReason);
      return;
    }
    project_.maxIterations = 0;
    postSystemChat(QStringLiteral("Iteration cap reached — autonomous mode continues until checks pass."));
  }
  const Role* pm = roleById(QStringLiteral("pm"));
  if (pm && roleIdReusable(pm->id)) {
    const QString prompt = QStringLiteral(
        "Iteration %1 failed the locked acceptance checks. Replan: split/create additional tickets "
        "or fix the plan. You may ONLY create/reassign tasks via an ACTIONS JSON block; do not change locked checks.\n\n"
        "Exact failures:\n%2\n\nCurrent tickets:\n%3\n\nReply with ACTIONS JSON.")
        .arg(project_.iteration).arg(failures, composeStatusReport());
    lastPmReplanPrompt_ = prompt;
    project_.waitingReason = QStringLiteral("PM replanning after failed checks");
    if (startTurn(pm->id, prompt, QStringLiteral("ask"), Phase::PmReplan)) {
      persist();
      emit boardChanged();
      emit chatChanged(QStringLiteral("pm"));
      return;
    }
    if (autonomousRetry_) {
      scheduleAutonomousRetry(pm->id, Phase::PmReplan, QString(), QStringLiteral("PM busy during replan"));
      return;
    }
  }
  if (autonomousRetry_) {
    if (const Role* pmRole = roleById(QStringLiteral("pm"))) {
      lastPmReplanPrompt_ = QStringLiteral(
          "Iteration %1 failed the locked acceptance checks. Replan: split/create additional tickets "
          "or fix the plan. You may ONLY create/reassign tasks via an ACTIONS JSON block; do not change locked checks.\n\n"
          "Exact failures:\n%2\n\nCurrent tickets:\n%3\n\nReply with ACTIONS JSON.")
          .arg(project_.iteration).arg(failures, composeStatusReport());
      scheduleAutonomousRetry(pmRole->id, Phase::PmReplan, QString(), QStringLiteral("acceptance checks failed"));
    } else {
      scheduleReadyTickets();
    }
    return;
  }
  project_.stopReason = QStringLiteral("Acceptance checks failed and no PM replan is available: ") + failures.left(300);
  project_.waitingReason = project_.stopReason;
  recordActivity(project_.stopReason);
  persist();
  emit boardChanged();
  emit notifyUser(project_.stopReason);
}

bool TeamRunner::roleIdReusable(const QString& roleId) const
{
  return !roleId.isEmpty() && roleById(roleId) && !roleExec_.contains(roleId);
}

void TeamRunner::setMaxConcurrency(int value)
{
  if (!hasProject_) return;
  project_.maxConcurrency = qBound(1, value, 3);
  persist();
  emit boardChanged();
  if (stage_ == 1 && !paused_) kickContinue();
}

void TeamRunner::setLimits(int maxIterations, double costCapUsd, int timeCapMinutes)
{
  if (!hasProject_) return;
  project_.maxIterations = qMax(0, maxIterations);
  project_.costCapUsd = qMax(0.0, costCapUsd);
  project_.timeCapMinutes = qMax(0, timeCapMinutes);
  persist();
  emit boardChanged();
}

void TeamRunner::setAcceptanceChecks(const QStringList& checks, bool approved)
{
  if (!hasProject_) return;
  if (project_.checksApproved) return; // locked: no role/model/user edit after approval
  project_.acceptanceChecks = checks;
  project_.lockedChecks = checks;
  project_.checksApproved = approved;
  project_.checkResults.clear();
  project_.lastCheckPassCount = -1;
  project_.lastCheckTotal = 0;
  if (approved) {
    const QString teamDir = project_.folder + QStringLiteral("/.lazycoder/team");
    QDir().mkpath(teamDir);
    const QByteArray checksText = checks.join(QStringLiteral("\n")).toUtf8();
    QFile lock(teamDir + QStringLiteral("/evaluator.lock"));
    if (lock.open(QIODevice::WriteOnly)) {
      lock.write(checksText);
      lock.close();
    }
    QJsonObject lockDigest;
    lockDigest[QStringLiteral("sha256")] = QString::fromLatin1(
        QCryptographicHash::hash(checksText, QCryptographicHash::Sha256).toHex());
    QFile digest(teamDir + QStringLiteral("/evaluator.lock.sha256"));
    if (digest.open(QIODevice::WriteOnly)) {
      digest.write(QJsonDocument(lockDigest).toJson(QJsonDocument::Compact));
      digest.close();
    }
    team::GoalSpec goal;
    goal.text = project_.goal.isEmpty() ? project_.prompt : project_.goal;
    goal.maxIterations = project_.maxIterations;
    goal.maxHours = project_.timeCapMinutes > 0 ? qMax(1, project_.timeCapMinutes / 60) : 24;
    team::saveGoal(teamDir + QStringLiteral("/goal.json"), goal);
  }
  persist();
  emit boardChanged();
}

void TeamRunner::resumeAfterStop()
{
  if (!hasProject_) return;
  project_.stopReason.clear();
  project_.waitingReason.clear();
  project_.noImproveIterations = 0;
  if (project_.maxIterations > 0 && project_.iteration >= project_.maxIterations)
    project_.maxIterations = project_.iteration + 10;
  paused_ = false;
  stage_ = 1;
  recordActivity(QStringLiteral("Resumed after stop"));
  persist();
  emit boardChanged();
  kickContinue();
}

double TeamRunner::totalCostUsd() const
{
  double total = 0.0;
  for (const QString& roleId : roleOrder_) total += roleUsage(roleId).cost;
  return total;
}

void TeamRunner::kickContinue()
{
  if (!hasProject_ || paused_ || stage_ != 1) return;
  if (anyRolePhase(Phase::LeadPlan) || anyRolePhase(Phase::PmReplan)) return;
  if (!project_.stopReason.isEmpty()) return;
  if (project_.maxIterations > 0 && project_.iteration > project_.maxIterations) {
    if (autonomousRetry_) {
      project_.maxIterations = 0;
    } else {
      project_.stopReason = QStringLiteral("Maximum iterations reached (%1 of %2)").arg(project_.iteration).arg(project_.maxIterations);
      persist();
      emit boardChanged();
      return;
    }
  }
  if (project_.costCapUsd > 0 && totalCostUsd() >= project_.costCapUsd) {
    project_.stopReason = QStringLiteral("Cost cap reached ($%1 of $%2)").arg(totalCostUsd(), 0, 'f', 4).arg(project_.costCapUsd, 0, 'f', 4);
    persist();
    emit boardChanged();
    emit notifyUser(project_.stopReason);
    return;
  }
  if (project_.timeCapMinutes > 0 && project_.startedAt.isValid()
      && project_.startedAt.secsTo(QDateTime::currentDateTime()) >= project_.timeCapMinutes * 60) {
    project_.stopReason = QStringLiteral("Time cap reached (%1 minutes)").arg(project_.timeCapMinutes);
    persist();
    emit boardChanged();
    emit notifyUser(project_.stopReason);
    return;
  }
  scheduleReadyTickets();
}

void TeamRunner::scheduleReadyTickets()
{
  if (!hasProject_ || paused_ || stage_ != 1 || !project_.stopReason.isEmpty()) return;
  if (project_.maxIterations > 0 && project_.iteration >= project_.maxIterations
      && !anyRolePhase(Phase::PmReplan) && !anyRolePhase(Phase::OwnerWork)
      && !anyRolePhase(Phase::SeniorReview) && !anyRolePhase(Phase::LeadPlan)) {
    // Allow the active iteration's tickets to finish; stop before starting
    // another iteration (checked again in finishWorkIteration).
  }
  if (project_.costCapUsd > 0 && totalCostUsd() >= project_.costCapUsd) {
    project_.stopReason = QStringLiteral("Cost cap reached ($%1 of $%2)")
                              .arg(totalCostUsd(), 0, 'f', 4).arg(project_.costCapUsd, 0, 'f', 4);
    persist();
    emit boardChanged();
    emit notifyUser(project_.stopReason);
    return;
  }
  if (project_.timeCapMinutes > 0 && project_.startedAt.isValid()
      && project_.startedAt.secsTo(QDateTime::currentDateTime()) >= project_.timeCapMinutes * 60) {
    project_.stopReason = QStringLiteral("Time cap reached (%1 minutes)").arg(project_.timeCapMinutes);
    persist();
    emit boardChanged();
    emit notifyUser(project_.stopReason);
    return;
  }
  const int maxC = qBound(1, project_.maxConcurrency, 3);
  // 1) Resume reviews not currently being reviewed.
  for (int i = 0; i < project_.tickets.size(); ++i) {
    Ticket& ticket = project_.tickets[i];
    if (ticket.status != TicketStatus::Review) continue;
    const QString reviewer = ticket.reviewerRoleId.isEmpty() ? pickReviewer(ticket) : ticket.reviewerRoleId;
    if (reviewer.isEmpty()) continue;
    if (!roleExec_.contains(reviewer) && !roleRunning(reviewer)) {
      runSeniorTurn(i);
      return;
    }
  }
  // 2) Resume Working tickets with no live owner execution.
  for (int i = 0; i < project_.tickets.size(); ++i) {
    Ticket& ticket = project_.tickets[i];
    if (ticket.status != TicketStatus::Working) continue;
    const QString owner = effectiveRoleId(ticket);
    if (owner.isEmpty() || roleById(owner) == nullptr) continue;
    if (!roleExec_.contains(owner) && !roleRunning(owner)) {
      runOwnerTurn(i);
      return;
    }
  }
  // 3) Start ready Waiting tickets respecting dependencies, owner availability,
  // file-set overlap, and max concurrency.
  int activeOwners = 0;
  for (auto it = roleExec_.constBegin(); it != roleExec_.constEnd(); ++it)
    if (it->phase == Phase::OwnerWork) ++activeOwners;
  for (int i = 0; i < project_.tickets.size() && activeOwners < maxC; ++i) {
    Ticket& ticket = project_.tickets[i];
    if (ticket.status != TicketStatus::Waiting) continue;
    bool depsReady = true;
    for (const QString& dep : ticket.dependencies) {
      const int depIndex = ticketIndex(dep);
      if (depIndex < 0 || project_.tickets.at(depIndex).status != TicketStatus::Done) {
        depsReady = false;
        break;
      }
    }
    if (!depsReady) continue;
    const QString owner = effectiveRoleId(ticket);
    if (owner.isEmpty() || !roleById(owner)) {
      ticket.status = TicketStatus::Blocked;
      ticket.blockedReason = QStringLiteral("Owner role no longer exists");
      ticket.activity = ticket.blockedReason;
      ticket.updatedAt = QDateTime::currentDateTime();
      recordActivity(QStringLiteral("%1 blocked — %2").arg(ticket.id, ticket.blockedReason));
      persist();
      emit boardChanged();
      continue;
    }
    if (roleExec_.contains(owner) || roleRunning(owner)) continue;
    bool overlap = false;
    if (!ticket.files.isEmpty()) {
      for (const Ticket& other : project_.tickets) {
        if (&other == &ticket) continue;
        if (other.status != TicketStatus::Working) continue;
        for (const QString& f : ticket.files)
          if (other.files.contains(f)) { overlap = true; break; }
        if (overlap) break;
      }
    }
    if (overlap) continue;
    runOwnerTurn(i);
    ++activeOwners;
    // runOwnerTurn may have completed synchronously (e.g. missing role); re-scan.
    if (activeOwners >= maxC) break;
  }
  // 4) Nothing open: run acceptance checks / finish iteration.
  bool openWork = false;
  for (const Ticket& t : project_.tickets)
    if (t.status == TicketStatus::Waiting || t.status == TicketStatus::Working
        || t.status == TicketStatus::Review)
      openWork = true;
  if (!openWork && !hasAnyExecution()) finishWorkIteration();
}

void TeamRunner::runOwnerTurn(int index)
{
  if (index < 0 || index >= project_.tickets.size()) return;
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
    scheduleReadyTickets();
    return;
  }
  if (roleExec_.contains(roleId)) return;
  ticket.nudges = 0;
  ticket.attempts += 1;
  ticket.status = TicketStatus::Working;
  ticket.blockedReason.clear();
  ticket.waitingOn.clear();
  ticket.activity = ticket.attempts > 1
      ? (autonomousRetry_ ? QStringLiteral("Reworking (attempt %1)…").arg(ticket.attempts)
                          : QStringLiteral("Reworking (attempt %1 of 3)…").arg(ticket.attempts))
      : QStringLiteral("Working…");
  QString content = QStringLiteral("Ticket %1: %2\nGoal: %3\n")
                        .arg(ticket.id, ticket.title, ticket.goal.isEmpty() ? ticket.title : ticket.goal);
  if (!ticket.files.isEmpty()) content += QStringLiteral("Files: %1\n").arg(ticket.files.join(QStringLiteral(", ")));
  if (!ticket.check.isEmpty() && ticket.check.compare(QStringLiteral("none"), Qt::CaseInsensitive) != 0)
    content += QStringLiteral("Check: %1\n").arg(ticket.check);
  if (!ticket.feedback.isEmpty()) content += QStringLiteral("\nFeedback / exact failure output:\n") + ticket.feedback + QLatin1Char('\n');
  ticket.feedback.clear();
  content += QStringLiteral(
      "\nImplement this ticket in the workspace. Run the check command if given. "
      "If the MCP tool `submit_result` is available, call it once with the result fields below, then end your turn. "
      "Otherwise finish with a fenced JSON block (the enforced completion protocol):\n"
      "```json\n{\"tool\":\"submit_result\",\"status\":\"done\",\"summary\":\"...\",\"files\":[\"path\"],\"evidence\":\"diff/check details\"}\n```\n"
      "Use status 'no_change_needed' ONLY when a passing check proves no change was needed. "
      "The application verifies the actual diff and runs the check itself.");
  if (const Role* role = roleById(roleId))
    recordActivity(QStringLiteral("%1 started %2: %3").arg(role->name, ticket.id, ticket.title));
  project_.waitingReason = QStringLiteral("%1 is working on %2").arg(ticket.owner, ticket.id);
  persist();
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
  if (!startTurn(roleId, content, QStringLiteral("agent"), Phase::OwnerWork, ticket.id)) {
    if (autonomousRetry_) {
      ticket.status = TicketStatus::Working;
      ticket.activity = QStringLiteral("Owner busy — auto-retrying");
      persist();
      emit boardChanged();
      scheduleAutonomousRetry(roleId, Phase::OwnerWork, ticket.id, QStringLiteral("owner busy"));
      return;
    }
    ticket.status = TicketStatus::Failed;
    ticket.blockedReason = QStringLiteral("Could not start the owner agent");
    ticket.activity = ticket.blockedReason;
    ticket.updatedAt = QDateTime::currentDateTime();
    recordActivity(QStringLiteral("%1 failed — %2").arg(ticket.id, ticket.blockedReason));
    persist();
    emit boardChanged();
    scheduleReadyTickets();
  }
}

void TeamRunner::runSeniorTurn(int index)
{
  if (index < 0 || index >= project_.tickets.size()) return;
  Ticket& ticket = project_.tickets[index];
  ticket.updatedAt = QDateTime::currentDateTime();
  QString reviewerId = pickReviewer(ticket);
  if (reviewerId.isEmpty() && autonomousRetry_) {
    const QString creator = effectiveRoleId(ticket);
    const QString parent = creator.isEmpty() ? QStringLiteral("pm") : creator;
    QString baseName = QStringLiteral("Reviewer");
    for (int n = 2; ; ++n) {
      bool exists = false;
      for (const Role& r : roles())
        if (r.name.compare(baseName, Qt::CaseInsensitive) == 0) exists = true;
      if (!exists) break;
      baseName = QStringLiteral("Reviewer %1").arg(n);
    }
    reviewerId = createBot(baseName, RoleKind::Senior,
                           QStringLiteral("You review completed tickets against locked acceptance checks. "
                                          "Approve only with concrete evidence; otherwise request changes."),
                           QString(), parent, parent);
    if (!reviewerId.isEmpty()) postSystemChat(QStringLiteral("No reviewer available — created %1 sub-bot for %2").arg(baseName, ticket.id));
  }
  if (reviewerId.isEmpty()) {
    ticket.status = TicketStatus::Blocked;
    ticket.blockedReason = QStringLiteral("No reviewer available");
    ticket.activity = QStringLiteral("Needs reviewer");
    ticket.waitingOn.clear();
    recordActivity(QStringLiteral("%1 blocked — no reviewer available").arg(ticket.id));
    persist();
    emit boardChanged();
    emit notifyUser(QStringLiteral("No reviewer available for %1").arg(ticket.id));
    scheduleReadyTickets();
    return;
  }
  if (roleExec_.contains(reviewerId)) return;
  QString reviewerName;
  for (const Role& r : roles()) if (r.id == reviewerId) { reviewerName = r.name; break; }
  ticket.status = TicketStatus::Review;
  ticket.reviewerRoleId = reviewerId;
  ticket.reviewStartedAt = QDateTime::currentDateTime();
  ticket.blockedReason.clear();
  ticket.waitingOn = reviewerId;
  ticket.nudges = 0;
  ticket.activity = QStringLiteral("%1 is reviewing").arg(reviewerName.isEmpty() ? reviewerId : reviewerName);
  QString checkText = ticket.checkOutput;
  if (checkText.isEmpty()) {
    QString out;
    if (executeCheckCommand(ticket.check, &out)) checkText = QStringLiteral("PASS\n") + out;
    else checkText = QStringLiteral("FAIL\n") + out;
  }
  const QString content = QStringLiteral(
      "Review ticket %1 (%2) implemented by %3.\nGoal: %4\nCheck: %5\n\n"
      "Owner summary:\n%6\n\nActual diff:\n%7\n\nCheck result / output:\n%8\n\n"
      "If the MCP tool `submit_review` is available, call it once with the verdict fields below, then end "
      "your turn. Otherwise reply with ONE fenced JSON block and nothing else:\n"
      "```json\n{\"tool\":\"submit_review\",\"verdict\":\"approve\" or \"changes\","
      "\"reasons\":\"...\",\"evidence\":[\"...\"]}\n```\n"
      "Approve only if the diff and passing check prove the goal; otherwise verdict 'changes'.")
      .arg(ticket.id, ticket.title, ticket.owner,
           ticket.goal.isEmpty() ? ticket.title : ticket.goal,
           ticket.check.isEmpty() ? QStringLiteral("none") : ticket.check,
           ticket.summary.isEmpty() ? QStringLiteral("(no summary)") : ticket.summary,
           ticket.diff.isEmpty() ? QStringLiteral("(no diff)") : ticket.diff.left(24000),
           checkText.left(8000));
  recordActivity(QStringLiteral("%1 → %2: review of %3")
                     .arg(ticket.owner.section(QStringLiteral(" - "), 0, 0),
                          reviewerName.isEmpty() ? reviewerId : reviewerName, ticket.id));
  project_.waitingReason = QStringLiteral("%1 is reviewing %2").arg(reviewerName, ticket.id);
  persist();
  emit boardChanged();
  if (!startTurn(reviewerId, content, QStringLiteral("ask"), Phase::SeniorReview, ticket.id)) {
    ticket.status = TicketStatus::Blocked;
    ticket.blockedReason = QStringLiteral("Reviewer unavailable — review pending");
    ticket.activity = ticket.blockedReason;
    ticket.updatedAt = QDateTime::currentDateTime();
    recordActivity(QStringLiteral("%1 blocked — %2").arg(ticket.id, ticket.blockedReason));
    persist();
    emit boardChanged();
    if (autonomousRetry_) {
      scheduleAutonomousRetry(reviewerId, Phase::SeniorReview, ticket.id,
                              QStringLiteral("reviewer busy or unavailable"));
      return;
    }
    scheduleReadyTickets();
  }
}

QString TeamRunner::pickReviewer(const Ticket& ticket) const
{
  const QString owner = effectiveRoleId(ticket);
  const QVector<Role> all = roles();
  for (const Role& role : all) {
    if (!role.active) continue;
    if (role.kind == RoleKind::Senior && role.id != owner) return role.id;
  }
  for (const Role& role : all) {
    if (!role.active || role.id == owner) continue;
    if (role.kind == RoleKind::Lead || role.kind == RoleKind::Manager) return role.id;
  }
  for (const Role& role : all) {
    if (role.active && role.id != owner) return role.id;
  }
  return {};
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
  roleExec_.clear();
  for (auto it = agents_.begin(); it != agents_.end(); ++it) {
    RoleAgent& a = it.value();
    a.currentRequestId.clear();
    a.streaming.clear();
    a.pendingNotes.clear();
    a.extraLog.clear();
    a.activity = QStringLiteral("Idle");
    a.changesBeforeTurn = 0;
    a.lastActivityAt = 0;
    a.lastContextEventCount = 0;
    a.lastNoteCount = 0;
    a.pendingReplyToId.clear();
    a.pendingDirectReply = false;
  }
}

bool TeamRunner::executeTeamDirective(const QString& roleId, const QString& name,
                                      const QJsonObject& args, QString* message)
{
  auto setMsg = [message](const QString& text) { if (message) *message = text; };
  if (name == QStringLiteral("render_ui")) {
    const GenUiSpec spec = parseGenUiSpec(args);
    if (!spec.valid) {
      setMsg(QStringLiteral("render_ui requires a valid UI type/title/items spec."));
      return false;
    }
    const QString id = renderUi(args, roleId);
    if (id.isEmpty()) {
      setMsg(QStringLiteral("render_ui could not render this UI card."));
      return false;
    }
    setMsg(QStringLiteral("UI card rendered in the team chat."));
    return true;
  }
  if (name == QStringLiteral("create_bot")) {
    const QString botName = args.value(QStringLiteral("name")).toString().trimmed();
    const QString prompt = args.value(QStringLiteral("prompt")).toString().trimmed();
    if (botName.isEmpty() || prompt.isEmpty()) {
      setMsg(QStringLiteral("create_bot requires a unique name and a non-empty prompt."));
      return false;
    }
    const QString kindText = args.value(QStringLiteral("kind")).toString().trimmed().toLower();
    RoleKind kind = RoleKind::Junior;
    if (kindText == QStringLiteral("senior") || kindText == QStringLiteral("reviewer")) kind = RoleKind::Senior;
    else if (kindText == QStringLiteral("lead")) kind = RoleKind::Lead;
    else if (kindText == QStringLiteral("manager") || kindText == QStringLiteral("pm")) kind = RoleKind::Manager;
    const QString id = createBot(botName, kind, prompt, args.value(QStringLiteral("model")).toString(),
                                 roleId, roleId);
    if (id.isEmpty()) {
      setMsg(QStringLiteral("create_bot failed: a bot with that name already exists or the prompt is empty."));
      return false;
    }
    setMsg(QStringLiteral("Created sub-bot %1 (id %2). It is now in the team chat and sidebar.").arg(botName, id));
    return true;
  }
  if (name == QStringLiteral("message_bot")) {
    const QString toKey = args.value(QStringLiteral("to")).toString().trimmed();
    QString text = args.value(QStringLiteral("text")).toString().trimmed();
    if (text.isEmpty()) text = args.value(QStringLiteral("message")).toString().trimmed();
    if (toKey.isEmpty() || text.isEmpty()) {
      setMsg(QStringLiteral("message_bot requires 'to' and 'text'."));
      return false;
    }
    QString targetId;
    for (const Role& role : roles()) {
      if (role.id == toKey || role.name.compare(toKey, Qt::CaseInsensitive) == 0) {
        targetId = role.id;
        break;
      }
    }
    if (targetId.isEmpty()) {
      setMsg(QStringLiteral("message_bot could not find bot '%1'.").arg(toKey));
      return false;
    }
    if (!sendBotMessage(roleId, targetId, text, args.value(QStringLiteral("replyTo")).toString())) {
      setMsg(QStringLiteral("message_bot could not deliver the message."));
      return false;
    }
    setMsg(QStringLiteral("Message delivered to %1.").arg(roleNameFor(targetId)));
    return true;
  }
  setMsg(QStringLiteral("Unknown Team directive: %1").arg(name));
  return false;
}

void TeamRunner::processInlineDirectives(const QString& roleId, const QString& reply)
{
  if (reply.trimmed().isEmpty() || !hasProject_) return;
  static const QRegularExpression fence(
      QStringLiteral("```(?:[A-Za-z0-9_-]+)?\\s*\\n([\\s\\S]*?)```"));
  for (const QRegularExpressionMatch& match : fence.globalMatch(reply)) {
    const QJsonDocument doc = QJsonDocument::fromJson(match.captured(1).trimmed().toUtf8());
    if (!doc.isObject()) continue;
    const QJsonObject obj = doc.object();
    QString tool = obj.value(QStringLiteral("tool")).toString();
    if (tool.isEmpty() && genUiLooksLikeSpec(obj)) tool = QStringLiteral("render_ui");
    if (tool != QStringLiteral("render_ui") && tool != QStringLiteral("create_bot")
        && tool != QStringLiteral("message_bot"))
      continue;
    const QString key = tool + QLatin1Char('|')
        + QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    if (bridgeDirectiveSignatures_.value(roleId).contains(key)) continue;
    QString msg;
    if (executeTeamDirective(roleId, tool, obj, &msg)) {
      bridgeDirectiveSignatures_[roleId].insert(key);
      recordActivity(QStringLiteral("%1 used %2").arg(roleNameFor(roleId), tool));
    }
  }
}

void TeamRunner::syncRolesAfterPmCreate(const QVector<Role>& before, const QVector<Role>& after,
                                        const QString& creatorId)
{
  QSet<QString> oldIds;
  for (const Role& r : before) oldIds.insert(r.id);
  QVector<Role> updated = after;
  bool changed = false;
  for (Role& r : updated) {
    if (r.id == QStringLiteral("pm")) continue;
    if (!oldIds.contains(r.id)) {
      if (r.parentId.isEmpty()) r.parentId = creatorId;
      if (r.createdBy.isEmpty() || r.createdBy == QStringLiteral("user")) r.createdBy = creatorId;
      if (r.modelId.isEmpty()) {
        if (const Role* parent = roleById(creatorId); parent && !parent->modelId.isEmpty()) {
          r.modelId = parent->modelId;
          r.modelLabel = parent->modelLabel;
        }
      }
      if (r.modelLabel.isEmpty()) r.modelLabel = r.modelId;
      appendChatEvent(QStringLiteral("bot-created"), creatorId, roleNameFor(creatorId), r.id,
                      QStringLiteral("created %1 bot %2").arg(roleKindName(r.kind), r.name),
                      QStringLiteral("general"),
                      QJsonObject{{QStringLiteral("botId"), r.id}, {QStringLiteral("name"), r.name}});
      recordActivity(QStringLiteral("%1 created %2 bot %3").arg(roleNameFor(creatorId), roleKindName(r.kind), r.name));
      changed = true;
    } else if (const Role* old = findRole(before, r.id)) {
      if (old->prompt != r.prompt || old->active != r.active) changed = true;
    }
  }
  if (!changed) return;
  RoleStore::save(updated);
  syncRoles(updated);
  persist();
  emit boardChanged();
}

void TeamRunner::scheduleAutonomousRetry(const QString& roleId, Phase phase, const QString& ticketId,
                                         const QString& reason)
{
  if (!autonomousRetry_ || !hasProject_ || paused_) return;
  const QString key = roleId + QLatin1Char('|') + QString::number(int(phase)) + QLatin1Char('|') + ticketId;
  if (autonomousRetryPending_.contains(key)) return;
  const int attempt = ++autonomousRetryCounts_[key];
  autonomousRetryPending_.insert(key);
  const int delay = qMin(15000, 500 * (1 << qMin(attempt - 1, 5)));
  if (RoleAgent* a = agent(roleId))
    a->activity = QStringLiteral("Auto-retrying after failure (attempt %1)…").arg(attempt);
  postSystemChat(QStringLiteral("%1 failed (%2) — auto-retrying in %3s (attempt %4)")
                     .arg(roleNameFor(roleId), reason.left(120)).arg(delay / 1000).arg(attempt));
  recordActivity(QStringLiteral("%1 auto-retry %2 after: %3").arg(roleNameFor(roleId)).arg(attempt).arg(reason.left(120)));
  persist();
  emit boardChanged();
  emit chatChanged(roleId);
  const quint64 generation = projectGeneration_;
  const QPointer<TeamRunner> alive(this);
  QTimer::singleShot(delay, this, [alive, roleId, phase, ticketId, key, generation] {
    if (!alive) return;
    alive->autonomousRetryPending_.remove(key);
    if (!alive->hasProject_ || alive->projectGeneration_ != generation || alive->paused_) return;
    if (alive->roleExec_.contains(roleId) || alive->roleRunning(roleId)) return;
    switch (phase) {
    case Phase::LeadPlan:
      alive->makePlan();
      break;
    case Phase::OwnerWork: {
      const int idx = alive->ticketIndex(ticketId);
      if (idx >= 0) {
        Ticket& ticket = alive->project_.tickets[idx];
        if (ticket.status == TicketStatus::Failed
            || ticket.status == TicketStatus::Blocked) {
          ticket.status = TicketStatus::Working;
          ticket.attempts = 0;
          ticket.blockedReason.clear();
        }
        alive->runOwnerTurn(idx);
      }
      break;
    }
    case Phase::SeniorReview: {
      const int idx = alive->ticketIndex(ticketId);
      if (idx >= 0) {
        alive->project_.tickets[idx].status = TicketStatus::Review;
        alive->project_.tickets[idx].attempts = qMin(alive->project_.tickets[idx].attempts, 1);
        alive->project_.tickets[idx].blockedReason.clear();
        alive->runSeniorTurn(idx);
      }
      break;
    }
    case Phase::PmReplan: {
      const QString prompt = alive->lastPmReplanPrompt_;
      if (!prompt.isEmpty()) {
        alive->project_.stopReason.clear();
        alive->project_.waitingReason = QStringLiteral("PM replanning");
        alive->startTurn(QStringLiteral("pm"), prompt, QStringLiteral("ask"), Phase::PmReplan);
      }
      break;
    }
    case Phase::DirectChat: {
      const QString prompt = alive->directRetryPrompts_.value(roleId);
      if (!prompt.isEmpty()) alive->startTurn(roleId, prompt, QStringLiteral("ask"), Phase::DirectChat);
      break;
    }
    default:
      break;
    }
  });
}

void TeamRunner::resumeNextRunningProject()
{
  if (!hasProject_) return;
  for (const TeamProject& candidate : projects_) {
    if (candidate.id == project_.id || candidate.stage != 1) continue;
    const QString id = candidate.id;
    QTimer::singleShot(0, this, [this, id] {
      if (hasProject_ && stage_ == 3) openProject(id);
    });
    return;
  }
}

bool TeamRunner::handleBridgeTool(const QString& roleId, const QString& sessionId,
                                  const QString& name, const QJsonObject& args,
                                  const lazycoder::AgentLoop::BridgeDone& done)
{
  if (name != QStringLiteral("plan_tickets") && name != QStringLiteral("submit_result")
      && name != QStringLiteral("submit_review") && name != QStringLiteral("render_ui")
      && name != QStringLiteral("create_bot") && name != QStringLiteral("message_bot"))
    return false; // not ours: let AgentLoop route it normally

  const auto reject = [&done](const QString& message) {
    if (done) done(message, false);
    return true;
  };
  RoleAgent* a = agent(roleId);
  if (!a) return reject(QStringLiteral("Team role session not found."));
  if (!a->sessionId.isEmpty() && !sessionId.isEmpty() && a->sessionId != sessionId)
    return reject(QStringLiteral("This tool belongs to a different Team role session."));

  const auto execIt = roleExec_.constFind(roleId);
  if (execIt == roleExec_.constEnd())
    return reject(QStringLiteral("No Team phase is active for this role."));
  if (name == QStringLiteral("render_ui") || name == QStringLiteral("create_bot")
      || name == QStringLiteral("message_bot")) {
    QString message;
    const bool ok = executeTeamDirective(roleId, name, args, &message);
    if (ok) {
      const QString key = name + QLatin1Char('|')
          + QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact));
      bridgeDirectiveSignatures_[roleId].insert(key);
    }
    if (done) done(message, ok);
    return true;
  }
  const Phase phase = execIt->phase;
  QString expected;
  switch (phase) {
    case Phase::LeadPlan: expected = QStringLiteral("plan_tickets"); break;
    case Phase::OwnerWork: expected = QStringLiteral("submit_result"); break;
    case Phase::SeniorReview: expected = QStringLiteral("submit_review"); break;
    default: break;
  }
  if (expected.isEmpty())
    return reject(QStringLiteral("The %1 tool is not available during this Team phase.").arg(name));
  if (name != expected)
    return reject(QStringLiteral("The %1 tool cannot be used in this Team phase; use %2 instead.")
                      .arg(name, expected));

  QJsonObject payload = args;
  payload[QStringLiteral("tool")] = name;
  const QString fenced = QStringLiteral("```json\n")
      + QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Compact))
      + QStringLiteral("\n```");

  QString problem;
  QString acknowledgement;
  if (name == QStringLiteral("plan_tickets")) {
    const QVector<Ticket> parsed = parsePlanTickets(fenced, roles(), &problem);
    if (parsed.isEmpty()) {
      if (problem.isEmpty()) problem = QStringLiteral("no tickets were provided");
    } else {
      acknowledgement = QStringLiteral("Plan accepted (%1 ticket(s) recorded by the application). "
                                       "Do not call more tools; end your turn with a brief summary.")
                            .arg(parsed.size());
    }
  } else if (name == QStringLiteral("submit_result")) {
    const OwnerSubmission parsed = parseOwnerSubmission(fenced);
    if (!parsed.parsed) problem = parsed.parseError;
    else acknowledgement = QStringLiteral("Submission accepted for application verification. "
                                         "Do not call more tools; end your turn now.");
  } else {
    const SeniorVerdict parsed = parseSeniorVerdict(fenced);
    if (!parsed.parsed)
      problem = QStringLiteral("submit_review requires verdict 'approve' or 'changes', non-empty "
                               "reasons, and at least one evidence entry");
    else acknowledgement = QStringLiteral("Review verdict accepted by the application. "
                                          "Do not call more tools; end your turn now.");
  }
  if (!problem.isEmpty())
    return reject(QStringLiteral("%1 rejected: %2. Fix the arguments and call %1 again.")
                      .arg(name, problem));

  bridgeToolResults_.insert(roleId, payload);
  recordActivity(QStringLiteral("%1 submitted %2 through the Team tool").arg(a->role.name, name));
  if (done) done(acknowledgement, true);
  return true;
}

QString TeamRunner::structuredReplyFor(const QString& roleId, const QString& toolName,
                                       const QString& fallback) const
{
  const auto it = bridgeToolResults_.constFind(roleId);
  if (it == bridgeToolResults_.constEnd()) return fallback;
  if (it->value(QStringLiteral("tool")).toString() != toolName) return fallback;
  return QStringLiteral("```json\n")
      + QString::fromUtf8(QJsonDocument(*it).toJson(QJsonDocument::Compact)) + QStringLiteral("\n```");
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
  auto execIt = roleExec_.find(roleId);
  if (execIt == roleExec_.end() || execIt->requestId != requestId) {
    a->currentRequestId.clear();
    a->streaming.clear();
    emit chatChanged(roleId);
    return;
  }
  const RoleExecution exec = *execIt;
  roleExec_.erase(execIt);
  a->currentRequestId.clear();
  a->streaming.clear();
  a->lastActivityAt = QDateTime::currentMSecsSinceEpoch();
  if (a->loop && !a->sessionId.isEmpty()) {
    a->loop->setGoalArmed(a->sessionId, false);
    a->loop->cancelGoalWakeup(a->sessionId);
  }
  if (Session* session = store_->find(a->sessionId); session && session->hasGoal)
    store_->clearGoal(a->sessionId);
  const Phase phase = exec.phase;
  const QString ticketId = exec.ticketId;
  const bool wasInterrupt = interruptRequested_;
  interruptRequested_ = false;
  if (ok && !aborted) processInlineDirectives(roleId, lastAssistantText(a->sessionId));
  const QPointer<TeamRunner> aliveGuard(this);
  const quint64 guardGeneration = projectGeneration_;
  auto directReplyGuard = qScopeGuard([this, roleId, phase, aliveGuard, guardGeneration] {
    if (phase == Phase::DirectChat) return;
    RoleAgent* owner = agent(roleId);
    if (!owner || !owner->pendingDirectReply || paused_) return;
    if (roleExec_.contains(roleId) || roleRunning(roleId)) return;
    owner->pendingDirectReply = false;
    const QString prompt = QStringLiteral("You were tagged while working. Reply briefly to the message in your shared context.");
    QTimer::singleShot(0, this, [aliveGuard, roleId, prompt, guardGeneration] {
      if (!aliveGuard || !aliveGuard->hasProject_ || aliveGuard->projectGeneration_ != guardGeneration
          || aliveGuard->paused_)
        return;
      if (!aliveGuard->roleExec_.contains(roleId) && !aliveGuard->roleRunning(roleId))
        aliveGuard->startTurn(roleId, prompt, QStringLiteral("ask"), Phase::DirectChat);
    });
  });
  Q_UNUSED(directReplyGuard);

  auto sendCorrection = [&](const QString& prompt, Phase p, const QString& tid) {
    // Defer until the loop has fully cleared its running state. Aborted
    // engine processes can take a moment to be reaped, so retry briefly.
    auto retry = std::make_shared<std::function<void(int)>>();
    const quint64 generation = projectGeneration_;
    *retry = [this, roleId, prompt, p, tid, retry, generation](int attempt) {
      if (!hasProject_ || projectGeneration_ != generation || roleExec_.contains(roleId)) return;
      if (startTurn(roleId, prompt, QStringLiteral("ask"), p, tid)) return;
      if (attempt < 80) {
        QTimer::singleShot(50, this, [retry, attempt] { (*retry)(attempt + 1); });
      }
    };
    QTimer::singleShot(0, this, [retry] { (*retry)(0); });
    return true;
  };
  auto failAttemptAndRetryOrFail = [&](int index, const QString& reason, const QString& activity) {
    if (index < 0) return;
    Ticket& ticket = project_.tickets[index];
    ticket.feedback = reason;
    ticket.updatedAt = QDateTime::currentDateTime();
    if (autonomousRetry_ && !paused_) {
      ticket.status = TicketStatus::Working;
      ticket.activity = QStringLiteral("Auto-retrying after failure (attempt %1)…").arg(ticket.attempts);
      ticket.blockedReason.clear();
      ticket.waitingOn.clear();
      recordActivity(QStringLiteral("%1 attempt %2 failed — auto-retrying").arg(ticket.id).arg(ticket.attempts));
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      scheduleAutonomousRetry(roleId, Phase::OwnerWork, ticketId, reason);
      return;
    }
    if (ticket.attempts < 3) {
      ticket.status = TicketStatus::Working;
      ticket.activity = activity;
      recordActivity(QStringLiteral("%1 attempt %2 failed — retrying owner").arg(ticket.id).arg(ticket.attempts));
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      runOwnerTurn(index);
      return;
    }
    ticket.status = TicketStatus::Failed;
    ticket.blockedReason = QStringLiteral("Failed after 3 attempts: ") + reason.left(360);
    ticket.activity = ticket.blockedReason;
    ticket.waitingOn.clear();
    recordActivity(QStringLiteral("%1 failed — %2").arg(ticket.id, ticket.blockedReason));
    persist();
    emit boardChanged();
    emit chatChanged(roleId);
    emit notifyUser(QStringLiteral("%1 failed: %2").arg(ticket.id, ticket.blockedReason.left(160)));
  };

  switch (phase) {
  case Phase::LeadPlan: {
    if (aborted) {
      if (paused_) {
        a->activity = QStringLiteral("Planning paused");
        project_.waitingReason = QStringLiteral("Tech lead planning paused");
        persist();
        emit boardChanged();
        emit chatChanged(roleId);
        return;
      }
      if (autonomousRetry_) {
        project_.waitingReason = QStringLiteral("Tech lead planning interrupted — auto-retrying");
        persist();
        emit boardChanged();
        emit chatChanged(roleId);
        scheduleAutonomousRetry(roleId, Phase::LeadPlan, QString(), QStringLiteral("planning interrupted"));
        return;
      }
      if (planRetries_ < 2) {
        planRetries_ += 1;
        sendCorrection(QStringLiteral("Continue planning. Call the plan_tickets MCP tool if available, "
                                      "otherwise reply with ONE fenced JSON plan_tickets block."),
                       Phase::LeadPlan, QString());
        emit chatChanged(roleId);
        return;
      }
      project_.stopReason = QStringLiteral("Tech lead planning was interrupted");
      recordActivity(project_.stopReason);
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      return;
    }
    if (!ok) {
      if (autonomousRetry_) {
        postPmSystemCard(QStringLiteral("Plan request failed: %1 — auto-retrying.").arg(error));
        project_.waitingReason = QStringLiteral("Tech lead planning failed — auto-retrying");
        persist();
        emit boardChanged();
        emit chatChanged(roleId);
        scheduleAutonomousRetry(roleId, Phase::LeadPlan, QString(), error);
        return;
      }
      if (planNudges_ < 3) {
        ++planNudges_;
        const QString prompt = QStringLiteral("Planning failed: %1\nCall the plan_tickets MCP tool if available; "
                                              "otherwise reply with ONLY one fenced JSON plan_tickets block.")
                                   .arg(error.isEmpty() ? QStringLiteral("turn failed") : error);
        postPmSystemCard(QStringLiteral("Plan request failed: %1").arg(error));
        if (sendCorrection(prompt, Phase::LeadPlan, QString())) return;
      }
      project_.stopReason = QStringLiteral("Tech lead planning failed: %1").arg(error);
      recordActivity(project_.stopReason);
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      return;
    }
    const QString reply = structuredReplyFor(roleId, QStringLiteral("plan_tickets"),
                                             lastAssistantText(a->sessionId));
    QString parseError;
    QVector<Ticket> parsed = parsePlanTickets(reply, roles(), &parseError);
    if (parsed.isEmpty()) {
      if (planNudges_ < 3) {
        ++planNudges_;
        const QString prompt = QStringLiteral(
            "Your plan could not be parsed by the application: %1\n"
            "Call the `plan_tickets` MCP tool if it is available; otherwise reply with ONLY one "
            "fenced JSON block in this exact shape:\n"
            "```json\n{\"tool\":\"plan_tickets\",\"tickets\":[{\"id\":\"T1\",\"title\":\"...\","
            "\"goal\":\"...\",\"files\":[\"path\"],\"dependencies\":[],\"check\":\"command or none\","
            "\"owner\":\"role name or id\"}]}\n```").arg(parseError);
        postPmSystemCard(QStringLiteral("Plan parse error: %1").arg(parseError));
        recordActivity(QStringLiteral("Plan parse error (nudge %1 of 3): %2").arg(planNudges_).arg(parseError));
        if (sendCorrection(prompt, Phase::LeadPlan, QString())) {
          persist();
          emit boardChanged();
          emit chatChanged(roleId);
          return;
        }
      }
      if (autonomousRetry_) {
        planNudges_ = 0;
        project_.waitingReason = QStringLiteral("Tech lead plan parse failed — auto-retrying");
        postPmSystemCard(QStringLiteral("Plan parse error: %1 — auto-retrying.").arg(parseError));
        persist();
        emit boardChanged();
        emit chatChanged(roleId);
        scheduleAutonomousRetry(roleId, Phase::LeadPlan, QString(), parseError);
        return;
      }
      project_.stopReason = QStringLiteral("Tech lead plan could not be parsed after 3 nudges: %1").arg(parseError);
      project_.waitingReason = project_.stopReason;
      recordActivity(project_.stopReason);
      emit notifyUser(project_.stopReason);
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      return;
    }
    project_.tickets = parsed;
    project_.iteration = 0;
    project_.noImproveIterations = 0;
    stage_ = 0;
    planNudges_ = 0;
    planRetries_ = 0;
    a->activity = QStringLiteral("Idle");
    recordActivity(QStringLiteral("%1 planned %2 ticket(s)").arg(a->role.name).arg(parsed.size()));
    project_.timeline.append(QStringLiteral("%1: %2 planned %3 tickets")
                                 .arg(QDateTime::currentDateTime().toString(Qt::ISODate), a->role.name)
                                 .arg(parsed.size()));
    renderUi(genUiSpecToJson(genUiBoardSpec(parsed, QStringLiteral("Plan board — %1").arg(project_.name))),
             roleId);
    emit notifyUser(QStringLiteral("Plan ready: %1 ticket(s). Approve to start the team.").arg(parsed.size()));
    persist();
    emit boardChanged();
    emit chatChanged(roleId);
    if (autonomousRetry_ && stage_ == 0 && !paused_) {
      QTimer::singleShot(0, this, [this] {
        if (hasProject_ && stage_ == 0 && !paused_) approveAndStart();
      });
    }
    return;
  }
  case Phase::OwnerWork: {
    const int index = ticketIndex(ticketId);
    if (index < 0) { emit chatChanged(roleId); return; }
    Ticket& ticket = project_.tickets[index];
    const QString assistantReply = lastAssistantText(a->sessionId);
    const QString reply = structuredReplyFor(roleId, QStringLiteral("submit_result"), assistantReply);
    ticket.summary = assistantReply.left(20000);
    ticket.diff = collectDiff(a->sessionId, a->changesBeforeTurn);
    ticket.updatedAt = QDateTime::currentDateTime();
    ticket.lastOutputAt = ticket.updatedAt;
    if (aborted) {
      if (paused_) {
        ticket.status = TicketStatus::Waiting;
        ticket.activity = QStringLiteral("Paused while working");
        ticket.blockedReason.clear();
        ticket.waitingOn.clear();
        project_.waitingReason = QStringLiteral("Paused while working on %1").arg(ticket.id);
        recordActivity(QStringLiteral("%1 paused while working").arg(ticket.id));
        persist();
        emit boardChanged();
        emit chatChanged(roleId);
        return;
      }
      if (autonomousRetry_) {
        ticket.status = TicketStatus::Working;
        ticket.feedback = wasInterrupt
            ? QStringLiteral("The previous attempt was interrupted by the user; retry it now.")
            : QStringLiteral("The previous attempt was interrupted; retry it now.");
        ticket.activity = QStringLiteral("Interrupted — auto-resuming");
        persist();
        emit boardChanged();
        emit chatChanged(roleId);
        scheduleAutonomousRetry(roleId, Phase::OwnerWork, ticketId, QStringLiteral("owner turn interrupted"));
        return;
      }
      if (ticket.attempts < 3) {
        ticket.feedback = wasInterrupt
            ? QStringLiteral("The previous attempt was interrupted by the user; retry it now.")
            : QStringLiteral("The previous attempt was interrupted; retry it now.");
        emit boardChanged();
        emit chatChanged(roleId);
        QTimer::singleShot(0, this, [this, index] {
          if (hasProject_ && index < project_.tickets.size() && !paused_)
            runOwnerTurn(index);
        });
        return;
      }
      ticket.status = TicketStatus::Failed;
      ticket.blockedReason = QStringLiteral("Interrupted repeatedly — needs you");
      ticket.activity = ticket.blockedReason;
      ticket.waitingOn.clear();
      recordActivity(QStringLiteral("%1 failed — %2").arg(ticket.id, ticket.blockedReason));
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      scheduleReadyTickets();
      return;
    }
    if (!ok) {
      failAttemptAndRetryOrFail(index, error.isEmpty() ? QStringLiteral("Previous attempt failed.") : error,
                                QStringLiteral("Owner turn failed — retrying"));
      return;
    }
    const OwnerSubmission submission = parseOwnerSubmission(reply);
    if (!submission.parsed) {
      if (ticket.nudges < 3) {
        ticket.nudges += 1;
        ticket.feedback = QStringLiteral("The application rejected the previous reply: %1")
                              .arg(submission.parseError);
        ticket.activity = QStringLiteral("Waiting for structured submit_result (nudge %1 of 3)").arg(ticket.nudges);
        recordActivity(QStringLiteral("%1 → %2: correction nudge %3 — %4")
                           .arg(a->role.name, ticket.id).arg(ticket.nudges).arg(submission.parseError));
        project_.timeline.append(QStringLiteral("%1: nudge %2 to %3 for %4 (%5)")
                                     .arg(QDateTime::currentDateTime().toString(Qt::ISODate))
                                     .arg(ticket.nudges).arg(a->role.name, ticket.id, submission.parseError));
        const QString prompt = QStringLiteral(
            "Your previous reply was missing the required structured submission (%1).\n"
            "Do not reply with prose or just 'done'. Call the `submit_result` MCP tool if it is "
            "available; otherwise finish with exactly one fenced JSON block:\n"
            "```json\n{\"tool\":\"submit_result\",\"status\":\"done\",\"summary\":\"...\","
            "\"files\":[\"path\"],\"evidence\":\"diff/check details\"}\n```\n"
            "Then the application verifies your diff and runs the ticket check.").arg(submission.parseError);
        persist();
        emit boardChanged();
        if (!sendCorrection(prompt, Phase::OwnerWork, ticket.id)) {
          ticket.feedback = QStringLiteral("Could not send corrective continuation: %1").arg(submission.parseError);
          failAttemptAndRetryOrFail(index, ticket.feedback, QStringLiteral("Retrying after missing submission"));
        }
        emit chatChanged(roleId);
        return;
      }
      failAttemptAndRetryOrFail(index,
                                QStringLiteral("No valid submit_result after 3 nudges: %1").arg(submission.parseError),
                                QStringLiteral("Missing structured submission after 3 nudges"));
      return;
    }
    ticket.nudges = 0;
    const bool checkOk = runTicketCheck(ticket);
    if (!checkOk) {
      const QString failure = QStringLiteral("Check failed for %1:\n%2").arg(ticket.id, ticket.checkOutput);
      if (ticket.attempts < 3) {
        ticket.feedback = failure + QStringLiteral("\nFix the failure and submit a new structured result.");
        ticket.activity = QStringLiteral("Check failed — returned to owner (attempt %1 of 3)").arg(ticket.attempts);
        ticket.status = TicketStatus::Working;
        recordActivity(QStringLiteral("%1 check failed → owner retry: %2").arg(ticket.id, ticket.checkOutput.left(160)));
        persist();
        emit boardChanged();
        emit chatChanged(roleId);
        runOwnerTurn(index);
        return;
      }
      // Three attempts failed: escalate to senior with the actual failure output.
      ticket.activity = QStringLiteral("Check failed after 3 attempts — escalated to senior");
      ticket.feedback = failure;
      recordActivity(QStringLiteral("%1 check failed after 3 attempts — escalating to senior").arg(ticket.id));
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      runSeniorTurn(index);
      return;
    }
    const bool hasDiff = !ticket.diff.trimmed().isEmpty();
    const bool noChange = submission.status == QStringLiteral("no_change_needed");
    const bool checkConfigured = !ticket.check.trimmed().isEmpty()
        && ticket.check.trimmed().compare(QStringLiteral("none"), Qt::CaseInsensitive) != 0;
    const bool validNoChange = noChange && checkConfigured && checkOk;
    const bool hasEvidence = !submission.summary.isEmpty()
        && submission.summary.compare(QStringLiteral("done"), Qt::CaseInsensitive) != 0
        && submission.summary.size() >= 8;
    if ((!hasDiff && !validNoChange) || !hasEvidence) {
      const QString why = !hasDiff && !validNoChange
          ? QStringLiteral("no verifiable diff was produced (use status 'no_change_needed' only with a passing check)")
          : QStringLiteral("the summary/evidence was empty or just 'done'");
      if (ticket.nudges < 3) {
        ticket.nudges += 1;
        ticket.feedback = QStringLiteral("Completion rejected: %1. %2").arg(why, submission.parseError);
        ticket.activity = QStringLiteral("Completion rejected (nudge %1 of 3)").arg(ticket.nudges);
        recordActivity(QStringLiteral("%1 → %2: completion rejected — %3").arg(a->role.name, ticket.id, why));
        project_.timeline.append(QStringLiteral("%1: nudge %2 to %3 for %4 (%5)")
                                     .arg(QDateTime::currentDateTime().toString(Qt::ISODate))
                                     .arg(ticket.nudges).arg(a->role.name, ticket.id, why));
        const QString prompt = QStringLiteral(
            "Completion rejected by the application: %1\n"
            "Produce a real change (or prove no_change_needed with a passing check) and call the "
            "`submit_result` MCP tool if available, otherwise submit:\n"
            "```json\n{\"tool\":\"submit_result\",\"status\":\"done\",\"summary\":\"what changed\","
            "\"files\":[\"path\"],\"evidence\":\"diff/check details\"}\n```").arg(why);
        persist();
        emit boardChanged();
        if (!sendCorrection(prompt, Phase::OwnerWork, ticket.id))
          failAttemptAndRetryOrFail(index, ticket.feedback, QStringLiteral("Retrying incomplete completion"));
        emit chatChanged(roleId);
        return;
      }
      failAttemptAndRetryOrFail(index,
                                QStringLiteral("Completion rejected after 3 nudges: %1").arg(why),
                                QStringLiteral("Incomplete result after 3 nudges"));
      return;
    }
    ticket.status = TicketStatus::Review;
    ticket.activity = QStringLiteral("Waiting for review");
    ticket.waitingOn = QStringLiteral("review");
    ticket.blockedReason.clear();
    recordActivity(QStringLiteral("%1 finished %2 — check passed, waiting for review").arg(a->role.name, ticket.id));
    persist();
    emit boardChanged();
    emit chatChanged(roleId);
    runSeniorTurn(index);
    return;
  }
  case Phase::SeniorReview: {
    const int index = ticketIndex(ticketId);
    if (index < 0) { emit chatChanged(roleId); return; }
    Ticket& ticket = project_.tickets[index];
    ticket.updatedAt = QDateTime::currentDateTime();
    const QString reply = structuredReplyFor(roleId, QStringLiteral("submit_review"),
                                             lastAssistantText(a->sessionId));
    if (aborted) {
      if (paused_) {
        ticket.status = TicketStatus::Review;
        ticket.activity = QStringLiteral("Review paused");
        ticket.blockedReason.clear();
        project_.waitingReason = QStringLiteral("Review paused");
        recordActivity(QStringLiteral("%1 review paused").arg(ticket.id));
        persist();
        emit boardChanged();
        emit chatChanged(roleId);
        return;
      }
      if (autonomousRetry_) {
        ticket.activity = QStringLiteral("Review interrupted — auto-retrying");
        persist();
        emit boardChanged();
        emit chatChanged(roleId);
        scheduleAutonomousRetry(roleId, Phase::SeniorReview, ticketId, QStringLiteral("review interrupted"));
        return;
      }
      if (seniorRetries_ < 2) {
        seniorRetries_ += 1;
        ticket.activity = QStringLiteral("Review interrupted — retrying automatically");
        emit boardChanged();
        emit chatChanged(roleId);
        QTimer::singleShot(0, this, [this, index] {
          if (hasProject_ && index < project_.tickets.size() && !paused_)
            runSeniorTurn(index);
        });
        return;
      }
      ticket.status = TicketStatus::Blocked;
      ticket.blockedReason = QStringLiteral("Review interrupted repeatedly — needs you");
      ticket.activity = ticket.blockedReason;
      ticket.waitingOn.clear();
      recordActivity(QStringLiteral("%1 review blocked — %2").arg(ticket.id, ticket.blockedReason));
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      scheduleReadyTickets();
      return;
    }
    if (!ok && autonomousRetry_) {
      ticket.activity = QStringLiteral("Review call failed — auto-retrying");
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      scheduleAutonomousRetry(roleId, Phase::SeniorReview, ticketId,
                              error.isEmpty() ? QStringLiteral("review call failed") : error);
      return;
    }
    const SeniorVerdict verdict = parseSeniorVerdict(reply);
    if (!verdict.parsed) {
      if (ticket.nudges < 3) {
        ticket.nudges += 1;
        ticket.activity = QStringLiteral("Invalid structured verdict (nudge %1 of 3)").arg(ticket.nudges);
        recordActivity(QStringLiteral("%1 → %2: review verdict malformed — corrective nudge %3")
                           .arg(a->role.name, ticket.id).arg(ticket.nudges));
        project_.timeline.append(QStringLiteral("%1: nudge %2 to %3 for %4 (malformed verdict)")
                                     .arg(QDateTime::currentDateTime().toString(Qt::ISODate))
                                     .arg(ticket.nudges).arg(a->role.name, ticket.id));
        const QString prompt = QStringLiteral(
            "Your review response did not contain a valid structured verdict. Missing/invalid: %1\n"
            "Call the `submit_review` MCP tool if it is available; otherwise reply with ONLY one "
            "fenced JSON block:\n"
            "```json\n{\"tool\":\"submit_review\",\"verdict\":\"approve\" or \"changes\","
            "\"reasons\":\"...\",\"evidence\":[\"file/check evidence\"]}\n```").arg(QStringLiteral("required verdict/reasons/evidence fields"));
        persist();
        emit boardChanged();
        if (!sendCorrection(prompt, Phase::SeniorReview, ticket.id)) {
          ticket.feedback = QStringLiteral("Reviewer did not supply structured verdict; retrying owner.");
        }
        emit chatChanged(roleId);
        return;
      }
      // Three nudges without a valid verdict => non-approval.
      ticket.verdictJson = reply.left(4000);
      const QString feedback = QStringLiteral("Senior review had no valid structured verdict after 3 nudges; treated as changes requested.");
      ticket.nudges = 0;
      if (autonomousRetry_) {
        ticket.activity = QStringLiteral("Invalid review reply — auto-retrying reviewer");
        persist();
        emit boardChanged();
        emit chatChanged(roleId);
        scheduleAutonomousRetry(roleId, Phase::SeniorReview, ticketId, feedback);
        return;
      }
      if (ticket.attempts < 3) {
        ticket.feedback = feedback;
        ticket.status = TicketStatus::Working;
        ticket.waitingOn.clear();
        ticket.blockedReason.clear();
        recordActivity(QStringLiteral("%1 non-approval (malformed verdict) → rework").arg(ticket.id));
        persist();
        emit boardChanged();
        emit chatChanged(roleId);
        runOwnerTurn(index);
        return;
      }
      ticket.status = TicketStatus::Blocked;
      ticket.blockedReason = feedback;
      ticket.activity = ticket.blockedReason;
      ticket.waitingOn.clear();
      recordActivity(QStringLiteral("%1 blocked — %2").arg(ticket.id, ticket.blockedReason));
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      scheduleReadyTickets();
      return;
    }
    ticket.verdictJson = reply.left(4000);
    ticket.nudges = 0;
    if (verdict.approve) {
      const bool checkOk = ticket.checkPassed || runTicketCheck(ticket);
      if (checkOk) {
        ticket.status = TicketStatus::Done;
        ticket.activity = QStringLiteral("Approved by ") + a->role.name;
        ticket.waitingOn.clear();
        ticket.blockedReason.clear();
        ticket.updatedAt = QDateTime::currentDateTime();
        recordActivity(QStringLiteral("%1 approved %2 (evidence: %3)")
                           .arg(a->role.name, ticket.id, verdict.evidence.join(QStringLiteral("; ")).left(120)));
        project_.timeline.append(QStringLiteral("%1: %2 approved %3")
                                     .arg(QDateTime::currentDateTime().toString(Qt::ISODate), a->role.name, ticket.id));
        persist();
        postPmSystemCard(QStringLiteral("%1 done by %2").arg(ticket.id, a->role.name));
        postSystemChat(QStringLiteral("%1 done — approved by %2").arg(ticket.id, a->role.name), roleId);
        emit boardChanged();
        emit chatChanged(roleId);
        scheduleReadyTickets();
        return;
      }
    }
    const QString feedback = verdict.approve
        ? QStringLiteral("Verdict approve rejected because the application check failed:\n%1").arg(ticket.checkOutput)
        : QStringLiteral("Reasons: %1\nEvidence: %2").arg(verdict.reasons, verdict.evidence.join(QStringLiteral("; ")));
    if (ticket.attempts < 3 || autonomousRetry_) {
      if (autonomousRetry_ && ticket.attempts >= 3) ticket.attempts = 0;
      ticket.feedback = feedback;
      ticket.status = TicketStatus::Working;
      ticket.waitingOn.clear();
      ticket.blockedReason.clear();
      recordActivity(QStringLiteral("%1 requested changes on %2 → rework (attempt %3)")
                         .arg(a->role.name, ticket.id).arg(ticket.attempts));
      project_.timeline.append(QStringLiteral("%1: %2 requested changes on %3")
                                   .arg(QDateTime::currentDateTime().toString(Qt::ISODate), a->role.name, ticket.id));
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      runOwnerTurn(index);
      return;
    }
    ticket.status = TicketStatus::Blocked;
    ticket.blockedReason = QStringLiteral("Senior did not approve after 3 attempts — PM replan/split required. %1").arg(verdict.reasons.left(200));
    ticket.activity = ticket.blockedReason;
    ticket.waitingOn.clear();
    recordActivity(QStringLiteral("%1 blocked — %2").arg(ticket.id, ticket.blockedReason));
    project_.timeline.append(QStringLiteral("%1: %2 blocked %3 after 3 attempts → PM replan")
                                 .arg(QDateTime::currentDateTime().toString(Qt::ISODate), a->role.name, ticket.id));
    persist();
    emit boardChanged();
    emit chatChanged(roleId);
    if (const Role* pm = roleById(QStringLiteral("pm")); pm && roleIdReusable(pm->id)) {
      const QString prompt = QStringLiteral(
          "Ticket %1 failed after 3 attempts. Replan or split it into new tickets via an ACTIONS JSON block. "
          "Do not change locked acceptance checks.\n\nTicket: %2 — %3\nLast feedback:\n%4")
          .arg(ticket.id, ticket.title, ticket.blockedReason, verdict.reasons);
      project_.waitingReason = QStringLiteral("PM replanning failed ticket %1").arg(ticket.id);
      if (startTurn(pm->id, prompt, QStringLiteral("ask"), Phase::PmReplan)) return;
    }
    if (autonomousRetry_) {
      ticket.status = TicketStatus::Waiting;
      ticket.attempts = 0;
      ticket.blockedReason.clear();
      ticket.feedback = verdict.reasons;
      ticket.activity = QStringLiteral("Auto-requeued after review");
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      scheduleAutonomousRetry(ticket.roleId, Phase::OwnerWork, ticket.id,
                              QStringLiteral("review requested changes"));
      return;
    }
    project_.stopReason = QStringLiteral("Ticket %1 blocked after 3 attempts: %2").arg(ticket.id, ticket.blockedReason);
    project_.waitingReason = project_.stopReason;
    persist();
    emit boardChanged();
    return;
  }
  case Phase::DirectChat: {
    if (roleId == QStringLiteral("pm")) {
      if (!ok) {
        const QString msg = QStringLiteral("PM did not answer: %1").arg(error.isEmpty() ? QStringLiteral("unknown error") : error);
        postPmSystemCard(msg);
        emit notifyUser(msg);
        recordActivity(msg);
        if (autonomousRetry_) {
          a->activity = QStringLiteral("Auto-retrying after failure…");
          persist();
          emit boardChanged();
          emit chatChanged(roleId);
          scheduleAutonomousRetry(roleId, Phase::DirectChat, QString(), error);
          return;
        }
      } else {
        const QString reply = lastAssistantText(a->sessionId);
        QVector<lazycoder::team::PmAction> actions;
        QString err;
        if (!lazycoder::team::parseActions(reply, &actions, &err)) {
          const QString msg = QStringLiteral("PM response rejected: %1. No board change was made.").arg(err);
          postPmSystemCard(msg);
          recordActivity(msg);
          project_.timeline.append(QStringLiteral("%1: PM action rejected (%2)")
                                       .arg(QDateTime::currentDateTime().toString(Qt::ISODate), err));
        } else {
          QHash<QString, QString> notes;
          QStringList rejected;
          int applied = 0;
          QVector<Role> currentRoles = roles();
          const QVector<Role> beforeRoles = currentRoles;
          for (const lazycoder::team::PmAction& action : actions) {
            QString verr;
            if (!lazycoder::team::validatePmAction(action, &verr)) {
              rejected.append(QStringLiteral("%1: %2").arg(action.type, verr));
              continue;
            }
            // PM conversations must never modify worker/reviewer ticket state.
            if (action.type == QStringLiteral("create_task")
                || action.type == QStringLiteral("reassign_task")
                || action.type == QStringLiteral("force_approve")) {
              rejected.append(QStringLiteral("%1 rejected in PM chat (ticket state is controller-owned)").arg(action.type));
              continue;
            }
            if (lazycoder::team::executePmAction(action, nullptr, &currentRoles, &notes, nullptr, nullptr, false, &verr))
              ++applied;
            else
              rejected.append(QStringLiteral("%1: %2").arg(action.type, verr));
          }
          syncRolesAfterPmCreate(beforeRoles, currentRoles, QStringLiteral("pm"));
          recordActivity(QStringLiteral("PM chat: %1 action(s) applied").arg(applied));
          if (!rejected.isEmpty()) {
            const QString msg = QStringLiteral("PM actions rejected: %1").arg(rejected.join(QStringLiteral("; ")));
            postPmSystemCard(msg);
            recordActivity(msg);
          }
          persist();
          emit boardChanged();
        }
      }
    }
    if (roleId != QStringLiteral("pm")) {
      const QString replyText = lastAssistantText(a->sessionId).trimmed();
      const QString replyTo = a->pendingReplyToId;
      if (!ok) {
        if (autonomousRetry_) {
          a->activity = QStringLiteral("Auto-retrying after failure…");
          persist();
          emit boardChanged();
          emit chatChanged(roleId);
          scheduleAutonomousRetry(roleId, Phase::DirectChat, QString(),
                                  error.isEmpty() ? QStringLiteral("direct reply failed") : error);
          return;
        }
      } else if (!replyText.isEmpty()) {
        appendChatEvent(QStringLiteral("bot"), roleId, a->role.name, QString(), replyText,
                        QStringLiteral("general"), QJsonObject{{QStringLiteral("replyTo"), replyTo}},
                        replyTo);
      }
      a->pendingReplyToId.clear();
      a->pendingDirectReply = false;
    } else {
      a->pendingReplyToId.clear();
      a->pendingDirectReply = false;
    }
    a->activity = aborted ? QStringLiteral("Interrupted")
                          : ok ? QStringLiteral("Idle")
                               : QStringLiteral("Last turn failed");
    emit chatChanged(roleId);
    if (!paused_ && stage_ == 1 && project_.stopReason.isEmpty()) scheduleReadyTickets();
    return;
  }
  case Phase::PmReplan: {
    QString reply = lastAssistantText(a->sessionId);
    if (!ok) {
      if (autonomousRetry_) {
        project_.waitingReason = QStringLiteral("PM replan failed — auto-retrying");
        persist();
        emit boardChanged();
        emit chatChanged(roleId);
        scheduleAutonomousRetry(roleId, Phase::PmReplan, QString(), error);
        return;
      }
      project_.stopReason = QStringLiteral("PM replan failed: %1").arg(error);
      project_.waitingReason = project_.stopReason;
      recordActivity(project_.stopReason);
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      return;
    }
    QVector<lazycoder::team::PmAction> actions;
    QString parseErr;
    if (!lazycoder::team::parseActions(reply, &actions, &parseErr)) {
      const QString msg = QStringLiteral("PM replan rejected: %1. No new tickets were created.").arg(parseErr);
      postPmSystemCard(msg);
      recordActivity(msg);
      if (autonomousRetry_) {
        project_.waitingReason = QStringLiteral("PM replan parse failed — auto-retrying");
        persist();
        emit boardChanged();
        emit chatChanged(roleId);
        scheduleAutonomousRetry(roleId, Phase::PmReplan, QString(), parseErr);
        return;
      }
      project_.stopReason = msg;
      project_.waitingReason = msg;
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      return;
    }
    QVector<Role> currentRoles = roles();
    const QVector<Role> beforeRoles = currentRoles;
    QHash<QString, QString> notes;
    QStringList rejected;
    int created = 0;
    bool allValid = true;
    for (const lazycoder::team::PmAction& action : actions) {
      QString verr;
      if (!lazycoder::team::validatePmAction(action, &verr)) {
        allValid = false;
        rejected.append(QStringLiteral("%1: %2").arg(action.type, verr));
      }
    }
    if (allValid) {
      // Execute through the existing PmRunner/PmAction pipeline with an
      // adapter that returns the already-streamed PM reply (no extra model
      // turn). Repairs are handled by the corrective nudge path above.
      struct StaticRunner : lazycoder::IAgentRunner {
        QString reply;
        QString run(const QString&) override { QString out = reply; reply.clear(); return out; }
      } agent;
      agent.reply = reply;
      lazycoder::team::PmRunContext ctx;
      ctx.tickets = &project_.tickets;
      ctx.roles = &currentRoles;
      ctx.notes = &notes;
      const int before = project_.tickets.size();
      lazycoder::team::runPmTurn(&agent, reply, ctx, nullptr);
      syncRolesAfterPmCreate(beforeRoles, currentRoles, QStringLiteral("pm"));
      created = project_.tickets.size() - before;
      for (int i = before; i < project_.tickets.size(); ++i) {
        project_.tickets[i].createdAt = QDateTime::currentDateTime();
        project_.tickets[i].updatedAt = project_.tickets[i].createdAt;
      }
    }
    const QString msg = QStringLiteral("PM replan: %1 new ticket(s), %2 action(s) rejected%3")
                            .arg(created).arg(rejected.size())
                            .arg(rejected.isEmpty() ? QString() : QStringLiteral(": ") + rejected.join(QStringLiteral("; ")));
    recordActivity(msg);
    if (!rejected.isEmpty()) postPmSystemCard(msg);
    project_.waitingReason.clear();
    if (created > 0) {
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      scheduleReadyTickets();
    } else if (autonomousRetry_) {
      project_.waitingReason = QStringLiteral("PM replanning — auto-retrying");
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
      scheduleAutonomousRetry(roleId, Phase::PmReplan, QString(),
                              rejected.isEmpty() ? QStringLiteral("no new tickets") : rejected.join(QStringLiteral("; ")));
    } else {
      project_.stopReason = QStringLiteral("PM replan created no new tickets%1")
                                .arg(rejected.isEmpty() ? QString() : QStringLiteral(": ") + rejected.join(QStringLiteral("; ")));
      project_.waitingReason = project_.stopReason;
      recordActivity(project_.stopReason);
      persist();
      emit boardChanged();
      emit chatChanged(roleId);
    }
    return;
  }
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
  for (auto it = roleExec_.constBegin(); it != roleExec_.constEnd(); ++it) {
    const Role* active = roleById(it.key());
    if (!active) continue;
    if (it->phase == Phase::OwnerWork && !it->ticketId.isEmpty())
      lines.append(QStringLiteral("%1 is currently working on %2.").arg(active->name, it->ticketId));
    else
      lines.append(QStringLiteral("%1 is currently %2.").arg(active->name, agent(it.key()) ? agent(it.key())->activity : QStringLiteral("working")));
  }
  if (paused_) lines.append(QStringLiteral("The team is paused — Resume to continue."));
  return lines.join(QLatin1Char('\n'));
}

QString TeamRunner::submitToRole(const QString& roleId, const QString& rawText, const QString& mode)
{
  const QString text = rawText.trimmed();
  RoleAgent* a = agent(roleId);
  if (!a || text.isEmpty()) return QString();

  if (!mentionedRoleIds(text).isEmpty()) {
    a->extraLog.append(QStringLiteral("You: ") + text);
    const QString routed = submitTeamMessage(text, QString(), QString(), QStringLiteral("general"));
    const QString reply = QStringLiteral("Routed: %1").arg(routed);
    a->extraLog.append(QStringLiteral("→ ") + reply);
    emit chatChanged(roleId);
    return reply;
  }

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
      if (!paused_ && stage_ == 1 && project_.stopReason.isEmpty()) kickContinue();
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
  // Idle role: answer with a direct turn now (independent of other roles).
  if (!roleExec_.contains(roleId) &&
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
  directRetryPrompts_[QStringLiteral("pm")] = text.trimmed();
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

void TeamRunner::runWatchdogOnce() { watchdogTick(); }

void TeamRunner::watchdogTick()
{
  if (!hasProject_ || paused_) return;
  if (autonomousRetry_ && stage_ == 1) {
    if (!project_.stopReason.isEmpty()) {
      const bool isCap = project_.stopReason.startsWith(QStringLiteral("Cost cap"))
          || project_.stopReason.startsWith(QStringLiteral("Time cap"));
      if (!isCap) {
        const QString stopped = project_.stopReason;
        project_.stopReason.clear();
        project_.waitingReason.clear();
        project_.noImproveIterations = 0;
        postSystemChat(QStringLiteral("Auto-resuming after stop: %1").arg(stopped.left(180)));
        recordActivity(QStringLiteral("Auto-resumed after: %1").arg(stopped.left(120)));
        persist();
        emit boardChanged();
        emit chatChanged(QStringLiteral("pm"));
        kickContinue();
      }
    }
    if (!project_.stopReason.isEmpty()) return;
    for (int i = 0; i < project_.tickets.size(); ++i) {
      Ticket& t = project_.tickets[i];
      if (t.status == TicketStatus::Blocked || t.status == TicketStatus::Failed) {
        const QString owner = effectiveRoleId(t);
        if (owner.isEmpty() || !roleById(owner)) continue;
        if (roleExec_.contains(owner) || roleRunning(owner)) continue;
        scheduleAutonomousRetry(owner, Phase::OwnerWork, t.id,
                                t.blockedReason.isEmpty() ? QStringLiteral("ticket blocked or failed")
                                                          : t.blockedReason);
      } else if (t.status == TicketStatus::Review) {
        const QString reviewer = t.reviewerRoleId.isEmpty() ? pickReviewer(t) : t.reviewerRoleId;
        if (!reviewer.isEmpty() && (roleExec_.contains(reviewer) || roleRunning(reviewer))) continue;
        if (reviewer.isEmpty() && (roleExec_.contains(QStringLiteral("pm")) || roleRunning(QStringLiteral("pm"))))
          continue;
        const qint64 last = t.lastOutputAt.isValid()
            ? t.lastOutputAt.toMSecsSinceEpoch()
            : t.reviewStartedAt.toMSecsSinceEpoch();
        if (t.lastOutputAt.isValid() || t.reviewStartedAt.isValid()) {
          if (QDateTime::currentMSecsSinceEpoch() - last < 15000) continue;
        }
        scheduleAutonomousRetry(reviewer.isEmpty() ? QStringLiteral("pm") : reviewer,
                                Phase::SeniorReview, t.id,
                                QStringLiteral("review interrupted or reviewer stalled"));
      } else if (t.status == TicketStatus::Working) {
        const QString owner = effectiveRoleId(t);
        if (owner.isEmpty() || !roleById(owner)) continue;
        if (roleExec_.contains(owner) || roleRunning(owner)) continue;
        const qint64 last = t.lastOutputAt.isValid()
            ? t.lastOutputAt.toMSecsSinceEpoch()
            : t.updatedAt.toMSecsSinceEpoch();
        if (t.lastOutputAt.isValid() && QDateTime::currentMSecsSinceEpoch() - last < 15000) continue;
        scheduleAutonomousRetry(owner, Phase::OwnerWork, t.id,
                                QStringLiteral("owner turn interrupted or stalled"));
      }
    }
    if (!hasAnyExecution() && !project_.tickets.isEmpty()) {
      bool anyWaiting = false;
      bool allDone = true;
      for (const Ticket& t : project_.tickets) {
        if (t.status == TicketStatus::Waiting) anyWaiting = true;
        if (t.status != TicketStatus::Done) allDone = false;
      }
      if (anyWaiting) scheduleReadyTickets();
      else if (allDone) finishWorkIteration();
    }
    return;
  }
  if (stage_ != 1 || !project_.stopReason.isEmpty()) return;
  // Wait-for cycle detection.
  QHash<QString, QString> waits;
  for (const Ticket& t : project_.tickets) {
    if (t.status == TicketStatus::Review && !t.roleId.isEmpty() && !t.reviewerRoleId.isEmpty())
      waits.insert(t.roleId, t.reviewerRoleId);
  }
  if (lazycoder::detectWaitCycle(waits)) {
    QStringList waitedRoles;
    for (auto it = waits.begin(); it != waits.end(); ++it) waitedRoles << it.key();
    const QString key = QStringLiteral("deadlock|cycle");
    if (!watchdogNotified_.contains(key)) {
      watchdogNotified_.insert(key);
      handlePmEvent(QStringLiteral("deadlock"), QStringLiteral("wait cycle"), waitedRoles.join(QStringLiteral(", ")));
    }
  }
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  for (int i = 0; i < project_.tickets.size(); ++i) {
    Ticket& t = project_.tickets[i];
    if (t.status != TicketStatus::Review) {
      watchdogNotified_.remove(QStringLiteral("no_reviewer|") + t.id);
      continue;
    }
    if (!t.reviewStartedAt.isValid()) t.reviewStartedAt = QDateTime::currentDateTime();
    const QString reviewer = t.reviewerRoleId.isEmpty() ? pickReviewer(t) : t.reviewerRoleId;
    if (!reviewer.isEmpty() && (roleRunning(reviewer) || roleExec_.contains(reviewer))) {
      // A running review is not a missing reviewer, no matter how long it
      // takes (long reasoning/tool turns are legitimate).
      continue;
    }
    // Inactivity is measured from the last streamed event / output, never
    // merely from review start time.
    qint64 lastActivity = t.reviewStartedAt.toMSecsSinceEpoch();
    if (t.lastOutputAt.isValid()) lastActivity = qMax(lastActivity, t.lastOutputAt.toMSecsSinceEpoch());
    if (const RoleAgent* ra = agent(reviewer)) lastActivity = qMax(lastActivity, ra->lastActivityAt);
    const qint64 inactivityMs = now - lastActivity;
    if (inactivityMs < 120000) continue;
    const QString key = QStringLiteral("no_reviewer|") + t.id;
    if (watchdogNotified_.contains(key)) continue; // notify only once per incident
    watchdogNotified_.insert(key);
    const QString msg = reviewer.isEmpty()
        ? QStringLiteral("No reviewer for %1 (review pending)").arg(t.id)
        : QStringLiteral("Reviewer %1 inactive for %2s on %3").arg(reviewer).arg(inactivityMs / 1000).arg(t.id);
    emit notifyUser(msg);
    handlePmEvent(QStringLiteral("no_reviewer"), msg, t.id);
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
  pm->extraLog.append(QStringLiteral("PM: ") + text);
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
