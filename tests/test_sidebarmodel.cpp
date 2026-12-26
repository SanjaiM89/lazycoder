#include "ui/sidebarmodel.h"

#include <QtTest>

#include <QDate>
#include <QDateTime>
#include <QSet>

using namespace lazycoder;

namespace {

const qint64 kNow = QDateTime(QDate(2026, 12, 24), QTime(12, 0)).toMSecsSinceEpoch();

TaskSummary makeTask(const QString &id, const QString &title, const QString &workspace,
                     qint64 updatedAt)
{
  TaskSummary task;
  task.id = id;
  task.title = title;
  task.workspace = workspace;
  task.updatedAt = updatedAt;
  return task;
}

QSet<QString> allIds(const SidebarModelResult &result)
{
  QSet<QString> ids;
  for (const SidebarSection &section : result.sections)
    for (const SidebarChatNode &node : section.rows) ids.insert(node.task.id);
  for (const SidebarChatNode &node : result.pinnedRows) ids.insert(node.task.id);
  for (const SidebarProjectGroup &group : result.projects) {
    for (const SidebarChatNode &node : group.pmRows) ids.insert(node.task.id);
    for (const SidebarDateSection &section : group.dateSections)
      for (const SidebarChatNode &node : section.rows) ids.insert(node.task.id);
  }
  return ids;
}

int totalTopLevelRows(const SidebarModelResult &result)
{
  int count = 0;
  for (const SidebarSection &section : result.sections) count += int(section.rows.size());
  count += int(result.pinnedRows.size());
  for (const SidebarProjectGroup &group : result.projects) {
    count += int(group.pmRows.size());
    for (const SidebarDateSection &section : group.dateSections) count += int(section.rows.size());
  }
  return count;
}

int visibleIdsInProjects(const SidebarModelResult &result)
{
  int count = 0;
  for (const SidebarProjectGroup &group : result.projects) {
    for (const SidebarChatNode &node : group.pmRows) {
      Q_UNUSED(node);
      ++count;
    }
    for (const SidebarDateSection &section : group.dateSections) count += int(section.rows.size());
  }
  return count;
}

} // namespace

class TestSidebarModel : public QObject {
  Q_OBJECT
private slots:
  void statusClassificationAndDateBuckets()
  {
    TaskSummary task = makeTask(QStringLiteral("a"), QStringLiteral("A"), QStringLiteral("/p"),
                                kNow);
    QCOMPARE(taskStatusFor(task), TaskStatus::None);
    task.unread = true;
    QCOMPARE(taskStatusFor(task), TaskStatus::Unread);
    task.running = true;
    QCOMPARE(taskStatusFor(task), TaskStatus::Running);
    task.failed = true;
    QCOMPARE(taskStatusFor(task), TaskStatus::Failed);
    task.needsAnswer = true;
    QCOMPARE(taskStatusFor(task), TaskStatus::NeedsAnswer);
    task.needsApproval = true;
    QCOMPARE(taskStatusFor(task), TaskStatus::NeedsApproval);

    const qint64 today = kNow - 60 * 1000LL;
    const qint64 yesterday = kNow - 24 * 60 * 60 * 1000LL;
    const qint64 earlier = kNow - 3 * 24 * 60 * 60 * 1000LL;
    QCOMPARE(sidebarDateBucket(today, kNow), SidebarDateBucket::Today);
    QCOMPARE(sidebarDateBucket(yesterday, kNow), SidebarDateBucket::Yesterday);
    QCOMPARE(sidebarDateBucket(earlier, kNow), SidebarDateBucket::Earlier);
  }

  void sectionsPinnedAndNoDuplicates()
  {
    TaskSummary running = makeTask(QStringLiteral("run"), QStringLiteral("Running"),
                                   QStringLiteral("/p1"), kNow - 1000);
    running.running = true;
    TaskSummary approval = makeTask(QStringLiteral("approval"), QStringLiteral("Approval"),
                                    QStringLiteral("/p1"), kNow - 2000);
    approval.needsApproval = true;
    approval.pinned = true;
    TaskSummary failed = makeTask(QStringLiteral("failed"), QStringLiteral("Failed"),
                                  QStringLiteral("/p1"), kNow - 3000);
    failed.failed = true;
    TaskSummary pinned = makeTask(QStringLiteral("pinned"), QStringLiteral("Pinned"),
                                  QStringLiteral("/p1"), kNow - 4000);
    pinned.pinned = true;
    TaskSummary plain = makeTask(QStringLiteral("plain"), QStringLiteral("Plain"),
                                 QStringLiteral("/p1"), kNow - 5000);

    SidebarModelInput input;
    input.tasks = {running, approval, failed, pinned, plain};
    input.workspace = QStringLiteral("/p1");
    input.expandedProjects.insert(QStringLiteral("/p1"));
    input.nowMs = kNow;
    const SidebarModelResult result = buildSidebarModel(input);

    // Expanded project: its actionable/running chats show under the project
    // instead of the sections. The pinned actionable chat still alerts in
    // Needs you (pinned chats never nest under projects).
    QCOMPARE(result.sections.size(), 1);
    QCOMPARE(result.sections.at(0).key, QStringLiteral("needs-you"));
    QCOMPARE(result.sections.at(0).title, QStringLiteral("Needs you"));
    QCOMPARE(result.sections.at(0).rows.size(), 1);
    QCOMPARE(result.sections.at(0).rows.first().task.id, QStringLiteral("approval"));

    // Pinned section holds only the explicitly pinned non-actionable chat.
    QCOMPARE(result.pinnedRows.size(), 1);
    QCOMPARE(result.pinnedRows.first().task.id, QStringLiteral("pinned"));
    QCOMPARE(result.projects.size(), 1);
    const SidebarProjectGroup &group = result.projects.first();
    QCOMPARE(group.dateSections.size(), 1);
    QCOMPARE(group.dateSections.first().rows.size(), 3);
    QCOMPARE(group.dateSections.first().rows.at(0).task.id, QStringLiteral("run"));
    QCOMPARE(group.dateSections.first().rows.at(1).task.id, QStringLiteral("failed"));
    QCOMPARE(group.dateSections.first().rows.at(2).task.id, QStringLiteral("plain"));

    // No id appears twice across sections, pinned and projects.
    QSet<QString> ids = allIds(result);
    QCOMPARE(totalTopLevelRows(result), 5);
    QCOMPARE(ids.size(), 5);

    // Collapsed project keeps its actionable/running chats in the sections.
    input.expandedProjects.clear();
    const SidebarModelResult collapsed = buildSidebarModel(input);
    QCOMPARE(collapsed.sections.size(), 2);
    QCOMPARE(collapsed.sections.at(0).key, QStringLiteral("needs-you"));
    QCOMPARE(collapsed.sections.at(0).rows.size(), 2);
    QCOMPARE(collapsed.sections.at(1).key, QStringLiteral("running"));
    QCOMPARE(collapsed.sections.at(1).rows.size(), 1);
    QCOMPARE(collapsed.projects.size(), 1);
    QCOMPARE(collapsed.projects.first().dateSections.size(), 1);
    QCOMPARE(collapsed.projects.first().dateSections.first().rows.size(), 1);
    QCOMPARE(collapsed.projects.first().dateSections.first().rows.first().task.id,
             QStringLiteral("plain"));
    ids = allIds(collapsed);
    QCOMPARE(totalTopLevelRows(collapsed), 5);
    QCOMPARE(ids.size(), 5);
  }

  void pinnedChatsAreNotSilentlyCapped()
  {
    QVector<TaskSummary> tasks;
    for (int i = 0; i < 9; ++i) {
      TaskSummary task = makeTask(QStringLiteral("p%1").arg(i), QStringLiteral("Pinned %1").arg(i),
                                  QStringLiteral("/p"), kNow - i * 1000);
      task.pinned = true;
      tasks.append(task);
    }
    SidebarModelInput input;
    input.tasks = tasks;
    input.nowMs = kNow;
    const SidebarModelResult result = buildSidebarModel(input);
    QCOMPARE(result.pinnedRows.size(), 9);
  }

  void teamProjectsGroupByIdPmFirstAndBucketsLimit()
  {
    const QString folder = QStringLiteral("/shared/team-folder");
    TaskSummary alphaPm = makeTask(QStringLiteral("a-pm"), QStringLiteral("Alpha PM"), folder,
                                   kNow - 10 * 24 * 60 * 60 * 1000LL);
    alphaPm.teamProjectId = QStringLiteral("team-a");
    alphaPm.teamRoleId = QStringLiteral("pm");
    alphaPm.projectTitle = QStringLiteral("Alpha Team");
    TaskSummary alphaJunior = makeTask(QStringLiteral("a-j"), QStringLiteral("Alpha Junior"), folder,
                                       kNow - 1000);
    alphaJunior.teamProjectId = QStringLiteral("team-a");
    alphaJunior.teamRoleId = QStringLiteral("junior-a");
    alphaJunior.projectTitle = QStringLiteral("Alpha Team");
    TaskSummary alphaYesterday = makeTask(QStringLiteral("a-y"), QStringLiteral("Alpha Yesterday"),
                                          folder, kNow - 24 * 60 * 60 * 1000LL);
    alphaYesterday.teamProjectId = QStringLiteral("team-a");
    alphaYesterday.teamRoleId = QStringLiteral("junior-a");
    alphaYesterday.projectTitle = QStringLiteral("Alpha Team");
    TaskSummary alphaEarlier = makeTask(QStringLiteral("a-e"), QStringLiteral("Alpha Earlier"), folder,
                                        kNow - 4 * 24 * 60 * 60 * 1000LL);
    alphaEarlier.teamProjectId = QStringLiteral("team-a");
    alphaEarlier.teamRoleId = QStringLiteral("junior-a");
    alphaEarlier.projectTitle = QStringLiteral("Alpha Team");

    // Two more today chats push Alpha past the 5-row limit.
    TaskSummary alphaToday2 = makeTask(QStringLiteral("a-t2"), QStringLiteral("Alpha Today 2"), folder,
                                       kNow - 2000);
    alphaToday2.teamProjectId = QStringLiteral("team-a");
    alphaToday2.teamRoleId = QStringLiteral("junior-a");
    alphaToday2.projectTitle = QStringLiteral("Alpha Team");
    TaskSummary alphaToday3 = makeTask(QStringLiteral("a-t3"), QStringLiteral("Alpha Today 3"), folder,
                                       kNow - 3000);
    alphaToday3.teamProjectId = QStringLiteral("team-a");
    alphaToday3.teamRoleId = QStringLiteral("junior-a");
    alphaToday3.projectTitle = QStringLiteral("Alpha Team");

    TaskSummary betaPm = makeTask(QStringLiteral("b-pm"), QStringLiteral("Beta PM"), folder,
                                  kNow - 500);
    betaPm.teamProjectId = QStringLiteral("team-b");
    betaPm.teamRoleId = QStringLiteral("pm");
    betaPm.projectTitle = QStringLiteral("Beta Team");

    SidebarModelInput input;
    input.tasks = {alphaJunior, alphaPm, alphaYesterday, alphaEarlier, alphaToday2, alphaToday3,
                   betaPm};
    input.workspace = folder;
    input.expandedProjects.insert(QStringLiteral("team:team-a"));
    input.expandedProjects.insert(QStringLiteral("team:team-b"));
    input.nowMs = kNow;

    SidebarModelResult result = buildSidebarModel(input);
    // Same folder, but two separate groups keyed by team project id.
    QCOMPARE(result.projects.size(), 2);
    QHash<QString, SidebarProjectGroup> byKey;
    for (const SidebarProjectGroup &group : result.projects) byKey.insert(group.key, group);
    QVERIFY(byKey.contains(QStringLiteral("team:team-a")));
    QVERIFY(byKey.contains(QStringLiteral("team:team-b")));
    QVERIFY(!byKey.contains(folder)); // folder covered by team groups

    const SidebarProjectGroup &alpha = byKey.value(QStringLiteral("team:team-a"));
    QVERIFY(alpha.isTeam);
    QCOMPARE(alpha.title, QStringLiteral("Alpha Team"));
    QCOMPARE(alpha.root, folder);
    QCOMPARE(alpha.teamProjectId, QStringLiteral("team-a"));
    QCOMPARE(alpha.pmRows.size(), 1);
    QCOMPARE(alpha.pmRows.first().task.id, QStringLiteral("a-pm"));
    QCOMPARE(alpha.chatCount, 6);
    QCOMPARE(alpha.visibleCount, 5); // PM + 4 today rows (newest first)
    QCOMPARE(alpha.hiddenCount, 1);
    // Date sections in Today / Yesterday / Earlier order (Earlier is hidden
    // behind Show more at the 5-row limit; Today and Yesterday remain).
    QVERIFY(!alpha.dateSections.isEmpty());
    QCOMPARE(alpha.dateSections.first().label, QStringLiteral("Today"));

    input.showAllProjects.insert(QStringLiteral("team:team-a"));
    result = buildSidebarModel(input);
    byKey.clear();
    for (const SidebarProjectGroup &group : result.projects) byKey.insert(group.key, group);
    const SidebarProjectGroup &expandedAlpha = byKey.value(QStringLiteral("team:team-a"));
    QCOMPARE(expandedAlpha.hiddenCount, 0);
    QCOMPARE(expandedAlpha.visibleCount, 6);
    QCOMPARE(expandedAlpha.dateSections.size(), 3);
    QCOMPARE(expandedAlpha.dateSections.at(0).label, QStringLiteral("Today"));
    QCOMPARE(expandedAlpha.dateSections.at(1).label, QStringLiteral("Yesterday"));
    QCOMPARE(expandedAlpha.dateSections.at(2).label, QStringLiteral("Earlier"));
  }

  void projectOrderPinsFirstAndCurrentEmptyGroup()
  {
    TaskSummary p1 = makeTask(QStringLiteral("1"), QStringLiteral("One"), QStringLiteral("/p1"), kNow);
    TaskSummary p2 = makeTask(QStringLiteral("2"), QStringLiteral("Two"), QStringLiteral("/p2"), kNow);
    TaskSummary p3 = makeTask(QStringLiteral("3"), QStringLiteral("Three"), QStringLiteral("/p3"), kNow);
    SidebarModelInput input;
    input.tasks = {p1, p2, p3};
    input.workspace = QStringLiteral("/p2");
    input.projectOrder = {QStringLiteral("/p2"), QStringLiteral("/p1"), QStringLiteral("/p3")};
    input.pinnedProjects = {QStringLiteral("/p3"), QStringLiteral("/p2")};
    input.nowMs = kNow;
    const SidebarModelResult result = buildSidebarModel(input);
    QCOMPARE(result.projects.size(), 3);
    QCOMPARE(result.projects.at(0).key, QStringLiteral("/p2")); // pinned, earlier in order
    QCOMPARE(result.projects.at(1).key, QStringLiteral("/p3")); // pinned, later in order
    QCOMPARE(result.projects.at(2).key, QStringLiteral("/p1"));
    QVERIFY(result.projects.at(0).isCurrent);
    QVERIFY(result.projects.at(0).pinned);

    // Current project with no chats still appears so "+" can create one.
    SidebarModelInput emptyInput;
    emptyInput.workspace = QStringLiteral("/empty");
    emptyInput.nowMs = kNow;
    const SidebarModelResult emptyResult = buildSidebarModel(emptyInput);
    QCOMPARE(emptyResult.projects.size(), 1);
    QCOMPARE(emptyResult.projects.first().key, QStringLiteral("/empty"));
    QVERIFY(emptyResult.projects.first().isCurrent);
    QCOMPARE(emptyResult.projects.first().chatCount, 0);
    QVERIFY(!emptyInput.projectOrder.contains(QStringLiteral("/empty"))); // input untouched
    QCOMPARE(emptyResult.projectOrder.last(), QStringLiteral("/empty"));
  }

  void searchFiltersTasksAndForcesExpansion()
  {
    TaskSummary alpha = makeTask(QStringLiteral("a"), QStringLiteral("Alpha task"),
                                 QStringLiteral("/p1"), kNow);
    alpha.searchText = QStringLiteral("alpha task\nneedle in transcript");
    TaskSummary beta = makeTask(QStringLiteral("b"), QStringLiteral("Beta task"),
                                QStringLiteral("/p2"), kNow);
    beta.searchText = QStringLiteral("beta task");
    TaskSummary pinned = makeTask(QStringLiteral("c"), QStringLiteral("Pinned needle"),
                                  QStringLiteral("/p3"), kNow);
    pinned.pinned = true;
    TaskSummary running = makeTask(QStringLiteral("d"), QStringLiteral("Running needle"),
                                   QStringLiteral("/p4"), kNow);
    running.running = true;

    SidebarModelInput input;
    input.tasks = {alpha, beta, pinned, running};
    input.workspace = QStringLiteral("/p1");
    input.searchQuery = QStringLiteral("needle");
    input.nowMs = kNow;
    const SidebarModelResult result = buildSidebarModel(input);
    QCOMPARE(result.projects.size(), 1);
    QCOMPARE(result.projects.first().key, QStringLiteral("/p1"));
    QVERIFY(result.projects.first().expanded);
    QCOMPARE(result.projects.first().dateSections.first().rows.first().task.id, QStringLiteral("a"));
    QCOMPARE(result.pinnedRows.size(), 1);
    QCOMPARE(result.pinnedRows.first().task.id, QStringLiteral("c"));
    QCOMPARE(result.sections.size(), 1);
    QCOMPARE(result.sections.first().rows.first().task.id, QStringLiteral("d"));
    QVERIFY(result.hasVisibleTasks);

    input.searchQuery = QStringLiteral("zzz-no-match");
    const SidebarModelResult none = buildSidebarModel(input);
    QVERIFY(none.projects.isEmpty());
    QVERIFY(none.pinnedRows.isEmpty());
    QVERIFY(none.sections.isEmpty());
    QVERIFY(!none.hasVisibleTasks);
  }

  void subagentChildrenNestOnlyUnderRealParent()
  {
    TaskSummary root = makeTask(QStringLiteral("root"), QStringLiteral("Root"),
                                QStringLiteral("/p"), kNow - 1000);
    TaskSummary child1 = makeTask(QStringLiteral("c1"), QStringLiteral("Child 1"),
                                  QStringLiteral("/p"), kNow - 3000);
    child1.parentId = QStringLiteral("root");
    TaskSummary child2 = makeTask(QStringLiteral("c2"), QStringLiteral("Child 2"),
                                  QStringLiteral("/p"), kNow - 2000);
    child2.parentId = QStringLiteral("root");
    TaskSummary ordinary = makeTask(QStringLiteral("o"), QStringLiteral("Ordinary"),
                                    QStringLiteral("/p"), kNow - 500);
    SidebarModelInput input;
    input.tasks = {root, child1, child2, ordinary};
    input.workspace = QStringLiteral("/p");
    input.expandedProjects.insert(QStringLiteral("/p"));
    input.nowMs = kNow;
    const SidebarModelResult result = buildSidebarModel(input);
    QCOMPARE(result.projects.size(), 1);
    const SidebarDateSection &today = result.projects.first().dateSections.first();
    QVector<SidebarChatNode> flat;
    for (const SidebarChatNode &node : today.rows) flat.append(node);
    QCOMPARE(flat.size(), 4);
    // Ordinary root is newest; children still follow their parent (root).
    QHash<QString, int> indexById;
    for (int i = 0; i < flat.size(); ++i) indexById.insert(flat.at(i).task.id, i);
    QCOMPARE(flat.at(indexById.value(QStringLiteral("o"))).depth, 0);
    QCOMPARE(flat.at(indexById.value(QStringLiteral("root"))).depth, 0);
    QVERIFY(flat.at(indexById.value(QStringLiteral("root"))).hasChildren);
    QVERIFY(indexById.value(QStringLiteral("root")) < indexById.value(QStringLiteral("c1")));
    QCOMPARE(flat.at(indexById.value(QStringLiteral("c1"))).depth, 1);
    QCOMPARE(flat.at(indexById.value(QStringLiteral("c2"))).depth, 1);
    QVERIFY(!flat.at(indexById.value(QStringLiteral("o"))).hasChildren);
  }
};

QTEST_MAIN(TestSidebarModel)
#include "test_sidebarmodel.moc"
