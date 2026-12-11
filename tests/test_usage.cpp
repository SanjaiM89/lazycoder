#include "platform/usageservice.h"
#include "core/conversationstore.h"

#include <QtTest>
#include <QTemporaryDir>

using namespace lazycoder;

class TestUsage : public QObject {
  Q_OBJECT
  QTemporaryDir envDir_;

private slots:
  void init()
  {
    // Isolate collectors from the developer machine's real agent data.
    QVERIFY(envDir_.isValid());
    qputenv("CLAUDE_CONFIG_DIR", envDir_.filePath(QStringLiteral("claude")).toUtf8());
    qputenv("OPENCODE_BIN", QByteArrayLiteral("/nonexistent/opencode"));
    qputenv("XDG_DATA_HOME", envDir_.filePath(QStringLiteral("share")).toUtf8());
  }

  void emptySourcesComputeZeroSummary()
  {
    QTemporaryDir dir;
    ConversationStore store(dir.path());
    UsageService service(&store);

    const auto own = service.snapshotOwn(90);
    QCOMPARE(own.sessions, 0);
    QVERIFY(own.records.isEmpty());

    const UsageSummary summary = service.computeSummary(90, own);
    QCOMPARE(summary.days, 90);
    QCOMPARE(summary.resolution, QStringLiteral("day"));
    QCOMPARE(summary.series.size(), 91); // start-aligned bucket + 90 days
    QCOMPARE(summary.totals.tokens, 0);
    QCOMPARE(summary.totals.sessions, 0);
    QVERIFY(summary.models.isEmpty());
  }

  void ownSnapshotPicksUpSessionUsage()
  {
    QTemporaryDir dir;
    ConversationStore store(dir.path());
    UsageService service(&store);

    const QString id = store.create(QStringLiteral("Task"), QString(), QStringLiteral("agent")).id;
    Message message;
    message.role = QStringLiteral("assistant");
    message.createdAt = QDateTime::currentMSecsSinceEpoch();
    message.usage = QJsonObject{{QStringLiteral("inputTokens"), 1000.0},
                                {QStringLiteral("outputTokens"), 200.0},
                                {QStringLiteral("cacheReadTokens"), 300.0}};
    store.append(id, message);
    // append() persisted a copy; mutate the stored usage in place via a
    // fresh append with usage is already covered - snapshot reads the store.
    const auto own = service.snapshotOwn(1);
    QCOMPARE(own.records.size(), 1);
    QCOMPARE(own.sessions, 1);
    QCOMPARE(own.records.first().totalTokens, 1200); // uncached 700 + cached 300 + output 200
    QCOMPARE(own.records.first().cachedInputTokens, 300);
    QCOMPARE(own.records.first().uncachedInputTokens, 700);
  }

  void windowSnapsToSupportedDays()
  {
    QCOMPARE(UsageService::snapDays(1), 1);
    QCOMPARE(UsageService::snapDays(7), 7);
    QCOMPARE(UsageService::snapDays(30), 30);
    QCOMPARE(UsageService::snapDays(90), 90);
    QCOMPARE(UsageService::snapDays(3), 1);
    QCOMPARE(UsageService::snapDays(-5), 1);
  }
};

QTEST_MAIN(TestUsage)
#include "test_usage.moc"
