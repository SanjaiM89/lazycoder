// Agent-decided goals for engines without goal tools: the model opens its
// reply with one GOAL: line, which is swallowed before the UI sees it.
#pragma once

#include <QString>

#include <functional>

namespace lazycoder {

QString goalMarkerInstruction();

// main.js goalRoundPrompt: the continuation-round instruction block.
QString goalRoundPrompt(const QString &objective, int roundsStarted, int maxRounds);

// The objective of a GOAL: line, or an empty string when it is not one.
QString matchGoalMarker(const QString &line);

class GoalMarkerGate {
public:
  explicit GoalMarkerGate(std::function<void(const QString &)> onGoal = {});

  // Returns the part of the delta that may be shown to the user.
  QString push(const QString &delta);
  QString flush();

private:
  std::function<void(const QString &)> onGoal_;
  QString buffer_;
  bool decided_ = false;
};

// Removes a leading goal marker line from a finished message.
QString stripGoalMarker(const QString &text);

// Removes a GOAL_COMPLETE marker line (protocol, not prose) from a finished
// message in place. Returns true when a marker was present.
bool stripGoalCompleteMarker(QString &content);

// Machine code for a blocked reason (DSH GoalBlockReason.code): the leading
// lower-kebab-case token before ": " when present ("round-limit: ..."),
// else "model-reported" for free-form model explanations.
QString goalBlockedCode(const QString &reason);

} // namespace lazycoder
