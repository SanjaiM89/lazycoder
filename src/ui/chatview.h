// One chat surface bound to a single agent session. Each tab, split pane or
// pop-out window hosts a ChatView; AgentLoop events are routed here by the
// ChatRegistry and hidden views refresh from the store when shown again.
#pragma once

#include "core/conversationstore.h"
#include "ui/threadview.h"

#include <QPointer>
#include <QString>
#include <QWidget>

class QLabel;
class QHBoxLayout;
class QPushButton;
class QShowEvent;

namespace lazycoder {

class Composer;
class GoalBar;
class MainWindow;
class PermissionPanel;
class PlanPanel;
class QueuedMessagesPanel;
class QuestionPanel;
class TodoPanel;
class UsageLimitBar;
class PillButton;
class IconButton;

class ChatView : public QWidget {
  Q_OBJECT
public:
  explicit ChatView(MainWindow *window, const QString &sessionId, QWidget *parent = nullptr,
                    bool embedded = false);
  ~ChatView() override;

  bool isEmbedded() const { return embedded_; }

  QString sessionId() const { return sessionId_; }
  void setSessionId(const QString &id) { sessionId_ = id; }
  ThreadView *thread() const { return thread_; }
  Composer *composer() const { return taskComposer_; }
  ThreadView *sideThread() const { return sideThread_; }
  Composer *sideComposer() const { return sideComposer_; }
  QWidget *sidePane() const { return sidePane_; }
  QWidget *goalBar() const { return goalBar_; }
  QLabel *taskTitle() const { return taskTitle_; }
  QLabel *taskSub() const { return taskSub_; }
  PillButton *projectChip() const { return projectChip_; }
  PillButton *goalPill() const { return goalPill_; }
  IconButton *pinButton() const { return pinButton_; }
  QWidget *queuedPanel() const { return queuedPanel_; }
  QWidget *sideQueuedPanel() const { return sideQueuedPanel_; }
  QWidget *backgroundBar() const { return backgroundBar_; }
  QHBoxLayout *backgroundLayout() const { return backgroundLayout_; }
  QWidget *usageBar() const { return usageBar_; }
  QWidget *subagentBanner() const { return subagentBanner_; }
  QLabel *subagentBannerText() const { return subagentBannerText_; }
  QPushButton *subagentStop() const { return subagentStop_; }
  QWidget *skillOfferBanner() const { return skillOfferBanner_; }
  QLabel *skillOfferText() const { return skillOfferText_; }
  QPushButton *skillOfferPrimary() const { return skillOfferPrimary_; }
  QPushButton *skillOfferRetire() const { return skillOfferRetire_; }
  QPushButton *skillOfferDismiss() const { return skillOfferDismiss_; }
  void showSkillOffer(const QString &text, const QString &primaryLabel,
                      bool showRetire = false);
  void hideSkillOffer();
  QString sideSessionId() const { return sideSessionId_; }
  QLabel *sideContextLabel() const { return sideContextLabel_; }
  QWidget *todoPanel() const { return todoPanel_; }
  QWidget *approvalPanel() const { return approvalPanel_; }
  QWidget *questionPanel() const { return questionPanel_; }
  QWidget *planPanel() const { return planPanel_; }

  void setSession(const Session &session, const LiveStream *live);
  void setDirty(bool dirty = true) { dirty_ = dirty; }
  bool isDirty() const { return dirty_; }
  bool isLoaded() const { return loaded_; }

  // Refresh transcript + panels from the shared store/live maps. Used when a
  // hidden tab is shown again or a visible split pane receives state updates.
  void refreshFromStore();
  // Cheap panel/composer sync without rebuilding the transcript.
  void updatePanelsForSelf();
  void setSideSessionId(const QString &id) { sideSessionId_ = id; }
  void setSubagentParentId(const QString &id) { subagentParentId_ = id; }
  void setComposerMode(const QString &mode);
  void applyConversationWidths();
  void updateBtwComposerState();
  void refreshBtwPane();

signals:
  void skillOfferPrimaryRequested();
  void skillOfferRetireRequested();
  void skillOfferDismissRequested();

private:
  friend class MainWindow;
  friend class WindowManager;

  void build();
  void connectThread(ThreadView *view, bool side);
  void connectComposer(Composer *composer, bool side);
  void activate();
  void updateHeaderForSelf();
  void updateComposerForSelf();
  void updateGoalBarForSelf();
  void updateTodoPanelForSelf();
  void updateQueuedPanelForSelf();
  void updateUsageBarForSelf();
  void presentNextApprovalForSelf();
  void presentNextQuestionForSelf();
  void presentNextPlanForSelf();

protected:
  void showEvent(QShowEvent *event) override;

private:

  MainWindow *mw_ = nullptr;
  QString sessionId_;
  bool embedded_ = false;
  bool dirty_ = false;
  bool loaded_ = false;
  QString presentedApprovalId_;
  QString presentedQuestionId_;
  QString presentedPlanId_;

  QLabel *taskTitle_ = nullptr;
  QLabel *taskSub_ = nullptr;
  PillButton *projectChip_ = nullptr;
  PillButton *goalPill_ = nullptr;
  IconButton *pinButton_ = nullptr;
  QWidget *subagentBanner_ = nullptr;
  QLabel *subagentBannerText_ = nullptr;
  QPushButton *subagentStop_ = nullptr;
  QString subagentParentId_;
  QWidget *skillOfferBanner_ = nullptr;
  QLabel *skillOfferText_ = nullptr;
  QPushButton *skillOfferPrimary_ = nullptr;
  QPushButton *skillOfferRetire_ = nullptr;
  QPushButton *skillOfferDismiss_ = nullptr;

  ThreadView *thread_ = nullptr;
  Composer *taskComposer_ = nullptr;
  QWidget *sidePane_ = nullptr;
  ThreadView *sideThread_ = nullptr;
  Composer *sideComposer_ = nullptr;
  QLabel *sideContextLabel_ = nullptr;
  QString sideSessionId_;

  QWidget *goalBar_ = nullptr;
  GoalBar *goalBarWidget_ = nullptr;
  QLabel *goalPhase_ = nullptr;
  QLabel *goalObjective_ = nullptr;
  IconButton *goalToggle_ = nullptr;
  QWidget *todoPanel_ = nullptr;
  QWidget *approvalPanel_ = nullptr;
  QWidget *questionPanel_ = nullptr;
  QWidget *planPanel_ = nullptr;
  QWidget *queuedPanel_ = nullptr;
  QWidget *sideQueuedPanel_ = nullptr;
  UsageLimitBar *usageBarWidget_ = nullptr;
  QWidget *usageBar_ = nullptr;
  QWidget *sideUsageBar_ = nullptr;
  UsageLimitBar *sideUsageBarWidget_ = nullptr;
  QWidget *backgroundBar_ = nullptr;
  QHBoxLayout *backgroundLayout_ = nullptr;
};

} // namespace lazycoder
