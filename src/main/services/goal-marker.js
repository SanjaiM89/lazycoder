// Engines without app-side goal tools still get an agent-decided goal: the
// model is asked to open its reply with one `GOAL:` line, and this module
// recognizes that line while the answer streams so the UI never shows it.

export const GOAL_MARKER_INSTRUCTION =
  'Before working, decide the session goal. If this request is a multi-step objective, ' +
  'start your reply with exactly one line: GOAL: <short objective in your own words>. ' +
  'Phrase the outcome to achieve; never copy the user message verbatim. ' +
  'Omit the line for questions or single-step requests.';

const MARKER_LINE = /^\s*(?:[-*>]\s*)?(?:\*\*)?goal(?:\*\*)?\s*[:：]\s*(?:\*\*)?\s*(.+)$/i;

/** The objective of a `GOAL:` line, or null when the line is not one. */
export function matchGoalMarker(line) {
  const match = MARKER_LINE.exec(String(line || ''));
  if (!match) return null;
  const objective = match[1].replace(/\*+$/, '').trim().slice(0, 200);
  return objective || null;
}

/**
 * Gate the first streamed line of a reply: it is held until a newline (or a
 * length cap) arrives, so a `GOAL:` line can be swallowed before the UI ever
 * sees it. Everything else is released unchanged.
 */
export function createGoalMarkerGate(onGoal) {
  let buffer = '';
  let decided = false;
  return {
    push(delta) {
      if (decided) return String(delta || '');
      buffer += String(delta || '');
      const newline = buffer.indexOf('\n');
      if (newline === -1 && buffer.length < 240) return '';
      decided = true;
      const line = newline === -1 ? buffer : buffer.slice(0, newline);
      const objective = matchGoalMarker(line);
      const rest = !objective ? buffer : newline === -1 ? '' : buffer.slice(newline + 1);
      buffer = '';
      if (objective) onGoal?.(objective);
      return rest;
    },
    flush() {
      if (decided) return '';
      decided = true;
      const rest = buffer;
      buffer = '';
      const newline = rest.indexOf('\n');
      const objective = matchGoalMarker(newline === -1 ? rest : rest.slice(0, newline));
      if (!objective) return rest;
      onGoal?.(objective);
      return newline === -1 ? '' : rest.slice(newline + 1);
    }
  };
}

/** Remove a leading goal marker line from a finished message. */
export function stripGoalMarker(text) {
  return String(text ?? '').replace(/^[ \t]*(?:[-*>][ \t]*)?(?:\*\*)?goal(?:\*\*)?[ \t]*[:：][^\n]*\n?/i, '');
}
