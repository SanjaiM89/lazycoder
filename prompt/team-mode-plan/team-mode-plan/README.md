# How to use this pack
1. Copy the whole folder into your repo as `docs/team-plan/`.
2. Read PLAN.md.
3. For each step, start a **new** agent session and send:
   > Read docs/team-plan/RULES.md, then do docs/team-plan/steps/NN-name.md. Nothing else.
4. Test it yourself, commit, go to the next step.

`ref/schema.sql` and `ref/bridge_core.py` are tested (5 Python tests pass, schema loads).
No C++ here has been compiled. The step files are specifications for your agent.
