#include "platform/usageservice.h"
#include "core/conversationstore.h"
#include "ui/usageoverlay.h"

#include <algorithm>

#include <QDateTime>
#include <QDir>
#include <QSqlDatabase>
#include <QSqlQuery>

#include <QtTest>
#include <qtest_widgets.h>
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
    qputenv("LAZYCODER_ANTIGRAVITY_ROOTS", envDir_.filePath(QStringLiteral("antigravity")).toUtf8());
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

  // T3-style hover: pointer x snaps to the nearest bucket index.
  void chartHoverSnapsToNearestBucket()
  {
    UsageChart chart;
    chart.resize(760, 220);
    chart.show();
    QVERIFY(QTest::qWaitForWindowExposed(&chart));

    UsageChart::Series a;
    a.name = QStringLiteral("LazyCoder");
    a.color = QColor(QStringLiteral("#4d9c61"));
    a.values = {10, 20, 30, 40, 50, 60, 70};
    UsageChart::Series b;
    b.name = QStringLiteral("OpenCode");
    b.color = QColor(QStringLiteral("#5b9bbd"));
    b.values = {70, 60, 50, 40, 30, 20, 10};
    chart.setData({QStringLiteral("Dec 6"), QStringLiteral("Dec 7"), QStringLiteral("Dec 8"),
                   QStringLiteral("Dec 9"), QStringLiteral("Dec 10"), QStringLiteral("Dec 11"),
                   QStringLiteral("Dec 12")},
                  {a, b});
    QCOMPARE(chart.hoveredIndex(), -1);

    // Plot geometry: left=44, right=6 -> inner width 710 over 7 buckets.
    QTest::mouseMove(&chart, QPoint(44, 100));
    QCOMPARE(chart.hoveredIndex(), 0);
    QTest::mouseMove(&chart, QPoint(44 + 3 * 710 / 6, 100));
    QCOMPARE(chart.hoveredIndex(), 3);
    QTest::mouseMove(&chart, QPoint(754, 100)); // right edge clamps
    QCOMPARE(chart.hoveredIndex(), 6);
    QTest::mouseMove(&chart, QPoint(0, 100)); // left of plot clamps
    QCOMPARE(chart.hoveredIndex(), 0);
  }

  // Antigravity collector: a synthetic conversation DB whose gen_metadata
  // blob carries one generation usage record must surface as tokens.
  void antigravityCollectorReadsProtobufUsage()
  {
    const auto varint = [](QByteArray &out, quint64 value) {
      do {
        quint64 byte = value & 127;
        value >>= 7;
        if (value) byte |= 128;
        out.append(char(byte));
      } while (value);
    };
    const auto fieldVarint = [&](QByteArray &out, int field, quint64 value) {
      varint(out, quint64(field << 3));
      varint(out, value);
    };
    const auto fieldBytes = [&](QByteArray &out, int field, const QByteArray &payload) {
      varint(out, quint64(field << 3 | 2));
      varint(out, payload.size());
      out += payload;
    };

    QByteArray usage;
    fieldVarint(usage, 1, 999); // model id
    fieldVarint(usage, 2, 100); // uncached input
    fieldVarint(usage, 3, 10); // output
    fieldVarint(usage, 4, 5); // cache creation
    fieldVarint(usage, 5, 50); // cached input
    fieldVarint(usage, 9, 4); // reasoning-ish

    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    QByteArray timestamp;
    fieldVarint(timestamp, 1, quint64(nowMs / 1000));
    fieldVarint(timestamp, 2, quint64((nowMs % 1000) * 1000000));
    QByteArray timeWrapper;
    fieldBytes(timeWrapper, 4, timestamp);

    QByteArray gen;
    fieldVarint(gen, 3, 999); // model id
    fieldBytes(gen, 19, QByteArrayLiteral("Gemini 3.5 Flash (medium)"));
    fieldBytes(gen, 4, usage);
    fieldBytes(gen, 9, timeWrapper);
    QByteArray root;
    fieldBytes(root, 1, gen);

    const QString dbPath = envDir_.filePath(QStringLiteral("antigravity/conv.db"));
    QVERIFY(QDir().mkpath(QFileInfo(dbPath).absolutePath()));
    {
      QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                  QStringLiteral("antigravity-test"));
      db.setDatabaseName(dbPath);
      QVERIFY(db.open());
      QSqlQuery q(db);
      QVERIFY(q.exec(QStringLiteral("CREATE TABLE gen_metadata(idx INTEGER, data BLOB)")));
      QVERIFY(q.prepare(QStringLiteral("INSERT INTO gen_metadata(idx, data) VALUES(?, ?)")));
      q.addBindValue(1);
      q.addBindValue(root);
      QVERIFY(q.exec());
      db.close();
      db = QSqlDatabase();
      QSqlDatabase::removeDatabase(QStringLiteral("antigravity-test"));
    }

    QTemporaryDir dir;
    ConversationStore store(dir.path());
    UsageService service(&store);
    const UsageSummary summary = service.computeSummary(90, service.snapshotOwn(90));
    const auto it = std::find_if(summary.providers.begin(), summary.providers.end(),
                                 [](const UsageProviderRow &row) {
                                   return row.kind == QStringLiteral("antigravity");
                                 });
    QVERIFY(it != summary.providers.end());
    QCOMPARE(it->sessions, 1);
    QCOMPARE(it->tokens, qint64(165)); // 100 uncached + 50 cached + 5 creation + 10 output
    QVERIFY(std::any_of(summary.models.begin(), summary.models.end(),
                        [](const UsageModelRow &row) {
                          return row.model == QStringLiteral("gemini-3.5-flash-medium")
                              && row.tokens == 165;
                        }));
  }
};

QTEST_MAIN(TestUsage)
#include "test_usage.moc"
