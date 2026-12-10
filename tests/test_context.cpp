#include "agent/context.h"

#include <QtTest>

using namespace lazycoder;

class TestContext : public QObject {
  Q_OBJECT
private slots:
  void shortHistoryIsUntouched()
  {
    QVector<Message> messages;
    for (int i = 0; i < 4; ++i) {
      Message message;
      message.role = i % 2 ? QStringLiteral("assistant") : QStringLiteral("user");
      message.content = QStringLiteral("hello");
      messages.append(message);
    }
    const ContextResult result = buildContext(messages);
    QVERIFY(!result.compacted);
    QCOMPARE(result.messages.size(), 4);
  }

  void compactsLongHistoryKeepingFactsAndRecentTurns()
  {
    QVector<Message> messages;
    for (int i = 0; i < 200; ++i) {
      Message message;
      message.role = i % 2 ? QStringLiteral("assistant") : QStringLiteral("user");
      message.content = QStringLiteral("ordinary message number %1 with some filler text").arg(i);
      if (i == 10) message.content += QStringLiteral(" see https://example.com/doc and /home/user/project/src/main.cpp");
      if (i == 11) message.content += QStringLiteral(" API_KEY=sk-test-1234567890");
      messages.append(message);
    }
    ContextOptions options;
    options.maxChars = 4000; // force compaction
    options.keepRecentMessages = 20;
    const ContextResult result = buildContext(messages, options);

    QVERIFY(result.compacted);
    QVERIFY(result.messages.size() < messages.size());
    QCOMPARE(result.messages.first().role, QStringLiteral("system"));
    const QString summary = result.messages.first().content;
    QVERIFY(summary.contains(QStringLiteral("https://example.com/doc")));
    QVERIFY(summary.contains(QStringLiteral("/home/user/project/src/main.cpp")));
    QVERIFY(summary.contains(QStringLiteral("API_KEY=sk-test-1234567890")));
    // The newest turn is always kept.
    QCOMPARE(result.messages.last().content, messages.last().content);
    // The kept window starts at a user message, never in the middle of a turn.
    QCOMPARE(result.messages[1].role, QStringLiteral("user"));
  }

  void preservedFactsDeduplicates()
  {
    const QStringList facts = preservedFacts(QStringLiteral("a https://x.dev b https://x.dev c"));
    QCOMPARE(facts.count(QStringLiteral("https://x.dev")), 1);
  }

  void estimateUsesProviderUsageFirst()
  {
    QVector<Message> messages(2);
    messages[0].role = QStringLiteral("user");
    messages[0].content = QString(4000, QLatin1Char('x'));
    messages[1].role = QStringLiteral("assistant");
    messages[1].usage = QJsonObject{{QStringLiteral("inputTokens"), 1000.0},
                                    {QStringLiteral("outputTokens"), 200.0},
                                    {QStringLiteral("cacheReadTokens"), 50.0}};
    QCOMPARE(estimateContextTokens(messages), 1250);
    // Without usage: characters / 4 over content and tool outputs.
    messages[1].usage = QJsonObject();
    QCOMPARE(estimateContextTokens(messages), 1000);
  }

  void autoCompactPolicyMatchesCompactionJs()
  {
    QVector<Message> few(6);
    for (Message &message : few) message.content = QString(200000, QLatin1Char('x'));
    QVERIFY(!shouldAutoCompact(few)); // never with six or fewer messages

    QVector<Message> many(7);
    for (Message &message : many) message.content = QString(100000, QLatin1Char('x'));
    QVERIFY(shouldAutoCompact(many)); // 700k chars = 175k estimated tokens
  }

  void cutIndexKeepsRecentUserTurnAndSkipsGoalRounds()
  {
    QVector<Message> messages;
    for (int i = 0; i < 10; ++i) {
      Message message;
      message.role = i % 2 == 0 ? QStringLiteral("user") : QStringLiteral("assistant");
      messages.append(message);
    }
    QCOMPARE(compactionCutIndex(messages), 8);
    messages[8].extra[QStringLiteral("goalRound")] = true;
    QCOMPARE(compactionCutIndex(messages), 6);
    QCOMPARE(compactionCutIndex(messages.mid(0, 4)), 0);
  }

  void importantFactsCappedAndDeduplicated()
  {
    QVector<Message> messages(1);
    messages[0].content = QStringLiteral(
        "see https://example.com/a and https://example.com/a TOKEN=abc123 "
        "key sk-1234567890abcdef path /home/user/proj/file.cpp "
        "https://example.com/a");
    const QStringList facts = importantFacts(messages);
    QVERIFY(facts.contains(QStringLiteral("https://example.com/a")));
    QCOMPARE(facts.count(QStringLiteral("https://example.com/a")), 1);
    QVERIFY(facts.contains(QStringLiteral("TOKEN=abc123")));
    QVERIFY(facts.contains(QStringLiteral("sk-1234567890abcdef")));
    QVERIFY(facts.contains(QStringLiteral("/home/user/proj/file.cpp")));
    QVERIFY(importantFacts(messages, 2).size() <= 2);
  }

  void tokenEstimateGrowsWithText()
  {
    QVERIFY(estimateTokens(QString(400, QLatin1Char('x'))) > estimateTokens(QStringLiteral("x")));
  }
};

QTEST_MAIN(TestContext)
#include "test_context.moc"
