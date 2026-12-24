// Widget-free sidebar grouping and ordering model (Phase 4).
// Keeps all chat/project section, date-bucket, search and pin ordering logic
// testable without constructing any widget.
#pragma once

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

namespace lazycoder {

struct TaskSummary {
  QString id;
  QString title;
  QString mode;
  QString workspace;
  qint64 updatedAt = 0;
  bool pinned = false;
  bool running = false;
  bool needsApproval = false;
  bool needsAnswer = false;
  bool failed = false;
  bool unread = false;
  // Latest assistant reply snippet shown dimly on hover/selection.
  QString preview;
  QString parentId; // subagent parent task, empty for roots (sidebar tree nesting)
  // Lower-cased haystack for the sidebar chat search: title plus recent
  // message text, built by the owner (empty means title-only matches).
  QString searchText;
  // Display title for the workspace group this task belongs to (team
  // workspaces carry the name given at creation, not the folder basename).
  QString projectTitle;
  // Team projects group by project id (not folder: two teams can share a
  // folder); teamRoleId == "pm" drives the PM badge and first-row order.
  QString teamProjectId;
  QString teamRoleId;
};

enum class TaskStatus {
  None,
  Running,
  NeedsApproval,
  NeedsAnswer,
  Failed,
  Unread,
};

TaskStatus taskStatusFor(const TaskSummary &task);
QString taskStatusKey(TaskStatus status);

enum class SidebarDateBucket { Today, Yesterday, Earlier };
SidebarDateBucket sidebarDateBucket(qint64 updatedAt, qint64 nowMs);
QString sidebarDateBucketLabel(SidebarDateBucket bucket);

struct SidebarChatNode {
  TaskSummary task;
  int depth = 0;
  QVector<bool> ancestors;
  bool hasNextSibling = false;
  bool hasChildren = false;
};

struct SidebarDateSection {
  SidebarDateBucket bucket = SidebarDateBucket::Earlier;
  QString label;
  QVector<SidebarChatNode> rows;
};

struct SidebarSection {
  QString key;
  QString title;
  QVector<SidebarChatNode> rows;
};

struct SidebarProjectGroup {
  QString key; // folder path or "team:<id>"
  QString root; // folder path
  QString teamProjectId;
  QString title;
  bool isTeam = false;
  bool isCurrent = false;
  bool pinned = false;
  int chatCount = 0;   // all chats in the group before the 5-row limit
  int visibleCount = 0; // rows actually emitted (pm + date sections)
  int hiddenCount = 0;  // rows hidden behind Show more
  bool expanded = false;
  TaskStatus status = TaskStatus::None;
  QVector<SidebarChatNode> pmRows; // team PM chat, always first in project
  QVector<SidebarDateSection> dateSections; // Today / Yesterday / Earlier
};

struct SidebarModelInput {
  QVector<TaskSummary> tasks;
  QString workspace;
  QString searchQuery;
  QStringList projectOrder;
  QStringList pinnedProjects;
  QSet<QString> expandedProjects;
  QSet<QString> showAllProjects; // groups where "Show more" was clicked
  bool showAll = false;          // legacy global All toggle
  qint64 nowMs = 0;
  int projectChatLimit = 5;
};

struct SidebarModelResult {
  QVector<SidebarSection> sections; // Needs you, Running (only non-empty)
  QVector<SidebarChatNode> pinnedRows;
  QVector<SidebarProjectGroup> projects;
  QStringList projectOrder;
  bool hasVisibleTasks = false;
};

// Group key for a task: team project id when present, otherwise workspace.
QString sidebarGroupKeyFor(const TaskSummary &task);

SidebarModelResult buildSidebarModel(const SidebarModelInput &input);

} // namespace lazycoder
