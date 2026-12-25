// Skills drafted from repeated routines (Part 7): detect similar multi-step
// workflows across sessions, draft SKILL.md in skill-creator's format, lint
// for secrets/one-off paths, install only on explicit approval, keep versions
// with undo, register with OpenCode, and track use/failures.
#pragma once

#include "core/conversationstore.h"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class QTimer;

namespace lazycoder {

class ChatClient;

struct WorkflowStep {
  QString tool;       // raw tool name
  QString summary;    // short human description (sanitized)
  QString command;    // run_command command, path-normalized
  QString target;     // file path, path-normalized
  QString normalized; // normalized token used for similarity
};

struct Workflow {
  QString sessionId;
  QString sessionTitle;
  QString prompt; // user request that started the turn
  QString title;
  qint64 at = 0;
  QVector<WorkflowStep> steps;
  QString signature; // normalized token sequence joined with '>'
};

struct RoutineCandidate {
  QString signature;
  QString title;
  QString description;
  QStringList sessionIds; // distinct sessions (ordered)
  QVector<Workflow> workflows;
  int stepCount = 0;
  QStringList tools;
};

struct SkillDraft {
  QString name;
  QString title;
  QString description;
  QStringList steps;
  QStringList checks;
  QStringList parameters;
  QString body; // full SKILL.md (frontmatter + body)
  QString sourceSignature;
  QStringList sessionIds;
  bool fromModel = false;
  QString modelError;
};

struct SkillLint {
  QStringList errors;
  QStringList warnings;
  bool ok() const { return errors.isEmpty(); }
};

// Model used for optional drafting. Returns true and fills response with
// SKILL.md or a JSON draft object. Tests inject a fake model; production uses
// SkillDraftClient (below) over ChatClient.
using SkillModelFn = std::function<bool(const QString &prompt, QString *response, QString *error)>;

struct SkillModelEndpoint {
  QString baseUrl;
  QString apiKey;
  QString model;
  QString providerHint;
};

struct SkillInstallResult {
  bool ok = false;
  QString error;
  QString name;
  QString scope; // "global" | "project"
  QString folder;
  QString path; // SKILL.md
  QString opencodePath;
  int version = 0;
};

struct SkillVersion {
  int version = 0;
  QString body;
  QString note;
  qint64 at = 0;
  bool active = false;
};

struct SkillUsage {
  QString name;
  int uses = 0;
  int failures = 0;
  qint64 lastUsedAt = 0;
  qint64 lastFailedAt = 0;
};

// ---------------------------------------------------------------- Workflows
QString normalizedCommand(const QString &command);
QVector<Workflow> workflowsFromSession(const Session &session, const QString &workspaceRoot = {});
// Representative (longest) workflow from the session, or an empty workflow.
Workflow workflowFromSession(const Session &session, const QString &workspaceRoot = {});
double workflowSimilarity(const Workflow &a, const Workflow &b);
QVector<RoutineCandidate> detectRoutines(const QVector<Session> &sessions,
                                         const QString &workspaceRoot = {},
                                         int minSessions = 3, double minSimilarity = 0.7);
bool isMakeSkillRequest(const QString &text);

// ---------------------------------------------------------------- Drafting
QString skillSlug(const QString &name);
QString sanitizeSkillBody(const QString &body, const QString &workspaceRoot = {});
SkillLint lintSkillBody(const QString &body, const QString &workspaceRoot = {});
QString buildSkillDraftPrompt(const Workflow &workflow, const QString &workspaceRoot = {});
bool parseSkillDraftResponse(const QString &response, SkillDraft *draft, QString *error = nullptr);
SkillDraft draftSkillFromWorkflow(const Workflow &workflow, const QString &workspaceRoot = {},
                                  const SkillModelFn &model = {}, const QString &nameHint = {});
SkillDraft draftSkillFromRoutine(const RoutineCandidate &candidate, const QString &workspaceRoot = {},
                                 const SkillModelFn &model = {}, const QString &nameHint = {});

// Async model drafting through ChatClient. Falls back to the deterministic
// draft when the request fails or returns an invalid draft.
class SkillDraftClient : public QObject {
  Q_OBJECT
public:
  explicit SkillDraftClient(QObject *parent = nullptr);
  ~SkillDraftClient() override;

  void request(const SkillModelEndpoint &endpoint, const Workflow &workflow,
               const QString &workspaceRoot, const QString &nameHint,
               const std::function<void(const SkillDraft &)> &done);
  void abort();

private:
  QPointer<ChatClient> client_;
  QTimer *timer_ = nullptr;
  Workflow workflow_;
  QString workspaceRoot_;
  QString nameHint_;
  std::function<void(const SkillDraft &)> done_;
  bool settled_ = false;
};

// ------------------------------------------------------- Install / versions
// approved must be true (the UI approval dialog is the only caller). Refuses
// secrets, one-off paths, invalid frontmatter and permission-bypass flags.
SkillInstallResult installSkillDraft(const QString &body, const QString &scope,
                                     const QString &workspaceRoot,
                                     const QStringList &disabledSkills = {},
                                     bool approved = false, const QString &note = {});
QVector<SkillVersion> skillVersions(const QString &name, const QString &scope,
                                    const QString &workspaceRoot);
bool undoSkillVersion(const QString &name, const QString &scope, const QString &workspaceRoot,
                      const QStringList &disabledSkills = {}, QString *error = nullptr);
bool retireSkill(const QString &name, const QString &scope, const QString &workspaceRoot,
                 bool retire, const QStringList &disabledSkills = {},
                 QString *error = nullptr);

// --------------------------------------------------------------- Usage / offers
void recordSkillUse(const QString &name, const QString &workspaceRoot = {});
void recordSkillFailure(const QString &name, const QString &workspaceRoot = {});
SkillUsage skillUsage(const QString &name, const QString &workspaceRoot = {});
bool skillNeedsAttention(const SkillUsage &usage);
QString skillAttentionOffer(const SkillUsage &usage);

bool routineHandled(const QString &signature);
void markRoutineHandled(const QString &signature);

} // namespace lazycoder
