#include "agent/goal.h"

#include <QtTest>

using namespace lazycoder;

class TestGoal : public QObject {
  Q_OBJECT
private slots:
  void matchesMarkerVariants()
  {
    QCOMPARE(matchGoalMarker(QStringLiteral("GOAL: Ship the native build")),
             QStringLiteral("Ship the native build"));
    QCOMPARE(matchGoalMarker(QStringLiteral("**Goal:** Fix the parser")),
             QStringLiteral("Fix the parser"));
    QCOMPARE(matchGoalMarker(QStringLiteral("- goal: tidy the docs")),
             QStringLiteral("tidy the docs"));
    QCOMPARE(matchGoalMarker(QStringLiteral("Goal： 中文目标")), QStringLiteral("中文目标"));
    QVERIFY(matchGoalMarker(QStringLiteral("Here is the plan")).isEmpty());
    QVERIFY(matchGoalMarker(QStringLiteral("GOAL:")).isEmpty());
  }

  void gateSwallowsMarkerLine()
  {
    QStringList objectives;
    GoalMarkerGate gate([&](const QString &objective) { objectives << objective; });
    QCOMPARE(gate.push(QStringLiteral("GOAL: native re")), QString());
    QCOMPARE(gate.push(QStringLiteral("write\nHello")), QStringLiteral("Hello"));
    QCOMPARE(objectives.size(), 1);
    QCOMPARE(objectives.first(), QStringLiteral("native rewrite"));
    // After the decision everything passes through untouched.
    QCOMPARE(gate.push(QStringLiteral(" world")), QStringLiteral(" world"));
  }

  void gatePassesOrdinaryFirstLine()
  {
    GoalMarkerGate gate;
    QCOMPARE(gate.push(QStringLiteral("A normal answer")), QString());
    QCOMPARE(gate.push(QStringLiteral("\nsecond line")), QStringLiteral("A normal answer\nsecond line"));
  }

  void gateFlushesShortReply()
  {
    GoalMarkerGate gate;
    QCOMPARE(gate.push(QStringLiteral("short")), QString());
    QCOMPARE(gate.flush(), QStringLiteral("short"));
  }

  void stripsCompleteMarker()
  {
    QString done = QStringLiteral("All mapped.\n\nGOAL_COMPLETE");
    QVERIFY(stripGoalCompleteMarker(done));
    QCOMPARE(done, QStringLiteral("All mapped."));

    QString only = QStringLiteral("GOAL_COMPLETE");
    QVERIFY(stripGoalCompleteMarker(only));
    QVERIFY(only.isEmpty());

    QString plain = QStringLiteral("No marker here");
    QVERIFY(!stripGoalCompleteMarker(plain));
    QCOMPARE(plain, QStringLiteral("No marker here"));
  }

  void blockedCodeDerivation()
  {
    QCOMPARE(goalBlockedCode(QStringLiteral("round-limit: reached 8 rounds.")),
             QStringLiteral("round-limit"));
    QCOMPARE(goalBlockedCode(QStringLiteral("queue-failed: could not start.")),
             QStringLiteral("queue-failed"));
    QCOMPARE(goalBlockedCode(QStringLiteral("The API is down and nothing works")),
             QStringLiteral("model-reported"));
    QCOMPARE(goalBlockedCode(QStringLiteral("Blocked.")), QStringLiteral("model-reported"));
  }

  void stripsLeadingMarker()
  {
    QCOMPARE(stripGoalMarker(QStringLiteral("GOAL: do it\nActual text")), QStringLiteral("Actual text"));
    QCOMPARE(stripGoalMarker(QStringLiteral("No marker")), QStringLiteral("No marker"));
  }
};

QTEST_MAIN(TestGoal)
#include "test_goal.moc"
