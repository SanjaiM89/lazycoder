// Paste handling shared with the composer, mirroring T3 Code: large plain-text
// pastes become a text attachment instead of flooding the input, and the
// paste-as-text shortcut (Ctrl/Cmd+Shift+V) always inserts inline.

// Byte-based, like T3: character counts understate Unicode-heavy clipboard text.
export const PASTED_TEXT_ATTACHMENT_THRESHOLD_BYTES = 32 * 1024;

const encoder = new TextEncoder();

/** 'attachment' when a paste should become a file, 'inline' otherwise. */
export function pastedTextDisposition(text, { canAttach = true, bypass = false } = {}) {
  const value = String(text || '');
  if (!value || bypass || !canAttach) return 'inline';
  return value.length >= PASTED_TEXT_ATTACHMENT_THRESHOLD_BYTES ||
    encoder.encode(value).byteLength >= PASTED_TEXT_ATTACHMENT_THRESHOLD_BYTES
    ? 'attachment'
    : 'inline';
}

/** Next free `pasted-text.txt` name for the composer's attachments. */
export function nextPastedTextName(existing = []) {
  const names = new Set(existing.map((name) => String(name || '').toLowerCase()));
  if (!names.has('pasted-text.txt')) return 'pasted-text.txt';
  for (let sequence = 2; ; sequence += 1) {
    const candidate = 'pasted-text-' + sequence + '.txt';
    if (!names.has(candidate)) return candidate;
  }
}

/** Ctrl/Cmd+Shift+V: paste as plain text, never converted to an attachment. */
export function isPasteAsTextShortcut(event, macPlatform = false) {
  if (!event || String(event.key).toLowerCase() !== 'v' || !event.shiftKey || event.altKey) return false;
  return macPlatform ? Boolean(event.metaKey) && !event.ctrlKey : Boolean(event.ctrlKey) && !event.metaKey;
}
