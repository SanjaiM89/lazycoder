// Agent swarm: an orchestrator can fan independent, self-contained subtasks
// out to worker agents. Each worker runs the existing AgentLoop in its own
// child session (own context window, role prompt and tool allow-list) and
// returns only a compact result. SwarmManager owns the queue, concurrency
// cap, per-worker timeout and token-budget accounting; AgentLoop owns the
// turns themselves.
#pragma once

#include <QHash>
#include <QJsonObject>
#include <QMap>
#include <QMetaType>
#include <QMutex>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class QTimer;

namespace lazycoder {

class AppSettings;
class ConversationStore;
struct Session;

enum class AgentState { Queued, Running, WaitingPermission, Completed, Failed, Cancelled, TimedOut };

QString agentStateName(AgentState state);
bool agentStateIsTerminal(AgentState state);

struct TokenUsage {
  qint64 input = 0;
  qint64 output = 0;
  double costUsd = 0; // provider-reported, 0 when the engine does not report it
  qint64 total() const { return input + output; }
  TokenUsage &operator+=(const TokenUsage &other)
  {
    input += other.input;
    output += other.output;
    costUsd += other.costUsd;
    return *this;
  }
};

// Provider usage objects differ (OpenAI prompt/completion, Anthropic
// input/output, some engines nest them under tokens): normalize the shapes
// the loop already handles.
TokenUsage tokenUsageFromJson(const QJsonObject &usage);

struct AgentRole {
  QString name;
  QString description;
  QString systemPrompt;
  QStringList allowedTools; // empty = inherit the parent's set (still read-only unless canWrite)
  QStringList disallowedTools; // removed after allowedTools narrowing
  QString model;            // optional model override ("inherit" or empty = parent model)
  QString permissionMode;   // "", default, plan, acceptEdits (never wider than the parent)
  int maxTurns = 0;         // 0 = use the harness default (settings.subagentMaxTurns)
  int maxTokens = 60000;
  bool canWrite = false;
  bool canSpawn = false;
  bool background = false;  // default run_in_background when the model omits it
};

// Roles come from built-ins overridden by user files
// (<user-data>/agents/*.md), then project files
// (<workspace>/.harness/agents/*.md and <workspace>/.lazycoder/agents/*.md).
class RoleRegistry {
public:
  RoleRegistry();
  static RoleRegistry load(const QString &workspaceRoot, const QVector<AgentRole> &sessionDefinitions = {});
  void add(const AgentRole &role);
  QStringList warnings() const { return warnings_; }
  bool contains(const QString &name) const;
  AgentRole role(const QString &name) const; // unknown -> "general"
  QVector<AgentRole> roles() const;
  QStringList names() const;

private:
  QMap<QString, AgentRole> roles_;
  QStringList warnings_;
};

// Markdown with optional YAML-ish frontmatter: name, description, tools,
// disallowedTools, model, permissionMode, max_turns, max_tokens, can_write,
// can_spawn, background. The body is the role's system prompt.
AgentRole parseAgentRoleMarkdown(const QString &text, const QString &fallbackName = QString());
// Strict variant used by the loader: requires name and description and
// returns false with a readable reason when the definition is invalid.
bool parseAgentRoleDefinition(const QString &text, const QString &fallbackName,
                              AgentRole *out, QString *error);
// Parse a session-only definitions JSON file: either an array of objects
// [{name, description, prompt|systemPrompt, tools, disallowedTools, model,
// permissionMode, maxTurns, background}] or an object keyed by agent name.
// Invalid entries are skipped and reported in the returned warnings.
QStringList parseAgentDefinitionsJson(const QString &text, const QString &source,
                                      QVector<AgentRole> *out);

// Effective policy stamped on a worker's child session. Non-worker sessions
// have worker=false and allow everything (the normal permission layer still
// applies).
struct SwarmWorkerPolicy {
  bool worker = false;
  bool canWrite = false;
  bool canSpawn = false;
  QString role;
  QString label;
  QStringList allowedTools;
  QStringList disallowedTools;

  static SwarmWorkerPolicy forSession(const Session &session);
  bool allowsTool(const QString &toolName) const;
};

bool isSwarmToolName(const QString &name);
bool isSwarmSpawnToolName(const QString &name);
bool isWriteOrExecToolName(const QString &name);

// Guidance appended to an orchestrator's system prompt when swarm is on.
QString swarmOrchestratorPrompt();

enum class WorkspaceMode { Shared, GitWorktree, TempCopy };

QString workspaceModeName(WorkspaceMode mode);
WorkspaceMode workspaceModeFromString(const QString &value, bool *ok = nullptr);

struct SpawnRequest {
  QString role = QStringLiteral("explorer");
  QString taskPrompt;
  QString label;
  QStringList dependsOn; // reserved for the pipeline phase
  WorkspaceMode workspace = WorkspaceMode::Shared;
  // Shared mode only: files this worker may write. Disjoint from every live
  // worker's set; the manager owns the path-lock table.
  QStringList writePaths;
  // Optional JSON-schema subset for the worker's final answer. Invalid
  // answers get one corrective retry in the same worker session.
  QJsonObject resultSchema;
};

struct MergeResult {
  bool ok = false;
  bool conflict = false;
  QString message;
  QStringList conflictedPaths;
  QString tree;
};

struct SpawnContext {
  QString parentSessionId;
  QString workspace;
  QString mode = QStringLiteral("agent");
  int parentDepth = 0;
  bool callerCanSpawn = true;
};

struct SwarmLimits {
  int maxConcurrent = 4;
  int maxDepth = 1;
  int maxTotalAgents = 20;
  qint64 totalTokenBudget = 400000;
  int workerTimeoutMs = 600000;
  int summaryCap = 4000;
};

struct AgentResult {
  QString id;
  QString sessionId;
  QString role;
  QString label;
  AgentState finalState = AgentState::Queued;
  QString summary;
  QStringList artifacts;
  TokenUsage usage;
  qint64 elapsedMs = 0;
  QString error;
  bool partial = false;
  QString transcriptPath;
  QString workspace;
  QString diffStat;
};

// Compact model-facing metadata for an isolated result: workspace, diff stat
// and changed files. Empty for a plain shared-workspace worker.
QString formatAgentResultDetails(const AgentResult &result);

struct AgentSnapshot {
  QString id;
  QString role;
  QString label;
  AgentState state = AgentState::Queued;
  int depth = 0;
  qint64 elapsedMs = 0;
  TokenUsage usage;
  QString currentAction;
  QString sessionId;
  bool isolated = false; // worktree/temp copy, safe for merge/discard actions
};

struct SwarmSnapshot {
  QString swarmId;
  int total = 0;
  int running = 0;
  int queued = 0;
  int completed = 0;
  int failed = 0;
  int cancelled = 0;
  TokenUsage usage;
  qint64 tokenBudget = 0;
  QVector<AgentSnapshot> agents;
};

// Exactly what a worker turn needs from SwarmManager; AgentLoop turns it into
// an AgentLoop::Request, the tests into a scripted fake.
struct SwarmTurnSpec {
  QString agentId;
  QString requestId;
  QString sessionId;
  QString role;
  QString taskPrompt;
  QString mode;
  QString workspace;
  QString modelOverride;
  QStringList allowedTools;
  int depth = 0;
  int maxTurns = 20;
  int maxTokens = 60000;
  bool canWrite = false;
  bool canSpawn = false;
};

struct SwarmRunner {
  std::function<bool(const SwarmTurnSpec &)> start;
  // Cancels the turn identified by its request id (AgentLoop::cancel).
  std::function<void(const QString &requestId)> cancel;
};

struct SpawnReply {
  QString agentId;
  QString error;
  bool ok() const { return !agentId.isEmpty(); }
};

class SwarmManager : public QObject {
  Q_OBJECT
public:
  SwarmManager(ConversationStore *store, AppSettings *settings, QObject *parent = nullptr);
  ~SwarmManager() override;

  // Validates limits, creates the isolated child session, enqueues and (when a
  // slot is free) starts the worker. `runner` is stored for this worker so a
  // queued agent can start later.
  SpawnReply spawn(const SpawnRequest &request, const SpawnContext &context, SwarmRunner runner);

  bool cancel(const QString &agentId);
  void cancelAll();
  void cancelForParent(const QString &parentSessionId);

  // Called by the loop/runner when the child turn ends or consumes tokens.
  void noteFinished(const QString &agentId, AgentState state, const QString &error = QString(),
                    const QString &summary = QString());
  void noteUsage(const QString &agentId, const QJsonObject &usage);
  void notePermission(const QString &agentId, bool waiting);

  bool isFinished(const QString &agentId) const;
  AgentResult result(const QString &agentId) const;
  // Headless/test helper: blocks on the Qt event loop until every id is
  // terminal or the timeout expires. Never call from a UI-thread tool handler.
  QVector<AgentResult> waitAll(const QStringList &agentIds, int timeoutMs = -1);
  SwarmSnapshot snapshot(const QString &swarmId = QString()) const;

  QString requestIdForAgent(const QString &agentId) const;
  QString childSessionIdForAgent(const QString &agentId) const;
  QString swarmIdForAgent(const QString &agentId) const;
  QString workspaceForAgent(const QString &agentId) const;
  QString diffStatForAgent(const QString &agentId) const;
  // Canonical absolute paths a shared-workspace writer declared and locked.
  QStringList writePathsForAgent(const QString &agentId) const;
  QStringList agentIdsForParent(const QString &parentSessionId) const;
  QStringList roleNames(const QString &workspaceRoot);
  QString roleCatalog(const QString &workspaceRoot);
  const RoleRegistry &rolesFor(const QString &workspaceRoot);
  // Drop the cached role files for a workspace after the user edits them.
  void reloadRoles(const QString &workspaceRoot) { roleCache_.remove(workspaceRoot); }
  SwarmLimits limits() const;

  // Isolated-workspace review: a 3-way merge check (and optional real merge
  // commit when apply=true), or cleanup of a worktree/temp copy.
  MergeResult mergeResult(const QString &agentId, bool apply = false);
  bool discardResult(const QString &agentId);

  // Shared backoff: a 429/retry in one worker delays starting the next one so
  // a fan-out does not hammer the provider.
  void noteRateLimited(int delayMs);
  int rateLimitDelayMs() const;

  // Shared board + peer mailbox (Phase 4). `action` is list/add/claim/update/
  // inbox; every mutation is serialized and returns a human-readable result.
  QString boardAction(const QString &swarmId, const QString &agentId,
                      const QString &action, const QJsonObject &arguments);
  // Records a peer message in the mailbox; returns its id.
  QString recordPeerMessage(const QString &swarmId, const QString &from, const QString &to,
                            const QString &text);
  QString agentLabelFor(const QString &agentId) const;
  // Rebuilds the panel view of a swarm from swarm.json after a reload:
  // completed workers are restored, anything left running is marked
  // Cancelled (interrupted). Idempotent per manager.
  void restoreSwarm(const QString &workspace, const QString &swarmId);

  static QString swarmIdFor(ConversationStore *store, const QString &sessionId);

signals:
  void agentSpawned(const QString &agentId);
  void agentStateChanged(const QString &agentId, AgentState state);
  void agentUsageChanged(const QString &agentId, const TokenUsage &usage);
  void agentFinished(const AgentResult &result);
  void budgetWarning(const QString &message);
  void swarmFinished(const QString &swarmId);

private:
  struct AgentRecord {
    QString id;
    QString swarmId;
    QString requestId;
    QString sessionId;
    QString parentSessionId;
    QString workspace;
    QString mode;
    QString role;
    QString label;
    QString taskPrompt;
    QString modelOverride;
    QStringList allowedTools;
    QString error;
    QString summary;
    QString baseWorkspace;
    QString branch;
    QString baseCommit;
    QString diffStat;
    QStringList pathLockKeys;
    QStringList writePaths; // canonical absolute (shared workspace)
    QStringList workspaceArtifacts;
    QJsonObject resultSchema;
    int validationRetries = 0;
    WorkspaceMode workspaceMode = WorkspaceMode::Shared;
    AgentState state = AgentState::Queued;
    TokenUsage usage;
    qint64 createdAt = 0;
    qint64 startedAt = 0;
    qint64 finishedAt = 0;
    int depth = 0;
    int maxTurns = 20;
    int maxTokens = 60000;
    bool canWrite = false;
    bool canSpawn = false;
    bool partial = false;
    bool workspaceCaptured = false;
    SwarmRunner runner;
    QTimer *timeoutTimer = nullptr;
  };

  void pump(const QString &swarmId);
  void startAgent(const QString &agentId);
  bool cancelAgent(const QString &agentId, AgentState finalState, const QString &reason);
  AgentResult makeResult(const AgentRecord &record) const;
  QString readSummary(const AgentRecord &record) const;
  void persistAgent(const AgentRecord &record, const AgentResult &result);
  void emitFinished(const AgentResult &result);
  bool prepareWorkspace(AgentRecord &record, QString *error);
  SwarmTurnSpec turnSpec(const AgentRecord &record, const QString &prompt,
                         const QString &requestId) const;
  bool retryForSchema(AgentRecord &record, const QString &validationError);
  void captureWorkspace(AgentRecord &record);
  void releasePathLocks(const AgentRecord &record);
  MergeResult mergeWorkspace(const AgentRecord &record, bool apply);
  QString workspaceForSwarm(const QString &swarmId) const;
  QString boardPath(const QString &swarmId) const;

  ConversationStore *store_;
  AppSettings *settings_;
  QHash<QString, AgentRecord> agents_;
  QHash<QString, QStringList> queues_;       // swarm id -> queued agent ids
  QHash<QString, int> runningBySwarm_;       // swarm id -> live workers
  QHash<QString, int> totalBySwarm_;         // swarm id -> agents ever created
  QHash<QString, TokenUsage> usageBySwarm_;  // swarm id -> accumulated usage
  QHash<QString, int> signatureCounts_;      // swarm|role|task hash -> spawn count
  QHash<QString, RoleRegistry> roleCache_;   // workspace -> roles
  QSet<QString> finishedSwarms_;             // swarmFinished already emitted
  QSet<QString> restoredSwarms_;            // swarm.json already loaded
  QHash<QString, QString> pathOwners_;       // swarm|path -> live agent id
  mutable QMutex boardMutex_;                // board.json read/modify/write
  qint64 rateLimitedUntilMs_ = 0;
  QSet<QString> ratePumpScheduled_;
  QSet<QString> budgetWarned_;
  bool pumping_ = false; // re-entrancy guard: completions may call pump()
};

} // namespace lazycoder

Q_DECLARE_METATYPE(lazycoder::AgentState)
Q_DECLARE_METATYPE(lazycoder::TokenUsage)
Q_DECLARE_METATYPE(lazycoder::AgentResult)
