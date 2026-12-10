// Background work the agent left running. Engines that own their shell tools
// can move a long command (a dev server) to the background: the tool finishes
// but the process keeps running. The composer lists those until dismissed.

// OpenCode: "Command moved to the background (shell ID: bash_1)." or
// "Command ran 30 seconds and was moved to the background. Do not start ..."
// Require the line-anchored CLI notice so grep/sed/test output quoting the phrase
// "moved to the background" does not register ordinary commands as background shells.
const BACKGROUND_OUTPUT = /^[ \t]*(?:command\s+(?:was\s+)?moved to the background|command ran \d+\s+(?:s|sec|secs|second|seconds)\s+and\s+was\s+moved to the background)(?:\s*\(shell ID:\s*([^)]+)\))?/im;
const BACKGROUND_PID = /^PID:\s*(\d+)\s*$/m;

export function isShellTool(tool) {
  const command = tool?.args?.command;
  return typeof command === 'string' && command.trim() !== '';
}

/**
 * Running shells left by the agent: commands whose output says they moved to
 * the background, plus - when the turn is over - shell tools still running.
 * Entries are ordered oldest first and deduplicated by tool id.
 */
export function backgroundEntries(messages = [], { includeRunning = false } = {}) {
  const entries = [];
  const seen = new Set();
  for (const message of messages) {
    for (const tool of message?.toolCalls || []) {
      if (!isShellTool(tool)) continue;
      const moved = BACKGROUND_OUTPUT.exec(String(tool.output || ''));
      const running = tool.status === 'running';
      if (!moved && !(includeRunning && running)) continue;
      const key = 'shell:' + (tool.id || entries.length);
      if (seen.has(key)) continue;
      seen.add(key);
      entries.push({
        key,
        kind: 'shell',
        command: String(tool.args.command).trim(),
        shellId: moved?.[1]?.trim() || null,
        toolId: tool.id || null,
        messageId: message.id || null,
        // The engine reports the pid it sees; it is resolved to a host process
        // when the user stops the terminal.
        pid: moved ? Number(BACKGROUND_PID.exec(String(tool.output || ''))?.[1]) || null : null,
        status: moved ? 'background' : 'running'
      });
    }
  }
  return entries;
}
