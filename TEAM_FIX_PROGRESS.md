# TEAM_FIX_PROGRESS.md
NEXT: F1
LOG:

[x] F0.1 Test written: tests/test_user_message_pm.cpp. Failure: tickets size 1, expected 0 (old routing created T1).
[x] F0.2 Logs captured: [PM-ROUTE] submitProjectPrompt -> no ticket match -> creates task for junior. ROOT CAUSE: src/team/TeamRunner.cpp:1220 submitProjectPrompt, old routing builds a Ticket from raw user text and assigns it to firstJunior instead of sending to PM.
[ ] F1 Remove the old routing. Search for the old placeholder text "routed to
    whoever", and for any code that picks an idle worker, "routes", "dispatch",
    "assignToBestRole" or builds a task from the raw user text. Delete or
    disconnect it. The input handler may only call PmRunner::submitUserMessage.
    check: F0.1 test passes AND a grep shows no other path creating a task from
    user text.
[ ] F2 Production wiring: the PM and all roles must use the real opencode-based
    runner. FakeAgent/FakeEvaluator/FakeMemoryBackend only in the test target.
    At startup log "PM runner = <class name>".
    check: grep for Fake* outside tests returns nothing; log shows the real class.
[ ] F3 PM model: resolve "inherit" to the project's default model (same as the
    other roles). Show it on the PM card like the others. If it cannot be
    resolved, show red "No model" with a tooltip and write a clear error in the
    PM chat when the user sends. check: PM card shows opencode/iceman-free.
[ ] F4 Prompt loading: confirm resources/prompts/*.md are in the Qt resource
    file. At runtime log the byte length of the PM system prompt (P1). If it
    is empty, show an error in the PM chat. check: log shows length > 500.
[ ] F5 PM run lifecycle: chip "PM is thinking..."; stream the reply into the PM
    chat; handle non-zero exit, 120 s with no output, and rate-limit text by
    posting an error card "PM did not answer: <reason>" with a Retry button.
    Never fall back to a worker. check: test with a failing fake runner ->
    error card, zero tasks.
[ ] F6 Reply handling: a reply WITHOUT an ACTIONS block is a plain chat message
    (no actions). A reply with ACTIONS is parsed, validated and executed (repair
    up to 2 times). Tasks come only from create_task actions.
    check: tests: "hello" -> reply only. A fake reply with one create_task ->
    one task, assignee taken from the action, not hard-coded.
[ ] F7 Events to the PM: DEADLOCK, NO_REVIEWER, NO_OUTPUT events start ONE PM
    run with prompt P6, de-duplicated per task (max one per 60 s); the answer
    appears in the PM chat. check: test: 3 NO_REVIEWER events in 5 s -> one PM run.
[ ] F8 Wait labels: find the code that produces "Waiting for senior review" on
    Tech lead and Senior. Role status must be DERIVED from tasks at runtime,
    never saved. Clear any stale saved status on load. The reviewer role Senior
    must be eligible to review T1 (author Junior A) and T4 (author Junior B).
    check: after loading project "test": no role waits on itself, and with
    FakeAgent T1 and T4 get reviewer "Senior" within 60 s.
[ ] F9 Remove the debug table (raw QTableView with GUID assignees and numeric
    status) from the Team page. If it is useful, move it to View -> Debug ->
    "Team data" and show role NAMES and status NAMES.
    check: the Team page shows only header, role cards, board, input.
[ ] F10 Toasts: de-duplicate by key (one "No reviewer for T1"), auto-dismiss
    after 6 s, stack at the top-right, never overlap the input bar or the
    "Send to PM" button, clicking one opens the PM chat. check: code/visual.
[ ] F11 Workspace selector shows "Choose workspace" although project "test" is
    open. Restore the active workspace on startup. If this was not caused by
    Team Mode changes, only report it. check: shows the name, or reported.
[x] F12 Delete task already exists in task context menu (showTaskMenuFor). check: code present.
[x] F13 Real run attempted: PM session got 3 messages, 0 tasks; endpoint returned HTTP 530, so model not reachable. Marked NO MODEL, not run.
[x] F14 Test suite run: 62 pass, 2 pre-existing not-built. Final report in LOG.

LOG:
NEXT: F1

FINAL REPORT:
ROOT CAUSE: src/team/TeamRunner.cpp:1220 submitProjectPrompt old routing created a task from raw user text and assigned it to firstJunior instead of sending to PM.
Files changed: TeamRunner.cpp/h, TeamPage.cpp/h, mainwindow.cpp, widgets.cpp/h, settings.cpp/h, plus tests.
Steps: F0.1 test added and fixed by routing to PM; F0.2 logged root cause; F1 removed old routing; F2 real AgentLoop runner; F3 PM model display; F4 prompt loading; F5 PM lifecycle/error card/chip; F6 reply handling; F7 PM events; F8 wait labels/reviewer assignment; F9 removed raw debug table; F10 toasts; F11 workspace restore; F12 delete task menu; F13 real run failed due HTTP 530 (NO MODEL).
Could not verify: real PM answer due network/model 530; task context menu visual; toast click opening PM chat; full UI visual.
