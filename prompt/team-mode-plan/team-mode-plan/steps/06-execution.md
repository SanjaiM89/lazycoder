# 06 - Execution (use a stronger model if possible)
`Scheduler` in `teamcore`, driven by signals. Never block the event loop.

1. A ticket is `ready` when all dependencies are `done`.
2. Assign a free junior (or senior if level says so). Max parallel = setting, default 1.
3. Make a git worktree on branch `team/<project>/<key>` from the project branch `team/<project>/main`.
4. Run the junior (step 04). Then commit the worktree.
5. `checking`: the ENGINE runs the check command. Failure returns the output to the junior.
6. `review`: Senior gets the ticket and the diff, replies `{"approve":bool,"feedback":"..."}`.
7. Approved: merge into `team/<project>/main`, then run the check again. Never touch the user's branch.
8. Junior gets 2 attempts, then senior gets 1, then the ticket is `failed` and the project becomes `needs_input`.
9. `ask(question)` also sets `needs_input`. An answer resumes the project.
10. All done: `final_check`: Tech lead reviews the whole diff. Then `done`.

Every transition calls `addEvent` with a plain sentence.
On startup, tickets left in working/checking/review go back to `ready`.
Stop kills running processes and keeps the branches.

**Test:** fake models and a temp git repo: happy path, rejection then success, escalation, restart recovery, stop.
