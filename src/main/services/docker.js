// Project-scoped Docker access: only containers, volumes and networks that
// belong to the open workspace are listed - never the whole daemon. Agents
// create containers through ordinary shell commands, so the list is derived
// from Docker's own metadata (compose working dir, bind mounts, project
// labels) rather than from anything the app started itself.
import { execFile } from 'node:child_process';
import path from 'node:path';
import { promisify } from 'node:util';

const execFileAsync = promisify(execFile);

const ACTIONS = new Set(['start', 'stop', 'restart', 'remove']);

function within(root, target) {
  if (!root || !target) return false;
  const base = path.resolve(root);
  const value = path.resolve(target);
  return value === base || value.startsWith(base + path.sep);
}

/** Whether one inspected container belongs to the workspace. Exported for tests. */
export function containerInProject(container, workspaceRoot) {
  const labels = container?.Config?.Labels || {};
  if (within(workspaceRoot, labels['com.docker.compose.project.working_dir'])) return true;
  for (const mount of container?.Mounts || []) {
    if (within(workspaceRoot, mount?.Source)) return true;
  }
  return false;
}

/** Whether a volume belongs to the workspace (compose label or project prefix). */
export function volumeInProject(volume, workspaceRoot, projects = []) {
  const labels = volume?.Labels || {};
  if (within(workspaceRoot, labels['com.docker.compose.project.working_dir'])) return true;
  const project = labels['com.docker.compose.project'];
  if (project && projects.includes(project)) return true;
  const name = String(volume?.Name || '');
  return projects.some((entry) => entry && name.startsWith(entry + '_'));
}

function summarizeContainer(container) {
  const labels = container.Config?.Labels || {};
  const ports = [];
  for (const [key, bindings] of Object.entries(container.NetworkSettings?.Ports || {})) {
    for (const binding of bindings || []) ports.push(binding.HostPort + '→' + key.replace('/tcp', ''));
  }
  return {
    id: String(container.Id || '').slice(0, 12),
    name: String(container.Name || '').replace(/^\//, ''),
    image: container.Config?.Image || '',
    state: container.State?.Status || 'unknown',
    running: Boolean(container.State?.Running),
    status: container.State?.Status === 'running' ? 'Up' : (container.State?.Status || 'unknown'),
    ports: ports.slice(0, 6),
    project: labels['com.docker.compose.project'] || null,
    service: labels['com.docker.compose.service'] || null,
    created: container.Created || null
  };
}

export class DockerService {
  constructor({ workspaceRoot = () => null } = {}) {
    this.workspaceRoot = workspaceRoot;
  }

  async docker(args, { timeout = 20000 } = {}) {
    const { stdout } = await execFileAsync('docker', args, { timeout, maxBuffer: 16 * 1024 * 1024 });
    return stdout;
  }

  /** Containers, volumes and networks belonging to the open workspace. */
  async list() {
    const root = this.workspaceRoot();
    if (!root) return { available: true, containers: [], volumes: [], projects: [] };
    try { await this.docker(['version', '--format', '{{.Server.Version}}'], { timeout: 8000 }); }
    catch (error) { return { available: false, error: String(error.stderr || error.message || error).trim().slice(0, 300), containers: [], volumes: [], projects: [] }; }

    const ids = (await this.docker(['ps', '-aq'])).split('\n').filter(Boolean);
    const containers = [];
    const projects = new Set();
    if (ids.length) {
      const inspected = JSON.parse(await this.docker(['inspect', ...ids]));
      for (const container of inspected) {
        if (!containerInProject(container, root)) continue;
        const summary = summarizeContainer(container);
        if (summary.project) projects.add(summary.project);
        containers.push(summary);
      }
    }
    containers.sort((a, b) => Number(b.running) - Number(a.running) || a.name.localeCompare(b.name));

    const volumes = [];
    try {
      const names = (await this.docker(['volume', 'ls', '-q'])).split('\n').filter(Boolean);
      if (names.length) {
        const inspected = JSON.parse(await this.docker(['volume', 'inspect', ...names]));
        for (const volume of inspected) {
          if (!volumeInProject(volume, root, [...projects])) continue;
          volumes.push({ name: volume.Name, driver: volume.Driver || 'local', mountpoint: volume.Mountpoint || '', project: volume.Labels?.['com.docker.compose.project'] || null });
        }
      }
    } catch { /* volumes are optional */ }

    return { available: true, root, containers, volumes, projects: [...projects] };
  }

  async action({ id, action } = {}) {
    const name = String(action || '');
    if (!ACTIONS.has(name)) throw new Error('Unknown docker action');
    if (!/^[a-f0-9]{6,64}$/i.test(String(id || ''))) throw new Error('Invalid container id');
    // Only containers of the open project can be controlled.
    const list = await this.list();
    if (!list.containers.some((container) => container.id.startsWith(String(id)) || String(id).startsWith(container.id))) {
      throw new Error('That container does not belong to this project');
    }
    const args = name === 'remove' ? ['rm', '-f', String(id)] : [name, String(id)];
    await this.docker(args, { timeout: 30000 });
    return true;
  }

  async logs({ id, tail = 200 } = {}) {
    if (!/^[a-f0-9]{6,64}$/i.test(String(id || ''))) throw new Error('Invalid container id');
    const list = await this.list();
    if (!list.containers.some((container) => container.id.startsWith(String(id)) || String(id).startsWith(container.id))) {
      throw new Error('That container does not belong to this project');
    }
    const output = await this.docker(['logs', '--tail', String(Math.max(1, Math.min(2000, Number(tail) || 200))), String(id)]);
    return String(output).slice(-20000);
  }
}
