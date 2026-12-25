// Live swarm monitor: worker tree, states, token budget and per-worker
// controls. It consumes SwarmManager's Qt signals on the UI thread and
// coalesces them into one model refresh per ~100 ms, so 16 streaming workers
// cannot flood the event loop.
#pragma once

#include "agent/swarm.h"

#include <QHash>
#include <QWidget>

#include <functional>

class QLabel;
class QPaintEvent;
class QProgressBar;
class QPushButton;
class QStandardItemModel;
class QTimer;
class QTreeView;

namespace lazycoder {

// One Agent-tool child listed beside swarm workers in the side panel.
struct TaskChildRow {
  QString sessionId;
  QString label;
  QString role;
  QString state; // running | completed | partial | failed | cancelled | interrupted
  QString currentAction;
  qint64 tokens = 0;
  qint64 elapsedMs = 0;
  bool active = false;
};

class SwarmPanel : public QWidget {
  Q_OBJECT
public:
  explicit SwarmPanel(QWidget *parent = nullptr);

  void setManager(SwarmManager *manager);
  void setSwarmId(const QString &swarmId);
  QString swarmId() const { return swarmId_; }
  void setTaskChildrenProvider(std::function<QVector<TaskChildRow>()> provider);
  void refresh();
  void scheduleRefresh();

signals:
  void closeRequested();
  void openAgentRequested(const QString &sessionId);
  void cancelTaskChildRequested(const QString &sessionId);

protected:
  void paintEvent(QPaintEvent *event) override;

private:
  void updateHeader(const SwarmSnapshot &snapshot);
  QString selectedAgentId() const;
  QString selectedSessionId() const;
  QString selectedKind() const;
  void updateActions();

  SwarmManager *manager_ = nullptr;
  std::function<QVector<TaskChildRow>()> taskProvider_;
  QString swarmId_;
  QString lastSnapshotSignature_;
  QLabel *title_ = nullptr;
  QLabel *stats_ = nullptr;
  QLabel *budgetLabel_ = nullptr;
  QProgressBar *budget_ = nullptr;
  QTreeView *tree_ = nullptr;
  QStandardItemModel *model_ = nullptr;
  QPushButton *open_ = nullptr;
  QPushButton *cancel_ = nullptr;
  QPushButton *merge_ = nullptr;
  QPushButton *discard_ = nullptr;
  QPushButton *cancelAll_ = nullptr;
  QTimer *refreshTimer_ = nullptr;
};

} // namespace lazycoder
