// Context management for long conversations: estimates the prompt size and
// compacts old history while keeping recent turns, the active goal, links,
// credentials and file paths verbatim.
#pragma once

#include "core/conversationstore.h"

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

// compaction.js ports: provider-usage-aware estimate, auto-compact policy,
// the safe cut index, and the verbatim facts kept beside a model summary.
int estimateContextTokens(const QVector<Message> &messages);
bool shouldAutoCompact(const QVector<Message> &messages);
int compactionCutIndex(const QVector<Message> &messages);
QStringList importantFacts(const QVector<Message> &messages, int limit = 40, int maxChars = 4000);
// Transcript in the main.js compactSession shape (Role: collapsed content).
QString compactionTranscript(const QVector<Message> &older);

} // namespace lazycoder
