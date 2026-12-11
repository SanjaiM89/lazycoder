#include "agent/context.h"

#include <QtTest>
#include <QJsonDocument>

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
    // Credential values never survive into the compacted note.
    QVERIFY(summary.contains(QStringLiteral("API_KEY=[REDACTED]")));
    QVERIFY(!summary.contains(QStringLiteral("sk-test-1234567890")));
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
    // Names survive, values are redacted; bare tokens vanish entirely.
    QVERIFY(facts.contains(QStringLiteral("TOKEN=[REDACTED]")));
    QVERIFY(!facts.contains(QStringLiteral("TOKEN=abc123")));
    QVERIFY(!facts.contains(QStringLiteral("sk-1234567890abcdef")));
    QVERIFY(facts.contains(QStringLiteral("/home/user/proj/file.cpp")));
    QVERIFY(importantFacts(messages, 2).size() <= 2);
  }

  void tokenEstimateGrowsWithText()
  {
    QVERIFY(estimateTokens(QString(400, QLatin1Char('x'))) > estimateTokens(QStringLiteral("x")));
  }

  void thresholdFollowsModelWindow()
  {
    // Unknown window keeps the legacy 150k policy.
    QCOMPARE(autoCompactThresholdTokens(0), AUTO_COMPACT_AT_TOKENS);
    // 32k window: 80% = 26214 (headroom would go negative, ratio wins).
    QCOMPARE(autoCompactThresholdTokens(32768), 26214);
    // 1M window: 80% ratio (800k) is below the headroom cap (934464); min wins.
    QCOMPARE(autoCompactThresholdTokens(1000000), 800000);

    QVector<Message> many(10);
    for (Message &message : many) {
      message.role = QStringLiteral("user");
      message.content = QString(40000, QLatin1Char('x')); // ~10k tokens each, 100k total
    }
    QVERIFY(!shouldAutoCompact(many)); // below legacy 150k
    QVERIFY(shouldAutoCompact(many, 32768)); // way over a 32k window's 25.6k threshold
    QVERIFY(!shouldAutoCompact(many, 1000000));
  }

  void parsesContextLimitsFromCatalog()
  {
    const QJsonObject catalog = QJsonDocument::fromJson(
        QByteArrayLiteral(R"JSON({
          "opencode": {"models": {
            "muse-ember-1.1-free": {"limit": {"context": 128000, "output": 8192}},
            "no-limit": {}
          }},
          "openai": {"models": {
            "gpt-5": {"limit": {"context": 400000}}
          }}
        })JSON"))
                                      .object();
    const auto limits = parseModelContextLimits(catalog);
    QCOMPARE(limits.value(QStringLiteral("opencode/muse-ember-1.1-free")), 128000);
    QCOMPARE(limits.value(QStringLiteral("muse-ember-1.1-free")), 128000);
    QCOMPARE(limits.value(QStringLiteral("gpt-5")), 400000);
    QVERIFY(!limits.contains(QStringLiteral("no-limit")));
  }

  void transcriptIncludesToolCallsAndResults()
  {
    QVector<Message> messages(2);
    messages[0].role = QStringLiteral("user");
    messages[0].content = QStringLiteral("fix the build");
    messages[1].role = QStringLiteral("assistant");
    messages[1].content = QStringLiteral("running tests");
    ToolCall call;
    call.id = QStringLiteral("t1");
    call.name = QStringLiteral("run_command");
    call.input = QJsonObject{{QStringLiteral("command"), QStringLiteral("make test")}};
    call.output = QStringLiteral("BUILD FAILED: undefined reference to foo");
    call.status = QStringLiteral("failed");
    messages[1].toolCalls.append(call);

    const QString transcript = compactionTranscript(messages);
    QVERIFY(transcript.contains(QStringLiteral("fix the build")));
    QVERIFY(transcript.contains(QStringLiteral("run_command")));
    QVERIFY(transcript.contains(QStringLiteral("BUILD FAILED"))); // tool result survives summarization
    QVERIFY(transcript.contains(QStringLiteral("Tool error")));
  }

  void secretsRedactedFromTranscriptAndFacts()
  {
    QCOMPARE(redactSecrets(QStringLiteral("API_KEY=sk-live-12345678")),
             QStringLiteral("API_KEY=[REDACTED]"));
    QCOMPARE(redactSecrets(QStringLiteral("password: hunter2")), QStringLiteral("password=[REDACTED]"));
    QCOMPARE(redactSecrets(QStringLiteral("Authorization: Bearer abc.def.ghi")),
             QStringLiteral("Authorization: Bearer [REDACTED]"));
    QCOMPARE(redactSecrets(QStringLiteral("key is ghp_1234567890abcdef here")),
             QStringLiteral("key is [REDACTED] here"));
    QCOMPARE(redactSecrets(QStringLiteral("PORT=8080 stays")), QStringLiteral("PORT=8080 stays"));

    QVector<Message> messages(1);
    messages[0].role = QStringLiteral("user");
    messages[0].content = QStringLiteral("deploy with TOKEN=topsecretvalue and check https://x.dev");
    const QString transcript = compactionTranscript(messages);
    QVERIFY(!transcript.contains(QStringLiteral("topsecretvalue")));
    QVERIFY(transcript.contains(QStringLiteral("TOKEN=[REDACTED]")));
  }

  void pruneClearsOldToolOutputsKeepsRecent()
  {
    QVector<Message> messages;
    for (int turn = 0; turn < 4; ++turn) {
      Message user;
      user.role = QStringLiteral("user");
      user.content = QStringLiteral("turn %1").arg(turn);
      messages.append(user);
      Message assistant;
      assistant.role = QStringLiteral("assistant");
      ToolCall call;
      call.output = QString(5000, QLatin1Char('y'));
      assistant.toolCalls.append(call);
      messages.append(assistant);
    }
    const int cleared = pruneOldToolOutputs(messages, 2, 2000);
    QCOMPARE(cleared, 2); // turns 0-1 pruned, last two turns protected
    QCOMPARE(messages[1].toolCalls.first().output, QStringLiteral("[Old tool result content cleared]"));
    QCOMPARE(messages[7].toolCalls.first().output.size(), 5000);
  }
};

QTEST_MAIN(TestContext)
#include "test_context.moc"
