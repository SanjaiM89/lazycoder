// Right context panel: tabbed workspace for files (syntax-highlighted
// editor), change diffs (old/new line table) and the project environment /
// live Docker view. Tab semantics mirror the Electron EditorPanel
// (editor.js): dirty dots, discard confirmation, split = working diff.
#pragma once

#include "core/conversationstore.h"
#include "platform/docker.h"

#include <QHash>
#include <QWidget>

class QLabel;
class QPlainTextEdit;
template <typename T> class QFutureWatcher;
class QHBoxLayout;
class QVBoxLayout;

namespace lazycoder { class CodeEditor; class IconButton; class ReviewPanel; }

namespace lazycoder {

struct EnvironmentData {
  QString workspace;
  QVector<Change> changes;
  QStringList recentFiles;
};

class ContextPanel : public QWidget {
  Q_OBJECT
public:
  explicit ContextPanel(QWidget *parent = nullptr);

  void showDocker(const QString &workspace);
  void showEnvironment(const EnvironmentData &data);
  void showFile(const QString &path);
  void saveActiveFile();
  void toggleSplit();
  void showDiff(const Change &change);
  void showReview(const QString &workspace,
                  const QVector<Change> &allChanges,
                  const QVector<Change> &turnChanges = {},
                  const QString &turnLabel = QString(),
                  const QString &focusPath = QString());
  void closePanel();
  bool isOpen() const { return isVisible(); }
  bool hasDirtyActive() const;
  QString activeFilePath() const;
  // Reload clean open file tabs after external writes (editor.js refreshFileTabs).
  void refreshFileTabs(const QStringList &paths);
  void closeForPath(const QString &filePath);

signals:
  void closeRequested();
  void toastRequested(const QString &message, bool error);
  void fileSaved(const QString &path, const QString &before, const QString &after);
  void revertRequested(const QString &changeId);
  void activeFileChanged(const QString &path);
  void reviewCommentRequested(const QString &prompt);
  void becameVisible();

protected:
  void paintEvent(QPaintEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;
  void showEvent(QShowEvent *event) override;

private:
  class DockerRow;
  class VolumeRow;

  struct Tab {
    QString key;
    QString kind; // "file" | "diff" | "environment"
    QString name;
    QString path;
    Change change;                 // diff tabs from a recorded change
    QString before;                // working-diff tabs
    QString after;
    bool working = false;
    EnvironmentData environment;   // environment tabs
    bool dockerMode = false;
    QString dockerWorkspace;
    CodeEditor *editor = nullptr;  // file tabs (owned, hidden when inactive)
    QWidget *viewer = nullptr;     // non-text file previews (image/pdf/media/office)
    int diffAdditions = 0;
    int diffDeletions = 0;
    bool diffTruncated = false;
  };

  Tab *findTab(const QString &key);
  Tab *activeTab();
  const Tab *activeTab() const;
  int tabIndexOf(const QString &key) const;
  void renderTabs();
  void activateTab(const QString &key, bool focusEditor = true);
  void closeTab(const QString &key);
  void pruneTabs();
  void detachBodyContent();
  CodeEditor *ensureEditor(Tab &tab);
  void buildFileBody(Tab &tab);
  void buildDiffBody(Tab &tab);
  void buildEnvironmentBody(Tab &tab);
  void buildDockerBody(Tab &tab);
  void updateFooterForActive();
  void updateFileFooter(CodeEditor *editor);

  void clearBody();
  void refreshDocker();
  void applyDocker(const DockerSnapshot &snapshot);
  void runDockerAction(const QString &id, const QString &action);
  void loadLogs(const QString &id);
  void buildEnvironment(const EnvironmentData &data);
  QLabel *addSectionTitle(const QString &text);
  QLabel *addInfoRow(const QString &text, const QColor &color, const QFont &font);

  QHBoxLayout *tabsLayout_ = nullptr;
  QVector<Tab> tabs_;
  QString activeKey_;
  QWidget *activePane_ = nullptr; // active editor or preview widget
  QString currentFile_;
  QLabel *footerLeft_ = nullptr;
  QLabel *footerRight_ = nullptr;
  QVBoxLayout *body_ = nullptr;
  QVBoxLayout *containersLayout_ = nullptr;
  QVBoxLayout *volumesLayout_ = nullptr;
  QLabel *containersLabel_ = nullptr;
  QLabel *volumesLabel_ = nullptr;
  QLabel *emptyLabel_ = nullptr;
  QWidget *logsHost_ = nullptr;
  QLabel *logsTitle_ = nullptr;
  QPlainTextEdit *logsView_ = nullptr;
  class QTimer *dockerTimer_ = nullptr;
  QHash<QString, DockerRow *> dockerRows_;
  QHash<QString, VolumeRow *> volumeRows_;
  QString workspace_;
  QString view_ = QStringLiteral("environment");
  ReviewPanel *reviewPanel_ = nullptr;
  bool dockerBusy_ = false;
  bool dockerPending_ = false;
  QFutureWatcher<DockerSnapshot> *dockerWatcher_ = nullptr;
};

} // namespace lazycoder
