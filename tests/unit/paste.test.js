import test from 'node:test';
import assert from 'node:assert/strict';
import { pastedTextDisposition, nextPastedTextName, isPasteAsTextShortcut, PASTED_TEXT_ATTACHMENT_THRESHOLD_BYTES } from '../../src/renderer/paste.js';

test('small pastes stay inline and large ones become attachments', () => {
  assert.equal(pastedTextDisposition('hello'), 'inline');
  assert.equal(pastedTextDisposition('x'.repeat(PASTED_TEXT_ATTACHMENT_THRESHOLD_BYTES - 1)), 'inline');
  assert.equal(pastedTextDisposition('x'.repeat(PASTED_TEXT_ATTACHMENT_THRESHOLD_BYTES)), 'attachment');
  // Byte-based: multi-byte characters cross the threshold earlier.
  assert.equal(pastedTextDisposition('é'.repeat(PASTED_TEXT_ATTACHMENT_THRESHOLD_BYTES / 2)), 'attachment');
});

test('paste-as-text and non-attachable composers keep everything inline', () => {
  assert.equal(pastedTextDisposition('x'.repeat(40000), { bypass: true }), 'inline');
  assert.equal(pastedTextDisposition('x'.repeat(40000), { canAttach: false }), 'inline');
  assert.equal(pastedTextDisposition(''), 'inline');
});

test('pasted text file names stay unique', () => {
  assert.equal(nextPastedTextName([]), 'pasted-text.txt');
  assert.equal(nextPastedTextName(['pasted-text.txt']), 'pasted-text-2.txt');
  assert.equal(nextPastedTextName(['PASTED-TEXT.TXT', 'pasted-text-2.txt']), 'pasted-text-3.txt');
});

test('the paste-as-text shortcut is Ctrl+Shift+V (Cmd on macOS)', () => {
  const base = { key: 'v', shiftKey: true, altKey: false };
  assert.equal(isPasteAsTextShortcut({ ...base, ctrlKey: true, metaKey: false }), true);
  assert.equal(isPasteAsTextShortcut({ ...base, ctrlKey: true, metaKey: false }, true), false);
  assert.equal(isPasteAsTextShortcut({ ...base, ctrlKey: false, metaKey: true }, true), true);
  assert.equal(isPasteAsTextShortcut({ ...base, ctrlKey: true, metaKey: false, shiftKey: false }), false);
  assert.equal(isPasteAsTextShortcut({ ...base, key: 'c', ctrlKey: true }), false);
});
