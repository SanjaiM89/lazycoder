// Activity panel of an assistant turn: reasoning runs and tool calls in the
// order the model produced them. Steps are reconciled by key and updated in
// place - a running tool keeps its spinner and never flashes when new events
// arrive. Bodies (diffs, terminal output, file output) expand on click.
#pragma once

#include "core/conversationstore.h"

#include <QHash>
#include <QStringList>

#include <functional>
#include <QVBoxLayout>
#include <QWidget>

class QLabel;
class QTimer;

namespace lazycoder {

struct ThinkingPart {
  enum Kind { Reasoning, Tool, Note, Retry };
  Kind kind = Reasoning;
  QString text;   // cumulative reasoning/note text
  QString toolId; // for Tool parts
  int attempt = 0;       // for Retry parts
  QString message;       // for Retry parts
  qint64 delayMs = 0;    // for Retry parts
};

// thread.js TOOL_LABELS / TOOL_ICONS / toolArg / failed derivation, shared by
// the live panel steps and the finished tool cards.
QString toolCardLabel(const QString &name);
QString toolKindIcon(const QString &name);
QString toolArgumentText(const QJsonObject &input);
bool toolCallFailed(const ToolCall &call);

// T3 WorkLog presentation (WorkLog.tsx / TimelineWorkEntryRow /
// presentation.ts summarizeToolGroup), ported to this app's ToolCall model:
// one flat row per step - 24px icon slot, single-line secondary label,
// muted trailing chevron - instead of a card with a separate verb + mono arg.
enum class ToolAction {
  Read,
  Edit,
  Command,
  CodeSearch,
  WebSearch,
  Browser,
  Subagent,
  Other,
};

ToolAction toolActionKind(const QString &name);

// Single-line sentence label for one tool row, tense follows the call status:
// running "Reading src/lexer.cpp", done "Read src/lexer.cpp",
// failed "Failed to read src/lexer.cpp". Commands name the program only
// ("Ran npm"); the full command lives in the expanded body.
QString toolWorkLabel(const ToolCall &call);

// File a read/edit tool call operated on (empty for tools that name none).
QString toolTargetPath(const ToolCall &call);

// T3 summarizeToolGroup: clause summary of a run of tool calls, e.g.
// "Read 2 files and ran 1 command", at most two priority clauses plus
// "performed N other actions". Present tense while any call is running.
QString toolGroupSummary(const QVector<ToolCall> &tools, bool *hasFailure = nullptr);
QString toolGroupSummaryIcon(const QVector<ToolCall> &tools);

// T3 liveThoughtLine: collapsed reasoning rows show the first line of a
// **bold heading** when present, otherwise the first sentence, with markdown
// flattened to plain label text.
QString thoughtPreviewLine(const QString &markdown);

class ThinkingPanel : public QWidget {
  Q_OBJECT
public:
  explicit ThinkingPanel(QWidget *parent = nullptr);

  // Reconciles the whole activity list for a message.
  void setSteps(const QVector<ThinkingPart> &parts, const QVector<ToolCall> &tools);
  void updateTool(const ToolCall &tool);
  void setRunning(bool running);
  void setElapsed(qint64 milliseconds);
  void tick();
  QSize sizeHint() const override;

  // Invoked when a subagent (task) step row is clicked: open that
  // child session as its own thread (T3 subagent opening).
  std::function<void(const QString &)> onOpenSubagent;

protected:
  void paintEvent(QPaintEvent *event) override;

private:
  class Orb;
  class ReasoningStep;
  class ToolStep;
  class NoteStep;
  class RetryStep;

  void reconcile(const QVector<ThinkingPart> &parts, const QVector<ToolCall> &tools);
  void setToolsOpen(bool open);

  Orb *orb_ = nullptr;
  QLabel *title_ = nullptr;
  QLabel *time_ = nullptr;
  QWidget *waitingRow_ = nullptr; // T3 Thinking row while no step has arrived yet
  QTimer *timer_ = nullptr;
  QWidget *stepsHost_ = nullptr;
  QVBoxLayout *stepsLayout_ = nullptr;
  QHash<QString, ReasoningStep *> reasoningNodes_;
  QHash<QString, ToolStep *> toolNodes_;
  QHash<QString, NoteStep *> noteNodes_;
  QHash<QString, RetryStep *> retryNodes_;
  QStringList order_;
  QWidget *toolsHead_ = nullptr;
  bool toolsOpen_ = false; // completed history folded; only the live tail row shows
  bool running_ = false;
  bool hasSteps_ = false;
  qint64 elapsed_ = 0;
  qint64 startedMs_ = 0;
};

} // namespace lazycoder
