# 04 - Agent loop (use a stronger model if possible)
In `teamcore`, create `AgentRunner`: runs ONE role on ONE task, asynchronously.

Input: role (model id, prompt, effort), task text, working folder, allowed files.
Output: `{ok, final_text, changed_files, cost_usd, error}`.

Reuse the existing Endpoint engine's model call (see EXISTING.md). Tools:
- `read_file(path)`, `list_files(dir)`, `write_file(path, content)`, `replace_in_file(path, old, new)`
- `run(command)` through an interface `Executor`. Now: `LocalExecutor`. Step 08 adds `SandboxExecutor`.
- `finish(summary)`, `ask(question)`

Rules enforced in code:
- Resolve every path (symlinks too) and reject anything outside the working folder.
- Writes only to allowed files.
- Invalid tool arguments: return the error text to the model. 3 in a row ends the run.
- Limits: 30 tool turns, 10 minutes per run, command timeout 120 s, output cut to 8 KB.
- Add the cost of each call; stop when the project cap is reached.
- Until step 08, `run` only allows the ticket's own check command.

**Test:** with a fake model that returns scripted tool calls: normal finish, path escape rejected, symlink escape rejected, turn limit, bad arguments.
