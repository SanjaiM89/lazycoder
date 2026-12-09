// Context accounting for automatic compaction.
//
// The shell shows a 200,000-token window, so compaction keeps the same budget:
// once an estimated prompt crosses the threshold, older turns are replaced by a
// summary before the next request is sent.

export const CONTEXT_WINDOW = 200000;
export const AUTO_COMPACT_RATIO = 0.75;
export const AUTO_COMPACT_AT = Math.round(CONTEXT_WINDOW * AUTO_COMPACT_RATIO);

/**
 * Best available size of the prompt the next request would send. The provider's
 * own usage for the last turn is exact; without it, fall back to a character
 * estimate over the stored transcript.
 */
export function estimateContextTokens(messages = []) {
  for (let i = messages.length - 1; i >= 0; i -= 1) {
    const usage = messages[i]?.usage;
    if (!usage) continue;
    const prompt = Number(usage.inputTokens || 0) + Number(usage.cacheReadTokens || 0) + Number(usage.cacheWriteTokens || 0);
    if (prompt > 0) return prompt + Number(usage.outputTokens || 0);
  }
  let chars = 0;
  for (const message of messages) {
    chars += String(message?.content || '').length;
    for (const call of message?.toolCalls || []) {
      chars += String(call?.output || '').length + String(JSON.stringify(call?.args || {})).length;
    }
  }
  return Math.round(chars / 4);
}

/** Whether a session is big enough to compact before its next turn. */
export function shouldAutoCompact(messages = []) {
  if (messages.length <= 6) return false;
  return estimateContextTokens(messages) >= AUTO_COMPACT_AT;
}

/**
 * Index of the first message to keep: a plain user turn, far enough from the
 * end that at least two recent messages survive. `0` means there is nothing
 * safe to compact.
 */
export function compactionCutIndex(messages = []) {
  if (messages.length <= 4) return 0;
  let cutIndex = Math.max(1, messages.length - 2);
  while (cutIndex > 0 && (messages[cutIndex]?.role !== 'user' || messages[cutIndex]?.goalRound)) cutIndex -= 1;
  if (cutIndex <= 0) {
    cutIndex = Math.max(1, messages.length - 2);
    while (cutIndex > 0 && messages[cutIndex]?.role !== 'user') cutIndex -= 1;
  }
  return Math.max(0, cutIndex);
}

// Details that matter after compaction and are easy for a model summary to
// drop: links, credentials, environment values, ids and file paths.
const IMPORTANT_PATTERNS = [
  /https?:\/\/[^\s)\]"'<>`]+/g,
  /\b[A-Z][A-Z0-9_]{2,}\s*=\s*(?:"[^"\n]*"|'[^'\n]*'|[^\s]+)/g,
  /\b(?:password|passwd|token|secret|api[_-]?key)\s*[:=]\s*\S+/gi,
  /\b(?:sk|pk|ghp|gho|github_pat|xox[abp])[-_][A-Za-z0-9_-]{8,}/g,
  /(?:~|\.)?\/[\w.-]+(?:\/[\w.-]+)+/g
];

/**
 * Distinct important details from a set of messages, in order of appearance.
 * They are kept verbatim next to the summary so links, passwords and paths
 * survive compaction.
 */
export function importantFacts(messages = [], { limit = 40, maxChars = 4000 } = {}) {
  const seen = new Set();
  const facts = [];
  let chars = 0;
  for (const message of messages) {
    const text = String(message?.content || '');
    if (!text) continue;
    for (const pattern of IMPORTANT_PATTERNS) {
      for (const match of text.match(pattern) || []) {
        const fact = match.trim().slice(0, 500);
        if (!fact || seen.has(fact)) continue;
        seen.add(fact);
        chars += fact.length + 1;
        if (chars > maxChars) return facts;
        facts.push(fact);
        if (facts.length >= limit) return facts;
      }
    }
  }
  return facts;
}
