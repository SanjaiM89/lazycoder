#include "core/tokens.h"

#include <QtTest>

using namespace lazycoder;

class TestTokens : public QObject {
  Q_OBJECT
private slots:
  void normalizesOpenAiUsage()
  {
    const QJsonObject usage = normalizeUsage(QJsonObject{
        {QStringLiteral("prompt_tokens"), 100.0},
        {QStringLiteral("completion_tokens"), 25.0},
        {QStringLiteral("total_tokens"), 125.0},
        {QStringLiteral("prompt_tokens_details"),
         QJsonObject{{QStringLiteral("cached_tokens"), 40.0}}}});
    QCOMPARE(qint64(usage.value(QStringLiteral("inputTokens")).toDouble()), 100);
    QCOMPARE(qint64(usage.value(QStringLiteral("outputTokens")).toDouble()), 25);
    QCOMPARE(qint64(usage.value(QStringLiteral("totalTokens")).toDouble()), 125);
    QCOMPARE(qint64(usage.value(QStringLiteral("cacheReadTokens")).toDouble()), 40);
    QVERIFY(!usage.contains(QStringLiteral("cacheWriteTokens")));
    QVERIFY(!usage.contains(QStringLiteral("reasoningTokens")));
  }

  void totalFallsBackToInputPlusOutput()
  {
    // Anthropic-shaped fields, no total: cache tokens must not inflate it.
    const QJsonObject usage = normalizeUsage(QJsonObject{
        {QStringLiteral("input_tokens"), 10.0},
        {QStringLiteral("output_tokens"), 5.0},
        {QStringLiteral("cache_read_input_tokens"), 7.0},
        {QStringLiteral("cache_creation_input_tokens"), 3.0}});
    QCOMPARE(qint64(usage.value(QStringLiteral("totalTokens")).toDouble()), 15);
    QCOMPARE(qint64(usage.value(QStringLiteral("cacheReadTokens")).toDouble()), 7);
    QCOMPARE(qint64(usage.value(QStringLiteral("cacheWriteTokens")).toDouble()), 3);
  }

  void emptyUsageNormalizesToNothing()
  {
    QVERIFY(normalizeUsage(QJsonObject()).isEmpty());
    QVERIFY(normalizeUsage(QJsonObject{{QStringLiteral("prompt_tokens"), 0.0}}).isEmpty());
  }

  void mergeSumsEveryField()
  {
    const QJsonObject a{{QStringLiteral("inputTokens"), 10.0}, {QStringLiteral("outputTokens"), 2.0},
                        {QStringLiteral("totalTokens"), 12.0}, {QStringLiteral("cacheReadTokens"), 1.0}};
    const QJsonObject b{{QStringLiteral("inputTokens"), 5.0}, {QStringLiteral("outputTokens"), 3.0},
                        {QStringLiteral("totalTokens"), 8.0}, {QStringLiteral("reasoningTokens"), 4.0}};
    const QJsonObject merged = mergeUsage(a, b);
    QCOMPARE(qint64(merged.value(QStringLiteral("inputTokens")).toDouble()), 15);
    QCOMPARE(qint64(merged.value(QStringLiteral("totalTokens")).toDouble()), 20);
    QCOMPARE(qint64(merged.value(QStringLiteral("cacheReadTokens")).toDouble()), 1);
    QCOMPARE(qint64(merged.value(QStringLiteral("reasoningTokens")).toDouble()), 4);
    QCOMPARE(mergeUsage(QJsonObject(), a), a);
    QCOMPARE(mergeUsage(a, QJsonObject()), a);
  }

  void formatsLikeTheRenderer()
  {
    QCOMPARE(formatTokens(0), QStringLiteral("0"));
    QCOMPARE(formatTokens(999), QStringLiteral("999"));
    QCOMPARE(formatTokens(1000), QStringLiteral("1k"));
    QCOMPARE(formatTokens(1500), QStringLiteral("1.5k"));
    QCOMPARE(formatTokens(123456), QStringLiteral("123k"));
    QCOMPARE(formatTokens(2500000), QStringLiteral("2.5M"));
    QCOMPARE(formatExactTokens(1234567), QStringLiteral("1,234,567"));
  }
};

QTEST_MAIN(TestTokens)
#include "test_tokens.moc"
