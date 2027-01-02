#include "agent/context.h"

#include <QFile>
#include <QTemporaryDir>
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

  void buildContextIgnoresUnsentReasoning()
  {
    QVector<Message> messages(2);
    messages[0].role = QStringLiteral("user");
    messages[0].content = QStringLiteral("question");
    messages[1].role = QStringLiteral("assistant");
    messages[1].content = QStringLiteral("answer");
    messages[1].reasoning = QString(20000, QLatin1Char('r'));
    ContextOptions options;
    options.maxChars = 4000;
    const ContextResult result = buildContext(messages, options);
    QVERIFY(!result.compacted);
    QCOMPARE(result.messages.size(), 2);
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

  // Engines merge usage across a turn's steps and some proxies report
  // session-cumulative cache counters; an impossible prompt must not drive
  // the estimate (and with it auto-compaction) when the window is known.
  void estimateRejectsImpossibleCumulativeUsage()
  {
    QVector<Message> messages(2);
    messages[0].role = QStringLiteral("user");
    messages[0].content = QString(4000, QLatin1Char('x'));
    messages[1].role = QStringLiteral("assistant");
    messages[1].usage = QJsonObject{{QStringLiteral("inputTokens"), 240857.0},
                                    {QStringLiteral("outputTokens"), 65774.0},
                                    {QStringLiteral("cacheReadTokens"), 22363648.0},
                                    {QStringLiteral("totalTokens"), 306631.0}};
    // 4M window (SubQ Savant): 22.6M cannot be a real prompt -> chars/4.
    QCOMPARE(estimateContextTokens(messages, 4194304), 1000);
    // Unknown window keeps the old provider-first behavior.
    QCOMPARE(estimateContextTokens(messages), 22670279);
  }

  // The status meter shows only accurate occupancy: an engine-recorded
  // per-request prompt, or a plausible stored prompt - never a guess.
  void contextPromptTokensOnlyAccurateSources()
  {
    QVector<Message> messages(2);
    messages[0].role = QStringLiteral("user");
    messages[0].content = QString(4000, QLatin1Char('x'));
    messages[1].role = QStringLiteral("assistant");
    messages[1].usage = QJsonObject{{QStringLiteral("inputTokens"), 240857.0},
                                    {QStringLiteral("outputTokens"), 65774.0},
                                    {QStringLiteral("cacheReadTokens"), 22363648.0},
                                    {QStringLiteral("totalTokens"), 306631.0}};
    QCOMPARE(contextPromptTokens(messages, 4194304), 0); // merged counter: unknown
    // An engine-recorded per-request prompt is exact and wins.
    messages[1].extra[QStringLiteral("contextTokens")] = 187000.0;
    QCOMPARE(contextPromptTokens(messages, 4194304), 187000);
    QCOMPARE(estimateContextTokens(messages, 4194304), 187000);
    // Plausible stored prompt without the exact record.
    messages[1].extra = QJsonObject();
    messages[1].usage = QJsonObject{{QStringLiteral("inputTokens"), 1000.0},
                                    {QStringLiteral("outputTokens"), 200.0},
                                    {QStringLiteral("cacheReadTokens"), 400.0},
                                    {QStringLiteral("totalTokens"), 1200.0}};
    QCOMPARE(contextPromptTokens(messages), 1000);
    QCOMPARE(contextPromptTokens(QVector<Message>{}), 0);
  }

  void estimateDoesNotDoubleCountOpenAiCache()
  {
    QVector<Message> messages(2);
    messages[0].role = QStringLiteral("user");
    messages[1].role = QStringLiteral("assistant");
    messages[1].usage = QJsonObject{{QStringLiteral("inputTokens"), 1000.0},
                                    {QStringLiteral("outputTokens"), 200.0},
                                    {QStringLiteral("cacheReadTokens"), 400.0},
                                    {QStringLiteral("totalTokens"), 1200.0}};
    // OpenAI-style: cached is a subset of prompt_tokens, total = prompt + completion.
    QCOMPARE(estimateContextTokens(messages), 1200);
    // Anthropic-style: cache read is separate and larger than the fresh input.
    messages[1].usage = QJsonObject{{QStringLiteral("inputTokens"), 500.0},
                                    {QStringLiteral("outputTokens"), 200.0},
                                    {QStringLiteral("cacheReadTokens"), 20000.0},
                                    {QStringLiteral("totalTokens"), 700.0}};
    QCOMPARE(estimateContextTokens(messages), 20700);
  }

  void autoCompactPolicyMatchesCompactionJs()
  {
    QVector<Message> few(6);
    for (Message &message : few) message.content = QString(200000, QLatin1Char('x'));
    // 1.2M chars ~300k tokens: message COUNT no longer gates compaction
    // (a single huge turn must compact too); a lone message still never
    // auto-compacts away.
    QVERIFY(shouldAutoCompact(few));
    QVector<Message> single(1);
    single[0].content = QString(800000, QLatin1Char('x'));
    QVERIFY(!shouldAutoCompact(single));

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
    QCOMPARE(compactionCutIndex(messages.mid(0, 4)), 2);

    // Single-turn session (one user message): keep only the last message
    // so manual /compact still works; the kept-span shrink cuts its bulk.
    QVector<Message> singleTurn;
    Message user;
    user.role = QStringLiteral("user");
    Message assistant;
    assistant.role = QStringLiteral("assistant");
    singleTurn << user << assistant;
    QCOMPARE(compactionCutIndex(singleTurn), 1);
    QCOMPARE(compactionCutIndex(QVector<Message>{user}), 0);
    QCOMPARE(compactionCutIndex(QVector<Message>{}), 0);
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

  void btwSnapshotIncludesToolsAndLiveTail()
  {
    QCOMPARE(btwContextSnapshot({}), QStringLiteral("(no conversation yet)"));
    QVector<Message> messages(2);
    messages[0].role = QStringLiteral("user");
    messages[0].content = QStringLiteral("write the parser");
    messages[1].role = QStringLiteral("assistant");
    ToolCall call;
    call.id = QStringLiteral("t1");
    call.name = QStringLiteral("write_file");
    call.input = QJsonObject{{QStringLiteral("path"), QStringLiteral("parser.cpp")},
                             {QStringLiteral("content"), QStringLiteral("int main() {}")}};
    call.output = QStringLiteral("wrote parser.cpp");
    call.status = QStringLiteral("done");
    messages[1].toolCalls.append(call);

    const QString snapshot = btwContextSnapshot(messages, QStringLiteral("next I will compile"));
    QVERIFY(snapshot.contains(QStringLiteral("write the parser")));
    QVERIFY(snapshot.contains(QStringLiteral("write_file")));
    QVERIFY(snapshot.contains(QStringLiteral("wrote parser.cpp")));
    QVERIFY(snapshot.contains(QStringLiteral("Assistant (in progress): next I will compile")));

    // The cap keeps the newest context (tail), not the oldest.
    const QString capped = btwContextSnapshot(messages, QString(20000, QLatin1Char('a')), 10, 400);
    QVERIFY(capped.size() <= 400);
    QVERIFY(capped.endsWith(QStringLiteral("aaaa")));
    QVERIFY(capped.startsWith(QStringLiteral("…(earlier context trimmed)")));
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

  void pruneToolOutputForModelKeepsHeadTailAndIsIdempotent()
  {
    const QString output = QStringLiteral("HEAD-") + QString(12000, QLatin1Char('h'))
        + QStringLiteral("MIDDLE-SHOULD-GO") + QString(4000, QLatin1Char('t'))
        + QStringLiteral("-TAIL");
    const QString pruned = pruneToolOutputForModel(output);
    QVERIFY(pruned.size() < output.size());
    QVERIFY(pruned.startsWith(QStringLiteral("HEAD-")));
    QVERIFY(pruned.endsWith(QStringLiteral("-TAIL")));
    QVERIFY(pruned.contains(QStringLiteral("middle pruned")));
    QVERIFY(!pruned.contains(QStringLiteral("MIDDLE-SHOULD-GO")));
    QVERIFY(pruned.size() <= TOOL_OUTPUT_MODEL_HEAD_CHARS + TOOL_OUTPUT_MODEL_TAIL_CHARS + 256);
    QCOMPARE(pruneToolOutputForModel(pruned), pruned);

    const QString small = QString(2000, QLatin1Char('s'));
    QCOMPARE(pruneToolOutputForModel(small), small);
  }

  void pruneModelToolOutputsTouchesOnlyModelCopy()
  {
    QVector<Message> stored;
    Message assistant;
    assistant.role = QStringLiteral("assistant");
    ToolCall call;
    call.id = QStringLiteral("c1");
    call.output = QString(20000, QLatin1Char('z'));
    assistant.toolCalls.append(call);
    stored.append(assistant);

    QVector<Message> modelCopy = stored;
    QCOMPARE(pruneModelToolOutputs(modelCopy), 1);
    QVERIFY(modelCopy.first().toolCalls.first().output.size() < 8000);
    QVERIFY(modelCopy.first().toolCalls.first().output.contains(QStringLiteral("middle pruned")));
    QCOMPARE(stored.first().toolCalls.first().output.size(), 20000);
  }

  void shrinkKeptMessagesCapsContentOutputsAndParts()
  {
    QVector<Message> messages(1);
    messages[0].role = QStringLiteral("assistant");
    messages[0].content = QString(50000, QLatin1Char('c'));
    messages[0].parts = QJsonArray{
        QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                    {QStringLiteral("text"), QString(50000, QLatin1Char('p'))}}};
    ToolCall call;
    call.output = QString(50000, QLatin1Char('o'));
    messages[0].toolCalls.append(call);

    const int shrunk = shrinkKeptMessagesForCompaction(messages);
    QVERIFY(shrunk >= 2);
    QVERIFY(messages[0].content.size() <= 12000);
    QVERIFY(messages[0].content.contains(QStringLiteral("[... compacted:")));
    QCOMPARE(messages[0].toolCalls.first().output.size() <= 4000, true);
    const QString partText = messages[0].parts.first().toObject().value(QStringLiteral("text")).toString();
    QVERIFY(partText.size() <= 12000);

    // Small messages are untouched.
    QVector<Message> small(1);
    small[0].content = QStringLiteral("short reply");
    ToolCall smallCall;
    smallCall.output = QStringLiteral("tiny output");
    small[0].toolCalls.append(smallCall);
    QCOMPARE(shrinkKeptMessagesForCompaction(small), 0);
    QCOMPARE(small[0].content, QStringLiteral("short reply"));
  }

  void repeatedTextLoopDetectedAndTruncatable()
  {
    int start = -1;
    int period = 0;
    // Same character forever.
    const QString stuck = QStringLiteral("Some real preamble text here. ") + QString(200, QLatin1Char('x'));
    QVERIFY(findRepeatedTextLoop(stuck, &start, &period));
    QCOMPARE(period, 1);
    QVERIFY(start >= 29);
    QVERIFY(stuck.left(start + period).endsWith(QLatin1Char('x')));

    // Same short block repeated.
    const QString blocked = QStringLiteral("Intro line of the reply.\n")
        + QStringLiteral("same chunk again\n").repeated(12);
    QVERIFY(findRepeatedTextLoop(blocked, &start, &period));
    QVERIFY(period > 0);
    QVERIFY(start < blocked.size());

    // Normal prose ending is not a loop.
    const QString normal = QStringLiteral(
        "The fix is in the parser: it now handles nested quotes, and the "
        "second paragraph explains the follow-up work in some detail.\n");
    QVERIFY(!findRepeatedTextLoop(normal, &start, &period));

    // Short text never trips the guard.
    QVERIFY(!findRepeatedTextLoop(QStringLiteral("aaaa"), &start, &period));
    QVERIFY(!findRepeatedTextLoop(QString(), &start, &period));
  }

  void claimedMissingPathsFlagsUngroundedFiles()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    {
      QFile real(dir.filePath(QStringLiteral("real.cpp")));
      QVERIFY(real.open(QIODevice::WriteOnly));
      real.write("int main() {}");
    }
    const QString text = QStringLiteral(
        "I created src/missing.cpp and edited %1. The parser in real.cpp is fine. "
        "I also updated 2026.12 notes somewhere.")
        .arg(dir.filePath(QStringLiteral("real.cpp")));
    const QStringList missing = claimedMissingPaths(text, dir.path());
    QVERIFY(missing.contains(QStringLiteral("src/missing.cpp")));
    QVERIFY(!missing.contains(dir.filePath(QStringLiteral("real.cpp"))));
    QVERIFY(!missing.contains(QStringLiteral("real.cpp")));
    // No claim verbs -> nothing flagged.
    QVERIFY(claimedMissingPaths(QStringLiteral("See src/missing.cpp for details."), dir.path()).isEmpty());
  }

  void contextLimitHintsFromModelIds()
  {
    QCOMPARE(contextLimitHintFromModelId(QStringLiteral("vendor/model-1m")), 1000000);
    QCOMPARE(contextLimitHintFromModelId(QStringLiteral("llama-256k-instruct")), 256000);
    QCOMPARE(contextLimitHintFromModelId(QStringLiteral("gpt-4o-mini")), 0);
    QCOMPARE(contextLimitHintFromModelId(QStringLiteral("claude-sonnet-4-5")), 0);
    QCOMPARE(contextLimitHintFromModelId(QString()), 0);
  }
};

QTEST_MAIN(TestContext)
#include "test_context.moc"
