// Token accounting shared by the engines and the usage views. Port of
// qoder-rebuild/src/shared/tokens.js.
#pragma once

#include <QJsonObject>
#include <QString>

namespace lazycoder {

// Normalizes a raw provider usage object (input_tokens/prompt_tokens,
// completion_tokens_details, prompt_tokens_details, …) into the stored shape
// {inputTokens, outputTokens, totalTokens[, cacheReadTokens]
// [, cacheWriteTokens][, reasoningTokens][, costUsd]}. Returns an empty
// object when nothing countable is present.
QJsonObject normalizeUsage(const QJsonObject &usage);

// Merges two normalized usage objects (either may be empty). A reported
// cost is kept when it is zero (free models) so it stays distinguishable
// from an unreported (unknown) cost.
QJsonObject mergeUsage(const QJsonObject &a, const QJsonObject &b);

// User-configured per-model prices, USD per 1M tokens. Keys are model ids
// (variant suffixes such as "#high" are ignored when matching); each value
// is {input, output, cache}. Never derived from anywhere but user input.
struct ModelPrice {
  bool known = false;
  double inputPerMillion = 0;
  double outputPerMillion = 0;
  double cachePerMillion = 0;
  double cacheWritePerMillion = 0;
};
ModelPrice modelPriceFor(const QJsonObject &pricing, const QString &model);
// Built-in USD list prices for common models (free models resolve to zero).
// User-configured modelPricing entries always take precedence in modelPriceFor.
ModelPrice builtinModelPrice(const QString &model);

// Cost of one usage object: provider-reported costUsd when present (even
// zero), otherwise the user's configured prices. Input and output costs are
// filled separately whenever prices are known.
struct CostBreakdown {
  bool known = false;
  bool providerReported = false;
  double total = 0;
  bool hasInputCost = false;
  double inputCost = 0;
  bool hasOutputCost = false;
  double outputCost = 0;
};
CostBreakdown computeUsageCost(const QJsonObject &usage, const QJsonObject &pricing,
                               const QString &model);

// $0.00 / $0.0123 / $1.50: two to four decimals, keeping small costs legible.
QString formatUsd(double value);

// Electron formatTokens: 950 -> "950", 1500 -> "1.5k", 100000 -> "100k".
QString formatTokens(qint64 value);

// Electron formatExactTokens: locale grouping ("1,234,567").
QString formatExactTokens(qint64 value);

} // namespace lazycoder
