#include "core/conversationstore.h"
#include "platform/usageservice.h"
#include "ui/mainwindow.h"
#include "ui/usageoverlay.h"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QDateTime>
#include <QJsonObject>
#include <QLabel>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace lazycoder;

class TestUsageOverlay : public QObject {
  Q_OBJECT
private slots:
  void rendersEmptyAndPopulatedSummaries()
  {
    UsageOverlay overlay;
    overlay.resize(1200, 800);
    overlay.show();
    QVERIFY(QTest::qWaitForWindowExposed(&overlay));
    overlay.setSummary(UsageSummary{});
    QTest::qWait(40);

    UsageSummary summary;
    summary.days = 7;
    summary.resolution = QStringLiteral("day");
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (int i = 0; i < 7; ++i) {
      UsageSeriesBucket bucket;
      bucket.start = now - (6 - i) * 86400000LL;
      bucket.values.insert(QStringLiteral("lazycoder"), (i + 1) * 1000);
      bucket.values.insert(QStringLiteral("claude"), (i + 1) * 250);
      summary.series.append(bucket);
    }
    summary.totals.tokens = 35000;
    summary.totals.input = 10000;
    summary.totals.cacheRead = 15000;
    summary.totals.cacheWrite = 2000;
    summary.totals.output = 8000;
    summary.totals.sessions = 4;
    summary.totals.costUsd = 1.23;
    summary.providers.append({QStringLiteral("lazycoder"), 2, 28000, 0.98, 0.8, 0.8});
    summary.providers.append({QStringLiteral("claude"), 2, 7000, 0.25, 0.2, 0.2});
    summary.models.append({QStringLiteral("lazycoder"), QStringLiteral("deepseek-v4.1-flash"),
                           2, 28000, 0.98, 0.8});
    summary.models.append({QStringLiteral("claude"), QStringLiteral("claude-sonnet-4-5"),
                           2, 7000, 0.25, 0.2});
    summary.sources.append({QStringLiteral("lazycoder"), QStringLiteral("LazyCode"), true, 2, QString()});
    overlay.setSummary(summary);
    overlay.setLoading(false);
    QTest::qWait(60);
    QVERIFY(overlay.grab().save(QStringLiteral("/tmp/opencode/usage-overlay.png")));
  }

  void streamsPendingStatusAndRefresh()
  {
    UsageOverlay overlay;
    overlay.resize(1200, 800);
    overlay.show();
    QVERIFY(QTest::qWaitForWindowExposed(&overlay));
    auto *status = overlay.findChild<QLabel *>(QStringLiteral("usageStatusLabel"));
    QVERIFY(status);

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    UsageSummary summary;
    summary.days = 1;
    summary.from = now - 86400000LL;
    summary.to = now;
    summary.resolution = QStringLiteral("hour");
    for (int i = 0; i < 24; ++i) {
      UsageSeriesBucket bucket;
      bucket.start = summary.from + i * 3600000LL;
      bucket.values.insert(QStringLiteral("lazycoder"), i == 22 ? 1000 : 0);
      summary.series.append(bucket);
    }
    summary.totals.tokens = 1000;
    summary.totals.input = 500;
    summary.totals.cacheRead = 300;
    summary.totals.output = 200;
    summary.totals.sessions = 1;
    summary.totals.costUsd = 0.1;
    summary.providers.append({QStringLiteral("lazycoder"), 1, 1000, 0.1, 1, 1});
    summary.models.append({QStringLiteral("lazycoder"), QStringLiteral("deepseek-v4.1-flash"),
                           1, 1000, 0.1, 1});
    summary.sources.append(
        {QStringLiteral("lazycoder"), QStringLiteral("LazyCode"), true, 1, QString(), false});
    summary.sources.append(
        {QStringLiteral("claude"), QStringLiteral("Claude Code"), true, 0, QString(), true});
    summary.sources.append(
        {QStringLiteral("opencode"), QStringLiteral("OpenCode"), true, 0, QString(), true});
    overlay.setSummary(summary);
    overlay.setLoading(true);
    QTest::qWait(60);
    QVERIFY(status->text().contains(QStringLiteral("Scanning 2 providers")));
    QVERIFY(overlay.grab().save(QStringLiteral("/tmp/opencode/usage-overlay-pending.png")));

    // Claude streams in first while OpenCode is still scanning.
    summary.sources[1].pending = false;
    summary.providers.append({QStringLiteral("claude"), 1, 500, 0.05, 0.33, 0.33});
    summary.models.append(
        {QStringLiteral("claude"), QStringLiteral("claude-sonnet-4-5"), 1, 500, 0.05, 0.33});
    summary.series[22].values.insert(QStringLiteral("claude"), 500);
    summary.totals.tokens = 1500;
    summary.totals.input = 750;
    summary.totals.cacheRead = 450;
    summary.totals.output = 300;
    summary.totals.sessions = 2;
    summary.totals.costUsd = 0.15;
    overlay.setSummary(summary);
    overlay.setLoading(true);
    QTest::qWait(40);
    QVERIFY(status->text().contains(QStringLiteral("Scanning 1 provider")));

    summary.sources[2].pending = false;
    summary.sources[2].available = false;
    summary.sources[2].note = QStringLiteral("No OpenCode data");
    overlay.setSummary(summary);
    overlay.setLoading(false);
    QTest::qWait(40);
    QCOMPARE(status->text(), QStringLiteral("Updated just now"));

    QSignalSpy spy(&overlay, &UsageOverlay::refreshRequested);
    auto *refresh = overlay.findChild<QAbstractButton *>(QStringLiteral("usageRefreshButton"));
    QVERIFY(refresh);
    refresh->click();
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.takeFirst().at(0).toInt(), 1);
  }

  void rendersSubscriptionLimitsAndApiKeyCredits()
  {
    UsageOverlay overlay;
    overlay.resize(1200, 900);
    overlay.show();
    QVERIFY(QTest::qWaitForWindowExposed(&overlay));

    UsageSummary summary;
    summary.days = 7;
    summary.resolution = QStringLiteral("day");
    summary.to = QDateTime::currentMSecsSinceEpoch();
    summary.from = summary.to - 7 * 86400000LL;
    summary.totals.tokens = 5000;
    summary.totals.costUsd = 1.23;
    summary.totals.costKnown = true;
    summary.totals.sessions = 2;
    summary.providers.append({QStringLiteral("opencode"), 2, 5000, 1.23, 1.0, 1.0, true, false});
    summary.sources.append(
        {QStringLiteral("opencode"), QStringLiteral("OpenCode"), true, 2, QString(), false});
    overlay.setSummary(summary);

    ProviderLimitInfo claude;
    claude.provider = QStringLiteral("claude");
    claude.label = QStringLiteral("Claude Code");
    claude.billing = QStringLiteral("subscription");
    claude.plan = QStringLiteral("Max");
    claude.windows = {{QStringLiteral("five_hour"), QStringLiteral("5-hour limit"), 33.0,
                       QDateTime::currentMSecsSinceEpoch() + 7200000, QStringLiteral("ok")},
                      {QStringLiteral("seven_day"), QStringLiteral("Weekly limit"), 13.0,
                       QDateTime::currentMSecsSinceEpoch() + 86400000, QStringLiteral("ok")},
                      {QStringLiteral("monthly"), QStringLiteral("Monthly credits"), 25.0, 0,
                       QStringLiteral("ok")}};
    overlay.setLimitInfo(claude);
    ProviderLimitInfo antigravity;
    antigravity.provider = QStringLiteral("antigravity");
    antigravity.label = QStringLiteral("Antigravity");
    antigravity.billing = QStringLiteral("subscription");
    antigravity.plan = QStringLiteral("Gemini Models");
    antigravity.windows = {{QStringLiteral("weekly"), QStringLiteral("Weekly limit"), 75.0,
                            QDateTime::currentMSecsSinceEpoch() + 172800000, QStringLiteral("ok")},
                           {QStringLiteral("5h"), QStringLiteral("5-hour limit"), 0.0,
                            QDateTime::currentMSecsSinceEpoch() + 3600000, QStringLiteral("ok")}};
    overlay.setLimitInfo(antigravity);
    ProviderLimitInfo codex;
    codex.provider = QStringLiteral("codex");
    codex.label = QStringLiteral("Codex");
    codex.billing = QStringLiteral("subscription");
    codex.plan = QStringLiteral("Plus");
    codex.windows = {{QStringLiteral("primary"), QStringLiteral("5-hour limit"), 9.0,
                      QDateTime::currentMSecsSinceEpoch() + 1800000, QStringLiteral("ok")},
                     {QStringLiteral("secondary"), QStringLiteral("Weekly limit"), 42.0,
                      QDateTime::currentMSecsSinceEpoch() + 300000000, QStringLiteral("ok")}};
    overlay.setLimitInfo(codex);
    ProviderLimitInfo opencode;
    opencode.provider = QStringLiteral("opencode");
    opencode.label = QStringLiteral("OpenCode");
    opencode.billing = QStringLiteral("api-key");
    opencode.note = QStringLiteral("API key \u00b7 pay-as-you-go credits");
    overlay.setLimitInfo(opencode);
    overlay.setLimitsPending(false);
    QTest::qWait(80);

    bool foundTitle = false;
    bool foundCredits = false;
    for (QLabel *label : overlay.findChildren<QLabel *>()) {
      if (label->text() == QStringLiteral("Subscription limits")) foundTitle = true;
      if (label->text().contains(QStringLiteral("credits \u00b7 past 7 days"))) foundCredits = true;
    }
    QVERIFY(foundTitle);
    QVERIFY(foundCredits);
    QVERIFY(overlay.grab().save(QStringLiteral("/tmp/opencode/usage-limits.png")));
  }

  void mainWindowOpenUsageDoesNotCrash()
  {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    MainWindow window(workspace.path());
    window.resize(1400, 900);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.openUsage();
    QTest::qWait(50);
    auto *overlay = window.findChild<UsageOverlay *>();
    QVERIFY(overlay);
    auto *status = overlay->findChild<QLabel *>(QStringLiteral("usageStatusLabel"));
    QVERIFY(status);
    QVERIFY(!status->text().isEmpty());
    QTest::qWait(2500);
    window.hide();
  }
};

QTEST_MAIN(TestUsageOverlay)
#include "test_usageoverlay.moc"
