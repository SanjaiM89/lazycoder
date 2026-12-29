#include "core/conversationstore.h"
#include "core/paths.h"
#include "ui/chatregistry.h"
#include "ui/chatview.h"
#include "ui/chatwindow.h"
#include "ui/mainwindow.h"
#include "ui/sidebar.h"
#include "ui/splitarea.h"
#include "ui/threadview.h"
#include "ui/inboxpanel.h"

#include <QAbstractButton>
#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include "ui/activitysidebar.h"
#include <QSplitter>
#include <QTest>
#include <QTextEdit>
#include <QTemporaryDir>

using namespace lazycoder;

namespace lazycoder {

// Same friend name as test_performance (each test is its own executable).
struct MainWindowPerfProbe {
  static ConversationStore *store(MainWindow &w) { return w.store_; }
  static SplitArea *splitArea(MainWindow &w) { return w.splitArea_; }
  static WindowManager *windows(MainWindow &w) { return w.windows_; }
  static ChatRegistry *registry(MainWindow &w) { return w.registry_; }
  static Sidebar *sidebar(MainWindow &w) { return w.sidebar_; }
  static ActivitySidebar *activitySidebar(MainWindow &w) { return w.activitySidebar_; }
  static QWidget *taskView(MainWindow &w) { return w.taskView_; }
  static QString activeSessionId(const MainWindow &w) { return w.activeSessionId_; }
  static void openSession(MainWindow &w, const QString &id) { w.openSession(id); }
  static void setActiveSession(MainWindow &w, const QString &id) { w.activeSessionId_ = id; }
  static void setSessionAttention(MainWindow &w, const QString &id, bool attention)
  {
    w.setSessionAttention(id, attention);
  }
  static void refreshViewForSession(MainWindow &w, const QString &id)
  {
    w.refreshViewForSession(id);
  }
  static void closeViewsForSession(MainWindow &w, const QString &id)
  {
    w.closeViewsForSession(id);
  }
  static void putQueue(MainWindow &w, const QString &sessionId)
  {
    w.queues_.insert(sessionId, {MainWindow::Queued{QStringLiteral("queued"), QStringLiteral("agent"), QJsonArray()}});
  }
  static bool hasQueue(MainWindow &w, const QString &sessionId)
  {
    return w.queues_.contains(sessionId);
  }
  static void addLive(MainWindow &w, const QString &requestId, const QString &sessionId)
  {
    LiveStream live;
    live.sessionId = sessionId;
    live.messageId = requestId + QStringLiteral("-msg");
    live.running = true;
    live.model = QStringLiteral("opencode/test");
    w.live_.insert(requestId, live);
  }
  static void textDelta(MainWindow &w, const QString &requestId, const QString &delta)
  {
    w.onTextDelta(requestId, delta);
  }
  static bool hasLive(MainWindow &w, const QString &requestId)
  {
    return w.live_.contains(requestId);
  }
  static void clearSessions(MainWindow &w) { w.store_->sessions().clear(); }
  static void openInbox(MainWindow &w, const QString &filter) { w.openInbox(filter); }
  static void newAutomation(MainWindow &w) { w.newAutomation(); }
};

} // namespace lazycoder

namespace {

QString addSession(ConversationStore &store, const QString &id, const QString &workspace,
                   const QString &title)
{
  Session &session = store.create(title, workspace, QStringLiteral("agent"), QStringLiteral("openai/gpt-4o"));
  session.id = id;
  session.title = title;
  session.workspace = workspace;
  session.createdAt = QDateTime::currentMSecsSinceEpoch();
  session.updatedAt = session.createdAt;
  return id;
}

void seedSessions(const QString &dataDir, const QString &workspace, const QStringList &ids,
                  int messageCount = 0)
{
  ConversationStore store(dataDir);
  store.load();
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  for (int i = 0; i < ids.size(); ++i) {
    const QString id = ids.at(i);
    addSession(store, id, workspace, QStringLiteral("Task %1").arg(id));
    Session *session = store.find(id);
    if (!session) continue;
    for (int m = 0; m < messageCount; ++m) {
      Message msg;
      msg.id = QStringLiteral("%1-m%2").arg(id).arg(m);
      msg.role = (m % 2 == 0) ? QStringLiteral("user") : QStringLiteral("assistant");
      msg.content = QStringLiteral("Message %1 for %2 ").arg(m).arg(id)
          + QString(160, QLatin1Char('x'));
      msg.createdAt = now - (messageCount - m) * 1000;
      session->messages.append(msg);
    }
  }
  store.save();
}

void writeChatWindows(const QString &dataDir, const QJsonObject &root)
{
  QFile file(QDir(dataDir).filePath(QStringLiteral("chat-windows.json")));
  QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(file.errorString()));
  file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
}

void closeAllPopouts(MainWindow &window)
{
  WindowManager *windows = MainWindowPerfProbe::windows(window);
  if (!windows) return;
  const QList<ChatWindow *> open = windows->popouts();
  for (ChatWindow *popout : open) windows->closePopout(popout);
  QCoreApplication::processEvents();
}

void showWindow(MainWindow &window)
{
  window.resize(1400, 860);
  window.show();
  (void)QTest::qWaitForWindowExposed(&window);
  QCoreApplication::processEvents();
  QTest::qWait(20);
}

} // namespace

class ChatTabsTest : public QObject {
  Q_OBJECT
private slots:
  void activitySidebarDocksBesideChatInsteadOfOverlaying()
  {
    QTemporaryDir dataDir;
    QTemporaryDir workspace;
    QVERIFY(dataDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
    seedSessions(dataDir.path(), workspace.path(), {QStringLiteral("s1")});
    {
      ConversationStore store(dataDir.path());
      store.load();
      if (Session *session = store.find(QStringLiteral("s1"))) {
        session->extra[QStringLiteral("todos")] = QJsonArray{
            QJsonObject{{QStringLiteral("content"), QStringLiteral("Check the activity dock")},
                        {QStringLiteral("status"), QStringLiteral("pending")}}};
      }
      store.save();
    }

    MainWindow window(workspace.path());
    showWindow(window);
    MainWindowPerfProbe::openSession(window, QStringLiteral("s1"));
    QCoreApplication::processEvents();
    QTest::qWait(30);

    ActivitySidebar *activity = MainWindowPerfProbe::activitySidebar(window);
    QWidget *taskView = MainWindowPerfProbe::taskView(window);
    SplitArea *split = MainWindowPerfProbe::splitArea(window);
    QVERIFY(activity && taskView && split);
    QVERIFY(activity->isVisible());
    QCOMPARE(activity->parentWidget(), taskView);
    const QRect activityRect = activity->geometry();
    const QRect splitRect = split->geometry();
    // Docked to the right of the chat area, inside it, without covering it.
    QVERIFY2(activityRect.left() >= splitRect.right(),
             qPrintable(QStringLiteral("activity %1..%2 split %3..%4")
                            .arg(activityRect.left()).arg(activityRect.right())
                            .arg(splitRect.left()).arg(splitRect.right())));
    QVERIFY(activityRect.right() <= taskView->width());
    QVERIFY(activityRect.top() >= 0);
    QVERIFY(activityRect.bottom() <= taskView->height());
    const int splitWithSidebar = split->width();
    QTest::qWait(500);
    window.grab().save(QStringLiteral("/tmp/opencode/activity-sidebar-docked.png"));

    // Minimizing gives the width back to the chat.
    activity->setMinimized(true, false);
    QCoreApplication::processEvents();
    QTest::qWait(30);
    QVERIFY(!activity->isVisible());
    const int splitWithoutSidebar = split->width();
    QVERIFY2(splitWithoutSidebar > splitWithSidebar + 200,
             qPrintable(QStringLiteral("with %1 without %2")
                            .arg(splitWithSidebar).arg(splitWithoutSidebar)));

    // Reopening shrinks the chat again instead of floating over it.
    activity->setMinimized(false, false);
    QCoreApplication::processEvents();
    QTest::qWait(30);
    QVERIFY(activity->isVisible());
    QVERIFY(split->width() < splitWithoutSidebar - 200);
  }

  void restoreLayoutSkipsDeletedAndMaterializesFallback()
  {
    QTemporaryDir dataDir;
    QTemporaryDir workspace;
    QVERIFY(dataDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());

    seedSessions(dataDir.path(), workspace.path(),
                 {QStringLiteral("s1"), QStringLiteral("s2"), QStringLiteral("s3"),
                  QStringLiteral("s4"), QStringLiteral("s5")});

    QJsonObject mainRoot;
    {
      QJsonArray panes;
      QJsonObject pane0;
      pane0[QStringLiteral("tabs")] = QJsonArray{QStringLiteral("gone"), QStringLiteral("s1"),
                                                 QStringLiteral("s2")};
      pane0[QStringLiteral("current")] = QStringLiteral("gone"); // deleted current -> s1
      QJsonObject pane1;
      pane1[QStringLiteral("tabs")] = QJsonArray{QStringLiteral("s3")};
      pane1[QStringLiteral("current")] = QStringLiteral("s3");
      panes.append(pane0);
      panes.append(pane1);
      mainRoot[QStringLiteral("panes")] = panes;
      mainRoot[QStringLiteral("sizes")] = QJsonArray{700, 700};
    }
    {
      QJsonObject popout;
      popout[QStringLiteral("x")] = 120;
      popout[QStringLiteral("y")] = 140;
      popout[QStringLiteral("w")] = 640;
      popout[QStringLiteral("h")] = 520;
      QJsonArray panes;
      QJsonObject pane;
      pane[QStringLiteral("tabs")] =
          QJsonArray{QStringLiteral("gone2"), QStringLiteral("s4"), QStringLiteral("s5")};
      pane[QStringLiteral("current")] = QStringLiteral("gone2"); // deleted current -> s4
      panes.append(pane);
      popout[QStringLiteral("panes")] = panes;
      popout[QStringLiteral("sizes")] = QJsonArray{600};
      QJsonArray popouts;
      popouts.append(popout);
      mainRoot[QStringLiteral("popouts")] = popouts;
    }
    QJsonObject root;
    root[QStringLiteral("main")] = mainRoot;
    root[QStringLiteral("popouts")] = mainRoot.value(QStringLiteral("popouts"));
    writeChatWindows(dataDir.path(), root);

    MainWindow window(workspace.path());
    showWindow(window);

    SplitArea *mainArea = MainWindowPerfProbe::splitArea(window);
    ChatRegistry *registry = MainWindowPerfProbe::registry(window);
    WindowManager *windows = MainWindowPerfProbe::windows(window);
    QVERIFY(mainArea && registry && windows);

    // Restored panes survive the pre-layout transient width and deleted tabs
    // are skipped; the deleted saved-current falls back to the first survivor.
    QCOMPARE(mainArea->paneCount(), 2);
    QCOMPARE(mainArea->sessionIds(),
             (QStringList{QStringLiteral("s1"), QStringLiteral("s2"), QStringLiteral("s3")}));
    QCOMPARE(mainArea->currentSessionId(), QStringLiteral("s1"));
    auto *s1View = qobject_cast<ChatView *>(mainArea->widgetForSession(QStringLiteral("s1")));
    QVERIFY(s1View);
    QWidget *s2Widget = mainArea->widgetForSession(QStringLiteral("s2"));
    QVERIFY(s2Widget);
    QVERIFY(s2Widget->property("lazycoderPlaceholder").toBool());
    QVERIFY(!qobject_cast<ChatView *>(s2Widget));
    QVERIFY(registry->viewFor(QStringLiteral("s2")) == nullptr); // lazy until shown
    QVERIFY(qobject_cast<ChatView *>(mainArea->widgetForSession(QStringLiteral("s3"))));
    QCOMPARE(MainWindowPerfProbe::activeSessionId(window), QStringLiteral("s1"));

    QSplitter *splitter = mainArea->findChild<QSplitter *>();
    QVERIFY(splitter);
    QCOMPARE(splitter->sizes().size(), 2);
    QVERIFY(splitter->sizes().at(0) > 100 && splitter->sizes().at(1) > 100);

    // Pop-out restored chat-only, with deleted current falling back to s4.
    QCOMPARE(windows->popouts().size(), 1);
    ChatWindow *popout = windows->popouts().first();
    QVERIFY(popout);
    QCOMPARE(popout->area()->paneCount(), 1);
    QCOMPARE(popout->area()->sessionIds(),
             (QStringList{QStringLiteral("s4"), QStringLiteral("s5")}));
    QCOMPARE(popout->area()->currentSessionId(), QStringLiteral("s4"));
    QVERIFY(qobject_cast<ChatView *>(popout->area()->widgetForSession(QStringLiteral("s4"))));
    QWidget *s5Widget = popout->area()->widgetForSession(QStringLiteral("s5"));
    QVERIFY(s5Widget && s5Widget->property("lazycoderPlaceholder").toBool());
    QVERIFY(registry->viewFor(QStringLiteral("s5")) == nullptr);
    QVERIFY(!popout->findChild<Sidebar *>());
    QCOMPARE(popout->geometry().size(), QSize(640, 520));

    // Focusing a lazy restored tab materializes its real ChatView.
    QVERIFY(popout->area()->focusSession(QStringLiteral("s5")));
    QCoreApplication::processEvents();
    QWidget *materialized = popout->area()->widgetForSession(QStringLiteral("s5"));
    QVERIFY(qobject_cast<ChatView *>(materialized));
    QVERIFY(!materialized->property("lazycoderPlaceholder").toBool());
    QVERIFY(registry->viewFor(QStringLiteral("s5")) != nullptr);
    QCOMPARE(MainWindowPerfProbe::activeSessionId(window), QStringLiteral("s5"));

    closeAllPopouts(window);
    MainWindowPerfProbe::clearSessions(window);
    window.hide();
  }

  void sidebarDeleteClosesPopoutTabsAndSideSessions()
  {
    QTemporaryDir dataDir;
    QTemporaryDir workspace;
    QVERIFY(dataDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
    seedSessions(dataDir.path(), workspace.path(),
                 {QStringLiteral("d1"), QStringLiteral("d2")});
    {
      ConversationStore store(dataDir.path());
      store.load();
      addSession(store, QStringLiteral("side1"), workspace.path(), QStringLiteral("Side"));
      if (Session *side = store.find(QStringLiteral("side1")))
        side->extra[QStringLiteral("btwParent")] = QStringLiteral("d1");
      store.save();
    }

    MainWindow window(workspace.path());
    showWindow(window);
    SplitArea *mainArea = MainWindowPerfProbe::splitArea(window);
    ChatRegistry *registry = MainWindowPerfProbe::registry(window);
    WindowManager *windows = MainWindowPerfProbe::windows(window);
    Sidebar *sidebar = MainWindowPerfProbe::sidebar(window);
    QVERIFY(mainArea && registry && windows && sidebar);

    MainWindowPerfProbe::openSession(window, QStringLiteral("d1"));
    QVERIFY(windows->tearOff(QStringLiteral("d1"), QPoint(200, 200)));
    QCOMPARE(windows->popouts().size(), 1);
    MainWindowPerfProbe::openSession(window, QStringLiteral("d2"));
    QCOMPARE(MainWindowPerfProbe::activeSessionId(window), QStringLiteral("d2"));
    MainWindowPerfProbe::putQueue(window, QStringLiteral("d1"));
    MainWindowPerfProbe::putQueue(window, QStringLiteral("side1"));

    QMetaObject::invokeMethod(sidebar, "taskAction", Qt::DirectConnection,
                              Q_ARG(QString, QStringLiteral("d1")),
                              Q_ARG(QString, QStringLiteral("delete")));
    QCoreApplication::processEvents();

    QVERIFY(MainWindowPerfProbe::store(window)->find(QStringLiteral("d1")) == nullptr);
    QVERIFY(MainWindowPerfProbe::store(window)->find(QStringLiteral("side1")) == nullptr);
    QVERIFY(registry->viewFor(QStringLiteral("d1")) == nullptr);
    QVERIFY(windows->popouts().isEmpty()); // last tab of pop-out closed it
    QVERIFY(!MainWindowPerfProbe::hasQueue(window, QStringLiteral("d1")));
    QVERIFY(!MainWindowPerfProbe::hasQueue(window, QStringLiteral("side1")));
    // The unrelated tab in the main window stays open and focused.
    QCOMPARE(mainArea->sessionIds(), QStringList{QStringLiteral("d2")});
    QCOMPARE(MainWindowPerfProbe::activeSessionId(window), QStringLiteral("d2"));

    MainWindowPerfProbe::clearSessions(window);
    window.hide();
  }

  void focusReuseAttentionAndHiddenRefresh()
  {
    QTemporaryDir dataDir;
    QTemporaryDir workspace;
    QVERIFY(dataDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
    seedSessions(dataDir.path(), workspace.path(),
                 {QStringLiteral("a1"), QStringLiteral("a2")}, 2);

    MainWindow window(workspace.path());
    showWindow(window);
    SplitArea *mainArea = MainWindowPerfProbe::splitArea(window);
    ChatRegistry *registry = MainWindowPerfProbe::registry(window);
    QVERIFY(mainArea && registry);

    MainWindowPerfProbe::openSession(window, QStringLiteral("a1"));
    MainWindowPerfProbe::openSession(window, QStringLiteral("a2"));
    QCOMPARE(mainArea->sessionIds().size(), 2);
    QCOMPARE(MainWindowPerfProbe::activeSessionId(window), QStringLiteral("a2"));

    // Opening an already-open task focuses its existing tab instead of duplicating.
    MainWindowPerfProbe::openSession(window, QStringLiteral("a1"));
    QCOMPARE(mainArea->sessionIds().size(), 2);
    QCOMPARE(mainArea->currentSessionId(), QStringLiteral("a1"));
    QCOMPARE(MainWindowPerfProbe::activeSessionId(window), QStringLiteral("a1"));

    // Unfocused session gets an attention badge; focusing clears it.
    MainWindowPerfProbe::setSessionAttention(window, QStringLiteral("a2"), true);
    PaneGroup *group = mainArea->groupForSession(QStringLiteral("a2"));
    QVERIFY(group);
    ChatTabBar *bar = group->tabBar();
    const int a2Index = bar->indexOfSession(QStringLiteral("a2"));
    QVERIFY(a2Index >= 0);
    QVERIFY(bar->tabText(a2Index).startsWith(QStringLiteral("● ")));
    QVERIFY(mainArea->focusSession(QStringLiteral("a2")));
    QCoreApplication::processEvents();
    QCOMPARE(MainWindowPerfProbe::activeSessionId(window), QStringLiteral("a2"));
    QCOMPARE(bar->tabText(bar->indexOfSession(QStringLiteral("a2"))), QStringLiteral("Task a2"));

    // Hidden tab: store update leaves the hidden view dirty until focused.
    ChatView *a1View = registry->viewFor(QStringLiteral("a1"));
    QVERIFY(a1View);
    Session *a1 = MainWindowPerfProbe::store(window)->find(QStringLiteral("a1"));
    QVERIFY(a1);
    Message hidden;
    hidden.id = QStringLiteral("hidden-needle");
    hidden.role = QStringLiteral("assistant");
    hidden.content = QStringLiteral("hidden refresh needle");
    hidden.createdAt = QDateTime::currentMSecsSinceEpoch();
    a1->messages.append(hidden);
    MainWindowPerfProbe::refreshViewForSession(window, QStringLiteral("a1"));
    QVERIFY(a1View->isDirty());
    QVERIFY(mainArea->focusSession(QStringLiteral("a1")));
    QCoreApplication::processEvents();
    QVERIFY(!a1View->isDirty());
    QVERIFY(a1View->isLoaded());
    bool foundNeedle = false;
    for (QTextEdit *edit : a1View->thread()->findChildren<QTextEdit *>()) {
      if (edit->toPlainText().contains(QStringLiteral("hidden refresh needle"))) {
        foundNeedle = true;
        break;
      }
    }
    QVERIFY2(foundNeedle, "hidden tab transcript should refresh when shown");

    // Closing a tab/view must not drop or cancel a running turn's live state.
    MainWindowPerfProbe::addLive(window, QStringLiteral("keep-live"), QStringLiteral("a1"));
    MainWindowPerfProbe::closeViewsForSession(window, QStringLiteral("a1"));
    QCoreApplication::processEvents();
    QVERIFY(registry->viewFor(QStringLiteral("a1")) == nullptr);
    QVERIFY(MainWindowPerfProbe::store(window)->find(QStringLiteral("a1")) != nullptr);
    QVERIFY(MainWindowPerfProbe::hasLive(window, QStringLiteral("keep-live")));

    MainWindowPerfProbe::clearSessions(window);
    window.hide();
  }

  void closeMainWithPopoutKeepsPopoutAlive()
  {
    QTemporaryDir dataDir;
    QTemporaryDir workspace;
    QVERIFY(dataDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
    seedSessions(dataDir.path(), workspace.path(),
                 {QStringLiteral("p1"), QStringLiteral("p2")});

    MainWindow window(workspace.path());
    showWindow(window);
    WindowManager *windows = MainWindowPerfProbe::windows(window);
    QVERIFY(windows);
    MainWindowPerfProbe::openSession(window, QStringLiteral("p1"));
    QVERIFY(windows->tearOff(QStringLiteral("p1"), QPoint(220, 180)));
    MainWindowPerfProbe::openSession(window, QStringLiteral("p2"));
    QCOMPARE(windows->popouts().size(), 1);
    ChatWindow *popout = windows->popouts().first();

    // Hiding/closing main while a pop-out exists must not tear down the app or
    // the pop-out's chat.
    window.close();
    QCoreApplication::processEvents();
    QVERIFY(!window.isVisible());
    QVERIFY(windows->popouts().contains(popout));
    QVERIFY(popout->area()->groupForSession(QStringLiteral("p1")));
    QVERIFY(MainWindowPerfProbe::registry(window)->viewFor(QStringLiteral("p1")) != nullptr);

    // Closing the pop-out (last tab) closes only that window and returns safely.
    popout->close();
    QCoreApplication::processEvents();
    QVERIFY(windows->popouts().isEmpty());
    QVERIFY(MainWindowPerfProbe::registry(window)->viewFor(QStringLiteral("p1")) == nullptr);

    MainWindowPerfProbe::clearSessions(window);
  }

  void threePaneStreamingStaysResponsive()
  {
    QTemporaryDir dataDir;
    QTemporaryDir workspace;
    QVERIFY(dataDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
    seedSessions(dataDir.path(), workspace.path(),
                 {QStringLiteral("stream0"), QStringLiteral("stream1"), QStringLiteral("stream2")}, 120);

    MainWindow window(workspace.path());
    showWindow(window);
    window.resize(1900, 1000);
    QCoreApplication::processEvents();
    QTest::qWait(20);
    SplitArea *mainArea = MainWindowPerfProbe::splitArea(window);
    ChatRegistry *registry = MainWindowPerfProbe::registry(window);
    QVERIFY(mainArea && registry);
    MainWindowPerfProbe::openSession(window, QStringLiteral("stream0"));
    MainWindowPerfProbe::openSession(window, QStringLiteral("stream1"));
    MainWindowPerfProbe::openSession(window, QStringLiteral("stream2"));
    QCoreApplication::processEvents();
    QTest::qWait(20);
    QVERIFY2(mainArea->width() >= 1260,
             qPrintable(QStringLiteral("split area width %1").arg(mainArea->width())));
    QVERIFY(mainArea->splitSession(QStringLiteral("stream0")));
    QVERIFY(mainArea->splitSession(QStringLiteral("stream1")));
    QCOMPARE(mainArea->paneCount(), 3);
    QCoreApplication::processEvents();

    for (const QString &id : {QStringLiteral("stream0"), QStringLiteral("stream1"),
                              QStringLiteral("stream2")}) {
      QVERIFY(registry->viewFor(id) != nullptr);
      MainWindowPerfProbe::addLive(window, id + QStringLiteral("-req"), id);
    }
    const QString chunk = QStringLiteral("streamed token chunk ");
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < 40; ++i) {
      for (const QString &id : {QStringLiteral("stream0"), QStringLiteral("stream1"),
                                QStringLiteral("stream2")}) {
        MainWindowPerfProbe::textDelta(window, id + QStringLiteral("-req"), chunk);
      }
      if ((i % 5) == 0) QCoreApplication::processEvents();
    }
    QCoreApplication::processEvents();
    const qreal elapsedMs = timer.nsecsElapsed() / 1e6;
    qInfo("PERF 3-pane streaming 120 deltas %.2f ms", elapsedMs);
    QVERIFY2(elapsedMs < 4000.0,
             qPrintable(QStringLiteral("3-pane streaming took %1 ms").arg(elapsedMs)));

    MainWindowPerfProbe::clearSessions(window);
    window.hide();
  }
  void inboxAndAutomationDialogPolish()
  {
    QTemporaryDir dataDir;
    QTemporaryDir workspace;
    QVERIFY(dataDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
    seedSessions(dataDir.path(), workspace.path(), {QStringLiteral("dlg1")});

    MainWindow window(workspace.path());
    showWindow(window);
    window.resize(1440, 900);
    QCoreApplication::processEvents();

    MainWindowPerfProbe::openInbox(window, QStringLiteral("inbox"));
    QCoreApplication::processEvents();
    auto *inbox = window.findChild<InboxPanel *>();
    QVERIFY(inbox);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QJsonArray tasks{
        QJsonObject{{QStringLiteral("id"), QStringLiteral("t1")},
                    {QStringLiteral("title"), QStringLiteral("Review the parser refactor")},
                    {QStringLiteral("status"), QStringLiteral("waiting_approval")},
                    {QStringLiteral("project"), workspace.path() + QStringLiteral("/lazycoder")},
                    {QStringLiteral("origin"), QStringLiteral("background")},
                    {QStringLiteral("updated_at"), double(now - 120000)}},
        QJsonObject{{QStringLiteral("id"), QStringLiteral("t2")},
                    {QStringLiteral("title"), QStringLiteral("Run the full test suite")},
                    {QStringLiteral("status"), QStringLiteral("running")},
                    {QStringLiteral("project"), workspace.path() + QStringLiteral("/lazycoder")},
                    {QStringLiteral("origin"), QStringLiteral("background")},
                    {QStringLiteral("updated_at"), double(now - 900000)}},
        QJsonObject{{QStringLiteral("id"), QStringLiteral("t3")},
                    {QStringLiteral("title"), QStringLiteral("Generate release notes")},
                    {QStringLiteral("status"), QStringLiteral("done")},
                    {QStringLiteral("project"), workspace.path() + QStringLiteral("/lazycoder")},
                    {QStringLiteral("origin"), QStringLiteral("schedule")},
                    {QStringLiteral("updated_at"), double(now - 3600000)}},
        QJsonObject{{QStringLiteral("id"), QStringLiteral("t4")},
                    {QStringLiteral("title"), QStringLiteral("Nightly dependency audit")},
                    {QStringLiteral("status"), QStringLiteral("failed")},
                    {QStringLiteral("project"), workspace.path() + QStringLiteral("/lazycoder")},
                    {QStringLiteral("origin"), QStringLiteral("schedule")},
                    {QStringLiteral("updated_at"), double(now - 7200000)}}};
    inbox->setTasks(tasks, QStringLiteral("inbox"));
    inbox->setMessage(QString());
    QTest::qWait(80);
    QVERIFY(window.grab().save(QStringLiteral("/tmp/opencode/inbox-polished.png")));

    inbox->setTasks(QJsonArray(), QStringLiteral("inbox"));
    inbox->setMessage(QStringLiteral("The background service is offline — start it from the "
                                     "Service pill in the title bar."));
    QTest::qWait(60);
    QVERIFY(window.grab().save(QStringLiteral("/tmp/opencode/inbox-offline-polished.png")));
    inbox->hide();

    MainWindowPerfProbe::newAutomation(window);
    QCoreApplication::processEvents();
    auto *editor = window.findChild<QWidget *>(QStringLiteral("automationEditor"));
    QVERIFY(editor);
    QTest::qWait(80);
    QVERIFY(window.grab().save(QStringLiteral("/tmp/opencode/automation-polished.png")));

    auto *select = editor->findChild<QAbstractButton *>(
        QStringLiteral("automationScheduleSelect"));
    QVERIFY(select);
    QTest::mouseClick(select, Qt::LeftButton);
    QTest::qWait(100);
    QWidget *popup = nullptr;
    for (QWidget *top : QApplication::topLevelWidgets()) {
      if (top->isVisible() && top->accessibleName() == QStringLiteral("When")) popup = top;
    }
    QVERIFY2(popup, "automation select should open the glass dropdown menu");
    QVERIFY(popup->grab().save(QStringLiteral("/tmp/opencode/automation-dropdown-polished.png")));
    QTest::keyClick(popup, Qt::Key_Down);
    QTest::keyClick(popup, Qt::Key_Down);
    QTest::keyClick(popup, Qt::Key_Return);
    QTest::qWait(80);
    QCOMPARE(select->accessibleDescription(), QStringLiteral("Every hour"));
    editor->close();
    QCoreApplication::processEvents();

    MainWindowPerfProbe::clearSessions(window);
    window.hide();
  }
};

QTEST_MAIN(ChatTabsTest)
#include "test_chattabs.moc"
