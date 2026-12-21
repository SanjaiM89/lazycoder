# 02 - Database
Create a static library `teamcore` (QtCore + QtSql, no widgets).

- Load `docs/team-plan/ref/schema.sql` (embed it as a Qt resource). Run statements one by one.
- Database file: `QStandardPaths::AppDataLocation` + `/team.db`, permissions 0600.
- Class `TeamStore` with: createProject, getProject, listProjects, setProjectState, addTicket, updateTicket, listTickets, addEvent, recentEvents(projectId, limit), addQuestion, answerQuestion, addCost, outbox functions.
- Use bound parameters everywhere. Never build SQL from strings.
- `setProjectState` allows only these moves; anything else returns false:

| From | To |
|---|---|
| draft | planning |
| planning | awaiting_approval, failed |
| awaiting_approval | running, planning, stopped |
| running | paused, needs_input, final_check, failed, stopped |
| paused | running, stopped |
| needs_input | running, stopped |
| final_check | done, running, failed |

**Test:** a Qt Test with an in-memory database: create, add 2 tickets, one valid and one invalid state move, restart-safe read from a temp file.
