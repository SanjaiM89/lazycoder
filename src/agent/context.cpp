#include "agent/context.h"

#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

namespace lazycoder {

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
      const QString value = it.next().captured(0).trimmed();
      if (value.size() < 3 || unique.contains(value)) continue;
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

bool shouldAutoCompact(const QVector<Message> &messages)
{
  if (messages.size() <= 6) return false;
  return estimateContextTokens(messages) >= AUTO_COMPACT_AT_TOKENS;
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
        const QString fact = it.next().captured(0).trimmed().left(500);
        if (fact.isEmpty() || seen.contains(fact)) continue;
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
  QStringList parts;
  qint64 total = 0;
  for (const Message &message : older) {
    const QString prefix = message.isUser() ? QStringLiteral("User: ")
        : message.isAssistant() ? QStringLiteral("Assistant: ") : QStringLiteral("Tool: ");
    const QString line = prefix + QString(message.content).replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" ")).left(3000);
    parts.append(line);
    total += line.size() + 2;
    if (total > 60000) break;
  }
  return parts.join(QStringLiteral("\n\n")).left(60000);
}

} // namespace lazycoder
