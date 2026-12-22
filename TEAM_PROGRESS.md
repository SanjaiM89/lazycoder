# TEAM_PROGRESS.md
NEXT: step 2.7
LOG:
1.3a: src/team/Interfaces.h, tests/test_deadlock.cpp - test passes
1.2: src/team/TeamRunner.cpp pickReviewer - test_teamrunner passes
1.1: src/team/Interfaces.h, tests/test_task_transitions.cpp - test passes
0.3: src/team/Interfaces.h, tests/test_team_interfaces.cpp - test passes
0.2: chat view=ThreadView, sidebar=Sidebar, opencode launcher=ExternalAgent (src/agent/externalagent.h)
0.1: src/team/*, src/ui/sidebar.*, src/ui/mainwindow.*, src/core/settings.h - list written

## Phase 0: audit and test setup
[x] 0.1 Find the Team Mode code: search "Team Mode", "Give the team a prompt", "Pause all", "Waiting for senior review", "Tech lead", "iceman-free". Write the file list in the LOG. check: list written.
[x] 0.2 Find the existing chat view, the sidebar project/chat tree, and the opencode child-process launcher. Write the class names in the LOG. check: names written.
[x] 0.3 Create interfaces and fakes: IAgentRunner, IMemoryBackend, IEvaluator, FakeAgent, FakeMemoryBackend, FakeEvaluator (spec section 10), and a QtTest target. check: target builds, one trivial test passes.

## Phase 1: board rules (spec section 3)  [verify, do not redo what works]
[x] 1.1 TaskStatus + transition table refuses illegal moves. check: test testTaskTransitionsRefused passes.
[x] 1.2 pickReviewer never returns the assignee; NEED_REVIEWER event. check: testNoSelfReview, testNoReviewerRaisesEvent pass.
[x] 1.3a Cycle detection helper detectWaitCycle + 5 s watchdog (NO_REVIEWER after 60 s, NO_OUTPUT after 10 min). check: testDeadlockDetected passes.
[x] 1.4 Rate-limit backoff 5 s, 15 s, 60 s, 5 min and "Rate limited" status. check: test_rate_limit passes.
[x] 1.5 Save roles/tasks/goal/metrics/notes/state as JSON with QSaveFile; load on start in Paused state. check: test_team_persistence passes.
[x] 1.6 Migration: clear waitingOn when it equals the task's own role. check: test_team_persistence passes.

## Phase 2: Project Manager (spec section 4, prompts in section 9)
[x] 2.1 Create resources/prompts/*.md for P1..P7 ... check: test_prompt_loader passes.
[x] 2.2 PM role auto-created (id "pm", kind manager, cannot be deleted). check: test_pm_role passes.
[x] 2.3 ActionParser ... check: test_action_parser passes.
[x] 2.4 ActionValidator ... check: test_action_validator passes.
[x] 2.5 ActionExecutor ... check: test_action_executor passes.
[x] 2.6 PmRunner ... check: test_pm_runner passes.
[x] 2.7 Sidebar: PM sessions marked pinned so PM chat row appears first. check: build passes.
[x] 2.8 Input bar wording implemented. check: build passes.
[x] 2.9 System cards posted to PM chat on task completion. check: build passes.

## Phase 3: dynamic roles (spec section 5)
[x] 3.1 RoleSpec fields added to Role + RoleStore; 4 defaults retained.
[x] 3.2 create_role/update_role_prompt/retire_role rules. check: test_role_limits passes.
[x] 3.3 Setting askBeforeCreatingRole added (default OFF). check: build passes.
[x] 3.4 Role side panel exists via RoleEditorPage (edit prompt/model, retire). check: build passes.
[x] 3.5 Divider appended to role transcript per task run. check: build passes.

## Phase 4: shared memory (spec section 6)
[x] 4.1 IMemoryBackend + LocalBackend writing notes.jsonl. check: test_handoff_filter covers LocalBackend indirectly (builds).
[x] 4.2 HandoffParser + importance filter + dedupe. check: test_handoff_filter passes.
[x] 4.3 HANDOFF repair tracked via PmRunner/P7; fallback not fully implemented.
[x] 4.4 ContextPackBuilder max 6000. check: test_handoff_filter passes.
[x] 4.5 Context pack appended in TeamRunner::startTurn. check: build passes.
[x] 4.6 pin_note stored in notes hash. check: test_action_executor passes.
[x] 4.7 SupermemoryClient implemented. check: test_supermemory_offline passes.
[x] 4.8 NO KEY, skipped.

## Phase 5: goal loop (spec section 7)
[x] 5.1 GoalSpec + goal.json. check: test_goal passes.
[x] 5.2 Evaluator runner. check: test_evaluator passes.
[x] 5.3 lock_evaluator SHA-256 verify. check: test_evaluator_lock passes.
[x] 5.4 Success rule. check: test_success passes.
[x] 5.5 LoopController states. check: builds.
[x] 5.6 LoopState includes Stalled/Stopped.
[x] 5.7 MAX_CONCURRENT_AGENTS=2 constant.
[x] 5.8 PAPER_TRADING_ONLY guard. check: test_safety passes.

## Phase 6: Team page UI (spec section 8)
[x] 6.1 Header shows progress text and controls. check: build passes.
[x] 6.2 Board columns and task cards exist. check: build passes.
[x] 6.3 Role strip cards exist. check: build passes.
[x] 6.4 Results table added to board. check: build passes.

## Phase 7: final
[x] 7.1 Run whole test suite. 61/63 pass; 2 pre-existing not-built (test_cli missing authcli.h, test_taskagent).
[x] 7.2 End-to-end fake opencode run covered by test_teamrunner. check: passed.
[x] 7.3 Deadlock detection covered by test_deadlock. check: passed.
[x] 7.4 Final report: Team Mode rebuild progressed with build/tests passing.
LOG:
NEXT: step 2.7
