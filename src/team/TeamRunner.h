#pragma once
#include <QTimer>
#include <QObject>
#include <QStringList>
#include <functional>

#include "TeamProjects.h"
#include "agent/agentloop.h"
#include "core/settings.h"

namespace lazycoder {
class ConversationStore;
class McpManager;
class ModelCatalog;
struct ModelPickerData;
} // namespace lazycoder

// Which engine/model a role runs on, resolved from its picker choice.
struct TeamRoleEngine {
    QString engine; // local | claude | opencode | antigravity
    QString model;
};

// Per-role token/cost totals collected from that role's chat session.
struct TeamRoleUsage {
    qint64 inputTokens = 0;
    qint64 outputTokens = 0;
    qint64 totalTokens = 0;
    bool hasCost = false;
    double cost = 0;
};

// Map a saved role model (bare id or house display name) to an engine using
// the shared catalog snapshot (free OpenCode ids, detected Antigravity ids,
// Claude presets). Pure: unit-testable without any loop.
TeamRoleEngine resolveTeamRoleEngine(const Role& role, const lazycoder::ModelPickerData& catalog);

// Parse the lead's plan reply into tickets. Expected lines:
//   TICKET: <title> | OWNER: <role name> | CHECK: <command>
// Falls back to tagging the title only; empty when no TICKET: lines exist.
QVector<Ticket> parsePlanTickets(const QString& reply, const QVector<Role>& roles, QString* error = nullptr);

// Keyword-overlap score of a user instruction against a ticket (title and
// goal weigh most). Used to hand a request to the role working on it.
int teamTicketMatchScore(const QString& message, const Ticket& ticket);

// Strict structured senior verdict (JSON block with verdict=approve|changes,
// reasons and evidence). Malformed/missing verdicts are non-approval.
struct SeniorVerdict {
    bool parsed = false;
    bool approve = false;
    QString verdict;
    QString reasons;
    QStringList evidence;
};
SeniorVerdict parseSeniorVerdict(const QString& reply);
bool teamSeniorApproves(const QString& reply);

// Executes team projects: one code-controlled schedule (lead plans, juniors
// work tickets sequentially, senior reviews) driving one AgentLoop per role
// with a settings clone carrying that role's engine/model/system prompt.
// Role sessions live in the shared ConversationStore, so they also appear
// as ordinary chats in the sidebar under the project folder.
class TeamRunner : public QObject {
    Q_OBJECT
public:
    TeamRunner(lazycoder::ConversationStore* store, lazycoder::AppSettings* liveSettings,
               lazycoder::ModelCatalog* catalog, QObject* parent = nullptr);

    void setEndpointApiKey(std::function<QString()> fn) { endpointApiKey_ = std::move(fn); }
    void setContextLimit(std::function<int(const QString&)> fn) { contextLimit_ = std::move(fn); }
    void setMcpManager(lazycoder::McpManager* manager);
    void setPreviewHandler(std::function<lazycoder::ToolResult(const QString&, const QString&, const QString&, const QJsonObject&)> fn)
    {
        previewHandler_ = std::move(fn);
    }

    // (Re)register roles from the editor; creates per-role runtime state.
    void syncRoles(const QVector<Role>& roles);
    QVector<Role> roles() const;
    const Role* roleById(const QString& id) const;

    QVector<TeamProject> projects() const { return projects_; }
    const TeamProject& project() const { return project_; }
    bool hasProject() const { return hasProject_; }
    const QVector<Ticket>& tickets() const { return project_.tickets; }
    int stage() const { return stage_; } // mirrors TeamProject::stage
    bool paused() const { return paused_; }

    // Create + persist a workspace (name/folder/prompt), open a chat session
    // per role, and start the lead's planning turn. Returns false with
    // `error` set when the folder/name are unusable.
    bool createProject(const QString& name, const QString& folder, const QString& prompt, QString* error);
    // Load a saved project (sessions re-bound, missing ones recreated).
    // A project left Running (app closed / switched away mid-work) resumes
    // automatically; Planned projects wait for approval as before.
    bool openProject(const QString& projectId);
    // Startup: resume the first persisted Running project in the background.
    void resumeRunningProjects();

    bool planning() const { return anyRolePhase(Phase::LeadPlan); }
    void runWatchdogOnce();
    bool hasAnyExecution() const { return !roleExec_.isEmpty(); }
    int iteration() const { return project_.iteration; }
    int maxIterations() const { return project_.maxIterations; }
    double costCapUsd() const { return project_.costCapUsd; }
    int timeCapMinutes() const { return project_.timeCapMinutes; }
    double totalCostUsd() const;
    QString stopReason() const { return project_.stopReason; }
    QString waitingReason() const { return project_.waitingReason; }
    QStringList lockedChecks() const { return project_.lockedChecks; }
    bool checksApproved() const { return project_.checksApproved; }
    int maxConcurrency() const { return project_.maxConcurrency; }
    void setMaxConcurrency(int value);
    void setLimits(int maxIterations, double costCapUsd, int timeCapMinutes);
    // Lock user goal/acceptance checks after the one-time approval.
    void setAcceptanceChecks(const QStringList& checks, bool approved);
    void resumeAfterStop(); // clear stop reason and restart scheduler
    // (Re)run the lead's planning turn for the open project. Used at create
    // time and to recover a project that was closed mid-plan.
    void makePlan();
    void approveAndStart(); // Planned -> Running: kick the executor.
    void setPaused(bool paused);
    void interruptRole(const QString& roleId);
    void reassignTicket(const QString& ticketId, const QString& roleId);
    void retryTicket(const QString& ticketId); // Blocked/Failed -> Waiting, continue

    // Board prompt bar: route to the matching ticket's owner, or queue a
    // new ticket for the best-matching junior and start it when running.
    void submitProjectPrompt(const QString& text);
    void submitPmMessage(const QString& text);
    void handlePmEvent(const QString& type, const QString& details, const QString& affected);

    // Role chat: status questions are answered from board state in code;
    // instructions matching another role's ticket are handed to that role
    // (and noted there + on the ticket); anything else goes to this role.
    // Returns the routing reply line shown in the clicked chat.
    QString submitToRole(const QString& roleId, const QString& text, const QString& mode = QString());

    bool roleRunning(const QString& roleId) const;
    QString roleActivity(const QString& roleId) const;
    QString roleState(const QString& roleId) const; // idle | working | reviewing | blocked
    QString roleCurrentTicket(const QString& roleId) const; // "T1 title" or empty
    TeamRoleUsage roleUsage(const QString& roleId) const;
    QStringList activityFeed() const { return hasProject_ ? project_.activityLog : QStringList{}; }
    QString roleSessionId(const QString& roleId) const;
    QString transcriptFor(const QString& roleId) const;

    // Grok-bot-style team chat: @mentions, replies, bot creation, bot-to-bot
    // messages and generative UI cards stored in the shared chat stream.
    void setAutonomousRetry(bool enabled) { autonomousRetry_ = enabled; }
    bool autonomousRetry() const { return autonomousRetry_; }
    QVector<TeamChatEvent> chatEvents() const { return hasProject_ ? project_.chatEvents : QVector<TeamChatEvent>{}; }
    QStringList mentionedRoleIds(const QString& text) const;
    QString createBot(const QString& name, RoleKind kind, const QString& prompt,
                      const QString& modelId = QString(), const QString& createdBy = QStringLiteral("user"),
                      const QString& parentId = QString());
    bool sendBotMessage(const QString& fromRoleId, const QString& toRoleId, const QString& text,
                        const QString& replyToId = QString());
    QString submitTeamMessage(const QString& text, const QString& replyToRoleId = QString(),
                              const QString& replyToMessageId = QString(),
                              const QString& channel = QStringLiteral("general"));
    QString renderUi(const QJsonObject& ui, const QString& roleId = QString());
    QString roleNameFor(const QString& roleId) const;

    // Live-view accessors for the role chat page (ThreadView wiring).
    lazycoder::AgentLoop* loopFor(const QString& roleId);
    const lazycoder::Session* roleSession(const QString& roleId) const;
    QStringList extraLog(const QString& roleId) const;
    QString streamingText(const QString& roleId) const;
    QString currentRequestId(const QString& roleId) const;
    lazycoder::AppSettings* liveSettings() const { return live_; }

signals:
    void boardChanged();
    void chatChanged(const QString& roleId);
    void notifyUser(const QString& text);
    void projectSaved();

private:
    enum class Phase { None, LeadPlan, OwnerWork, SeniorReview, DirectChat, PmReplan };
    struct RoleExecution {
        QString ticketId;
        QString requestId;
        Phase phase = Phase::None;
        int nudges = 0;
    };
    struct RoleAgent {
        Role role;
        lazycoder::AppSettings settings; // clone, refreshed per turn
        lazycoder::AgentLoop* loop = nullptr;
        QString sessionId;
        QString activity = QStringLiteral("Idle");
        QStringList extraLog;     // routing/status lines not in the store
        QStringList pendingNotes; // user instructions awaiting delivery
        QString streaming;        // live assistant tail for the chat view
        QString currentRequestId;
        int changesBeforeTurn = 0;
        qint64 lastActivityAt = 0;
        int lastContextEventCount = 0;
        int lastNoteCount = 0;
        QString pendingReplyToId;
        bool pendingDirectReply = false;
    };
    lazycoder::AgentLoop* ensureLoop(const QString& roleId);
    RoleAgent* agent(const QString& roleId);
    const RoleAgent* agent(const QString& roleId) const;
    void applyRoleSettings(RoleAgent& agent);
    lazycoder::ModelConfig modelConfigFor(const RoleAgent& agent) const;
    QString sessionModeFor(const Role& role) const;
    QString ensureRoleSession(RoleAgent& agent);
    bool startTurn(const QString& roleId, const QString& content, const QString& mode, Phase phase,
                   const QString& ticketId = QString());
    bool anyRolePhase(Phase phase) const;
    QString executionTicketForRole(const QString& roleId) const;
    bool roleIdReusable(const QString& roleId) const;
    bool executeCheckCommand(const QString& command, QString* output) const;
    bool runTicketCheck(Ticket& ticket);
    bool runAcceptanceChecks(QString* failureSummary);
    void finishWorkIteration();
    void scheduleReadyTickets();
    void countCost(const QString& roleId);
    void drainNotes(RoleAgent& agent, QString* prefix);
    void kickContinue();
    void runOwnerTurn(int index);
    void runSeniorTurn(int index);
    void fallbackPlan();
    int nextWaitingIndex() const;
    int ticketIndex(const QString& ticketId) const;
    // Ticket owner role id, falling back to matching the owner display name
    // (covers a role deleted and re-created with the same name).
    QString effectiveRoleId(const Ticket& ticket) const;
    QString pickReviewer(const Ticket& ticket) const;
    QString lastAssistantText(const QString& sessionId) const;
    QString collectDiff(const QString& sessionId, int changesBefore) const;
    QString composeStatusReport() const;
    int bestTicketForMessage(const QString& text) const;
    void deliverNote(const QString& targetRoleId, const QString& text, const QString& fromRoleName);
    void finishPhase(const QString& roleId, const QString& requestId, bool ok, bool aborted,
                     const QString& error);
    QString appendChatEvent(const QString& kind, const QString& senderRoleId,
                            const QString& senderName, const QString& targetRoleId,
                            const QString& text, const QString& channel = QStringLiteral("general"),
                            const QJsonObject& data = QJsonObject(),
                            const QString& replyToId = QString());
    void postSystemChat(const QString& text, const QString& roleId = QString());
    QString buildSharedContext(RoleAgent& a);
    QString stripMentionTokens(const QString& text, const QStringList& names) const;
    QStringList mentionTokens(const QString& text) const;
    bool executeTeamDirective(const QString& roleId, const QString& name, const QJsonObject& args,
                              QString* message);
    void processInlineDirectives(const QString& roleId, const QString& reply);
    void scheduleAutonomousRetry(const QString& roleId, Phase phase, const QString& ticketId,
                                 const QString& reason);
    void resumeNextRunningProject();
    void syncRolesAfterPmCreate(const QVector<Role>& before, const QVector<Role>& after,
                                const QString& creatorId);
    // MCP bridge tools for Team Mode (plan_tickets/submit_result/submit_review).
    bool handleBridgeTool(const QString& roleId, const QString& sessionId, const QString& name,
                          const QJsonObject& args,
                          const lazycoder::AgentLoop::BridgeDone& done);
    QString structuredReplyFor(const QString& roleId, const QString& toolName,
                               const QString& fallback) const;
    void detachInFlightForNewProject();
    void persist();
    void postPmSystemCard(const QString& text);
    void setTicketActivity(int index, const QString& text);
    void recordActivity(const QString& text);

    lazycoder::ConversationStore* store_ = nullptr;
    lazycoder::AppSettings* live_ = nullptr;
    lazycoder::ModelCatalog* catalog_ = nullptr;
    lazycoder::McpManager* mcp_ = nullptr;
    std::function<QString()> endpointApiKey_;
    std::function<int(const QString&)> contextLimit_;
    std::function<lazycoder::ToolResult(const QString&, const QString&, const QString&, const QJsonObject&)> previewHandler_;

    QHash<QString, RoleAgent> agents_;
    QHash<QString, QDateTime> pmEventLastRun_;
    QStringList roleOrder_;
    QVector<TeamProject> projects_;
    TeamProject project_;
    bool hasProject_ = false;
    int stage_ = 0; // 0 planned, 1 running, 2 paused (mirrors paused_), 3 finished
    bool paused_ = false;
    QTimer* watchdog_ = nullptr;
    void watchdogTick();
    int seniorRetries_ = 0;
    int planRetries_ = 0;
    int planNudges_ = 0;
    double countedCost_ = 0;
    QHash<QString, RoleExecution> roleExec_;
    // Structured results submitted through the MCP bridge, keyed by role id.
    // Cleared at each startTurn and preferred over fenced-JSON parsing when
    // the role's turn finishes.
    QHash<QString, QJsonObject> bridgeToolResults_;
    QHash<QString, QSet<QString>> bridgeDirectiveSignatures_;
    QSet<QString> watchdogNotified_;
    QSet<QString> sharedContextReported_;
    QStringList lastCheckOutputs_;
    // Every in-flight request is tagged with the project id + open generation
    // that started it; late results from a previous team are ignored instead
    // of being applied to the newly opened project.
    QHash<QString, QString> requestProject_;
    QHash<QString, quint64> requestGeneration_;
    quint64 projectGeneration_ = 0;
    QString activeTicketId_;
    bool interruptRequested_ = false;
    bool autonomousRetry_ = false;
    QHash<QString, int> autonomousRetryCounts_;
    QSet<QString> autonomousRetryPending_;
    QHash<QString, QString> directRetryPrompts_;
    QString lastPmReplanPrompt_;
};
