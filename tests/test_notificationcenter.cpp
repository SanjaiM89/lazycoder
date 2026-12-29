#include "ui/notificationcenter.h"

#include "team/TeamPage.h"
#include "ui/mainwindow.h"

#include <QAbstractButton>
#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace lazycoder;

class TestNotificationCenter : public QObject {
  Q_OBJECT
private slots:
  void stacksActionsDismissesExpiresAndRepositions()
  {
    QWidget host;
    host.resize(900, 620);
    host.setStyleSheet(QStringLiteral("background:#11151c;"));
    NotificationCenter center(&host);
    center.setAnchorMargin(18);
    center.reposition();
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    center.show();
    QTest::qWait(30);

    QSignalSpy actionSpy(&center, &NotificationCenter::actionTriggered);
    QSignalSpy dismissedSpy(&center, &NotificationCenter::dismissed);
    QSignalSpy clickSpy(&center, &NotificationCenter::clicked);

    const QString firstId = center.notify(QStringLiteral("Build finished"),
                                          QStringLiteral("Task completed successfully"),
                                          NotificationKind::Success,
                                          QStringLiteral("Open task"), QStringLiteral("task:abc"), 0);
    QVERIFY(!firstId.isEmpty());
    QCOMPARE(center.activeCount(), 1);
    QCOMPARE(center.notify(QStringLiteral("Build finished"),
                           QStringLiteral("Task completed successfully"),
                           NotificationKind::Success,
                           QStringLiteral("Open task"), QStringLiteral("task:abc"), 0),
             firstId);
    QCOMPARE(center.activeCount(), 1);

    auto *card = center.findChild<QWidget *>(QStringLiteral("notificationCard"));
    QVERIFY(card);
    QCOMPARE(card->property("title").toString(), QStringLiteral("Build finished"));
    QCOMPARE(card->property("kind").toString(), QStringLiteral("success"));
    QCOMPARE(card->property("actionId").toString(), QStringLiteral("task:abc"));
    QVERIFY(!center.testAttribute(Qt::WA_TransparentForMouseEvents));

    auto *action = card->findChild<QPushButton *>(QStringLiteral("notificationAction"));
    QVERIFY(action);
    const QPoint actionInCenter = action->mapTo(&center, action->rect().center());
    QCOMPARE(center.childAt(actionInCenter), static_cast<QWidget *>(action));
    auto *close = card->findChild<QAbstractButton *>(QStringLiteral("notificationClose"));
    QVERIFY(close);
    const QPoint closeInCenter = close->mapTo(&center, close->rect().center());
    QCOMPARE(center.childAt(closeInCenter), static_cast<QWidget *>(close));

    QVERIFY(center.geometry().right() == host.width() - 1);
    QVERIFY(center.geometry().top() == 0);
    QVERIFY(card->width() <= 400);
    QVERIFY(card->geometry().right() <= center.width() - 1);
    QTest::qWait(260);
    QVERIFY(center.grab().save(QStringLiteral("/tmp/opencode/notification-center-card.png")));

    QTest::mouseClick(action, Qt::LeftButton);
    QCOMPARE(actionSpy.count(), 1);
    QCOMPARE(actionSpy.at(0).at(0).toString(), QStringLiteral("task:abc"));
    QCOMPARE(center.activeCount(), 0);
    QTRY_VERIFY_WITH_TIMEOUT(center.findChildren<QWidget *>(QStringLiteral("notificationCard")).isEmpty(), 600);

    // Clicking the card body emits clicked(id); close button dismisses it.
    const QString secondId = center.notify(QStringLiteral("Heads up"),
                                           QStringLiteral("A background process stopped"),
                                           NotificationKind::Warning, {}, {}, 0);
    QTest::qWait(40);
    auto *secondCard = center.findChild<QWidget *>(QStringLiteral("notificationCard"));
    QVERIFY(secondCard);
    QTest::mouseClick(secondCard, Qt::LeftButton);
    QCOMPARE(clickSpy.count(), 1);
    QCOMPARE(clickSpy.at(0).at(0).toString(), secondId);
    auto *secondClose = secondCard->findChild<QAbstractButton *>(QStringLiteral("notificationClose"));
    QVERIFY(secondClose);
    QTest::mouseClick(secondClose, Qt::LeftButton);
    QCOMPARE(center.activeCount(), 0);
    QTRY_VERIFY_WITH_TIMEOUT(dismissedSpy.count() >= 1, 600);
    QCOMPARE(dismissedSpy.last().at(0).toString(), secondId);

    // Auto-dismiss after the timeout.
    const QString expiring = center.notify(QStringLiteral("Transient"),
                                           QStringLiteral("Should disappear"),
                                           NotificationKind::Info, {}, {}, 140);
    QCOMPARE(center.activeCount(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(center.activeCount() == 0, 1200);
    QTRY_VERIFY_WITH_TIMEOUT(dismissedSpy.count() >= 2, 600);
    QCOMPARE(dismissedSpy.last().at(0).toString(), expiring);
    QTRY_VERIFY_WITH_TIMEOUT(center.findChildren<QWidget *>(QStringLiteral("notificationCard")).isEmpty(), 800);

    // Maximum of four stacked cards, newest kept.
    for (int i = 0; i < 5; ++i) {
      center.notify(QStringLiteral("Notice %1").arg(i), QStringLiteral("Message %1").arg(i),
                    NotificationKind::Info, {}, {}, 0);
    }
    QCOMPARE(center.activeCount(), 4);
    QTRY_VERIFY_WITH_TIMEOUT([&] {
      for (QWidget *c : center.findChildren<QWidget *>(QStringLiteral("notificationCard"))) {
        if (c->property("title").toString() == QStringLiteral("Notice 0")) return false;
      }
      return true;
    }(), 800);
    QTest::qWait(40);
    QVERIFY(center.grab().save(QStringLiteral("/tmp/opencode/notification-center-stack.png")));

    // Narrow host: cards shrink to fit and stay anchored on the right.
    host.resize(360, 620);
    center.reposition();
    QVERIFY(center.width() <= host.width());
    QVERIFY(center.geometry().right() == host.width() - 1);
    for (QWidget *c : center.findChildren<QWidget *>(QStringLiteral("notificationCard"))) {
      QVERIFY2(c->width() <= center.width(),
               qPrintable(QStringLiteral("card=%1 center=%2 host=%3 title=%4")
                              .arg(c->width()).arg(center.width()).arg(host.width())
                              .arg(c->property("title").toString())));
    }
    center.clearAll();
    QCOMPARE(center.activeCount(), 0);
    host.hide();
  }

  void mainWindowUsesInAppWhenOpenAndOsWhenHidden()
  {
    QTemporaryDir profile;
    QTemporaryDir workspace;
    QVERIFY(profile.isValid());
    QVERIFY(workspace.isValid());
    const QByteArray previous = qgetenv("LAZYCODER_USER_DATA");
    qputenv("LAZYCODER_USER_DATA", profile.path().toUtf8());
    {
      MainWindow window(workspace.path());
      window.resize(1280, 820);
      window.show();
      QVERIFY(QTest::qWaitForWindowExposed(&window));
      auto *center = window.findChild<NotificationCenter *>();
      QVERIFY(center);
      QCOMPARE(center->activeCount(), 0);

      window.notifyUser(QStringLiteral("Team Mode"), QStringLiteral("Project finished"),
                        QStringLiteral("bot"), QStringLiteral("Open team chat"),
                        QStringLiteral("team:chat"), 0, true);
      QCOMPARE(center->activeCount(), 1);
      auto *card = center->findChild<QWidget *>(QStringLiteral("notificationCard"));
      QVERIFY(card);
      QVERIFY(card->isVisible());
      QCOMPARE(card->property("kind").toString(), QStringLiteral("bot"));
      auto *action = card->findChild<QPushButton *>(QStringLiteral("notificationAction"));
      QVERIFY(action);
      QTest::mouseClick(action, Qt::LeftButton);
      QCOMPARE(center->activeCount(), 0);
      TeamPage *teamPage = nullptr;
      for (QWidget *widget : window.findChildren<QWidget *>()) {
        if (auto *candidate = dynamic_cast<TeamPage *>(widget)) {
          teamPage = candidate;
          break;
        }
      }
      QVERIFY(teamPage);
      QTRY_VERIFY_WITH_TIMEOUT(teamPage->isVisible(), 1500);

      // While hidden the custom component is not used; OS notification path runs.
      const int beforeHide = center->activeCount();
      window.hide();
      QTest::qWait(30);
      window.notifyUser(QStringLiteral("Background"), QStringLiteral("Window hidden"),
                        QStringLiteral("info"), {}, {}, 0, true);
      QTest::qWait(40);
      QCOMPARE(center->activeCount(), beforeHide);

      // Minimized windows also take the OS notification path.
      window.show();
      QTest::qWait(30);
      window.showMinimized();
      QTest::qWait(60);
      if (window.isMinimized()) {
        window.notifyUser(QStringLiteral("Background"), QStringLiteral("Window minimized"),
                          QStringLiteral("info"), {}, {}, 0, true);
        QTest::qWait(40);
        QCOMPARE(center->activeCount(), beforeHide);
      }
      window.showNormal();
      QTest::qWait(30);
      window.hide();
    }
    if (previous.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
    else qputenv("LAZYCODER_USER_DATA", previous);
  }
};

QTEST_MAIN(TestNotificationCenter)
#include "test_notificationcenter.moc"
