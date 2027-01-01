// One running turn per task, many tasks in parallel. Streams a model reply,
// executes its tool calls off the UI thread, persists the transcript and
// continues goal rounds until the goal completes or runs out of rounds.
#pragma once

#include "agent/backgroundprocess.h"
#include "agent/chatclient.h"

#include <QEventLoop>
#include "agent/hooks.h"
#include "agent/instructions.h"
#include "agent/skills.h"
#include "agent/swarm.h"
#include "agent/tools.h"
#include "core/conversationstore.h"
#include "core/settings.h"

#include <QHash>
#include <QJsonArray>
#include <QObject>
#include <QSet>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>

namespace lazycoder {

class AcpAgent;
class BackgroundProcessManager;
class McpBridge;
class McpManager;
class SwarmManager;
struct AgentResult;
struct SpawnRequest;

// Whether a CLI engine runs as an ACP agent hosted by this app (our loop:
// the app's workspace/sandbox/permissions execute its file, terminal and
// permission work, and the MCP bridge exposes this app's tools to it).
// OpenCode runs ACP with or without an API key (free models use the child
// CLI's own auth); Antigravity follows the acpHost toggle alone. Engines
// that are not hosted run as plain CLI adapters (`opencode run`, `agy …`).
bool hostCliEngine(const QString &engine, bool acpHost, const QString &opencodeApiKey);

// Goal tools reach an engine only through this app (local tool set or the
// MCP bridge in hosted mode); plain CLI adapters declare a GOAL: marker
// in their first reply line instead.
bool engineHasGoalTools(const QString &engine, bool acpHost, const QString &opencodeApiKey);

// DSH repeat-tool-reminder thresholds: gentle at 3 identical consecutive
// calls, detailed (tool + count + capped arguments) from 5 on.
QString repeatReminderText(int consecutiveCalls, const QString &toolName, const QString &argumentsPreview);

struct ModelConfig {
  QString baseUrl;
  QString apiKey;
  QString model;
  QString providerHint;
  double temperature = 0.7;
  int maxTokens = 4096;
  int contextLimit = 0; // provider-reported window (0 = unknown, legacy 200k policy)
};

class AgentLoop : public QObject {
  Q_OBJECT
public:
  AgentLoop(ConversationStore *store, AppSettings *settings, QObject *parent = nullptr);
  ~AgentLoop() override;

  // Swarm registry/limits for UI adapters (lifetime: this loop).
  SwarmManager *swarm() const { return swarm_.get(); }
  // Session-only agent definitions (CLI --agents <file.json> or app setting).
  // Loaded on top of project/user/built-in definitions for this process.
  QStringList setSessionAgentDefinitionsFile(const QString &jsonPath);
  void setSessionAgentDefinitions(const QVector<AgentRole> &roles) { sessionAgentDefs_ = roles; }
  QVector<AgentRole> sessionAgentDefinitions() const { return sessionAgentDefs_; }
  // Effective agent definitions for a workspace (built-ins < user < project < session).
  RoleRegistry agentDefinitions(const QString &workspaceRoot) const;

  struct Request {
    QString sessionId;
    QString requestId;
    QString content;
    QString mode;
    QJsonArray attachments;
    ModelConfig model;
    bool isRetry = false;
    bool isGoalRound = false;
    // Set on the request chained behind an auto-compaction: the check already
    // ran, and re-checking would compact again (possibly forever) when the
    // kept span alone stays above the window.
    bool skipAutoCompact = false;
    QString goalPrompt;
    int depth = 0; // subagent delegation depth (0 = top-level human turn)
    bool taskResult = false; // background-subagent completion delivery
    QString taskId;
  };

  void setMcpManager(McpManager *manager) { mcp_ = manager; }
  McpBridge *bridge() const { return bridge_; }
  // Extra bridge tools owned by a caller (Team Mode submit/review/plan).
  // Returning true means the handler took ownership of `done`.
  using BridgeDone = ToolDone;
  using BridgeToolHandler = std::function<bool(const QString &sessionId, const QString &name,
                                               const QJsonObject &args,
                                               const BridgeDone &done)>;
  void setBridgeToolHandler(BridgeToolHandler handler) { bridgeToolHandler_ = std::move(handler); }
  // Crash recovery: sessions whose last top-level turn never finalized
  // (the process died mid-turn), newest marker first. The marker is
  // cleared automatically when the turn finalizes.
  QVector<QString> pendingResumeSessionIds() const;
  void clearPendingResume(const QString &sessionId);
  // Forget every engine-side session id (retry/recovery starts fresh engines).
  static void resetEngineSessions(Session *session);

  using PreviewHandler = std::function<ToolResult(const QString &sessionId, const QString &workspaceRoot,
                                                  const QString &name, const QJsonObject &arguments)>;
  void setPreviewHandler(PreviewHandler handler)
  {
    previewHandler_ = std::move(handler);
  }
  void setAppHandler(PreviewHandler handler)
  {
    appHandler_ = std::move(handler);
  }
  // Estimated context composition (DSH token-meter breakdown): system
  // prompt / tool definitions / visible messages, chars÷4 estimates.
  struct ContextBreakdown {
    qint64 system = 0;
    qint64 tools = 0;
    qint64 messages = 0;
  };
  ContextBreakdown contextBreakdown(const Session &session) const;

  QJsonArray bridgeMcpServers(const QString &sessionId);
  QJsonArray bridgeExtraTools() const;
  void executeBridgeTool(const QString &sessionId, const QString &name, const QJsonObject &args,
                         const BridgeDone &doneCb);
  void revokeBridgeSession(const QString &sessionId);

  bool start(const Request &request);
  // Structured user question (T3 pending user input): the turn pauses until
  // answerQuestion resolves it; dismissed=true completes it as declined.
  void answerQuestion(const QString &toolCallId, const QJsonObject &answers, bool dismissed);
  // Interactive permission approvals (T3 pending approvals): when a
  // permission toggle is off, gated tools pause here instead of failing.
  enum class ApprovalDecision { Deny = 0, AllowOnce = 1, AllowSession = 2, AlwaysAllow = 3 };
  void answerApproval(const QString &toolCallId, ApprovalDecision decision);
  void clearApprovals(const QString &sessionId) { sessionApprovals_.remove(sessionId); }
  // Plan verdict: approved switches the session to Agent mode and resumes
  // the turn; rejected completes exit_plan as failed with optional feedback.
  void answerPlan(const QString &toolCallId, bool approved, const QString &feedback);
  // Mid-turn steering (Kilo/T3): appends a user message to a running local
  // turn; the next tool round picks it up. Returns false when the session
  // is idle or a non-local engine owns the loop (caller queues instead).
  bool steer(const QString &sessionId, const QString &content, const QJsonArray &attachments);
  // Process-local goal activation (DSH armed/disarmed): automatic rounds
  // only continue while armed. Nothing is armed at startup; a human turn,
  // /goal, the goal bar, or a model resume in a human turn arms it.
  void setGoalArmed(const QString &sessionId, bool armed);
  bool goalArmed(const QString &sessionId) const;
  // Goal wakeup suspension (Kilo schedule_wakeup): cancel any pending timer,
  // and re-arm timers for waiting goals restored from disk at startup.
  void cancelGoalWakeup(const QString &sessionId);
  void restoreGoalWakeups();
  // Undo the last compaction from its shadow archive. Returns messages
  // restored, or 0 when there is nothing to restore.
  int restoreLastCompaction(const QString &sessionId);
  // Supplies the current ModelConfig for loop-initiated turns (wakeup goal
  // rounds) that have no originating user turn to inherit from.
  void setModelProvider(std::function<ModelConfig()> provider) { modelProvider_ = std::move(provider); }
  // main.js compactSession: replace older turns with a model summary (when a
  // key is configured) plus the verbatim important facts. `done` reports
  // (compacted, removed, summarized); compactionFinished carries the same.
  void compactSession(const QString &sessionId, const ModelConfig &model, bool automatic,
                      const std::function<void(bool, int, bool)> &done = {},
                      const std::function<void(const QString &)> &failed = {});
  void cancel(const QString &requestId);
  void cancelSession(const QString &sessionId);
  bool isRunning(const QString &sessionId) const;
  bool isCompacting(const QString &sessionId) const;
  int compactionWaiterCount(const QString &sessionId) const;
  QString requestIdFor(const QString &sessionId) const;
  // ACP agent terminals kept alive after their model reply ended.
  QVector<BackgroundProcessInfo> backgroundProcesses(const QString &sessionId) const;
  bool stopBackgroundProcess(const QString &id);

signals:
  void userMessageAdded(const QString &sessionId, const Message &message);
  void assistantStarted(const QString &sessionId, const QString &requestId, const QString &messageId);
  void textDelta(const QString &requestId, const QString &delta);
  void reasoningDelta(const QString &requestId, const QString &delta);
  void toolStarted(const QString &requestId, const ToolCall &call);
  void toolFinished(const QString &requestId, const ToolCall &call);
  void toolOutput(const QString &requestId, const QString &callId, const QString &chunk);
  // Live concrete usage for the running turn (empty/zero until the engine
  // reports it). Emitted at each step_finish / usage boundary so the UI can
  // replace character-based estimates without waiting for turnFinished.
  void liveUsageUpdated(const QString &requestId, const QJsonObject &usage, qint64 contextTokens,
                        const QString &model);
  void turnFinished(const QString &sessionId, const QString &requestId);
  void turnFailed(const QString &sessionId, const QString &requestId, const QString &message, bool aborted);
  void sessionChanged(const QString &sessionId);
  // Transient status line for the transcript (not stored in the session).
  void systemNote(const QString &sessionId, const QString &text);
  void goalChanged(const QString &sessionId);
  void todosChanged(const QString &sessionId);
  void compactionStarted(const QString &sessionId, bool automatic);
  void compactionFinished(const QString &sessionId, bool automatic, int removed, bool summarized);
  // Compaction failed before touching history; the active transcript is intact.
  void compactionFailed(const QString &sessionId, bool automatic, const QString &error, int removed);
  void retryStatus(const QString &requestId, int attempt, const QString &message, qint64 delayMs = 0);
  // Provider rate limit wait: resetAtMs == 0 clears the waiting state.
  void rateLimitStatus(const QString &requestId, qint64 resetAtMs, const QString &message);
  void toolUpdated(const QString &requestId, const ToolCall &call);
  // questions: normalized UserQuestion JSON array for the panel above the composer.
  void questionAsked(const QString &sessionId, const QString &toolCallId, const QJsonArray &questions);
  // A gated tool is paused awaiting the user's approval decision.
  void approvalRequested(const QString &sessionId, const QString &toolCallId, const QString &kind,
                         const QString &description);
  // Plan mode: exit_plan paused the turn awaiting the user's verdict.
  void planProposed(const QString &sessionId, const QString &toolCallId, const QString &planMarkdown);
  void backgroundProcessesChanged(const QString &sessionId);
  // "Used memory": facts recalled into the model context for a turn so the
  // UI can show them and the user can correct them.
  void memoryUsed(const QString &sessionId, const QJsonArray &facts);
  // generate_background staged a draft. The saved background is untouched
  // until the user reviews and saves it in Settings -> Appearance.
  void backgroundDraftGenerated(const QString &stagedName, const QString &prompt,
                                bool usedReference);

private:
  struct Turn;
  struct PendingCompaction;
  void requestCompactionSummary(const std::shared_ptr<PendingCompaction> &pending,
                                const QString &prompt,
                                std::function<void(bool, const QString &)> callback);
  void advanceCompaction(const std::shared_ptr<PendingCompaction> &pending);
  void failCompaction(const std::shared_ptr<PendingCompaction> &pending, const QString &error);
  void finishCompaction(const std::shared_ptr<PendingCompaction> &pending, const QString &summary);
  void cleanupCompactionClient(const std::shared_ptr<PendingCompaction> &pending);
  void recordEngineChanges(const std::shared_ptr<Turn> &turn);
  void applyGoalData(const QString &sessionId, const QJsonObject &data, bool directHuman = true);
  void applyTodoData(const QString &sessionId, const QJsonObject &data);
  void noteToolCallRepeat(const std::shared_ptr<Turn> &turn, const ToolCall &call);
  // Truncates a degenerate repeated-output tail from the turn's content
  // and rendered parts (streaming text loops the tool-batch doom guard
  // cannot see). Sets turn->textLoopDetected when it cuts anything.
  void sanitizeTurnText(const std::shared_ptr<Turn> &turn);
  bool sessionTurnIsGoalRound(const QString &sessionId) const;
  // Agent tool: launches a child turn without blocking the scheduler so
  // several calls in one model turn run concurrently. Completion settles
  // the parent tool call with a status report (completed | partial |
  // failed | cancelled) and only the final report.
  void launchTaskTool(const std::shared_ptr<Turn> &turn, int index);
  void launchTaskChild(const std::shared_ptr<Turn> &turn, int index, const QString &description,
                       const QString &prompt, const AgentRole &role, const QString &resumeId,
                       const QString &modelOverride, bool background);
  void handleSendMessageTool(const std::shared_ptr<Turn> &turn, int index);
  void settleTaskChild(const QString &childRequestId, bool ok, bool aborted, const QString &error);
  void cancelTaskChildren(const std::shared_ptr<Turn> &turn);
  void finishTaskTool(const std::shared_ptr<Turn> &turn, int index, bool ok, const QString &text);
  // Agent swarm: spawn_agent launches a child turn without blocking the
  // scheduler (several in one model message run concurrently); wait/list/
  // cancel manage background workers. Completion settles the parent tool call.
  void launchSpawnTool(const std::shared_ptr<Turn> &turn, int index);
  void launchSpawnRequest(const std::shared_ptr<Turn> &turn, int index, const SpawnRequest &request,
                          bool background, const QString &workspaceOverride = QString());
  void handleReviewAgentTool(const std::shared_ptr<Turn> &turn, int index);
  void handleWaitAgentsTool(const std::shared_ptr<Turn> &turn, int index);
  void finishSwarmWait(const QString &toolCallId, bool timedOut);
  void handleListAgentsTool(const std::shared_ptr<Turn> &turn, int index);
  void handleCancelAgentTool(const std::shared_ptr<Turn> &turn, int index);
  void handleSwarmBoardTool(const std::shared_ptr<Turn> &turn, int index);
  void handleMessageAgentTool(const std::shared_ptr<Turn> &turn, int index);
  void settleSwarmCall(const std::shared_ptr<Turn> &turn, int index, bool ok, const QString &text,
                       const QString &agentId = QString(), const QString &childSessionId = QString(),
                       const QJsonObject &extra = QJsonObject());
  void onSwarmAgentFinished(const AgentResult &result);
  void deliverSwarmResult(const QString &agentId, const AgentResult &result);
  // Reports a child turn's terminal state to SwarmManager (no-op for ordinary
  // turns). Called from finalizeTurn/failTurn.
  void settleSwarmAgent(const std::shared_ptr<Turn> &turn, bool ok, bool aborted);
  // Feeds a worker's provider usage into the swarm budget meter.
  void noteSwarmUsage(const std::shared_ptr<Turn> &turn, const QJsonObject &usage);
  QString swarmAgentIdForSession(const QString &sessionId) const;
  // A worker's approval/question is presented in its parent's UI queue, with
  // a prefix naming the worker.
  QString swarmUiSessionFor(const QString &sessionId) const;
  QString swarmUiPrefixFor(const QString &sessionId) const;
  void reportDefinitionWarnings(const QString &sessionId, const QString &workspaceRoot);
  void handleQuestionTool(const std::shared_ptr<Turn> &turn, int index);
  void handleExitPlanTool(const std::shared_ptr<Turn> &turn, int index);
  void handleSkillTool(const std::shared_ptr<Turn> &turn, int index);
  void dismissPendingQuestions(const QString &sessionId);
  void dismissPendingApprovals(const QString &sessionId);
  void dismissPendingPlans(const QString &sessionId);
  // Internal follow-up turns (goal rounds, background results): queued
  // behind a running turn or pending compaction, drained at turn end.
  bool queueStart(const Request &request);
  void drainQueuedStarts(const QString &sessionId);
  bool beginGoalRoundNow(Session *session, const ModelConfig &model);
  void applyWakeupData(const QString &sessionId, const QJsonObject &data, const ModelConfig &model);
  void armWakeupTimer(const QString &sessionId, qint64 dueAtMs, const QString &id);
  void onWakeupFire(const QString &sessionId, const QString &id);
  void deliverBackgroundResult(const QString &childRequestId, bool ok, const QString &text);
  void embedTurnChanges(const std::shared_ptr<Turn> &turn);
  void finishTiming(const std::shared_ptr<Turn> &turn);
  bool beginTurn(const Request &request);
  void runModel(const std::shared_ptr<Turn> &turn);
  void runCliEngine(const std::shared_ptr<Turn> &turn, const Session &session);
  void runExternalEngine(const std::shared_ptr<Turn> &turn, const Session &session,
                         const QString &engine);
  void runAcpEngine(const std::shared_ptr<Turn> &turn, const Session &session,
                    const QString &engine);
  // OPENCODE_CONFIG_CONTENT (skills + permission asks) and API key/named
  // secrets for OpenCode ACP processes.
  QHash<QString, QString> openCodeEnvironment(const QString &root) const;
  // OpenCode manages its own conversation state, so manual /compact is
  // forwarded as the `/compact` prompt on the existing ACP session.
  void startAcpCompaction(Session *session, bool automatic,
                          const std::function<void(bool, int, bool)> &done,
                          const std::function<void(const QString &)> &failed);
  // External-engine stall watchdog: external processes (CLI/ACP) have no
  // token stream to bound like ChatClient's 180s stall timer, so a hung
  // engine would hold the turn (and its process) forever. Armed at engine
  // start, restarted on every outbound activity signal, fires after
  // 15 minutes without any engine output.
  void armEngineStallWatchdog(const std::shared_ptr<Turn> &turn);
  // Kilo max-steps: at the tool-round cap, arm one final text-only round
  // (tools disabled) so the model summarizes instead of a canned stop note.
  // Local-loop only; returns false when not eligible/already armed.
  bool beginSummaryRound(const std::shared_ptr<Turn> &turn);
  void noteEngineActivity(const QString &requestId);
  void settleRunningTools(const std::shared_ptr<Turn> &turn);
  // True while this turn is waiting on delegated work (foreground task child,
  // wait_agents, swarm workers, background subagents): the engine watchdog
  // must not treat the parent's silence as a stalled engine.
  bool hasLiveChildWork(const std::shared_ptr<Turn> &turn) const;
  void onStreamFinished(const std::shared_ptr<Turn> &turn, const QString &reason);
  void executeNextTool(const std::shared_ptr<Turn> &turn);
  // Tool scheduler: preparation (gates/hooks) is sequential in model
  // order; prepared parallel-safe tools execute concurrently (cap 8) with
  // drain barriers for pause/sequential-class tools. See executeNextTool.
  ToolContext buildToolContext(const Session &session, const Turn &turn, bool approvedOnce,
                               const QSet<QString> &grantedKinds);
  void launchRegistryTool(const std::shared_ptr<Turn> &turn, int index, const ToolRegistry &registry);
  void applyToolData(const std::shared_ptr<Turn> &turn, const ToolResult &result);
  void finalizeTurn(const std::shared_ptr<Turn> &turn);
  void failTurn(const std::shared_ptr<Turn> &turn, const QString &message, bool aborted);
  void maybeStartGoalRound(const std::shared_ptr<Turn> &turn);
  QVector<ChatTurnMessage> buildMessages(const Session &session, const Turn &turn) const;
  // Shared complete-context prompt for CLI/ACP engines: complete
  // compaction summary first, then retained messages + tool results within
  // the model token budget, then the latest user message exactly once.
  QString buildEngineContextPrompt(const Session &session, const Turn &turn) const;
  QString systemPrompt(const Session &session) const;
  // Nested workspace-instruction tracking: digest map per session plus
  // notices queued for the next built request (mutable: buildMessages
  // is const and drains them).
  void noteInstructionTouch(const QString &sessionId, const QString &workspaceRoot,
                            const QString &filePath) const;
  QStringList drainInstructionNotices(const QString &sessionId, const QString &workspaceRoot) const;
  void seedInstructionDigests(const QString &sessionId, const QString &workspaceRoot) const;
  const QVector<HookSpec> &hooksFor(const QString &sessionId, const QString &workspaceRoot);
  HookDecision runSessionHooks(const QString &sessionId, const QString &workspaceRoot,
                               const QString &event, const QString &matcherName,
                               const QJsonObject &payload);
  QJsonObject hookBasePayload(const QString &sessionId, const QString &workspaceRoot) const;
  void persistAssistant(const std::shared_ptr<Turn> &turn);

  ConversationStore *store_;
  AppSettings *settings_;
  BridgeToolHandler bridgeToolHandler_;
  QHash<QString, std::shared_ptr<Turn>> turns_; // by request id
  QHash<QString, std::shared_ptr<PendingCompaction>> compactions_;
  QSet<QString> armedGoals_; // session ids whose goal may auto-continue now
  QHash<QString, QVector<Request>> queuedStarts_; // session id -> internal follow-ups
  QHash<QString, class QTimer *> wakeupTimers_;   // session id -> pending goal wakeup
  struct BackgroundTask {
    QString parentSessionId;
    QString childSessionId;
    QString description;
    ModelConfig model;
    int depth = 0;
    qint64 startedAt = 0;
    QMetaObject::Connection finishedConn;
    QMetaObject::Connection failedConn;
  };
  QHash<QString, BackgroundTask> backgroundTasks_; // child request id -> task
  // Foreground task children: child request id -> waiting parent tool call.
  struct PendingTaskCall {
    std::shared_ptr<Turn> turn;
    int index = -1;
    QString childSessionId;
    QString description;
    qint64 startedAt = 0;
    QMetaObject::Connection finishedConn;
    QMetaObject::Connection failedConn;
    QMetaObject::Connection toolConn;
  };
  QHash<QString, PendingTaskCall> taskCalls_;
  QVector<AgentRole> sessionAgentDefs_;
  QSet<QString> reportedWarnings_;
  struct PendingSwarmSpawn {
    std::shared_ptr<Turn> turn;
    int index = -1;
  };
  struct PendingSwarmWait {
    std::shared_ptr<Turn> turn;
    int index = -1;
    QStringList agentIds;
    class QTimer *timer = nullptr;
  };
  struct BackgroundSwarm {
    QString parentSessionId;
    ModelConfig model;
    int depth = 0;
    QString label;
  };
  std::unique_ptr<SwarmManager> swarm_;
  QHash<QString, PendingSwarmSpawn> swarmSpawns_; // agent id -> foreground tool call
  QHash<QString, BackgroundSwarm> backgroundSwarms_; // agent id -> auto-delivery
  QHash<QString, PendingSwarmWait> swarmWaits_; // wait_agents tool call id -> pending wait
  QHash<QString, QString> swarmAgentByRequest_; // child request id -> agent id
  struct PendingQuestion {
    QString sessionId;
    QJsonArray questions; // normalized UserQuestion JSON
    std::function<void(bool, const QJsonObject &)> reply; // answered=false when dismissed/cancelled
  };
  QHash<QString, PendingQuestion> pendingQuestions_; // tool call id -> pending question
  struct PendingAcpApproval {
    ApprovalDecision decision = ApprovalDecision::Deny;
    QEventLoop *loop = nullptr;
  };
  QHash<QString, PendingAcpApproval> pendingAcpApprovals_;
  struct PendingApproval {
    QString sessionId;
    QString kind;
    QString toolName; // MCP qualified name for per-tool grants
    std::shared_ptr<Turn> turn;
    int index = -1;
  };
  QHash<QString, PendingApproval> pendingApprovals_; // tool call id -> paused gated tool
  struct PendingBridgeApproval {
    QString sessionId;
    QString toolName;
    QString kind;
    ToolDone done;
    std::function<void()> proceed;
  };
  QHash<QString, PendingBridgeApproval> pendingBridgeApprovals_; // ACP bridge MCP approvals
  QHash<QString, QSet<QString>> sessionApprovals_; // session id -> kinds allowed for the session
  QHash<QString, std::shared_ptr<FsObservations>> fsObservations_; // session -> fs guard store
  QHash<QString, QVector<HookSpec>> hooksBySession_; // session -> loaded hooks.json specs
  QSet<QString> hookStartedSessions_; // sessions that already fired SessionStart
  std::shared_ptr<FsObservations> observationsFor(const QString &sessionId);
  mutable QHash<QString, QHash<QString, QString>> instructionDigests_; // session -> path -> digest
  // Discovery caches (fingerprint-validated): systemPrompt() runs every
  // model round, and re-reading every instruction/skill file each time
  // is pure waste when nothing changed.
  mutable QHash<QString, QString> instructionFps_;
  mutable QHash<QString, QString> memoryFps_;
  mutable QHash<QString, QString> memoryCache_; // workspace+query -> rendered recall section
  void extractMemoriesForTurn(const std::shared_ptr<Turn> &turn);
  mutable QHash<QString, InstructionChain> instructionCache_;
  mutable QHash<QString, QString> skillsFps_;
  mutable QHash<QString, QVector<Skill>> skillsCache_;
  mutable QHash<QString, QStringList> pendingInstructionNotices_; // session -> queued notices
  struct PendingPlan {
    QString sessionId;
    std::shared_ptr<Turn> turn;
    int index = -1;
  };
  QHash<QString, PendingPlan> pendingPlans_; // tool call id -> paused exit_plan
  std::function<ModelConfig()> modelProvider_;
  McpManager *mcp_ = nullptr;
  McpBridge *bridge_ = nullptr;
  BackgroundProcessManager *bgProcesses_ = nullptr;
  PreviewHandler previewHandler_;
  PreviewHandler appHandler_;
};

} // namespace lazycoder
