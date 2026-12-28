// Left navigation, laid out like ZCode's project sidebar: primary navigation
// (New task / Automations / Team Mode), then the task list (Needs you, Running,
// Pinned, Projects and Tasks sections), then the account footer. The project
// files and automations views replace the task list in place. Default 264px.
#pragma once

#include "ui/sidebarmodel.h"

#include <QHash>
#include <QPointer>
#include <QSet>
#include <QVector>
#include <QWidget>
#include "filetree.h"

class QVBoxLayout;
class QTreeWidget;
class QTreeWidgetItem;

class QLabel;
class QLineEdit;
class QPixmap;
class QTimer;

namespace lazycoder {

struct AutomationSummary {
  QString id;
  QString title;
  QString schedule;
  bool enabled = true;
  qint64 lastRun = 0;
};

class Sidebar : public QWidget {
  Q_OBJECT
public:
  explicit Sidebar(QWidget *parent = nullptr);
  ~Sidebar() override;

  void setWorkspace(const QString &path);
  void setActiveFile(const QString &relativePath);
  void setChangedFiles(const QStringList &relativePaths);
  QWidget *profileRowWidget() const { return profileRow_; }
  void setTasks(const QVector<TaskSummary> &tasks);
  void setActiveTask(const QString &id);
  void setAutomations(const QVector<AutomationSummary> &automations);
  void setInboxCount(int count);
  void setProfile(const QString &name, const QString &plan, const QString &color);
  void setProfilePhoto(const QPixmap &pixmap);
  void setView(const QString &view);
  void activateView(const QString &view);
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
  void inboxRequested();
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
  void taskRenamed(const QString &id, const QString &title);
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
  // Settings gear in the account footer.
  void settingsRequested();
  void collapseRequested();
  void viewChanged(const QString &view);
  void widthChanged(int width);

protected:
  void paintEvent(QPaintEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;

private:
  void rebuildTasks();
  void rebuildAutomations();
  bool isProjectExpanded(const QString &key) const;
  void setProjectExpanded(const QString &key, bool expanded);
  void ensureDefaultExpansion(const QString &key);
  void saveProjectExpansion() const;
  void populateFiles(const QString &relative, FileTree *tree, FileTreeRow *row);
  void filterFiles(const QString &query);
  QString taskQuery() const;

  // Inline chat search field, revealed by the Task list header's search button.
  void revealTaskSearch(bool show);
  // Wallpaper theme: floating glass card. Charcoal themes: flush panel with a
  // hairline on its right (ZCode), so content starts at the widget edge.
  void applyFrame();
  void paintFrame(QPainter &painter) const;
  void showListOptions(const QPoint &globalPosition);
  void setAllProjectsExpanded(bool expanded);
  QVBoxLayout *outerLayout_ = nullptr;
  QWidget *listHead_ = nullptr;
  QWidget *searchRow_ = nullptr;
  bool searchOpen_ = false;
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
  // Sections of the task list: 28px header over inset rows.
  QWidget *pinnedHead_ = nullptr;
  QWidget *pinnedHost_ = nullptr;
  QWidget *needsYouHead_ = nullptr;
  QWidget *needsYouHost_ = nullptr;
  QWidget *runningHead_ = nullptr;
  QWidget *runningHost_ = nullptr;
  QWidget *projectsHead_ = nullptr;
  QWidget *projectsSection_ = nullptr;
  QWidget *tasksHead_ = nullptr;
  QWidget *tasksSection_ = nullptr;
  QWidget *looseHost_ = nullptr; // chats without a project ("Tasks" section)
  QLabel *noLooseLabel_ = nullptr;
  QLabel *filesTitle_ = nullptr;
  QWidget *filesEmpty_ = nullptr;
  bool showAllTasks_ = false;
  // Project groups and their overall expansion state after the last rebuild.
  QStringList projectGroupKeys_;
  bool anyProjectExpanded_ = false;
  QHash<QString, bool> projectExpansion_;
  QSet<QString> showAllProjects_;
  QStringList projectOrder_;
  QStringList pinnedProjects_;
  void savePinnedProjects() const;
  QWidget *dropIndicator_ = nullptr;
  QString draggingProject_;
  int dropInsertIndex_ = -1;
  QWidget *tasksEmpty_ = nullptr;
  QWidget *taskHost_ = nullptr; // project rows (Projects section)
  QWidget *profileRow_ = nullptr;
  QWidget *automationList_ = nullptr;
  QWidget *automationsEmpty_ = nullptr;
  QWidget *teamMode_ = nullptr;
  QWidget *automationsNav_ = nullptr;
  QWidget *inboxNav_ = nullptr;
  int inboxCount_ = 0;
  QVector<TaskSummary> tasks_;
  QVector<AutomationSummary> automations_;
  QString activeTask_;
  QString workspace_;
  QString view_ = QStringLiteral("tasks");
  bool collapsed_ = false;
  int targetWidth_ = 264;
  QWidget *slideHost_ = nullptr;
  QPixmap slideSnapshot_;
  QHash<quint64, QPixmap> snapshotCache_;
  QList<quint64> snapshotCacheOrder_;
  QPointer<QWidget> slideGhost_;
  bool slideAnimating_ = false;
  class QVariantAnimation *collapseAnim_ = nullptr;
  bool resizing_ = false;
  qreal resizeStartX_ = 0;
  int resizeStartWidth_ = 0;
};

} // namespace lazycoder
