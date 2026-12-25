#include "ui/splitarea.h"

#include <QLabel>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QtTest>

using namespace lazycoder;

class TestSplitArea : public QObject {
  Q_OBJECT
private slots:
  void limitByWidth()
  {
    QCOMPARE(SplitArea::maxPanesForWidth(0), 1);
    QCOMPARE(SplitArea::maxPanesForWidth(419), 1);
    QCOMPARE(SplitArea::maxPanesForWidth(420), 1);
    QCOMPARE(SplitArea::maxPanesForWidth(840), 2);
    QCOMPARE(SplitArea::maxPanesForWidth(1260), 3);
    QCOMPARE(SplitArea::maxPanesForWidth(3000), 3);
  }

  void oneTabPerSessionAndFocus()
  {
    SplitArea area;
    area.setResponsive(false);
    area.resize(1400, 700);
    QLabel *a = new QLabel(QStringLiteral("a"));
    QLabel *b = new QLabel(QStringLiteral("b"));
    QVERIFY(area.openTab(QStringLiteral("s1"), QStringLiteral("One"), a));
    QVERIFY(!area.openTab(QStringLiteral("s1"), QStringLiteral("One again"), a));
    QVERIFY(area.openTab(QStringLiteral("s2"), QStringLiteral("Two"), b));
    QCOMPARE(area.paneCount(), 1);
    QCOMPARE(area.sessionIds().size(), 2);
    QCOMPARE(area.currentSessionId(), QString(QStringLiteral("s2")));
    QVERIFY(area.focusSession(QStringLiteral("s1")));
    QCOMPARE(area.currentSessionId(), QString(QStringLiteral("s1")));
    QCOMPARE(area.groupAt(0)->stack()->currentWidget(), a);
  }

  void splitUpToThreeAndNeverClosesOnNarrow()
  {
    SplitArea area;
    area.setResponsive(false);
    area.resize(1400, 700);
    QLabel *a = new QLabel(QStringLiteral("a"));
    QLabel *b = new QLabel(QStringLiteral("b"));
    QLabel *c = new QLabel(QStringLiteral("c"));
    area.openTab(QStringLiteral("s1"), QStringLiteral("One"), a);
    area.openTab(QStringLiteral("s2"), QStringLiteral("Two"), b);
    area.openTab(QStringLiteral("s3"), QStringLiteral("Three"), c);
    QVERIFY(area.splitSession(QStringLiteral("s1")));
    QCOMPARE(area.paneCount(), 2);
    QVERIFY(area.splitSession(QStringLiteral("s2")));
    QCOMPARE(area.paneCount(), 3);
    QVERIFY(!area.splitSession(QStringLiteral("s3"))); // max 3
    QCOMPARE(area.paneCount(), 3);
    QCOMPARE(area.sessionIds().size(), 3);

    QSignalSpy closed(&area, &SplitArea::sessionClosed);
    area.setMaxPanes(1);
    QCOMPARE(area.paneCount(), 1);
    QCOMPARE(area.sessionIds().size(), 3);
    QCOMPARE(closed.count(), 0);
  }

  void dragMoveTabBetweenPanesAndReorder()
  {
    SplitArea area;
    area.setResponsive(false);
    area.resize(1400, 700);
    QLabel *a = new QLabel(QStringLiteral("a"));
    QLabel *b = new QLabel(QStringLiteral("b"));
    QLabel *c = new QLabel(QStringLiteral("c"));
    area.openTab(QStringLiteral("s1"), QStringLiteral("One"), a);
    area.openTab(QStringLiteral("s2"), QStringLiteral("Two"), b);
    area.openTab(QStringLiteral("s3"), QStringLiteral("Three"), c);
    QVERIFY(area.splitSession(QStringLiteral("s2")));
    PaneGroup *left = area.groupForSession(QStringLiteral("s1"));
    PaneGroup *right = area.groupForSession(QStringLiteral("s2"));
    QVERIFY(left && right && left != right);
    QVERIFY(area.moveTab(QStringLiteral("s3"), left, 0));
    QCOMPARE(area.groupForSession(QStringLiteral("s3")), left);
    QCOMPARE(left->sessionIds().first(), QString(QStringLiteral("s3")));
    QVERIFY(area.moveTab(QStringLiteral("s2"), left, 0));
    QCOMPARE(area.paneCount(), 1); // empty right pane cleaned up
    QCOMPARE(area.sessionIds().size(), 3);
  }

  void closeDoesNotAffectOtherTabs()
  {
    SplitArea area;
    area.setResponsive(false);
    area.resize(1400, 700);
    QLabel *a = new QLabel(QStringLiteral("a"));
    QLabel *b = new QLabel(QStringLiteral("b"));
    area.openTab(QStringLiteral("s1"), QStringLiteral("One"), a);
    area.openTab(QStringLiteral("s2"), QStringLiteral("Two"), b);
    QVERIFY(area.closeTab(QStringLiteral("s1")));
    QCOMPARE(area.sessionIds(), QStringList{QStringLiteral("s2")});
    QCOMPARE(area.paneCount(), 1);
  }

  void resizeResponsiveMerges()
  {
    SplitArea area;
    area.resize(1400, 700);
    area.show();
    QCoreApplication::processEvents();
    QLabel *a = new QLabel(QStringLiteral("a"));
    QLabel *b = new QLabel(QStringLiteral("b"));
    QLabel *c = new QLabel(QStringLiteral("c"));
    area.openTab(QStringLiteral("s1"), QStringLiteral("One"), a);
    area.openTab(QStringLiteral("s2"), QStringLiteral("Two"), b);
    area.openTab(QStringLiteral("s3"), QStringLiteral("Three"), c);
    QVERIFY(area.splitSession(QStringLiteral("s1")));
    QVERIFY(area.splitSession(QStringLiteral("s2")));
    QCOMPARE(area.paneCount(), 3);
    area.resize(500, 500);
    QCoreApplication::processEvents();
    QCOMPARE(area.paneCount(), 1);
    QCOMPARE(area.sessionIds().size(), 3);
  }
};

QTEST_MAIN(TestSplitArea)
#include "test_splitarea.moc"
