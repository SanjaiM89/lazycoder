// Minimal SSE (text/event-stream) parser for OpenAI-compatible chat streams.

export function createSSEParser(onEvent) {
  let buffer = '';
  return {
    push(chunk) {
      buffer += chunk.replace(/\r\n/g, '\n');
      let idx;
      while ((idx = buffer.indexOf('\n\n')) !== -1) {
        const block = buffer.slice(0, idx);
        buffer = buffer.slice(idx + 2);
        const dataLines = [];
        for (const line of block.split('\n')) {
          if (line.startsWith('data:')) dataLines.push(line.slice(5).trimStart());
        }
        if (!dataLines.length) continue;
        const data = dataLines.join('\n');
        if (data === '[DONE]') { onEvent({ type: 'done' }); continue; }
        try { onEvent({ type: 'data', data: JSON.parse(data) }); }
        catch { onEvent({ type: 'error', message: 'Malformed stream event' }); }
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