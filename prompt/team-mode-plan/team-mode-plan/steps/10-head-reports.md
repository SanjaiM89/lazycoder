# 10 - Project head chat and reports
**head.chat{project_id,text}:** run the Tech lead with: the project.status JSON, the last 30 events, the user's text.
Instruction: "Answer only from this data. If it is not there, say you do not know."
No write tools. Reply `{reply}`. Actions happen only through commands.

**Completion report** (when state becomes done, failed or needs_input). Build it in code:
project name, state, tickets done/total, failed tickets with last feedback, test result, cost, branch name.
Optionally add up to 3 sentences from the head. If that call fails, send the report without them.

Delivery:
- One `outbox` row per linked channel.
- Always also a desktop notification (`QSystemTrayIcon::showMessage`, or `notify-send` from teamd).
- No linked channel: the notification is the only delivery.
Send once per state change.

**Test:** done with 0 links (notification only), with 2 links (2 rows), restart does not resend.
