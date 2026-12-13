// Bottom Docker tool window (JetBrains-style): project tree on the left,
// Dashboard/Console tabs on the right. The top edge drags to resize; the
// chosen height persists via the heightChanged signal (settings).
//
// All daemon work runs off the UI thread (QtConcurrent): list() forks
// several docker CLI processes and logs() fetches per container, which used
// to block painting for seconds. Polls are coalesced while a fetch is in
// flight, and unchanged snapshots skip the widget rebuild entirely.
#pragma once

#include "platform/docker.h"

#include <QWidget>

class QLabel;
class QTabWidget;
class QTextEdit;
class QTimer;
class QTreeWidget;
class QVBoxLayout;
template <typename T> class QFutureWatcher;

namespace lazycoder {

class DockerPanel : public QWidget {
  Q_OBJECT
public:
  explicit DockerPanel(QWidget *parent = nullptr);

  void setWorkspace(const QString &root);
  void refresh();
  bool isOpenNow() const { return isVisible(); }

signals:
  void closeRequested();
  void heightChanged(int height);
  void toastRequested(const QString &message, bool error);

protected:
  void paintEvent(QPaintEvent *event) override;
  void showEvent(QShowEvent *event) override;
  void hideEvent(QHideEvent *event) override;

private:
  enum class SelKind { None, Project, Container, Section };
  void applyStyles(); // theme-colored stylesheets (re-run on theme change)
  void rebuildTree();
  void rebuildDashboard();
  void rebuildConsole(); // launches the async log fetch (off-thread)
  void applySnapshot(const DockerSnapshot &snapshot);
  void applyConsole(const QString &html);
  QString snapshotSignature(const DockerSnapshot &snapshot) const;
  QWidget *makeContainerCard(const DockerContainer &container);
  QWidget *makeComposeHeader(const QString &project, int running, int total);
  void doContainerAction(const QString &id, const QString &action);
  void doComposeAction(const QString &project, const QString &action);
  void selectKind(SelKind kind, const QString &key);

  DockerService service_;
  DockerSnapshot snapshot_;
  SelKind selKind_ = SelKind::None;
  QString selProject_;
  QString selContainerId_;
  QString selSection_;

  QWidget *head_ = nullptr;
  QLabel *statusDot_ = nullptr;
  QLabel *statusLabel_ = nullptr;
  QTreeWidget *tree_ = nullptr;
  QTabWidget *tabs_ = nullptr;
  QWidget *dashHost_ = nullptr;
  QVBoxLayout *dashLayout_ = nullptr;
  QLabel *dashTitle_ = nullptr;
  QTextEdit *console_ = nullptr;
  QLabel *consoleTarget_ = nullptr;
  QTimer *timer_ = nullptr;
  QString lastConsoleHtml_;
  QString lastSignature_;
  bool appliedOnce_ = false;

  QFutureWatcher<DockerSnapshot> *watcher_ = nullptr;
  QFutureWatcher<QString> *consoleWatcher_ = nullptr;
  QFutureWatcher<QString> *actionWatcher_ = nullptr;
  bool listBusy_ = false;
  bool listPending_ = false;
  bool consoleBusy_ = false;
  bool consolePending_ = false;
  bool actionBusy_ = false;
};

} // namespace lazycoder
