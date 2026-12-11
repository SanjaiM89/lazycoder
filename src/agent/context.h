// Context management for long conversations: estimates the prompt size and
// compacts old history while keeping recent turns, the active goal, links,
// credentials and file paths verbatim.
#pragma once

#include "core/conversationstore.h"

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QVector>

namespace lazycoder {

// compaction.js: the shell shows a 200,000-token window and compacts at 75%.
constexpr int CONTEXT_WINDOW_TOKENS = 200000;
constexpr int AUTO_COMPACT_AT_TOKENS = 150000;

struct ContextOptions {
  int maxChars = 240000; // roughly 60k tokens
  int keepRecentMessages = 24;
};

struct ContextResult {
  QVector<Message> messages;
  bool compacted = false;
  int droppedMessages = 0;
  int estimatedTokens = 0;
};

int estimateTokens(const QString &text);
int estimateTokens(const QVector<Message> &messages);

ContextResult buildContext(const QVector<Message> &messages, const ContextOptions &options = {});

// Extracts material that must never be summarized away: URLs, absolute or
// project-relative paths, and credential-like assignments.
QStringList preservedFacts(const QString &text);

// Replaces credential values (KEY/TOKEN/SECRET/PASSWORD assignments, Bearer
// tokens, sk-/ghp_-style keys) with [REDACTED], keeping variable names.
// Applied to everything compaction extracts or sends to a summarizer: real
// secrets live in the secrets store and reach tools via env injection,
// never via summarized context.
QString redactSecrets(const QString &text);

// compaction.js ports: provider-usage-aware estimate, auto-compact policy,
// the safe cut index, and the verbatim facts kept beside a model summary.
int estimateContextTokens(const QVector<Message> &messages);
// Auto-compact pressure threshold in tokens. With a known model window this
// follows DSH compaction-basic / Kilo overflow: 80% of the window, never
// above window-minus-headroom. Unknown window (0) keeps the legacy 150k.
int autoCompactThresholdTokens(int contextLimit);
bool shouldAutoCompact(const QVector<Message> &messages, int contextLimit = 0);
int compactionCutIndex(const QVector<Message> &messages);
QStringList importantFacts(const QVector<Message> &messages, int limit = 40, int maxChars = 4000);
// Transcript fed to the summarizer: prose plus tool calls/results (outputs
// truncated per tool like Kilo's serialize), so decisions made through
// tools survive compaction instead of vanishing from the summary.
QString compactionTranscript(const QVector<Message> &older);
// Clear oversized tool outputs outside the protected recent turns in place
// (DSH tool-result-pruner / Kilo prune): the kept span stays readable while
// its oldest bulk stops costing context on every future turn. Returns the
// number of outputs cleared.
int pruneOldToolOutputs(QVector<Message> &messages, int keepRecentTurns = 2, int maxChars = 2000);
// models.dev catalog -> per-model context windows, keyed by "provider/model"
// and bare id (same provider priority as parseProviderEffortCatalog).
QHash<QString, int> parseModelContextLimits(const QJsonObject &catalog);

} // namespace lazycoder
