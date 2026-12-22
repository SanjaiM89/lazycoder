// Command hooks (Claude Code hooks.json dialect, as in DSH
// hooks-claude-code): shell commands run at SessionStart,
// UserPromptSubmit, PreToolUse and PostToolUse with a JSON payload on
// stdin. Exit code 2 blocks with stderr as the model-visible reason;
// a stdout JSON decision ("block"/"deny", "ask", "allow") plus
// additionalContext is honored. Any other failure is log-only and
// non-blocking. Multiple matches fold deny > ask > allow.
#pragma once

#include <QJsonObject>
#include <QString>
#include <QVector>

namespace lazycoder {

struct HookSpec {
  QString event;   // SessionStart | UserPromptSubmit | PreToolUse | PostToolUse
  QString matcher; // regex against tool name (tool events) - empty = all
  QString command; // run via /bin/sh -c
  int timeoutSec = 10;
};

struct HookDecision {
  bool block = false;
  bool ask = false;
  QString reason;
  QString additionalContext;
};

// Loads <workspace>/.lazycoder/hooks.json and the `hooks` key of
// <workspace>/.claude/settings.json. Invalid entries are skipped.
QVector<HookSpec> loadHooks(const QString &workspaceRoot);

// Runs every hook matching `event` (matcher regex against `matcherName`
// when non-empty in the spec) serially with `payload` on stdin.
HookDecision runHooks(const QVector<HookSpec> &hooks, const QString &event,
                      const QString &matcherName, const QJsonObject &payload);

} // namespace lazycoder
