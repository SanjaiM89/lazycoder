# Agent Swarm

An orchestrator can fan independent, self-contained subtasks out to worker
agents. Every worker runs the existing `AgentLoop` in its own child session:
its own context window, role system prompt, tool allow-list, turn limit and
token accounting. Only a compact result returns to the parent.

The swarm is **not** a second agent loop. It is a queue and policy layer over
the loop that already runs `task` subagents.

## Enabling it

Swarm is off by default. Enable it in **Settings → Agent → Agent swarm** (the
limits are under Generation) or edit `settings.json` directly:

```json
{
  "swarmEnabled": true,
  "swarmMaxConcurrent": 4,
  "swarmMaxDepth": 1,
  "swarmMaxTotalAgents": 20,
  "swarmTokenBudget": 400000,
  "swarmWorkerTimeoutSec": 600
}
```

| Setting | Default | Hard cap | Meaning |
| --- | --- | --- | --- |
| `swarmEnabled` | `false` | - | Offers the swarm tools to the model |
| `swarmMaxConcurrent` | `4` | 16 | Workers running at once per swarm |
| `swarmMaxDepth` | `1` | 3 | Delegation depth (1 = workers cannot spawn) |
| `swarmMaxTotalAgents` | `20` | 200 | Agents created per root task |
| `swarmTokenBudget` | `400000` | - | Input+output tokens per root task |
| `swarmWorkerTimeoutSec` | `600` | - | Wall-clock timeout per worker |

Exceeding a limit cancels the worker gracefully and returns a partial result
marked `partial=true`. A worker can never have more permission than its parent.

## Roles

Roles are markdown files with frontmatter and a system-prompt body:

```markdown
---
name: explorer
description: Read-only codebase search and summarization.
tools: [list_files, read_file, search_files, glob_files]
model: fast
max_turns: 15
max_tokens: 60000
can_write: false
can_spawn: false
---
You are a code exploration specialist. Return the answer, file paths with
line numbers as evidence, and open questions.
```

Load order (later overrides earlier):

1. Built-in roles: `explorer`, `researcher`, `implementer`, `reviewer`, `general`.
2. `~/.harness/agents/*.md`
3. `<user-data>/agents/*.md`
4. `<workspace>/.harness/agents/*.md`
5. `<workspace>/.lazycoder/agents/*.md`

`tools` is an allow-list. An empty list inherits the parent set, but a
non-writing role still loses write/exec tools. `can_write: true` is required
for write and shell tools; `can_spawn: true` is required for nested swarm
tools. Worker prompts always include workspace, platform and date, because
workers do not inherit the parent conversation.

## Workspace isolation

`spawn_agent` takes `workspace`:

| Mode | Behavior |
| --- | --- |
| `shared` (default) | Same directory. A worker that can write must declare `write_paths`; the manager locks those paths for the worker's lifetime and the write/edit tools reject anything outside the declared set. Read-only roles need no paths. |
| `git_worktree` | Creates `.lazycoder/worktrees/<agent-id>` on branch `swarm/<swarm>/<agent-id>`. The worker's file and shell tools are rooted there. On finish the changes are committed on that branch and a diff stat is returned. |
| `temp_copy` | Copies the workspace to a temp directory for non-git projects. Changed files are reported. |

Worktree and temp results are kept for review: `SwarmManager::mergeResult(id,
apply)` performs a `git merge-tree` 3-way check and reports conflicted paths;
it only creates a merge commit when `apply=true` (a user action).
`discardResult(id)` removes the worktree/temp copy and its branch.
Every worker path still goes through `ToolRegistry::resolveInside`, so `..`
and symlinks cannot escape its workspace root.

## Permissions and rate limits

Worker permission prompts are routed to the parent task's UI queue with a
`[worker label]` prefix, and the worker's state becomes `waiting-permission`
until the user answers. A worker can never have more permission than its
parent; write/exec tools also need `can_write: true` in the role. Headless
auto-deny is not implemented yet.

A retry backoff in any worker feeds a shared cooldown that holds back starting
new workers, so a fan-out does not multiply the same 429.

## Shared board and peer messages

`swarm_board` coordinates workers through
`<workspace>/.lazycoder/swarm/<swarm-id>/board.json`:

- `list` - tasks with owner/status/note plus the caller's unread count.
- `add` - create a task.
- `claim` - compare-and-set claim; an already-owned task is refused.
- `update` - owner-only status/note update (`todo`, `claimed`, `done`,
  `blocked`).
- `inbox` - read and mark the caller's peer messages as read.

`message_agent({agent_id, message})` records a peer message and, when the
target is running, steers it into the target's current turn. An idle target
keeps the message in its mailbox for the next resume. Board mutations are
serialized by a mutex.

Worker sessions are archived child sessions, so `swarm.json` is also used on
reload: completed workers are restored in the panel, and anything persisted as
running/queued is shown as `cancelled (interrupted)`.

## Tools exposed to the orchestrator

- `spawn_agent({role, label, task, background?})` - foreground by default.
  Several `spawn_agent` calls in one assistant message start together and
  their results settle in the original call order. Background spawns return
  an agent id and deliver the result as a follow-up turn.
- `wait_agents({agent_ids?, timeout_s?})` - waits for background workers.
- `list_agents()` - state, elapsed time, tokens and current action.
- `cancel_agent({agent_id})` - cancels one worker.
- `swarm_board({action, ...})` - shared task board and mailbox.
- `message_agent({agent_id, message})` - peer message / steer.
- `review_agent({agent_id, focus?})` - spawns a read-only reviewer over a
  finished worker's summary, diff and workspace, and returns its review.

`spawn_agent` also accepts `result_schema`: a small JSON-schema subset
(`type`, `required`, `properties`, `items`, `enum`, `minLength`). An invalid
final answer gets one corrective retry in the same worker session; a second
failure is returned as a failed worker with the validation error.

The orchestrator prompt (only when swarm is enabled) tells the model to
delegate only independent subtasks, put every needed fact in the task text,
launch parallel work in one turn, prefer read-only roles, avoid concurrent
edits to the same files, verify claims, and synthesize rather than paste.

## Implementation map

- `src/agent/swarm.h`, `src/agent/swarm.cpp` - roles, limits, queue,
  budget, timeout, results, JSONL transcripts and `swarm.json`.
- `src/agent/agentloop.cpp` - `spawn_agent` scheduling, tool-role
  enforcement, worker prompt injection and settlement of parent tool calls.
- `src/agent/tools.h`, `src/agent/tools.cpp` - model-facing schemas.
- `src/core/settings.*` - persisted limits.
- `src/ui/swarmpanel.*` - the Qt panel (coalesced model refresh, budget bar,
  worker controls).
- `src/ui/mainwindow.*` - panel placement, auto-open and the read-only worker
  transcript windows.
- `src/ui/settingsdialog.*` - swarm limits/toggle and the Agents role editor.
- `tests/test_swarmpanel.cpp` - 16 streaming workers, coalesced refreshes,
  budget meter and cancel-all.
- `tests/test_swarm.cpp` - limits, queue, concurrency, budget, timeout,
  read-only policy, identical-spawn guard, truncation, path sandbox, shared
  write locks, worktree isolation/merge conflicts, the rate-limit cooldown,
  atomic board claims/mailbox reads, result-schema retry/failure, provider
  cost and reload/resume.
- `tests/test_swarmintegration.cpp` - real loop fan-out against a scripted
  OpenAI-compatible server: three workers overlap, results keep request
  order, a worker write approval is routed to the parent, `review_agent`
  spawns a reviewer, and `spawn_agent` is absent when swarm is disabled.

Transcripts are written under
`<workspace>/.lazycoder/swarm/<swarm-id>/<agent-id>.jsonl`, with a
`swarm.json` summary beside them. Child sessions are archived (hidden from
the sidebar) and linked from their parent tool card.

## Current status

Phases 1-3 are implemented: core engine, role registry, queue/limits,
workspace isolation, declared-write locks, permission routing, the shared
rate-limit cooldown, the Qt swarm panel and the settings controls.

The panel (`Ctrl+Shift+A`, or automatically when the active task spawns a
worker) shows each worker's role/state/time/tokens/current action, a token
budget bar, and Open / Cancel / Merge / Discard / Cancel-all controls. It
refreshes at most every 100 ms. Double-clicking a worker or its tool card
opens that worker's transcript in the normal thread view.

Phase 4 is implemented for shared board, peer mailbox/messages, per-role
model overrides, reload/resume, result-schema validation with one retry, the
`review_agent` reviewer helper and provider-reported cost in the panel
(when the engine returns `cost_usd`; no pricing table is invented).
Swarm worker cards and panel rows open a read-only transcript window, and
Settings → Agents edits the role markdown files (project roles override user
roles, which override the built-ins).
