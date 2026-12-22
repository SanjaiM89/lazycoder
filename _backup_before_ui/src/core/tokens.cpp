#include "core/tokens.h"

#include <QLocale>

#include <cmath>

namespace lazycoder {

namespace {

qint64 countTokens(const QJsonValue &value)
{
  const double n = value.toDouble(0.0);
  // Clamp in the double domain: llround(1e30) is UB (out of range).
  return n > 0 ? qint64(std::llround(qMin(n, 9e15))) : 0; // qRound() is 32-bit: counts can exceed 2^31
}

} // namespace

QJsonObject normalizeUsage(const QJsonObject &usage)
{
  if (usage.isEmpty()) return {};

  const QJsonObject promptDetails = usage.value(QStringLiteral("prompt_tokens_details")).toObject();
  const QJsonObject completionDetails = usage.value(QStringLiteral("completion_tokens_details")).toObject();

  const qint64 input = usage.contains(QStringLiteral("input_tokens"))
      ? countTokens(usage.value(QStringLiteral("input_tokens")))
      : countTokens(usage.value(QStringLiteral("prompt_tokens")));
  const qint64 output = usage.contains(QStringLiteral("output_tokens"))
      ? countTokens(usage.value(QStringLiteral("output_tokens")))
      : countTokens(usage.value(QStringLiteral("completion_tokens")));
  const qint64 cacheRead = usage.contains(QStringLiteral("cache_read_input_tokens"))
      ? countTokens(usage.value(QStringLiteral("cache_read_input_tokens")))
      : countTokens(promptDetails.value(QStringLiteral("cached_tokens")));
  const qint64 cacheWrite = countTokens(usage.value(QStringLiteral("cache_creation_input_tokens")));
  const qint64 reasoning = usage.contains(QStringLiteral("reasoning_tokens"))
      ? countTokens(usage.value(QStringLiteral("reasoning_tokens")))
      : countTokens(completionDetails.value(QStringLiteral("reasoning_tokens")));
  qint64 total = countTokens(usage.value(QStringLiteral("total_tokens")));
  if (!total) total = input + output;

  if (!input && !output && !cacheRead && !cacheWrite && !total) return {};

  QJsonObject result{{QStringLiteral("inputTokens"), double(input)},
                     {QStringLiteral("outputTokens"), double(output)},
                     {QStringLiteral("totalTokens"), double(total)}};
  if (cacheRead) result[QStringLiteral("cacheReadTokens")] = double(cacheRead);
  if (cacheWrite) result[QStringLiteral("cacheWriteTokens")] = double(cacheWrite);
  if (reasoning) result[QStringLiteral("reasoningTokens")] = double(reasoning);
  const QJsonValue cost = usage.value(QStringLiteral("costUsd"));
  const QJsonValue costSnake = usage.value(QStringLiteral("cost_usd"));
  if (cost.isDouble()) result[QStringLiteral("costUsd")] = cost.toDouble();
  else if (costSnake.isDouble()) result[QStringLiteral("costUsd")] = costSnake.toDouble();
  return result;
}

QJsonObject mergeUsage(const QJsonObject &a, const QJsonObject &b)
{
  if (a.isEmpty()) return b;
  if (b.isEmpty()) return a;
  QJsonObject merged{{QStringLiteral("inputTokens"),
                      double(countTokens(a.value(QStringLiteral("inputTokens")))
                             + countTokens(b.value(QStringLiteral("inputTokens"))))},
                     {QStringLiteral("outputTokens"),
                      double(countTokens(a.value(QStringLiteral("outputTokens")))
                             + countTokens(b.value(QStringLiteral("outputTokens"))))},
                     {QStringLiteral("totalTokens"),
                      double(countTokens(a.value(QStringLiteral("totalTokens")))
                             + countTokens(b.value(QStringLiteral("totalTokens"))))}};
  const qint64 cacheRead = countTokens(a.value(QStringLiteral("cacheReadTokens")))
      + countTokens(b.value(QStringLiteral("cacheReadTokens")));
  const qint64 cacheWrite = countTokens(a.value(QStringLiteral("cacheWriteTokens")))
      + countTokens(b.value(QStringLiteral("cacheWriteTokens")));
  const qint64 reasoning = countTokens(a.value(QStringLiteral("reasoningTokens")))
      + countTokens(b.value(QStringLiteral("reasoningTokens")));
  if (cacheRead) merged[QStringLiteral("cacheReadTokens")] = double(cacheRead);
  if (cacheWrite) merged[QStringLiteral("cacheWriteTokens")] = double(cacheWrite);
  if (reasoning) merged[QStringLiteral("reasoningTokens")] = double(reasoning);
  const double cost = a.value(QStringLiteral("costUsd")).toDouble() + b.value(QStringLiteral("costUsd")).toDouble();
  if (cost != 0.0) merged[QStringLiteral("costUsd")] = cost;
  return merged;
}

QString formatTokens(qint64 value)
{
  qint64 n = value > 0 ? value : 0;
  if (n < 1000) return QString::number(n);
  static const QStringList units{QStringLiteral(""), QStringLiteral("k"), QStringLiteral("M"),
                                 QStringLiteral("B"), QStringLiteral("T"), QStringLiteral("P"),
                                 QStringLiteral("E")};
  int unit = 0;
  double scaled = double(n);
  while (scaled >= 1000 && unit < units.size() - 1) {
    scaled /= 1000;
    ++unit;
  }
  if (unit == 1) {
    if (scaled >= 100) return QString::number(qRound(scaled)) + units[unit];
    QString text = QString::number(scaled, 'f', 1);
    if (text.endsWith(QStringLiteral(".0"))) text.chop(2);
    return text + units[unit];
  }
  if (scaled >= 100) return QString::number(qRound(scaled)) + units[unit];
  QString text = QString::number(scaled, 'f', 1);
  if (text.endsWith(QStringLiteral(".0"))) text.chop(2);
  return text + units[unit];
}

QString formatExactTokens(qint64 value)
{
  return QLocale(QLocale::English).toString(value);
}

} // namespace lazycoder
