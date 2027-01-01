#include "core/usagelimit.h"

#include <QtTest>
#include <QDateTime>
#include <QTimeZone>

using namespace lazycoder;

namespace {

qint64 ist(int hour, int minute)
{
  return QDateTime(QDate(2026, 12, 19), QTime(hour, minute), QTimeZone("Asia/Calcutta"))
      .toMSecsSinceEpoch();
}

} // namespace

class TestUsageLimit : public QObject {
  Q_OBJECT
private slots:
  void durationFromQuotaMessage()
  {
    const qint64 now = ist(11, 30);
    const UsageLimitInfo info = parseUsageLimit(
        QStringLiteral("Individual quota reached. Please upgrade your subscription to increase "
                       "your limits. Resets in 20m46s."),
        now);
    QVERIFY(info.limited);
    QCOMPARE(info.resetAtMs, now + (20 * 60 + 46) * 1000);
  }

  void clockTimeWithTimezone()
  {
    const qint64 now = ist(11, 30);
    const UsageLimitInfo info = parseUsageLimit(
        QStringLiteral("Usage limit reached. Retry after 11:52 AM (Asia/Calcutta)."), now);
    QVERIFY(info.limited);
    QCOMPARE(info.resetAtMs, ist(11, 52));
  }

  void clockTimeRollsToTomorrow()
  {
    const qint64 now = ist(23, 30);
    const UsageLimitInfo info = parseUsageLimit(
        QStringLiteral("Usage limit reached. Retry after 11:52 AM (Asia/Calcutta)."), now);
    QVERIFY(info.limited);
    QCOMPARE(info.resetAtMs, ist(11, 52) + 24 * 3600 * 1000);
  }

  void retryAfterSecondsInJson()
  {
    const qint64 now = ist(11, 30);
    const UsageLimitInfo info = parseUsageLimit(
        QStringLiteral("{\"error\":\"rate limit\",\"retry_after\":900}"), now);
    QVERIFY(info.limited);
    QCOMPARE(info.resetAtMs, now + 900 * 1000);
  }

  void providerWindowMessage()
  {
    const qint64 now = ist(11, 30);
    const UsageLimitInfo info = parseUsageLimit(
        QStringLiteral("Free model limit reached: 100000 tokens per 60 seconds per account "
                       "(request id: 202701011125131397551558268d9d693OBQL04)"),
        now);
    QVERIFY(info.limited);
    QCOMPARE(info.resetAtMs, now + 60 * 1000);
  }

  void limitWithoutResetTime()
  {
    const UsageLimitInfo info = parseUsageLimit(
        QStringLiteral("Free usage limit reached. Connect a provider or subscribe to increase "
                       "your limits."),
        ist(11, 30));
    QVERIFY(info.limited);
    QCOMPARE(info.resetAtMs, qint64(0));
  }

  void ordinaryErrorsAreNotLimits()
  {
    QVERIFY(!parseUsageLimit(QStringLiteral("Network unreachable"), ist(11, 30)).limited);
    QVERIFY(!parseUsageLimit(QStringLiteral("Tool failed: exit code 1"), ist(11, 30)).limited);
  }

  void resetDescription()
  {
    const qint64 now = ist(11, 30);
    QVERIFY(usageResetDescription(0, now).contains(QStringLiteral("unavailable")));
    QVERIFY(usageResetDescription(now - 1000, now).contains(QStringLiteral("passed")));
    QCOMPARE(usageResetDescription(ist(11, 52), now), QStringLiteral("Resets 11:52 AM"));
  }
};

QTEST_MAIN(TestUsageLimit)
#include "test_usagelimit.moc"
