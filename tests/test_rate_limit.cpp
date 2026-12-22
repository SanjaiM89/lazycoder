#include <QTest>
#include "team/Interfaces.h"
using namespace lazycoder;
class RateLimitTest : public QObject {
  Q_OBJECT
private slots:
  void backoff() {
    QCOMPARE(rateLimitBackoffSeconds(0), 5);
    QCOMPARE(rateLimitBackoffSeconds(1), 15);
    QCOMPARE(rateLimitBackoffSeconds(2), 60);
    QCOMPARE(rateLimitBackoffSeconds(3), 300);
    QCOMPARE(rateLimitBackoffSeconds(99), 300);
  }
};
QTEST_MAIN(RateLimitTest)
#include "test_rate_limit.moc"
