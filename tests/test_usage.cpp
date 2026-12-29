#include "platform/usageservice.h"
#include "core/conversationstore.h"
#include "ui/usageoverlay.h"

#include <algorithm>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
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
    qputenv("LAZYCODER_CODEX_HOME", envDir_.filePath(QStringLiteral("codex")).toUtf8());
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

  // OpenCode's CLI stats only expose window totals, so the collector reads
  // its SQLite store for per-day buckets and skips copied fork history.
  void openCodeDatabaseBucketsDailyUsageAndSkipsForkCopies()
  {
    const QString dataDir = envDir_.filePath(QStringLiteral("share/opencode"));
    QVERIFY(QDir().mkpath(dataDir));
    const QString dbPath = dataDir + QStringLiteral("/opencode.db");
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qint64 day = 86400000LL;
    const qint64 t3 = now - 3 * day;
    const qint64 t2 = now - 2 * day;
    const qint64 t1 = now - day;
    const qint64 forkCreated = t2 + 3600000LL;

    const auto messageData = [](const QString &model, qint64 input, qint64 output,
                                qint64 reasoning, qint64 cacheRead, double cost) {
      QJsonObject tokens{
          {QStringLiteral("input"), double(input)},
          {QStringLiteral("output"), double(output)},
          {QStringLiteral("reasoning"), double(reasoning)},
          {QStringLiteral("cache"),
           QJsonObject{{QStringLiteral("read"), double(cacheRead)},
                       {QStringLiteral("write"), 0.0}}}};
      QJsonObject data{
          {QStringLiteral("model"),
           QJsonObject{{QStringLiteral("id"), model},
                       {QStringLiteral("providerID"), QStringLiteral("opencode")}}},
          {QStringLiteral("tokens"), tokens},
          {QStringLiteral("cost"), cost}};
      return QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact));
    };

    {
      QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                  QStringLiteral("opencode-test"));
      db.setDatabaseName(dbPath);
      QVERIFY(db.open());
      QSqlQuery q(db);
      QVERIFY(q.exec(QStringLiteral(
          "CREATE TABLE session_v2 (id TEXT PRIMARY KEY, fork_session_id TEXT, time_created INTEGER)")));
      QVERIFY(q.exec(QStringLiteral(
          "CREATE TABLE session_message (id TEXT PRIMARY KEY, session_id TEXT, type TEXT, "
          "time_created INTEGER, data TEXT)")));
      QVERIFY(q.exec(QStringLiteral(
          "CREATE INDEX session_message_time_created_idx ON session_message(time_created)")));
      QVERIFY(q.prepare(QStringLiteral(
          "INSERT INTO session_v2(id, fork_session_id, time_created) VALUES(?,?,?)")));
      q.addBindValue(QStringLiteral("ses_root"));
      q.addBindValue(QVariant(QMetaType::fromType<QString>()));
      q.addBindValue(t3);
      QVERIFY(q.exec());
      q.addBindValue(QStringLiteral("ses_fork"));
      q.addBindValue(QStringLiteral("ses_root"));
      q.addBindValue(forkCreated);
      QVERIFY(q.exec());

      QVERIFY(q.prepare(QStringLiteral(
          "INSERT INTO session_message(id, session_id, type, time_created, data) VALUES(?,?,?,?,?)")));
      const auto insertMessage = [&](const QString &id, const QString &session, qint64 at,
                                     const QString &model, qint64 input, qint64 output,
                                     qint64 reasoning, qint64 cacheRead, double cost) {
        q.addBindValue(id);
        q.addBindValue(session);
        q.addBindValue(QStringLiteral("assistant"));
        q.addBindValue(at);
        q.addBindValue(messageData(model, input, output, reasoning, cacheRead, cost));
        return q.exec();
      };
      // Root usage on two separate days: 180 + 330 tokens, $0.50 total.
      QVERIFY(insertMessage(QStringLiteral("m1"), QStringLiteral("ses_root"), t3,
                            QStringLiteral("model-a"), 100, 20, 10, 50, 0.30));
      QVERIFY(insertMessage(QStringLiteral("m2"), QStringLiteral("ses_root"), t2,
                            QStringLiteral("model-a"), 200, 30, 0, 100, 0.20));
      // Forked session copies its parent's history (must not be double-counted)
      // and adds one new step of its own: 35 tokens.
      QVERIFY(insertMessage(QStringLiteral("m3"), QStringLiteral("ses_fork"), t3,
                            QStringLiteral("model-a"), 100, 20, 10, 50, 0.30));
      QVERIFY(insertMessage(QStringLiteral("m4"), QStringLiteral("ses_fork"), t1,
                            QStringLiteral("model-b"), 10, 5, 0, 20, 0.00));
      db.close();
      db = QSqlDatabase();
      QSqlDatabase::removeDatabase(QStringLiteral("opencode-test"));
    }

    QTemporaryDir dir;
    ConversationStore store(dir.path());
    UsageService service(&store);
    const qint64 from = now - 7 * day;
    const qint64 to = now + 60000;
    const UsageProviderResult result = service.collectProvider(QStringLiteral("opencode"), 7, from, to);
    QCOMPARE(result.source.kind, QStringLiteral("opencode"));
    QVERIFY(result.source.available);
    QCOMPARE(result.source.sessions, 2);
    qint64 tokens = 0;
    double cost = 0;
    for (const UsageRecord &record : result.records) {
      tokens += record.totalTokens;
      cost += record.costUsd;
    }
    QCOMPARE(tokens, qint64(535));
    QCOMPARE(cost, 0.5);

    const UsageSummary summary =
        service.summarizeUsage(7, from, to, result.records, {result.source});
    int populatedBuckets = 0;
    qint64 seriesTokens = 0;
    double seriesCost = 0;
    for (const UsageSeriesBucket &bucket : summary.series) {
      const qint64 bucketTokens = bucket.values.value(QStringLiteral("opencode"));
      if (bucketTokens > 0) ++populatedBuckets;
      seriesTokens += bucketTokens;
      seriesCost += bucket.costs.value(QStringLiteral("opencode"));
    }
    QCOMPARE(seriesTokens, qint64(535));
    QCOMPARE(seriesCost, 0.5);
    QCOMPARE(populatedBuckets, 3);
  }

  void ownUsageUsesBuiltinAndConfiguredPricing()
  {
    QTemporaryDir dir;
    ConversationStore store(dir.path());
    UsageService service(&store);
    const QString id = store.create(QStringLiteral("Task"), QString(), QStringLiteral("agent")).id;
    Message message;
    message.role = QStringLiteral("assistant");
    message.createdAt = QDateTime::currentMSecsSinceEpoch();
    message.usage = QJsonObject{{QStringLiteral("inputTokens"), 1000000.0},
                                {QStringLiteral("outputTokens"), 1000000.0},
                                {QStringLiteral("totalTokens"), 2000000.0}};
    message.extra[QStringLiteral("model")] = QStringLiteral("claude-sonnet-4-5");
    store.append(id, message);

    const auto builtin = service.snapshotOwn(7);
    QCOMPARE(builtin.records.size(), 1);
    QVERIFY(builtin.records.first().costKnown);
    QCOMPARE(builtin.records.first().costUsd, 18.0);

    service.setPricing(QJsonObject{
        {QStringLiteral("claude-sonnet-4-5"),
         QJsonObject{{QStringLiteral("input"), 1.0}, {QStringLiteral("output"), 2.0}}}});
    const auto configured = service.snapshotOwn(7);
    QVERIFY(configured.records.first().costKnown);
    QCOMPARE(configured.records.first().costUsd, 3.0);

    Message unknown = message;
    unknown.extra[QStringLiteral("model")] = QStringLiteral("private-model-x");
    store.append(id, unknown);
    const auto mixed = service.snapshotOwn(7);
    QCOMPARE(mixed.records.size(), 2);
    QVERIFY(!mixed.records.last().costKnown);
    const auto summary = service.summarizeUsage(7, QDateTime::currentMSecsSinceEpoch() - 7 * 86400000LL,
                                                QDateTime::currentMSecsSinceEpoch() + 60000, mixed.records,
                                                {UsageSource{QStringLiteral("lazycoder"), QStringLiteral("LazyCode"),
                                                             true, 1, QString(), false}});
    QVERIFY(summary.totals.costKnown);
    QVERIFY(summary.totals.costUnknown);
    QCOMPARE(summary.totals.costUsd, 3.0);
    QVERIFY(summary.providers.first().costUnknown);
  }

  void codexCollectorReadsTokenCountsAndPrices()
  {
    const QString root = envDir_.filePath(QStringLiteral("codex/sessions/2026/12/29"));
    QVERIFY(QDir().mkpath(root));
    const QString path = root + QStringLiteral("/rollout-test.jsonl");
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const auto stamp = [](qint64 ms) {
      return QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(Qt::ISODateWithMs);
    };
    const auto line = [&stamp](const QString &type, const QJsonObject &payload, qint64 ms) {
      return QJsonDocument(QJsonObject{{QStringLiteral("timestamp"), stamp(ms)},
                                       {QStringLiteral("type"), type},
                                       {QStringLiteral("payload"), payload}})
          .toJson(QJsonDocument::Compact);
    };
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(line(QStringLiteral("session_meta"),
                    QJsonObject{{QStringLiteral("id"), QStringLiteral("codex-sess")},
                                {QStringLiteral("model"), QStringLiteral("gpt-5-codex")}},
                    now - 7200000));
    file.write("\n");
    file.write(line(QStringLiteral("turn_context"),
                    QJsonObject{{QStringLiteral("model"), QStringLiteral("gpt-5-codex")}},
                    now - 7100000));
    file.write("\n");
    file.write(line(QStringLiteral("event_msg"),
                    QJsonObject{{QStringLiteral("type"), QStringLiteral("token_count")},
                                {QStringLiteral("info"),
                                 QJsonObject{{QStringLiteral("last_token_usage"),
                                              QJsonObject{{QStringLiteral("input_tokens"), 1000},
                                                          {QStringLiteral("cached_input_tokens"), 200},
                                                          {QStringLiteral("output_tokens"), 100},
                                                          {QStringLiteral("reasoning_output_tokens"), 50}}}}}},
                    now - 3600000));
    file.write("\n");
    file.write(line(QStringLiteral("event_msg"),
                    QJsonObject{{QStringLiteral("type"), QStringLiteral("token_count")},
                                {QStringLiteral("info"),
                                 QJsonObject{{QStringLiteral("last_token_usage"),
                                              QJsonObject{{QStringLiteral("input_tokens"), 500},
                                                          {QStringLiteral("cached_input_tokens"), 0},
                                                          {QStringLiteral("output_tokens"), 200}}}}}},
                    now - 1800000));
    file.write("\n");
    file.close();

    QTemporaryDir dir;
    ConversationStore store(dir.path());
    UsageService service(&store);
    const qint64 from = now - 7 * 86400000LL;
    const qint64 to = now + 60000;
    const UsageProviderResult result = service.collectProvider(QStringLiteral("codex"), 7, from, to);
    QCOMPARE(result.source.kind, QStringLiteral("codex"));
    QVERIFY(result.source.available);
    QCOMPARE(result.source.sessions, 1);
    QCOMPARE(result.records.size(), 2);
    qint64 tokens = 0;
    double cost = 0;
    for (const UsageRecord &record : result.records) {
      QVERIFY(record.costKnown);
      tokens += record.totalTokens;
      cost += record.costUsd;
      QCOMPARE(record.model, QStringLiteral("gpt-5-codex"));
    }
    QCOMPARE(tokens, qint64(1800));
    QVERIFY(qAbs(cost - 0.00465) < 1e-9);
    const UsageSummary summary = service.summarizeUsage(7, from, to, result.records, {result.source});
    QVERIFY(summary.totals.costKnown);
    QVERIFY(!summary.totals.costUnknown);
    QCOMPARE(summary.totals.costUsd, cost);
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
