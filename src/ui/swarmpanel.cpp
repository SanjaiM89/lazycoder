#include "ui/swarmpanel.h"

#include "core/theme.h"
#include "ui/glass_surfaces.h"
#include "ui/glass_prompts.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QTimer>
#include <QTreeView>
#include <QPainter>
#include <QVBoxLayout>

namespace lazycoder {

namespace {

QString shortTokens(qint64 value)
{
  if (value >= 1000000) return QStringLiteral("%1M").arg(value / 1000000.0, 0, 'f', 1);
  if (value >= 1000) return QStringLiteral("%1k").arg(value / 1000.0, 0, 'f', 1);
  return QString::number(value);
}

QColor stateColor(AgentState state, const Theme &theme)
{
  switch (state) {
  case AgentState::Running: return theme.primary;
  case AgentState::WaitingPermission: return theme.warning;
  case AgentState::Completed: return theme.success;
  case AgentState::Failed: return theme.danger;
  case AgentState::Cancelled:
  case AgentState::TimedOut: return theme.textMuted;
  case AgentState::Queued: return theme.textSecondary;
  }
  return theme.textSecondary;
}

QString stateLabel(const AgentSnapshot &agent)
{
  const qint64 seconds = qMax<qint64>(0, agent.elapsedMs) / 1000;
  return QStringLiteral("%1 %2%3")
      .arg(agent.state == AgentState::Queued ? QStringLiteral("○") : QStringLiteral("●"),
           agentStateName(agent.state),
           seconds > 0 ? QStringLiteral(" · %1s").arg(seconds) : QString());
}

AgentState agentStateFromName(const QString &name)
{
  if (name == QStringLiteral("running")) return AgentState::Running;
  if (name == QStringLiteral("queued")) return AgentState::Queued;
  if (name == QStringLiteral("waiting") || name == QStringLiteral("waiting-permission")) {
    return AgentState::WaitingPermission;
  }
  if (name == QStringLiteral("failed")) return AgentState::Failed;
  if (name == QStringLiteral("cancelled") || name == QStringLiteral("interrupted")) {
    return AgentState::Cancelled;
  }
  if (name == QStringLiteral("timed-out")) return AgentState::TimedOut;
  return AgentState::Completed;
}

} // namespace

SwarmPanel::SwarmPanel(QWidget *parent) : QWidget(parent)
{
  setObjectName(QStringLiteral("swarmPanel"));
  setAutoFillBackground(!backdrop::active());
  QPalette palette = this->palette();
  palette.setColor(QPalette::Window, backdrop::active() ? QColor(Qt::transparent)
                                                        : ThemeManager::instance().theme().bgContainer);
  setPalette(palette);
  setMinimumWidth(280);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(10, 10, 10, 10);
  layout->setSpacing(8);

  auto *header = new QHBoxLayout;
  header->setContentsMargins(0, 0, 0, 0);
  header->setSpacing(6);
  title_ = new QLabel(QStringLiteral("Agent swarm"), this);
  title_->setFont(uiFont(12, QFont::DemiBold));
  header->addWidget(title_);
  header->addStretch(1);
  auto *close = new QPushButton(QStringLiteral("×"), this);
  close->setFlat(true);
  close->setFixedSize(24, 24);
  close->setToolTip(QStringLiteral("Close swarm panel"));
  close->setAccessibleName(QStringLiteral("Close swarm panel"));
  close->setCursor(Qt::PointingHandCursor);
  connect(close, &QPushButton::clicked, this, &SwarmPanel::closeRequested);
  header->addWidget(close);
  layout->addLayout(header);

  stats_ = new QLabel(this);
  stats_->setFont(uiFont(11));
  stats_->setWordWrap(true);
  layout->addWidget(stats_);

  auto *budgetRow = new QHBoxLayout;
  budgetRow->setContentsMargins(0, 0, 0, 0);
  budgetLabel_ = new QLabel(this);
  budgetLabel_->setObjectName(QStringLiteral("swarmBudgetLabel"));
  budgetLabel_->setFont(uiFont(11));
  budgetRow->addWidget(budgetLabel_);
  budgetRow->addStretch(1);
  layout->addLayout(budgetRow);
  budget_ = new QProgressBar(this);
  budget_->setObjectName(QStringLiteral("swarmBudget"));
  budget_->setTextVisible(false);
  budget_->setFixedHeight(4);
  budget_->setRange(0, 100);
  layout->addWidget(budget_);

  model_ = new QStandardItemModel(this);
  tree_ = new QTreeView(this);
  tree_->setObjectName(QStringLiteral("swarmTree"));
  tree_->setModel(model_);
  tree_->setRootIsDecorated(false);
  tree_->setUniformRowHeights(true);
  tree_->setAlternatingRowColors(false);
  tree_->setSelectionBehavior(QAbstractItemView::SelectRows);
  tree_->setSelectionMode(QAbstractItemView::SingleSelection);
  tree_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  if (backdrop::active()) {
    tree_->viewport()->setAutoFillBackground(false);
    QPalette treePalette = tree_->palette();
    treePalette.setColor(QPalette::Base, QColor(Qt::transparent));
    treePalette.setColor(QPalette::Window, QColor(Qt::transparent));
    treePalette.setColor(QPalette::Highlight, QColor(Qt::transparent));
    tree_->setPalette(treePalette);
    tree_->setStyleSheet(QStringLiteral(
        "QTreeView { background: transparent; border: none; outline: none; }"
        "QHeaderView { background: transparent; }"
        "QTreeView::item { padding: 3px 4px; border-radius: 6px; }"
        "QTreeView::item:selected { background: rgba(%1,%2,%3,56); }")
        .arg(backdrop::accent().red()).arg(backdrop::accent().green())
        .arg(backdrop::accent().blue()));
  }
  tree_->header()->setStretchLastSection(true);
  connect(tree_->selectionModel(), &QItemSelectionModel::selectionChanged, this,
          [this] { updateActions(); });
  connect(tree_, &QTreeView::doubleClicked, this, [this] {
    const QString sessionId = selectedSessionId();
    if (!sessionId.isEmpty()) emit openAgentRequested(sessionId);
  });
  layout->addWidget(tree_, 1);

  auto *buttons = new QHBoxLayout;
  buttons->setContentsMargins(0, 0, 0, 0);
  buttons->setSpacing(4);
  const auto makeButton = [this, buttons](const QString &text, const QString &tip) {
    auto *button = new QPushButton(text, this);
    button->setFont(uiFont(11));
    button->setToolTip(tip);
    button->setCursor(Qt::PointingHandCursor);
    buttons->addWidget(button);
    return button;
  };
  open_ = makeButton(QStringLiteral("Open"), QStringLiteral("Open this worker's transcript"));
  cancel_ = makeButton(QStringLiteral("Cancel"), QStringLiteral("Cancel this worker"));
  merge_ = makeButton(QStringLiteral("Merge"), QStringLiteral("Merge this isolated worktree into the task workspace"));
  discard_ = makeButton(QStringLiteral("Discard"), QStringLiteral("Remove this worker's worktree or temp copy"));
  buttons->addStretch(1);
  cancelAll_ = makeButton(QStringLiteral("Cancel all"), QStringLiteral("Cancel every live worker"));
  layout->addLayout(buttons);

  connect(open_, &QPushButton::clicked, this, [this] {
    const QString sessionId = selectedSessionId();
    if (!sessionId.isEmpty()) emit openAgentRequested(sessionId);
  });
  connect(cancel_, &QPushButton::clicked, this, [this] {
    if (selectedKind() == QStringLiteral("task")) {
      emit cancelTaskChildRequested(selectedSessionId());
    } else if (manager_) {
      manager_->cancel(selectedAgentId());
    }
    scheduleRefresh();
  });
  connect(merge_, &QPushButton::clicked, this, [this] {
    const QString id = selectedAgentId();
    if (!manager_ || id.isEmpty()) return;
    if (!glassConfirm(this, QStringLiteral("Merge worker"),
                      QStringLiteral("Merge %1 into the task workspace? Conflicts are "
                                     "reported and nothing is overwritten silently.").arg(id),
                      QStringLiteral("Merge"))) {
      return;
    }
    const MergeResult result = manager_->mergeResult(id, true);
    glassAlert(this, QStringLiteral("Merge result"),
               result.message.isEmpty() ? QStringLiteral("No result.") : result.message);
    scheduleRefresh();
  });
  connect(discard_, &QPushButton::clicked, this, [this] {
    const QString id = selectedAgentId();
    if (!manager_ || id.isEmpty()) return;
    if (!glassConfirm(this, QStringLiteral("Discard worker"),
                      QStringLiteral("Remove the isolated workspace for %1?").arg(id),
                      QStringLiteral("Discard"), true)) {
      return;
    }
    if (!manager_->discardResult(id)) {
      glassAlert(this, QStringLiteral("Discard failed"),
                 QStringLiteral("The workspace could not be removed."));
    }
    scheduleRefresh();
  });
  connect(cancelAll_, &QPushButton::clicked, this, [this] {
    if (manager_) {
      const SwarmSnapshot snapshot = manager_->snapshot(swarmId_);
      for (const AgentSnapshot &agent : snapshot.agents) {
        if (!agentStateIsTerminal(agent.state)) manager_->cancel(agent.id);
      }
    }
    if (taskProvider_) {
      for (const TaskChildRow &row : taskProvider_()) {
        if (row.active) emit cancelTaskChildRequested(row.sessionId);
      }
    }
    scheduleRefresh();
  });

  refreshTimer_ = new QTimer(this);
  refreshTimer_->setSingleShot(true);
  refreshTimer_->setInterval(100); // coalesce streaming updates at ~10 Hz
  connect(refreshTimer_, &QTimer::timeout, this, &SwarmPanel::refresh);

  refresh();
  // Only after the model has its column count.
  tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  tree_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  tree_->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
  updateActions();
}

void SwarmPanel::paintEvent(QPaintEvent *event)
{
  QPainter painter(this);
  if (!backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10,
                         backdrop::Level::Panel)) {
    QWidget::paintEvent(event);
  }
}

void SwarmPanel::setManager(SwarmManager *manager)
{
  if (manager_ == manager) return;
  if (manager_) disconnect(manager_, nullptr, this, nullptr);
  manager_ = manager;
  if (manager_) {
    connect(manager_, &SwarmManager::agentSpawned, this, [this](const QString &) { scheduleRefresh(); });
    connect(manager_, &SwarmManager::agentStateChanged, this,
            [this](const QString &, AgentState) { scheduleRefresh(); });
    connect(manager_, &SwarmManager::agentUsageChanged, this,
            [this](const QString &, const TokenUsage &) { scheduleRefresh(); });
    connect(manager_, &SwarmManager::agentFinished, this,
            [this](const AgentResult &) { scheduleRefresh(); });
    connect(manager_, &SwarmManager::budgetWarning, this,
            [this](const QString &) { scheduleRefresh(); });
    connect(manager_, &SwarmManager::swarmFinished, this,
            [this](const QString &) { scheduleRefresh(); });
  }
  refresh();
}

void SwarmPanel::setSwarmId(const QString &swarmId)
{
  if (swarmId_ == swarmId) return;
  swarmId_ = swarmId;
  refresh();
}

void SwarmPanel::setTaskChildrenProvider(std::function<QVector<TaskChildRow>()> provider)
{
  taskProvider_ = std::move(provider);
  refresh();
}

void SwarmPanel::scheduleRefresh()
{
  if (!refreshTimer_->isActive()) refreshTimer_->start();
}

void SwarmPanel::updateHeader(const SwarmSnapshot &snapshot)
{
  stats_->setText(
      QStringLiteral("%1 agents · %2 running · %3 queued · %4 done · %5 failed · %6 cancelled")
          .arg(snapshot.total)
          .arg(snapshot.running)
          .arg(snapshot.queued)
          .arg(snapshot.completed)
          .arg(snapshot.failed)
          .arg(snapshot.cancelled));
  const qint64 used = snapshot.usage.total();
  const QString cost = snapshot.usage.costUsd > 0
      ? QStringLiteral(" · $%1").arg(snapshot.usage.costUsd, 0, 'f', 4)
      : QString();
  budgetLabel_->setText(QStringLiteral("%1 / %2 tokens%3")
                            .arg(shortTokens(used), shortTokens(snapshot.tokenBudget), cost));
  const int percent = snapshot.tokenBudget > 0
      ? int(qBound<qint64>(qint64(0), used * 100 / snapshot.tokenBudget, qint64(100)))
      : 0;
  budget_->setValue(percent);
  budget_->setToolTip(QStringLiteral("%1 of %2 tokens used%3")
                          .arg(shortTokens(used), shortTokens(snapshot.tokenBudget), cost));
}

void SwarmPanel::refresh()
{
  const SwarmSnapshot snapshot = manager_ ? manager_->snapshot(swarmId_) : SwarmSnapshot{};
  const QVector<TaskChildRow> tasks = taskProvider_ ? taskProvider_() : QVector<TaskChildRow>{};
  if (!manager_ && tasks.isEmpty() && lastSnapshotSignature_.isEmpty()) {
    model_->clear();
    model_->setHorizontalHeaderLabels({QStringLiteral("Worker"), QStringLiteral("State"),
                                       QStringLiteral("Tokens"), QStringLiteral("Doing")});
    updateHeader(SwarmSnapshot{});
    updateActions();
    return;
  }
  updateHeader(snapshot);
  if (!tasks.isEmpty()) {
    int running = 0;
    for (const TaskChildRow &row : tasks) {
      if (row.active) ++running;
    }
    stats_->setText(stats_->text()
                    + QStringLiteral(" · %1 task child%2 (%3 running)")
                          .arg(tasks.size())
                          .arg(tasks.size() == 1 ? QString() : QStringLiteral("ren"))
                          .arg(running));
  }
  const Theme &theme = ThemeManager::instance().theme();
  QString sig = theme.name + QLatin1Char('|') + QString::number(snapshot.agents.size())
      + QLatin1Char('#') + QString::number(tasks.size());
  for (const AgentSnapshot &agent : snapshot.agents) {
    sig += QLatin1Char('|') + agent.id + QLatin1Char(',') + agent.label + QLatin1Char(',')
        + agent.role + QLatin1Char(',') + QString::number(int(agent.state)) + QLatin1Char(',')
        + QString::number(agent.usage.total()) + QLatin1Char(',') + agent.currentAction
        + QLatin1Char(',') + agent.sessionId + QLatin1Char(',') + (agent.isolated ? QLatin1Char('1') : QLatin1Char('0'));
  }
  for (const TaskChildRow &row : tasks) {
    sig += QLatin1Char('|') + row.sessionId + QLatin1Char(',') + row.label + QLatin1Char(',')
        + row.role + QLatin1Char(',') + row.state + QLatin1Char(',') + QString::number(row.tokens)
        + QLatin1Char(',') + row.currentAction + QLatin1Char(',') + QString::number(row.elapsedMs)
        + QLatin1Char(',') + (row.active ? QLatin1Char('1') : QLatin1Char('0'));
  }
  if (sig == lastSnapshotSignature_) {
    updateActions();
    return;
  }
  lastSnapshotSignature_ = sig;
  const QString selected = selectedAgentId();
  model_->clear();
  model_->setHorizontalHeaderLabels({QStringLiteral("Worker"), QStringLiteral("State"),
                                     QStringLiteral("Tokens"), QStringLiteral("Doing")});
  int selectRow = -1;
  for (const AgentSnapshot &agent : snapshot.agents) {
    auto *worker = new QStandardItem(
        QStringLiteral("%1 [%2]").arg(agent.label.isEmpty() ? agent.id : agent.label, agent.role));
    worker->setData(agent.id, Qt::UserRole);
    worker->setData(agent.sessionId, Qt::UserRole + 1);
    worker->setData(int(agent.state), Qt::UserRole + 2);
    worker->setData(agent.isolated, Qt::UserRole + 3);
    worker->setData(QStringLiteral("swarm"), Qt::UserRole + 4);
    worker->setToolTip(QStringLiteral("%1 · %2 · depth %3").arg(agent.id, agent.sessionId).arg(agent.depth));
    auto *state = new QStandardItem(stateLabel(agent));
    state->setForeground(stateColor(agent.state, theme));
    auto *tokens = new QStandardItem(shortTokens(agent.usage.total()));
    tokens->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    auto *doing = new QStandardItem(agent.currentAction);
    doing->setToolTip(agent.currentAction);
    model_->appendRow({worker, state, tokens, doing});
    if (!selected.isEmpty() && agent.id == selected) selectRow = model_->rowCount() - 1;
  }
  for (const TaskChildRow &row : tasks) {
    const AgentState state = agentStateFromName(row.state);
    AgentSnapshot visual;
    visual.state = state;
    visual.elapsedMs = row.elapsedMs;
    auto *worker = new QStandardItem(
        QStringLiteral("%1 [%2]").arg(row.label.isEmpty() ? row.sessionId : row.label, row.role));
    worker->setData(row.sessionId, Qt::UserRole);
    worker->setData(row.sessionId, Qt::UserRole + 1);
    worker->setData(int(state), Qt::UserRole + 2);
    worker->setData(false, Qt::UserRole + 3);
    worker->setData(QStringLiteral("task"), Qt::UserRole + 4);
    worker->setToolTip(QStringLiteral("%1 · %2").arg(row.sessionId, row.role));
    auto *stateItem = new QStandardItem(
        row.state.isEmpty() ? stateLabel(visual)
                            : QStringLiteral("%1 %2%3")
                                  .arg(row.active ? QStringLiteral("●") : QStringLiteral("○"), row.state,
                                       row.elapsedMs > 0
                                           ? QStringLiteral(" · %1s").arg(row.elapsedMs / 1000)
                                           : QString()));
    stateItem->setForeground(stateColor(state, theme));
    auto *tokens = new QStandardItem(shortTokens(row.tokens));
    tokens->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    auto *doing = new QStandardItem(row.currentAction);
    doing->setToolTip(row.currentAction);
    model_->appendRow({worker, stateItem, tokens, doing});
    if (!selected.isEmpty() && row.sessionId == selected) selectRow = model_->rowCount() - 1;
  }
  if (selectRow >= 0) {
    const QModelIndex index = model_->index(selectRow, 0);
    tree_->selectionModel()->select(index, QItemSelectionModel::ClearAndSelect
                                            | QItemSelectionModel::Rows);
    tree_->setCurrentIndex(index);
  }
  updateActions();
}

QString SwarmPanel::selectedAgentId() const
{
  const QModelIndexList rows = tree_->selectionModel()->selectedRows();
  if (rows.isEmpty()) return QString();
  QStandardItem *item = model_->item(rows.first().row(), 0);
  return item ? item->data(Qt::UserRole).toString() : QString();
}

QString SwarmPanel::selectedSessionId() const
{
  const QModelIndexList rows = tree_->selectionModel()->selectedRows();
  if (rows.isEmpty()) return QString();
  QStandardItem *item = model_->item(rows.first().row(), 0);
  return item ? item->data(Qt::UserRole + 1).toString() : QString();
}

QString SwarmPanel::selectedKind() const
{
  const QModelIndexList rows = tree_->selectionModel()->selectedRows();
  if (rows.isEmpty()) return QString();
  QStandardItem *item = model_->item(rows.first().row(), 0);
  return item ? item->data(Qt::UserRole + 4).toString() : QString();
}

void SwarmPanel::updateActions()
{
  const QModelIndexList rows = tree_->selectionModel()->selectedRows();
  QStandardItem *item = rows.isEmpty() ? nullptr : model_->item(rows.first().row(), 0);
  const bool selected = item != nullptr;
  const AgentState state = selected
      ? AgentState(item->data(Qt::UserRole + 2).toInt())
      : AgentState::Queued;
  const bool isolated = selected && item->data(Qt::UserRole + 3).toBool();
  const bool terminal = selected && agentStateIsTerminal(state);
  open_->setEnabled(selected && !selectedSessionId().isEmpty());
  cancel_->setEnabled(selected && !terminal);
  merge_->setEnabled(terminal && isolated);
  discard_->setEnabled(terminal && isolated);
  cancelAll_->setEnabled(manager_ != nullptr || taskProvider_ != nullptr);
}

} // namespace lazycoder
