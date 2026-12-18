#include "agent/swarm.h"
#include "core/conversationstore.h"
#include "core/settings.h"
#include "ui/swarmpanel.h"

#include <QDir>
#include <QFile>
#include <QLabel>
#include <QProgressBar>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QTreeView>

using namespace lazycoder;

namespace {

void writeProbeRole(const QString &workspace)
{
  const QString directory = QDir(workspace).filePath(QStringLiteral(".lazycoder/agents"));
  QDir().mkpath(directory);
  QFile role(QDir(directory).filePath(QStringLiteral("probe.md")));
  role.open(QIODevice::WriteOnly);
  role.write("---\nname: probe\ndescription: panel probe\ntools: [read_file]\n"
             "max_turns: 3\n---\nReturn a line.\n");
}

struct PanelRunner {
  QStringList cancelled;
  SwarmRunner runner()
  {
    SwarmRunner out;
    out.start = [](const SwarmTurnSpec &) { return true; };
    out.cancel = [this](const QString &requestId) { cancelled.append(requestId); };
    return out;
  }
};

} // namespace

class TestSwarmPanel : public QObject {
  Q_OBJECT
private slots:
  void panelTracksSixteenWorkersAndCoalescesUpdates()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    writeProbeRole(dir.path());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.swarmEnabled = true;
    settings.swarmMaxConcurrent = 16;
    settings.swarmMaxTotalAgents = 20;
    settings.swarmTokenBudget = 400000;
    Session &parent = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent"));
    const QString parentId = parent.id;

    SwarmManager manager(&store, &settings);
    SwarmPanel panel;
    panel.setManager(&manager);
    panel.setSwarmId(SwarmManager::swarmIdFor(&store, parentId));
    panel.resize(360, 640);
    panel.show();

    PanelRunner runner;
    QStringList ids;
    for (int i = 0; i < 16; ++i) {
      SpawnRequest request;
      request.role = QStringLiteral("probe");
      request.label = QStringLiteral("worker %1").arg(i);
      request.taskPrompt = QStringLiteral("unique task %1").arg(i);
      SpawnContext context;
      context.parentSessionId = parentId;
      context.workspace = dir.path();
      context.callerCanSpawn = true;
      const SpawnReply reply = manager.spawn(request, context, runner.runner());
      QVERIFY2(reply.ok(), qPrintable(reply.error));
      ids.append(reply.agentId);
    }

    auto *tree = panel.findChild<QTreeView *>(QStringLiteral("swarmTree"));
    auto *budget = panel.findChild<QProgressBar *>(QStringLiteral("swarmBudget"));
    auto *budgetLabel = panel.findChild<QLabel *>(QStringLiteral("swarmBudgetLabel"));
    QVERIFY(tree);
    QVERIFY(budget);
    QVERIFY(budgetLabel);
    QTRY_COMPARE_WITH_TIMEOUT(tree->model()->rowCount(), 16, 4000);

    // A burst of streaming usage from every worker must stay responsive and
    // collapse into periodic model refreshes, not one repaint per token.
    bool ticked = false;
    QTimer::singleShot(20, &panel, [&ticked] { ticked = true; });
    for (const QString &id : ids) {
      for (int i = 0; i < 20; ++i) {
        manager.noteUsage(id, QJsonObject{{QStringLiteral("input_tokens"), 100}});
      }
    }
    QTRY_VERIFY_WITH_TIMEOUT(ticked, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(budget->value() > 0, 3000);
    manager.noteUsage(ids.first(), QJsonObject{{QStringLiteral("input_tokens"), 1},
                                               {QStringLiteral("cost_usd"), 0.25}});
    QTRY_VERIFY_WITH_TIMEOUT(budgetLabel->text().contains(QStringLiteral("$0.2500")), 3000);
    QCOMPARE(tree->model()->rowCount(), 16);

    manager.cancelAll();
    QTRY_VERIFY_WITH_TIMEOUT(
        [&] {
          for (int row = 0; row < tree->model()->rowCount(); ++row) {
            if (!tree->model()->index(row, 1).data().toString().contains(
                    QStringLiteral("cancelled"))) {
              return false;
            }
          }
          return true;
        }(),
        4000);
    QCOMPARE(runner.cancelled.size(), 16);
  }
};

QTEST_MAIN(TestSwarmPanel)
#include "test_swarmpanel.moc"
