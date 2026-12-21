# 05 - Project head planning
When a project is created: state `planning`, run the Tech lead role with read-only tools.
Ask for ONLY this JSON:
```json
{"name":"short title","tickets":[
 {"key":"T1","title":"...","goal":"...","files":["src/a.py"],"check":"pytest tests/test_a.py","depends_on":[],"level":"junior"}]}
```
Validate in code: 1 to 20 tickets, unique keys, dependencies exist and have no cycle, files are relative and inside the repo, check is not empty, level is junior or senior.
If invalid, send the exact errors back. At most 3 tries, then state `failed`.
If valid, save and set `awaiting_approval`. Do not start work without `project.approve`.

**Test:** fake model: bad JSON then good; a dependency cycle; an absolute path.
