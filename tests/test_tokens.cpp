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

  void zeroCostSurvivesNormalizeAndMerge()
  {
    const QJsonObject normalized = normalizeUsage(QJsonObject{
        {QStringLiteral("input_tokens"), 10.0},
        {QStringLiteral("output_tokens"), 2.0},
        {QStringLiteral("cost_usd"), 0.0}});
    QVERIFY(normalized.contains(QStringLiteral("costUsd")));
    QCOMPARE(normalized.value(QStringLiteral("costUsd")).toDouble(), 0.0);

    // A reported zero means free and survives merging; absent cost means unknown.
    const QJsonObject merged = mergeUsage(normalized, normalized);
    QVERIFY(merged.contains(QStringLiteral("costUsd")));
    QCOMPARE(merged.value(QStringLiteral("costUsd")).toDouble(), 0.0);
    const QJsonObject unknown = mergeUsage(
        QJsonObject{{QStringLiteral("inputTokens"), 3.0}, {QStringLiteral("outputTokens"), 1.0}},
        QJsonObject{{QStringLiteral("inputTokens"), 2.0}, {QStringLiteral("outputTokens"), 1.0}});
    QVERIFY(!unknown.contains(QStringLiteral("costUsd")));
  }

  void formatsUsdWithSmallCosts()
  {
    QCOMPARE(formatUsd(0.0), QStringLiteral("$0.00"));
    QCOMPARE(formatUsd(0.0123), QStringLiteral("$0.0123"));
    QCOMPARE(formatUsd(0.25), QStringLiteral("$0.25"));
    QCOMPARE(formatUsd(1.5), QStringLiteral("$1.50"));
  }

  void pricingComputesInputOutputAndCacheCosts()
  {
    const QJsonObject pricing{
        {QStringLiteral("openai/gpt-4o-mini"),
         QJsonObject{{QStringLiteral("input"), 2.0},
                     {QStringLiteral("output"), 8.0},
                     {QStringLiteral("cache"), 0.5}}}};
    const QJsonObject usage{{QStringLiteral("inputTokens"), 500000.0},
                            {QStringLiteral("outputTokens"), 100000.0},
                            {QStringLiteral("cacheReadTokens"), 200000.0},
                            {QStringLiteral("cacheWriteTokens"), 0.0},
                            {QStringLiteral("totalTokens"), 600000.0}};
    const CostBreakdown cost = computeUsageCost(usage, pricing, QStringLiteral("gpt-4o-mini#high"));
    QVERIFY(cost.known);
    QVERIFY(!cost.providerReported);
    QVERIFY(cost.hasInputCost);
    QVERIFY(cost.hasOutputCost);
    QCOMPARE(cost.inputCost, 1.1);
    QCOMPARE(cost.outputCost, 0.8);
    QCOMPARE(cost.total, 1.9);

    // Provider zero is kept as free even without prices; provider cost wins
    // over the price calculation for the total.
    const QJsonObject freeUsage{{QStringLiteral("inputTokens"), 10.0},
                                {QStringLiteral("outputTokens"), 5.0},
                                {QStringLiteral("totalTokens"), 15.0},
                                {QStringLiteral("costUsd"), 0.0}};
    const CostBreakdown free = computeUsageCost(freeUsage, QJsonObject(), QStringLiteral("m"));
    QVERIFY(free.known);
    QVERIFY(free.providerReported);
    QCOMPARE(free.total, 0.0);
    const CostBreakdown provider = computeUsageCost(
        QJsonObject{{QStringLiteral("inputTokens"), 500000.0},
                    {QStringLiteral("outputTokens"), 100000.0},
                    {QStringLiteral("costUsd"), 0.42}},
        pricing, QStringLiteral("openai/gpt-4o-mini"));
    QVERIFY(provider.known);
    QCOMPARE(provider.total, 0.42);
    QVERIFY(provider.hasInputCost);
    QCOMPARE(provider.inputCost, 1.0);
    QCOMPARE(provider.outputCost, 0.8);

    // Missing price and missing provider cost is unknown, never $0.00.
    const CostBreakdown unknown = computeUsageCost(usage, pricing, QStringLiteral("other/model"));
    QVERIFY(!unknown.known);
    QVERIFY(!unknown.hasInputCost);
    QCOMPARE(unknown.total, 0.0);
  }

  void builtinPricingAndCacheWriteRates()
  {
    const ModelPrice claude = builtinModelPrice(QStringLiteral("claude-sonnet-4-5"));
    QVERIFY(claude.known);
    QCOMPARE(claude.inputPerMillion, 3.0);
    QCOMPARE(claude.outputPerMillion, 15.0);
    QCOMPARE(claude.cachePerMillion, 0.3);
    QCOMPARE(claude.cacheWritePerMillion, 3.75);

    const ModelPrice free = builtinModelPrice(QStringLiteral("opencode/deepseek-v4.1-flash-free"));
    QVERIFY(free.known);
    QCOMPARE(free.inputPerMillion, 0.0);
    QCOMPARE(free.outputPerMillion, 0.0);

    const QJsonObject usage{{QStringLiteral("inputTokens"), 1000000.0},
                            {QStringLiteral("outputTokens"), 1000000.0},
                            {QStringLiteral("cacheReadTokens"), 1000000.0},
                            {QStringLiteral("cacheWriteTokens"), 1000000.0},
                            {QStringLiteral("totalTokens"), 3000000.0}};
    const CostBreakdown cost = computeUsageCost(usage, QJsonObject(),
                                                QStringLiteral("claude-sonnet-4-5"));
    QVERIFY(cost.known);
    QVERIFY(!cost.providerReported);
    QCOMPARE(cost.inputCost, 7.05);
    QCOMPARE(cost.outputCost, 15.0);
    QCOMPARE(cost.total, 22.05);

    const QJsonObject override{{QStringLiteral("claude-sonnet-4-5"),
                                QJsonObject{{QStringLiteral("input"), 1.0},
                                            {QStringLiteral("output"), 2.0},
                                            {QStringLiteral("cache"), 0.1}}}};
    const CostBreakdown custom = computeUsageCost(usage, override,
                                                  QStringLiteral("claude-sonnet-4-5"));
    QVERIFY(custom.known);
    QCOMPARE(custom.inputCost, 1.2);
    QCOMPARE(custom.outputCost, 2.0);
    QCOMPARE(custom.total, 3.2);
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
