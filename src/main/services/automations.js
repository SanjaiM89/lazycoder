import fs from 'node:fs';
import path from 'node:path';
import { randomUUID } from 'node:crypto';

export class AutomationStore {
  constructor(dir) {
    this.file = path.join(dir, 'automations.json');
    this.items = [];
    this.load();
  }

  load() {
    try {
      const raw = JSON.parse(fs.readFileSync(this.file, 'utf8'));
      if (Array.isArray(raw.automations)) this.items = raw.automations;
    } catch { this.items = []; }
  }

  save() {
    fs.mkdirSync(path.dirname(this.file), { recursive: true });
    const tmp = this.file + '.tmp';
    fs.writeFileSync(tmp, JSON.stringify({ automations: this.items }, null, 2));
    fs.renameSync(tmp, this.file);
  }

  list() { return [...this.items]; }

  get(id) { return this.items.find((a) => a.id === id) || null; }

  saveItem(input = {}) {
    const now = Date.now();
    if (input.id) {
      const item = this.get(input.id);
      if (!item) throw new Error('Automation not found');
      Object.assign(item, {
        name: String(input.name ?? item.name).trim().slice(0, 80) || item.name,
        prompt: String(input.prompt ?? item.prompt).slice(0, 20000),
        schedule: String(input.schedule ?? item.schedule).slice(0, 40),
        enabled: Boolean(input.enabled ?? item.enabled),
        updatedAt: now
      });
      this.save();
      return item;
    }
    const item = {
      id: randomUUID(),
      name: String(input.name || 'Untitled automation').trim().slice(0, 80),
      prompt: String(input.prompt || '').slice(0, 20000),
      schedule: String(input.schedule || 'manual').slice(0, 40),
      enabled: true,
      lastRun: null,
      createdAt: now,
      updatedAt: now
    };
    this.items.unshift(item);
    this.save();
    return item;
  }

  remove(id) {
    const before = this.items.length;
    this.items = this.items.filter((a) => a.id !== id);
    if (this.items.length === before) throw new Error('Automation not found');
    this.save();
  }

  markRun(id) {
    const item = this.get(id);
    if (!item) throw new Error('Automation not found');
    item.lastRun = Date.now();
    this.save();
    return item;
  }
}
