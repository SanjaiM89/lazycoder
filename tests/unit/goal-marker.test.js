import test from 'node:test';
import assert from 'node:assert/strict';
import { matchGoalMarker, createGoalMarkerGate, stripGoalMarker } from '../../src/main/services/goal-marker.js';

test('recognizes goal marker lines in common shapes', () => {
  assert.equal(matchGoalMarker('GOAL: Build the login page'), 'Build the login page');
  assert.equal(matchGoalMarker('**Goal:** Wire the API'), 'Wire the API');
  assert.equal(matchGoalMarker('- goal: Ship it'), 'Ship it');
  assert.equal(matchGoalMarker('goal：中文目标'), '中文目标');
  assert.equal(matchGoalMarker('The goal: is not a marker'), null);
  assert.equal(matchGoalMarker('GOAL:'), null);
  assert.equal(matchGoalMarker(''), null);
});

test('gate swallows a marker split across deltas and releases the rest', () => {
  let objective = null;
  const gate = createGoalMarkerGate((value) => { objective = value; });
  assert.equal(gate.push('GO'), '');
  assert.equal(gate.push('AL: Build the '), '');
  assert.equal(gate.push('app\nFirst step'), 'First step');
  assert.equal(objective, 'Build the app');
  // Once decided, deltas pass through untouched.
  assert.equal(gate.push(' more'), ' more');
});

test('gate releases a normal first line unchanged', () => {
  const gate = createGoalMarkerGate(() => { throw new Error('no marker expected'); });
  assert.equal(gate.push('Here is '), '');
  assert.equal(gate.push('the answer\nbody'), 'Here is the answer\nbody');
  assert.equal(gate.push(' more'), ' more');
  assert.equal(gate.flush(), '');
});

test('flush handles a marker without a trailing newline', () => {
  let objective = null;
  const gate = createGoalMarkerGate((value) => { objective = value; });
  gate.push('GOAL: quick goal');
  assert.equal(gate.flush(), '');
  assert.equal(objective, 'quick goal');
});

test('flush returns pending text when the first line is not a marker', () => {
  const gate = createGoalMarkerGate(() => {});
  gate.push('partial answer');
  assert.equal(gate.flush(), 'partial answer');
});

test('strips only a leading marker line from a finished message', () => {
  assert.equal(stripGoalMarker('GOAL: Build it\nDone.'), 'Done.');
  assert.equal(stripGoalMarker('**Goal:** Build it\nDone.'), 'Done.');
  assert.equal(stripGoalMarker('Done.\nGOAL: not at the start'), 'Done.\nGOAL: not at the start');
  assert.equal(stripGoalMarker(''), '');
});
