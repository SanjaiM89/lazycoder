// Minimal SSE (text/event-stream) parser for OpenAI-compatible chat streams.

// A provider that never terminates a block would grow the buffer without
// bound; refuse instead of leaking memory for the rest of the turn.
const MAX_BUFFER = 8 * 1024 * 1024;

export function createSSEParser(onEvent) {
  let buffer = '';
  return {
    push(chunk) {
      buffer += chunk.replace(/\r\n/g, '\n');
      if (buffer.length > MAX_BUFFER) {
        buffer = '';
        onEvent({ type: 'error', message: 'Stream buffer exceeded the parser limit' });
        return;
      }
      let idx;
      while ((idx = buffer.indexOf('\n\n')) !== -1) {
        const block = buffer.slice(0, idx);
        buffer = buffer.slice(idx + 2);
        const dataLines = [];
        let eventName = '';
        for (const line of block.split('\n')) {
          if (line.startsWith('data:')) dataLines.push(line.slice(5).trimStart());
          else if (line.startsWith('event:')) eventName = line.slice(6).trim();
        }
        if (!dataLines.length) continue;
        const data = dataLines.join('\n');
        if (data === '[DONE]') { onEvent({ type: 'done' }); continue; }
        let parsed;
        try { parsed = JSON.parse(data); }
        catch { onEvent({ type: 'error', message: 'Malformed stream event' }); continue; }
        if (eventName === 'error' || parsed?.error) {
          const message = parsed?.error?.message || parsed?.message || 'The provider reported a stream error';
          onEvent({ type: 'error', message: String(message).slice(0, 500) });
          continue;
        }
        onEvent({ type: 'data', data: parsed });
      }
    },
    flush() {
      if (buffer.trim()) {
        const data = buffer.split('\n').filter((l) => l.startsWith('data:')).map((l) => l.slice(5).trimStart()).join('\n');
        if (data && data !== '[DONE]') {
          try { onEvent({ type: 'data', data: JSON.parse(data) }); } catch { /* partial tail */ }
        }
      }
      buffer = '';
    }
  };
}

export function chunkText(event) {
  const c = event?.choices?.[0];
  return c?.delta?.content ?? c?.message?.content ?? '';
}