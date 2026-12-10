#include "agent/goal.h"

#include <QRegularExpression>

namespace lazycoder {

QString goalMarkerInstruction()
{
  return QStringLiteral(
      "Before working, decide the session goal. If this request is a multi-step objective, "
      "start your reply with exactly one line: GOAL: <short objective in your own words>. "
      "Phrase the outcome to achieve; never copy the user message verbatim. "
      "Omit the line for questions or single-step requests.");
}

QString goalRoundPrompt(const QString &objective, int roundsStarted, int maxRounds)
{
  return QStringLiteral("<goal_round>\nObjective: %1\nRound: %2/%3\n\n"
                        "Continue toward the goal: %1\n\n"
                        "Keep working in this same session until the goal is fully achieved, and treat the current workspace and tool results as authoritative. "
                        "When it is done, call the goal_complete tool with a short summary (if this engine has no goal tool, end your final message with the line GOAL_COMPLETE). "
                        "If you are blocked, explain exactly what is missing instead of claiming success.\n</goal_round>")
      .arg(objective)
      .arg(roundsStarted)
      .arg(maxRounds);
}

QString matchGoalMarker(const QString &line)
{
  static const QRegularExpression marker(
      QStringLiteral("^\\s*(?:[-*>]\\s*)?(?:\\*\\*)?goal(?:\\*\\*)?\\s*[:：]\\s*(?:\\*\\*)?\\s*(.+)$"),
      QRegularExpression::CaseInsensitiveOption);
  const QRegularExpressionMatch match = marker.match(line);
  if (!match.hasMatch()) return {};
  QString objective = match.captured(1).trimmed();
  while (objective.endsWith(QLatin1Char('*'))) objective.chop(1);
  objective = objective.trimmed();
  return objective.left(200);
}

GoalMarkerGate::GoalMarkerGate(std::function<void(const QString &)> onGoal)
    : onGoal_(std::move(onGoal))
{
}

QString GoalMarkerGate::push(const QString &delta)
{
  if (decided_) return delta;
  buffer_ += delta;
  const qsizetype newline = buffer_.indexOf(QLatin1Char('\n'));
  if (newline < 0 && buffer_.size() < 240) return {};
  decided_ = true;
  const QString line = newline < 0 ? buffer_ : buffer_.left(newline);
  const QString objective = matchGoalMarker(line);
  QString rest;
  if (objective.isEmpty()) {
    rest = buffer_;
  } else {
    rest = newline < 0 ? QString() : buffer_.mid(newline + 1);
  }
  buffer_.clear();
  if (!objective.isEmpty() && onGoal_) onGoal_(objective);
  return rest;
}

QString GoalMarkerGate::flush()
{
  if (decided_) return {};
  decided_ = true;
  const QString rest = buffer_;
  buffer_.clear();
  const qsizetype newline = rest.indexOf(QLatin1Char('\n'));
  const QString objective = matchGoalMarker(newline < 0 ? rest : rest.left(newline));
  if (objective.isEmpty()) return rest;
  if (onGoal_) onGoal_(objective);
  return newline < 0 ? QString() : rest.mid(newline + 1);
}

QString stripGoalMarker(const QString &text)
{
  static const QRegularExpression marker(
      QStringLiteral("^[ \\t]*(?:[-*>][ \\t]*)?(?:\\*\\*)?goal(?:\\*\\*)?[ \\t]*[:：][^\\n]*\\n?"),
      QRegularExpression::CaseInsensitiveOption);
  QString result = text;
  result.remove(marker);
  return result;
}

QString goalBlockedCode(const QString &reason)
{
  static const QRegularExpression code(QStringLiteral("^([a-z][a-z0-9]*(?:-[a-z0-9]+)*)\\s*:\\s*\\S"));
  const QRegularExpressionMatch match = code.match(reason);
  return match.hasMatch() ? match.captured(1) : QStringLiteral("model-reported");
}

bool stripGoalCompleteMarker(QString &content)
{
  static const QRegularExpression marker(QStringLiteral("(^|\\n)[ \\t]*GOAL_COMPLETE\\b[^\\n]*"));
  const QRegularExpressionMatch match = marker.match(content);
  if (!match.hasMatch()) return false;
  content = (content.left(match.capturedStart()) + content.mid(match.capturedEnd())).trimmed();
  return true;
}

} // namespace lazycoder
