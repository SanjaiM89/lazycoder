# 03 - The teamd program
New executable `teamd` (QCoreApplication) linking `teamcore`. Listens with `QLocalServer` on `$XDG_RUNTIME_DIR/lazycode-team.sock`, access limited to the current user.

**Protocol:** one JSON object per line, UTF-8.
```
-> {"id":1,"method":"project.create","params":{"goal":"...","repo_path":"..."}}
<- {"id":1,"result":{"project_id":7}}
<- {"id":1,"error":{"message":"goal is empty"}}
<- {"event":{"type":"ticket_started","project_id":7,"text":"T1 started"}}     (to subscribers)
```
Buffer input until `\n`. Reject lines over 1 MB. Bad JSON returns an error and never crashes.

**Methods (now):** ping, project.create, project.list, project.status, project.approve, project.control{pause|resume|stop}, question.answer, roles.set, events.subscribe.

`project.status` returns:
`{name,state,done,total,cost_usd,needs_input,tickets:[{key,title,status,owner}]}`

Roles (with model ids and prompts) come from the desktop app through `roles.set`; teamd saves them to `roles.json`.
`project.create` without `repo_path` uses the default project folder from settings; if unset, return an error.

Single instance only: if the socket already answers `ping`, exit. The desktop and CLI start teamd if it is not running.

**Test:** script that starts teamd with a temp folder, calls ping, create, list, sends bad JSON, then pings again.
