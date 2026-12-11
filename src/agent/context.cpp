#include "agent/context.h"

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
    total += estimateTokens(message.reasoning);
    for (const ToolCall &call : message.toolCalls) total += estimateTokens(call.output);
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

int estimateContextTokens(const QVector<Message> &messages)
{
  // The provider's own usage for the last turn is exact when present.
  for (int i = messages.size() - 1; i >= 0; --i) {
    const QJsonObject usage = messages[i].usage;
    if (usage.isEmpty()) continue;
    const qint64 prompt = qint64(usage.value(QStringLiteral("inputTokens")).toDouble())
        + qint64(usage.value(QStringLiteral("cacheReadTokens")).toDouble())
        + qint64(usage.value(QStringLiteral("cacheWriteTokens")).toDouble());
    if (prompt > 0) return int(prompt + usage.value(QStringLiteral("outputTokens")).toDouble());
  }
  qint64 chars = 0;
  for (const Message &message : messages) {
    chars += message.content.size();
    for (const ToolCall &call : message.toolCalls) {
      chars += call.output.size();
      chars += QJsonDocument(call.input).toJson(QJsonDocument::Compact).size();
    }
  }
  return int(chars / 4);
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
  if (messages.size() <= 6) return false;
  return estimateContextTokens(messages) >= autoCompactThresholdTokens(contextLimit);
}

int compactionCutIndex(const QVector<Message> &messages)
{
  if (messages.size() <= 4) return 0;
  const auto isGoalRound = [](const Message &message) {
    return message.extra.value(QStringLiteral("goalRound")).toBool(false);
  };
  int cut = qMax(1, messages.size() - 2);
  while (cut > 0 && (!messages[cut].isUser() || isGoalRound(messages[cut]))) --cut;
  if (cut <= 0) {
    cut = qMax(1, messages.size() - 2);
    while (cut > 0 && !messages[cut].isUser()) --cut;
  }
  return qMax(0, cut);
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

} // namespace lazycoder
