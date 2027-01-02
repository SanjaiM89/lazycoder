#include "agent/context.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

namespace lazycoder {

QString redactSecrets(const QString &text)
{
  QString result = text;
  // NAME=value / NAME: value for secret-flavoured names (value redacted,
  // name kept so the summary still tells the model a credential exists).
  static const QRegularExpression assignment(
      QStringLiteral("\\b([A-Za-z0-9_]*(?:KEY|TOKEN|SECRET|PASSWORD|PASSWD|PASS|PWD)[A-Za-z0-9_]*)\\s*[:=]\\s*(?:\"[^\"]*\"|'[^']*'|\\S+)"),
      QRegularExpression::CaseInsensitiveOption);
  result.replace(assignment, QStringLiteral("\\1=[REDACTED]"));
  static const QRegularExpression bearer(QStringLiteral("\\bBearer\\s+\\S+"),
                                         QRegularExpression::CaseInsensitiveOption);
  result.replace(bearer, QStringLiteral("Bearer [REDACTED]"));
  static const QRegularExpression token(
      QStringLiteral("\\b(?:sk|pk|ghp|gho|github_pat|xox[abp])[-_][A-Za-z0-9_-]{8,}"));
  result.replace(token, QStringLiteral("[REDACTED]"));
  return result;
}

int estimateTokens(const QString &text)
{
  // Conservative heuristic used by the context rail: ~4 characters per token
  // plus one token of per-message overhead.
  return int(text.size() / 4) + 1;
}

int estimateTokens(const QVector<Message> &messages)
{
  int total = 0;
  for (const Message &message : messages) {
    total += estimateTokens(message.content);
    for (const ToolCall &call : message.toolCalls) {
      total += estimateTokens(call.output);
      const QString recorded = call.extra.value(QStringLiteral("argumentsText")).toString();
      if (!recorded.isEmpty()) total += estimateTokens(recorded);
      else if (!call.input.isEmpty())
        total += estimateTokens(QString::fromUtf8(QJsonDocument(call.input).toJson(QJsonDocument::Compact)));
    }
  }
  return total;
}

QStringList preservedFacts(const QString &text)
{
  static const QRegularExpression url(QStringLiteral("https?://[^\\s<>\"')\\]]+"));
  static const QRegularExpression path(
      QStringLiteral("(?:/[\\w.@+-]+){2,}/?|[\\w.-]+\\.(?:cpp|h|hpp|c|cc|js|mjs|cjs|ts|tsx|jsx|json|md|qml|py|rs|go|java|kt|sh|css|html|yml|yaml|toml|cmake|txt)\\b"));
  static const QRegularExpression secret(
      QStringLiteral("\\b(?:[A-Z][A-Z0-9_]*(?:KEY|TOKEN|SECRET|PASSWORD|PASSWD)|api[_-]?key|token|password)\\b\\s*[=:]\\s*\\S+"),
      QRegularExpression::CaseInsensitiveOption);

  QSet<QString> unique;
  QStringList facts;
  const auto collect = [&](const QRegularExpression &expression) {
    auto it = expression.globalMatch(text);
    while (it.hasNext()) {
      const QString value = redactSecrets(it.next().captured(0).trimmed());
      if (value.size() < 3 || value == QStringLiteral("[REDACTED]") || unique.contains(value)) continue;
      unique.insert(value);
      facts.append(value);
    }
  };
  collect(url);
  collect(path);
  collect(secret);
  return facts;
}

ContextResult buildContext(const QVector<Message> &messages, const ContextOptions &options)
{
  ContextResult result;
  result.messages = messages;
  result.estimatedTokens = estimateTokens(messages);
  if (result.estimatedTokens * 4 <= options.maxChars) return result;

  const int total = messages.size();
  int recentStart = qMax(0, total - options.keepRecentMessages);
  // A context may never start in the middle of a turn: move the cut back to
  // the user message that opened the oldest kept turn.
  while (recentStart > 0 && recentStart < total && !messages[recentStart].isUser()) --recentStart;
  if (recentStart <= 0) return result;

  const QVector<Message> older = messages.mid(0, recentStart);
  const QStringList facts = importantFacts(older);

  // The extractive form of the main.js note: no model was asked, so the
  // header says the messages were removed and the facts survive verbatim.
  QString summary = QStringLiteral("[Conversation compacted - %1 earlier messages removed to save context]")
                        .arg(recentStart);
  if (!facts.isEmpty()) {
    summary += QStringLiteral("\n\n[Important details kept verbatim]\n") + facts.join(QLatin1Char('\n'));
  }

  Message note;
  note.id = QStringLiteral("context-note");
  note.role = QStringLiteral("system");
  note.extra[QStringLiteral("compaction")] = QJsonObject{
      {QStringLiteral("automatic"), QJsonValue(false)},
      {QStringLiteral("removed"), QJsonValue(double(recentStart))},
      {QStringLiteral("summarized"), QJsonValue(false)},
      {QStringLiteral("facts"), QJsonValue(double(facts.size()))}};
  note.content = summary;
  note.createdAt = messages[recentStart].createdAt;

  result.messages = QVector<Message>{note};
  for (int i = recentStart; i < total; ++i) result.messages.append(messages[i]);
  result.compacted = true;
  result.droppedMessages = recentStart;
  result.estimatedTokens = estimateTokens(result.messages);
  return result;
}

qint64 promptTokensOf(const QJsonObject &usage)
{
  // Clamp in the double domain before casting: provider usage is external
  // JSON, and 1e30 → qint64/int is UB / wraps negative.
  const auto clamped = [](const QJsonValue &value) {
    return qint64(qBound(0.0, value.toDouble(), 9e15));
  };
  const qint64 input = clamped(usage.value(QStringLiteral("inputTokens")));
  const qint64 output = clamped(usage.value(QStringLiteral("outputTokens")));
  const qint64 cacheRead = clamped(usage.value(QStringLiteral("cacheReadTokens")));
  const qint64 cacheWrite = clamped(usage.value(QStringLiteral("cacheWriteTokens")));
  const qint64 total = clamped(usage.value(QStringLiteral("totalTokens")));
  qint64 prompt = input + cacheRead + cacheWrite;
  // OpenAI-style accounting: total = prompt + completion and the cached
  // count is a subset of prompt_tokens - adding it again inflates.
  if (total > 0 && total == input + output && cacheRead > 0 && cacheRead <= input) {
    prompt = input;
  }
  return qMax<qint64>(0, prompt);
}

int contextPromptTokens(const QVector<Message> &messages, int contextLimit)
{
  // Only numbers that are actually accurate: a per-request prompt recorded
  // by the engine, or a stored provider prompt that fits the model window.
  // 0 means unknown - the caller shows nothing instead of an approximation.
  for (int i = messages.size() - 1; i >= 0; --i) {
    const Message &message = messages[i];
    const qint64 exact = qint64(message.extra.value(QStringLiteral("contextTokens")).toDouble());
    if (exact > 0) return int(qBound<qint64>(0, exact, qint64(INT_MAX)));
    if (message.usage.isEmpty()) continue;
    const qint64 prompt = promptTokensOf(message.usage);
    if (prompt <= 0) continue;
    // Merged/cumulative counters can exceed the window; skip those entries.
    if (contextLimit > 0 && prompt > contextLimit) continue;
    return int(qBound<qint64>(0, prompt, qint64(INT_MAX)));
  }
  return 0;
}

int estimateContextTokensUpTo(const QVector<Message> &messages, int count, int contextLimit)
{
  const int limit = qBound(0, count, int(messages.size()));
  // Character estimate over everything the request carries: the fallback,
  // and the sanity floor for provider counters (see below).
  qint64 chars = 0;
  for (int i = 0; i < limit; ++i) {
    const Message &message = messages.at(i);
    chars += message.content.size();
    for (const ToolCall &call : message.toolCalls) {
      chars += call.output.size();
      chars += QJsonDocument(call.input).toJson(QJsonDocument::Compact).size();
    }
  }
  const qint64 charTokens = chars / 4;

  // The provider's own usage for the last turn is exact when present - but
  // engines merge usage across every step of a turn (and some proxies report
  // session-cumulative cache counters), so a stored value can be far larger
  // than any real prompt. A prompt can never exceed the model window: when it
  // does, the counter is bogus and the character estimate is the better
  // number (trusting it made auto-compaction fire on every single turn).
  for (int i = limit - 1; i >= 0; --i) {
    const Message &message = messages.at(i);
    // An engine-recorded per-request prompt is exact - prefer it.
    const qint64 exact = qint64(message.extra.value(QStringLiteral("contextTokens")).toDouble());
    if (exact > 0) return int(qBound<qint64>(0, exact, qint64(INT_MAX)));
    if (message.usage.isEmpty()) continue;
    const qint64 prompt = promptTokensOf(message.usage);
    if (prompt <= 0) continue;
    const qint64 output = qint64(message.usage.value(QStringLiteral("outputTokens")).toDouble());
    const qint64 estimate = prompt + qMax<qint64>(0, output);
    if (contextLimit > 0 && estimate > contextLimit) break; // impossible prompt
    return int(qBound<qint64>(0, estimate, qint64(INT_MAX)));
  }
  return int(qMin<qint64>(charTokens, INT_MAX));
}

int estimateContextTokens(const QVector<Message> &messages, int contextLimit)
{
  return estimateContextTokensUpTo(messages, int(messages.size()), contextLimit);
}

int autoCompactThresholdTokens(int contextLimit)
{
  if (contextLimit <= 0) return AUTO_COMPACT_AT_TOKENS;
  // DSH: min(window * 0.8, window - headroom); keep a sane floor so tiny
  // windows still leave room for system prompt + tools + reply.
  const int byRatio = int(contextLimit * 0.8);
  const int byHeadroom = contextLimit - 65536;
  const int threshold = byHeadroom > 0 ? qMin(byRatio, byHeadroom) : byRatio;
  return qBound(8000, threshold, qMax(8000, contextLimit - 4096));
}

bool shouldAutoCompact(const QVector<Message> &messages, int contextLimit)
{
  if (messages.size() <= 1) return false;
  return estimateContextTokens(messages, contextLimit) >= autoCompactThresholdTokens(contextLimit);
}

int compactionCutIndex(const QVector<Message> &messages)
{
  if (messages.size() <= 1) return 0;
  const auto isGoalRound = [](const Message &message) {
    return message.extra.value(QStringLiteral("goalRound")).toBool(false);
  };
  int cut = qMax(1, messages.size() - 2);
  while (cut > 0 && (!messages[cut].isUser() || isGoalRound(messages[cut]))) --cut;
  if (cut <= 0) {
    cut = qMax(1, messages.size() - 2);
    while (cut > 0 && !messages[cut].isUser()) --cut;
  }
  if (cut <= 0) {
    // Single-turn session (one user message total): there is no earlier
    // turn boundary to cut at, but manual /compact must still work —
    // keep only the last message and let the kept-span shrink
    // (shrinkKeptMessagesForCompaction) cut its bulk instead.
    return messages.size() - 1;
  }
  return cut;
}

QStringList importantFacts(const QVector<Message> &messages, int limit, int maxChars)
{
  static const QRegularExpression patterns[] = {
      QRegularExpression(QStringLiteral("https?://[^\\s)\\]\"'<>`]+")),
      QRegularExpression(QStringLiteral("\\b[A-Z][A-Z0-9_]{2,}\\s*=\\s*(?:\"[^\"\\n]*\"|'[^'\\n]*'|[^\\s]+)")),
      QRegularExpression(QStringLiteral("\\b(?:password|passwd|token|secret|api[_-]?key)\\s*[:=]\\s*\\S+"),
                         QRegularExpression::CaseInsensitiveOption),
      QRegularExpression(QStringLiteral("\\b(?:sk|pk|ghp|gho|github_pat|xox[abp])[-_][A-Za-z0-9_-]{8,}")),
      QRegularExpression(QStringLiteral("(?:~|\\.)?/[\\w.-]+(?:/[\\w.-]+)+")),
  };
  QSet<QString> seen;
  QStringList facts;
  int chars = 0;
  for (const Message &message : messages) {
    if (message.content.isEmpty()) continue;
    for (const QRegularExpression &pattern : patterns) {
      auto it = pattern.globalMatch(message.content);
      while (it.hasNext()) {
        const QString fact = redactSecrets(it.next().captured(0).trimmed()).left(500);
        if (fact.isEmpty() || fact == QStringLiteral("[REDACTED]") || seen.contains(fact)) continue;
        seen.insert(fact);
        chars += fact.size() + 1;
        if (chars > maxChars) return facts;
        facts.append(fact);
        if (facts.size() >= limit) return facts;
      }
    }
  }
  return facts;
}

QString compactionTranscript(const QVector<Message> &older)
{
  const auto collapse = [](const QString &text) {
    // Redact before collapsing so assignments split across lines still match.
    return redactSecrets(text).replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" ")).trimmed();
  };
  QStringList parts;
  qint64 total = 0;
  const auto appendCapped = [&](const QString &line) {
    parts.append(line);
    total += line.size() + 2;
  };
  for (const Message &message : older) {
    if (total > 60000) break;
    if (message.isUser()) {
      appendCapped(QStringLiteral("User: ") + collapse(message.content).left(3000));
      continue;
    }
    if (!message.isAssistant()) {
      appendCapped(QStringLiteral("Tool: ") + collapse(message.content).left(3000));
      continue;
    }
    if (!message.content.isEmpty()) {
      appendCapped(QStringLiteral("Assistant: ") + collapse(message.content).left(3000));
    }
    if (!message.reasoning.isEmpty()) {
      appendCapped(QStringLiteral("Assistant reasoning: ") + collapse(message.reasoning).left(1000));
    }
    for (const ToolCall &call : message.toolCalls) {
      if (total > 60000) break;
      const QString args = QString::fromUtf8(QJsonDocument(call.input).toJson(QJsonDocument::Compact)).left(500);
      appendCapped(QStringLiteral("Assistant tool call: %1(%2)").arg(call.name, args));
      const QString output = call.output.isEmpty() ? QStringLiteral("(no output)") : collapse(call.output).left(2000);
      appendCapped((call.status == QStringLiteral("failed") ? QStringLiteral("Tool error: ")
                                                            : QStringLiteral("Tool result: "))
                   + output);
    }
  }
  return parts.join(QStringLiteral("\n\n")).left(60000);
}

QString compactionMessageTranscript(const Message &message)
{
  const auto full = [](const QString &text) {
    return redactSecrets(text).trimmed();
  };
  QStringList parts;
  if (message.isUser()) {
    if (!message.content.isEmpty()) parts.append(QStringLiteral("User: ") + full(message.content));
  } else if (!message.isAssistant()) {
    if (!message.content.isEmpty()) parts.append(QStringLiteral("Tool: ") + full(message.content));
  } else {
    if (!message.content.isEmpty()) parts.append(QStringLiteral("Assistant: ") + full(message.content));
    if (!message.reasoning.isEmpty())
      parts.append(QStringLiteral("Assistant reasoning: ") + full(message.reasoning));
    for (const ToolCall &call : message.toolCalls) {
      const QString args =
          QString::fromUtf8(QJsonDocument(call.input).toJson(QJsonDocument::Compact));
      parts.append(QStringLiteral("Assistant tool call: %1(%2)").arg(call.name, redactSecrets(args)));
      const QString output = call.output.isEmpty() ? QStringLiteral("(no output)") : full(call.output);
      parts.append((call.status == QStringLiteral("failed") ? QStringLiteral("Tool error: ")
                                                            : QStringLiteral("Tool result: "))
                   + output);
    }
  }
  return parts.join(QStringLiteral("\n\n"));
}

QString btwContextSnapshot(const QVector<Message> &messages, const QString &liveTail, int maxMessages,
                           int maxChars)
{
  const int start = qMax(0, int(messages.size()) - qMax(1, maxMessages));
  QString text = compactionTranscript(messages.mid(start));
  const QString tail = redactSecrets(liveTail).trimmed();
  if (!tail.isEmpty()) {
    if (!text.isEmpty()) text += QStringLiteral("\n\n");
    text += QStringLiteral("Assistant (in progress): ") + tail.right(1500);
  }
  if (text.isEmpty()) return QStringLiteral("(no conversation yet)");
  if (maxChars > 0 && text.size() > maxChars) {
    const QString marker = QStringLiteral("…(earlier context trimmed)\n");
    text = marker + text.right(qMax(0, maxChars - int(marker.size())));
  }
  return text;
}

int pruneOldToolOutputs(QVector<Message> &messages, int keepRecentTurns, int maxChars)
{
  // Protected tail: the last keepRecentTurns user-opened turns stay verbatim
  // (Kilo PRUNE_PROTECT semantics, turn-granular).
  int userTurns = 0;
  int protectFrom = messages.size();
  for (int i = messages.size() - 1; i >= 0; --i) {
    if (messages[i].isUser()) {
      ++userTurns;
      if (userTurns > keepRecentTurns) break; // protectFrom already at the oldest kept turn
      protectFrom = i;
    }
  }
  int cleared = 0;
  for (int i = 0; i < protectFrom && i < messages.size(); ++i) {
    for (ToolCall &call : messages[i].toolCalls) {
      if (call.output.size() <= maxChars) continue;
      call.output = QStringLiteral("[Old tool result content cleared]");
      ++cleared;
    }
  }
  return cleared;
}

QString pruneToolOutputForModel(const QString &output, int thresholdChars, int headChars,
                                int tailChars)
{
  if (output.size() <= thresholdChars) return output;
  static const QString marker = QStringLiteral(
      "\n\n[... tool result middle pruned to save context; use read_file offset/limit or re-run to inspect ...]\n\n");
  const int head = qMax(0, headChars);
  const int tail = qMax(0, tailChars);
  if (head + marker.size() + tail >= output.size()) return output;
  return output.left(head) + marker + output.right(tail);
}

int pruneModelToolOutputs(QVector<Message> &messages, int thresholdChars, int headChars,
                          int tailChars)
{
  int pruned = 0;
  for (Message &message : messages) {
    for (ToolCall &call : message.toolCalls) {
      const QString next = pruneToolOutputForModel(call.output, thresholdChars, headChars, tailChars);
      if (next == call.output) continue;
      call.output = next;
      ++pruned;
    }
  }
  return pruned;
}

int shrinkKeptMessagesForCompaction(QVector<Message> &messages, int maxContentChars,
                                    int maxOutputChars)
{
  static const QString contentMarker =
      QStringLiteral("\n\n[... compacted: middle of this long message removed; "
                     "use /uncompact to restore ...]\n\n");
  static const QString outputMarker =
      QStringLiteral("\n[... compacted: middle of this tool result removed ...]\n");
  int shrunk = 0;
  for (Message &message : messages) {
    if (message.content.size() > maxContentChars) {
      const int head = maxContentChars / 5;
      const int tail = qMax(0, maxContentChars - head - contentMarker.size());
      message.content = message.content.left(head) + contentMarker + message.content.right(tail);
      ++shrunk;
      // Mirror the cut in the rendered text parts (budget walk, same as
      // the streaming-loop sanitizer): parts are what the transcript
      // shows and what gets persisted.
      int budget = message.content.size();
      for (int i = 0; i < message.parts.size(); ++i) {
        QJsonObject part = message.parts[i].toObject();
        if (part.value(QStringLiteral("type")).toString() != QStringLiteral("text")) continue;
        QString partText = part.value(QStringLiteral("text")).toString();
        if (partText.size() <= budget) {
          budget -= partText.size();
          continue;
        }
        partText.truncate(qMax(0, budget));
        part[QStringLiteral("text")] = partText;
        message.parts[i] = part;
        budget = 0;
      }
    }
    for (ToolCall &call : message.toolCalls) {
      if (call.output.size() <= maxOutputChars) continue;
      const int head = maxOutputChars * 3 / 8;
      const int tail = qMax(0, maxOutputChars - head - outputMarker.size());
      call.output = call.output.left(head) + outputMarker + call.output.right(tail);
      ++shrunk;
    }
  }
  return shrunk;
}

QHash<QString, int> parseModelContextLimits(const QJsonObject &catalog)
{
  QHash<QString, int> result;
  QStringList providers = {QStringLiteral("opencode"), QStringLiteral("openai"), QStringLiteral("anthropic"),
                           QStringLiteral("google"), QStringLiteral("xai"), QStringLiteral("mistral"),
                           QStringLiteral("deepseek"), QStringLiteral("qwen")};
  for (auto it = catalog.constBegin(); it != catalog.constEnd(); ++it) {
    if (!providers.contains(it.key())) providers.append(it.key());
  }
  for (const QString &provider : providers) {
    const QJsonObject models = catalog.value(provider).toObject().value(QStringLiteral("models")).toObject();
    for (auto it = models.constBegin(); it != models.constEnd(); ++it) {
      const int limit = int(it.value().toObject().value(QStringLiteral("limit")).toObject()
                                .value(QStringLiteral("context")).toDouble());
      if (limit <= 0) continue;
      result.insert(provider + QLatin1Char('/') + it.key(), limit);
      if (!result.contains(it.key())) result.insert(it.key(), limit);
    }
  }
  return result;
}

bool findRepeatedTextLoop(const QString &text, int *loopStart, int *period)
{
  if (loopStart) *loopStart = -1;
  if (period) *period = 0;
  const int size = text.size();
  if (size < 64) return false;
  // Only the tail matters: a loop that started earlier has long since been
  // truncated by the streaming check, and scanning the whole history of a
  // months-long session on every check would be quadratic waste.
  const int windowStart = qMax(0, size - 16384);
  for (int p = 1; p <= 1024; ++p) {
    // Length of the p-periodic suffix ending at `size`.
    int matched = p;
    for (int i = size - 1; i >= windowStart + p; --i) {
      if (text[i] != text[i - p]) break;
      ++matched;
    }
    const int reps = matched / p;
    const int needReps = (p == 1) ? 40 : (p <= 8 ? 8 : 5);
    if (reps >= needReps && matched >= 48) {
      if (loopStart) *loopStart = size - matched;
      if (period) *period = p;
      return true;
    }
  }
  return false;
}

QStringList claimedMissingPaths(const QString &text, const QString &workspaceRoot)
{
  static const QRegularExpression verb(
      QStringLiteral("\\b(created|edited|wrote|updated|modified|added)\\b"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression pathRe(
      QStringLiteral("((?:[A-Za-z]:)?(?:~|\\.)?/[\\w.\\-]+(?:/[\\w.\\-]+)+|[\\w.\\-]+(?:/[\\w.\\-]+)+|[\\w\\-]+\\.[A-Za-z0-9]{1,10})"));
  QSet<QString> seen;
  QStringList missing;
  auto it = verb.globalMatch(text);
  while (it.hasNext()) {
    const auto match = it.next();
    const int lineEnd = text.indexOf(QLatin1Char('\n'), int(match.capturedEnd()));
    const int segEnd = lineEnd < 0 ? text.size() : lineEnd;
    const QString seg = text.mid(int(match.capturedEnd()),
                                 qMin(200, segEnd - int(match.capturedEnd())));
    auto pit = pathRe.globalMatch(seg);
    while (pit.hasNext()) {
      QString cand = pit.next().captured(1);
      while (!cand.isEmpty() && QStringLiteral(".,:;)\"'`").contains(cand.right(1)))
        cand.chop(1);
      if (cand.size() < 3 || cand.contains(QLatin1Char('*')) || cand.contains(QLatin1Char('?')))
        continue;
      // Bare "name.ext" candidates need an alphabetic extension and a
      // non-numeric stem, or dates/versions ("2026.12") false-positive.
      const int dot = cand.lastIndexOf(QLatin1Char('.'));
      const int slash = cand.lastIndexOf(QLatin1Char('/'));
      if (slash < 0 && dot > 0) {
        const QString stem = cand.left(dot);
        const QString ext = cand.mid(dot + 1);
        bool stemNumeric = !stem.isEmpty() && stem.at(0).isDigit();
        bool extHasLetter = false;
        for (const QChar c : ext) extHasLetter = extHasLetter || c.isLetter();
        if (stemNumeric || !extHasLetter) continue;
      }
      QString resolved;
      if (cand.startsWith(QLatin1Char('~')))
        resolved = QDir::homePath() + cand.mid(1);
      else if (QFileInfo(cand).isAbsolute())
        resolved = cand;
      else
        resolved = workspaceRoot + QLatin1Char('/') + cand;
      if (!QFileInfo::exists(resolved) && !seen.contains(cand)) {
        seen.insert(cand);
        missing.append(cand);
      }
    }
  }
  return missing;
}

int contextLimitHintFromModelId(const QString &modelId)
{
  static const QHash<QString, int> hints{{QStringLiteral("1m"), 1000000},
                                         {QStringLiteral("200k"), 200000},
                                         {QStringLiteral("256k"), 256000},
                                         {QStringLiteral("128k"), 128000},
                                         {QStringLiteral("64k"), 64000},
                                         {QStringLiteral("32k"), 32000}};
  const QString tail = modelId.section(QLatin1Char('/'), -1).toLower();
  QString token;
  const auto check = [&token]() {
    const int value = hints.value(token, 0);
    token.clear();
    return value;
  };
  for (const QChar c : tail) {
    if (c.isLetterOrNumber())
      token += c;
    else if (const int value = check())
      return value;
  }
  return check();
}

} // namespace lazycoder
