# Team Mode Spec

Source: user task directive (session 2026-12-22).

## 0. How to work
- DON'T push the code to github or do any commit
- Search before you write. NEVER invent file names, class names or APIs.
- Find existing Team Mode code by searching strings.
- Reuse chat view, sidebar project/chat tree, opencode child process launcher.
- Find Qt version in CMakeLists.txt or .pro and write for that version.
- Never block UI thread. Use signals/slots, QProcess, QNetworkAccessManager, QTimer.
- Make small changes. Build after every file. Fix own errors.
- If prompt contradicts real code, trust code and note difference.
- If unsure on big design, STOP and ask.
- Ask before deleting files, changing saved user data, adding third-party lib, or changing outside Team Mode, sidebar chat list, settings page.
- HARD SAFETY RULE: PAPER only. No real orders, no broker creds. Add PAPER_TRADING_ONLY=true and refuse team whose goal mentions live trading.

## 1. What exists now and what is broken
Team Mode page for project "test":
- master prompt algo trading...
- 4 fixed roles on opencode/iceman-free: Tech lead, Senior, Junior A, Junior B
- board columns Waiting 0 / Working 0 / Review 2 / Done 6
- header "6 of 8 done", buttons "Pause all" and "New project"
- input "Give the team a prompt - routed to whoever works on it..." and "Send to team"
- sidebar chats under project: Senior, Junior B, Junior A, Tech lead, last active 12-13 hours ago
Problems P1 deadlock, P2 fixed plan, P3 no goal, P4 no memory sharing, P5 no PM, P6 weak controls.

## 2. Target design
User -> "Tell the Project Manager..." bar -> PM agent (chat shown in sidebar under project, same chat UI)
PM agent -> ACTIONS JSON -> Orchestrator (C++ code, not LLM) validates/executes
Orchestrator -> Worker roles (one opencode child process per task run) -> Reviewer role -> Orchestrator
Orchestrator -> Evaluator (runs LOCKED script, reads number)
Orchestrator: goal reached AND checks pass? yes -> SUCCESS, stop. no -> limits left? -> send results to PM -> PM plans next iteration -> repeat.
Memory: every finished task writes short HANDOFF note -> local notes file (always) + supermemory (when configured). Every new task gets small "team notes" pack.
Orchestrator, task rules, loop limits, evaluator, memory filter are ordinary C++ code. LLMs only think inside roles. Never let LLM decide goal reached.

## 3. Phase 1: Task board rules and deadlock fix
Create types:
enum class TaskStatus { Backlog, Ready, Working, Review, Done, Blocked, Failed };
struct TeamTask {
  QString id;
  QString title, description;
  TaskStatus status = Backlog;
  QString assigneeRole;
  QString reviewerRole; // MUST differ
  QStringList dependsOn;
  int iteration = 0;
  int attempts = 0;
  QString waitingOn; // "" or ANOTHER role id. NEVER own role
  QString resultSummary;
  QDateTime createdAt, updatedAt, lastOutputAt;
};
Allowed status changes:
 Backlog->Ready (when every dependsOn Done)
 Ready->Working
 Working->Review (worker finished with HANDOFF)
 Review->Done (reviewer approve)
 Review->Working (changes_requested; attempts +=1)
 any->Blocked (needs decision; store reason)
 any->Failed (attempts >3 or PM gives up)
 Blocked->Ready (PM or user resolves)
Rules:
 R1 reviewerRole != assigneeRole always. When task enters Review Orchestrator calls pickReviewer(task):
   candidates = active roles kind reviewer (or canReview=true), not assignee, not retired, not rate-limited;
   prefer idle, then fewest queued reviews;
   if none: raise NEED_REVIEWER(taskId) to PM. Never return assignee.
 R2 role "Waiting for X" may only name DIFFERENT role. Remove code producing "Waiting for senior review" on Senior.
 R3 WATCHDOG QTimer every 5s:
   a wait-for cycles: map role->role it waits on, DFS cycles. Cycle => DEADLOCK(roles).
   b task in Review >60s with no reviewer working => NO_REVIEWER(taskId).
   c task in Working no new output for 10 min (setting) => NO_OUTPUT(taskId). Kill and restart role process once; second time => Blocked.
   d role rate-limited (HTTP 429 or "rate limit" text): back off 5s,15s,60s,5min, show "Rate limited". Not failure.
   Every event sent to PM as message (prompt P6). If PM does not fix within 2 tries, mark task Blocked and post notice in PM chat for user.
 R4 Persist roles, tasks, goal, metrics and loop state as JSON under <project>/.lazycoder/team/ (roles.json, tasks.json, goal.json, metrics.jsonl, notes.jsonl, state.json). Write atomically with QSaveFile. On startup, load and resume (state Paused).
 R5 MIGRATION: when loading existing project "test", any task whose waitingOn equals its own role gets waitingOn cleared. Tasks T1 and T4 in Review get reviewer chosen by R1 as soon as team resumed.

DONE WHEN Phase 1:
 - Unit test: only one reviewer role exists and it is also author of task. Result: NEED_REVIEWER raised, not self-review.
 - Unit test: A waits on B, B waits on A. Result: DEADLOCK within 5s.
 - Loaded "test" project no longer shows any role waiting on itself.
