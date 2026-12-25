// Activity timeline of an assistant turn: thoughts, tool rows and groups in
// the order the model produced them. The same widgets render live streaming
// turns and finished/reopened turns.
#pragma once

#include "core/conversationstore.h"

#include <QHash>
#include <QStringList>
#include <QWidget>

#include <functional>
#include <QVBoxLayout>

class QLabel;
class QPushButton;
class QTimer;

namespace lazycoder {

class LogoOrb;

struct ThinkingPart {
  enum Kind { Reasoning, Tool, Note, Retry };
  Kind kind = Reasoning;
  QString text;   // cumulative reasoning/note text
  QString toolId; // for Tool parts
  int attempt = 0;       // for Retry parts
  QString message;       // for Retry parts
  qint64 delayMs = 0;    // for Retry parts
  qint64 durationMs = 0; // measured/estimated thought duration (optional)
};

// Process-wide timeline detail mode ("detailed" | "compact"), kept in sync
// with AppSettings::timelineDetail.
void setTimelineDetailMode(const QString &mode);
QString timelineDetailMode();

// Tool presentation helpers.
bool toolCallFailed(const ToolCall &call);
QString toolArgumentText(const QJsonObject &input);
QString toolTargetPath(const ToolCall &call);
QString toolRowTitle(const QString &name);
QString toolRowSubtitle(const ToolCall &call);
// Right-side status tag: "Exit N" (non-zero), "Timed out", "Stopped" or empty.
QString toolRowTag(const ToolCall &call, bool turnEnded, bool *danger = nullptr);

// Reasoning heading: last markdown heading or full bold line.
QString reasoningHeading(const QString &src);

// Legacy helpers retained for the tooltips/context menus of older callers.
QString toolCardLabel(const QString &name);
QString toolKindIcon(const QString &name);
QString toolWorkLabel(const ToolCall &call);
QString thoughtPreviewLine(const QString &markdown);
QString toolGroupSummary(const QVector<ToolCall> &tools, bool *hasFailure = nullptr);
QString toolGroupSummaryIcon(const QVector<ToolCall> &tools);

// Live working line at the bottom of a running turn:
// [LogoOrb] Working|Thinking  <latest heading>  · 12s
class WorkingLine : public QWidget {
public:
  explicit WorkingLine(QWidget *parent = nullptr);
  void setRunning(bool running);
  void setElapsed(qint64 milliseconds);
  void setHeading(const QString &heading);
  void setStatus(const QString &status);
  QString statusText() const { return displayedStatus_; }
  QSize sizeHint() const override;

protected:
  void paintEvent(QPaintEvent *event) override;
  void showEvent(QShowEvent *event) override;
  void hideEvent(QHideEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;

private:
  void scheduleStatusCheck();
  void maybeApplyStatus();
  void refreshTimers();
  LogoOrb *orb_ = nullptr;
  QString pendingStatus_;
  QString displayedStatus_ = QStringLiteral("Thinking");
  QString heading_;
  qint64 pendingSince_ = 0;
  qint64 shownAt_ = 0;
  qint64 startedMs_ = 0;
  qint64 elapsed_ = 0;
  QTimer *elapsedTimer_ = nullptr;
  QTimer *statusTimer_ = nullptr;
  bool running_ = false;
};

class ThinkingPanel : public QWidget {
  Q_OBJECT
public:
  explicit ThinkingPanel(QWidget *parent = nullptr);

  // Reconciles the whole activity list for a message.
  void setSteps(const QVector<ThinkingPart> &parts, const QVector<ToolCall> &tools);
  void updateTool(const ToolCall &tool);
  void appendToolOutput(const QString &callId, const QString &chunk);
  void setRunning(bool running);
  void setElapsed(qint64 milliseconds);
  void tick();
  void setTimelineDetail(const QString &mode);
  QSize sizeHint() const override;

  // Invoked when a subagent (task) step row is clicked: open that child
  // session as its own thread.
  std::function<void(const QString &)> onOpenSubagent;
  std::function<void(const QString &)> onOpenFile;
  std::function<void()> onStopBrowser;

protected:
  void paintEvent(QPaintEvent *event) override;
  void hideEvent(QHideEvent *event) override;
  void showEvent(QShowEvent *event) override;

private:
  class ThoughtRow;
  class ToolRow;
  class GroupRow;
  class NoteStep;
  class RetryStep;

  void reconcile(const QVector<ThinkingPart> &parts, const QVector<ToolCall> &tools);
  void updateBrowserBanner();
  QWidget *rowForItemKey(const QString &key) const;
  QWidget *browserBanner_ = nullptr;
  QLabel *browserLabel_ = nullptr;
  QPushButton *browserStop_ = nullptr;

  QWidget *stepsHost_ = nullptr;
  QVBoxLayout *stepsLayout_ = nullptr;
  QHash<QString, ThoughtRow *> thoughtNodes_;
  QHash<QString, ToolRow *> toolNodes_;
  QHash<QString, NoteStep *> noteNodes_;
  QHash<QString, RetryStep *> retryNodes_;
  QHash<QString, GroupRow *> groupNodes_;
  QHash<QString, ToolRow *> toolByCallId_;
  QVector<ThinkingPart> lastParts_;
  QVector<ToolCall> lastTools_;
  QStringList rowOrder_;
  QStringList groupOrder_;
  bool running_ = false;
  bool hasSteps_ = false;
  qint64 elapsed_ = 0;
};

} // namespace lazycoder
