// Full-height floating right-side Activity sidebar: Tasks/Todolist, Subagents
// & Swarms, and Background Running Terminals (click a terminal to inspect its
// live output inside the sidebar, Antigravity-style). Includes a top-right
// minimize button that collapses with a splash animation into a floating
// circular orb; activity events trigger a jump + water-splash ripple on the orb.
#pragma once

#include <QJsonArray>
#include <QPointer>
#include <QString>
#include <QVector>
#include <QWidget>

class QLabel;
class QPlainTextEdit;
class QScrollArea;
class QTimer;
class QVariantAnimation;
class QVBoxLayout;

namespace lazycoder {

struct ActivityAgentItem {
  QString sessionId;
  QString label;
  QString role;
  QString status; // running | completed | failed | cancelled | partial | idle
  QString action;
  bool isSwarm = false;
  qint64 tokens = 0;
};

struct ActivityTerminalItem {
  QString key;
  QString processId;
  QString title;
  QString command;
  QString output;
  bool running = false;
  bool isMainTerminal = false;
};

enum class ActivityEventKind {
  AgentDeployed,
  AgentCompleted,
  AllAgentsCompleted,
  TaskStarted,
  TaskCompleted,
  AllTasksCompleted,
};

// Floating circular orb shown when ActivitySidebar is minimized.
// Draws a theme-matched water-splash ripple + springy jump on events.
class ActivitySplashOrb : public QWidget {
  Q_OBJECT
public:
  explicit ActivitySplashOrb(QWidget *parent = nullptr);

  void setBadgeCount(int count);
  void setSplashLabel(const QString &text);
  void triggerSplash(bool jump = true);
  void repositionInParent();

signals:
  void clicked();

protected:
  void paintEvent(QPaintEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void enterEvent(QEnterEvent *event) override;
  void leaveEvent(QEvent *event) override;

private:
  int badgeCount_ = 0;
  bool hovered_ = false;
  qreal rippleT_ = 1.0; // 0..1 expanding water ripples
  qreal jumpY_ = 0.0;   // vertical bounce offset (px)
  QString splashLabel_;
  QTimer *animTimer_ = nullptr;
  qint64 splashStartMs_ = 0;
  bool jumpActive_ = false;
};

class ActivitySidebar : public QWidget {
  Q_OBJECT
public:
  explicit ActivitySidebar(QWidget *parent = nullptr);

  void setBranch(const QString &branch);
  void setTodos(const QJsonArray &todos);
  void setAgents(const QVector<ActivityAgentItem> &agents);
  void setTerminals(const QVector<ActivityTerminalItem> &terminals);
  void setMinimized(bool minimized, bool animate = true);
  void hideAll();
  bool isMinimized() const { return minimized_; }
  bool hasContent() const;

  void attachOrbHost(QWidget *host);
  void setOverlaysSuppressed(bool suppressed);
  void repositionOverlays();
  void setTopInset(int px) { topInset_ = px; repositionOverlays(); }
  void notifyEvent(ActivityEventKind kind, const QString &label = QString());

signals:
  void openAgentRequested(const QString &sessionId);
  void stopTerminalRequested(const ActivityTerminalItem &item);
  void openMainTerminalRequested();
  void minimizedChanged(bool minimized);

protected:
  void paintEvent(QPaintEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;

private:
  void rebuildTodos();
  void rebuildAgents();
  void rebuildTerminals();
  void openTerminalOutput(const ActivityTerminalItem &item);
  void closeTerminalOutput();
  void refreshTerminalOutput();
  void detectStateTransitions(const QJsonArray &oldTodos, const QJsonArray &newTodos,
                              const QVector<ActivityAgentItem> &oldAgents,
                              const QVector<ActivityAgentItem> &newAgents);
  void updateOrbBadge();
  void showSplashBurst(const QPointF &centerGlobal);

  QString branch_;
  QJsonArray todos_;
  QVector<ActivityAgentItem> agents_;
  QVector<ActivityTerminalItem> terminals_;

  bool minimized_ = false;
  int targetWidth_ = 292;
  int topInset_ = 40;
  bool hasInitializedState_ = false;
  bool overlaysSuppressed_ = false;
  QString activeTerminalKey_;

  QLabel *branchLabel_ = nullptr;
  QWidget *listPage_ = nullptr;
  QWidget *todosHost_ = nullptr;
  QVBoxLayout *todosLayout_ = nullptr;
  QLabel *todosCount_ = nullptr;
  QWidget *agentsHost_ = nullptr;
  QVBoxLayout *agentsLayout_ = nullptr;
  QLabel *agentsCount_ = nullptr;
  QWidget *terminalsHost_ = nullptr;
  QVBoxLayout *terminalsLayout_ = nullptr;
  QLabel *terminalsCount_ = nullptr;

  QWidget *terminalPage_ = nullptr;
  QLabel *termTitle_ = nullptr;
  QLabel *termCmd_ = nullptr;
  QLabel *termStatus_ = nullptr;
  QPlainTextEdit *termOutput_ = nullptr;
  QWidget *termStopBtn_ = nullptr;

  QPointer<QWidget> orbHost_;
  QPointer<ActivitySplashOrb> orb_;
  QPointer<QWidget> splashWave_;
};

} // namespace lazycoder
