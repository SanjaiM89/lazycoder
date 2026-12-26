#include "ui/sidebarmodel.h"

#include <QDate>
#include <QDateTime>
#include <QFileInfo>

#include <algorithm>
#include <climits>
#include <functional>

namespace lazycoder {

namespace {

bool isNeedsYouTask(const TaskSummary &task)
{
  return task.needsApproval || task.needsAnswer || task.failed;
}

bool matchesQuery(const TaskSummary &task, const QString &query)
{
  if (query.isEmpty()) return true;
  return task.title.toLower().contains(query)
      || task.searchText.toLower().contains(query)
      || task.preview.toLower().contains(query);
}

void sortByUpdatedDesc(QVector<TaskSummary> &tasks)
{
  std::stable_sort(tasks.begin(), tasks.end(), [](const TaskSummary &a, const TaskSummary &b) {
    if (a.updatedAt != b.updatedAt) return a.updatedAt > b.updatedAt;
    return a.id < b.id;
  });
}

int statusRank(TaskStatus status)
{
  switch (status) {
  case TaskStatus::NeedsApproval: return 5;
  case TaskStatus::NeedsAnswer: return 4;
  case TaskStatus::Failed: return 3;
  case TaskStatus::Running: return 2;
  case TaskStatus::Unread: return 1;
  case TaskStatus::None: return 0;
  }
  return 0;
}

TaskStatus worseStatus(TaskStatus a, TaskStatus b)
{
  return statusRank(a) >= statusRank(b) ? a : b;
}

} // namespace

QString sidebarGroupKeyFor(const TaskSummary &task)
{
  if (!task.teamProjectId.isEmpty()) return QStringLiteral("team:") + task.teamProjectId;
  return task.workspace;
}

TaskStatus taskStatusFor(const TaskSummary &task)
{
  if (task.needsApproval) return TaskStatus::NeedsApproval;
  if (task.needsAnswer) return TaskStatus::NeedsAnswer;
  if (task.failed) return TaskStatus::Failed;
  if (task.running) return TaskStatus::Running;
  if (task.unread) return TaskStatus::Unread;
  return TaskStatus::None;
}

QString taskStatusKey(TaskStatus status)
{
  switch (status) {
  case TaskStatus::NeedsApproval: return QStringLiteral("needs-approval");
  case TaskStatus::NeedsAnswer: return QStringLiteral("needs-answer");
  case TaskStatus::Failed: return QStringLiteral("failed");
  case TaskStatus::Running: return QStringLiteral("running");
  case TaskStatus::Unread: return QStringLiteral("unread");
  case TaskStatus::None: return QStringLiteral("none");
  }
  return QStringLiteral("none");
}

SidebarDateBucket sidebarDateBucket(qint64 updatedAt, qint64 nowMs)
{
  if (updatedAt <= 0) return SidebarDateBucket::Earlier;
  const qint64 now = nowMs > 0 ? nowMs : QDateTime::currentMSecsSinceEpoch();
  const QDate today = QDateTime::fromMSecsSinceEpoch(now).date();
  const QDate date = QDateTime::fromMSecsSinceEpoch(updatedAt).date();
  if (date == today) return SidebarDateBucket::Today;
  if (date == today.addDays(-1)) return SidebarDateBucket::Yesterday;
  return SidebarDateBucket::Earlier;
}

QString sidebarDateBucketLabel(SidebarDateBucket bucket)
{
  switch (bucket) {
  case SidebarDateBucket::Today: return QStringLiteral("Today");
  case SidebarDateBucket::Yesterday: return QStringLiteral("Yesterday");
  case SidebarDateBucket::Earlier: return QStringLiteral("Earlier");
  }
  return QStringLiteral("Earlier");
}

SidebarModelResult buildSidebarModel(const SidebarModelInput &input)
{
  SidebarModelResult result;
  const qint64 now = input.nowMs > 0 ? input.nowMs : QDateTime::currentMSecsSinceEpoch();
  const QString query = input.searchQuery.trimmed().toLower();

  // ---- Actionable sections above Pinned (hidden when empty; no duplicates)
  // An explicitly expanded project shows its own actionable/running chats
  // under the project row, so they leave the inbox sections while expanded.
  // Pinned chats and collapsed projects stay in the sections.
  const auto projectExpandedFor = [&](const TaskSummary &task) {
    return input.expandedProjects.contains(sidebarGroupKeyFor(task));
  };
  QVector<TaskSummary> needsYou;
  QVector<TaskSummary> running;
  QSet<QString> sectionIds;
  for (const TaskSummary &task : input.tasks) {
    if (!matchesQuery(task, query)) continue;
    const bool staysInSection = task.pinned || !projectExpandedFor(task);
    if (isNeedsYouTask(task)) {
      if (staysInSection) {
        needsYou.append(task);
        sectionIds.insert(task.id);
      }
    } else if (task.running) {
      if (staysInSection) {
        running.append(task);
        sectionIds.insert(task.id);
      }
    }
  }
  sortByUpdatedDesc(needsYou);
  sortByUpdatedDesc(running);
  if (!needsYou.isEmpty()) {
    SidebarSection section;
    section.key = QStringLiteral("needs-you");
    section.title = QStringLiteral("Needs you");
    for (const TaskSummary &task : needsYou) {
      SidebarChatNode node;
      node.task = task;
      section.rows.append(node);
    }
    result.sections.append(section);
  }
  if (!running.isEmpty()) {
    SidebarSection section;
    section.key = QStringLiteral("running");
    section.title = QStringLiteral("Running");
    for (const TaskSummary &task : running) {
      SidebarChatNode node;
      node.task = task;
      section.rows.append(node);
    }
    result.sections.append(section);
  }

  // ---- Pinned chats: all reachable, no silent cap. Tasks already shown in
  // Needs you / Running stay only in that section.
  QVector<TaskSummary> pinned;
  for (const TaskSummary &task : input.tasks) {
    if (!task.pinned || sectionIds.contains(task.id) || !matchesQuery(task, query)) continue;
    pinned.append(task);
  }
  sortByUpdatedDesc(pinned);
  for (const TaskSummary &task : pinned) {
    SidebarChatNode node;
    node.task = task;
    result.pinnedRows.append(node);
  }

  // ---- Projects: group by team project id (not folder) when present.
  QHash<QString, QVector<TaskSummary>> groups;
  QHash<QString, QString> groupRoots;
  QHash<QString, QString> groupTitles;
  QHash<QString, QString> groupTeamIds;
  QStringList groupOrder;
  for (const TaskSummary &task : input.tasks) {
    if (task.pinned || sectionIds.contains(task.id)) continue;
    if ((isNeedsYouTask(task) || task.running) && !projectExpandedFor(task)) continue;
    if (!matchesQuery(task, query)) continue;
    const QString key = sidebarGroupKeyFor(task);
    if (!groups.contains(key)) {
      groupOrder.append(key);
      groupRoots.insert(key, task.workspace);
    }
    groups[key].append(task);
    if (!task.projectTitle.isEmpty()) groupTitles.insert(key, task.projectTitle);
    if (!task.teamProjectId.isEmpty()) groupTeamIds.insert(key, task.teamProjectId);
  }

  // Current project always appears (even empty) so "+" can start a chat in
  // it, unless a team group already represents that folder or we're searching.
  if (query.isEmpty() && !input.workspace.isEmpty() && !groups.contains(input.workspace)) {
    bool folderCovered = false;
    for (auto it = groupRoots.constBegin(); it != groupRoots.constEnd(); ++it) {
      if (it.value() == input.workspace) {
        folderCovered = true;
        break;
      }
    }
    if (!folderCovered) {
      groups[input.workspace] = {};
      groupRoots.insert(input.workspace, input.workspace);
      groupOrder.append(input.workspace);
    }
  }

  // Stable project order: append new projects, prune vanished ones only when
  // not searching (search filters the visible subset temporarily).
  QStringList order = input.projectOrder;
  if (query.isEmpty()) {
    for (const QString &key : groupOrder) {
      if (!order.contains(key)) order.append(key);
    }
    for (int i = order.size() - 1; i >= 0; --i) {
      if (!groupOrder.contains(order.at(i))) order.removeAt(i);
    }
  }
  std::stable_sort(groupOrder.begin(), groupOrder.end(), [&order, &input](const QString &a, const QString &b) {
    const bool pinA = input.pinnedProjects.contains(a);
    const bool pinB = input.pinnedProjects.contains(b);
    if (pinA != pinB) return pinA;
    int ia = order.indexOf(a);
    int ib = order.indexOf(b);
    if (ia < 0) ia = INT_MAX;
    if (ib < 0) ib = INT_MAX;
    return ia < ib;
  });
  result.projectOrder = order;

  for (const QString &key : groupOrder) {
    SidebarProjectGroup group;
    group.key = key;
    group.root = groupRoots.value(key);
    group.teamProjectId = groupTeamIds.value(key);
    group.isTeam = !group.teamProjectId.isEmpty() || !groupTitles.value(key).isEmpty();
    group.title = groupTitles.value(key);
    if (group.title.isEmpty())
      group.title = group.root.isEmpty() ? QStringLiteral("No project")
                                         : QFileInfo(group.root).fileName();
    group.isCurrent = !group.root.isEmpty() && group.root == input.workspace;
    group.pinned = input.pinnedProjects.contains(key);

    const QVector<TaskSummary> sessions = groups.value(key);
    TaskStatus status = TaskStatus::None;
    for (const TaskSummary &task : sessions)
      status = worseStatus(status, taskStatusFor(task));
    group.status = status;

    // Each team's PM chat is the first row inside its own project.
    QVector<TaskSummary> pmTasks;
    QVector<TaskSummary> rest;
    for (const TaskSummary &task : sessions) {
      if (task.teamRoleId == QStringLiteral("pm") && pmTasks.isEmpty()) pmTasks.append(task);
      else rest.append(task);
    }

    QSet<QString> restIds;
    for (const TaskSummary &task : rest) restIds.insert(task.id);
    QHash<QString, QVector<TaskSummary>> childMap;
    QVector<TaskSummary> roots;
    for (const TaskSummary &task : rest) {
      if (!task.parentId.isEmpty() && task.parentId != task.id && restIds.contains(task.parentId))
        childMap[task.parentId].append(task);
      else
        roots.append(task);
    }
    sortByUpdatedDesc(roots);
    for (auto it = childMap.begin(); it != childMap.end(); ++it) sortByUpdatedDesc(it.value());

    for (const TaskSummary &pm : pmTasks) {
      SidebarChatNode node;
      node.task = pm;
      group.pmRows.append(node);
    }

    std::function<void(const TaskSummary &, int, const QVector<bool> &, bool,
                       QVector<SidebarChatNode> &)>
        appendTree = [&](const TaskSummary &task, int depth, const QVector<bool> &ancestors,
                         bool hasNext, QVector<SidebarChatNode> &out) {
          SidebarChatNode node;
          node.task = task;
          node.depth = depth;
          node.ancestors = ancestors;
          node.hasNextSibling = hasNext;
          const QVector<TaskSummary> kids = childMap.value(task.id);
          node.hasChildren = !kids.isEmpty();
          out.append(node);
          QVector<bool> childAncestors = ancestors;
          childAncestors.append(hasNext);
          for (int i = 0; i < kids.size(); ++i)
            appendTree(kids.at(i), depth + 1, childAncestors, i + 1 < kids.size(), out);
        };

    // Date buckets only hold top-level chats; subagent children stay nested
    // under their parent's bucket.
    QVector<QPair<SidebarDateBucket, TaskSummary>> buckets[3];
    for (const TaskSummary &root : roots) {
      const SidebarDateBucket bucket = sidebarDateBucket(root.updatedAt, now);
      const int index = bucket == SidebarDateBucket::Today ? 0
          : (bucket == SidebarDateBucket::Yesterday ? 1 : 2);
      buckets[index].append({bucket, root});
    }
    for (int bucketIndex = 0; bucketIndex < 3; ++bucketIndex) {
      if (buckets[bucketIndex].isEmpty()) continue;
      SidebarDateSection section;
      section.bucket = buckets[bucketIndex].first().first;
      section.label = sidebarDateBucketLabel(section.bucket);
      const QVector<QPair<SidebarDateBucket, TaskSummary>> &entries = buckets[bucketIndex];
      for (int i = 0; i < entries.size(); ++i)
        appendTree(entries.at(i).second, 0, {}, i + 1 < entries.size(), section.rows);
      group.dateSections.append(section);
    }

    int total = int(group.pmRows.size());
    for (const SidebarDateSection &section : group.dateSections) total += int(section.rows.size());
    group.chatCount = total;

    const bool showAll = !query.isEmpty() || input.showAll
        || input.showAllProjects.contains(key);
    const int limit = qMax(0, input.projectChatLimit);
    int remaining = showAll ? total : qMin(limit, total);
    if (remaining < group.pmRows.size()) {
      group.pmRows.resize(qMax(0, remaining));
      remaining = 0;
    } else {
      remaining -= int(group.pmRows.size());
    }
    QVector<SidebarDateSection> trimmed;
    for (SidebarDateSection section : group.dateSections) {
      if (remaining <= 0) break;
      if (section.rows.size() > remaining) {
        section.rows.resize(remaining);
        remaining = 0;
      } else {
        remaining -= int(section.rows.size());
      }
      trimmed.append(section);
    }
    group.dateSections = trimmed;
    group.visibleCount = int(group.pmRows.size());
    for (const SidebarDateSection &section : group.dateSections)
      group.visibleCount += int(section.rows.size());
    group.hiddenCount = total - group.visibleCount;
    group.expanded = !query.isEmpty() || input.expandedProjects.contains(key);

    if (group.visibleCount > 0) result.hasVisibleTasks = true;
    result.projects.append(group);
  }

  if (!result.pinnedRows.isEmpty()) result.hasVisibleTasks = true;
  for (const SidebarSection &section : result.sections) {
    if (!section.rows.isEmpty()) result.hasVisibleTasks = true;
  }
  return result;
}

} // namespace lazycoder
