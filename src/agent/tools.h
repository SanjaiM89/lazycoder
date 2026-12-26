// Tool registry for the native agent loop. The model-facing contract mirrors
// the Electron build (chat.js AGENT_TOOLS / PREVIEW_TOOLS / GOAL_*_TOOLS and
// main.js executeTool): list_files/read_file/search_files/write_file/
// run_command plus preview and goal tools. Native extras (edit_file,
// glob_files, docker_*) stay available. Every filesystem tool is confined to
// the workspace via canonical paths; writes and commands require permission.
#pragma once

#include "agent/chatclient.h"

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QMutex>
#include <QPointer>
#include <QProcessEnvironment>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

namespace lazycoder {

struct ToolResult {
  bool ok = true;
  QString output;
  QJsonObject data;
  // Optional binary attachment (for example a browser screenshot). Kept at
  // the end with defaults so existing aggregate initializers stay valid.
  QString imageMime;
  QByteArray imageData;
};

// Completion callback for tool execution. The optional image arguments let
// browser screenshots and image-bearing MCP results survive every transport
// (native loop, bridge, Team Mode) without changing two-argument call sites.
struct ToolDone {
  std::function<void(const QString &, bool, const QByteArray &, const QString &)> fn;
  ToolDone() = default;
  template <typename F, typename = std::enable_if_t<
                            !std::is_same_v<std::decay_t<F>, ToolDone>>>
  ToolDone(F &&callable)
  {
    auto f = std::forward<F>(callable);
    if constexpr (std::is_invocable_v<F &, const QString &, bool, const QByteArray &,
                                      const QString &>) {
      fn = [f = std::move(f)](const QString &text, bool ok, const QByteArray &imageData,
                              const QString &imageMime) mutable {
        f(text, ok, imageData, imageMime);
      };
    } else {
      fn = [f = std::move(f)](const QString &text, bool ok, const QByteArray &,
                              const QString &) mutable { f(text, ok); };
    }
  }
  explicit operator bool() const { return static_cast<bool>(fn); }
  void operator()(const QString &text, bool ok, const QByteArray &imageData = {},
                  const QString &imageMime = {}) const
  {
    if (fn) fn(text, ok, imageData, imageMime);
  }
};

// Snapshot of the session goal handed to the registry so goal tools can
// answer (get_goal) and format their results like main.js executeTool.
struct GoalSnapshot {
  bool hasGoal = false;
  QString id;
  int revision = 0; // CAS fence; 0 = unknown (legacy contexts)
  bool armed = false; // process-local auto-continuation eligibility (DSH activation)
  QString objective;
  QString phase;
  int roundsStarted = 0;
  int maxRounds = 0;
  QString blockedReason;
  QString completionSummary;
};

// One observed filesystem state (DSH fs-observation-policy): whether the
// file existed when last read/written and a version token (size+mtime+
// content hash) to detect changes since. Absence is recorded too, which
// authorizes a guarded create.
struct FsObservation {
  bool present = false;
  QString version;
};
// Mutex-guarded (parallel read-only tool dispatch records observations
// from worker threads concurrently).
struct FsObservations {
  QMutex mutex;
  QHash<QString, FsObservation> entries; // canonical path -> observation
};

class BackgroundProcessManager;

struct ToolContext {
  QString workspaceRoot;
  QString sessionId; // owning session (background-process registry scope)
  // QPointer: ToolContext is copied into worker threads; a raw pointer
  // could outlive the manager during shutdown teardown.
  QPointer<BackgroundProcessManager> bgProcesses;
  bool allowRead = true;
  bool allowWrite = false;
  bool allowCommands = false;
  bool sandbox = false;
  QStringList sandboxMasks;
  std::shared_ptr<std::atomic_bool> cancelled;
  // Canonical absolute paths a shared-workspace swarm worker may write. Empty
  // = no extra restriction (normal agent, or an isolated worker workspace).
  QStringList allowedWritePaths;
  // Extra canonical directories the read-only tools may inspect (e.g. the
  // folder of a loaded Agent Skill outside the workspace).
  QStringList allowedReadPaths;
  QProcessEnvironment extraEnvironment;
  GoalSnapshot goal;
  // Goal authority (DSH tool-goal): create/edit/pause/resume need a direct
  // human turn; complete/blocked are also allowed in continuation rounds.
  bool isDirectHuman = true;
  int goalBlockedAfterRounds = 3;
  int subagentDepth = 0; // delegation depth of the calling turn
  // Browser preview RPC (AgentLoop installs a handler bound to the panel).
  std::function<ToolResult(const QString &sessionId, const QString &workspaceRoot,
                           const QString &name, const QJsonObject &arguments)> previewHandler;
  // Background app-control RPC (Part 5): app_launch/list/screenshot/tree/...
  std::function<ToolResult(const QString &sessionId, const QString &workspaceRoot,
                           const QString &name, const QJsonObject &arguments)> appHandler;
  // Live output stream for long-running commands (runs on the worker thread).
  std::function<void(const QString &)> onOutput;
  // Read-before-edit guard (DSH fs-observation-policy): per-session
  // observation store owned by AgentLoop; null disables the guard
  // (direct registry/embedder use).
  std::shared_ptr<FsObservations> observations;
  bool readBeforeEdit = true;
  // Post-edit format/diagnostics (Kilo subset): extension -> command
  // template with $FILE; check commands run in the workspace root.
  QHash<QString, QString> formatCommands;
  QStringList diagnoseCommands;
  // Explicit project memory (Kilo memory-bank subset): JSON fact store at
  // memoryPath (<workspace>/.lazycoder/memory.json); tools inert unless enabled.
  bool memoryEnabled = false;
  QString memoryPath;        // legacy JSON (migrated into memoryDbPath on use)
  QString memoryDbPath;      // SQLite graph store; derived from memoryPath when empty
  QString memoryScope;       // project root or "global"; derived when empty
  // Native generate_background tool: resolved Images API endpoint/key/model
  // plus the active custom background path for reference-image edits. Empty
  // endpoint/model makes the tool return a configuration error.
  QString backgroundImageBaseUrl;
  QString backgroundImageApiKey;
  QString backgroundImageModel;
  QString activeBackgroundPath;
};

// Structured user question (T3 OrchestrationV2UserInputQuestion shape,
// mirroring Claude AskUserQuestion): one question with labelled options.
struct UserQuestionOption {
  QString label;
  QString description;
  QString preview;
};

struct UserQuestion {
  QString id; // the question text (Claude answers are keyed by it)
  QString header;
  QString question;
  QVector<UserQuestionOption> options;
  bool multiSelect = false;

  QJsonObject toJson() const;
};

// Normalizes a model-supplied question tool input ({questions:[...]} or a
// single top-level question object) into UI-ready questions.
QVector<UserQuestion> parseUserQuestions(const QJsonObject &arguments);
// Human-readable Q/A rendering for tool bodies (live + finished cards).
QString formatUserQuestions(const QJsonObject &input, const QString &output);

// Permission kind a tool needs ("read" | "write" | "command"), or empty
// when the tool needs no gate (goal/todo/task/question/wakeup tools).
QString permissionKindForTool(const QString &name);
// Permission kinds that always require a fresh confirmation: generate_background
// and sensitive MCP actions (spend money/credits or run code in another app).
// Allow for this task and Always allow are ignored and never persisted for them.
QString backgroundGenerationPermissionKind();
bool permissionKindAlwaysRequiresApproval(const QString &kind);
// Action-aware variant: multi-action tools (background_process) only gate
// their mutating action; read-only actions (status/logs) stay ungated.
QString permissionKindForToolCall(const QString &name, const QJsonObject &arguments);

// Shell-command rule evaluation (Kilo permissions subset): user rules are
// ordered {pattern, action} wildcards, last match wins; with no user match,
// built-in read-only prefixes (operator-free introspection commands) allow.
// Returns "allow" | "ask" | "deny" | "" (no decision - default behavior).
QString evaluateCommandRules(const QString &command, const QJsonArray &rules);
bool isReadOnlyCommand(const QString &command);

// Project memory fact store (<workspace>/.lazycoder/memory.json):
// {facts:[{key,text,topic,updatedAt}]}. Missing/corrupt file reads empty.
QJsonArray loadMemoryFacts(const QString &path);
bool saveMemoryFacts(const QString &path, const QJsonArray &facts);
// Capped one-line index for the system prompt (framed as context, not
// instruction); empty when no facts.
QString renderMemoryIndex(const QJsonArray &facts, int maxBytes = 8192);
QString memoryFingerprint(const QString &path);

class ToolRegistry {
public:
  explicit ToolRegistry(ToolContext context = {});

  void setContext(const ToolContext &context) { context_ = context; }
  const ToolContext &context() const { return context_; }

  static QVector<ToolSchema> schemas();
  // The goal_complete schema is only offered while a goal is active
  // (chat.js runAgent appends GOAL_TOOL conditionally).
  static ToolSchema goalCompleteSchema();
  // Agent tool (AgentLoop executes it as a child turn; the registry only
  // holds the safety-net stub). The description is generated at runtime from
  // the loaded definitions, so the model sees each agent's name, description
  // and tools. Offered by the loop only when subagents are enabled and depth
  // allows.
  struct TaskAgentInfo {
    QString name;
    QString description;
    QString tools;
  };
  static ToolSchema taskSchema(const QVector<TaskAgentInfo> &agents = {});
  // Resume a finished child with its full history (alias of task with an
  // agent id), or steer a running child.
  static ToolSchema sendMessageSchema();
  // Agent-swarm delegation (Phase 1): spawn_agent fans work out to role-based
  // workers; wait/list/cancel manage their lifecycle. AgentLoop intercepts
  // them and SwarmManager owns the queue, limits and results.
  static ToolSchema spawnAgentSchema(const QStringList &roles = {});
  static ToolSchema waitAgentsSchema();
  static ToolSchema listAgentsSchema();
  static ToolSchema cancelAgentSchema();
  // Shared task board + peer messages (Phase 4).
  static ToolSchema swarmBoardSchema();
  static ToolSchema messageAgentSchema();
  // Independent reviewer for a finished worker (reviewer role, read-only).
  static ToolSchema reviewAgentSchema();
  // Structured question to the user (T3 pending user input): AgentLoop and
  // the ACP bridge intercept it and block until the panel above the
  // composer is answered; the registry only holds the safety-net stub.
  static ToolSchema questionSchema();
  // Whole-list task plan (DSH todo_write): the complete list replaces the
  // previous one on every call; at most one item may be in_progress.
  static ToolSchema todoWriteSchema();
  // Explicit project memory (offered only when settings.memoryBank is on).
  static ToolSchema memoryRecallSchema();
  static ToolSchema memorySaveSchema();
  static ToolSchema memoryForgetSchema();
  // Plan proposal (Plan mode only): AgentLoop intercepts it and pauses the
  // turn until the user approves or rejects in the panel above the composer.
  static ToolSchema exitPlanSchema();
  // Load a discovered SKILL.md skill body: AgentLoop intercepts it and
  // returns the instructions as the tool result.
  static ToolSchema skillSchema();
  static bool known(const QString &name);

  ToolResult execute(const QString &name, const QJsonObject &arguments) const;

  // Resolves a model-supplied path inside the workspace, canonicalizing
  // symlinks. Returns an empty string when the path escapes the root.
  static QString resolveInside(const QString &root, const QString &path);
  QString resolveReadable(const QString &path) const;

private:
  ToolResult readFile(const QJsonObject &arguments) const;
  ToolResult writeFile(const QJsonObject &arguments) const;
  ToolResult editFile(const QJsonObject &arguments) const;
  ToolResult listFiles(const QJsonObject &arguments) const;
  ToolResult globFiles(const QJsonObject &arguments) const;
  ToolResult searchFiles(const QJsonObject &arguments) const;
  ToolResult runCommand(const QJsonObject &arguments) const;
  ToolResult dockerList(const QJsonObject &arguments) const;
  ToolResult dockerAction(const QJsonObject &arguments) const;
  ToolResult dockerLogs(const QJsonObject &arguments) const;
  ToolResult goalTool(const QString &name, const QJsonObject &arguments) const;
  ToolResult todoTool(const QJsonObject &arguments) const;
  ToolResult wakeupTool(const QString &name, const QJsonObject &arguments) const;
  ToolResult backgroundProcessTool(const QJsonObject &arguments) const;
  ToolResult memoryTool(const QString &name, const QJsonObject &arguments) const;
  ToolResult generateBackgroundTool(const QJsonObject &arguments) const;

  bool isCancelled() const;
  ToolResult cancelled() const;
  QString root() const;
  ToolContext context_;
};

} // namespace lazycoder
