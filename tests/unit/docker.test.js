import test from 'node:test';
import assert from 'node:assert/strict';
import { containerInProject, volumeInProject } from '../../src/main/services/docker.js';

const root = '/home/sanjaim/Desktop/Projects/telegram_stream';
const labels = (data) => ({ Config: { Labels: data } });

test('containers are matched by compose working dir or project mounts', () => {
  assert.equal(containerInProject(labels({ 'com.docker.compose.project.working_dir': root + '/backend' }), root), true);
  assert.equal(containerInProject({ Config: { Labels: {} }, Mounts: [{ Source: root + '/data' }] }, root), true);
  // Containers from another project never leak in.
  assert.equal(containerInProject(labels({ 'com.docker.compose.project.working_dir': '/home/sanjaim/Desktop/Projects/Learn' }), root), false);
  assert.equal(containerInProject({ Config: { Labels: {} }, Mounts: [{ Source: '/var/lib/postgres' }] }, root), false);
  // A workspace nested in another project only owns its own containers.
  assert.equal(containerInProject(labels({ 'com.docker.compose.project.working_dir': '/home/sanjaim/Desktop/Projects' }), root), false);
  assert.equal(containerInProject(labels({ 'com.docker.compose.project.working_dir': root }), '/home/sanjaim/Desktop/Projects'), true);
  // A sibling with a shared prefix is not inside the project.
  assert.equal(containerInProject(labels({ 'com.docker.compose.project.working_dir': root + '_old' }), root), false);
  assert.equal(containerInProject(null, root), false);
});

test('volumes are matched by compose label, project name or name prefix', () => {
  assert.equal(volumeInProject({ Name: 'x', Labels: { 'com.docker.compose.project': 'telegram_stream' } }, root, ['telegram_stream']), true);
  assert.equal(volumeInProject({ Name: 'telegram_stream_pgdata' }, root, ['telegram_stream']), true);
  assert.equal(volumeInProject({ Name: 'other_pgdata' }, root, ['telegram_stream']), false);
  assert.equal(volumeInProject({ Name: 'x', Labels: { 'com.docker.compose.project.working_dir': root + '/db' } }, root), true);
  assert.equal(volumeInProject({ Name: 'x', Labels: {} }, root, []), false);
});
