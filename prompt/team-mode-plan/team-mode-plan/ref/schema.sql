PRAGMA journal_mode=WAL;
PRAGMA foreign_keys=ON;

CREATE TABLE IF NOT EXISTS projects(
  id INTEGER PRIMARY KEY, name TEXT NOT NULL, goal TEXT NOT NULL, repo_path TEXT NOT NULL,
  state TEXT NOT NULL DEFAULT 'draft' CHECK(state IN
    ('draft','planning','awaiting_approval','running','paused','needs_input','final_check','done','failed','stopped')),
  cost_usd REAL NOT NULL DEFAULT 0, cost_cap_usd REAL NOT NULL DEFAULT 5,
  created_at INTEGER NOT NULL, finished_at INTEGER);

CREATE TABLE IF NOT EXISTS tickets(
  id INTEGER PRIMARY KEY, project_id INTEGER NOT NULL REFERENCES projects(id) ON DELETE CASCADE,
  key TEXT NOT NULL, title TEXT NOT NULL, goal TEXT NOT NULL,
  files_json TEXT NOT NULL, check_cmd TEXT NOT NULL, depends_json TEXT NOT NULL DEFAULT '[]',
  status TEXT NOT NULL DEFAULT 'waiting' CHECK(status IN
    ('waiting','ready','working','checking','review','done','failed')),
  owner_role_id TEXT, attempts INTEGER NOT NULL DEFAULT 0, last_feedback TEXT,
  UNIQUE(project_id, key));

CREATE TABLE IF NOT EXISTS events(
  id INTEGER PRIMARY KEY, project_id INTEGER NOT NULL REFERENCES projects(id) ON DELETE CASCADE,
  ticket_id INTEGER, role_id TEXT, type TEXT NOT NULL, text TEXT NOT NULL, created_at INTEGER NOT NULL);

CREATE TABLE IF NOT EXISTS questions(
  id INTEGER PRIMARY KEY, project_id INTEGER NOT NULL REFERENCES projects(id) ON DELETE CASCADE,
  text TEXT NOT NULL, answer TEXT, created_at INTEGER NOT NULL);

CREATE TABLE IF NOT EXISTS channel_links(
  platform TEXT NOT NULL, user_id TEXT NOT NULL, chat_id TEXT NOT NULL,
  current_project INTEGER, PRIMARY KEY(platform, user_id));

CREATE TABLE IF NOT EXISTS pairing(
  code_hash TEXT PRIMARY KEY, expires_at INTEGER NOT NULL, attempts_left INTEGER NOT NULL DEFAULT 5);

CREATE TABLE IF NOT EXISTS outbox(
  id INTEGER PRIMARY KEY, platform TEXT NOT NULL, chat_id TEXT NOT NULL, text TEXT NOT NULL,
  tries INTEGER NOT NULL DEFAULT 0, next_try_at INTEGER NOT NULL DEFAULT 0, sent_at INTEGER);
