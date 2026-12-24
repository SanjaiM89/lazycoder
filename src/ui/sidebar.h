// Left navigation: floating dock + 280px sidebar with three views - tasks,
// project files and automations - plus the usage card and profile row.
#pragma once

#include "core/conversationstore.h"

#include <QSet>
#include <QVector>
#include <QWidget>
#include "filetree.h"

class QTreeWidget;
class QTreeWidgetItem;

class QLabel;
class QLineEdit;
class QPixmap;
class QTimer;

namespace lazycoder {

struct TaskSummary {
  QString id;
  QString title;
  QString mode;
  QString workspace;
  qint64 updatedAt = 0;
  bool pinned = false;
  bool running = false;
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

struct AutomationSummary {
  QString id;
  QString title;
  QString schedule;
  bool enabled = true;
  qint64 lastRun = 0;
};

class Dock : public QWidget {
  Q_OBJECT
public:
  explicit Dock(QWidget *parent = nullptr);
  QWidget *avatarWidget() const;
  void setActiveView(const QString &view);
  void setProfileName(const QString &name);
  void setProfilePhoto(const QPixmap &pixmap);

signals:
  void homeRequested();
  void tasksRequested();
  void filesRequested();
  void automationsRequested();
  void paletteRequested();
  void profileRequested();
  void viewChanged(const QString &view);

protected:
  void paintEvent(QPaintEvent *event) override;

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  QVector<class IconButton *> items_;
  QString active_;
  class Avatar *avatar_ = nullptr;
};

class Sidebar : public QWidget {
  Q_OBJECT
public:
  explicit Sidebar(QWidget *parent = nullptr);
  ~Sidebar() override;

  void setWorkspace(const QString &path);
  void setActiveFile(const QString &relativePath);
  void setChangedFiles(const QStringList &relativePaths);
  QWidget *workspaceRowWidget() const { return workspaceRow_; }
  QWidget *profileRowWidget() const { return profileRow_; }
  void setTasks(const QVector<TaskSummary> &tasks);
  void setActiveTask(const QString &id);
  void setAutomations(const QVector<AutomationSummary> &automations);
  void setProfile(const QString &name, const QString &plan, const QString &color);
  void setProfilePhoto(const QPixmap &pixmap);
  void setView(const QString &view);
  QString view() const { return view_; }
  void setTeamModeActive(bool active);
  void setCollapsed(bool collapsed);
  bool isCollapsed() const { return collapsed_; }
  void setWidth(int width);
  void refreshFiles();
  void saveProjectOrder() const;
  bool isProjectPinned(const QString &projectKey) const;
  void setProjectPinned(const QString &projectKey, bool pinned);

signals:
  void newTaskRequested();
  void teamRequested();
  void automationsRequested();
  void searchRequested();
  void projectSwitchRequested();
  void projectAddRequested();
  // Emitted when the inline chat search gains or loses text, so the owner
  // only builds message-text haystacks while a search is actually active.
  void taskSearchActiveChanged(bool active);
  void taskActivated(const QString &id);
  void taskMenuRequested(const QString &id, const QPoint &globalPosition);
  void projectNewRequested(const QString &root);
  void projectMenuRequested(const QString &root, const QPoint &globalPosition);
  void projectSelected(const QString &root);
  // A Team Mode workspace folder was clicked: owner opens that team's board.
  void teamProjectClicked(const QString &root);
  void taskAction(const QString &id, const QString &action);
  void automationNewRequested();
  void automationRunRequested(const QString &id);
  void automationToggleRequested(const QString &id);
  void automationDeleteRequested(const QString &id);
  void automationEditRequested(const QString &id);
  void fileOpenRequested(const QString &relativePath);
  void fileOpenFolderRequested(const QString &relativePath);
  void fileActionRequested(const QString &action, const QString &relativePath, bool isDirectory);
  void profileRequested();
  void collapseRequested();
  void viewChanged(const QString &view);
  void widthChanged(int width);

protected:
  void paintEvent(QPaintEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;

private:
  void rebuildTasks();
  void rebuildAutomations();
  void populateFiles(const QString &relative, FileTree *tree, FileTreeRow *row);
  void activateView(const QString &view);
  void filterFiles(const QString &query);
  QString taskQuery() const;

  QWidget *tasksPanel_ = nullptr;
  QWidget *filesPanel_ = nullptr;
  QWidget *automationsPanel_ = nullptr;
  lazycoder::FileTree *fileTree_ = nullptr;
  QLineEdit *taskSearch_ = nullptr;
  QLineEdit *fileSearch_ = nullptr;
  QLabel *tasksNoResults_ = nullptr;
  QTimer *fileSearchTimer_ = nullptr;
  bool fileSearchActive_ = false;
  QSet<QString> changedFiles_;
  QWidget *pinnedHead_ = nullptr;
  QLabel *filesTitle_ = nullptr;
  QWidget *filesEmpty_ = nullptr;
  bool showAllTasks_ = false;
  QSet<QString> expandedProjects_;
  QStringList projectOrder_;
  QStringList pinnedProjects_;
  void savePinnedProjects() const;
  QWidget *dropIndicator_ = nullptr;
  QString draggingProject_;
  int dropInsertIndex_ = -1;
  QWidget *tasksEmpty_ = nullptr;
  QWidget *taskHost_ = nullptr;
  QWidget *workspaceRow_ = nullptr;
  QWidget *profileRow_ = nullptr;
  QWidget *automationList_ = nullptr;
  QWidget *automationsEmpty_ = nullptr;
  QWidget *teamMode_ = nullptr;
  QVector<TaskSummary> tasks_;
  QVector<AutomationSummary> automations_;
  QString activeTask_;
  QString workspace_;
  QString view_ = QStringLiteral("tasks");
  bool collapsed_ = false;
  int targetWidth_ = 280;
  bool resizing_ = false;
  qreal resizeStartX_ = 0;
  int resizeStartWidth_ = 0;
};

} // namespace lazycoder
