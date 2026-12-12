// Bottom Docker tool window (JetBrains-style): project tree on the left,
// Dashboard/Console tabs on the right. The top edge drags to resize; the
// chosen height persists via the heightChanged signal (settings).
#pragma once

#include "platform/docker.h"

#include <QWidget>

class QLabel;
class QTabWidget;
class QTextEdit;
class QTimer;
class QTreeWidget;
class QVBoxLayout;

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
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void showEvent(QShowEvent *event) override;
  void hideEvent(QHideEvent *event) override;

private:
  enum class SelKind { None, Project, Container, Section };
  void rebuildTree();
  void rebuildDashboard();
  void rebuildConsole();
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

  QTreeWidget *tree_ = nullptr;
  QTabWidget *tabs_ = nullptr;
  QWidget *dashHost_ = nullptr;
  QVBoxLayout *dashLayout_ = nullptr;
  QLabel *dashTitle_ = nullptr;
  QTextEdit *console_ = nullptr;
  QLabel *consoleTarget_ = nullptr;
  QTimer *timer_ = nullptr;
  bool dragging_ = false;
  bool nearTop_ = false;
  int dragStartY_ = 0;
  int dragStartH_ = 0;
  QString lastConsoleHtml_;
};

} // namespace lazycoder
