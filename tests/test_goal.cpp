#include <QTemporaryDir>
#include <QTest>
#include "team/Goal.h"
using namespace lazycoder::team;
class GoalTest : public QObject {
  Q_OBJECT
private slots:
  void saveLoad() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    GoalSpec g; g.text=QStringLiteral("goal"); g.target=0.99;
    QString path = dir.path() + QStringLiteral("/goal.json");
    QVERIFY(saveGoal(path,g));
    GoalSpec g2; QVERIFY(loadGoal(path,&g2));
    QCOMPARE(g2.target, 0.99);
    QCOMPARE(g2.text, QStringLiteral("goal"));
  }
};
QTEST_MAIN(GoalTest)
#include "test_goal.moc"
