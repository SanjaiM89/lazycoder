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
// Prompt size for the next request: the last provider usage when it is
// plausible, otherwise characters/4 over content, tool inputs and outputs.
// Pass the model's context window so impossible cumulative counters can be
// rejected instead of driving auto-compaction on every turn.
int estimateContextTokens(const QVector<Message> &messages, int contextLimit = 0);
// Same estimate over messages[0..count) without copying or scanning the tail;
// the live composer caches it for the finished prefix.
int estimateContextTokensUpTo(const QVector<Message> &messages, int count,
                              int contextLimit = 0);

// Prompt part of a stored usage object (input + cache, minus the cached
// subset when the provider folds it into prompt_tokens).
qint64 promptTokensOf(const QJsonObject &usage);

// Accurate context occupancy only: the per-request prompt an engine recorded
// (message.extra.contextTokens) or a plausible stored provider prompt.
// Returns 0 when nothing accurate is known - status displays must show
// "unknown" rather than an approximation.
int contextPromptTokens(const QVector<Message> &messages, int contextLimit = 0);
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
// Complete, secret-redacted transcript of one message (no per-field or
// 60k truncation): chunked summarization uses this so every message, tool
// call and tool output is processed.
QString compactionMessageTranscript(const Message &message);
// Compact parent-task snapshot for a /btw side session: recent prose,
// reasoning, tool calls and results (secret-redacted), plus the live partial
// answer when the parent turn is still streaming. Tail-first: the most recent
// work survives the character cap.
QString btwContextSnapshot(const QVector<Message> &messages, const QString &liveTail = {},
                           int maxMessages = 10, int maxChars = 12000);
// Clear oversized tool outputs outside the protected recent turns in place
// (DSH tool-result-pruner / Kilo prune): the kept span stays readable while
// its oldest bulk stops costing context on every future turn. Returns the
// number of outputs cleared.
int pruneOldToolOutputs(QVector<Message> &messages, int keepRecentTurns = 2, int maxChars = 2000);
// Deterministic model-bound tool-output pruning (DeepSeek tool-result-pruner
// head/middle/tail shape, Hermes old-result pass): long results keep a head
// and tail with a marker, stable across rounds so prompt prefixes stay
// cacheable and the model can re-read a range instead of carrying the middle
// on every request. Applied to copies, never to stored session messages.
inline constexpr int TOOL_OUTPUT_MODEL_THRESHOLD_CHARS = 8000;
inline constexpr int TOOL_OUTPUT_MODEL_HEAD_CHARS = 5000;
inline constexpr int TOOL_OUTPUT_MODEL_TAIL_CHARS = 1600;
QString pruneToolOutputForModel(const QString &output,
                                int thresholdChars = TOOL_OUTPUT_MODEL_THRESHOLD_CHARS,
                                int headChars = TOOL_OUTPUT_MODEL_HEAD_CHARS,
                                int tailChars = TOOL_OUTPUT_MODEL_TAIL_CHARS);
int pruneModelToolOutputs(QVector<Message> &messages,
                          int thresholdChars = TOOL_OUTPUT_MODEL_THRESHOLD_CHARS,
                          int headChars = TOOL_OUTPUT_MODEL_HEAD_CHARS,
                          int tailChars = TOOL_OUTPUT_MODEL_TAIL_CHARS);
// Manual-compaction shrink for the KEPT span: a single turn can carry
// most of the context bulk (one huge assistant reply, oversized tool
// outputs). Caps each message's content and each tool output to
// head+marker+tail, mirroring the cut in the rendered text parts.
// Returns how many content/output fields were shrunk. Callers archive
// the originals first so /uncompact can restore them verbatim.
int shrinkKeptMessagesForCompaction(QVector<Message> &messages, int maxContentChars = 12000,
                                    int maxOutputChars = 4000);
// models.dev catalog -> per-model context windows, keyed by "provider/model"
// and bare id (same provider priority as parseProviderEffortCatalog).
QHash<QString, int> parseModelContextLimits(const QJsonObject &catalog);

// Degenerate-repetition scan over the tail of `text`: true when the end of
// the text is one short pattern repeated many times (the classic stuck
// model printing the same word/character/block forever). On a hit,
// *loopStart/*period describe the loop so callers can truncate to
// loopStart + period (keeping one instance of the pattern).
bool findRepeatedTextLoop(const QString &text, int *loopStart, int *period);

// Hallucination guard: file paths the text claims were created/edited/
// written/updated that do not exist on disk (relative paths resolve
// against workspaceRoot). Conservative on purpose: the verb and the path
// must share a line, and only existing-check failures are reported.
QStringList claimedMissingPaths(const QString &text, const QString &workspaceRoot);

// Explicit size tokens in a model id ("...-1m", "...-256k") -> window in
// tokens, 0 when the id carries none. Last-resort hint for models the
// catalog/OpenCode endpoint did not describe.
int contextLimitHintFromModelId(const QString &modelId);

} // namespace lazycoder
