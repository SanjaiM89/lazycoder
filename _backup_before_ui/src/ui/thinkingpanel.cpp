#include "ui/thinkingpanel.h"

#include "agent/tools.h"
#include "ui/icons.h"
#include "core/diff.h"
#include "ui/markdown.h"
#include "ui/threadview.h"
#include "ui/widgets.h"

#include <QDateTime>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QFontMetricsF>
#include <QPlainTextEdit>
#include <QResizeEvent>
#include <QTextBlock>
#include <QTextEdit>
#include <QPropertyAnimation>
#include <QSet>
#include <QSyntaxHighlighter>
#include <QTextDocument>
#include <QTimer>

#include <algorithm>
#include <cmath>

namespace lazycoder {

namespace {

// A row expanded by the reader must not keep the transcript pinned to the
// bottom: the range change from the growing live panel would otherwise
// scroll far past the row that was clicked (blank thread).
void holdThreadScroll(QWidget *from)
{
  for (QWidget *ancestor = from->parentWidget(); ancestor; ancestor = ancestor->parentWidget()) {
    if (auto *threadView = qobject_cast<ThreadView *>(ancestor)) {
      threadView->holdScrollPosition();
      return;
    }
  }
}

struct ToolMeta {
  QString icon;
  QString doing;      // present-tense verb phrase, no target
  QString did;        // past-tense verb phrase, no target
  QString doingTarget; // present tense with "{t}" = target, empty = no target in label
  QString didTarget;   // past tense with "{t}", empty = no target in label
  QString infinitive;  // base verb for "Failed to ..." (replaces the doing phrase's first word)
};

// T3 tool presentation (presentation.ts / TimelineWorkEntryRow.logic.ts):
// icons read->eye, edit->square-pen, command->terminal, code-search->search,
// web->globe, subagent->bot, other->wrench; labels are one sentence carrying
// the target ("Read src/lexer.cpp"), with the full detail in the expanded body.
// Native tool names are aliased to their Electron counterparts
// (edit_file -> edit, list_directory -> list_files, ...).
ToolMeta toolMetaFor(const QString &name)
{
  const auto S = [](const char *text) { return QString::fromLatin1(text); };
  static const QHash<QString, ToolMeta> meta{
      {S("list_files"), {S("eye"), S("Listing files"), S("Listed files"), S("Listing {t}"), S("Listed {t}"), S("list")}},
      {S("list_directory"), {S("eye"), S("Listing files"), S("Listed files"), S("Listing {t}"), S("Listed {t}"), S("list")}},
      {S("list"), {S("eye"), S("Listing files"), S("Listed files"), S("Listing {t}"), S("Listed {t}"), S("list")}},
      {S("ls"), {S("eye"), S("Listing files"), S("Listed files"), S("Listing {t}"), S("Listed {t}"), S("list")}},
      {S("search_files"), {S("search"), S("Searching code"), S("Searched code"), S("Searching for {t}"), S("Searched for {t}"), S("search")}},
      {S("read_file"), {S("eye"), S("Reading file"), S("Read file"), S("Reading {t}"), S("Read {t}"), S("read")}},
      {S("read"), {S("eye"), S("Reading file"), S("Read file"), S("Reading {t}"), S("Read {t}"), S("read")}},
      {S("write_file"), {S("edit"), S("Writing file"), S("Wrote file"), S("Writing {t}"), S("Wrote {t}"), S("write")}},
      {S("write_to_file"), {S("edit"), S("Writing file"), S("Wrote file"), S("Writing {t}"), S("Wrote {t}"), S("write")}},
      {S("write"), {S("edit"), S("Writing file"), S("Wrote file"), S("Writing {t}"), S("Wrote {t}"), S("write")}},
      {S("edit_file"), {S("edit"), S("Editing file"), S("Edited file"), S("Editing {t}"), S("Edited {t}"), S("edit")}},
      {S("replace_file_content"), {S("edit"), S("Editing file"), S("Edited file"), S("Editing {t}"), S("Edited {t}"), S("edit")}},
      {S("multi_replace_file_content"), {S("edit"), S("Editing file"), S("Edited file"), S("Editing {t}"), S("Edited {t}"), S("edit")}},
      {S("edit"), {S("edit"), S("Editing file"), S("Edited file"), S("Editing {t}"), S("Edited {t}"), S("edit")}},
      {S("multiedit"), {S("edit"), S("Editing file"), S("Edited file"), S("Editing {t}"), S("Edited {t}"), S("edit")}},
      {S("patch"), {S("edit"), S("Patching file"), S("Patched file"), S("Patching {t}"), S("Patched {t}"), S("patch")}},
      {S("apply_patch"), {S("edit"), S("Patching file"), S("Patched file"), S("Patching {t}"), S("Patched {t}"), S("patch")}},
      {S("glob_files"), {S("search"), S("Searching files"), S("Searched files"), S("Searching for {t}"), S("Searched for {t}"), S("search")}},
      {S("glob"), {S("search"), S("Searching files"), S("Searched files"), S("Searching for {t}"), S("Searched for {t}"), S("search")}},
      {S("grep"), {S("search"), S("Searching code"), S("Searched code"), S("Searching for {t}"), S("Searched for {t}"), S("search")}},
      {S("run_command"), {S("terminal"), S("Running command"), S("Ran command"), {}, {}, S("run")}},
      {S("shell"), {S("terminal"), S("Running command"), S("Ran command"), {}, {}, S("run")}},
      {S("bash"), {S("terminal"), S("Running command"), S("Ran command"), {}, {}, S("run")}},
      {S("background_process"), {S("terminal"), S("Managing process"), S("Managed process"), S("Managing {t}"), S("Managed {t}"), S("run")}},
      {S("webfetch"), {S("globe"), S("Fetching page"), S("Fetched page"), S("Fetching {t}"), S("Fetched {t}"), S("fetch")}},
      {S("web_fetch"), {S("globe"), S("Fetching page"), S("Fetched page"), S("Fetching {t}"), S("Fetched {t}"), S("fetch")}},
      {S("web_search"), {S("globe"), S("Searching the web"), S("Searched the web"), S("Searching the web for {t}"), S("Searched the web for {t}"), S("search")}},
      {S("websearch"), {S("globe"), S("Searching the web"), S("Searched the web"), S("Searching the web for {t}"), S("Searched the web for {t}"), S("search")}},
      {S("task"), {S("bot"), S("Running subagent"), S("Ran subagent"), S("Subagent: {t}"), S("Subagent: {t}"), S("run")}},
      {S("subagent"), {S("bot"), S("Running subagent"), S("Ran subagent"), S("Subagent: {t}"), S("Subagent: {t}"), S("run")}},
      {S("spawn_agent"), {S("bot"), S("Spawning subagent"), S("Spawned subagent"), S("Subagent: {t}"), S("Subagent: {t}"), S("run")}},
      {S("wait_agents"), {S("bot"), S("Waiting on subagents"), S("Waited on subagents"), {}, {}, S("wait")}},
      {S("list_agents"), {S("bot"), S("Listing subagents"), S("Listed subagents"), {}, {}, S("list")}},
      {S("cancel_agent"), {S("bot"), S("Stopping subagent"), S("Stopped subagent"), S("Stopping {t}"), S("Stopped {t}"), S("cancel")}},
      {S("swarm_board"), {S("list"), S("Updating swarm board"), S("Updated swarm board"), {}, {}, S("update")}},
      {S("message_agent"), {S("message"), S("Messaging worker"), S("Messaged worker"), S("Messaging {t}"), S("Messaged {t}"), S("send")}},
      {S("review_agent"), {S("bot"), S("Reviewing worker"), S("Reviewed worker"), S("Reviewing {t}"), S("Reviewed {t}"), S("review")}},
      {S("todo_write"), {S("list"), S("Updating tasks"), S("Updated tasks"), {}, {}, S("update")}},
      {S("todowrite"), {S("list"), S("Updating tasks"), S("Updated tasks"), {}, {}, S("update")}},
      {S("question"), {S("message"), S("Asking question"), S("Asked question"), {}, {}, S("ask")}},
      {S("AskUserQuestion"), {S("message"), S("Asking question"), S("Asked question"), {}, {}, S("ask")}},
      {S("exit_plan"), {S("target"), S("Proposing plan"), S("Proposed plan"), {}, {}, S("plan")}},
      {S("skill"), {S("zap"), S("Loading skill"), S("Loaded skill"), S("Loading {t}"), S("Loaded {t}"), S("load")}},
      {S("memory_recall"), {S("brain"), S("Recalling memory"), S("Recalled memory"), S("Recalling {t}"), S("Recalled {t}"), S("recall")}},
      {S("memory_save"), {S("brain"), S("Saving memory"), S("Saved memory"), S("Saving {t}"), S("Saved {t}"), S("save")}},
      {S("schedule_wakeup"), {S("clock"), S("Scheduling wakeup"), S("Scheduled wakeup"), {}, {}, S("schedule")}},
      {S("cancel_wakeup"), {S("clock"), S("Cancelling wakeup"), S("Cancelled wakeup"), {}, {}, S("cancel")}},
      {S("get_goal"), {S("target"), S("Checking goal"), S("Checked goal"), {}, {}, S("check")}},
      {S("set_goal"), {S("target"), S("Setting goal"), S("Set goal"), {}, {}, S("set")}},
      {S("create_goal"), {S("target"), S("Setting goal"), S("Set goal"), {}, {}, S("set")}},
      {S("update_goal"), {S("target"), S("Updating goal"), S("Updated goal"), {}, {}, S("update")}},
      {S("goal_complete"), {S("target"), S("Completing goal"), S("Completed goal"), {}, {}, S("complete")}},
      {S("preview_open"), {S("monitor"), S("Opening browser tab"), S("Opened browser tab"), S("Opening {t}"), S("Opened {t}"), S("open")}},
      {S("preview_list"), {S("monitor"), S("Listing browser tabs"), S("Listed browser tabs"), {}, {}, S("list")}},
      {S("preview_navigate"), {S("globe"), S("Navigating browser"), S("Navigated browser"), S("Navigating to {t}"), S("Navigated to {t}"), S("navigate")}},
      {S("preview_snapshot"), {S("search"), S("Inspecting page"), S("Inspected page"), S("Inspecting {t}"), S("Inspected {t}"), S("inspect")}},
      {S("preview_act"), {S("command"), S("Acting on page"), S("Acted on page"), {}, {}, S("act")}},
      {S("preview_evaluate"), {S("terminal"), S("Evaluating in browser"), S("Evaluated in browser"), {}, {}, S("evaluate")}},
      {S("preview_close"), {S("monitor"), S("Closing browser tab"), S("Closed browser tab"), S("Closing {t}"), S("Closed {t}"), S("close")}},
  };
  const auto it = meta.constFind(name);
  if (it != meta.constEnd()) return it.value();
  if (name.startsWith(S("docker_"))) {
    return {S("docker"), S("Docker"), S("Docker"), S("{t}"), S("{t}"), S("use")};
  }
  return {S("wrench"), name.isEmpty() ? S("Using tool") : name,
          name.isEmpty() ? S("Tool") : name + S(" finished"), {}, {}, {}};
}

const QSet<QString> &editToolNames()
{
  static const QSet<QString> names{QStringLiteral("write_file"), QStringLiteral("write"),
                                   QStringLiteral("edit_file"), QStringLiteral("edit"),
                                   QStringLiteral("multiedit"), QStringLiteral("patch"),
                                   QStringLiteral("apply_patch")};
  return names;
}

const QSet<QString> &shellToolNames()
{
  static const QSet<QString> names{QStringLiteral("run_command"), QStringLiteral("shell"),
                                   QStringLiteral("bash")};
  return names;
}

ToolMeta toolMeta(const ToolCall &call)
{
  return toolMetaFor(call.name);
}

QString toolArgument(const ToolCall &call)
{
  if (call.name.startsWith(QStringLiteral("docker_"))) {
    const QString action = call.input.value(QStringLiteral("action")).toString();
    const QString id = call.input.value(QStringLiteral("id")).toString();
    return action.isEmpty() ? id : action + QLatin1Char(' ') + id;
  }
  return toolArgumentText(call.input);
}

// Terminal prompt lines for a command call: optional `cd` line plus the
// `$ command` line. Empty when the call is not a shell tool.
QString commandPromptText(const ToolCall &call)
{
  if (!shellToolNames().contains(call.name)) return {};
  const QString command = call.input.value(QStringLiteral("command")).toString().trimmed();
  if (command.isEmpty()) return {};
  QString cwd = call.input.value(QStringLiteral("workdir")).toString().trimmed();
  if (cwd.isEmpty()) cwd = call.input.value(QStringLiteral("cwd")).toString().trimmed();
  QString text;
  if (!cwd.isEmpty()) text = QStringLiteral("$ cd ") + cwd + QLatin1Char('\n');
  text += QStringLiteral("$ ") + command;
  return text;
}

QString toolBodyText(const ToolCall &call)
{
  QString path = call.input.value(QStringLiteral("path")).toString();
  if (path.isEmpty()) path = call.input.value(QStringLiteral("filePath")).toString();
  if (path.isEmpty()) path = call.input.value(QStringLiteral("file_path")).toString();
  if (call.name == QStringLiteral("edit_file") || call.name == QStringLiteral("edit")
      || call.name == QStringLiteral("replace_file_content")) {
    const QString oldText = call.input.value(QStringLiteral("old_string")).toString(
        call.input.value(QStringLiteral("oldString")).toString(
            call.input.value(QStringLiteral("oldText")).toString()));
    const QString newText = call.input.value(QStringLiteral("new_string")).toString(
        call.input.value(QStringLiteral("newString")).toString(
            call.input.value(QStringLiteral("newText")).toString()));
    if (!oldText.isEmpty() || !newText.isEmpty()) {
      QStringList lines;
      lines << QStringLiteral("@@ %1 @@").arg(path);
      for (const QString &line : oldText.split(QLatin1Char('\n'))) lines << QLatin1Char('-') + line;
      for (const QString &line : newText.split(QLatin1Char('\n'))) lines << QLatin1Char('+') + line;
      return lines.join(QLatin1Char('\n'));
    }
  }
  if (call.name == QStringLiteral("write_file") || call.name == QStringLiteral("write")
      || call.name == QStringLiteral("write_to_file")) {
    const QString content = call.input.value(QStringLiteral("content")).toString();
    if (!content.isEmpty()) {
      QStringList lines;
      lines << QStringLiteral("@@ %1 @@").arg(path);
      for (const QString &line : content.split(QLatin1Char('\n'))) lines << QLatin1Char('+') + line;
      if (lines.size() > 400) lines = lines.mid(0, 400) + QStringList{QStringLiteral("…")};
      return lines.join(QLatin1Char('\n'));
    }
  }
  if (shellToolNames().contains(call.name)) {
    // The command itself is rendered as the terminal panel's prompt line;
    // the body carries output only.
    return call.output;
  }
  if (call.name == QStringLiteral("AskUserQuestion") || call.name == QStringLiteral("question")) {
    return formatUserQuestions(call.input, call.output);
  }
  if (!call.output.isEmpty()) return call.output;
  return QString::fromUtf8(QJsonDocument(call.input).toJson(QJsonDocument::Indented));
}

class DiffHighlighter : public QSyntaxHighlighter {
public:
  explicit DiffHighlighter(QTextDocument *document) : QSyntaxHighlighter(document) {}

  // Only actual diffs get +/- colouring. Plain command output must stay
  // uncoloured - `ls -la` lines start with '-' and rendered as deletions.
  void setDiffMode(bool on)
  {
    diffMode_ = on;
    rehighlight();
  }

protected:
  void highlightBlock(const QString &text) override
  {
    const Theme &t = theme();
    if (!diffMode_) {
      QTextCharFormat plain;
      plain.setForeground(t.textSecondary);
      setFormat(0, int(text.size()), plain);
      return;
    }
    QTextCharFormat format;
    if (text.startsWith(QLatin1Char('+'))) {
      format.setForeground(t.success);
      format.setBackground(t.alpha(t.success, 0.10));
    } else if (text.startsWith(QLatin1Char('-'))) {
      format.setForeground(t.danger);
      format.setBackground(t.alpha(t.danger, 0.10));
    } else if (text.startsWith(QStringLiteral("@@"))) {
      format.setForeground(t.info);
    } else if (text.startsWith(QLatin1Char('$'))) {
      format.setForeground(t.warning);
    } else {
      format.setForeground(t.textSecondary);
    }
    setFormat(0, int(text.size()), format);
  }

private:
  bool diffMode_ = true;
};

// ZCode WorkLogRow + QueuedSummaryContent + ToolCallProgressIndicator:
// - 60fps ZCode `gradient-flow` sweep across running labels (4s cycle).
// - Rolling text swap (300ms ease-out): old label slides up & fades while new
//   label slides in from below whenever the label changes.
// - Indeterminate 2px progress bar (1.2s ease-in-out) along the bottom edge
//   while the tool call (read, write, edit, command, search) is running.
// - Smooth 200ms chevron rotation (0 -> 90deg) and opacity fade on hover.
class WorkLogHeadWidget : public QWidget {
public:
  explicit WorkLogHeadWidget(QWidget *parent = nullptr) : QWidget(parent)
  {
    setFixedHeight(28);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover);
    repaintOnThemeChange(this);
  }

  void setIcon(const QString &icon)
  {
    if (icon_ == icon) return;
    icon_ = icon;
    update();
  }
  void setLabel(const QString &label)
  {
    if (label_ == label) return;
    // ZCode QueuedSummaryContent rolling swap when transitioning text in place.
    if (!label_.isEmpty() && uiAnimationsEnabled() && isVisible()) {
      prevLabel_ = label_;
      rollT_ = 0.0;
      if (!rollTimer_) {
        rollTimer_ = new QTimer(this);
        rollTimer_->setInterval(16);
        connect(rollTimer_, &QTimer::timeout, this, [this] {
          const qint64 elapsed = QDateTime::currentMSecsSinceEpoch() - rollStartMs_;
          rollT_ = qBound<qreal>(0.0, elapsed / 300.0, 1.0);
          if (rollT_ >= 1.0) {
            rollTimer_->stop();
            prevLabel_.clear();
          }
          update();
        });
      }
      rollStartMs_ = QDateTime::currentMSecsSinceEpoch();
      rollTimer_->start();
    } else {
      prevLabel_.clear();
      rollT_ = 1.0;
    }
    label_ = label;
    update();
  }
  void setFailed(bool failed)
  {
    if (failed_ == failed) return;
    failed_ = failed;
    update();
  }
  void setChevronVisible(bool visible)
  {
    chevronVisible_ = visible;
    setCursor(visible ? Qt::PointingHandCursor : Qt::ArrowCursor);
    update();
  }
  void setClickable(bool clickable)
  {
    setCursor(clickable ? Qt::PointingHandCursor : Qt::ArrowCursor);
    update();
  }
  void setShimmer(bool shimmer)
  {
    if (shimmer_ == shimmer) return;
    shimmer_ = shimmer;
    if (shimmer && uiAnimationsEnabled()) {
      if (!shineTimer_) {
        shineTimer_ = new QTimer(this);
        shineTimer_->setInterval(16); // smooth 60fps ZCode gradient-flow + progress bar
        connect(shineTimer_, &QTimer::timeout, this, [this] {
          update();
        });
      }
      if (isVisible() && !shineTimer_->isActive()) shineTimer_->start();
    } else if (shineTimer_) {
      shineTimer_->stop();
    }
    update();
  }
  void setExpanded(bool expanded)
  {
    expanded_ = expanded;
    chevTarget_ = expanded ? 90 : 0;
    if (!uiAnimationsEnabled()) {
      chevAngle_ = chevTarget_;
      update();
      return;
    }
    if (!chevTimer_) {
      chevTimer_ = new QTimer(this);
      chevTimer_->setInterval(16);
      connect(chevTimer_, &QTimer::timeout, this, [this] {
        const qreal diff = chevTarget_ - chevAngle_;
        if (qAbs(diff) <= 1.2) {
          chevAngle_ = chevTarget_;
          chevTimer_->stop();
        } else {
          // Ease-out curve matching ZCode duration-200 ease-out chevron rotation.
          chevAngle_ += diff * 0.24;
        }
        update();
      });
    }
    chevTimer_->start();
  }

  std::function<void()> onClick;

protected:
  void showEvent(QShowEvent *event) override
  {
    QWidget::showEvent(event);
    if (shimmer_ && shineTimer_ && uiAnimationsEnabled() && !shineTimer_->isActive())
      shineTimer_->start();
  }

  void hideEvent(QHideEvent *event) override
  {
    if (shineTimer_) shineTimer_->stop();
    QWidget::hideEvent(event);
  }

  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();

    // Focus-visible ring only on keyboard navigation.
    if (hasFocus() && keyboardFocus_) {
      painter.setPen(QPen(t.alpha(t.primary, 0.7), 1.5));
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 6, 6);
    }

    // Hover wash behind expandable rows.
    if (underMouse() && chevronVisible_) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.bgHover);
      painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);
    }

    // Flat ZCode-style leading icon (no boxed tile background behind the glyph).
    QColor iconColor = t.textTertiary;
    if (failed_) {
      iconColor = t.danger;
    } else if (shimmer_) {
      iconColor = t.accent;
    } else if (icon_ == QStringLiteral("edit") || icon_ == QStringLiteral("brain")
               || icon_ == QStringLiteral("bot")) {
      iconColor = t.accent;
    } else if (icon_ == QStringLiteral("terminal") || icon_ == QStringLiteral("globe")
               || icon_ == QStringLiteral("monitor")) {
      iconColor = t.info;
    }
    const QRectF chip(2, (height() - 24) / 2.0, 24, 24);
    paintIcon(painter, icon_, QRectF(chip.center().x() - 7.5, chip.center().y() - 7.5, 15, 15),
              iconColor, 1.75);

    int trailingW = 0;
    if (chevronVisible_) trailingW += 16;
    if (failed_) trailingW += 16;
    const int textX = 34;
    const int textAvail = qMax(0, width() - textX - trailingW - 4);
    const QFont font = uiFont(13, QFont::Medium);
    const QString shown = QFontMetrics(font).elidedText(label_, Qt::ElideRight, textAvail);
    const QRectF textRect(textX, 0, textAvail, height());
    painter.setFont(font);

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const auto drawLabelWithShimmer = [&](const QRectF &r, const QString &text, qreal opacity) {
      painter.save();
      painter.setOpacity(opacity);
      painter.setPen(shimmer_ ? t.textSecondary : t.textSecondary);
      painter.drawText(r, Qt::AlignVCenter | Qt::AlignLeft, text);
      if (shimmer_ && uiAnimationsEnabled()) {
        // ZCode `gradient-flow` (4s linear, sweeps 0..50%, holds 50..100%).
        const qreal phase = std::fmod(now / 4000.0, 1.0);
        const qreal sweep = phase < 0.5 ? (phase / 0.5) : 1.0;
        const qreal textW = qMax<qreal>(80.0, QFontMetricsF(font).horizontalAdvance(text));
        const qreal gradW = textW * 2.4;
        const qreal startX = r.left() - gradW * 0.6 + (textW + gradW * 0.8) * sweep;
        QLinearGradient grad(startX, 0, startX + gradW * 0.55, 0);
        grad.setColorAt(0.0, t.alpha(t.textPrimary, 0.0));
        grad.setColorAt(0.32, t.alpha(t.textPrimary, 0.20));
        grad.setColorAt(0.50, t.alpha(t.textPrimary, 0.96));
        grad.setColorAt(0.68, t.alpha(t.textPrimary, 0.20));
        grad.setColorAt(1.0, t.alpha(t.textPrimary, 0.0));
        painter.setClipRect(r);
        painter.setPen(QPen(QBrush(grad), 1));
        painter.drawText(r, Qt::AlignVCenter | Qt::AlignLeft, text);
      }
      painter.restore();
    };

    if (!prevLabel_.isEmpty() && rollT_ < 1.0) {
      // ZCode cubic-bezier(0.4, 0, 0.2, 1) approximated by smooth cubic ease-out.
      const qreal ease = 1.0 - std::pow(1.0 - rollT_, 3.0);
      const qreal shift = 10.0; // ~0.8em roll
      painter.save();
      painter.setClipRect(textRect);
      const QString prevShown = QFontMetrics(font).elidedText(prevLabel_, Qt::ElideRight, textAvail);
      drawLabelWithShimmer(textRect.translated(0, -shift * ease), prevShown, 1.0 - ease);
      drawLabelWithShimmer(textRect.translated(0, shift * (1.0 - ease)), shown, ease);
      painter.restore();
    } else {
      drawLabelWithShimmer(textRect, shown, 1.0);
    }

    // ZCode `tool-call-progress-indeterminate` (1.2s ease-in-out infinite):
    // thin 2px sliding highlight along the bottom edge under the label while running.
    if (shimmer_ && uiAnimationsEnabled() && textAvail > 24) {
      const qreal p = std::fmod(now / 1200.0, 1.0);
      // ease-in-out
      const qreal ep = p < 0.5 ? 2.0 * p * p : 1.0 - std::pow(-2.0 * p + 2.0, 2.0) / 2.0;
      const qreal trackX = textX;
      const qreal trackW = textAvail;
      const qreal barW = trackW * 0.33;
      const qreal barX = trackX - barW + (trackW + barW) * ep;
      const qreal barY = height() - 2.0;
      painter.save();
      painter.setClipRect(QRectF(trackX, barY, trackW, 2.0));
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.alpha(t.accent, 0.14));
      painter.drawRoundedRect(QRectF(trackX, barY, trackW, 1.6), 0.8, 0.8);
      QLinearGradient barGrad(barX, 0, barX + barW, 0);
      barGrad.setColorAt(0.0, t.alpha(t.accent, 0.0));
      barGrad.setColorAt(0.5, t.alpha(t.accent, 0.85));
      barGrad.setColorAt(1.0, t.alpha(t.accent, 0.0));
      painter.setBrush(barGrad);
      painter.drawRoundedRect(QRectF(barX, barY, barW, 1.8), 0.9, 0.9);
      painter.restore();
    }

    int right = width() - 2;
    if (chevronVisible_) {
      const qreal chevAlpha = (expanded_ || underMouse()) ? 0.95 : 0.35;
      painter.save();
      painter.translate(right - 8, height() / 2.0);
      painter.rotate(chevAngle_);
      paintIcon(painter, QStringLiteral("chevron-right"), QRectF(-6, -6, 12, 12),
                t.alpha(t.textMuted, chevAlpha), 1.9);
      painter.restore();
      right -= 16;
    }
    if (failed_) {
      paintIcon(painter, QStringLiteral("close"), QRectF(right - 14, (height() - 12) / 2.0, 12, 12),
                t.alpha(t.danger, 0.55), 1.9);
    }
  }

  void resizeEvent(QResizeEvent *event) override
  {
    QWidget::resizeEvent(event);
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    if (event->button() == Qt::LeftButton) {
      setFocus();
      if (onClick) onClick();
    }
  }

  void focusInEvent(QFocusEvent *event) override
  {
    keyboardFocus_ = event->reason() == Qt::TabFocusReason || event->reason() == Qt::BacktabFocusReason
        || event->reason() == Qt::ShortcutFocusReason;
    QWidget::focusInEvent(event);
    update();
  }

  void focusOutEvent(QFocusEvent *event) override
  {
    keyboardFocus_ = false;
    QWidget::focusOutEvent(event);
    update();
  }

  void keyPressEvent(QKeyEvent *event) override
  {
    if ((event->key() == Qt::Key_Space || event->key() == Qt::Key_Return
         || event->key() == Qt::Key_Enter) && onClick) {
      onClick();
      event->accept();
      return;
    }
    QWidget::keyPressEvent(event);
  }

private:
  QString icon_ = QStringLiteral("wrench");
  QString label_;
  QString prevLabel_;
  QTimer *shineTimer_ = nullptr;
  QTimer *chevTimer_ = nullptr;
  QTimer *rollTimer_ = nullptr;
  qint64 rollStartMs_ = 0;
  qreal rollT_ = 1.0;
  qreal chevAngle_ = 0.0;
  qreal chevTarget_ = 0.0;
  bool expanded_ = false;
  bool chevronVisible_ = false;
  bool failed_ = false;
  bool shimmer_ = false;
  bool keyboardFocus_ = false;
};


} // namespace

QString toolCardLabel(const QString &name)
{
  // Present-tense verb phrase without a target (kept for callers that only
  // have the tool name; rows use toolWorkLabel for the full sentence).
  if (name.isEmpty()) return QStringLiteral("Tool");
  return toolMetaFor(name).doing;
}

QString toolKindIcon(const QString &name)
{
  // T3 toolActivity icons: read->eye, edit->square-pen, subagent->bot,
  // other/dynamic -> wrench (see toolMetaFor).
  return toolMetaFor(name).icon;
}

// thread.js toolArg: first present of url/query/path/filePath/command/
// pattern/objective/tabId/title, whitespace-collapsed.
QString toolArgumentText(const QJsonObject &input)
{
  for (const char *key : {"url", "query", "path", "filePath", "file_path", "file", "command",
                          "pattern", "label", "description", "role", "objective", "tabId", "title"}) {
    const QString value = input.value(QLatin1String(key)).toString();
    if (!value.isEmpty()) return QString(value).replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" ")).left(140);
  }
  return {};
}

// thread.js renderTool failed derivation.
bool toolCallFailed(const ToolCall &call)
{
  if (call.status == QStringLiteral("running")) return false;
  if (call.status == QStringLiteral("failed")) return true;
  if (call.status == QStringLiteral("done")) return false;
  static const QRegularExpression failedText(QStringLiteral("\"error\"|Error:|failed"),
                                             QRegularExpression::CaseInsensitiveOption);
  return failedText.match(call.output).hasMatch();
}

namespace {

QString collapsedWhitespace(const QString &value)
{
  return QString(value).replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" ")).trimmed();
}

QString firstPresent(const QJsonObject &input, const std::initializer_list<const char *> &keys)
{
  for (const char *key : keys) {
    const QString value = input.value(QLatin1String(key)).toString();
    if (!value.trimmed().isEmpty()) return collapsedWhitespace(value).left(140);
  }
  return {};
}

// "Reading {t}" + infinitive "read" -> "read {t}".
QString withInfinitive(const QString &phrase, const QString &infinitive)
{
  const int space = phrase.indexOf(QLatin1Char(' '));
  if (space < 0) return infinitive;
  return infinitive + phrase.mid(space);
}

// T3 liveWorkEntryLabel for commands: only the program is named
// ("Running npm"); the full command is in the expanded body.
QString commandProgram(const QString &command)
{
  const QStringList tokens = command.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
  for (QString token : tokens) {
    if (token.contains(QLatin1Char('='))) continue; // VAR=value prefix
    token = token.remove(QLatin1Char('"')).remove(QLatin1Char('\''));
    const int slash = token.lastIndexOf(QLatin1Char('/'));
    if (slash >= 0) token = token.mid(slash + 1);
    const int backslash = token.lastIndexOf(QLatin1Char('\\'));
    if (backslash >= 0) token = token.mid(backslash + 1);
    return token;
  }
  return {};
}

QString labelTarget(const ToolCall &call)
{
  switch (toolActionKind(call.name)) {
    case ToolAction::Read:
    case ToolAction::Edit:
      return firstPresent(call.input, {"path", "filePath", "file_path", "file"});
    case ToolAction::CodeSearch:
      return firstPresent(call.input, {"pattern", "query", "path", "filePath", "file_path"});
    case ToolAction::WebSearch:
      return (call.name == QStringLiteral("webfetch") || call.name == QStringLiteral("web_fetch"))
          ? firstPresent(call.input, {"url"})
          : firstPresent(call.input, {"query"});
    case ToolAction::Browser:
      return firstPresent(call.input, {"url", "title", "tabId"});
    case ToolAction::Subagent: {
      const QString desc = call.extra.value(QStringLiteral("subagentDescription")).toString();
      const QString current = call.extra.value(QStringLiteral("subagentCurrentTool")).toString();
      if (!current.isEmpty()) {
        return (desc.isEmpty() ? QString() : desc.left(48) + QStringLiteral(" · ")) + current.left(64);
      }
      if (!desc.isEmpty()) return desc.left(80);
      return firstPresent(call.input, {"label", "description", "role", "agent_id", "objective"});
    }
    case ToolAction::Command:
    case ToolAction::Other:
      break;
  }
  if (call.name.startsWith(QStringLiteral("docker_"))) return toolArgument(call);
  return {};
}

} // namespace

ToolAction toolActionKind(const QString &name)
{
  if (name == QStringLiteral("read_file") || name == QStringLiteral("read")
      || name == QStringLiteral("list_files") || name == QStringLiteral("list_directory")
      || name == QStringLiteral("list") || name == QStringLiteral("ls")) {
    return ToolAction::Read;
  }
  if (editToolNames().contains(name) || name == QStringLiteral("replace_file_content")
      || name == QStringLiteral("multi_replace_file_content")
      || name == QStringLiteral("write_to_file")) {
    return ToolAction::Edit;
  }
  if (shellToolNames().contains(name)) return ToolAction::Command;
  if (name == QStringLiteral("grep") || name == QStringLiteral("search_files")
      || name == QStringLiteral("glob") || name == QStringLiteral("glob_files")) {
    return ToolAction::CodeSearch;
  }
  if (name == QStringLiteral("web_search") || name == QStringLiteral("websearch")
      || name == QStringLiteral("webfetch") || name == QStringLiteral("web_fetch")) {
    return ToolAction::WebSearch;
  }
  if (name.startsWith(QStringLiteral("preview_"))) return ToolAction::Browser;
  if (name == QStringLiteral("task") || name == QStringLiteral("subagent")
      || name == QStringLiteral("spawn_agent") || name == QStringLiteral("wait_agents")
      || name == QStringLiteral("list_agents") || name == QStringLiteral("cancel_agent")
      || name == QStringLiteral("review_agent") || name == QStringLiteral("swarm_board")
      || name == QStringLiteral("message_agent")) {
    return ToolAction::Subagent;
  }
  return ToolAction::Other;
}

QString toolWorkLabel(const ToolCall &call)
{
  const ToolMeta meta = toolMeta(call);
  const bool running = call.status == QStringLiteral("running");
  const bool failed = toolCallFailed(call);

  if (toolActionKind(call.name) == ToolAction::Command) {
    const QString program = commandProgram(call.input.value(QStringLiteral("command")).toString());
    const QString verb = failed ? QStringLiteral("Failed") : (running ? QStringLiteral("Running") : QStringLiteral("Ran"));
    return program.isEmpty() ? verb + QStringLiteral(" command") : verb + QLatin1Char(' ') + program;
  }

  const QString target = labelTarget(call);
  const QString &present = meta.doingTarget;
  const QString &past = meta.didTarget;
  if (!target.isEmpty() && !present.isEmpty()) {
    if (failed) {
      return QStringLiteral("Failed to ") + withInfinitive(present, meta.infinitive).replace(QStringLiteral("{t}"), target);
    }
    QString text = running ? present : past;
    return text.replace(QStringLiteral("{t}"), target);
  }
  if (failed) {
    if (!meta.infinitive.isEmpty()) {
      return QStringLiteral("Failed to ") + withInfinitive(meta.doing, meta.infinitive);
    }
    return meta.did + QStringLiteral(" failed");
  }
  return running ? meta.doing : meta.did;
}

QString toolTargetPath(const ToolCall &call)
{
  switch (toolActionKind(call.name)) {
    case ToolAction::Read:
    case ToolAction::Edit:
      return firstPresent(call.input, {"path", "filePath", "file_path", "file"});
    default:
      return {};
  }
}

namespace {

// T3 toolGroupActionCount for read/edit: distinct files, with file-less
// entries counted individually.
int distinctFileCount(ToolAction action, const QVector<ToolCall> &entries)
{
  QSet<QString> files;
  int withoutFiles = 0;
  for (const ToolCall &entry : entries) {
    const QString path = firstPresent(entry.input, {"path", "filePath", "file_path", "file"});
    if (path.isEmpty()) {
      withoutFiles++;
    } else {
      files.insert(path);
    }
    Q_UNUSED(action);
  }
  return files.size() + withoutFiles;
}

int actionPriority(ToolAction action)
{
  // T3 summaryActionPriority: command/edit first, other/update last.
  switch (action) {
    case ToolAction::Command:
    case ToolAction::Edit:
      return 0;
    case ToolAction::Other:
      return 2;
    default:
      return 1;
  }
}

QString actionClause(ToolAction action, const QVector<ToolCall> &entries, bool presentTense)
{
  const int count = int(entries.size());
  switch (action) {
    case ToolAction::Read: {
      const int files = distinctFileCount(action, entries);
      return presentTense
          ? (files == 1 ? QStringLiteral("Reading 1 file") : QStringLiteral("Reading %1 files").arg(files))
          : (files == 1 ? QStringLiteral("Read 1 file") : QStringLiteral("Read %1 files").arg(files));
    }
    case ToolAction::Edit: {
      const int files = distinctFileCount(action, entries);
      return presentTense
          ? (files == 1 ? QStringLiteral("Changing 1 file") : QStringLiteral("Changing %1 files").arg(files))
          : (files == 1 ? QStringLiteral("Changed 1 file") : QStringLiteral("Changed %1 files").arg(files));
    }
    case ToolAction::Command:
      return presentTense
          ? (count == 1 ? QStringLiteral("Running 1 command") : QStringLiteral("Running %1 commands").arg(count))
          : (count == 1 ? QStringLiteral("Ran 1 command") : QStringLiteral("Ran %1 commands").arg(count));
    case ToolAction::CodeSearch: {
      const bool globOnly = std::all_of(entries.begin(), entries.end(), [](const ToolCall &tool) {
        return tool.name == QStringLiteral("glob") || tool.name == QStringLiteral("glob_files");
      });
      if (globOnly) return presentTense ? QStringLiteral("Searching files") : QStringLiteral("Searched files");
      return presentTense
          ? QStringLiteral("Searching code %1 time%2").arg(count).arg(count == 1 ? QString() : QStringLiteral("s"))
          : QStringLiteral("Searched code %1 time%2").arg(count).arg(count == 1 ? QString() : QStringLiteral("s"));
    }
    case ToolAction::WebSearch:
      return presentTense
          ? QStringLiteral("Searching the web %1 time%2").arg(count).arg(count == 1 ? QString() : QStringLiteral("s"))
          : QStringLiteral("Searched the web %1 time%2").arg(count).arg(count == 1 ? QString() : QStringLiteral("s"));
    case ToolAction::Browser:
      return presentTense
          ? QStringLiteral("Using browser %1 time%2").arg(count).arg(count == 1 ? QString() : QStringLiteral("s"))
          : QStringLiteral("Used browser %1 time%2").arg(count).arg(count == 1 ? QString() : QStringLiteral("s"));
    case ToolAction::Subagent:
      return presentTense
          ? (count == 1 ? QStringLiteral("Running 1 subagent") : QStringLiteral("Running %1 subagents").arg(count))
          : (count == 1 ? QStringLiteral("Ran 1 subagent") : QStringLiteral("Ran %1 subagents").arg(count));
    case ToolAction::Other:
      return presentTense
          ? (count == 1 ? QStringLiteral("Using 1 tool") : QStringLiteral("Using %1 tools").arg(count))
          : (count == 1 ? QStringLiteral("Used 1 tool") : QStringLiteral("Used %1 tools").arg(count));
  }
  return {};
}

QString joinClauses(QStringList items)
{
  if (items.isEmpty()) return {};
  if (items.size() == 1) return items.first();
  if (items.size() == 2) return items[0] + QStringLiteral(" and ") + items[1];
  QString out = items.mid(0, items.size() - 1).join(QStringLiteral(", "));
  return out + QStringLiteral(", and ") + items.last();
}

} // namespace

QString toolGroupSummary(const QVector<ToolCall> &tools, bool *hasFailure)
{
  if (hasFailure) *hasFailure = false;
  if (tools.isEmpty()) return {};

  bool presentTense = false;
  QVector<ToolAction> order;
  QHash<int, QVector<ToolCall>> groups;
  for (const ToolCall &tool : tools) {
    if (hasFailure && toolCallFailed(tool)) *hasFailure = true;
    if (tool.status == QStringLiteral("running")) presentTense = true;
    const ToolAction action = toolActionKind(tool.name);
    const int key = int(action);
    if (!groups.contains(key)) order.append(action);
    groups[key].append(tool);
  }

  struct Clause {
    int index;
    int priority;
    int count;
    QString label;
  };
  QVector<Clause> clauses;
  for (int i = 0; i < order.size(); ++i) {
    const ToolAction action = order[i];
    clauses.append({i, actionPriority(action), int(groups[int(action)].size()),
                    actionClause(action, groups[int(action)], presentTense)});
  }
  QVector<Clause> selected = clauses;
  std::sort(selected.begin(), selected.end(), [](const Clause &a, const Clause &b) {
    return a.priority != b.priority ? a.priority < b.priority : a.index < b.index;
  });
  // T3 keeps at most two clauses; the rest collapse into one remainder clause.
  selected = selected.mid(0, qMin(2, int(selected.size())));
  std::sort(selected.begin(), selected.end(), [](const Clause &a, const Clause &b) { return a.index < b.index; });

  QStringList labels;
  int summarized = 0;
  for (const Clause &clause : selected) {
    labels.append(clause.label);
    summarized += clause.count;
  }
  const int remaining = int(tools.size()) - summarized;
  if (remaining > 0) {
    labels.append(presentTense
        ? (remaining == 1 ? QStringLiteral("performing 1 other action")
                          : QStringLiteral("performing %1 other actions").arg(remaining))
        : (remaining == 1 ? QStringLiteral("performed 1 other action")
                          : QStringLiteral("performed %1 other actions").arg(remaining)));
  }
  for (int i = 1; i < labels.size(); ++i) {
    labels[i] = labels[i].left(1).toLower() + labels[i].mid(1);
  }
  return joinClauses(labels);
}

QString toolGroupSummaryIcon(const QVector<ToolCall> &tools)
{
  if (tools.isEmpty()) return QStringLiteral("wrench");
  const ToolAction first = toolActionKind(tools.first().name);
  const bool uniform = std::all_of(tools.begin(), tools.end(), [first](const ToolCall &tool) {
    return toolActionKind(tool.name) == first;
  });
  if (!uniform) return QStringLiteral("hammer");
  switch (first) {
    case ToolAction::Read:
      return QStringLiteral("eye");
    case ToolAction::Edit:
      return QStringLiteral("edit");
    case ToolAction::Command:
      return QStringLiteral("terminal");
    case ToolAction::CodeSearch:
      return QStringLiteral("search");
    case ToolAction::WebSearch:
      return QStringLiteral("globe");
    case ToolAction::Browser:
      return QStringLiteral("monitor");
    case ToolAction::Subagent:
      return QStringLiteral("bot");
    case ToolAction::Other:
      return QStringLiteral("wrench");
  }
  return QStringLiteral("wrench");
}

QString thoughtPreviewLine(const QString &markdown)
{
  // Bounded lookahead: the collapsed row only ever shows a short preview.
  QString text = markdown.left(8192);

  // A lone **bold heading** on the first line is the whole preview.
  static const QRegularExpression headingRe(QStringLiteral("^\\s*\\*\\*([^\\*\\r\\n]+)\\*\\*[ \\t]*(?:\\r?\\n|$)"));
  const QRegularExpressionMatch headingMatch = headingRe.match(text);
  const bool headingOnly = headingMatch.hasMatch();
  if (headingOnly) text = headingMatch.captured(1);

  text = text.replace(QRegularExpression(QStringLiteral("!?\\[([^\\]]*)\\]\\([^)]*\\)")), QStringLiteral("\\1"));
  text = text.replace(QRegularExpression(QStringLiteral("(?m)^[ \\t]*(?:#{1,6}|[-*+]|\\d+\\.)[ \\t]+")), QString());
  // Strip paired emphasis markers; path globs (src/**) have no closing pair
  // inside one word and keep their asterisks via the guard on stray pairs.
  static const QRegularExpression boldRe(QStringLiteral("\\*\\*([^*\\n]+)\\*\\*"));
  text = text.replace(boldRe, QStringLiteral("\\1"));
  static const QRegularExpression italicRe(QStringLiteral("(^|[^\\w*])\\*([^\\s*][^*\\n]*[^\\s*])\\*(?![\\w*])"));
  text = text.replace(italicRe, QStringLiteral("\\1\\2"));
  text = text.replace(QRegularExpression(QStringLiteral("`+|~~")), QString());
  text = collapsedWhitespace(text);

  if (headingOnly) return text.left(2048);
  static const QRegularExpression sentenceEnd(QStringLiteral("[.?!][\"'\u201D\u2019)]?(?=\\s)|[\u3002\uFF01\uFF1F][\"'\u201D\u2019)\uFF09\u300D\u300F]?"));
  const QRegularExpressionMatch end = sentenceEnd.match(text);
  if (end.hasMatch()) text = text.left(end.capturedEnd());
  return text.left(2048);
}


// ---------------------------------------------------------------------- Orb
// Port of ZCode's ChatLoadingOrbs (chat-loading.tsx), morphed into our own
// LazyCode logo (two entangled crescents sampled from resources/brand/logo.svg)
// instead of ZCode's "Z" dot matrix. 105-dot 3D Fibonacci sphere rotating at
// 60fps over an 8240ms cycle (5000ms sphere -> 1296ms morph -> 864ms hold
// -> 792ms morph back).
class ThinkingPanel::Orb : public QWidget {
public:
  explicit Orb(QWidget *parent = nullptr) : QWidget(parent)
  {
    setFixedSize(20, 20);
    initGeometry();
    startedMs_ = QDateTime::currentMSecsSinceEpoch();
    timer_.setInterval(16); // smooth 60fps
    connect(&timer_, &QTimer::timeout, this, [this] { update(); });
    repaintOnThemeChange(this);
  }

  void setRunning(bool running)
  {
    if (running_ == running) return;
    running_ = running;
    if (running) startedMs_ = QDateTime::currentMSecsSinceEpoch();
    if (running && isVisible() && uiAnimationsEnabled()) timer_.start();
    else timer_.stop();
    update();
  }

protected:
  void showEvent(QShowEvent *event) override
  {
    QWidget::showEvent(event);
    if (running_ && uiAnimationsEnabled()) timer_.start();
  }

  void hideEvent(QHideEvent *event) override
  {
    timer_.stop();
    QWidget::hideEvent(event);
  }

  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    const Theme &t = theme();
    const QColor dotColor = running_ ? t.accent : t.textTertiary;

    if (!running_ || !uiAnimationsEnabled()) {
      // Static settled dot-matrix glyph.
      for (const QPointF &pt : zPoints_) {
        painter.setOpacity(0.9);
        painter.setBrush(dotColor);
        painter.drawEllipse(pt, 0.72, 0.72);
      }
      return;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qreal elapsed = std::fmod(qreal(now - startedMs_), 8240.0);
    const auto easeMorph = [](qreal x) {
      return x < 0.5 ? 4.0 * x * x * x : 1.0 - std::pow(-2.0 * x + 2.0, 3.0) / 2.0;
    };
    qreal morph = 0.0;
    if (elapsed < 5000.0) morph = 0.0;
    else if (elapsed < 6296.0) morph = easeMorph((elapsed - 5000.0) / 1296.0);
    else if (elapsed < 7160.0) morph = 1.0;
    else if (elapsed < 7952.0) morph = 1.0 - easeMorph((elapsed - 7160.0) / 792.0);
    else morph = 0.0;

    const qreal angle = (now / 2500.0) * 2.0 * 3.14159265358979323846;
    const qreal cosA = std::cos(angle);
    const qreal sinA = std::sin(angle);
    const qreal count = qreal(kDotCount);

    painter.setBrush(dotColor);
    for (int i = 0; i < kDotCount; ++i) {
      const Vec3 &sp = sphere_[i];
      const qreal orbX = 10.0 + 8.5 * (sp.x * cosA + sp.z * sinA);
      const qreal orbY = 10.0 - 8.5 * sp.y;
      const qreal depth = (-sp.x * sinA + sp.z * cosA + 1.0) * 0.5;
      const qreal orbOpacity = (i % 3 == 0) ? (0.35 + 0.60 * depth) : 0.0;

      const qreal stagger = (morph == 0.0 || morph == 1.0)
          ? morph
          : qBound<qreal>(0.0, morph + (i / count - 0.5) * 0.06, 1.0);
      const bool isTarget = targetIndex_[i] >= 0;
      const QPointF tgt = isTarget ? zPoints_[targetIndex_[i]] : QPointF(orbX, orbY);
      const qreal dx = tgt.x() - orbX;
      const qreal dy = tgt.y() - orbY;
      const qreal len = std::hypot(dx, dy);
      const qreal invLen = len > 1e-6 ? 1.0 / len : 1.0;
      const qreal arc = std::sin(3.14159265358979323846 * stagger) * 0.45 * ((i % 2) ? 1.0 : -1.0);
      const qreal px = orbX + dx * stagger - dy * invLen * arc;
      const qreal py = orbY + dy * stagger + dx * invLen * arc;
      const qreal alpha = orbOpacity + ((isTarget ? 1.0 : 0.0) - orbOpacity) * stagger;
      if (alpha <= 0.02) continue;
      painter.setOpacity(alpha);
      painter.drawEllipse(QPointF(px, py), 0.65, 0.65);
    }
  }

private:
  struct Vec3 { qreal x, y, z; };
  static constexpr int kDotCount = 105;

  void initGeometry()
  {
    // Sampled centerline of both entangled photon-arc crescents from
    // resources/brand/logo.svg, mapped cleanly into the 20x20 orb viewport.
    static const qreal kLogoCoords[][2] = {
      // Upper-left crescent
      {12.21, 3.36}, {11.12, 3.09}, {10.00, 3.00}, {9.10, 3.06}, {8.02, 3.29},
      {6.96, 3.69},  {6.00, 4.25},  {5.14, 4.96},  {4.53, 5.63}, {3.91, 6.55},
      {3.44, 7.57},  {3.13, 8.64},  {3.00, 9.75},  {3.03, 10.65}, {3.22, 11.75},
      // Lower-right crescent (180-degree symmetric partner)
      {7.79, 16.64}, {8.88, 16.91}, {10.00, 17.00}, {10.90, 16.94}, {11.98, 16.71},
      {13.04, 16.31},{14.00, 15.75},{14.86, 15.04}, {15.47, 14.37}, {16.09, 13.45},
      {16.56, 12.43},{16.87, 11.36},{17.00, 10.25}, {16.97, 9.35},  {16.78, 8.25},
    };
    constexpr int kLogoCount = int(sizeof(kLogoCoords) / sizeof(kLogoCoords[0]));
    zPoints_.clear();
    zPoints_.reserve(kLogoCount);
    for (int i = 0; i < kLogoCount; ++i)
      zPoints_.append(QPointF(kLogoCoords[i][0], kLogoCoords[i][1]));

    sphere_.resize(kDotCount);
    targetIndex_.fill(-1, kDotCount);
    const qreal golden = 3.14159265358979323846 * (3.0 - std::sqrt(5.0));
    for (int i = 0; i < kDotCount; ++i) {
      const qreal y = 1.0 - (qreal(i) / (kDotCount - 1)) * 2.0;
      const qreal r = std::sqrt(qMax<qreal>(0.0, 1.0 - y * y));
      const qreal theta = golden * i;
      sphere_[i] = {std::cos(theta) * r, y, std::sin(theta) * r};
    }
    for (int j = 0; j < kLogoCount; ++j) {
      const int idx = (j * kDotCount) / kLogoCount;
      if (idx >= 0 && idx < kDotCount) targetIndex_[idx] = j;
    }
  }

  QTimer timer_;
  QVector<Vec3> sphere_;
  QVector<QPointF> zPoints_;
  QVector<int> targetIndex_;
  qint64 startedMs_ = 0;
  bool running_ = false;
};

// Markdown body for reasoning/note steps. T3 WorkLogDetails kind="text":
// indented under the icon slot, capped at max-h-96 (384px) with its own
// scroll, and following live output while the reader is at the bottom edge.
class MarkdownStepView : public QTextEdit {
public:
  explicit MarkdownStepView(QWidget *parent = nullptr) : QTextEdit(parent)
  {
    setReadOnly(true);
    setFrameShape(QFrame::NoFrame);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::LinksAccessibleByMouse);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    document()->setDocumentMargin(0);
    viewport()->setAutoFillBackground(false);
    QPalette palette = this->palette();
    palette.setColor(QPalette::Base, Qt::transparent);
    palette.setColor(QPalette::Text, theme().textSecondary);
    palette.setColor(QPalette::Highlight, theme().selection);
    setPalette(palette);
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] {
      if (!text_.isEmpty()) setMarkdown(text_);
    });
    resizeTimer_.setSingleShot(true);
    resizeTimer_.setInterval(100);
    connect(&resizeTimer_, &QTimer::timeout, this, [this] {
      if (text_.isEmpty()) return;
      const QString keep = text_;
      text_.clear();
      setMarkdown(keep);
    });
  }

  void setMarkdown(const QString &text)
  {
    if (text_ == text) return;
    const bool follow = atBottom();
    // Streaming fast path (see MarkdownView): append-only growth inserts
    // the suffix; finalizeStreaming() forces the exact render at the end.
    const bool incremental = !pendingRender_ && !text_.isEmpty()
        && text.size() > text_.size() && text.startsWith(text_);
    const QString suffix = incremental ? text.mid(text_.size()) : QString();
    text_ = text;
    // A row built while hidden (e.g. a completed step folded behind the
    // work-group toggle) has a tiny fallback viewport width. Rendering there
    // wraps the text into many lines and caches a huge fixed height (up to
    // the 384px cap), which leaves a blank gap under the transcript once the
    // row is revealed. Defer until the first real layout width arrives.
    if (!isVisible() || viewport()->width() < 120) {
      pendingRender_ = true;
      return;
    }
    if (incremental) {
      QTextCursor cursor(document());
      cursor.movePosition(QTextCursor::End);
      cursor.insertText(suffix);
      renderedWidth_ = viewport()->width();
      setFixedHeight(qMin(int(document()->size().height()) + 2, 384));
      if (follow) followBottom();
    } else {
      renderNow();
    }
  }

  // Force the exact full render after incremental streaming updates.
  void finalizeStreaming()
  {
    if (text_.isEmpty()) return;
    const QString keep = text_;
    text_.clear();
    setMarkdown(keep);
  }

protected:
  void showEvent(QShowEvent *event) override
  {
    QTextEdit::showEvent(event);
    if (!text_.isEmpty() && pendingRender_) {
      QTimer::singleShot(0, this, [this] {
        if (isVisible() && pendingRender_ && viewport()->width() >= 120) renderNow();
      });
    }
  }

  void resizeEvent(QResizeEvent *event) override
  {
    QTextEdit::resizeEvent(event);
    if (text_.isEmpty()) return;
    const int w = viewport()->width();
    if (pendingRender_ || qAbs(renderedWidth_ - w) > 16) {
      if (pendingRender_ || renderedWidth_ < 120) {
        // First real layout: render now so the row reports its true height
        // before the surrounding layout settles.
        if (w >= 120) renderNow();
        else pendingRender_ = true;
      } else {
        renderedWidth_ = w;
        resizeTimer_.start(); // debounced; see ctor
      }
    }
  }

private:
  void renderNow()
  {
    if (text_.isEmpty()) return;
    const bool follow = atBottom();
    document()->setTextWidth(qMax(80, viewport()->width()));
    MarkdownRenderer renderer(theme());
    renderer.render(document(), text_);
    renderedWidth_ = viewport()->width();
    pendingRender_ = false;
    setFixedHeight(qMin(int(document()->size().height()) + 2, 384));
    if (follow) followBottom();
  }

  void followBottom()
  {
    QTimer::singleShot(0, this, [this] {
      if (auto *bar = verticalScrollBar()) bar->setValue(bar->maximum());
    });
  }

  bool atBottom() const
  {
    const auto *bar = verticalScrollBar();
    return !bar || bar->maximum() == 0 || bar->value() >= bar->maximum() - 1;
  }

  QString text_;
  int renderedWidth_ = 0;
  bool pendingRender_ = false;
  QTimer resizeTimer_;
};

// 24px icon tile for note/retry steps: chip-toned background (success for
// notes, warning for retries) instead of a bare tinted glyph.
class StepIcon : public QWidget {
public:
  StepIcon(const QString &icon, int tone, QWidget *parent = nullptr)
      : QWidget(parent), icon_(icon), tone_(tone)
  {
    setFixedSize(24, 24);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    QColor fg = t.textTertiary;
    QColor bg = t.dark ? t.alpha(t.fillSecondary, 0.55) : t.bgMuted;
    QColor border = t.borderTertiary;
    if (tone_ == 1) {
      fg = t.warning; bg = t.alpha(t.warning, 0.15); border = t.alpha(t.warning, 0.35);
    } else if (tone_ == 2) {
      fg = t.success; bg = t.alpha(t.success, 0.15); border = t.alpha(t.success, 0.30);
    }
    painter.setPen(QPen(border, 1));
    painter.setBrush(bg);
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);
    paintIcon(painter, icon_, QRectF(4.5, 4.5, 15, 15), fg, 1.9);
  }

private:
  QString icon_;
  int tone_ = 0; // 0 muted, 1 warning, 2 success
};

// ------------------------------------------------------------ ReasoningStep
// T3 reasoning row: brain icon, and either the flattened first-sentence
// preview (collapsed) or "Thinking"/"Thought" over the full trace
// (expanded, indented 28px, capped and following live output). The trace
// being streamed stays open on its own; once the user folds it that choice
// sticks instead of being overridden by the next event.
class ThinkingPanel::ReasoningStep : public QWidget
{
public:
  explicit ReasoningStep(QWidget *parent = nullptr) : QWidget(parent)
  {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    head_ = new WorkLogHeadWidget(this);
    head_->setIcon(QStringLiteral("brain"));
    head_->setLabel(QStringLiteral("Thought"));
    head_->onClick = [this] {
      holdThreadScroll(this);
      userSet_ = true;
      applyExpanded(!expanded_);
    };
    layout->addWidget(head_);

    body_ = new QWidget(this);
    auto *bodyLayout = new QHBoxLayout(body_);
    bodyLayout->setContentsMargins(34, 2, 2, 6);
    label_ = new MarkdownStepView(body_);
    bodyLayout->addWidget(label_, 1);
    body_->hide();
    layout->addWidget(body_);
  }

  void setText(const QString &text)
  {
    text_ = text;
    label_->setMarkdown(text);
    refreshHead();
  }

  void setRunning(bool running)
  {
    running_ = running;
    head_->setShimmer(streaming_ && running_);
    if (!running) label_->finalizeStreaming();
    refreshHead();
  }

  void setStreaming(bool streaming)
  {
    streaming_ = streaming;
    head_->setShimmer(streaming_ && running_);
    if (!userSet_) applyExpanded(streaming_);
    refreshHead();
  }

private:
  void applyExpanded(bool expanded)
  {
    // Streaming refreshes call setStreaming(true) on every reconcile. Only
    // animate on an actual hidden->visible transition; restarting fadeIn each
    // time kept the live thought near opacity 0 so it never became readable.
    if (expanded_ == expanded) return;
    expanded_ = expanded;
    head_->setExpanded(expanded_);
    body_->setVisible(expanded_);
    if (expanded_ && uiAnimationsEnabled()) fadeIn(body_, 220);
    refreshHead();
  }

  void refreshHead()
  {
    head_->setChevronVisible(!text_.trimmed().isEmpty());
    if (expanded_) {
      head_->setLabel((running_ || streaming_) ? QStringLiteral("Thinking") : QStringLiteral("Thought"));
      return;
    }
    const QString preview = thoughtPreviewLine(text_);
    head_->setLabel(preview.isEmpty()
                        ? (streaming_ ? QStringLiteral("Thinking") : QStringLiteral("Thought"))
                        : preview);
  }

  WorkLogHeadWidget *head_ = nullptr;
  QWidget *body_ = nullptr;
  MarkdownStepView *label_ = nullptr;
  QString text_;
  bool expanded_ = false;
  bool userSet_ = false;
  bool running_ = false;
  bool streaming_ = false;
};


// thread.js noteStepNode: intermediate narration as a markdown step.
class ThinkingPanel::NoteStep : public QWidget {
public:
  explicit NoteStep(QWidget *parent = nullptr) : QWidget(parent)
  {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(6);
    layout->addWidget(new StepIcon(QStringLiteral("check"), 2, this), 0, Qt::AlignTop);
    body_ = new MarkdownStepView(this);
    layout->addWidget(body_, 1);
  }

  void setText(const QString &text) { body_->setMarkdown(text); }

private:
  MarkdownStepView *body_ = nullptr;
};

// thread.js retryStepNode: "Retrying (attempt N) (delay): message".
// Rendered as a tinted warning container (was a plain text row) so a
// transient provider failure reads as a notice, not an error log line.
class ThinkingPanel::RetryStep : public QWidget {
public:
  explicit RetryStep(QWidget *parent = nullptr) : QWidget(parent)
  {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    repaintOnThemeChange(this);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(9, 7, 9, 7);
    layout->setSpacing(8);
    layout->addWidget(new StepIcon(QStringLiteral("circle-alert"), 1, this), 0, Qt::AlignTop);
    label_ = new QLabel(this);
    label_->setTextFormat(Qt::RichText);
    label_->setWordWrap(true);
    label_->setFont(uiFont(13));
    QPalette palette;
    palette.setColor(QPalette::WindowText, theme().textPrimary);
    label_->setPalette(palette);
    layout->addWidget(label_, 1);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.setPen(QPen(t.alpha(t.warning, 0.40), 1));
    painter.setBrush(t.alpha(t.warning, 0.10));
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 9, 9);
  }

public:
  void setRetry(int attempt, const QString &message, qint64 delayMs)
  {
    const QString delay = delayMs > 0
        ? (delayMs >= 1000 ? QStringLiteral(" (%1s)").arg(delayMs / 1000.0, 0, 'f', 1)
                           : QStringLiteral(" (%1ms)").arg(delayMs))
        : QString();
    QString html = QStringLiteral("<strong>Retrying (attempt %1)%2</strong>").arg(attempt).arg(delay.toHtmlEscaped());
    if (!message.isEmpty()) html += QLatin1Char(' ') + message.toHtmlEscaped();
    label_->setText(html);
  }

private:
  QLabel *label_ = nullptr;
};

// Pixel height of a QPlainTextEdit's content. document()->size().height()
// cannot be used here: QPlainTextDocumentLayout reports the *line count*
// as the height, which sized every body to a few dozen pixels.
int plainTextContentHeight(const QPlainTextEdit *edit)
{
  const QFontMetricsF metrics(edit->font());
  const qreal lineH = qMax<qreal>(1, metrics.lineSpacing());
  const int width = qMax(1, edit->viewport()->width());
  int visualLines = 0;
  for (QTextBlock block = edit->document()->begin(); block.isValid(); block = block.next()) {
    const qreal blockW = metrics.horizontalAdvance(block.text());
    visualLines += qMax(1, int(std::ceil(blockW / width)));
  }
  return int(std::ceil(visualLines * lineH));
}

// Terminal window dots (red/yellow/green) for the live panel header.
class TrafficDots : public QWidget {
public:
  explicit TrafficDots(QWidget *parent = nullptr) : QWidget(parent)
  {
    setFixedSize(36, 10);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QColor colors[3] = {t.alpha(t.danger, 0.85), t.alpha(t.warning, 0.85),
                              t.alpha(t.success, 0.85)};
    for (int i = 0; i < 3; ++i) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(colors[i]);
      painter.drawEllipse(QRectF(2 + i * 12, 2, 6, 6));
    }
  }
};

// Terminal-style panel hosting a command's prompt + output. Unframed
// (transparent) for every other tool kind, keeping the flat T3 body.
// Framed: dark inset with chrome header and a status accent bar (violet
// while running, green done, red failed).
class TerminalBodyHost : public QWidget {
public:
  explicit TerminalBodyHost(QWidget *parent = nullptr) : QWidget(parent)
  {
    animTimer_.setInterval(16);
    connect(&animTimer_, &QTimer::timeout, this, [this] { update(); });
  }
  bool framed = false;
  bool failed = false;
  bool running = false;
  QColor accent;

  void setRunning(bool on)
  {
    if (running == on) return;
    running = on;
    if (running && isVisible() && uiAnimationsEnabled()) animTimer_.start();
    else animTimer_.stop();
    update();
  }

protected:
  void showEvent(QShowEvent *event) override
  {
    QWidget::showEvent(event);
    if (running && uiAnimationsEnabled()) animTimer_.start();
  }

  void hideEvent(QHideEvent *event) override
  {
    animTimer_.stop();
    QWidget::hideEvent(event);
  }

  void paintEvent(QPaintEvent *) override
  {
    if (!framed) return;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setBrush(t.codeBg);
    painter.setPen(QPen(failed ? t.alpha(t.danger, 0.55) : t.borderTertiary, 1));
    painter.drawRoundedRect(bounds, 9, 9);

    QPainterPath clip;
    clip.addRoundedRect(QRectF(rect()), 9, 9);
    painter.save();
    painter.setClipPath(clip);
    if (accent.isValid()) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(accent);
      painter.drawRoundedRect(QRectF(0, 6, 3, height() - 12), 1.5, 1.5);
    }
    // ZCode-style indeterminate execution bar sweeping across the top edge
    // while a terminal command is actively running.
    if (running && uiAnimationsEnabled()) {
      const qint64 now = QDateTime::currentMSecsSinceEpoch();
      const qreal p = std::fmod(now / 1200.0, 1.0);
      const qreal ep = p < 0.5 ? 2.0 * p * p : 1.0 - std::pow(-2.0 * p + 2.0, 2.0) / 2.0;
      const qreal barW = width() * 0.33;
      const qreal barX = -barW + (width() + barW) * ep;
      QLinearGradient barGrad(barX, 0, barX + barW, 0);
      barGrad.setColorAt(0.0, t.alpha(t.accent, 0.0));
      barGrad.setColorAt(0.5, t.alpha(t.accent, 0.90));
      barGrad.setColorAt(1.0, t.alpha(t.accent, 0.0));
      painter.fillRect(QRectF(barX, 0, barW, 2.0), barGrad);
    }
    painter.restore();
  }

private:
  QTimer animTimer_;
};

// ----------------------------------------------------------------- ToolStep
// One flat WorkLog row per call (icon + sentence label + trailing marks);
// expanding reveals the plain mono body (diff/output) indented 28px,
// capped at max-h-64 (256px), with no card fill behind it.
class ThinkingPanel::ToolStep : public QWidget {
public:
  std::function<void(const QString &)> onOpenSubagent;

  explicit ToolStep(QWidget *parent = nullptr) : QWidget(parent)
  {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 0, 0, 0);
    layout->setSpacing(0);

    head_ = new WorkLogHeadWidget(this);
    head_->onClick = [this] {
      // Subagent / swarm spawn rows open the child thread (T3) instead of expanding.
      const QString subId = call_.extra.value(QStringLiteral("subagentSessionId")).toString();
      if (toolActionKind(call_.name) == ToolAction::Subagent && !subId.isEmpty() && onOpenSubagent) {
        onOpenSubagent(subId);
        return;
      }
      toggle();
    };
    layout->addWidget(head_);

    body_ = new QPlainTextEdit(this);
    body_->setReadOnly(true);
    body_->setFrameShape(QFrame::NoFrame);
    body_->setFont(codeFont(11));
    body_->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    body_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    body_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    body_->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
    body_->viewport()->setAutoFillBackground(false);
    QPalette palette = body_->palette();
    palette.setColor(QPalette::Base, Qt::transparent);
    palette.setColor(QPalette::Text, theme().textSecondary);
    body_->setPalette(palette);
    body_->setMaximumHeight(0);
    body_->setVisible(false);
    highlighter_ = new DiffHighlighter(body_->document());
    // Details indent aligns under the head label text (2px row padding +
    // 32px here = 34px, matching WorkLogHeadWidget's textX).
    auto *bodyHost = new QWidget(this);
    auto *bodyHostLayout = new QHBoxLayout(bodyHost);
    bodyHostLayout->setContentsMargins(32, 0, 0, 0);
    bodyHostLayout->setSpacing(0);
    layout->addWidget(bodyHost);
    bodyHost_ = bodyHost;
    // Terminal panel for command calls: prompt line over the output body
    // inside a framed inset, so output reads as a terminal session
    // instead of loose text on the row background. For other tools the
    // panel is unframed and the prompt hidden - the flat body unchanged.
    terminalPanel_ = new TerminalBodyHost(bodyHost);
    terminalPanel_->setAutoFillBackground(false);
    auto *panelLayout = new QVBoxLayout(terminalPanel_);
    panelLayout->setContentsMargins(0, 0, 0, 0);
    panelLayout->setSpacing(4);
    // Chrome header (visible only when framed): dots, title, status.
    headerRow_ = new QWidget(terminalPanel_);
    auto *headLayout = new QHBoxLayout(headerRow_);
    headLayout->setContentsMargins(0, 0, 0, 0);
    headLayout->setSpacing(8);
    headLayout->addWidget(new TrafficDots(headerRow_), 0, Qt::AlignVCenter);
    auto *termTitle = new QLabel(QStringLiteral("Terminal"), headerRow_);
    termTitle->setFont(uiFont(10, QFont::DemiBold));
    {
      QPalette titlePalette = termTitle->palette();
      titlePalette.setColor(QPalette::WindowText, theme().textTertiary);
      termTitle->setPalette(titlePalette);
    }
    headLayout->addWidget(termTitle, 0, Qt::AlignVCenter);
    headLayout->addStretch(1);
    termStatus_ = new QLabel(headerRow_);
    termStatus_->setFont(codeFont(10));
    headLayout->addWidget(termStatus_, 0, Qt::AlignVCenter);
    headerRow_->hide();
    panelLayout->addWidget(headerRow_);
    prompt_ = new QLabel(terminalPanel_);
    prompt_->setFont(codeFont(11));
    {
      QPalette promptPalette = prompt_->palette();
      promptPalette.setColor(QPalette::WindowText, theme().textPrimary);
      prompt_->setPalette(promptPalette);
    }
    prompt_->setWordWrap(true);
    prompt_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    prompt_->hide();
    panelLayout->addWidget(prompt_);
    panelLayout->addWidget(body_);
    bodyHostLayout->addWidget(terminalPanel_, 1);
    terminalLayout_ = panelLayout;
  }

  // T3 work-live row: the latest step of a running turn reads present-tense
  // with the shine sweep even after the call itself finished, until the
  // next step replaces it as the tail.
  void setActive(bool active)
  {
    if (active_ == active) return;
    active_ = active;
    refreshHead();
  }

  // The turn is over: a call that never reported back must stop reading as
  // still running (spinner + shimmer + present-tense label), matching the
  // failure state the agent loop persists for interrupted calls.
  void settle()
  {
    if (settled_) return;
    settled_ = true;
    refreshHead();
    if (call_.status == QStringLiteral("running")) {
      signature_.clear();
      rebuildBody();
    }
  }

  void update(const ToolCall &call)
  {
    setProperty("toolCallId", call.id); // background bar openBackground target
    call_ = call;
    head_->setIcon(toolKindIcon(call.name));
    refreshHead();
    const QString signature = call.status + QLatin1Char('|') + QString::number(call.output.size())
        + QLatin1Char('|') + QString::number(QJsonDocument(call.input).toJson().size())
        + QLatin1Char('|') + call.extra.value(QStringLiteral("subagentSessionId")).toString()
        + QLatin1Char('|') + call.extra.value(QStringLiteral("subagentCurrentTool")).toString()
        + QLatin1Char('|') + call.extra.value(QStringLiteral("subagentStatus")).toString();
    if (signature == signature_) return;
    signature_ = signature;
    rebuildBody();
  }

private:
  QString displayStatus() const
  {
    return settled_ && call_.status == QStringLiteral("running") ? QStringLiteral("failed")
                                                                  : call_.status;
  }

  void refreshHead()
  {
    if (call_.name.isEmpty() && call_.id.isEmpty()) return;
    const bool failed = toolCallFailed(call_) || displayStatus() == QStringLiteral("failed");
    ToolCall labelCall = call_;
    if (active_ && !failed) labelCall.status = QStringLiteral("running");
    else if (settled_) labelCall.status = displayStatus();
    head_->setLabel(toolWorkLabel(labelCall));
    head_->setFailed(failed);
    head_->setShimmer(!settled_ && (active_ || call_.status == QStringLiteral("running")));
  }

  void rebuildBody()
  {
    QString text;
    const QJsonObject diff = call_.extra.value(QStringLiteral("diff")).toObject();
    const QString before = diff.value(QStringLiteral("before")).toString();
    const QString after = diff.value(QStringLiteral("after")).toString();
    if (!diff.isEmpty() && (!before.isEmpty() || !after.isEmpty())) {
      text = unifiedDiff(before, after, 1).mid(0, 50).join(QLatin1Char('\n'));
    } else if (!call_.output.isEmpty()) {
      text = toolBodyText(call_).left(8000);
    }
    const bool diffCase = !diff.isEmpty() && (!before.isEmpty() || !after.isEmpty());
    if (highlighter_) highlighter_->setDiffMode(diffCase);
    if (!diffCase && !lastBodyText_.isEmpty() && text.startsWith(lastBodyText_)
        && text.size() > lastBodyText_.size()) {
      const bool atBottom = body_->verticalScrollBar()->value()
          >= body_->verticalScrollBar()->maximum() - 1;
      QTextCursor cursor(body_->document());
      cursor.movePosition(QTextCursor::End);
      cursor.insertText(text.mid(lastBodyText_.size()));
      if (atBottom) body_->verticalScrollBar()->setValue(body_->verticalScrollBar()->maximum());
    } else {
      body_->setPlainText(text);
    }
    lastBodyText_ = text;
    // Terminal framing for shell tools: prompt line + inset panel.
    const QString promptText = commandPromptText(call_);
    const bool framed = !promptText.isEmpty();
    if (framed != terminalFramed_) {
      terminalFramed_ = framed;
      terminalPanel_->framed = framed;
      terminalLayout_->setContentsMargins(framed ? 14 : 0, framed ? 10 : 0,
                                          framed ? 12 : 0, framed ? 10 : 0);
      terminalPanel_->update();
    }
    terminalPanel_->failed = toolCallFailed(call_) || displayStatus() == QStringLiteral("failed");
    if (framed) {
      const Theme &t = theme();
      const bool termRunning = displayStatus() == QStringLiteral("running");
      const bool termFailed = toolCallFailed(call_);
      terminalPanel_->accent = termRunning ? t.primary : (termFailed ? t.danger : t.success);
      terminalPanel_->setRunning(termRunning && !settled_);
      if (termStatus_) {
        QString statusText = termRunning ? QStringLiteral("Running") : QStringLiteral("Done");
        QColor statusColor = termRunning ? t.primary : t.success;
        if (termFailed) {
          statusText = QStringLiteral("Failed");
          statusColor = t.danger;
        }
        bool hasExitCode = false;
        int code = 0;
        if (call_.extra.contains(QStringLiteral("exitCode"))) {
          code = call_.extra.value(QStringLiteral("exitCode")).toInt();
          hasExitCode = true;
        } else {
          static const QRegularExpression exitRe(QStringLiteral("(?:\\[exit\\s+|exit=)(\\d+)"));
          auto exitMatch = exitRe.globalMatch(call_.output);
          QRegularExpressionMatch lastExit;
          while (exitMatch.hasNext()) lastExit = exitMatch.next();
          if (lastExit.hasMatch()) {
            code = lastExit.captured(1).toInt();
            hasExitCode = true;
          }
        }
        if (!termRunning && hasExitCode) {
          statusText = QStringLiteral("Exit %1").arg(code);
          statusColor = code == 0 ? t.success : t.danger;
          terminalPanel_->accent = statusColor;
        }
        if (termStatus_->text() != statusText) {
          termStatus_->setText(statusText);
          QPalette statusPalette = termStatus_->palette();
          statusPalette.setColor(QPalette::WindowText, statusColor);
          termStatus_->setPalette(statusPalette);
        }
      }
      if (headerRow_) headerRow_->show();
      if (prompt_->text() != promptText) prompt_->setText(promptText);
      prompt_->setToolTip(promptText);
      prompt_->show();
      terminalPanel_->update();
    } else {
      terminalPanel_->setRunning(false);
      if (headerRow_) headerRow_->hide();
      prompt_->hide();
    }
    hasBody_ = !text.trimmed().isEmpty() || framed;
    head_->setChevronVisible(hasBody_);
    // The cap is a plain maximum; the *minimum* drives the laid-out
    // height (a QPlainTextEdit's sizeHint height is its line count, so
    // maximumHeight alone never grows the widget in layout).
    body_->setMaximumHeight(bodyCap());
    if (expanded_) {
      body_->setMinimumHeight(expandedHeight());
    }
  }

  int expandedHeight() const
  {
    int height = plainTextContentHeight(body_) + 12;
    if (terminalFramed_) {
      const int promptW = qMax(1, body_->viewport()->width() - 26);
      height += prompt_->heightForWidth(promptW) + 22 /* header row */ + 8 /* spacing */ + 20 /* panel padding */;
    }
    return qMin(height, bodyCap());
  }

protected:
  void resizeEvent(QResizeEvent *event) override
  {
    QWidget::resizeEvent(event);
    // Wrapped-line count depends on width; keep the expanded body sized
    // to its content after a window resize. Width guard keeps this from
    // fighting the expand animation (which resizes us vertically only).
    if (expanded_ && event->size().width() != lastWidth_) {
      body_->setMinimumHeight(expandedHeight());
    }
    lastWidth_ = event->size().width();
  }

  // Command output shows in full (the thread scrolls, not a nested box);
  // other bodies keep the 256px cap. Command text is already truncated
  // to 8000 chars upstream, so the uncapped height stays bounded.
  int bodyCap() const
  {
    return toolActionKind(call_.name) == ToolAction::Command ? 100000 : 256;
  }

  void toggle()
  {
    if (!hasBody_) return;
    holdThreadScroll(this);
    expanded_ = !expanded_;
    head_->setExpanded(expanded_);
    if (expanded_) body_->setVisible(true);
    body_->setMaximumHeight(bodyCap());
    auto *animation = new QPropertyAnimation(body_, "minimumHeight", this);
    animation->setDuration(uiAnimationsEnabled() ? 260 : 0);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    const int target = expanded_ ? expandedHeight() : 0;
    animation->setStartValue(body_->minimumHeight());
    animation->setEndValue(target);
    connect(animation, &QPropertyAnimation::finished, this, [this] {
      if (!expanded_) body_->setVisible(false);
    });
    animation->start(QAbstractAnimation::DeleteWhenStopped);
  }

  ToolCall call_;
  QString lastBodyText_;
  WorkLogHeadWidget *head_ = nullptr;
  QPlainTextEdit *body_ = nullptr;
  QWidget *bodyHost_ = nullptr;
  TerminalBodyHost *terminalPanel_ = nullptr;
  QVBoxLayout *terminalLayout_ = nullptr;
  QLabel *prompt_ = nullptr;
  QWidget *headerRow_ = nullptr;
  QLabel *termStatus_ = nullptr;
  bool terminalFramed_ = false;
  DiffHighlighter *highlighter_ = nullptr;
  QString signature_;
  bool expanded_ = false;
  bool hasBody_ = false;
  bool active_ = false;
  bool settled_ = false;
  int lastWidth_ = -1;
};

namespace {
// ZCode `animated-gradient-text` label for ThinkingPanel's "Working for" header.
class GradientTitleLabel : public QLabel {
public:
  explicit GradientTitleLabel(const QString &text, QWidget *parent = nullptr) : QLabel(text, parent)
  {
    timer_.setInterval(16);
    connect(&timer_, &QTimer::timeout, this, [this] { update(); });
  }

  void setAnimating(bool on)
  {
    if (animating_ == on) return;
    animating_ = on;
    if (on && isVisible() && uiAnimationsEnabled()) timer_.start();
    else timer_.stop();
    update();
  }

protected:
  void showEvent(QShowEvent *event) override
  {
    QLabel::showEvent(event);
    if (animating_ && uiAnimationsEnabled()) timer_.start();
  }

  void hideEvent(QHideEvent *event) override
  {
    timer_.stop();
    QLabel::hideEvent(event);
  }

  void paintEvent(QPaintEvent *event) override
  {
    if (!animating_ || !uiAnimationsEnabled()) {
      QLabel::paintEvent(event);
      return;
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.setFont(font());
    const QRectF r = rect();
    painter.setPen(t.textSecondary);
    painter.drawText(r, alignment() | Qt::AlignVCenter, text());

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qreal phase = std::fmod(now / 4000.0, 1.0);
    const qreal sweep = phase < 0.5 ? (phase / 0.5) : 1.0;
    const qreal textW = qMax<qreal>(80.0, QFontMetricsF(font()).horizontalAdvance(text()));
    const qreal gradW = textW * 2.4;
    const qreal startX = r.left() - gradW * 0.6 + (textW + gradW * 0.8) * sweep;
    QLinearGradient grad(startX, 0, startX + gradW * 0.55, 0);
    grad.setColorAt(0.0, t.alpha(t.textPrimary, 0.0));
    grad.setColorAt(0.32, t.alpha(t.textPrimary, 0.22));
    grad.setColorAt(0.50, t.alpha(t.textPrimary, 0.98));
    grad.setColorAt(0.68, t.alpha(t.textPrimary, 0.22));
    grad.setColorAt(1.0, t.alpha(t.textPrimary, 0.0));
    painter.setClipRect(r);
    painter.setPen(QPen(QBrush(grad), 1));
    painter.drawText(r, alignment() | Qt::AlignVCenter, text());
  }

private:
  QTimer timer_;
  bool animating_ = false;
};
} // namespace

// -------------------------------------------------------------- ThinkingPanel
ThinkingPanel::ThinkingPanel(QWidget *parent) : QWidget(parent)
{
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  repaintOnThemeChange(this);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 2, 0, 2);
  layout->setSpacing(4);

  // Flat ZCode-style header: morphing logo orb + gradient-flow title + timer,
  // sitting directly on the chat canvas with no card background or border.
  auto *header = new QHBoxLayout;
  header->setContentsMargins(0, 0, 0, 4);
  header->setSpacing(8);
  orb_ = new Orb(this);
  title_ = new GradientTitleLabel(QStringLiteral("Thinking"), this);
  title_->setFont(uiFont(13, QFont::DemiBold));
  QPalette titlePalette;
  titlePalette.setColor(QPalette::WindowText, theme().textSecondary);
  title_->setPalette(titlePalette);
  time_ = new QLabel(QStringLiteral("0s"), this);
  time_->setFont(uiFont(12));
  QPalette timePalette;
  timePalette.setColor(QPalette::WindowText, theme().textMuted);
  time_->setPalette(timePalette);
  header->addWidget(orb_);
  header->addWidget(title_);
  header->addWidget(time_);
  header->addStretch(1);
  layout->addLayout(header);

  // T3 ThinkingTimelineRow: while the turn runs but no step has arrived
  // yet, a brain row shines under the header instead of a bare timer (a
  // slow first token must not look like a dead hang).
  waitingRow_ = new WorkLogHeadWidget(this);
  static_cast<WorkLogHeadWidget *>(waitingRow_)->setIcon(QStringLiteral("brain"));
  static_cast<WorkLogHeadWidget *>(waitingRow_)->setLabel(QStringLiteral("Thinking"));
  waitingRow_->hide();
  layout->addWidget(waitingRow_);

  stepsHost_ = new QWidget(this);
  stepsLayout_ = new QVBoxLayout(stepsHost_);
  stepsLayout_->setContentsMargins(0, 0, 0, 0);
  stepsLayout_->setSpacing(3);
  stepsLayout_->addStretch(1);
  layout->addWidget(stepsHost_);

  timer_ = new QTimer(this);
  timer_->setInterval(1000);
  connect(timer_, &QTimer::timeout, this, &ThinkingPanel::tick);

  setRunning(true);
}

void ThinkingPanel::paintEvent(QPaintEvent *)
{
  // Intentionally transparent — matches ZCode's flat inline thinking/working
  // rows sitting directly on the conversation background with no card box.
}

QSize ThinkingPanel::sizeHint() const
{
  return QWidget::sizeHint();
}

void ThinkingPanel::setRunning(bool running)
{
  running_ = running;
  // Rows keep the expansion the reader chose; only their Thinking/Thought
  // labels and shimmer follow the panel state.
  for (auto it = reasoningNodes_.begin(); it != reasoningNodes_.end(); ++it) {
    it.value()->setRunning(running);
  }
  // A turn ends with calls still marked running (abort, crash, quota) -
  // settle them so no row keeps its spinner above a finished turn.
  if (!running) {
    for (auto it = toolNodes_.begin(); it != toolNodes_.end(); ++it) it.value()->settle();
  }
  title_->setText(running ? QStringLiteral("Working for") : QStringLiteral("Thinking"));
  if (auto *gt = static_cast<GradientTitleLabel *>(title_)) gt->setAnimating(running);
  if (waitingRow_) {
    static_cast<WorkLogHeadWidget *>(waitingRow_)->setShimmer(running);
    waitingRow_->setVisible(running && !hasSteps_);
  }
  orb_->setRunning(running);
  if (!timer_) return;
  if (running) {
    if (startedMs_ <= 0) startedMs_ = QDateTime::currentMSecsSinceEpoch() - elapsed_;
    timer_->start();
  } else {
    timer_->stop();
  }
}

void ThinkingPanel::tick()
{
  if (!running_) return;
  if (startedMs_ <= 0) startedMs_ = QDateTime::currentMSecsSinceEpoch() - elapsed_;
  setElapsed(qMax<qint64>(0, QDateTime::currentMSecsSinceEpoch() - startedMs_));
}

void ThinkingPanel::setElapsed(qint64 milliseconds)
{
  elapsed_ = milliseconds;
  time_->setText(milliseconds < 60000
      ? QStringLiteral("%1s").arg(milliseconds / 1000)
      : QStringLiteral("%1m %2s").arg(milliseconds / 60000).arg((milliseconds / 1000) % 60));
}

void ThinkingPanel::reconcile(const QVector<ThinkingPart> &parts, const QVector<ToolCall> &tools)
{
  QHash<QString, ToolCall> toolMap;
  for (const ToolCall &tool : tools) toolMap.insert(tool.id, tool);

  // thread.js thinkingSteps keys: reason:N / note:N / retry:N counters in
  // stream order, tool:<id> for calls.
  QStringList nextOrder;
  int reasoningIndex = 0;
  int noteIndex = 0;
  int retryIndex = 0;
  for (int i = 0; i < parts.size(); ++i) {
    const ThinkingPart &part = parts[i];
    if (part.kind == ThinkingPart::Reasoning) {
      const QString key = QStringLiteral("reason:") + QString::number(reasoningIndex++);
      auto node = reasoningNodes_.find(key);
      if (node == reasoningNodes_.end()) {
        auto *step = new ReasoningStep(stepsHost_);
        fadeIn(step, 260);
        reasoningNodes_.insert(key, step);
        stepsLayout_->insertWidget(stepsLayout_->count() - 1, step);
        node = reasoningNodes_.find(key);
      }
      node.value()->setText(part.text);
      node.value()->setRunning(running_);
      // The in-progress thought streams expanded (following live output)
      // until the reader folds it; finished thoughts show their preview.
      node.value()->setStreaming(running_ && i == parts.size() - 1);
      nextOrder << key;
    } else if (part.kind == ThinkingPart::Note) {
      const QString key = QStringLiteral("note:") + QString::number(noteIndex++);
      auto node = noteNodes_.find(key);
      if (node == noteNodes_.end()) {
        auto *step = new NoteStep(stepsHost_);
        fadeIn(step, 260);
        noteNodes_.insert(key, step);
        stepsLayout_->insertWidget(stepsLayout_->count() - 1, step);
        node = noteNodes_.find(key);
      }
      node.value()->setText(part.text);
      nextOrder << key;
    } else if (part.kind == ThinkingPart::Retry) {
      const QString key = QStringLiteral("retry:") + QString::number(retryIndex++);
      auto node = retryNodes_.find(key);
      if (node == retryNodes_.end()) {
        auto *step = new RetryStep(stepsHost_);
        fadeIn(step, 260);
        retryNodes_.insert(key, step);
        stepsLayout_->insertWidget(stepsLayout_->count() - 1, step);
        node = retryNodes_.find(key);
      }
      node.value()->setRetry(part.attempt, part.message, part.delayMs);
      nextOrder << key;
    } else {
      const QString key = QStringLiteral("tool:") + part.toolId;
      auto node = toolNodes_.find(key);
      if (node == toolNodes_.end()) {
        auto *step = new ToolStep(stepsHost_);
        step->onOpenSubagent = [this](const QString &childId) {
          if (onOpenSubagent) onOpenSubagent(childId);
        };
        fadeIn(step, 260);
        toolNodes_.insert(key, step);
        stepsLayout_->insertWidget(stepsLayout_->count() - 1, step);
        node = toolNodes_.find(key);
      }
      const auto tool = toolMap.constFind(part.toolId);
      if (tool != toolMap.constEnd()) node.value()->update(tool.value());
      nextOrder << key;
    }
  }

  // T3 live structure (MessagesTimeline work-live / work-toggle rows):
  // the latest step is the live row; every completed step before it folds
  // behind one summary toggle, collapsed by default. The head must refresh
  // even when the order is unchanged (a call finishing changes tense,
  // failure state and which step is the tail without moving any row).
  const auto nodeFor = [this](const QString &key) -> QWidget * {
    if (key.startsWith(QStringLiteral("reason:"))) return reasoningNodes_.value(key);
    if (key.startsWith(QStringLiteral("note:"))) return noteNodes_.value(key);
    if (key.startsWith(QStringLiteral("retry:"))) return retryNodes_.value(key);
    return toolNodes_.value(key);
  };
  const QString tailKey = nextOrder.isEmpty() ? QString() : nextOrder.last();
  const QStringList completedKeys = nextOrder.mid(0, qMax(0, nextOrder.size() - 1));
  {
    QVector<ToolCall> completedTools;
    int completedReasoning = 0;
    for (const QString &key : completedKeys) {
      if (key.startsWith(QStringLiteral("reason:"))) {
        ++completedReasoning;
      } else if (key.startsWith(QStringLiteral("tool:"))) {
        const auto tool = toolMap.constFind(key.mid(5));
        if (tool != toolMap.constEnd()) completedTools.append(tool.value());
      }
    }
    if (!completedKeys.isEmpty() && !toolsHead_) {
      auto *head = new WorkLogHeadWidget(stepsHost_);
      head->setChevronVisible(true);
      head->onClick = [this] {
        holdThreadScroll(this);
        setToolsOpen(!toolsOpen_);
      };
      toolsHead_ = head;
    }
    if (toolsHead_) {
      bool hasFailure = false;
      QString summary;
      QString icon;
      if (!completedTools.isEmpty()) {
        summary = toolGroupSummary(completedTools, &hasFailure);
        icon = toolGroupSummaryIcon(completedTools);
      } else {
        summary = completedReasoning == 1
            ? QStringLiteral("Thought")
            : QStringLiteral("Thought (\u00D7%1)").arg(completedReasoning);
        icon = QStringLiteral("brain");
      }
      auto *head = static_cast<WorkLogHeadWidget *>(toolsHead_);
      head->setIcon(icon);
      head->setLabel(summary);
      head->setFailed(hasFailure);
      head->setExpanded(toolsOpen_);
      toolsHead_->setVisible(!completedKeys.isEmpty());
    }
    for (const QString &key : nextOrder) {
      QWidget *node = nodeFor(key);
      if (!node) continue;
      const bool isTail = key == tailKey;
      node->setVisible(isTail || toolsOpen_);
      if (key.startsWith(QStringLiteral("tool:"))) {
        if (auto *step = toolNodes_.value(key)) step->setActive(isTail && running_);
      }
    }
  }

  if (nextOrder == order_) return;
  // Detach everything, drop stale nodes, re-add in the new order.
  QSet<QString> wanted;
  for (const QString &key : nextOrder) wanted.insert(key);
  for (auto it = reasoningNodes_.begin(); it != reasoningNodes_.end();) {
    if (!wanted.contains(it.key())) { it.value()->deleteLater(); it = reasoningNodes_.erase(it); }
    else ++it;
  }
  for (auto it = noteNodes_.begin(); it != noteNodes_.end();) {
    if (!wanted.contains(it.key())) { it.value()->deleteLater(); it = noteNodes_.erase(it); }
    else ++it;
  }
  for (auto it = retryNodes_.begin(); it != retryNodes_.end();) {
    if (!wanted.contains(it.key())) { it.value()->deleteLater(); it = retryNodes_.erase(it); }
    else ++it;
  }
  for (auto it = toolNodes_.begin(); it != toolNodes_.end();) {
    if (!wanted.contains(it.key())) { it.value()->deleteLater(); it = toolNodes_.erase(it); }
    else ++it;
  }
  // Layout order: summary head, completed steps, then the live tail row.
  // Move only misplaced widgets (detach-all + re-add thrashed the layout on
  // every new step, making the whole tool list flicker and jump).
  {
    QVector<QWidget *> desired;
    if (!completedKeys.isEmpty() && toolsHead_) desired.append(toolsHead_);
    for (const QString &key : completedKeys) {
      if (QWidget *node = nodeFor(key)) desired.append(node);
    }
    if (!tailKey.isEmpty()) {
      if (QWidget *node = nodeFor(tailKey)) desired.append(node);
    }
    for (int i = 0; i < desired.size(); ++i) {
      QWidget *widget = desired[i];
      const int current = stepsLayout_->indexOf(widget);
      if (current == i) continue;
      if (current >= 0) {
        QLayoutItem *item = stepsLayout_->takeAt(current);
        delete item;
      }
      stepsLayout_->insertWidget(i, widget);
    }
  }
  order_ = nextOrder;
}

void ThinkingPanel::setToolsOpen(bool open)
{
  toolsOpen_ = open;
  if (toolsHead_) static_cast<WorkLogHeadWidget *>(toolsHead_)->setExpanded(open);
  const QString tailKey = order_.isEmpty() ? QString() : order_.last();
  const auto nodeFor = [this](const QString &key) -> QWidget * {
    if (key.startsWith(QStringLiteral("reason:"))) return reasoningNodes_.value(key);
    if (key.startsWith(QStringLiteral("note:"))) return noteNodes_.value(key);
    if (key.startsWith(QStringLiteral("retry:"))) return retryNodes_.value(key);
    return toolNodes_.value(key);
  };
  for (const QString &key : order_) {
    if (QWidget *node = nodeFor(key)) node->setVisible(open || key == tailKey);
  }
}

void ThinkingPanel::setSteps(const QVector<ThinkingPart> &parts, const QVector<ToolCall> &tools)
{
  reconcile(parts, tools);
  hasSteps_ = !parts.isEmpty();
  if (waitingRow_) waitingRow_->setVisible(running_ && !hasSteps_);
  setVisible(!parts.isEmpty() || running_);
  if (!parts.isEmpty()) {
    int runningSubagents = 0;
    for (const ToolCall &tool : tools) {
      if (tool.status == QStringLiteral("running") && toolActionKind(tool.name) == ToolAction::Subagent) {
        ++runningSubagents;
      }
    }
    if (running_ && runningSubagents > 0) {
      title_->setText(runningSubagents == 1
                          ? QStringLiteral("Waiting on a subagent ·")
                          : QStringLiteral("Waiting on %1 subagents ·").arg(runningSubagents));
    } else {
      title_->setText(running_ ? QStringLiteral("Working for") : QStringLiteral("Thinking"));
    }
  }
}

void ThinkingPanel::updateTool(const ToolCall &tool)
{
  if (auto *node = toolNodes_.value(QStringLiteral("tool:") + tool.id)) node->update(tool);
}

} // namespace lazycoder
