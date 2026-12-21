// Front-end-agnostic controller for the LazyCode terminal client. Owns the
// shared profile state (AppSettings, ConversationStore, vault-backed
// secrets), one AgentLoop with every engine the desktop app supports
// (local endpoint, Claude, OpenCode, Antigravity, generic CLI, ACP hosting),
// the MCP manager, the model catalog, and slash-command dispatch. The TUI
// and plain front-ends only render signals and forward user input here, so
// both share identical behaviour with the GUI app's MainWindow wiring.
#pragma once

#include "agent/agentloop.h"
#include "authcli.h"
#include "catalog.h"
#include "clioptions.h"
#include "core/conversationstore.h"
#include "core/settings.h"
#include "transcript.h"

#include <QHash>
#include <QObject>
#include <QPointer>

template <typename T>
class QFutureWatcher;

namespace lazycoder {

class McpManager;
class Updater;
struct UsageSummary;

struct PendingApprovalUi {
  QString sessionId;
  QString toolCallId;
  QString kind; // read | write | command
  QString description;
};

struct PendingQuestionUi {
  QString sessionId;
  QString toolCallId;
  QJsonArray questions; // normalized UserQuestion JSON (tools.h shape)
};

struct PendingPlanUi {
  QString sessionId;
  QString toolCallId;
  QString planMarkdown;
};

struct SlashOutcome {
  bool handled = false;
  bool exitRequested = false;
  enum class Picker { None, Model, Effort, Session, Permissions, Agents } picker = Picker::None;
  bool showHelp = false;
  QString payloadText; // rendered as a system block by the front-end
  QString submitContent; // non-empty = submit as a user turn
  QJsonArray submitAttachments;
  QString submitMode; // empty = current session mode
};

// A known slash command alone on the last line of a multi-line draft:
// the draft text before it plus the command to dispatch for that line.
struct TrailingSlashCommand {
  bool found = false;
  QString body; // text before the command line, trimmed
  QString command; // canonical command token (e.g. "/exit", "/skill:<name>")
  QString argument; // remainder of the command line, trimmed
};

struct SubagentRow {
  QString id;        // swarm agent id or child session id
  QString sessionId; // child session id (openable transcript)
  QString label;
  QString role;
  QString state;     // queued | running | waiting | completed | failed | cancelled
  QString action;    // live currentAction or result preview
  qint64 tokens = 0;
  qint64 elapsedMs = 0;
  bool active = false;
  bool isSwarm = false;
};

struct MentionExpansion {
  QString content;
  QJsonArray attachments;
};

class CliApp : public QObject {
  Q_OBJECT
public:
  CliApp(const CliOptions &options, QObject *parent = nullptr);
  ~CliApp() override;
  // Synchronous final save before an immediate process exit.
  void flushForExit();

  // Load settings/store, wire the agent loop. Returns false with `error` set
  // when the workspace cannot be resolved; front-ends print it and exit.
  bool init(QString *error);
  void startDeferred(); // MCP start + catalog fetch + crash recovery, after first paint
  // Reopen and (when ready/recent) continue a task left running by a dead process.
  void recoverInterruptedTask();

  const AppSettings &settings() const { return settings_; }
  const Transcript &transcript() const { return transcript_; }
  ConversationStore *store() const { return store_; }
  AgentLoop *agentLoop() const { return agent_; }
  ModelCatalog *catalog() const { return catalog_; }
  const QString &workspaceRoot() const { return workspaceRoot_; }
  QString activeSessionId() const { return activeSessionId_; }
  Session *activeSession() { return store_ ? store_->find(activeSessionId_) : nullptr; }
  const Session *activeSession() const { return store_ ? store_->find(activeSessionId_) : nullptr; }
  // /btw side chat (split pane): a hidden "ask" session linked to the
  // active task, seeded with a context snapshot the agent loop reads
  // from extra.btwContext. The main session is never replaced.
  QString sideSessionId() const { return sideSessionId_; }
  Session *sideSession() { return store_ && !sideSessionId_.isEmpty() ? store_->find(sideSessionId_) : nullptr; }
  const Transcript &sideTranscript() const { return sideTranscript_; }
  QString sideContextLabel() const;
  bool sideIsRunning() const;
  bool btwOpen() const { return !sideSessionId_.isEmpty(); }
  void openBtw(const QString &question = {});
  void closeBtw();
  bool submitSide(const QString &content, const QJsonArray &attachments = {});
  QString mode() const;
  bool isRunning() const;
  bool isCompacting() const;
  qint64 compactionElapsedMs() const;
  QString runningRequestId() const;
  int queuedCount() const;
  struct QueuedMessage {
    QString content;
    QString mode;
    QJsonArray attachments;
  };
  QVector<QueuedMessage> queuedMessages() const;
  bool sendQueuedNow(int index);
  bool takeQueued(int index, QueuedMessage *out);
  bool removeQueued(int index);
  // Claude Code parity: Up/Esc on an empty prompt pulls the queued messages
  // back into the editor (they are removed from the queue). Attachments stay
  // queued. Returns the joined text, empty when nothing was popped.
  QString popQueuedForEditing();

  // Model routing (mirrors MainWindow::modelConfig/endpointApiKey).
  ModelConfig modelConfig() const;
  QString endpointApiKey() const;
  bool endpointReady() const;
  bool ensureModelReady(QString *error) const;
  QString effectiveModelDisplay() const;
  QString engineDisplay() const;
  QStringList effortsForCurrent() const;

  // Sessions.
  void newSession();
  bool openSession(const QString &sessionId);
  bool continueLastSession();
  QVector<Session *> workspaceSessions() const;
  QString sessionModelDisplay(const Session &session) const;
  // Subagents & swarm workers belonging to the active session (live first).
  QVector<SubagentRow> activeSubagents() const;
  bool cancelSubagent(const QString &agentId);
  bool isViewingSubagent() const;
  QString subagentParentSessionId() const;
  bool returnToParentSession();

  // Turns.
  bool submit(const QString &content, const QJsonArray &attachments = {});
  void cancelActive();
  void retryActive();
  bool startTurn(const QString &sessionId, const QString &content, const QString &mode,
                 const QJsonArray &attachments, bool retry = false);

  // @file mentions -> inline text + image attachments (mirrors Composer).
  MentionExpansion expandMentions(const QString &content) const;

  // Slash commands. Front-ends pass the raw command line (starting with '/')
  // and act on the outcome (open a picker, show help, exit, submit, ...).
  SlashOutcome dispatchSlash(const QString &command, const QString &argument);
  // If `text` is multi-line and its last line is a known slash command
  // (outside any ``` fence), split it out so the front-end can send the
  // preceding lines and then dispatch the command — a trailing "/exit"
  // leaves instead of being sent to the model as chat text.
  static TrailingSlashCommand splitTrailingSlashCommand(const QString &text);
  static QStringList slashCommands();
  // Short one-liner shown beside the command in the TUI autocomplete.
  static QString slashCommandDescription(const QString &command);
  static QString slashHelpText();

  // Picker selections.
  void selectProviderModel(const QString &provider, const QString &model);
  void selectEffort(const QString &level);
  void setMode(const QString &mode);
  void setPermissions(bool read, bool write, bool commands);

  // Pending interactions (approval / question / plan panels) for the
  // active session; pauses on background sessions are kept until their
  // session is opened (or dismissed by the loop on cancel/failure).
  const PendingApprovalUi &pendingApproval() const;
  const PendingQuestionUi &pendingQuestion() const;
  const PendingPlanUi &pendingPlan() const;
  bool hasPendingApproval() const;
  bool hasPendingQuestion() const;
  bool hasPendingPlan() const;
  void answerApproval(AgentLoop::ApprovalDecision decision);
  void answerQuestion(const QJsonObject &answers, bool dismissed);
  void answerPlan(bool approved, const QString &feedback);

  // Sign-in (LazyCode website token). The front-end prints the URL and opens
  // the browser; completion arrives via signedInChanged.
  void beginSignIn();
  // Manual token entry (paste flow): stores the token like the browser flow.
  bool completeSignInWithToken(const QString &token);
  void noteSystem(const QString &text);
  void cancelSignIn() { if (signIn_) signIn_->cancel(); }
  bool signInActive() const;
  QUrl signInUrl() const;
  bool hasWebsiteToken() const;
  void signOut();

  // Diagnostics + usage + misc payloads for slash commands.
  QString doctorText() const;
  QString settingsText() const;
  QString statusText() const;
  QString costText() const;
  QString toolsText() const;
  QString mcpText() const;
  QString changesText() const;
  QString filesText() const;
  void requestUsage(); // async; result via usageReady(QString)

  bool compactNow();
  bool uncompactNow();
  QJsonArray todos() const;

  // Live stats for status lines (generation-active clock, like the GUI).
  // Output tokens produced by the running turn: the provider's reported
  // output usage when it has arrived, else the streamed-character estimate
  // (text + reasoning + tool-call arguments).
  qint64 liveOutputTokens() const;
  double liveTokensPerSecond() const;
  qint64 turnElapsedMs() const;
  qint64 sideElapsedMs() const;
  QJsonObject sessionUsage(const Session &session) const;
  // Non-empty once an automatic background update has finished installing.
  QString updatedVersion() const { return updatedVersion_; }

signals:
  void transcriptChanged();
  void stateChanged(); // running/queue/elapsed relevant state changed
  void sessionOpened(const QString &sessionId);
  void toast(const QString &message, bool error = false);
  void signInUrlReady(const QUrl &url);
  void signedInChanged();
  void usageReady(const QString &text);
  void catalogChanged();
  void pendingChanged();
  // Streaming passthroughs for the plain/print front-ends.
  void streamedText(const QString &requestId, const QString &delta);
  void streamedReasoning(const QString &requestId, const QString &delta);
  void streamedToolStarted(const QString &requestId, const ToolCall &call);
  void streamedToolFinished(const QString &requestId, const ToolCall &call);
  void turnDone(const QString &sessionId, const QString &requestId);
  void turnError(const QString &sessionId, const QString &requestId, const QString &message,
                 bool aborted);

private:
  struct Queued {
    QString content;
    QString mode;
    QJsonArray attachments;
  };
  struct Live {
    QString sessionId;
    qint64 startedMs = 0;
    qint64 generationMs = 0;
    qint64 lastDeltaMs = 0;
    // Every output character the turn produced: streamed text, reasoning and
    // tool-call arguments (the code the model writes through tools). The
    // transcript's streaming text alone stalled the counter on tool-heavy
    // turns, where the model writes code instead of prose.
    qint64 outputChars = 0;
    // Text + reasoning characters only: they drive the generation-active
    // clock, so tok/s stays measured against the deltas that produced it.
    qint64 streamedChars = 0;
    bool sawDelta = false;
  };

  // Usage-limit recovery (T3 "Resume at reset" / "Snooze until reset").
  struct LimitRecovery {
    qint64 resetAtMs = 0;
    bool autoResume = false;
    bool snoozed = false;
  };
  void noteUsageLimit(const QString &sessionId, const QString &message);
  void armLimitReset(const QString &sessionId, qint64 atMs);
  void handleLimitReset(const QString &sessionId);
  void resumeLimitTurn(const QString &sessionId);

  void saveSettings();
  void flushQueue(const QString &sessionId);
  void onUsageFinished();
  void startAutoUpdate();
  void installCliUpdate(const QString &version, const QString &packagePath);
  Session *ensureSessionForSubmit(const QString &content);
  QString titleFrom(const QString &content) const;

  CliOptions opts_;
  AppSettings settings_;
  QString apiKey_;
  ConversationStore *store_ = nullptr;
  AgentLoop *agent_ = nullptr;
  McpManager *mcp_ = nullptr;
  ModelCatalog *catalog_ = nullptr;
  WebsiteSignIn *signIn_ = nullptr;
  QString workspaceRoot_;
  QString activeSessionId_;
  Transcript transcript_;
  QString sideSessionId_; // /btw split-pane session (empty = closed)
  Transcript sideTranscript_;
  // Routes an agent event to the transcript of its session (main or /btw
  // side); null for background sessions.
  Transcript *transcriptForSession(const QString &sessionId);
  QHash<QString, QVector<Queued>> queues_;
  QHash<QString, QString> requestSession_;
  QHash<QString, QString> requestMessage_;
  QHash<QString, Live> live_;
  QHash<QString, LimitRecovery> limitRecovery_; // by sessionId
  QHash<QString, qint64> compactingSince_; // by sessionId
  QFutureWatcher<UsageSummary> *usageWatcher_ = nullptr;
  Updater *updater_ = nullptr;
  QString pendingUpdateVersion_;
  QString updatedVersion_;
  QString pendingSkillName_;
  QString pendingSkillBody_;
  QStringList definitionWarnings_;
  QHash<QString, PendingApprovalUi> approvals_; // by toolCallId
  QHash<QString, PendingQuestionUi> questions_; // by toolCallId
  QHash<QString, PendingPlanUi> plans_; // by toolCallId
};

} // namespace lazycoder
