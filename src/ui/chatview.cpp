#include "ui/chatview.h"

#include "ui/chatpanels.h"
#include "ui/composer.h"
#include "ui/glass_prompts.h"
#include "ui/icons.h"
#include "ui/mainwindow.h"
#include "ui/sidebar.h"
#include "ui/splitarea.h"
#include "ui/usagelimitbar.h"
#include "ui/widgets.h"

#include <QAbstractButton>
#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSplitter>
#include <QVBoxLayout>
#include <QDateTime>
#include <QFileInfo>
#include <QShowEvent>

namespace lazycoder {

namespace {
qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }
QString modeLabelFor(const QString &mode)
{
  if (mode == QStringLiteral("agent")) return QStringLiteral("Agent");
  if (mode == QStringLiteral("ask")) return QStringLiteral("Ask");
  if (mode == QStringLiteral("plan")) return QStringLiteral("Plan");
  if (mode == QStringLiteral("debug")) return QStringLiteral("Debug");
  return QStringLiteral("Agent");
}

QString sessionModelFor(const AppSettings &settings)
{
  const QString engineModel = settings.agentEngine == QStringLiteral("claude") ? settings.claudeModel
      : settings.agentEngine == QStringLiteral("opencode")                      ? settings.opencodeModel
      : settings.agentEngine == QStringLiteral("antigravity")                   ? settings.antigravityModel
                                                                                : QString();
  const QString raw = engineModel.trimmed().isEmpty() ? settings.model : engineModel.trimmed();
  if (raw == QStringLiteral("opencode/muse-ember-1.1-free")
      || raw == QStringLiteral("muse-ember-1.1-free")) return QStringLiteral("Muse Ember 1.1");
  if (raw == QStringLiteral("opencode/subq-savant-1.4-free")
      || raw == QStringLiteral("subq-savant-1.4-free")) return QStringLiteral("SubQ Savant 1.4");
  return raw;
}
} // namespace

ChatView::ChatView(MainWindow *window, const QString &sessionId, QWidget *parent, bool embedded)
    : QWidget(parent), mw_(window), sessionId_(sessionId), embedded_(embedded)
{
  setObjectName(QStringLiteral("chatView"));
  setProperty("lazycoderSessionId", sessionId);
  setMinimumWidth(0);
  setFocusPolicy(Qt::StrongFocus);
  build();
  connectThread(thread_, false);
  connectThread(sideThread_, true);
  connectComposer(taskComposer_, false);
  connectComposer(sideComposer_, true);
}

ChatView::~ChatView() = default;

void ChatView::activate()
{
  if (!mw_) return;
  if (embedded_) {
    mw_->activateEmbeddedChatView(this);
    return;
  }
  if (mw_->activeSessionId_ != sessionId_) mw_->setActiveChatView(this);
}

void ChatView::build()
{
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  auto *header = new QWidget(this);
  header->setFixedHeight(metrics::taskHeadHeight);
  auto *headLayout = new QHBoxLayout(header);
  headLayout->setContentsMargins(14, 0, 18, 0);
  headLayout->setSpacing(5);

  auto *back = new IconButton(QStringLiteral("arrow-left"), 14, header);
  back->setFixedSize(28, 28);
  back->setToolTip(QStringLiteral("Back home"));
  connect(back, &QAbstractButton::clicked, this, [this] {
    activate();
    mw_->newTask();
  });
  headLayout->addWidget(back);

  auto *glyph = new IconChip(QStringLiteral("chat"), ChipTone::Primary, 30, header);
  glyph->setToolTip(QStringLiteral("Task chat"));
  headLayout->addWidget(glyph);

  auto *titles = new QWidget(header);
  titles->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  titles->setMinimumWidth(0);
  auto *titleLayout = new QVBoxLayout(titles);
  titleLayout->setContentsMargins(0, 0, 0, 0);
  titleLayout->setSpacing(0);
  taskTitle_ = makeLabel(QStringLiteral("New task"), theme().textPrimary, uiFont(14, QFont::DemiBold), titles);
  taskTitle_->setWordWrap(false);
  taskTitle_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  taskSub_ = makeLabel(QStringLiteral("Agent mode · local workspace"), theme().textTertiary, uiFont(10.5), titles);
  taskSub_->setWordWrap(false);
  taskSub_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  titleLayout->addWidget(taskTitle_);
  titleLayout->addWidget(taskSub_);
  headLayout->addWidget(titles, 1);
  headLayout->addStretch(1);

  auto *menuButton = new IconButton(QStringLiteral("more"), 14, header);
  menuButton->setFixedSize(28, 28);
  menuButton->setToolTip(QStringLiteral("Task menu"));
  connect(menuButton, &QAbstractButton::clicked, this, [this, menuButton] {
    activate();
    mw_->showTaskMenuFor(sessionId_, menuButton->mapToGlobal(QPoint(0, menuButton->height() + 2)));
  });
  headLayout->addWidget(menuButton);

  projectChip_ = new PillButton(QStringLiteral("No project"), QStringLiteral("folder"), header);
  connect(projectChip_, &QAbstractButton::clicked, this, [this] {
    activate();
    const Session *session = mw_->store_->find(sessionId_);
    const QString root = session && !session->workspace.isEmpty() ? session->workspace
                                                                  : mw_->workspace_.root();
    mw_->showProjectMenu(root, projectChip_);
  });
  headLayout->addWidget(projectChip_);

  auto *filesButton = new IconButton(QStringLiteral("files"), 14, header);
  filesButton->setFixedSize(28, 28);
  filesButton->setToolTip(QStringLiteral("Project files"));
  connect(filesButton, &QAbstractButton::clicked, this, [this] {
    activate();
    if (!mw_->sidebar_) return;
    mw_->sidebar_->show();
    mw_->sidebar_->setView(QStringLiteral("files"));
    mw_->sidebar_->refreshFiles();
  });
  headLayout->addWidget(filesButton);

  auto *attachButton = new IconButton(QStringLiteral("paperclip"), 14, header);
  attachButton->setFixedSize(28, 28);
  attachButton->setToolTip(QStringLiteral("Attach files"));
  connect(attachButton, &QAbstractButton::clicked, this, [this] {
    activate();
    if (taskComposer_) taskComposer_->openAttachDialog();
  });
  headLayout->addWidget(attachButton);

  goalPill_ = new PillButton(QStringLiteral("Goal"), QStringLiteral("target"), header);
  connect(goalPill_, &QAbstractButton::clicked, this, [this] {
    activate();
    mw_->editGoalPrompt();
  });
  headLayout->addWidget(goalPill_);

  pinButton_ = new IconButton(QStringLiteral("pin"), 13, header);
  pinButton_->setFixedSize(28, 28);
  pinButton_->setToolTip(QStringLiteral("Pin task"));
  connect(pinButton_, &QAbstractButton::clicked, this, [this] {
    activate();
    Session *session = mw_->store_->find(sessionId_);
    if (!session) return;
    session->pinned = !session->pinned;
    mw_->store_->save();
    pinButton_->setActive(session->pinned);
    mw_->refreshSidebar();
  });
  headLayout->addWidget(pinButton_);

  auto *docker = new IconButton(QStringLiteral("docker"), 14, header);
  docker->setFixedSize(28, 28);
  docker->setToolTip(QStringLiteral("Docker containers for this project"));
  connect(docker, &QAbstractButton::clicked, this, [this] {
    activate();
    mw_->showDockerPanel();
  });
  headLayout->addWidget(docker);

  auto *preview = new IconButton(QStringLiteral("monitor"), 14, header);
  preview->setFixedSize(28, 28);
  preview->setToolTip(QStringLiteral("Live preview"));
  connect(preview, &QAbstractButton::clicked, this, [this] {
    activate();
    mw_->togglePreview();
  });
  headLayout->addWidget(preview);

  auto *contextButton = new IconButton(QStringLiteral("sidebar"), 14, header);
  contextButton->setFixedSize(28, 28);
  contextButton->setToolTip(QStringLiteral("Toggle right panel (Ctrl+J)"));
  connect(contextButton, &QAbstractButton::clicked, this, [this] {
    activate();
    mw_->toggleContextPanel();
  });
  headLayout->addWidget(contextButton);

  layout->addWidget(header);
  if (embedded_) header->hide();

  subagentBanner_ = new QWidget(this);
  subagentBanner_->setFixedHeight(32);
  subagentBanner_->setAutoFillBackground(true);
  {
    QPalette bannerPalette = subagentBanner_->palette();
    bannerPalette.setColor(QPalette::Window, theme().bgSubtle);
    subagentBanner_->setPalette(bannerPalette);
  }
  auto *bannerLayout = new QHBoxLayout(subagentBanner_);
  bannerLayout->setContentsMargins(14, 0, 14, 0);
  bannerLayout->setSpacing(8);
  auto *bannerIcon = new QLabel(subagentBanner_);
  bannerIcon->setPixmap(iconPixmap(QStringLiteral("task"), 14, theme().textSecondary,
                                   devicePixelRatioF()));
  bannerLayout->addWidget(bannerIcon);
  subagentBannerText_ =
      makeLabel(QString(), theme().textSecondary, uiFont(12, QFont::DemiBold), subagentBanner_);
  bannerLayout->addWidget(subagentBannerText_);
  bannerLayout->addStretch(1);
  auto *openParent = new QPushButton(QStringLiteral("Open parent thread"), subagentBanner_);
  openParent->setFlat(true);
  connect(openParent, &QAbstractButton::clicked, this, [this] {
    if (!subagentParentId_.isEmpty()) mw_->openSession(subagentParentId_);
  });
  bannerLayout->addWidget(openParent);
  auto *stopSub = new QPushButton(QStringLiteral("Stop subagent"), subagentBanner_);
  stopSub->setFlat(true);
  connect(stopSub, &QAbstractButton::clicked, this, [this] {
    if (mw_->agent_ && !sessionId_.isEmpty()) mw_->agent_->cancelSession(sessionId_);
  });
  subagentStop_ = stopSub;
  bannerLayout->addWidget(stopSub);
  subagentBanner_->hide();
  layout->addWidget(subagentBanner_);

  skillOfferBanner_ = new QWidget(this);
  skillOfferBanner_->setObjectName(QStringLiteral("skillOfferBanner"));
  skillOfferBanner_->setFixedHeight(34);
  skillOfferBanner_->setAutoFillBackground(true);
  {
    QPalette bannerPalette = skillOfferBanner_->palette();
    bannerPalette.setColor(QPalette::Window, theme().primarySofter);
    skillOfferBanner_->setPalette(bannerPalette);
  }
  auto *skillLayout = new QHBoxLayout(skillOfferBanner_);
  skillLayout->setContentsMargins(14, 0, 14, 0);
  skillLayout->setSpacing(8);
  auto *skillIcon = new QLabel(skillOfferBanner_);
  skillIcon->setPixmap(iconPixmap(QStringLiteral("bolt"), 14, theme().primary, devicePixelRatioF()));
  skillLayout->addWidget(skillIcon);
  skillOfferText_ = makeLabel(QString(), theme().textPrimary, uiFont(12, QFont::DemiBold),
                              skillOfferBanner_);
  skillOfferText_->setObjectName(QStringLiteral("skillOfferText"));
  skillLayout->addWidget(skillOfferText_, 1);
  skillOfferPrimary_ = new QPushButton(QStringLiteral("Save as skill"), skillOfferBanner_);
  skillOfferPrimary_->setObjectName(QStringLiteral("skillOfferPrimaryButton"));
  skillOfferPrimary_->setFlat(true);
  connect(skillOfferPrimary_, &QAbstractButton::clicked, this,
          [this] { emit skillOfferPrimaryRequested(); });
  skillLayout->addWidget(skillOfferPrimary_);
  skillOfferRetire_ = new QPushButton(QStringLiteral("Retire skill"), skillOfferBanner_);
  skillOfferRetire_->setObjectName(QStringLiteral("skillOfferRetireButton"));
  skillOfferRetire_->setFlat(true);
  connect(skillOfferRetire_, &QAbstractButton::clicked, this,
          [this] { emit skillOfferRetireRequested(); });
  skillOfferRetire_->hide();
  skillLayout->addWidget(skillOfferRetire_);
  skillOfferDismiss_ = new QPushButton(QStringLiteral("Dismiss"), skillOfferBanner_);
  skillOfferDismiss_->setObjectName(QStringLiteral("skillOfferDismissButton"));
  skillOfferDismiss_->setFlat(true);
  connect(skillOfferDismiss_, &QAbstractButton::clicked, this,
          [this] { emit skillOfferDismissRequested(); });
  skillLayout->addWidget(skillOfferDismiss_);
  skillOfferBanner_->hide();
  layout->addWidget(skillOfferBanner_);

  auto *splitter = new QSplitter(Qt::Horizontal, this);
  auto *mainPane = new QWidget(splitter);
  auto *mainLayout = new QVBoxLayout(mainPane);
  mainLayout->setContentsMargins(0, 0, 0, 0);
  mainLayout->setSpacing(0);

  thread_ = new ThreadView(mainPane);
  thread_->setContentWidthPreference(mw_->settings_.conversationWidth);
  mainLayout->addWidget(thread_, 1);

  // /btw side pane
  sidePane_ = new QWidget(splitter);
  sidePane_->setMinimumWidth(300);
  auto *sideLayout = new QVBoxLayout(sidePane_);
  sideLayout->setContentsMargins(10, 8, 10, 10);
  sideLayout->setSpacing(8);
  auto *sideHead = new QWidget(sidePane_);
  auto *sideHeadLayout = new QHBoxLayout(sideHead);
  sideHeadLayout->setContentsMargins(0, 0, 0, 0);
  sideHeadLayout->setSpacing(6);
  auto *sideIcon = new QLabel(sideHead);
  sideIcon->setPixmap(iconPixmap(QStringLiteral("task"), 13, theme().textSecondary, devicePixelRatioF()));
  sideContextLabel_ =
      makeLabel(QStringLiteral("Side question"), theme().textSecondary, uiFont(12, QFont::DemiBold), sideHead);
  sideHeadLayout->addWidget(sideIcon);
  sideHeadLayout->addWidget(sideContextLabel_);
  sideHeadLayout->addStretch(1);
  auto *sideClose = new IconButton(QStringLiteral("x"), 12, sideHead);
  sideClose->setFixedSize(26, 26);
  sideClose->setToolTip(QStringLiteral("Close side question"));
  connect(sideClose, &QAbstractButton::clicked, this, [this] {
    activate();
    mw_->closeBtwPaneFor(this);
  });
  sideHeadLayout->addWidget(sideClose);
  sideLayout->addWidget(sideHead);

  sideThread_ = new ThreadView(sidePane_);
  sideThread_->setWidthHandlesEnabled(false);
  sideLayout->addWidget(sideThread_, 1);

  auto *sideQueued = new QueuedMessagesPanel(sidePane_);
  sideQueuedPanel_ = sideQueued;
  sideQueued->onSendNow = [this](int index) {
    activate();
    const QString id = sideSessionId_;
    mw_->sendQueuedNowFor(id, index);
  };
  sideQueued->onEdit = [this](int index) {
    activate();
    mw_->editQueuedFor(sideSessionId_, index);
  };
  sideQueued->onDelete = [this](int index) {
    activate();
    mw_->deleteQueuedFor(sideSessionId_, index);
  };
  sideLayout->addWidget(sideQueued);

  sideUsageBarWidget_ = new UsageLimitBar(sidePane_);
  sideUsageBar_ = sideUsageBarWidget_;
  sideUsageBarWidget_->onResumeToggled = [this] {
    activate();
    if (sideSessionId_.isEmpty()) return;
    auto it = mw_->usageRecovery_.find(sideSessionId_);
    if (it == mw_->usageRecovery_.end()) return;
    const qint64 now = nowMs();
    if (it->resetAtMs > 0 && it->resetAtMs <= now) {
      if (!mw_->agent_->isRunning(sideSessionId_)) mw_->resumeUsageTurn(sideSessionId_);
      return;
    }
    it->autoResume = !it->autoResume;
    if (it->autoResume) it->snoozed = false;
    mw_->updateUsageBar();
    updateBtwComposerState();
    if (it->autoResume) mw_->armUsageReset(sideSessionId_, it->resetAtMs);
  };
  sideUsageBarWidget_->onSnoozeToggled = [this] {
    activate();
    if (sideSessionId_.isEmpty()) return;
    auto it = mw_->usageRecovery_.find(sideSessionId_);
    if (it == mw_->usageRecovery_.end()) return;
    it->snoozed = !it->snoozed;
    if (it->snoozed) it->autoResume = false;
    mw_->updateUsageBar();
    updateBtwComposerState();
    if (it->snoozed && it->resetAtMs > nowMs()) mw_->armUsageReset(sideSessionId_, it->resetAtMs);
  };
  sideUsageBarWidget_->onDismissed = [this] {
    activate();
    if (sideSessionId_.isEmpty()) return;
    mw_->usageRecovery_.remove(sideSessionId_);
    mw_->updateUsageBar();
    updateBtwComposerState();
  };
  sideLayout->addWidget(sideUsageBar_);

  sideComposer_ = new Composer(sidePane_, true);
  sideComposer_->setSnowCapEnabled(false);
  sideComposer_->setStatusRowVisible(false);
  sideComposer_->setModelCatalog(&mw_->catalog_);
  mw_->attachAttachmentResolver(sideComposer_);
  sideComposer_->setPlaceholder(QStringLiteral("Ask a follow-up about this task…"));
  sideComposer_->setSendKey(mw_->settings_.sendKey);
  sideComposer_->setPermissions(mw_->settings_.permissionRead, mw_->settings_.permissionWrite,
                                mw_->settings_.permissionCommands);
  sideComposer_->setModelOptions(QStringList{sessionModelFor(mw_->settings_)} + mw_->settings_.recentModels);
  sideComposer_->setMode(QStringLiteral("ask"));
  sideLayout->addWidget(sideComposer_);
  sidePane_->hide();

  splitter->addWidget(mainPane);
  splitter->addWidget(sidePane_);
  splitter->setCollapsible(0, false);
  splitter->setHandleWidth(6);
  layout->addWidget(splitter, 1);

  auto *shell = new QWidget(mainPane);
  auto *shellLayout = new QVBoxLayout(shell);
  shellLayout->setContentsMargins(26, 2, 26, 2);
  shellLayout->setSpacing(6);

  auto *goal = new GoalBar(shell);
  goalBar_ = goal;
  goalBarWidget_ = goal;
  goalPhase_ = goal->phase;
  goalObjective_ = goal->objective;
  goalToggle_ = goal->toggle;
  connect(goal->toggle, &QAbstractButton::clicked, this, [this] {
    activate();
    Session *session = mw_->store_->find(sessionId_);
    if (!session || !session->hasGoal) return;
    if (session->goal.phase == QStringLiteral("waiting")) {
      mw_->agent_->cancelGoalWakeup(session->id);
      mw_->updateGoalBar();
      updateGoalBarForSelf();
      return;
    }
    Goal value = session->goal;
    value.phase = value.phase == QStringLiteral("active") ? QStringLiteral("paused") : QStringLiteral("active");
    if (value.phase == QStringLiteral("paused")) value.blockedCode.clear();
    mw_->store_->updateGoal(session->id, value);
    mw_->agent_->setGoalArmed(session->id, value.phase == QStringLiteral("active"));
    mw_->updateGoalBar();
    updateGoalBarForSelf();
  });
  connect(goal->edit, &QAbstractButton::clicked, this, [this] {
    activate();
    Session *session = mw_->store_->find(sessionId_);
    if (!session || !session->hasGoal) return;
    bool ok = false;
    const QString objective = glassGetText(this, QStringLiteral("Edit goal"),
                                           QStringLiteral("Objective"),
                                           session->goal.objective, &ok);
    if (!ok || objective.trimmed().isEmpty()) return;
    Goal value = session->goal;
    value.objective = objective.trimmed().left(4000);
    mw_->store_->updateGoal(session->id, value);
    mw_->updateGoalBar();
    updateGoalBarForSelf();
  });
  connect(goal->clear, &QAbstractButton::clicked, this, [this] {
    if (sessionId_.isEmpty()) return;
    activate();
    mw_->agent_->setGoalArmed(sessionId_, false);
    mw_->store_->clearGoal(sessionId_);
    mw_->updateGoalBar();
    updateGoalBarForSelf();
  });
  goalBar_->hide();
  goalBar_->setMaximumWidth(941);
  {
    auto *goalHost = new QWidget(shell);
    auto *goalHostLayout = new QHBoxLayout(goalHost);
    goalHostLayout->setContentsMargins(0, 0, 0, 0);
    goalHostLayout->setSpacing(0);
    goalHostLayout->addStretch(1);
    goalHostLayout->addWidget(goalBar_, 100);
    goalHostLayout->addStretch(1);
    shellLayout->addWidget(goalHost);
  }

  auto *todoPanel = new TodoPanel(shell);
  todoPanel_ = todoPanel;
  shellLayout->addWidget(todoPanel);

  auto *approvalPanel = new PermissionPanel(shell);
  approvalPanel_ = approvalPanel;
  approvalPanel->onDecision = [this](const QString &toolCallId, int decision) {
    activate();
    mw_->answerApprovalDecision(toolCallId, decision);
    for (auto it = mw_->approvalQueue_.begin(); it != mw_->approvalQueue_.end(); ++it) {
      auto &queue = it.value();
      for (int i = 0; i < queue.size(); ++i) {
        if (queue[i].toolCallId == toolCallId) queue.removeAt(i--);
      }
    }
    updatePanelsForSelf();
    mw_->refreshSidebar();
  };
  shellLayout->addWidget(approvalPanel);

  auto *questionPanel = new QuestionPanel(shell);
  questionPanel_ = questionPanel;
  questionPanel->onAnswer = [this](const QString &toolCallId, const QJsonObject &answers, bool dismissed) {
    activate();
    mw_->agent_->answerQuestion(toolCallId, answers, dismissed);
    for (auto it = mw_->questionQueue_.begin(); it != mw_->questionQueue_.end(); ++it) {
      auto &queue = it.value();
      for (int i = 0; i < queue.size(); ++i) {
        if (queue[i].toolCallId == toolCallId) queue.removeAt(i--);
      }
    }
    updatePanelsForSelf();
    mw_->refreshSidebar();
  };
  shellLayout->addWidget(questionPanel);

  auto *planPanel = new PlanPanel(shell);
  planPanel_ = planPanel;
  planPanel->onAnswer = [this](const QString &toolCallId, bool approved, const QString &feedback) {
    activate();
    mw_->agent_->answerPlan(toolCallId, approved, feedback);
    for (auto it = mw_->planQueue_.begin(); it != mw_->planQueue_.end(); ++it) {
      auto &queue = it.value();
      for (int i = 0; i < queue.size(); ++i) {
        if (queue[i].toolCallId == toolCallId) queue.removeAt(i--);
      }
    }
    updatePanelsForSelf();
    mw_->refreshSidebar();
  };
  shellLayout->addWidget(planPanel);

  backgroundBar_ = new QWidget(shell);
  backgroundBar_->setMaximumWidth(820);
  auto *bgOuter = new QHBoxLayout(backgroundBar_);
  bgOuter->setContentsMargins(0, 0, 0, 8);
  bgOuter->setSpacing(0);
  backgroundLayout_ = new QHBoxLayout();
  backgroundLayout_->setContentsMargins(0, 0, 0, 0);
  backgroundLayout_->setSpacing(6);
  backgroundLayout_->addStretch(1);
  bgOuter->addLayout(backgroundLayout_, 1);
  backgroundBar_->hide();
  shellLayout->addWidget(backgroundBar_, 0, Qt::AlignHCenter);

  taskComposer_ = new Composer(shell, true);
  taskComposer_->setSnowCapEnabled(false);
  taskComposer_->setModelCatalog(&mw_->catalog_);
  mw_->attachAttachmentResolver(taskComposer_);
  taskComposer_->setPlaceholder(
      QStringLiteral("Reply, refine the task, or ask a question…  (/btw: side question)"));
  taskComposer_->setSendKey(mw_->settings_.sendKey);
  taskComposer_->setPermissions(mw_->settings_.permissionRead, mw_->settings_.permissionWrite,
                                mw_->settings_.permissionCommands);
  taskComposer_->setModelOptions(QStringList{sessionModelFor(mw_->settings_)} + mw_->settings_.recentModels);

  usageBarWidget_ = new UsageLimitBar(shell);
  usageBar_ = usageBarWidget_;
  usageBarWidget_->onResumeToggled = [this] {
    activate();
    auto it = mw_->usageRecovery_.find(sessionId_);
    if (it == mw_->usageRecovery_.end()) return;
    const qint64 now = nowMs();
    if (it->resetAtMs > 0 && it->resetAtMs <= now) {
      if (!mw_->agent_->isRunning(sessionId_)) mw_->resumeUsageTurn(sessionId_);
      return;
    }
    it->autoResume = !it->autoResume;
    if (it->autoResume) it->snoozed = false;
    mw_->updateUsageBar();
    updateUsageBarForSelf();
    if (it->autoResume) mw_->armUsageReset(sessionId_, it->resetAtMs);
  };
  usageBarWidget_->onSnoozeToggled = [this] {
    activate();
    auto it = mw_->usageRecovery_.find(sessionId_);
    if (it == mw_->usageRecovery_.end()) return;
    it->snoozed = !it->snoozed;
    if (it->snoozed) it->autoResume = false;
    mw_->updateUsageBar();
    updateUsageBarForSelf();
    if (it->snoozed && it->resetAtMs > nowMs()) mw_->armUsageReset(sessionId_, it->resetAtMs);
  };
  usageBarWidget_->onDismissed = [this] {
    activate();
    mw_->usageRecovery_.remove(sessionId_);
    mw_->updateUsageBar();
    updateUsageBarForSelf();
  };
  {
    auto *usageHost = new QWidget(shell);
    auto *usageHostLayout = new QHBoxLayout(usageHost);
    usageHostLayout->setContentsMargins(0, 0, 0, 0);
    usageHostLayout->setSpacing(0);
    usageHostLayout->addStretch(1);
    usageHostLayout->addWidget(usageBar_, 100);
    usageHostLayout->addStretch(1);
    usageBar_->setMaximumWidth(941);
    shellLayout->addWidget(usageHost);
  }

  {
    auto *queued = new QueuedMessagesPanel(shell);
    queued->setMaximumWidth(941);
    queued->onSendNow = [this](int index) { activate(); mw_->sendQueuedNowFor(sessionId_, index); };
    queued->onEdit = [this](int index) { activate(); mw_->editQueuedFor(sessionId_, index); };
    queued->onDelete = [this](int index) { activate(); mw_->deleteQueuedFor(sessionId_, index); };
    queuedPanel_ = queued;
    auto *queuedHost = new QWidget(shell);
    auto *queuedHostLayout = new QHBoxLayout(queuedHost);
    queuedHostLayout->setContentsMargins(0, 0, 0, 0);
    queuedHostLayout->setSpacing(0);
    queuedHostLayout->addStretch(1);
    queuedHostLayout->addWidget(queuedPanel_, 100);
    queuedHostLayout->addStretch(1);
    shellLayout->addWidget(queuedHost);
  }

  taskComposer_->setMaximumWidth(941);
  {
    auto *composerHost = new QWidget(shell);
    auto *hostLayout = new QHBoxLayout(composerHost);
    hostLayout->setContentsMargins(0, 0, 0, 10);
    hostLayout->setSpacing(0);
    hostLayout->addStretch(1);
    hostLayout->addWidget(taskComposer_, 100);
    hostLayout->addStretch(1);
    shellLayout->addWidget(composerHost);
  }

  mainLayout->addWidget(shell);
}

void ChatView::connectThread(ThreadView *view, bool side)
{
  if (!view) return;
  connect(view, &ThreadView::copyRequested, this, [this](const QString &text) {
    QApplication::clipboard()->setText(text);
    mw_->toast(QStringLiteral("Copied to clipboard"));
  });
  connect(view, &ThreadView::uncompactRequested, this, [this, side] {
    const QString id = side ? sideSessionId_ : sessionId_;
    if (id.isEmpty()) return;
    if (mw_->agent_->isRunning(id)) {
      mw_->toast(QStringLiteral("Stop the running response before restoring this task."), true);
      return;
    }
    const int restored = mw_->agent_->restoreLastCompaction(id);
    mw_->toast(restored > 0 ? QStringLiteral("Compaction undone - %1 earlier messages restored").arg(restored)
                            : QStringLiteral("Nothing to restore: no compaction archive for this task"),
               restored == 0);
    if (side) refreshBtwPane();
    else mw_->refreshTask();
    mw_->refreshSidebar();
  });
  connect(view, &ThreadView::retryRequested, this, [this, side] {
    activate();
    if (side) {
      if (sideSessionId_.isEmpty() || mw_->agent_->isRunning(sideSessionId_)) return;
      mw_->startTurn(sideSessionId_, QString(), QStringLiteral("ask"), QJsonArray(), true);
    } else if (embedded_) {
      mw_->retrySession(sessionId_);
    } else {
      mw_->retryActive();
    }
  });
  connect(view, &ThreadView::continueRequested, this, [this, side](const Message &message) {
    activate();
    if (side) {
      if (sideSessionId_.isEmpty() || mw_->agent_->isRunning(sideSessionId_)) return;
      mw_->startTurn(sideSessionId_, QStringLiteral("Continue from where you left off."),
                     QStringLiteral("ask"), QJsonArray());
    } else if (embedded_) {
      mw_->continueSession(sessionId_, message);
    } else {
      mw_->onContinueMessage(message);
    }
  });
  connect(view, &ThreadView::stopRequested, this, [this, side] {
    const QString id = side ? sideSessionId_ : sessionId_;
    if (id.isEmpty()) return;
    mw_->agent_->cancelSession(id);
    mw_->toast(QStringLiteral("Stopping…"), false);
  });
  if (side) return;

  connect(view, &ThreadView::contentWidthChanged, this, [this](int width) {
    mw_->settings_.conversationWidth = width;
    mw_->saveSettings();
    applyConversationWidths();
    mw_->applyConversationWidths();
  });
  connect(view, &ThreadView::columnWidthChanged, this, [this](int) { applyConversationWidths(); });
  connect(view, &ThreadView::openChangeRequested, this, [this](const QString &path) {
    activate();
    if (embedded_) mw_->openIdeChatPath(sessionId_, path);
    else mw_->openChangePath(path);
  });
  connect(view, &ThreadView::reviewRequested, this, [this](const QString &path) {
    activate();
    if (embedded_) mw_->openIdeChatPath(sessionId_, path);
    else mw_->openChangePath(path);
  });
  connect(view, &ThreadView::fileOpenRequested, this, [this](const QString &path) {
    activate();
    if (embedded_) mw_->openIdeChatPath(sessionId_, path);
    else mw_->openChatPath(path);
  });
  connect(view, &ThreadView::undoRequested, this, [this] {
    activate();
    mw_->undoActiveChanges();
  });
  connect(view, &ThreadView::openSubagentRequested, this, [this](const QString &childId) {
    activate();
    const Session *child = mw_->store_->find(childId);
    if (child && !child->extra.value(QStringLiteral("swarmAgentId")).toString().isEmpty()) {
      mw_->openWorkerTranscript(childId);
    } else {
      mw_->openSession(childId);
    }
  });
}

void ChatView::connectComposer(Composer *composer, bool side)
{
  if (!composer) return;
  connect(composer, &Composer::submitted, this,
          [this, side](const QString &content, const QString &mode, const QJsonArray &attachments) {
            activate();
            if (side) {
              mw_->submitBtw(content, attachments);
            } else if (embedded_) {
              mw_->submitForSession(sessionId_, content, mode, attachments, false);
              if (Session *session = mw_->store_->find(sessionId_)) setComposerMode(session->mode);
            } else {
              mw_->submitFromTask(content, mode, attachments);
              if (Session *session = mw_->store_->find(sessionId_)) setComposerMode(session->mode);
            }
          });
  connect(composer, &Composer::commandRequested, this,
          [this, side](const QString &command, const QString &argument) {
            activate();
            if (side && command == QStringLiteral("/btw")) mw_->submitBtw(argument, QJsonArray());
            else if (embedded_ && command == QStringLiteral("/new")) mw_->resetIdeChatSession(sessionId_);
            else mw_->handleCommand(command, argument);
          });
  connect(composer, &Composer::skillRequested, this,
          [this](const QString &name, const QString &argument) {
            activate();
            mw_->handleSkillRequest(qobject_cast<Composer *>(sender()), name, argument);
          });
  connect(composer, &Composer::stopRequested, this, [this, side] {
    activate();
    if (side) {
      if (!sideSessionId_.isEmpty()) mw_->agent_->cancelSession(sideSessionId_);
    } else if (embedded_) {
      mw_->agent_->cancelSession(sessionId_);
      mw_->toast(QStringLiteral("Stopping…"), false);
    } else {
      mw_->stopActive();
    }
  });
  connect(composer, &Composer::compressRequested, this, [this, side] {
    activate();
    mw_->compressContextFor(side ? (sideSessionId_.isEmpty() ? sessionId_ : sideSessionId_) : sessionId_);
  });
  connect(composer, &Composer::modelRequested, this,
          [this] { mw_->showSettingsTab(QStringLiteral("models")); });
  connect(composer, &Composer::settingsRequested, this,
          [this] { mw_->showSettingsTab(QStringLiteral("permissions")); });
  connect(composer, &Composer::modelSettingsRequested, this,
          [this] { mw_->showSettingsTab(QStringLiteral("models")); });
  if (embedded_) {
    connect(composer, &Composer::permissionsChanged, this,
            [this](bool read, bool write, bool commands) {
              activate();
              mw_->updatePermissions(read, write, commands);
              updateComposerForSelf();
            });
    connect(composer, &Composer::modelSelected, this, [this](const QString &model) {
      activate();
      mw_->selectModel(model);
      updateComposerForSelf();
    });
    connect(composer, &Composer::providerModelSelected, this,
            [this](const QString &provider, const QString &model) {
              activate();
              mw_->selectProviderModel(provider, model);
              updateComposerForSelf();
            });
    connect(composer, &Composer::reasoningChanged, this, [this](const QString &level) {
      activate();
      mw_->onReasoningLevel(level);
    });
    connect(composer, &Composer::modelPickerOpened, this, [this] {
      activate();
      mw_->fetchPickerModels();
    });
  } else {
    connect(composer, &Composer::permissionsChanged, mw_, &MainWindow::updatePermissions);
    connect(composer, &Composer::modelSelected, mw_, &MainWindow::selectModel);
    connect(composer, &Composer::providerModelSelected, mw_, &MainWindow::selectProviderModel);
    connect(composer, &Composer::reasoningChanged, mw_, &MainWindow::onReasoningLevel);
    connect(composer, &Composer::modelPickerOpened, mw_, &MainWindow::fetchPickerModels);
  }
  connect(composer, &Composer::favouritesChanged, this, [this](const QStringList &favourites) {
    mw_->settings_.favoriteModels = favourites;
    mw_->catalog_.setFavorites(favourites);
    mw_->saveSettings();
  });
  if (side) return;
  connect(composer, &Composer::modeChanged, this, [this](const QString &mode) {
    activate();
    Session *session = mw_->store_->find(sessionId_);
    if (!session) return;
    session->mode = (mode == QStringLiteral("ask") || mode == QStringLiteral("plan")
                     || mode == QStringLiteral("debug")) ? mode : QStringLiteral("agent");
    mw_->store_->save();
    updateHeaderForSelf();
    mw_->refreshTask();
  });
}

void ChatView::showSkillOffer(const QString &text, const QString &primaryLabel, bool showRetire)
{
  if (!skillOfferBanner_) return;
  if (skillOfferText_) skillOfferText_->setText(text);
  if (skillOfferPrimary_) {
    const QString label = primaryLabel.trimmed().isEmpty()
        ? QStringLiteral("Save as skill") : primaryLabel.trimmed();
    skillOfferPrimary_->setText(label);
    skillOfferPrimary_->show();
  }
  if (skillOfferRetire_) skillOfferRetire_->setVisible(showRetire);
  skillOfferBanner_->show();
}

void ChatView::hideSkillOffer()
{
  if (skillOfferBanner_) skillOfferBanner_->hide();
}

void ChatView::setSession(const Session &session, const LiveStream *live)
{
  if (thread_) thread_->setSession(session, live);
  dirty_ = false;
}

void ChatView::setComposerMode(const QString &mode)
{
  if (taskComposer_) taskComposer_->setMode(mode);
}

void ChatView::applyConversationWidths()
{
  if (!thread_ || !mw_) return;
  const int viewport = thread_->width() > 0 ? thread_->width() : width();
  const int column = thread_->contentWidth() > 0
      ? thread_->contentWidth()
      : metrics::chatContentWidth(viewport, mw_->settings_.conversationWidth);
  const int card = column + metrics::chatContentExtra;
  if (taskComposer_) taskComposer_->setMaximumWidth(card);
  if (goalBar_) goalBar_->setMaximumWidth(card);
  if (usageBar_) usageBar_->setMaximumWidth(card);
  if (queuedPanel_) queuedPanel_->setMaximumWidth(card);
  if (backgroundBar_) backgroundBar_->setMaximumWidth(card);
}

void ChatView::showEvent(QShowEvent *event)
{
  QWidget::showEvent(event);
  applyConversationWidths();
  // Defer until the widget has real geometry/screen association; restoring
  // a restored tab/pane builds its transcript once here, not on every token.
  QTimer::singleShot(0, this, [this] {
    if (!isVisible()) return;
    applyConversationWidths();
    if (!loaded_ || dirty_) refreshFromStore();
  });
}

void ChatView::updateHeaderForSelf()
{
  if (!mw_ || !mw_->store_) return;
  const Session *session = mw_->store_->find(sessionId_);
  if (!session) return;
  if (taskTitle_) taskTitle_->setText(session->title);
  const QString root = session->workspace.isEmpty() ? mw_->workspace_.root() : session->workspace;
  if (taskSub_) {
    taskSub_->setText(QStringLiteral("%1 mode · %2")
                          .arg(modeLabelFor(session->mode),
                               root.isEmpty() ? QStringLiteral("no project")
                                              : QFileInfo(root).fileName()));
  }
  if (projectChip_) {
    projectChip_->setText((root.isEmpty() ? QStringLiteral("No project")
                                          : QFileInfo(root).fileName())
                          + QStringLiteral("  ▾"));
  }
  if (pinButton_) pinButton_->setActive(session->pinned);
  if (!embedded_) mw_->setSessionTitle(session->id, session->title);
}

void ChatView::updateComposerForSelf()
{
  if (!mw_ || !taskComposer_) return;
  const Session *session = mw_->store_ ? mw_->store_->find(sessionId_) : nullptr;
  if (session) {
    taskComposer_->setMode(session->mode);
    taskComposer_->setPermissions(mw_->settings_.permissionRead, mw_->settings_.permissionWrite,
                                  mw_->settings_.permissionCommands);
  }
  const QString model = sessionModelFor(mw_->settings_);
  const QString label = model.isEmpty() ? QStringLiteral("No model") : model;
  const QStringList options = QStringList{model} + mw_->settings_.recentModels;
  taskComposer_->setModelLabel(label, mw_->endpointReady());
  taskComposer_->setModelOptions(options);
  if (sideComposer_) {
    sideComposer_->setModelLabel(label, mw_->endpointReady());
    sideComposer_->setModelOptions(options);
    sideComposer_->setPermissions(mw_->settings_.permissionRead, mw_->settings_.permissionWrite,
                                  mw_->settings_.permissionCommands);
  }
  const bool busy = !sessionId_.isEmpty() && mw_->agent_
      && (mw_->agent_->isRunning(sessionId_) || mw_->agent_->isCompacting(sessionId_));
  taskComposer_->setBusy(busy);
}

void ChatView::updateGoalBarForSelf()
{
  if (!goalBar_ || !mw_) return;
  const Session *session = mw_->store_->find(sessionId_);
  if (!session || !session->hasGoal) {
    goalBar_->hide();
    if (goalPill_) goalPill_->setCheckedLook(false);
    return;
  }
  goalBar_->setVisible(true);
  QString phaseText = session->goal.phase.left(1).toUpper() + session->goal.phase.mid(1);
  if (session->goal.phase == QStringLiteral("active") && !mw_->agent_->goalArmed(session->id))
    phaseText += QStringLiteral(" · idle");
  if (goalPhase_) {
    goalPhase_->setText(phaseText);
    goalPhase_->setToolTip(QStringLiteral("Goal rounds used: %1 of %2")
                               .arg(session->goal.roundsStarted)
                               .arg(session->goal.maxRounds));
  }
  if (goalObjective_) {
    goalObjective_->setText(session->goal.objective);
    goalObjective_->setToolTip(session->goal.blockedReason.isEmpty()
                                   ? session->goal.objective
                                   : session->goal.objective + QStringLiteral("\nBlocked: ")
                                         + session->goal.blockedReason);
  }
  if (goalToggle_) {
    goalToggle_->setIconName(session->goal.phase == QStringLiteral("active")
                                 ? QStringLiteral("pause") : QStringLiteral("play"));
  }
  if (goalPill_) goalPill_->setCheckedLook(true);
}

void ChatView::updateTodoPanelForSelf()
{
  auto *panel = static_cast<TodoPanel *>(todoPanel_);
  if (panel) panel->hide();
  if (mw_) mw_->updateActivitySidebar();
}

void ChatView::updateQueuedPanelForSelf()
{
  auto *panel = static_cast<QueuedMessagesPanel *>(queuedPanel_);
  if (!panel || !mw_) return;
  const QVector<MainWindow::Queued> items = mw_->queues_.value(sessionId_);
  QVector<QueuedMessagesPanel::Entry> entries;
  entries.reserve(items.size());
  for (const MainWindow::Queued &q : items)
    entries.append(QueuedMessagesPanel::Entry{q.content, q.attachments});
  const QString subtitle = mw_->agent_->isCompacting(sessionId_)
      ? QStringLiteral("Waiting for compaction to finish")
      : QStringLiteral("Sends after agent finishes working");
  panel->setEntries(entries, subtitle);
}

void ChatView::updateUsageBarForSelf()
{
  if (!usageBarWidget_ || !mw_) return;
  const auto it = mw_->usageRecovery_.constFind(sessionId_);
  if (it == mw_->usageRecovery_.constEnd()) {
    usageBarWidget_->clear();
    return;
  }
  usageBarWidget_->present(it->message, it->resetAtMs, nowMs());
  usageBarWidget_->setAutoResume(it->autoResume);
  usageBarWidget_->setSnoozed(it->snoozed);
}

void ChatView::presentNextApprovalForSelf()
{
  auto *panel = static_cast<PermissionPanel *>(approvalPanel_);
  if (!panel || !mw_) return;
  QString queueSession = sessionId_;
  QVector<MainWindow::PendingApprovalUi> queue = mw_->approvalQueue_.value(queueSession);
  if (queue.isEmpty() && !sideSessionId_.isEmpty() && sidePane_ && sidePane_->isVisible()) {
    queueSession = sideSessionId_;
    queue = mw_->approvalQueue_.value(queueSession);
  }
  if (queue.isEmpty()) {
    panel->hide();
    presentedApprovalId_.clear();
    return;
  }
  const MainWindow::PendingApprovalUi &next = queue.first();
  if (next.toolCallId == presentedApprovalId_ && panel->isVisible()) return;
  presentedApprovalId_ = next.toolCallId;
  panel->present(next.toolCallId, next.kind, next.description);
}

void ChatView::presentNextQuestionForSelf()
{
  auto *panel = static_cast<QuestionPanel *>(questionPanel_);
  if (!panel || !mw_) return;
  QVector<MainWindow::PendingQuestionUi> queue = mw_->questionQueue_.value(sessionId_);
  if (queue.isEmpty() && !sideSessionId_.isEmpty() && sidePane_ && sidePane_->isVisible())
    queue = mw_->questionQueue_.value(sideSessionId_);
  if (queue.isEmpty()) {
    panel->hide();
    presentedQuestionId_.clear();
    return;
  }
  const MainWindow::PendingQuestionUi &next = queue.first();
  if (next.toolCallId == presentedQuestionId_ && panel->isVisible()) return;
  presentedQuestionId_ = next.toolCallId;
  panel->present(next.toolCallId, next.questions);
}

void ChatView::presentNextPlanForSelf()
{
  auto *panel = static_cast<PlanPanel *>(planPanel_);
  if (!panel || !mw_) return;
  QVector<MainWindow::PendingPlanUi> queue = mw_->planQueue_.value(sessionId_);
  if (queue.isEmpty() && !sideSessionId_.isEmpty() && sidePane_ && sidePane_->isVisible())
    queue = mw_->planQueue_.value(sideSessionId_);
  if (queue.isEmpty()) {
    panel->hide();
    presentedPlanId_.clear();
    return;
  }
  const MainWindow::PendingPlanUi &next = queue.first();
  if (next.toolCallId == presentedPlanId_ && panel->isVisible()) return;
  presentedPlanId_ = next.toolCallId;
  panel->present(next.toolCallId, next.plan);
}

void ChatView::updatePanelsForSelf()
{
  updateHeaderForSelf();
  updateComposerForSelf();
  updateGoalBarForSelf();
  updateTodoPanelForSelf();
  updateQueuedPanelForSelf();
  updateUsageBarForSelf();
  presentNextApprovalForSelf();
  presentNextQuestionForSelf();
  presentNextPlanForSelf();
  updateBtwComposerState();
  if (mw_) {
    mw_->updateSubagentBannerFor(this);
    mw_->refreshBackgroundBarFor(this);
  }
}

void ChatView::refreshFromStore()
{
  if (!mw_ || !mw_->store_ || !thread_) return;
  const Session *session = mw_->store_->find(sessionId_);
  if (!session) return;
  LiveStream live;
  bool hasLive = false;
  for (auto it = mw_->live_.constBegin(); it != mw_->live_.constEnd(); ++it) {
    if (it->sessionId == sessionId_) {
      live = it.value();
      hasLive = true;
      break;
    }
  }
  if (hasLive) live.partsBuffer.flush(live.parts);
  thread_->setSession(*session, hasLive ? &live : nullptr);
  updatePanelsForSelf();
  refreshBtwPane();
  loaded_ = true;
  dirty_ = false;
}

void ChatView::refreshBtwPane()
{
  if (!sideThread_ || sideSessionId_.isEmpty() || !sidePane_ || !sidePane_->isVisible()) return;
  const Session *side = mw_->store_->find(sideSessionId_);
  if (!side) return;
  LiveStream live;
  bool hasLive = false;
  const QString target = side->id;
  for (auto it = mw_->live_.constBegin(); it != mw_->live_.constEnd(); ++it) {
    if (it.value().sessionId == target) {
      live = it.value();
      hasLive = true;
      break;
    }
  }
  if (hasLive) live.partsBuffer.flush(live.parts);
  sideThread_->setSession(*side, hasLive ? &live : nullptr);
}

void ChatView::updateBtwComposerState()
{
  if (sideComposer_) {
    const bool busy = !sideSessionId_.isEmpty() && mw_->agent_
        && (mw_->agent_->isRunning(sideSessionId_) || mw_->agent_->isCompacting(sideSessionId_));
    sideComposer_->setBusy(busy);
  }
  if (sideQueuedPanel_) {
    auto *panel = static_cast<QueuedMessagesPanel *>(sideQueuedPanel_);
    const QVector<MainWindow::Queued> items = sideSessionId_.isEmpty()
        ? QVector<MainWindow::Queued>()
        : mw_->queues_.value(sideSessionId_);
    QVector<QueuedMessagesPanel::Entry> entries;
    entries.reserve(items.size());
    for (const MainWindow::Queued &q : items)
      entries.append(QueuedMessagesPanel::Entry{q.content, q.attachments});
    const QString subtitle = mw_->agent_ && mw_->agent_->isCompacting(sideSessionId_)
        ? QStringLiteral("Waiting for compaction to finish")
        : QStringLiteral("Sends after the side answer finishes");
    panel->setEntries(entries, subtitle);
  }
  if (sideUsageBarWidget_) {
    const auto it = mw_->usageRecovery_.constFind(sideSessionId_);
    if (it == mw_->usageRecovery_.constEnd()) {
      sideUsageBarWidget_->clear();
    } else {
      sideUsageBarWidget_->present(it->message, it->resetAtMs, nowMs());
      sideUsageBarWidget_->setAutoResume(it->autoResume);
      sideUsageBarWidget_->setSnoozed(it->snoozed);
    }
  }
}

} // namespace lazycoder
