#include <QTest>
#include "team/Goal.h"
using namespace lazycoder::team;
class SuccessTest : public QObject {
  Q_OBJECT
private slots:
  void needsAllWindows() {
    QVERIFY(goalReached(true, 0.995, 0.99));
    QVERIFY(!goalReached(false, 0.995, 0.99));
    QVERIFY(!goalReached(true, 0.98, 0.99));
  }
};
QTEST_MAIN(SuccessTest)
#include "test_success.moc"
