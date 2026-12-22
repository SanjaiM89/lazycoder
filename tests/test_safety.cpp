#include <QTest>
#include "team/Interfaces.h"
using namespace lazycoder;
class SafetyTest : public QObject {
  Q_OBJECT
private slots:
  void guard() {
    QVERIFY(PAPER_TRADING_ONLY);
    QVERIFY(goalMentionsLiveTrading(QStringLiteral("start live trading now")));
    QVERIFY(!goalMentionsLiveTrading(QStringLiteral("paper trade only")));
  }
};
QTEST_MAIN(SafetyTest)
#include "test_safety.moc"
