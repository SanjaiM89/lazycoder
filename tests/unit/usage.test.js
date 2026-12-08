import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { UsageService } from '../../src/main/services/usage.js';

test('UsageService aggregates own session usage across positional and object arguments', async () => {
  const now = Date.now();
  const store = {
    sessions: [
      {
        id: 's1',
        updatedAt: now,
        model: 'gpt-4o',
        messages: [
          {
            role: 'assistant',
            createdAt: now - 1000,
            model: 'gpt-4o',
            usage: { inputTokens: 120, cacheReadTokens: 20, outputTokens: 30, reasoningTokens: 5, costUsd: 0.01 }
          }
        ]
      }
    ]
  };
  const service = new UsageService({ store });
  service.collectClaude = async () => ({ id: 'claude', label: 'Claude Code', status: 'missing', sessions: 0, message: null });
  service.collectOpenCode = async () => ({ id: 'opencode', label: 'OpenCode', status: 'missing', sessions: 0, message: null });
  service.collectAntigravity = async () => ({ id: 'antigravity', label: 'Antigravity', status: 'missing', sessions: 0, message: null });

  const a = await service.summary({ days: 7, force: true });
  const b = await service.summary(7, { force: true });
  assert.equal(a.days, 7);
  assert.equal(b.days, 7);
  assert.equal(a.totals.tokens, 150);
  assert.equal(a.totals.input, 100);
  assert.equal(a.totals.cacheRead, 20);
  assert.equal(a.totals.output, 30);
  assert.equal(a.providers[0].kind, 'lazycoder');
});

test('collectAntigravity checks candidate roots without throwing ReferenceError', async () => {
  const originalHome = os.homedir;
  const fakeHome = fs.mkdtempSync(path.join(os.tmpdir(), 'qoder-agy-home-'));
  fs.mkdirSync(path.join(fakeHome, '.gemini', 'antigravity', 'conversations'), { recursive: true });
  os.homedir = () => fakeHome;
  try {
    const service = new UsageService({ store: { sessions: [] } });
    const records = [];
    const status = await service.collectAntigravity(0, Date.now(), records);
    assert.equal(status.status, 'ok');
    assert.equal(status.sessions, 0);
  } finally {
    os.homedir = originalHome;
  }
});
