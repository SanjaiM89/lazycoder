#include "core/theme.h"
#include "ui/composer.h"
#include "ui/mainwindow.h"
#include "ui/sidebar.h"
#include "ui/threadview.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QLineEdit>
#include <QScrollBar>
#include <QSettings>
#include <QTest>
#include <QTemporaryDir>

using namespace lazycoder;

namespace lazycoder {

struct MainWindowPerfProbe {
  static void setSearchActive(MainWindow &w, bool active) { w.chatSearchActive_ = active; }
  static int searchCacheSize(const MainWindow &w) { return int(w.sidebarSearchCache_.size()); }
  static void clearSearchCache(MainWindow &w) { w.sidebarSearchCache_.clear(); }
  static QString cachedSearchText(const MainWindow &w, const QString &id)
  {
    return w.sidebarSearchCache_.value(id).text;
  }
  static void refreshNow(MainWindow &w) { w.refreshSidebarNow(); }
  static void refreshQueued(MainWindow &w) { w.refreshSidebar(); }
  static void updateStats(MainWindow &w) { w.updateComposerStats(); }
  static void resetComposerCache(MainWindow &w) { w.resetComposerTotalsCache(); }
  static void setActiveSession(MainWindow &w, const QString &id) { w.activeSessionId_ = id; }
  static void appendLive(MainWindow &w, const QString &sessionId, const QString &messageId)
  {
    LiveStream live;
    live.sessionId = sessionId;
    live.messageId = messageId;
    live.running = true;
    live.model = QStringLiteral("opencode/perf");
    live.startedAt = QDateTime::currentMSecsSinceEpoch() - 3000;
    live.firstDeltaAt = live.startedAt + 400;
    live.generationMs = 1600;
    live.generationResumedAt = QDateTime::currentMSecsSinceEpoch() - 400;
    live.content = QString(240, QLatin1Char('z'));
    live.reasoning = QString(120, QLatin1Char('r'));
    live.outputChars = 360;
    w.live_.insert(QStringLiteral("perf-request"), live);
  }
  static void clearLive(MainWindow &w) { w.live_.clear(); }
  static void openSession(MainWindow &w, const QString &id) { w.openSession(id); }
  static Sidebar *sidebar(MainWindow &w) { return w.sidebar_; }
  static void seedSessions(MainWindow &w, const QString &workspace)
  {
    QVector<Session> &sessions = w.store_->sessions();
    sessions.clear();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    Session active;
    active.id = QStringLiteral("perf-active");
    active.title = QStringLiteral("Perf active thread");
    active.workspace = workspace;
    active.mode = QStringLiteral("agent");
    active.createdAt = now - 900000;
    active.updatedAt = now;
    for (int i = 0; i < 500; ++i) {
      Message message;
      message.id = QStringLiteral("perf-msg-%1").arg(i);
      message.role = (i % 2 == 0) ? QStringLiteral("user") : QStringLiteral("assistant");
      message.content = QStringLiteral("Message %1 ").arg(i) + QString(220, QLatin1Char('a'));
      message.createdAt = now - (500 - i) * 1000;
      if (message.isAssistant()) {
        message.usage = QJsonObject{{QStringLiteral("inputTokens"), 120.0},
                                    {QStringLiteral("outputTokens"), 80.0},
                                    {QStringLiteral("totalTokens"), 200.0},
                                    {QStringLiteral("costUsd"), 0.0001}};
        message.extra[QStringLiteral("model")] = QStringLiteral("opencode/perf");
        message.extra[QStringLiteral("timing")] =
            QJsonObject{{QStringLiteral("decodeMs"), 600.0}};
      }
      active.messages.append(message);
    }
    Message live;
    live.id = QStringLiteral("perf-live");
    live.role = QStringLiteral("assistant");
    live.createdAt = now;
    active.messages.append(live);
    sessions.append(active);

    for (int i = 0; i < 200; ++i) {
      Session chat;
      chat.id = QStringLiteral("perf-chat-%1").arg(i);
      chat.title = QStringLiteral("understand this project %1").arg(i);
      chat.workspace = workspace;
      chat.mode = QStringLiteral("agent");
      chat.createdAt = now - i * 1000 - 5000;
      chat.updatedAt = now - i * 1000;
      Message user;
      user.id = chat.id + QStringLiteral("-u");
      user.role = QStringLiteral("user");
      user.content = QString(32 * 1024, QLatin1Char('x')) + chat.title;
      user.createdAt = chat.createdAt;
      Message assistant;
      assistant.id = chat.id + QStringLiteral("-a");
      assistant.role = QStringLiteral("assistant");
      assistant.content = QString(32 * 1024, QLatin1Char('y')) + chat.title;
      assistant.createdAt = chat.updatedAt;
      assistant.usage = QJsonObject{{QStringLiteral("inputTokens"), 100.0},
                                    {QStringLiteral("outputTokens"), 50.0},
                                    {QStringLiteral("totalTokens"), 150.0},
                                    {QStringLiteral("costUsd"), 0.00005}};
      assistant.extra[QStringLiteral("model")] = QStringLiteral("opencode/perf");
      chat.messages = {user, assistant};
      sessions.append(chat);
    }
    w.activeSessionId_ = QStringLiteral("perf-active");
  }
  static void clearSessions(MainWindow &w) { w.store_->sessions().clear(); }
  static void appendChatMessage(MainWindow &w, const QString &id, const QString &text)
  {
    Session *session = w.store_->find(id);
    if (!session) return;
    Message message;
    message.id = id + QStringLiteral("-new");
    message.role = QStringLiteral("user");
    message.content = text;
    message.createdAt = QDateTime::currentMSecsSinceEpoch();
    session->messages.append(message);
    session->updatedAt = QDateTime::currentMSecsSinceEpoch();
  }
};

} // namespace lazycoder

class PerformanceTest : public QObject {
  Q_OBJECT
private slots:
  void largeSidebarAndComposerStaySmooth()
  {
    QTemporaryDir dataDir;
    QTemporaryDir workspace;
    QVERIFY(dataDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
    QSettings settings;
    const QVariant oldExpansion = settings.value(QStringLiteral("sidebar/projectExpansion"));
    const QVariant oldOrder = settings.value(QStringLiteral("sidebar/projectOrder"));
    const QVariant oldPinned = settings.value(QStringLiteral("sidebar/pinnedProjects"));
    settings.remove(QStringLiteral("sidebar/projectExpansion"));
    settings.remove(QStringLiteral("sidebar/projectOrder"));
    settings.remove(QStringLiteral("sidebar/pinnedProjects"));

    MainWindow window(workspace.path());
    window.resize(1280, 840);
    MainWindowPerfProbe::seedSessions(window, workspace.path());
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();

    // ---- Chat search cache: cold rebuild vs cached, invalidates on change
    MainWindowPerfProbe::setSearchActive(window, true);
    MainWindowPerfProbe::clearSearchCache(window);
    QElapsedTimer timer;
    timer.start();
    MainWindowPerfProbe::refreshNow(window);
    const qreal coldRefreshMs = timer.nsecsElapsed() / 1e6;
    QCOMPARE(MainWindowPerfProbe::searchCacheSize(window), 201);
    const QString beforeText =
        MainWindowPerfProbe::cachedSearchText(window, QStringLiteral("perf-chat-0"));
    QVERIFY(!beforeText.isEmpty());

    timer.restart();
    for (int i = 0; i < 10; ++i) MainWindowPerfProbe::refreshNow(window);
    const qreal cachedRefreshMs = timer.nsecsElapsed() / 1e6 / 10.0;
    qInfo("PERF sidebar cold %.2f ms, cached %.2f ms", coldRefreshMs, cachedRefreshMs);
    QVERIFY2(cachedRefreshMs < coldRefreshMs,
             qPrintable(QStringLiteral("cached %1 ms vs cold %2 ms").arg(cachedRefreshMs).arg(coldRefreshMs)));
    QVERIFY(cachedRefreshMs < 100.0);

    MainWindowPerfProbe::appendChatMessage(window, QStringLiteral("perf-chat-0"),
                                           QStringLiteral("fresh-needle-token"));
    MainWindowPerfProbe::refreshNow(window);
    const QString afterText =
        MainWindowPerfProbe::cachedSearchText(window, QStringLiteral("perf-chat-0"));
    QVERIFY(afterText.contains(QStringLiteral("fresh-needle-token")));
    QVERIFY(afterText != beforeText);

    // ---- Coalescing: a burst of refreshSidebar() calls costs one rebuild
    MainWindowPerfProbe::clearSearchCache(window);
    MainWindowPerfProbe::refreshNow(window); // warm cache
    timer.restart();
    for (int i = 0; i < 30; ++i) MainWindowPerfProbe::refreshQueued(window);
    const qreal burstQueueMs = timer.nsecsElapsed() / 1e6;
    QCoreApplication::processEvents();
    const qreal burstTotalMs = timer.nsecsElapsed() / 1e6;
    timer.restart();
    for (int i = 0; i < 30; ++i) MainWindowPerfProbe::refreshNow(window);
    const qreal uncoalescedMs = timer.nsecsElapsed() / 1e6;
    qInfo("PERF sidebar burst queued %.2f ms total %.2f ms vs 30 direct %.2f ms",
          burstQueueMs, burstTotalMs, uncoalescedMs);
    QVERIFY(burstQueueMs < 10.0);
    QVERIFY(burstTotalMs < uncoalescedMs);

    // ---- typing in the active chat search
    Sidebar *sidebar = MainWindowPerfProbe::sidebar(window);
    QVERIFY(sidebar);
    QLineEdit *search = nullptr;
    for (QLineEdit *edit : sidebar->findChildren<QLineEdit *>()) {
      if (edit->placeholderText().contains(QStringLiteral("Search"))) search = edit;
    }
    QVERIFY(search);
    timer.restart();
    const QString query = QStringLiteral("understand");
    for (int i = 1; i <= query.size(); ++i) {
      search->setText(query.left(i));
      QCoreApplication::processEvents();
    }
    const qreal typingPerKeyMs = timer.nsecsElapsed() / 1e6 / query.size();
    qInfo("PERF sidebar typing %.2f ms/key", typingPerKeyMs);
    QVERIFY(typingPerKeyMs < 100.0);
    search->clear();
    QCoreApplication::processEvents();

    // ---- live composer stats: uncached (old loop) vs cached finished totals
    MainWindowPerfProbe::setActiveSession(window, QStringLiteral("perf-active"));
    MainWindowPerfProbe::appendLive(window, QStringLiteral("perf-active"),
                                    QStringLiteral("perf-live"));
    timer.restart();
    for (int i = 0; i < 10; ++i) {
      MainWindowPerfProbe::resetComposerCache(window);
      MainWindowPerfProbe::updateStats(window);
    }
    const qreal uncachedStatsMs = timer.nsecsElapsed() / 1e6 / 10.0;
    MainWindowPerfProbe::resetComposerCache(window);
    MainWindowPerfProbe::updateStats(window);
    timer.restart();
    for (int i = 0; i < 50; ++i) MainWindowPerfProbe::updateStats(window);
    const qreal cachedStatsMs = timer.nsecsElapsed() / 1e6 / 50.0;
    qInfo("PERF composer stats uncached %.3f ms, cached %.3f ms", uncachedStatsMs,
          cachedStatsMs);
    QVERIFY2(cachedStatsMs < uncachedStatsMs,
             qPrintable(QStringLiteral("cached %1 vs uncached %2").arg(cachedStatsMs).arg(uncachedStatsMs)));
    QVERIFY(cachedStatsMs < 25.0);
    MainWindowPerfProbe::clearLive(window);

    // ---- 500-message thread: open, scroll top/bottom
    timer.restart();
    MainWindowPerfProbe::openSession(window, QStringLiteral("perf-active"));
    QCoreApplication::processEvents();
    const qreal openThreadMs = timer.nsecsElapsed() / 1e6;
    ThreadView *thread = window.findChild<ThreadView *>();
    QVERIFY(thread);
    QScrollBar *vbar = nullptr;
    for (QScrollBar *bar : thread->findChildren<QScrollBar *>()) {
      if (bar->orientation() == Qt::Vertical) { vbar = bar; break; }
    }
    QVERIFY(vbar);
    timer.restart();
    for (int i = 0; i < 10; ++i) {
      vbar->setValue(vbar->maximum());
      QCoreApplication::processEvents();
      vbar->setValue(0);
      QCoreApplication::processEvents();
    }
    const qreal scrollPairMs = timer.nsecsElapsed() / 1e6 / 10.0;
    qInfo("PERF thread 500 msgs open %.2f ms, scroll top/bottom %.2f ms", openThreadMs,
          scrollPairMs);
    QVERIFY(vbar->maximum() > 0);
    QVERIFY(scrollPairMs < 150.0);

    // Avoid writing the large synthetic store on teardown.
    MainWindowPerfProbe::setActiveSession(window, QString());
    window.hide();
    MainWindowPerfProbe::clearSessions(window);

    QSettings cleanup;
    if (oldExpansion.isValid()) cleanup.setValue(QStringLiteral("sidebar/projectExpansion"), oldExpansion);
    else cleanup.remove(QStringLiteral("sidebar/projectExpansion"));
    if (oldOrder.isValid()) cleanup.setValue(QStringLiteral("sidebar/projectOrder"), oldOrder);
    else cleanup.remove(QStringLiteral("sidebar/projectOrder"));
    if (oldPinned.isValid()) cleanup.setValue(QStringLiteral("sidebar/pinnedProjects"), oldPinned);
    else cleanup.remove(QStringLiteral("sidebar/pinnedProjects"));
  }
};

QTEST_MAIN(PerformanceTest)
#include "test_performance.moc"
