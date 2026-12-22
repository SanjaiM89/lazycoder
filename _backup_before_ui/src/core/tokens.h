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

// Merges two normalized usage objects (either may be empty).
QJsonObject mergeUsage(const QJsonObject &a, const QJsonObject &b);

// Electron formatTokens: 950 -> "950", 1500 -> "1.5k", 100000 -> "100k".
QString formatTokens(qint64 value);

// Electron formatExactTokens: locale grouping ("1,234,567").
QString formatExactTokens(qint64 value);

} // namespace lazycoder
