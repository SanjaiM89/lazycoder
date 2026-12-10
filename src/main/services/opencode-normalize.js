// Shared normalization helpers for OpenCode CLI JSONL and ACP events, aligned
// with T3 Code's provider-opencode and provider-acp normalization rules.

const SYSTEM_REMINDER_RE = /\n?<system-reminder>[\s\S]*?<\/system-reminder>\n?/gi;
const ENVELOPE_RE =
  /^\s*(?:<path>([\s\S]*?)<\/path>\s*)?(?:<type>(?:file|directory)<\/type>\s*)?<(content|entries)>([\s\S]*?)(?:<\/\2>([\s\S]*))?$/i;

/**
 * Strip OpenCode's `<path>/<type>/<content|entries>` XML wrapper and
 * `<system-reminder>` tags from read/list tool output so the UI renders clean
 * file or directory contents instead of raw XML envelopes.
 */
export function stripOpenCodeEnvelope(raw) {
  if (raw == null) return '';
  let text = String(raw).replace(/\r\n/g, '\n');
  text = text.replace(SYSTEM_REMINDER_RE, '\n').trim();
  const match = text.match(ENVELOPE_RE);
  if (match) {
    const inner = match[3].replace(/^\n+|\n+$/g, '');
    const trailing = (match[4] || '').trim();
    return trailing ? inner + '\n' + trailing : inner;
  }
  return text;
}

const FILE_EDIT_TOOLS = new Set(['edit', 'write', 'write_file', 'multiedit', 'patch', 'apply_patch']);

function normalizeToolName(name) {
  return String(name || '').trim().toLowerCase();
}

/**
 * Derive `{ path, before, after, created }` diff data from OpenCode/ACP tool
 * input/metadata/content so file edit and write tools render line-by-line diffs.
 */
export function extractToolDiff(name, input = {}, metadata = null, contentItems = null) {
  const lower = normalizeToolName(name);
  if (Array.isArray(contentItems)) {
    for (const entry of contentItems) {
      if (entry && entry.type === 'diff') {
        const diffPath = String(entry.path || input?.filePath || input?.path || input?.file || 'file');
        const before = entry.oldText ?? entry.oldString ?? '';
        const after = entry.newText ?? entry.newString ?? entry.content ?? '';
        if (before || after) {
          return {
            path: diffPath,
            created: !before,
            before: String(before).slice(0, 16000),
            after: String(after).slice(0, 16000)
          };
        }
      }
    }
  }
  if (!input || typeof input !== 'object') return null;
  const diffPath = input.filePath || input.path || input.file || metadata?.path || metadata?.filePath;
  const oldStr = input.oldString ?? input.oldText ?? input.old_string;
  const newStr = input.newString ?? input.content ?? input.newText ?? input.new_string;
  if (oldStr !== undefined || newStr !== undefined) {
    if (FILE_EDIT_TOOLS.has(lower) || oldStr !== undefined) {
      const before = String(oldStr ?? '');
      const after = String(newStr ?? '');
      if (before || after) {
        return {
          path: String(diffPath || 'file'),
          created: oldStr === undefined || oldStr === '',
          before: before.slice(0, 16000),
          after: after.slice(0, 16000)
        };
      }
    }
  }
  return null;
}

/**
 * Extract numeric process exit code from OpenCode or ACP tool output metadata.
 */
export function extractToolExitCode(metadata, rawOutput) {
  const candidates = [
    metadata?.exit,
    metadata?.exitCode,
    metadata?.exit_code,
    rawOutput?.exitCode,
    rawOutput?.exit,
    rawOutput?.exit_code,
    rawOutput?.metadata?.exit,
    rawOutput?.metadata?.exitCode,
    rawOutput?.metadata?.exit_code
  ];
  for (const candidate of candidates) {
    if (candidate !== undefined && candidate !== null && Number.isFinite(Number(candidate))) {
      return Number(candidate);
    }
  }
  return undefined;
}

const THINK_TAGS = [
  { open: '<think>', close: '</think>' },
  { open: '<thought>', close: '</thought>' }
];

function trailingTagPrefixLength(text, tag) {
  const lower = text.toLowerCase();
  const maxCheck = Math.min(text.length, tag.length - 1);
  for (let len = maxCheck; len >= 1; len -= 1) {
    if (tag.startsWith(lower.slice(text.length - len))) return len;
  }
  return 0;
}

/**
 * Stateful splitter for streamed model text that may contain inline
 * `<think>...</think>` or `<thought>...</thought>` tags. Splits chunk boundaries
 * cleanly without buffering plain text that contains no `<` prefix.
 */
export function createThinkTagSplitter() {
  let activeClose = null;
  let pending = '';

  const emitChunk = (out, type, delta) => {
    if (!delta) return;
    const last = out[out.length - 1];
    if (last && last.type === type) last.delta += delta;
    else out.push({ type, delta });
  };

  return {
    push(chunk) {
      const out = [];
      let buf = pending + String(chunk || '');
      pending = '';
      while (buf.length > 0) {
        const lower = buf.toLowerCase();
        if (activeClose) {
          const closeIdx = lower.indexOf(activeClose);
          if (closeIdx !== -1) {
            emitChunk(out, 'thinking', buf.slice(0, closeIdx));
            buf = buf.slice(closeIdx + activeClose.length).replace(/^\n{1,2}/, '');
            activeClose = null;
            continue;
          }
          const hold = trailingTagPrefixLength(buf, activeClose);
          if (hold > 0) {
            emitChunk(out, 'thinking', buf.slice(0, buf.length - hold));
            pending = buf.slice(buf.length - hold);
            break;
          }
          emitChunk(out, 'thinking', buf);
          break;
        }

        let bestIdx = -1;
        let matched = null;
        for (const tag of THINK_TAGS) {
          const idx = lower.indexOf(tag.open);
          if (idx !== -1 && (bestIdx === -1 || idx < bestIdx)) {
            bestIdx = idx;
            matched = tag;
          }
        }
        if (matched) {
          emitChunk(out, 'text', buf.slice(0, bestIdx));
          buf = buf.slice(bestIdx + matched.open.length);
          activeClose = matched.close;
          continue;
        }
        let maxHold = 0;
        for (const tag of THINK_TAGS) {
          maxHold = Math.max(maxHold, trailingTagPrefixLength(buf, tag.open));
        }
        if (maxHold > 0) {
          emitChunk(out, 'text', buf.slice(0, buf.length - maxHold));
          pending = buf.slice(buf.length - maxHold);
          break;
        }
        emitChunk(out, 'text', buf);
        break;
      }
      return out;
    },
    flush() {
      const out = [];
      if (pending) {
        emitChunk(out, activeClose ? 'thinking' : 'text', pending);
        pending = '';
      }
      activeClose = null;
      return out;
    }
  };
}
