// Live swarm monitor: worker tree, states, token budget and per-worker
// controls. It consumes SwarmManager's Qt signals on the UI thread and
// coalesces them into one model refresh per ~100 ms, so 16 streaming workers
// cannot flood the event loop.
#pragma once

#include "agent/swarm.h"

#include <QHash>
#include <QWidget>

class QLabel;
class QProgressBar;
class QPushButton;
class QStandardItemModel;
class QTimer;
class QTreeView;

namespace lazycoder {

class SwarmPanel : public QWidget {
  Q_OBJECT
public:
  explicit SwarmPanel(QWidget *parent = nullptr);

  void setManager(SwarmManager *manager);
  void setSwarmId(const QString &swarmId);
  QString swarmId() const { return swarmId_; }
  void refresh();

signals:
  void closeRequested();
  void openAgentRequested(const QString &sessionId);

private:
  void scheduleRefresh();
  void updateHeader(const SwarmSnapshot &snapshot);
  QString selectedAgentId() const;
  QString selectedSessionId() const;
  void updateActions();

  SwarmManager *manager_ = nullptr;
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
