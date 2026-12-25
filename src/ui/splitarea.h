// Tabs and up to three side-by-side chat panes. The container only manages
// tab placement and visibility; chat widgets stay owned by the registry and
// keep running (with buffered streaming) while hidden behind another tab.
#pragma once

#include <QPoint>
#include <QString>
#include <QStringList>
#include <QHash>
#include <QSet>
#include <QTabBar>
#include <QVector>
#include <QWidget>

class QStackedWidget;
class QSplitter;

namespace lazycoder {

class SplitArea;
class PaneGroup;

QString chatTabMimeType();

class ChatTabBar : public QTabBar {
  Q_OBJECT
public:
  explicit ChatTabBar(QWidget *parent = nullptr);

  int indexOfSession(const QString &sessionId) const;
  QString sessionAt(int index) const;
  void addSessionTab(const QString &sessionId, const QString &title);
  void removeSessionTab(const QString &sessionId);
  void setSessionTitle(const QString &sessionId, const QString &title);
  void setSessionAttention(const QString &sessionId, bool attention);
  bool sessionAttention(const QString &sessionId) const { return attention_.contains(sessionId); }
  void setIsMainArea(bool main) { isMainArea_ = main; }

signals:
  void sessionActivated(const QString &sessionId);
  void closeRequested(const QString &sessionId);
  void splitRequested(const QString &sessionId);
  void tearOffRequested(const QString &sessionId);
  void moveToMainRequested(const QString &sessionId);
  void closeOthersRequested(const QString &sessionId);
  void tabDropped(const QString &sessionId, int index);
  void dragFinished(const QString &sessionId, const QPoint &globalPos, bool accepted);

protected:
  QSize tabSizeHint(int index) const override;
  QSize minimumTabSizeHint(int index) const override;
  void paintEvent(QPaintEvent *event) override;
  void leaveEvent(QEvent *event) override;
  void tabInserted(int index) override;
  void contextMenuEvent(QContextMenuEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void dragEnterEvent(QDragEnterEvent *event) override;
  void dragMoveEvent(QDragMoveEvent *event) override;
  void dropEvent(QDropEvent *event) override;

private:
  void applyTabLabel(const QString &sessionId);
  void attachCloseButton(int index);
  QHash<QString, QString> titles_;
  QSet<QString> attention_;
  bool isMainArea_ = true;
  bool dragging_ = false;
  int hoverIndex_ = -1;
  QPoint pressPos_;
  int pressIndex_ = -1;
};

class PaneGroup : public QWidget {
  Q_OBJECT
public:
  explicit PaneGroup(QWidget *parent = nullptr);

  ChatTabBar *tabBar() const { return tabs_; }
  QStackedWidget *stack() const { return stack_; }
  QStringList sessionIds() const;
  QString currentSessionId() const;
  int count() const;
  bool isEmpty() const { return tabs_->count() == 0; }
  QWidget *widgetFor(const QString &sessionId) const;
  QWidget *currentWidget() const;
  int indexOfSession(const QString &sessionId) const;

  bool addTab(const QString &sessionId, const QString &title, QWidget *widget,
              bool makeCurrent = true);
  QWidget *removeTab(const QString &sessionId); // detached, not deleted
  void replaceSessionWidget(const QString &sessionId, QWidget *widget);
  bool setCurrentSession(const QString &sessionId);
  void setTitle(const QString &sessionId, const QString &title);

signals:
  void currentSessionChanged(const QString &sessionId);
  void tabCloseRequested(const QString &sessionId);
  void tabActivated(const QString &sessionId);
  void splitRequested(const QString &sessionId);
  void tearOffRequested(const QString &sessionId);
  void moveToMainRequested(const QString &sessionId);
  void closeOthersRequested(const QString &sessionId);
  void tabDropped(const QString &sessionId, int index);
  void dragFinished(const QString &sessionId, const QPoint &globalPos, bool accepted);

private:
  ChatTabBar *tabs_ = nullptr;
  QStackedWidget *stack_ = nullptr;
};

class SplitArea : public QWidget {
  Q_OBJECT
public:
  explicit SplitArea(QWidget *parent = nullptr);

  static int maxPanesForWidth(int width);

  bool isResponsive() const { return responsive_; }
  void setResponsive(bool responsive);
  int maxPanes() const { return maxPanes_; }
  void setMaxPanes(int limit);
  void setMaxPanesForWidth(int width);

  bool isMainArea() const { return mainArea_; }
  void setMainArea(bool main);

  int paneCount() const;
  QVector<PaneGroup *> groups() const;
  PaneGroup *groupAt(int index) const;
  PaneGroup *groupForSession(const QString &sessionId) const;
  QStringList sessionIds() const;
  QString currentSessionId() const;
  QWidget *widgetForSession(const QString &sessionId) const;

  bool openTab(const QString &sessionId, const QString &title, QWidget *widget,
               PaneGroup *preferred = nullptr, bool makeCurrent = true);
  void setTabTitle(const QString &sessionId, const QString &title);
  void setSessionAttention(const QString &sessionId, bool attention);
  void clearSessionAttention(const QString &sessionId);
  QWidget *detachTab(const QString &sessionId);
  void replaceSessionWidget(const QString &sessionId, QWidget *widget);
  bool closeTab(const QString &sessionId);
  bool focusSession(const QString &sessionId);
  bool splitSession(const QString &sessionId);
  bool moveTab(const QString &sessionId, PaneGroup *target, int index = -1);
  bool moveSessionToMain(const QString &sessionId);
  PaneGroup *appendPane();
  QVector<int> paneSizes() const;
  void setPaneSizes(const QVector<int> &sizes);

signals:
  void sessionFocused(const QString &sessionId);
  void sessionClosed(const QString &sessionId);
  void tearOffRequested(const QString &sessionId, const QPoint &globalPos);
  void moveToMainRequested(const QString &sessionId);
  void tabDropRequested(const QString &sessionId, SplitArea *targetArea,
                        PaneGroup *targetGroup, int index);
  void paneCountChanged(int count);
  void newTabRequested();
  void closeTabShortcutRequested();
  void nextTabRequested();
  void previousTabRequested();
  void splitShortcutRequested();

protected:
  void resizeEvent(QResizeEvent *event) override;
  void showEvent(QShowEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;

private:
  PaneGroup *createPane(int insertAt);
  void removePane(PaneGroup *group);
  void mergeIntoPaneCount(int limit);
  void relinkGroup(PaneGroup *group);
  PaneGroup *sourceGroupForDrop(const QString &sessionId);
  void handleDrop(PaneGroup *target, const QString &sessionId, int index);
  void applyMaxPanes();

  QSplitter *splitter_ = nullptr;
  QVector<PaneGroup *> groups_;
  bool responsive_ = true;
  bool mainArea_ = true;
  int maxPanes_ = 3;
  QString currentSessionId_;
  QVector<int> pendingSizes_;
};

} // namespace lazycoder
