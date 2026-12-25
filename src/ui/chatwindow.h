// Pop-out chat window and the coordinator that moves tabs between the main
// window's split area and any number of pop-out windows.
#pragma once

#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QWidget>

class QJsonObject;

namespace lazycoder {

class ChatView;
class MainWindow;
class PaneGroup;
class SplitArea;

class ChatWindow : public QWidget {
  Q_OBJECT
public:
  explicit ChatWindow(QWidget *parent = nullptr);
  ~ChatWindow() override;

  SplitArea *area() const { return area_; }
  void setArea(SplitArea *area) { area_ = area; }
  void setAllowClose(bool allow) { allowClose_ = allow; }

signals:
  void closeRequested();

protected:
  void closeEvent(QCloseEvent *event) override;
  void paintEvent(QPaintEvent *event) override;

private:
  SplitArea *area_ = nullptr;
  bool allowClose_ = false;
};

class WindowManager : public QObject {
  Q_OBJECT
public:
  explicit WindowManager(MainWindow *window, QObject *parent = nullptr);

  void attachMainArea(SplitArea *area);
  ChatWindow *createPopout(const QRect &geometry = QRect(), bool show = true);
  void attachPopoutArea(SplitArea *area, ChatWindow *popout);

  bool tearOff(const QString &sessionId, const QPoint &globalPos = QPoint());
  bool moveToMain(const QString &sessionId);
  bool moveDroppedTab(const QString &sessionId, SplitArea *targetArea,
                      PaneGroup *targetGroup, int index);
  bool focusSession(const QString &sessionId);
  bool closeSessionEverywhere(const QString &sessionId);
  void closePopout(ChatWindow *popout);
  QList<ChatWindow *> popouts() const;
  bool hasPopouts() const;
  bool anyChatVisible() const;
  void setSessionAttention(const QString &sessionId, bool attention);
  void setSessionTitle(const QString &sessionId, const QString &title);
  QJsonObject snapshotMainArea() const;
  void restoreMainArea(const QJsonObject &object, bool focusCurrent);

  void saveState();
  void restoreState();

private:
  struct AreaOwner {
    QPointer<SplitArea> area;
    QPointer<ChatWindow> popout; // null = main area
  };
  SplitArea *areaContaining(const QString &sessionId) const;
  ChatWindow *popoutForArea(SplitArea *area) const;
  void wireArea(SplitArea *area, ChatWindow *popout);
  void materializeTab(SplitArea *area, const QString &sessionId);
  void closeChartTabFromPopout(SplitArea *area, const QString &sessionId);
  void finishEmptyPopout(SplitArea *area);
  QJsonObject areaState(SplitArea *area) const;
  void restoreArea(SplitArea *area, const QJsonObject &object);
  ChatWindow *restorePopout(const QJsonObject &object);

  MainWindow *mw_ = nullptr;
  QPointer<SplitArea> mainArea_;
  QList<AreaOwner> areas_;
  bool restoring_ = false;
};

} // namespace lazycoder
