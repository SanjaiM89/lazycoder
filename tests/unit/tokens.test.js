import test from 'node:test';
import assert from 'node:assert/strict';
import { formatTokens } from '../../src/shared/tokens.js';

test('formatTokens scales through billion, trillion and beyond', () => {
  assert.equal(formatTokens(0), '0');
  assert.equal(formatTokens(999), '999');
  assert.equal(formatTokens(1500), '1.5k');
  assert.equal(formatTokens(2500000), '2.5M');
  assert.equal(formatTokens(2500000000), '2.5B');
  assert.equal(formatTokens(3400000000000), '3.4T');
  assert.equal(formatTokens(1200000000000000), '1.2P');
  assert.equal(formatTokens(4.2e18), '4.2E');
});
