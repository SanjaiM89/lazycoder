# Rules for every step
1. Read `docs/team/EXISTING.md` first (created in step 01).
2. Do only this step. No refactoring of unrelated code.
3. Before editing, list the files you will touch.
4. Never invent a class or function from the existing code. Search for it. If missing, stop and say so.
5. Never hard-code model names or secrets. Never log tokens.
6. Keep each file under about 400 lines.
7. Build after each file. Fix the first error, then rebuild.
8. Write the tests the step asks for and run them. Show the real output.
9. If a test fails twice for the same reason, stop and report. Do not weaken or delete the test.
10. End with: files changed, commands run, what passed, what did not.
