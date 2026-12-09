// Token accounting shared by the main process and the renderer.

function count(value) {
  const n = Number(value);
  return Number.isFinite(n) && n > 0 ? Math.round(n) : 0;
}

export function normalizeUsage(usage) {
  if (!usage || typeof usage !== 'object') return null;
  const inputTokens = count(usage.input_tokens ?? usage.prompt_tokens);
  const outputTokens = count(usage.output_tokens ?? usage.completion_tokens);
  const cacheReadTokens = count(usage.cache_read_input_tokens ?? usage.prompt_tokens_details?.cached_tokens);
  const cacheWriteTokens = count(usage.cache_creation_input_tokens);
  const reasoningTokens = count(usage.reasoning_tokens ?? usage.completion_tokens_details?.reasoning_tokens);
  const totalTokens = count(usage.total_tokens) || inputTokens + outputTokens;
  if (!inputTokens && !outputTokens && !cacheReadTokens && !cacheWriteTokens && !totalTokens) return null;
  const result = { inputTokens, outputTokens, totalTokens };
  if (cacheReadTokens) result.cacheReadTokens = cacheReadTokens;
  if (cacheWriteTokens) result.cacheWriteTokens = cacheWriteTokens;
  if (reasoningTokens) result.reasoningTokens = reasoningTokens;
  if (Number.isFinite(Number(usage.cost_usd))) result.costUsd = Number(usage.cost_usd);
  return result;
}

export function mergeUsage(a, b) {
  if (!a) return b || null;
  if (!b) return a;
  const merged = {
    inputTokens: count(a.inputTokens) + count(b.inputTokens),
    outputTokens: count(a.outputTokens) + count(b.outputTokens),
    totalTokens: count(a.totalTokens) + count(b.totalTokens)
  };
  const cacheRead = count(a.cacheReadTokens) + count(b.cacheReadTokens);
  const cacheWrite = count(a.cacheWriteTokens) + count(b.cacheWriteTokens);
  const reasoning = count(a.reasoningTokens) + count(b.reasoningTokens);
  const cost = Number(a.costUsd || 0) + Number(b.costUsd || 0);
  if (cacheRead) merged.cacheReadTokens = cacheRead;
  if (cacheWrite) merged.cacheWriteTokens = cacheWrite;
  if (reasoning) merged.reasoningTokens = reasoning;
  if (cost) merged.costUsd = cost;
  return merged;
}

export function sumUsage(items) {
  return (items || []).reduce((total, item) => mergeUsage(total, item), null);
}

const TOKEN_UNITS = ['', 'k', 'M', 'B', 'T', 'P', 'E'];

export function formatTokens(value) {
  let n = count(value);
  if (n < 1000) return String(n);
  let unit = 0;
  let scaled = n;
  while (scaled >= 1000 && unit < TOKEN_UNITS.length - 1) { scaled /= 1000; unit += 1; }
  if (unit === 1) return (scaled >= 100 ? Math.round(scaled) : scaled.toFixed(1).replace(/\.0$/, '')) + 'k';
  return (scaled >= 100 ? Math.round(scaled) : scaled.toFixed(1).replace(/\.0$/, '')) + TOKEN_UNITS[unit];
}

export function formatExactTokens(value) {
  return count(value).toLocaleString('en-US');
}
