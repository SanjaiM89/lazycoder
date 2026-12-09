import http from 'node:http';
import { once } from 'node:events';

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

export async function startMockModel() {
  const state = { requests: [] };
  const server = http.createServer(async (req, res) => {
    if (req.url.endsWith('/models')) {
      res.writeHead(200, { 'content-type': 'application/json' });
      res.end(JSON.stringify({ data: [{ id: 'mock-model' }, { id: 'mock-model-mini' }] }));
      return;
    }
    if (!req.url.endsWith('/chat/completions')) {
      res.writeHead(404).end('not found');
      return;
    }
    let raw = '';
    for await (const chunk of req) raw += chunk;
    const body = JSON.parse(raw);
    state.requests.push({ body, authorization: req.headers.authorization || '' });
    const lastUser = [...body.messages].reverse().find((m) => m.role === 'user');
    const text = lastUser?.content || '';
    const review = /review/i.test(text);
    // Only tool results produced after the latest user message belong to this
    // turn. A continuation round carries the previous round's tool exchange in
    // its history above the new user prompt, and that must not count.
    const lastUserIndex = body.messages.map((m) => m.role).lastIndexOf('user');
    const hasToolResult = body.messages.slice(lastUserIndex + 1).some((m) => m.role === 'tool');
    let forcedTool = null;
    // A continuation round is recognized first: its prompt embeds the goal
    // objective, which can contain words like "create file" from the original
    // request and must not replay that tool. Only a real goal-round prompt
    // starts with the marker - a summary prompt may quote one in its transcript.
    if (!hasToolResult && /^<goal_round>/.test(text)) {
      forcedTool = { name: 'goal_complete', arguments: { summary: 'Mock goal finished.' } };
    } else if (!hasToolResult && /start a server/i.test(text)) {
      forcedTool = { name: 'run_command', arguments: { command: "printf 'Command moved to the background (shell ID: bash_1).\\nPID: " + state.backgroundPid + "'" } };
    } else if (!hasToolResult && /create file/i.test(text)) {
      forcedTool = { name: 'write_file', arguments: { path: 'src/tool-created.js', content: 'export const createdByTool = true;\n' } };
    } else if (!hasToolResult && /run command/i.test(text)) {
      forcedTool = { name: 'run_command', arguments: { command: 'printf tool-ok', cwd: '.' } };
    } else if (!hasToolResult && /where am i/i.test(text)) {
      forcedTool = { name: 'read_file', arguments: { path: 'marker.txt' } };
    } else if (!hasToolResult && /how do i make a goal/i.test(text)) {
      forcedTool = { name: 'create_goal', arguments: { objective: 'Agent-set objective', max_rounds: 1 } };
    } else if (!hasToolResult && /ask write/i.test(text)) {
      forcedTool = { name: 'write_file', arguments: { path: 'src/ask-should-not-write.js', content: 'nope' } };
    }
    res.writeHead(200, { 'content-type': 'text/event-stream', 'cache-control': 'no-cache', connection: 'keep-alive' });
    if (/reason please/i.test(text)) {
      res.write('data: ' + JSON.stringify({ choices: [{ delta: { reasoning_content: 'Considering the request carefully. ' } }] }) + '\n\n');
      await sleep(40);
    }
    if (forcedTool) {
      const call = { index: 0, id: 'call_test_1', type: 'function', function: { name: forcedTool.name, arguments: JSON.stringify(forcedTool.arguments) } };
      res.write('data: ' + JSON.stringify({ choices: [{ delta: { tool_calls: [call] } }] }) + '\n\n');
      await sleep(50);
      res.write('data: ' + JSON.stringify({ choices: [{ delta: {}, finish_reason: 'tool_calls' }] }) + '\n\n');
      res.write('data: ' + JSON.stringify({ choices: [], usage: { prompt_tokens: 120, completion_tokens: 30, total_tokens: 150 } }) + '\n\n');
      res.write('data: [DONE]\n\n');
      res.end();
      return;
    }
    // Give the UI a moment to show the running tool in the thinking panel.
    if (hasToolResult) await sleep(1200);
    const afterTool = hasToolResult && /create file/i.test(text)
      ? ['Created `src/tool-created.js` with the exported flag.\n']
      : hasToolResult && /run command/i.test(text)
        ? ['The command printed `tool-ok`.\n']
        : hasToolResult && /where am i/i.test(text)
          ? ['You are in the current project.\n']
        : review
      ? ['## Review\n\n', 'The file is small and focused. `divide` guards against zero.\n\n', '```js\n', 'export function divide(a, b) {\n', '  if (b === 0) throw new Error("division by zero");\n', '  return a / b;\n', '}\n', '```\n']
      : ['This workspace is a tiny demo. `src/math.js` exports **add** and **divide**.\n\n', '```js\n', 'add(2, 3) // 5\n', '```\n'];
    const slow = /slow stream/i.test(text);
    const chunks = slow ? Array.from({ length: 80 }, (_, index) => 'slow chunk ' + index + ' ') : afterTool;
    if (slow) await sleep(2400);
    for (const chunk of chunks) {
      if (res.destroyed) return;
      res.write('data: ' + JSON.stringify({ choices: [{ delta: { content: chunk } }] }) + '\n\n');
      await sleep(slow ? 90 : 45);
    }
    res.write('data: ' + JSON.stringify({ choices: [{ delta: {}, finish_reason: 'stop' }] }) + '\n\n');
    res.write('data: ' + JSON.stringify({ choices: [], usage: { prompt_tokens: 120, completion_tokens: 30, total_tokens: 150 } }) + '\n\n');
    res.write('data: [DONE]\n\n');
    res.end();
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const port = server.address().port;
  return {
    state,
    baseUrl: 'http://127.0.0.1:' + port + '/v1',
    close: () => new Promise((resolve) => server.close(resolve))
  };
}
