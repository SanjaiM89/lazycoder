// Application shell: titlebar, dock, sidebar, home/task stack, context panel
// and status bar. Owns the store and the agent loop and routes their events to
// the active task while other tasks keep running in the background.
#pragma once

#include "agent/agentloop.h"
#include "agent/skilldraft.h"
#include "core/conversationstore.h"
#include "core/settings.h"
#include "core/theme.h"
#include "platform/providerlimits.h"
#include "platform/usageservice.h"
#include "platform/workspace.h"
#include "ui/threadview.h"
#include "ui/modelcatalog.h"

#include <QFutureWatcher>
#include <QHash>
#include <QSet>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QMainWindow>
#include <QPixmap>
#include <QPointer>
#include <QProcess>

#include <memory>

class QLabel;
class QPushButton;
class QStackedWidget;
class QSystemTrayIcon;

class TeamPage;
class TeamRunner;
class IdePage;
class QShortcut;

namespace lazycoder {

namespace service { class ServiceClient; }
namespace pascal { class PascalPage; }

class Composer;
class ContextPanel;
class ContextMenu;
class DockerPanel;
class HomeView;
class IconButton;
class PillButton;
class Sidebar;
class SwarmPanel;
class TitleBar;
class NotificationCenter;
class PreviewPanel;
class AppController;
class UsageService;
class Updater;
class McpManager;
class ChatView;
class ChatRegistry;
class SplitArea;
class WindowManager;

struct MainWindowPerfProbe;

class MainWindow : public QMainWindow {
  Q_OBJECT
public:
  friend struct MainWindowPerfProbe;
  friend class ChatView;
  friend class ChatRegistry;
  friend class WindowManager;
  struct ComposerTotalsCache;
  struct BackgroundEntry {
    QString key;
    QString kind; // shell | terminal
    QString command;
    QString shellId;
    QString toolId;
    QString messageId;
    QString processId; // BackgroundProcessManager id for ACP background terminals
    int pid = 0;
    QString status; // running | background
  };

  explicit MainWindow(const QString &workspaceOverride = QString(), QWidget *parent = nullptr);
  ~MainWindow() override;
  // Composer backing the chat picker, so Team Mode can host an independent
  // model picker fed from the same app data without touching chat selection.
  Composer *modelComposer() const;
  ModelCatalog *modelCatalog() { return &catalog_; }
  void openSettingsTab(const QString &tab) { showSettingsTab(tab); }
  void openTask(const QString &id) { openSession(id); }
  void openUsage() { showUsage(); }
  void openIde();
  bool ideActive() const { return ideActive_; }
  // Embedded chat view for the IDE's built-in AI Chat dock. The session is
  // archived (hidden from the desktop task list) and scoped to workspaceRoot.
  ChatView *createIdeChatView(const QString &workspaceRoot, QWidget *parent);
  void openPascal();
  bool pascalActive() const { return pascalActive_; }
  void notifyUser(const QString &title, const QString &detail,
                  const QString &kind = QStringLiteral("info"),
                  const QString &actionText = QString(), const QString &actionId = QString(),
                  int timeoutMs = 5200, bool recordHistory = true);
  void debugShowTaskMenu()
  {
    if (!activeSessionId_.isEmpty()) showTaskMenuFor(activeSessionId_, mapToGlobal(QPoint(190, 230)));
  }

protected:
  void closeEvent(QCloseEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;

private:
  struct Queued {
    QString content;
    QString mode;
    QJsonArray attachments;
  };
  struct Notification {
    QString title;
    QString detail;
    QString kind = QStringLiteral("info"); // info | success | error | warning
    qint64 at = 0;
    bool read = false;
  };

  void buildUi();
  void buildTaskView();
  ChatView *activeChatView() const;
  ChatView *ensureChatView(const QString &sessionId);
  ChatView *owningChatView(const QString &sessionId) const;
  void updatePanelsForSession(const QString &sessionId);
  void refreshViewForSession(const QString &sessionId);
  void setSessionAttention(const QString &sessionId, bool attention);
  void setSessionTitle(const QString &sessionId, const QString &title);
  void closeViewsForSession(const QString &sessionId);
  void removeSessionCascade(const QString &sessionId);
  void setActiveChatView(ChatView *view);
  void syncActiveAliases();
  void applyFocusedChatView(ChatView *view);
  void applyWorkspaceUi(const QString &root, bool persist);
  void onSessionFocused(const QString &sessionId);
  void onChatSessionClosed(const QString &sessionId);
  void closeBtwPaneFor(ChatView *view);
  void openBtwPaneFor(ChatView *view, const QString &parentSessionId, const QString &firstQuestion);
  void rebuildUi();
  void restoreWindowState();
  void saveWindowState();
  void applySettings();
  void applyBackdropToUi();
  void saveSettings();

  void setWorkspace(const QString &root, bool persist = true);
  void openProject();
  void addWorkspace();
  void showProjectSwitcher();
  void loadProjects();
  void saveProjects();
  void newTask();
  void openSession(const QString &id);
  void leaveTeamModeForNavigation();

  void refreshSidebar();
  void refreshSidebarNow();
  // Background service (lazycoderd) integration.
  void initService();
  void showServiceMenu(const QPoint &globalPosition);
  void updateServiceState(const QString &state);
  void refreshInbox(const QString &filter = QStringLiteral("inbox"), bool show = false);
  void openInbox(const QString &filter = QStringLiteral("inbox"));
  void onServiceEvent(const QString &name, const QJsonObject &payload);
  void answerApprovalDecision(const QString &toolCallId, int decision);
  void openServiceTask(const QJsonObject &task);
  void drainEvictedSessions();
  void refreshHome();
  void refreshTask();
  void refreshStatus();
  void updateGoalBar();
  void updateSubagentBanner();
  // Signed-in identity for sidebar/dock/profile surfaces (never a
  // synthetic local user): display name, else email, else account label.
  QString accountDisplayName() const;
  void updateComposerState();

  void submitFromHome(const QString &content, const QString &mode, const QJsonArray &attachments);
  void submitFromTask(const QString &content, const QString &mode, const QJsonArray &attachments);
  void startTurn(const QString &sessionId, const QString &content, const QString &mode,
                 const QJsonArray &attachments, bool retry = false);
  void stopActive();
  void compressContextFor(const QString &sessionId);
  void retryActive();
  void flushQueue(const QString &sessionId);
  void updateQueuedPanel();
  void sendQueuedNow(int index);
  void editQueued(int index);
  void deleteQueued(int index);
  void sendQueuedNowFor(const QString &sessionId, int index);
  void editQueuedFor(const QString &sessionId, int index);
  void deleteQueuedFor(const QString &sessionId, int index);
  void updateQueuedPanelForSession(const QString &sessionId);

  void showSettings();
  void showSettingsTab(const QString &tab);
  void showIde();
  void leaveIde();
  void activateEmbeddedChatView(ChatView *view);
  QString ensureIdeChatSession(const QString &workspaceRoot);
  bool isIdeChatSession(const QString &sessionId) const;
  void submitForSession(const QString &sessionId, const QString &content, const QString &mode,
                        const QJsonArray &attachments, bool allowDesktopShortcuts = true);
  void retrySession(const QString &sessionId);
  void continueSession(const QString &sessionId, const Message &message);
  void resetIdeChatSession(const QString &sessionId);
  void resetIdeChatForRoot(const QString &workspaceRoot);
  void openIdeChatPath(const QString &sessionId, const QString &path);
  void showPascal();
  void leavePascal();
  bool maybeOpenPascalForPrompt(const QString &content);
  void promptWebsiteSignIn();
  void updateIdeAccount();
  void showUsage();
  void updatePermissions(bool read, bool write, bool commands);
  void selectModel(const QString &model);
  void openFile(const QString &relativePath);
  void handleCommand(const QString &command, const QString &argument);
  void refreshSlashSkills();
  void handleSkillRequest(Composer *composer, const QString &name, const QString &argument);
  void makeSkillFromChat();
  void beginSkillDraft(const Workflow &workflow, const RoutineCandidate &routine,
                       const QString &workspaceRoot, const QString &heading);
  void openSkillEditor(const QString &skillName, const QString &workspaceRoot);
  void maybeOfferRoutineSkill(const QString &sessionId);
  void noteSkillUse(const QString &skillName, const QString &sessionId, const QString &workspaceRoot);
  void showSkillAttentionOffers(const QString &sessionId, const QString &workspaceRoot,
                                const QStringList &skillNames);
  void handleSkillOfferPrimary(ChatView *view);
  void handleSkillOfferRetire(ChatView *view);
  void handleSkillOfferDismiss(ChatView *view);
  struct SkillOfferState {
    QString kind; // "routine" | "attention"
    QString signature;
    QString skillName;
    QString workspaceRoot;
    RoutineCandidate routine;
    Workflow workflow;
  };
  QHash<ChatView *, SkillOfferState> skillOffers_;
  QSet<QString> attentionOffered_;
  SkillDraftClient *skillDraftClient_ = nullptr;
  void showTaskMenu(const QPoint &position);
  void showTaskMenuFor(const QString &sessionId, const QPoint &position);
  enum class TaskMenuAction { Pin, Rename, Fork, Copy, Subagents, Rewind, Clear, Delete, Export };
  void runTaskMenuAction(const QString &sessionId, TaskMenuAction action);
  bool confirmDeleteTask(const QString &taskTitle);
  bool confirmGlassAction(const QString &title, const QString &desc, const QString &confirmLabel,
                          bool destructive);
  void signOutAndRestart();
  QString transcriptMarkdown(const Session &session) const;
  void loadAutomations();
  void saveAutomations();
  void refreshAutomations();
  void newAutomation();
  void editAutomation(const QString &id);
  void runAutomation(const QString &id);
  void toggleAutomation(const QString &id);
  void deleteAutomation(const QString &id);
  bool automationDue(const QJsonObject &item, const QDateTime &now) const;
  void toggleContextPanel();
  void toggleTerminal();
  void togglePreview();
  void toggleSwarmPanel();
  void showSwarmPanel();
  void applyPanelWidths();
  void applyConversationWidths();
  int maxSidePanelWidth(bool includePreview) const;
  void toggleDarkTheme();
  void showShortcuts();
  void applyZoom();
  void recordView(const QString &sessionId);
  void goBack();
  void goForward();
  void showDockerPanel();
  void showEnvironmentPanel();
  void showPalette();
  void showQuickOpen();
  void showMenu(const QString &name, const QPoint &position);
  void toast(const QString &message, bool error = false);
  void notify(const QString &title, const QString &detail, const QString &kind);
  void handleNotificationAction(const QString &actionId);
  void updateNotificationBell();
  void refreshBackgroundBar();
  void refreshBackgroundBarFor(ChatView *view);
  void refreshAllBackgroundBars();
  void refreshBackgroundLiveness(const QVector<BackgroundEntry> &entries, const QString &sessionId = QString());
  void renderBackgroundBar(const QVector<BackgroundEntry> &visible);
  void updateSubagentBannerFor(ChatView *view);
  void openBackground(const QString &key);
  void stopBackgroundTerminal();
  void stopBackgroundProcess(const BackgroundEntry &entry);
  void showNotifications(const QPoint &anchor);
  void checkForUpdates(bool userInitiated);

  ModelConfig modelConfig() const;
  QString endpointApiKey() const;
  bool endpointReady() const;
  bool ensureModelReady();
  const Session *activeSession() const;

  void onAssistantStarted(const QString &sessionId, const QString &requestId, const QString &messageId);
  void onTextDelta(const QString &requestId, const QString &delta);
  void onReasoningDelta(const QString &requestId, const QString &delta);
  void onToolStarted(const QString &requestId, const ToolCall &call);
  void onToolUpdated(const QString &requestId, const ToolCall &call);
  void onToolOutput(const QString &requestId, const QString &callId, const QString &chunk);
  void onRetryStatus(const QString &requestId, int attempt, const QString &message, qint64 delayMs);
  void onRateLimitStatus(const QString &requestId, qint64 resetAtMs, const QString &message);
  void onContinueMessage(const Message &message);
  void updateComposerStats();
  void resetComposerTotalsCache();
  void pushModelData();
  void selectProviderModel(const QString &provider, const QString &model);
  void onReasoningLevel(const QString &level);
  void fetchPickerModels();
  void fetchProviderEfforts();
  void fetchEndpointModels(const std::function<void(bool, const QStringList &, const QString &)> &done);
  void fetchEndpointModelsFor(const QString &baseUrl, const QString &apiKey,
                              const std::function<void(bool, const QStringList &, const QString &)> &done);
  void resetAllSettings(class SettingsDialog *dialog);
  ToolResult previewTool(const QString &sessionId, const QString &workspaceRoot, const QString &name,
                         const QJsonObject &arguments);
  ToolResult previewToolOnUi(const QString &sessionId, const QString &workspaceRoot,
                             const QString &name, const QJsonObject &arguments);
  ToolResult appTool(const QString &sessionId, const QString &workspaceRoot, const QString &name,
                     const QJsonObject &arguments);
  ToolResult appToolOnUi(const QString &sessionId, const QString &workspaceRoot, const QString &name,
                         const QJsonObject &arguments);
  // Interactive browser safety prompt (non-local origin first visit, form
  // submit, upload and evaluate). Returns true only on explicit consent.
  bool approvePreviewAction(const QString &sessionId, const QString &key,
                            const QString &title, const QString &detail);
  bool approvePreviewOrigin(const QString &sessionId, const QString &url,
                            const QString &workspaceRoot);
  void openChangePath(const QString &path);
  // Opens a path clicked in the transcript: workspace files go through the
  // usual file opener, attachments outside the workspace open directly.
  void openChatPath(const QString &path);
  void undoActiveChanges();
  void onToolFinished(const QString &requestId, const ToolCall &call);
  void onTurnFinished(const QString &sessionId, const QString &requestId);
  void onTurnFailed(const QString &sessionId, const QString &requestId, const QString &message,
                    bool aborted);
  void dropLiveForSession(const QString &sessionId, const QString &reason);
  // Usage-limit recovery ("Resume at reset" / "Snooze until reset").
  struct UsageRecovery {
    QString message;
    qint64 resetAtMs = 0;
    bool autoResume = false;
    bool snoozed = false;
  };
  QString continuePromptFor(const Message &message) const;
  void noteUsageLimitFailure(const QString &sessionId, const QString &message);
  void armUsageReset(const QString &sessionId, qint64 atMs);
  void handleUsageReset(const QString &sessionId);
  void resumeUsageTurn(const QString &sessionId);
  void updateUsageBar();

  AppSettings settings_;
  QString apiKey_;
  ConversationStore *store_ = nullptr;
  AgentLoop *agent_ = nullptr;
  WorkspaceService workspace_;
  QString activeSessionId_;
  QString ideDesktopReturnSessionId_;
  QHash<QString, LiveStream> live_;        // requestId -> streaming state
  QHash<QString, QString> requestSession_; // requestId -> sessionId
  QHash<QString, UsageRecovery> usageRecovery_; // sessionId -> limit recovery
  class UsageLimitBar *usageBar_ = nullptr;
  QHash<QString, QVector<Queued>> queues_;
  QWidget *queuedPanel_ = nullptr;
  QVector<Notification> notifications_;
  QVector<BackgroundEntry> backgroundItems_;
  QHash<QString, QPair<bool, qint64>> backgroundAlive_;
  QSet<QString> dismissedBackground_;
  bool backgroundChecking_ = false;
  bool backgroundWasBusy_ = false;
  QSet<QString> backgroundBusySessions_;
  QWidget *backgroundBar_ = nullptr;
  class QHBoxLayout *backgroundLayout_ = nullptr;
  QHash<QString, int> notifiedChangeCounts_;
  bool drainingEvicted_ = false;
  QStringList recentProjects_;
  // Inline sidebar chat search is active: refreshSidebar builds message-text
  // haystacks for TaskSummary::searchText only while true.
  bool chatSearchActive_ = false;
  struct SidebarSearchCacheEntry {
    QString signature;
    QString text;
  };
  QHash<QString, SidebarSearchCacheEntry> sidebarSearchCache_;
  QTimer *sidebarRefreshTimer_ = nullptr;
  // Cached finished-message totals for updateComposerStats (the live
  // assistant stub is handled separately each tick).
  std::unique_ptr<ComposerTotalsCache> composerTotalsCache_;
  QJsonArray automations_;
  class QTimer *automationTimer_ = nullptr;
  service::ServiceClient *serviceClient_ = nullptr;
  class QTimer *serviceTimer_ = nullptr;
  QWidget *inboxPanel_ = nullptr;
  QString inboxFilter_ = QStringLiteral("inbox");
  int inboxCount_ = 0;
  bool serviceSpawnTried_ = false;
  int serviceConnectTries_ = 0;
  bool usingServiceSchedules_ = false;
  QSet<QString> serviceNotifiedTasks_;
  class QTimer *updateTimer_ = nullptr;
  QMetaObject::Connection updateCheckedConn_;
  QMetaObject::Connection updateCheckFailedConn_;
  QStringList recentFiles_;

  TitleBar *titleBar_ = nullptr;
  ModelCatalog catalog_;
  Sidebar *sidebar_ = nullptr;
  HomeView *home_ = nullptr;
  QStackedWidget *pages_ = nullptr;
  QWidget *taskView_ = nullptr;
  SplitArea *splitArea_ = nullptr;
  ChatRegistry *registry_ = nullptr;
  WindowManager *windows_ = nullptr;
  TeamPage *teamPage_ = nullptr;
  TeamRunner *teamRunner_ = nullptr;
  IdePage *idePage_ = nullptr;
  QWidget *ideReturnPage_ = nullptr;
  pascal::PascalPage *pascalPage_ = nullptr;
  QWidget *pascalReturnPage_ = nullptr;
  bool pascalActive_ = false;
  bool pascalRestoreContext_ = false;
  bool pascalRestoreSwarm_ = false;
  bool pascalRestorePreview_ = false;
  bool pascalRestoreTerminal_ = false;
  bool pascalRestoreActivity_ = false;
  QVector<QShortcut *> shellShortcuts_;
  bool ideActive_ = false;
  bool ideRestoreContext_ = false;
  bool ideRestoreSwarm_ = false;
  bool ideRestorePreview_ = false;
  bool ideRestoreTerminal_ = false;
  bool ideRestoreActivity_ = false;
  QHash<QString, QString> teamProjectTitles_; // team project id -> workspace name (sidebar)
  QWidget *teamReturnPage_ = nullptr;
  QLabel *taskTitle_ = nullptr;
  QLabel *taskSub_ = nullptr;
  PillButton *projectChip_ = nullptr;
  PillButton *goalPill_ = nullptr;
  IconButton *pinButton_ = nullptr;
  ThreadView *thread_ = nullptr;
  // Read-only worker transcript windows (swarm subagents), keyed by session.
  QHash<QString, QPointer<QWidget>> workerTranscriptDialogs_;
  QHash<QString, QPointer<ThreadView>> workerTranscriptViews_;
  void openWorkerTranscript(const QString &sessionId);
  Composer *taskComposer_ = nullptr;
  // /btw split side pane (T3 side chat): a separate archived session bound
  // to the active parent task, with its own transcript + composer. The
  // parent turn keeps running untouched in the main pane.
  QWidget *sidePane_ = nullptr;
  ThreadView *sideThread_ = nullptr;
  Composer *sideComposer_ = nullptr;
  QLabel *sideContextLabel_ = nullptr;
  QString sideSessionId_; // session shown in the side pane (empty = closed)
  QHash<QString, QString> btwSessions_; // parent session id -> side session id
  void openBtwPane(const QString &parentSessionId, const QString &firstQuestion);
  void closeBtwPane();
  void submitBtw(const QString &content, const QJsonArray &attachments);
  void refreshBtwPane();
  void updateBtwComposerState();
  ThreadView *viewForSession(const QString &sessionId);
  QList<ThreadView *> viewsForSession(const QString &sessionId);
  QString btwContextFor(const Session &parent) const;
  QWidget *goalBar_ = nullptr;
  QWidget *subagentBanner_ = nullptr;
  QLabel *subagentBannerText_ = nullptr;
  QPushButton *subagentStop_ = nullptr;
  QString subagentParentId_;
  QWidget *questionPanel_ = nullptr; // QuestionPanel (mainwindow.cpp anonymous namespace)
  QWidget *todoPanel_ = nullptr;     // TodoPanel (same anonymous namespace)
  void updateTodoPanel();
  void updateActivitySidebar();
  QWidget *approvalPanel_ = nullptr; // PermissionPanel (same anonymous namespace)
  struct PendingApprovalUi {
    QString toolCallId;
    QString kind;
    QString description;
    bool service = false;
  };
  QHash<QString, QVector<PendingApprovalUi>> approvalQueue_;
  QString presentedApprovalId_;
  void presentNextApproval();
  struct PendingQuestionUi {
    QString toolCallId;
    QJsonArray questions;
  };
  QHash<QString, QVector<PendingQuestionUi>> questionQueue_; // session id -> pending questions
  QString presentedQuestionId_;
  void presentNextQuestion();
  QWidget *planPanel_ = nullptr; // PlanPanel (same anonymous namespace)
  struct PendingPlanUi {
    QString toolCallId;
    QString plan;
  };
  QHash<QString, QVector<PendingPlanUi>> planQueue_; // session id -> pending plans
  QString presentedPlanId_;
  void presentNextPlan();
  QLabel *goalPhase_ = nullptr;
  QLabel *goalObjective_ = nullptr;
  IconButton *goalToggle_ = nullptr;
  ContextPanel *context_ = nullptr;
  SwarmPanel *swarmPanel_ = nullptr;
  class ActivitySidebar *activitySidebar_ = nullptr;
  QTimer *activityPollTimer_ = nullptr;
  QString activeSwarmId_;
  DockerPanel *dockerPanel_ = nullptr;
  // Lazy panels: placeholders hold their layout slots until first use.
  class QVBoxLayout *outerLayout_ = nullptr;
  class QHBoxLayout *bodyLayout_ = nullptr;
  QWidget *dockerPlaceholder_ = nullptr;
  QWidget *previewPlaceholder_ = nullptr;
  DockerPanel *ensureDockerPanel();
  PreviewPanel *ensurePreviewPanel();
  void attachAttachmentResolver(class Composer *composer);
  void closeAgentPreviewTabs();
  void maybePromptTermsAcceptance();
  QWidget *contextHandle_ = nullptr;
  QWidget *previewHandle_ = nullptr;
  NotificationCenter *notificationCenter_ = nullptr;
  QWidget *boot_ = nullptr;
  QWidget *statusBar_ = nullptr;
  void showBranchInfo(QWidget *anchorWidget = nullptr, const QString &root = QString());
  void showProjectMenu(const QString &root, QWidget *anchor);
  void showProjectMenuAt(const QString &rootOrKey, const QPoint &topLeft);
  void showProjectMenuRect(const QString &rootOrKey, const QRect &anchorRect);
  QString resolveProjectRoot(const QString &rootOrKey, QString *teamProjectId = nullptr) const;
  void showProfileMenu(QWidget *anchor);
  void showChangesPopover();
  void editGoalPrompt();
  void clearActiveSession();
  void clearSession(const QString &sessionId);
  QWidget *terminal_ = nullptr;
  PreviewPanel *preview_ = nullptr;
  AppController *appController_ = nullptr;
  QStringList viewHistory_;
  int viewHistoryIndex_ = -1;
  bool navigatingHistory_ = false;
  double uiZoom_ = 1.0;
  QString resumedSessionId_;
  UsageService *usageService_ = nullptr;
  // Usage aggregation streams per provider on worker threads (transcript
  // scans + the OpenCode stats subprocess can take seconds on constrained
  // machines). Own usage paints immediately; provider caches + generation
  // guards keep range switching fast and race-free.
  QPointer<class UsageOverlay> usageOverlay_;
  QPointer<class SettingsDialog> settingsDialog_;
  QPointer<ContextMenu> glassTaskMenu_;
  QPointer<ContextMenu> glassBarMenu_;
  QPointer<ContextMenu> glassAccountMenu_;
  QPointer<ContextMenu> glassProjectMenu_;
  Theme lastTheme_;
  QHash<int, QPair<qint64, UsageSummary>> usageCache_;
  struct UsageProviderCacheEntry {
    qint64 atMs = 0;
    UsageProviderResult result;
  };
  QHash<QString, UsageProviderCacheEntry> usageProviderCache_;
  QHash<QString, QVector<UsageRecord>> usageStreamRecords_;
  QHash<QString, UsageSource> usageStreamSources_;
  QStringList usageStreamPending_;
  QVector<QFutureWatcher<UsageProviderResult> *> usageProviderWatchers_;
  QHash<QString, QPair<qint64, ProviderLimitInfo>> limitCache_;
  QVector<QFutureWatcher<ProviderLimitInfo> *> limitWatchers_;
  QStringList limitPending_;
  int limitGeneration_ = 0;
  int usageStreamDays_ = 1;
  qint64 usageStreamFrom_ = 0;
  qint64 usageStreamTo_ = 0;
  int usageGeneration_ = 0;
  UsageSummary buildUsageSummary() const;
  void requestUsageSummary(int days, bool force = false);
  void requestProviderLimits(bool force = false);
  class QTimer *liveStatsTimer_ = nullptr;
  class QNetworkAccessManager *modelsNam_ = nullptr;
  QPixmap profilePhoto_;
  QString profilePhotoUrlLoaded_;
  void refreshProfilePhoto();
  QHash<QString, QStringList> modelEfforts_;    // models.dev catalog: "provider/model" + bare id -> levels
  QHash<QString, int> modelLimits_;             // models.dev catalog: "provider/model" + bare id -> context window
  QHash<QString, QStringList> endpointEfforts_; // effort fields from endpoint /models, by model id
  int contextLimitForModel(const QString &model) const;
  QString effectiveModelId() const;
  // Resolved OpenCode/catalog window for the effective model, falling
  // back to the auto-compact threshold (never a fixed "300k" guess) for
  // display denominators when no source has described the model yet.
  int displayContextLimit() const;
  bool contextLimitResolved() const;
  void loadModelLimitsCache();
  void saveModelLimitsCache();
  // Background mode: tray icon + close behaviour (keep running in the
  // tray while a task runs, quit outright when idle).
  QSystemTrayIcon *tray_ = nullptr;
  bool closeConfirmed_ = false;
  bool quitting_ = false;
  void setupSystemTray();
  bool anySessionRunning() const;
  // 0 = stay (cancel), 1 = run in background, 2 = quit app.
  int confirmCloseWhileRunning();
  bool effortsFetchStarted_ = false;
  QHash<QString, QPair<qint64, QStringList>> detectedCache_;
  QSet<QString> detectedInFlight_; // providers with a `<cli> models` spawn running
  QVector<QPointer<QProcess>> detectedProcesses_;
  qint64 endpointModelsFetchedMs_ = 0; // picker-open /models fetch TTL anchor
  QHash<QString, int> agentPreviewTabs_;
  QHash<QString, QHash<QString, QString>> agentPreviewRefs_;
  QHash<QString, QSet<QString>> previewApprovedOrigins_;
  int agentPreviewCounter_ = 0;
  Updater *updater_ = nullptr;
  McpManager *mcp_ = nullptr;
  class GlisseLoaderOverlay *themeLoader_ = nullptr;
};

} // namespace lazycoder
