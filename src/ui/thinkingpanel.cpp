#include "ui/thinkingpanel.h"

#include "agent/tools.h"
#include "core/diff.h"
#include "ui/filepreview.h"
#include "ui/fileviewer.h"
#include "ui/glass_surfaces.h"
#include "ui/icons.h"
#include "ui/logoorb.h"
#include "ui/markdown.h"
#include "ui/motion.h"
#include "ui/shimmer.h"
#include "ui/terminalbuffer.h"
#include "ui/threadview.h"
#include "ui/widgets.h"

#include <QAbstractTextDocumentLayout>
#include <QClipboard>
#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QJsonDocument>
#include <QLabel>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPixmap>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScrollBar>
#include <QSet>
#include <QShowEvent>
#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QTimer>

#include <algorithm>
#include <cmath>

namespace lazycoder {

namespace {

QString &timelineDetailStorage()
{
  static QString mode = QStringLiteral("detailed");
  return mode;
}

void holdThreadScroll(QWidget *from)
{
  for (QWidget *ancestor = from->parentWidget(); ancestor; ancestor = ancestor->parentWidget()) {
    if (auto *threadView = qobject_cast<ThreadView *>(ancestor)) {
      threadView->holdScrollPosition();
      return;
    }
  }
}

QString collapsedWhitespace(const QString &value)
{
  return QString(value).replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" ")).trimmed();
}

QString firstPresent(const QJsonObject &input, const std::initializer_list<const char *> &keys)
{
  for (const char *key : keys) {
    const QString value = input.value(QLatin1String(key)).toString();
    if (!value.trimmed().isEmpty()) return collapsedWhitespace(value);
  }
  return {};
}

QString localeString(const char *text) { return QString::fromLatin1(text); }

const QSet<QString> &readToolNames()
{
  static const QSet<QString> names{QStringLiteral("read_file"), QStringLiteral("read"),
                                    QStringLiteral("list_files"), QStringLiteral("list_directory"),
                                    QStringLiteral("list"), QStringLiteral("ls")};
  return names;
}

const QSet<QString> &editToolNames()
{
  static const QSet<QString> names{QStringLiteral("write_file"), QStringLiteral("write"),
                                    QStringLiteral("write_to_file"), QStringLiteral("edit_file"),
                                    QStringLiteral("edit"), QStringLiteral("multiedit"),
                                    QStringLiteral("patch"), QStringLiteral("apply_patch"),
                                    QStringLiteral("replace_file_content"),
                                    QStringLiteral("multi_replace_file_content")};
  return names;
}

const QSet<QString> &shellToolNames()
{
  static const QSet<QString> names{QStringLiteral("run_command"), QStringLiteral("shell"),
                                    QStringLiteral("bash")};
  return names;
}

bool isReadFileTool(const QString &name)
{
  return name == QStringLiteral("read_file") || name == QStringLiteral("read");
}

bool isSearchTool(const QString &name)
{
  return name == QStringLiteral("grep") || name == QStringLiteral("search_files")
      || name == QStringLiteral("glob_files") || name == QStringLiteral("glob")
      || name == QStringLiteral("web_search") || name == QStringLiteral("websearch")
      || name == QStringLiteral("webfetch") || name == QStringLiteral("web_fetch");
}

bool isEditToolName(const QString &name) { return editToolNames().contains(name); }
bool isShellToolName(const QString &name) { return shellToolNames().contains(name); }

bool isGroupableDetailed(const QString &name)
{
  if (isShellToolName(name) || isEditToolName(name)) return false;
  return readToolNames().contains(name) || isSearchTool(name);
}

bool isToolRunning(const ToolCall &call)
{
  return call.status == QStringLiteral("running");
}

bool isTimedOut(const ToolCall &call)
{
  return call.extra.value(QStringLiteral("timedOut")).toBool(false)
      || call.output.contains(QStringLiteral("Command timed out after"))
      || call.output.contains(QStringLiteral("timed out after"));
}

int exitCodeOf(const ToolCall &call, bool *hasCode)
{
  if (call.extra.contains(QStringLiteral("exitCode"))) {
    const QJsonValue value = call.extra.value(QStringLiteral("exitCode"));
    if (value.isDouble()) {
      if (hasCode) *hasCode = true;
      return value.toInt();
    }
  }
  static const QRegularExpression exitRe(QStringLiteral("\\[exit\\s+([^\\]]+)\\]"));
  auto exitMatch = exitRe.globalMatch(call.output);
  QRegularExpressionMatch last;
  while (exitMatch.hasNext()) last = exitMatch.next();
  if (last.hasMatch()) {
    bool ok = false;
    const int code = last.captured(1).trimmed().toInt(&ok);
    if (ok) {
      if (hasCode) *hasCode = true;
      return code;
    }
    if (hasCode) *hasCode = true;
    return -1;
  }
  if (hasCode) *hasCode = false;
  return 0;
}

QString formatDurationShort(qint64 milliseconds)
{
  const qint64 total = (qMax<qint64>(0, milliseconds) + 500) / 1000;
  if (total >= 60) {
    const qint64 minutes = total / 60;
    const qint64 seconds = total % 60;
    return QStringLiteral("%1m %2s").arg(minutes).arg(seconds);
  }
  return QStringLiteral("%1s").arg(total);
}

QString plural(int count, const QString &one, const QString &many)
{
  return QStringLiteral("%1 %2").arg(count).arg(count == 1 ? one : many);
}

QString stripExitTrailer(const QString &output)
{
  QString text = output;
  static const QRegularExpression re(QStringLiteral("\\n?\\[exit\\s+[^\\]]*\\]\\s*$"));
  text.remove(re);
  return text;
}

QString shellCommandDisplay(const ToolCall &call)
{
  const QString command = call.input.value(QStringLiteral("command")).toString().trimmed();
  if (command.isEmpty()) return {};
  QString cwd = call.input.value(QStringLiteral("workdir")).toString().trimmed();
  if (cwd.isEmpty()) cwd = call.input.value(QStringLiteral("cwd")).toString().trimmed();
  QString text;
  if (!cwd.isEmpty()) text = QStringLiteral("$ cd ") + cwd + QLatin1Char('\n');
  text += QStringLiteral("$ ") + command;
  return text;
}

QString toolBodyText(const ToolCall &call, bool *diffOut)
{
  if (diffOut) *diffOut = false;
  QString path = call.input.value(QStringLiteral("path")).toString();
  if (path.isEmpty()) path = call.input.value(QStringLiteral("filePath")).toString();
  if (path.isEmpty()) path = call.input.value(QStringLiteral("file_path")).toString();
  const QJsonObject diff = call.extra.value(QStringLiteral("diff")).toObject();
  const QString before = diff.value(QStringLiteral("before")).toString();
  const QString after = diff.value(QStringLiteral("after")).toString();
  if (!diff.isEmpty() && (!before.isEmpty() || !after.isEmpty())) {
    QStringList lines = unifiedDiff(before, after, 2);
    if (lines.size() > 400) lines = lines.mid(0, 400) + QStringList{QStringLiteral("…")};
    if (diffOut) *diffOut = true;
    return lines.join(QLatin1Char('\n'));
  }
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
      if (diffOut) *diffOut = true;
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
      if (diffOut) *diffOut = true;
      return lines.join(QLatin1Char('\n'));
    }
  }
  if (call.name == QStringLiteral("AskUserQuestion") || call.name == QStringLiteral("question")) {
    return formatUserQuestions(call.input, call.output);
  }
  if (!call.output.isEmpty()) return call.output;
  if (!call.input.isEmpty()) return QString::fromUtf8(QJsonDocument(call.input).toJson(QJsonDocument::Indented));
  return {};
}

QPair<int, int> editStatsForCall(const ToolCall &call)
{
  const QJsonObject diff = call.extra.value(QStringLiteral("diff")).toObject();
  const QString before = diff.value(QStringLiteral("before")).toString();
  const QString after = diff.value(QStringLiteral("after")).toString();
  if (!diff.isEmpty() && (!before.isEmpty() || !after.isEmpty())) return diffStats(before, after);
  const QString oldText = call.input.value(QStringLiteral("old_string")).toString(
      call.input.value(QStringLiteral("oldString")).toString(
          call.input.value(QStringLiteral("oldText")).toString()));
  const QString newText = call.input.value(QStringLiteral("new_string")).toString(
      call.input.value(QStringLiteral("newString")).toString(
          call.input.value(QStringLiteral("newText")).toString()));
  if (!oldText.isEmpty() || !newText.isEmpty()) {
    const int add = newText.isEmpty() ? 0 : int(newText.count(QLatin1Char('\n'))) + 1;
    const int del = oldText.isEmpty() ? 0 : int(oldText.count(QLatin1Char('\n'))) + 1;
    return {add, del};
  }
  return {0, 0};
}

QString diffPathOfCall(const ToolCall &call)
{
  return firstPresent(call.input, {"path", "filePath", "file_path", "file"});
}

int matchCountOf(const ToolCall &call)
{
  if (call.output.isEmpty() || isToolRunning(call)) return -1;
  if (call.output.startsWith(QStringLiteral("No matches"))) return 0;
  int count = 0;
  const QStringList lines = call.output.split(QLatin1Char('\n'));
  for (const QString &line : lines) {
    if (line.trimmed().isEmpty()) continue;
    if (line.startsWith(QStringLiteral("…[")) || line.startsWith(QStringLiteral("[diagnostics"))) continue;
    if (line.contains(QStringLiteral("chars. Full output saved"))) continue;
    ++count;
  }
  return count;
}

QString toolSubtitleFor(const ToolCall &call)
{
  if (isShellToolName(call.name)) {
    return collapsedWhitespace(call.input.value(QStringLiteral("command")).toString());
  }
  if (isReadFileTool(call.name)) {
    return diffPathOfCall(call);
  }
  if (call.name == QStringLiteral("write_file") || call.name == QStringLiteral("write")
      || call.name == QStringLiteral("write_to_file")) {
    return diffPathOfCall(call);
  }
  if (call.name == QStringLiteral("patch") || call.name == QStringLiteral("apply_patch")) {
    return diffPathOfCall(call);
  }
  if (isEditToolName(call.name)) {
    const QString path = diffPathOfCall(call);
    const QPair<int, int> stats = editStatsForCall(call);
    if (path.isEmpty()) return QStringLiteral("+%1 -%2").arg(stats.first).arg(stats.second);
    return QStringLiteral("%1, +%2 -%3").arg(path).arg(stats.first).arg(stats.second);
  }
  if (call.name == QStringLiteral("list_files") || call.name == QStringLiteral("list_directory")
      || call.name == QStringLiteral("list") || call.name == QStringLiteral("ls")) {
    const QString path = diffPathOfCall(call);
    return path.isEmpty() ? QStringLiteral(".") : path;
  }
  if (call.name == QStringLiteral("glob_files") || call.name == QStringLiteral("glob")) {
    return firstPresent(call.input, {"pattern"});
  }
  if (call.name == QStringLiteral("grep") || call.name == QStringLiteral("search_files")) {
    const QString pattern = firstPresent(call.input, {"pattern", "query"});
    const int count = matchCountOf(call);
    if (count < 0) return pattern;
    return pattern + QStringLiteral(" · ") + plural(count, QStringLiteral("match"), QStringLiteral("matches"));
  }
  if (call.name == QStringLiteral("webfetch") || call.name == QStringLiteral("web_fetch")) {
    return firstPresent(call.input, {"url"});
  }
  if (call.name == QStringLiteral("web_search") || call.name == QStringLiteral("websearch")) {
    return firstPresent(call.input, {"query"});
  }
  QString arg = toolArgumentText(call.input);
  if (!arg.isEmpty()) return arg;
  const QString path = diffPathOfCall(call);
  return path;
}

} // namespace

void setTimelineDetailMode(const QString &mode)
{
  timelineDetailStorage() = mode == QStringLiteral("compact") ? QStringLiteral("compact")
                                                               : QStringLiteral("detailed");
}

QString timelineDetailMode()
{
  return timelineDetailStorage();
}

bool toolCallFailed(const ToolCall &call)
{
  if (call.status == QStringLiteral("running")) return false;
  if (call.status == QStringLiteral("failed")) return true;
  if (call.status == QStringLiteral("done")) return false;
  static const QRegularExpression failedText(QStringLiteral("\"error\"|Error:|failed"),
                                             QRegularExpression::CaseInsensitiveOption);
  return failedText.match(call.output).hasMatch();
}

QString toolArgumentText(const QJsonObject &input)
{
  for (const char *key : {"url", "query", "path", "filePath", "file_path", "file", "command",
                          "pattern", "label", "description", "role", "objective", "tabId", "title"}) {
    const QString value = input.value(QLatin1String(key)).toString();
    if (!value.isEmpty()) return collapsedWhitespace(value).left(200);
  }
  return {};
}

QString toolTargetPath(const ToolCall &call)
{
  if (!readToolNames().contains(call.name) && !isEditToolName(call.name)) return {};
  return diffPathOfCall(call);
}

QString screenshotPathForCall(const ToolCall &call)
{
  const QString fromExtra = call.extra.value(QStringLiteral("screenshotPath")).toString();
  if (!fromExtra.isEmpty()) return fromExtra;
  const QString trimmed = call.output.trimmed();
  if (!trimmed.startsWith(QLatin1Char('{'))) return {};
  // ACP tool results may append non-JSON content blocks (for example the
  // screenshot image rendered as "[ACP image (image/png)]") after the text
  // JSON. Try the whole string first, then the JSON object through its final
  // closing brace so the thumbnail still finds screenshotPath.
  QJsonDocument doc = QJsonDocument::fromJson(trimmed.toUtf8());
  if (!doc.isObject()) {
    const int end = trimmed.lastIndexOf(QLatin1Char('}'));
    if (end > 0) doc = QJsonDocument::fromJson(trimmed.left(end + 1).toUtf8());
  }
  if (!doc.isObject()) return {};
  return doc.object().value(QStringLiteral("screenshotPath")).toString();
}

QString toolRowTitle(const QString &name)
{
  if (isShellToolName(name)) return QStringLiteral("Shell");
  if (name == QStringLiteral("preview_open")) return QStringLiteral("Browser open");
  if (name == QStringLiteral("preview_list")) return QStringLiteral("Browser tabs");
  if (name == QStringLiteral("preview_navigate")) return QStringLiteral("Browser navigate");
  if (name == QStringLiteral("preview_snapshot")) return QStringLiteral("Browser snapshot");
  if (name == QStringLiteral("preview_act")) return QStringLiteral("Browser action");
  if (name == QStringLiteral("preview_evaluate")) return QStringLiteral("Browser script");
  if (name == QStringLiteral("preview_screenshot")) return QStringLiteral("Browser screenshot");
  if (name == QStringLiteral("preview_console")) return QStringLiteral("Browser console");
  if (name == QStringLiteral("preview_network")) return QStringLiteral("Browser network");
  if (name == QStringLiteral("preview_wait")) return QStringLiteral("Browser wait");
  if (name == QStringLiteral("preview_scroll")) return QStringLiteral("Browser scroll");
  if (name == QStringLiteral("preview_key")) return QStringLiteral("Browser key");
  if (name == QStringLiteral("preview_select")) return QStringLiteral("Browser select");
  if (name == QStringLiteral("preview_viewport")) return QStringLiteral("Browser viewport");
  if (name == QStringLiteral("preview_close")) return QStringLiteral("Browser close");
  if (name == QStringLiteral("app_launch")) return QStringLiteral("App launch");
  if (name == QStringLiteral("app_list")) return QStringLiteral("App sessions");
  if (name == QStringLiteral("app_screenshot")) return QStringLiteral("App screenshot");
  if (name == QStringLiteral("app_tree")) return QStringLiteral("App tree");
  if (name == QStringLiteral("app_click")) return QStringLiteral("App click");
  if (name == QStringLiteral("app_type")) return QStringLiteral("App type");
  if (name == QStringLiteral("app_key")) return QStringLiteral("App key");
  if (name == QStringLiteral("app_scroll")) return QStringLiteral("App scroll");
  if (name == QStringLiteral("app_wait")) return QStringLiteral("App wait");
  if (name == QStringLiteral("app_logs")) return QStringLiteral("App logs");
  if (name == QStringLiteral("app_close")) return QStringLiteral("App close");
  if (name == QStringLiteral("read_file") || name == QStringLiteral("read")) return QStringLiteral("Read");
  if (name == QStringLiteral("list_files") || name == QStringLiteral("list_directory")
      || name == QStringLiteral("list") || name == QStringLiteral("ls")) return QStringLiteral("List");
  if (name == QStringLiteral("glob_files") || name == QStringLiteral("glob")) return QStringLiteral("Glob");
  if (name == QStringLiteral("grep") || name == QStringLiteral("search_files")) return QStringLiteral("Grep");
  if (name == QStringLiteral("edit_file") || name == QStringLiteral("edit")
      || name == QStringLiteral("replace_file_content")
      || name == QStringLiteral("multi_replace_file_content")) return QStringLiteral("Edit");
  if (name == QStringLiteral("write_file") || name == QStringLiteral("write")
      || name == QStringLiteral("write_to_file")) return QStringLiteral("Write");
  if (name == QStringLiteral("patch") || name == QStringLiteral("apply_patch")) return QStringLiteral("Patch");
  if (name == QStringLiteral("task")) return QStringLiteral("Task");
  if (name == QStringLiteral("webfetch") || name == QStringLiteral("web_fetch")) return QStringLiteral("Webfetch");
  if (name == QStringLiteral("web_search") || name == QStringLiteral("websearch")) return QStringLiteral("Web Search");
  return name.isEmpty() ? QStringLiteral("Tool") : name;
}

QString toolRowSubtitle(const ToolCall &call)
{
  return toolSubtitleFor(call);
}

QString toolRowTag(const ToolCall &call, bool turnEnded, bool *danger)
{
  if (danger) *danger = false;
  if (call.status == QStringLiteral("running") && turnEnded) {
    return QStringLiteral("Stopped");
  }
  if (call.status == QStringLiteral("stopped") || call.output.trimmed() == QStringLiteral("Cancelled")) {
    if (!isTimedOut(call)) return QStringLiteral("Stopped");
  }
  if (isTimedOut(call)) {
    if (danger) *danger = true;
    return QStringLiteral("Timed out");
  }
  bool hasCode = false;
  const int code = exitCodeOf(call, &hasCode);
  if (hasCode && code != 0) {
    if (danger) *danger = true;
    return QStringLiteral("Exit %1").arg(code);
  }
  return {};
}

QString reasoningHeading(const QString &src)
{
  static const QRegularExpression re(QStringLiteral(
      "(?m)^[ \\t]*(?:#{1,6}[ \\t]+(.+?)[ \\t#]*|\\*\\*([^*\\n]+)\\*\\*)[ \\t]*\\r?$"));
  QString last;
  for (auto it = re.globalMatch(src); it.hasNext();) {
    const auto m = it.next();
    last = m.captured(1).isEmpty() ? m.captured(2) : m.captured(1);
  }
  return last.trimmed();
}

QString toolCardLabel(const QString &name)
{
  return toolRowTitle(name);
}

QString toolKindIcon(const QString &name)
{
  if (readToolNames().contains(name)) return QStringLiteral("eye");
  if (editToolNames().contains(name)) return QStringLiteral("edit");
  if (isShellToolName(name)) return QStringLiteral("terminal");
  if (isSearchTool(name)) return QStringLiteral("search");
  return QStringLiteral("wrench");
}

QString toolWorkLabel(const ToolCall &call)
{
  const QString title = toolRowTitle(call.name);
  const QString subtitle = toolRowSubtitle(call);
  return subtitle.isEmpty() ? title : title + QLatin1Char(' ') + subtitle;
}

QString thoughtPreviewLine(const QString &markdown)
{
  QString text = markdown.left(8192);
  static const QRegularExpression headingRe(QStringLiteral("^\\s*\\*\\*([^\\*\\r\\n]+)\\*\\*[ \\t]*(?:\\r?\\n|$)"));
  const QRegularExpressionMatch headingMatch = headingRe.match(text);
  const bool headingOnly = headingMatch.hasMatch();
  if (headingOnly) text = headingMatch.captured(1);
  text = text.replace(QRegularExpression(QStringLiteral("!?\\[([^\\]]*)\\]\\([^)]*\\)")), QStringLiteral("\\1"));
  text = text.replace(QRegularExpression(QStringLiteral("(?m)^[ \\t]*(?:#{1,6}|[-*+]|\\d+\\.)[ \\t]+")), QString());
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

QString toolGroupSummary(const QVector<ToolCall> &tools, bool *hasFailure)
{
  if (hasFailure) *hasFailure = false;
  if (tools.isEmpty()) return {};
  int reads = 0, searches = 0, edits = 0, shells = 0, others = 0;
  for (const ToolCall &call : tools) {
    if (hasFailure && toolCallFailed(call)) *hasFailure = true;
    if (readToolNames().contains(call.name)) ++reads;
    else if (isSearchTool(call.name)) ++searches;
    else if (isEditToolName(call.name)) ++edits;
    else if (isShellToolName(call.name)) ++shells;
    else ++others;
  }
  QStringList parts;
  if (reads) parts << plural(reads, QStringLiteral("read"), QStringLiteral("reads"));
  if (searches) parts << plural(searches, QStringLiteral("search"), QStringLiteral("searches"));
  if (edits) parts << plural(edits, QStringLiteral("edit"), QStringLiteral("edits"));
  if (shells) parts << plural(shells, QStringLiteral("shell"), QStringLiteral("shells"));
  if (others) parts << plural(others, QStringLiteral("tool"), QStringLiteral("tools"));
  return parts.join(QStringLiteral(" · "));
}

QString toolGroupSummaryIcon(const QVector<ToolCall> &tools)
{
  if (tools.isEmpty()) return QStringLiteral("wrench");
  return toolKindIcon(tools.first().name);
}

// ---------------------------------------------------------------- RowHead
// ---- helpers / row widgets

class RowHead : public QWidget {
public:
  explicit RowHead(QWidget *parent = nullptr)
      : QWidget(parent),
        hoverTransition_([this](qreal value) {
          hoverT_ = value;
          update();
        })
  {
    setFixedHeight(28);
    setAttribute(Qt::WA_Hover);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setProperty("hoverWash", true);
    repaintOnThemeChange(this);
    chevTimer_.setInterval(16);
    connect(&chevTimer_, &QTimer::timeout, this, [this] {
      const qreal t = chevElapsed_.elapsed() / qreal(motion::ChevronMs);
      const qreal clamped = qBound<qreal>(0.0, t, 1.0);
      chevAngle_ = chevFrom_ + (chevTo_ - chevFrom_) * motion::outCubic(clamped);
      if (clamped >= 1.0) {
        chevAngle_ = chevTo_;
        chevTimer_.stop();
      }
      update();
    });
    connect(&shimmerClock(), &ShimmerClock::tick, this, [this] {
      if (shimmer_) update();
    });
  }

  std::function<void()> onClick;
  std::function<void()> onDoubleClick;

  void setOpen(bool open)
  {
    if (open_ == open) return;
    open_ = open;
    animateChevronTo(open ? 90.0 : 0.0);
  }
  bool isOpen() const { return open_; }

  void setChevronVisible(bool visible)
  {
    if (chevronVisible_ == visible) return;
    chevronVisible_ = visible;
    update();
  }
  void setChevronHoverOnly(bool hoverOnly) { chevronHoverOnly_ = hoverOnly; update(); }

  void animateChevronTo(qreal target)
  {
    if (!uiAnimationsEnabled() || !isVisible()) {
      chevTimer_.stop();
      chevAngle_ = target;
      update();
      return;
    }
    chevFrom_ = chevAngle_;
    chevTo_ = target;
    chevElapsed_.restart();
    chevTimer_.start();
  }

  void setShimmer(bool shimmer)
  {
    if (shimmer_ == shimmer) return;
    shimmer_ = shimmer;
    shimmerClock().setActive(this, shimmer_ && isVisible());
    update();
  }
  bool isShimmering() const { return shimmer_; }

  int chevronReserve() const { return chevronVisible_ ? 20 : 0; }

protected:
  virtual void paintHead(QPainter &p) = 0;

  bool event(QEvent *e) override
  {
    if (e->type() == QEvent::HoverEnter || e->type() == QEvent::HoverMove) {
      if (!hovered_) hoverTransition_.setTarget(1.0, this);
      hovered_ = true;
      update();
    } else if (e->type() == QEvent::HoverLeave) {
      hovered_ = false;
      hoverTransition_.snap(0.0);
      update();
    }
    return QWidget::event(e);
  }

  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    if (hoverT_ > 0.001) {
      if (!backdrop::surface(this, p, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 6,
                             backdrop::Level::Control))
        p.fillRect(rect(), theme().alpha(theme().textPrimary, 0.05 * hoverT_));
    }
    paintHead(p);
    const bool showChevron = chevronVisible_ && (!chevronHoverOnly_ || open_ || hovered_ || underMouse());
    if (showChevron) {
      const QColor color = theme().textMuted;
      p.save();
      p.translate(width() - 10.0, height() / 2.0);
      p.rotate(chevAngle_);
      paintIcon(p, QStringLiteral("chevron-right"), QRectF(-6, -6, 12, 12), color, 1.9);
      p.restore();
    }
  }

  void setOpenAngleImmediate(bool open)
  {
    open_ = open;
    chevAngle_ = open ? 90.0 : 0.0;
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    if (event->button() == Qt::LeftButton) {
      if (onClick) onClick();
      event->accept();
      return;
    }
    QWidget::mousePressEvent(event);
  }

  void mouseDoubleClickEvent(QMouseEvent *event) override
  {
    if (event->button() == Qt::LeftButton && onDoubleClick) {
      onDoubleClick();
      event->accept();
      return;
    }
    QWidget::mouseDoubleClickEvent(event);
  }

  void enterEvent(QEnterEvent *event) override
  {
    QWidget::enterEvent(event);
    if (!hovered_) hoverTransition_.setTarget(1.0, this);
    hovered_ = true;
    update();
  }
  void leaveEvent(QEvent *event) override
  {
    QWidget::leaveEvent(event);
    hovered_ = false;
    hoverTransition_.snap(0.0);
    update();
  }
  void showEvent(QShowEvent *event) override
  {
    QWidget::showEvent(event);
    shimmerClock().setActive(this, shimmer_ && isVisible());
    update();
  }
  void hideEvent(QHideEvent *event) override
  {
    chevTimer_.stop();
    hoverTransition_.snap(0.0);
    hovered_ = false;
    shimmerClock().setActive(this, false);
    QWidget::hideEvent(event);
  }

  bool chevronVisible_ = false;
  bool chevronHoverOnly_ = false;
  bool hovered_ = false;
  qreal hoverT_ = 0.0;
  motion::HoverTransition hoverTransition_;
  bool open_ = false;
  bool shimmer_ = false;
  qreal chevAngle_ = 0.0;
  qreal chevFrom_ = 0.0;
  qreal chevTo_ = 0.0;
  QTimer chevTimer_;
  QElapsedTimer chevElapsed_;
};

// ---------------------------------------------------------------- CopyChip
class CopyChip : public QAbstractButton {
public:
  explicit CopyChip(const QString &text, QWidget *parent = nullptr)
      : QAbstractButton(parent), label_(text)
  {
    setText(text);
    setToolTip(text == QStringLiteral("Copy") ? QStringLiteral("Copy command") : text);
    setCursor(Qt::PointingHandCursor);
    setFixedHeight(20);
    setAttribute(Qt::WA_Hover);
    repaintOnThemeChange(this);
    revertTimer_.setSingleShot(true);
    revertTimer_.setInterval(1500);
    connect(&revertTimer_, &QTimer::timeout, this, [this] {
      label_ = QStringLiteral("Copy");
      setText(label_);
      updateGeometry();
      update();
    });
    connect(this, &QAbstractButton::clicked, this, [this] {
      label_ = QStringLiteral("Copied");
      setText(label_);
      updateGeometry();
      update();
      revertTimer_.start();
    });
  }
  QSize sizeHint() const override
  {
    const QFontMetricsF fm(uiFont(11, QFont::Medium));
    const qreal widest = qMax(fm.horizontalAdvance(label_),
                              qMax(fm.horizontalAdvance(QStringLiteral("Copy")),
                                   fm.horizontalAdvance(QStringLiteral("Copied"))));
    return QSize(int(std::ceil(widest)) + 14, 20);
  }
  void setLabel(const QString &text) { label_ = text; setText(text); updateGeometry(); update(); }
  QString label() const { return label_; }

protected:
  void hideEvent(QHideEvent *event) override
  {
    if (revertTimer_.isActive()) {
      revertTimer_.stop();
      label_ = QStringLiteral("Copy");
      setText(label_);
      updateGeometry();
      update();
    }
    QAbstractButton::hideEvent(event);
  }
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF chipBounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (!backdrop::surface(this, p, chipBounds, 4, backdrop::Level::Control)) {
      p.setPen(QPen(t.borderTertiary, 1));
      p.setBrush(underMouse() ? t.bgHover : t.bgElevated);
      p.drawRoundedRect(chipBounds, 4, 4);
    }
    p.setFont(uiFont(11, QFont::Medium));
    p.setPen(t.textSecondary);
    p.drawText(rect(), Qt::AlignCenter, label_);
  }

private:
  QString label_;
  QTimer revertTimer_;
};

// ---------------------------------------------------------------- CodeBody
class DiffHighlighter : public QSyntaxHighlighter {
public:
  explicit DiffHighlighter(QTextDocument *document) : QSyntaxHighlighter(document) {}
  void setDiffMode(bool on) { diffMode_ = on; rehighlight(); }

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
    } else {
      format.setForeground(t.textSecondary);
    }
    setFormat(0, int(text.size()), format);
  }

private:
  bool diffMode_ = true;
};

int plainTextContentHeight(const QPlainTextEdit *edit)
{
  const QFontMetricsF metrics(edit->font());
  const qreal lineH = qMax<qreal>(20.0, metrics.lineSpacing());
  const int width = qMax(1, edit->viewport()->width());
  int visualLines = 0;
  for (QTextBlock block = edit->document()->begin(); block.isValid(); block = block.next()) {
    const qreal blockW = metrics.horizontalAdvance(block.text());
    visualLines += qMax(1, int(std::ceil(blockW / width)));
  }
  return int(std::ceil(visualLines * lineH));
}

class CodeBodyView : public QPlainTextEdit {
public:
  explicit CodeBodyView(QWidget *parent = nullptr) : QPlainTextEdit(parent)
  {
    setReadOnly(true);
    setFrameShape(QFrame::NoFrame);
    setFont(codeFont(13));
    setWordWrapMode(QTextOption::WrapAnywhere);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
    setTextInteractionFlags(Qt::TextSelectableByMouse);
    viewport()->setAutoFillBackground(false);
    document()->setDocumentMargin(0);
    highlighter_ = new DiffHighlighter(document());
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] {
      QPalette pal = palette();
      pal.setColor(QPalette::Base, Qt::transparent);
      pal.setColor(QPalette::Text, theme().textSecondary);
      setPalette(pal);
      if (highlighter_) highlighter_->rehighlight();
      updateHeight();
    });
    QPalette pal = palette();
    pal.setColor(QPalette::Base, Qt::transparent);
    pal.setColor(QPalette::Text, theme().textSecondary);
    setPalette(pal);
  }

  void setContent(const QString &text, bool diffMode)
  {
    if (highlighter_) highlighter_->setDiffMode(diffMode);
    if (toPlainText() != text) setPlainText(text);
    QTextCursor cursor(document());
    cursor.select(QTextCursor::Document);
    QTextBlockFormat format;
    format.setLineHeight(int(std::ceil(qMax<qreal>(20.0, QFontMetricsF(font()).lineSpacing()))),
                         QTextBlockFormat::FixedHeight);
    cursor.mergeBlockFormat(format);
    updateHeight();
  }

protected:
  void resizeEvent(QResizeEvent *event) override
  {
    QPlainTextEdit::resizeEvent(event);
    if (event->size().width() != lastWidth_) {
      lastWidth_ = event->size().width();
      updateHeight();
    }
  }

private:
  void updateHeight()
  {
    const int content = plainTextContentHeight(this) + 14;
    const int target = qBound(24, content, 240);
    if (height() != target) setFixedHeight(target);
  }
  DiffHighlighter *highlighter_ = nullptr;
  int lastWidth_ = -1;
};

// ---------------------------------------------------------------- DiffBodyView
// Real unified diff renderer for edit/write rows: line numbers, soft
// green/red fills, exact row height, scroll inside at most 240 px.
struct DiffDisplayLine {
  QChar kind = QLatin1Char(' ');
  int oldNo = 0;
  int newNo = 0;
  QString text;
};

class DiffBodyView : public QWidget {
public:
  explicit DiffBodyView(QWidget *parent = nullptr) : QWidget(parent)
  {
    setObjectName(QStringLiteral("diffBody"));
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAttribute(Qt::WA_OpaquePaintEvent, false);
    repaintOnThemeChange(this);
    scroll_ = new SlimScrollBar(Qt::Vertical, this);
    scroll_->setObjectName(QStringLiteral("diffBodyScroll"));
    scroll_->hide();
    connect(scroll_, &QScrollBar::valueChanged, this, [this](int value) {
      scrollLine_ = value;
      update();
    });
  }

  void setLines(const QVector<DiffDisplayLine> &lines, bool truncated)
  {
    lines_ = lines;
    truncated_ = truncated;
    setProperty("diffRows", lines_.size());
    scrollLine_ = 0;
    scroll_->setValue(0);
    updateMetrics();
    update();
  }

  int rowCount() const { return int(lines_.size()); }
  bool isDiffBody() const { return true; }

  QSize sizeHint() const override
  {
    const QFontMetricsF fm(codeFont(12));
    const int lineH = qMax(20, int(std::ceil(fm.lineSpacing())));
    const int maxRows = qMin(kMaxRows, qMax(1, (240 - pad_ * 2) / lineH));
    const int rows = qMin(totalRows(), maxRows);
    return QSize(120, pad_ * 2 + qMax(1, rows) * lineH);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, false);
    const Theme &t = theme();
    const QFont font = codeFont(12);
    p.setFont(font);
    const QFontMetricsF fm(font);
    const int lineH = qMax(20, int(std::ceil(fm.lineSpacing())));
    int maxNo = 1;
    for (const DiffDisplayLine &line : lines_)
      maxNo = qMax(maxNo, qMax(line.oldNo, line.newNo));
    const qreal numW = qMax<qreal>(20.0, fm.horizontalAdvance(QString::number(maxNo)) + 10.0);
    const qreal signW = 14.0;
    const qreal textX = pad_ + numW * 2 + signW + 6.0;
    const qreal textW = qMax<qreal>(20.0, width() - textX - pad_ - (scroll_ && scroll_->isVisible() ? 10.0 : 0.0));
    const int visible = qMax(1, (height() - pad_ * 2) / lineH);
    if (backdrop::active()) {
      p.setPen(Qt::NoPen);
      p.setBrush(QColor(255, 255, 255, 14));
      p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
    }
    int y = pad_;
    const int rows = totalRows();
    for (int row = scrollLine_; row < rows && row < scrollLine_ + visible; ++row) {
      const QRectF rowRect(0, y, width(), lineH);
      if (row >= lines_.size()) {
        p.setPen(t.textMuted);
        p.drawText(rowRect, Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("…"));
        break;
      }
      const DiffDisplayLine &line = lines_.at(row);
      QColor fill;
      QColor fg = t.textSecondary;
      if (line.kind == QLatin1Char('+')) {
        fill = t.alpha(t.success, t.dark ? 0.13 : 0.12);
        fg = t.success;
      } else if (line.kind == QLatin1Char('-')) {
        fill = t.alpha(t.danger, t.dark ? 0.13 : 0.11);
        fg = t.danger;
      } else if (line.kind == QLatin1Char('@')) {
        fill = t.alpha(t.info, 0.08);
        fg = t.info;
      }
      if (fill.isValid()) {
        p.setPen(Qt::NoPen);
        p.setBrush(fill);
        p.drawRect(rowRect);
      }
      p.setFont(font);
      p.setPen(t.textMuted);
      const qreal oldX = pad_;
      const qreal newX = pad_ + numW;
      const qreal signX = newX + numW;
      if (line.oldNo > 0)
        p.drawText(QRectF(oldX, y, numW - 6, lineH), Qt::AlignRight | Qt::AlignVCenter,
                   QString::number(line.oldNo));
      else if (line.kind == QLatin1Char('-'))
        p.drawText(QRectF(oldX, y, numW - 6, lineH), Qt::AlignRight | Qt::AlignVCenter,
                   QString::number(line.oldNo));
      if (line.newNo > 0)
        p.drawText(QRectF(newX, y, numW - 6, lineH), Qt::AlignRight | Qt::AlignVCenter,
                   QString::number(line.newNo));
      const QString sign = line.kind == QLatin1Char('+') ? QStringLiteral("+")
          : (line.kind == QLatin1Char('-') ? QStringLiteral("−") : QString());
      p.setPen(fg);
      if (!sign.isEmpty())
        p.drawText(QRectF(signX, y, signW, lineH), Qt::AlignCenter, sign);
      if (line.kind == QLatin1Char('@')) {
        p.drawText(QRectF(signX + signW, y, textW, lineH), Qt::AlignVCenter | Qt::AlignLeft,
                   fm.elidedText(line.text, Qt::ElideRight, textW));
      } else {
        p.drawText(QRectF(textX, y, textW, lineH), Qt::AlignVCenter | Qt::AlignLeft,
                   fm.elidedText(line.text, Qt::ElideRight, textW));
      }
      y += lineH;
    }
  }

  void resizeEvent(QResizeEvent *event) override
  {
    QWidget::resizeEvent(event);
    updateMetrics();
  }

  void wheelEvent(QWheelEvent *event) override
  {
    if (!scroll_ || scroll_->maximum() <= 0) {
      QWidget::wheelEvent(event);
      return;
    }
    const int delta = event->angleDelta().y() > 0 ? -3 : 3;
    scroll_->setValue(scroll_->value() + delta);
    event->accept();
  }

private:
  int totalRows() const { return int(lines_.size()) + (truncated_ ? 1 : 0); }

  void updateMetrics()
  {
    const QFontMetricsF fm(codeFont(12));
    const int lineH = qMax(20, int(std::ceil(fm.lineSpacing())));
    const int rows = totalRows();
    const int maxRows = qMin(kMaxRows, qMax(1, (240 - pad_ * 2) / lineH));
    const int visible = qMin(maxRows, qMax(1, rows));
    const int target = pad_ * 2 + visible * lineH;
    if (height() != target) setFixedHeight(target);
    const int maxScroll = qMax(0, rows - visible);
    if (scroll_) {
      scroll_->setRange(0, maxScroll);
      scroll_->setPageStep(visible);
      scroll_->setSingleStep(1);
      const bool needed = maxScroll > 0;
      scroll_->setVisible(needed);
      if (needed)
        scroll_->setGeometry(width() - 9, pad_, 7, qMax(10, height() - pad_ * 2));
      if (!needed) {
        scrollLine_ = 0;
        scroll_->setValue(0);
      }
    }
  }

  QVector<DiffDisplayLine> lines_;
  SlimScrollBar *scroll_ = nullptr;
  int scrollLine_ = 0;
  int pad_ = 5;
  static constexpr int kMaxRows = 11; // 11 * 20 + 10 = 230 <= 240
  bool truncated_ = false;
};

// Build display lines from a tool call's diff/edit/write payload. Returns
// false for non-diff tools so callers fall back to the plain code body.
bool diffLinesForCall(const ToolCall &call, QVector<DiffDisplayLine> &out, bool *truncated = nullptr)
{
  if (truncated) *truncated = false;
  out.clear();
  const QJsonObject diff = call.extra.value(QStringLiteral("diff")).toObject();
  const QString before = diff.value(QStringLiteral("before")).toString();
  const QString after = diff.value(QStringLiteral("after")).toString();
  if (!diff.isEmpty() && (!before.isEmpty() || !after.isEmpty())) {
    const DiffRows rows = computeDiffRows(before, after, 400);
    for (const DiffRow &row : rows.rows)
      out.append(DiffDisplayLine{row.type, row.oldNo, row.newNo, row.text});
    if (truncated) *truncated = rows.truncated;
    return true;
  }
  const bool isEdit = call.name == QStringLiteral("edit_file") || call.name == QStringLiteral("edit")
      || call.name == QStringLiteral("replace_file_content")
      || call.name == QStringLiteral("multi_replace_file_content");
  if (isEdit) {
    const QString oldText = call.input.value(QStringLiteral("old_string")).toString(
        call.input.value(QStringLiteral("oldString")).toString(
            call.input.value(QStringLiteral("oldText")).toString()));
    const QString newText = call.input.value(QStringLiteral("new_string")).toString(
        call.input.value(QStringLiteral("newString")).toString(
            call.input.value(QStringLiteral("newText")).toString()));
    if (oldText.isEmpty() && newText.isEmpty()) return false;
    if (!oldText.isEmpty()) {
      const QStringList oldLines = oldText.split(QLatin1Char('\n'));
      int n = 1;
      for (const QString &line : oldLines)
        out.append(DiffDisplayLine{QLatin1Char('-'), n++, 0, line});
    }
    if (!newText.isEmpty()) {
      const QStringList newLines = newText.split(QLatin1Char('\n'));
      int n = 1;
      for (const QString &line : newLines)
        out.append(DiffDisplayLine{QLatin1Char('+'), 0, n++, line});
    }
    return true;
  }
  if (call.name == QStringLiteral("write_file") || call.name == QStringLiteral("write")
      || call.name == QStringLiteral("write_to_file")) {
    const QString content = call.input.value(QStringLiteral("content")).toString();
    if (content.isEmpty()) return false;
    const QStringList newLines = content.split(QLatin1Char('\n'));
    int n = 1;
    for (const QString &line : newLines)
      out.append(DiffDisplayLine{QLatin1Char('+'), 0, n++, line});
    if (out.size() > 400) {
      out.resize(400);
      if (truncated) *truncated = true;
    }
    return true;
  }
  // Fallback: parse a unified diff already inside the output.
  if (call.output.contains(QStringLiteral("@@ ")) && call.output.contains(QStringLiteral("--- "))) {
    int oldNo = 0, newNo = 0;
    for (const QString &raw : call.output.split(QLatin1Char('\n'))) {
      if (raw.startsWith(QStringLiteral("--- ")) || raw.startsWith(QStringLiteral("+++ "))) continue;
      if (raw.startsWith(QStringLiteral("@@"))) {
        static const QRegularExpression hunk(
            QStringLiteral("^@@\\s+-(\\d+)(?:,\\d+)?\\s+\\+(\\d+)(?:,\\d+)?\\s+@@"));
        const auto match = hunk.match(raw);
        if (match.hasMatch()) {
          oldNo = match.captured(1).toInt();
          newNo = match.captured(2).toInt();
        }
        continue;
      }
      if (raw.startsWith(QLatin1Char('+'))) {
        out.append(DiffDisplayLine{QLatin1Char('+'), 0, newNo++, raw.mid(1)});
      } else if (raw.startsWith(QLatin1Char('-'))) {
        out.append(DiffDisplayLine{QLatin1Char('-'), oldNo++, 0, raw.mid(1)});
      } else if (raw.startsWith(QLatin1Char(' ')) && (oldNo > 0 || newNo > 0)) {
        out.append(DiffDisplayLine{QLatin1Char(' '), oldNo++, newNo++, raw.mid(1)});
      }
    }
    if (!out.isEmpty()) return true;
  }
  return false;
}

// ---------------------------------------------------------------- MarkdownStepView
class MarkdownStepView : public QTextEdit {
public:
  explicit MarkdownStepView(bool muted, int paragraphGap = 7, QWidget *parent = nullptr)
      : QTextEdit(parent), muted_(muted), paragraphGap_(paragraphGap)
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
    palette.setColor(QPalette::Text, muted_ ? theme().textMuted : theme().textSecondary);
    palette.setColor(QPalette::Highlight, theme().selection);
    setPalette(palette);
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] {
      if (!text_.isEmpty()) {
        const QString keep = text_;
        text_.clear();
        setMarkdown(keep);
      }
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
    const bool incremental = !pendingRender_ && !text_.isEmpty()
        && text.size() > text_.size() && text.startsWith(text_);
    const QString suffix = incremental ? text.mid(text_.size()) : QString();
    text_ = text;
    if (!isVisible() || viewport()->width() < 120) {
      renderHidden();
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
        if (w >= 120) renderNow();
        else pendingRender_ = true;
      } else {
        renderedWidth_ = w;
        resizeTimer_.start();
      }
    }
  }

private:
  void renderHidden()
  {
    if (text_.isEmpty()) return;
    document()->setTextWidth(600);
    Theme t = theme();
    if (muted_) {
      t.textPrimary = t.textMuted;
      t.textSecondary = t.textMuted;
      t.textTertiary = t.textMuted;
    }
    MarkdownRenderer renderer(t, 13, paragraphGap_);
    renderer.render(document(), text_);
    renderedWidth_ = 0;
    pendingRender_ = true;
  }

  void renderNow()
  {
    if (text_.isEmpty()) return;
    const bool follow = atBottom();
    document()->setTextWidth(qMax(80, viewport()->width()));
    Theme t = theme();
    if (muted_) {
      t.textPrimary = t.textMuted;
      t.textSecondary = t.textMuted;
      t.textTertiary = t.textMuted;
    }
    MarkdownRenderer renderer(t, 13, paragraphGap_);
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
  bool muted_ = false;
  int paragraphGap_ = 7;
  QTimer resizeTimer_;
};

// ---------------------------------------------------------------- ShellCard
class ShellCard : public QTextEdit {
public:
  explicit ShellCard(QWidget *parent = nullptr) : QTextEdit(parent)
  {
    setReadOnly(true);
    setFrameShape(QFrame::NoFrame);
    setAcceptRichText(false);
    setFont(codeFont(13));
    setWordWrapMode(QTextOption::WrapAnywhere);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
    setTextInteractionFlags(Qt::TextSelectableByMouse);
    viewport()->setAutoFillBackground(false);
    document()->setDocumentMargin(0);
    QPalette pal = palette();
    pal.setColor(QPalette::Base, Qt::transparent);
    pal.setColor(QPalette::Text, theme().textSecondary);
    pal.setColor(QPalette::Highlight, theme().selection);
    setPalette(pal);
    setAttribute(Qt::WA_Hover);
    setMouseTracking(true);
    viewport()->setMouseTracking(true);
    viewport()->setAttribute(Qt::WA_Hover);
    viewport()->installEventFilter(this);
    renderTimer_ = new QTimer(this);
    renderTimer_->setSingleShot(true);
    renderTimer_->setInterval(50);
    connect(renderTimer_, &QTimer::timeout, this, [this] {
      if (dirty_) renderNow();
    });
    cmdCopy_ = new CopyChip(QStringLiteral("Copy"), viewport());
    outCopy_ = new CopyChip(QStringLiteral("Copy"), viewport());
    outCopy_->setToolTip(QStringLiteral("Copy output"));
    cmdCopy_->setToolTip(QStringLiteral("Copy command"));
    cmdCopy_->hide();
    outCopy_->hide();
    cmdCopy_->installEventFilter(this);
    outCopy_->installEventFilter(this);
    connect(cmdCopy_, &QAbstractButton::clicked, this, [this] {
      QGuiApplication::clipboard()->setText(rawCommand_);
    });
    connect(outCopy_, &QAbstractButton::clicked, this, [this] {
      QGuiApplication::clipboard()->setText(displayedOutput_);
    });
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { updateButtons(); });
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] { dirty_ = true; scheduleRender(); });
    setFixedHeight(64);
    repaintOnThemeChange(this);
  }

  void setCall(const ToolCall &call, bool turnEnded)
  {
    const bool runningNow = call.status == QStringLiteral("running") && !turnEnded;
    const QString newCommand = shellCommandDisplay(call);
    if (newCommand != commandText_) {
      commandText_ = newCommand;
      rawCommand_ = call.input.value(QStringLiteral("command")).toString().trimmed();
      dirty_ = true;
    }
    if (runningNow) {
      running_ = true;
      if (!wasStreaming_) {
        buffer_.clear();
        hasStream_ = false;
        wasStreaming_ = true;
      }
      finished_ = false;
      if (!call.output.isEmpty() && !hasStream_) {
        // Seed from existing partial output (e.g. a rebuilt live view).
        buffer_.feed(call.output);
        hasStream_ = true;
      }
    } else {
      if (running_) {
        running_ = false;
      }
      wasStreaming_ = false;
      finished_ = true;
      // The persisted output is authoritative once the command is done:
      // replace any streamed buffer with call.output minus its [exit N]
      // trailer (empty means the "(no output)" placeholder).
      finishedOutput_ = stripExitTrailer(call.output);
    }
    dirty_ = true;
    // Streaming updates are coalesced to at most one re-render per 50 ms;
    // the final render and the first render of a card happen immediately.
    if (!runningNow || !isVisible() || !hasRendered_) renderNow();
    else scheduleRender();
  }

  void appendOutput(const QString &chunk)
  {
    if (!running_ || chunk.isEmpty()) return;
    hasStream_ = true;
    buffer_.feed(chunk);
    dirty_ = true;
    if (!isVisible()) return;
    if (!renderTimer_->isActive()) renderTimer_->start();
  }

protected:
  void paintEvent(QPaintEvent *event) override
  {
    const Theme &t = theme();
    QPainter p(viewport());
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF r = QRectF(viewport()->rect());
    QPainterPath clip;
    clip.addRoundedRect(r, 6, 6);
    p.setClipPath(clip);
    const bool glass = backdrop::active();
    if (glass) {
      p.setCompositionMode(QPainter::CompositionMode_Source);
      p.fillRect(r, Qt::transparent);
      p.setCompositionMode(QPainter::CompositionMode_SourceOver);
      p.setPen(Qt::NoPen);
      p.setBrush(QColor(255, 255, 255, 14));
      p.drawRoundedRect(r, 6, 6);
    } else {
      p.fillRect(r, t.codeBg);
    }
    const int scroll = verticalScrollBar() ? verticalScrollBar()->value() : 0;
    const qreal ruleY = ruleYDoc_ - scroll;
    if (ruleY > 0.0 && !glass) {
      p.fillRect(QRectF(0, 0, r.width(), qMin(ruleY, r.height())), t.bgBase);
      if (ruleY < r.height()) {
        p.setPen(QPen(t.borderTertiary, 1));
        p.drawLine(QPointF(0, ruleY), QPointF(r.width(), ruleY));
      }
    }
    p.setClipping(false);
    if (!glass) {
      p.setPen(QPen(t.borderTertiary, 1));
      p.setBrush(Qt::NoBrush);
      p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
    }
    p.end();
    QTextEdit::paintEvent(event);
  }

  void resizeEvent(QResizeEvent *event) override
  {
    QTextEdit::resizeEvent(event);
    if (isVisible()) {
      dirty_ = true;
      scheduleRender();
    }
  }

  void showEvent(QShowEvent *event) override
  {
    QTextEdit::showEvent(event);
    if (dirty_) scheduleRender();
    updateButtons();
  }
  void hideEvent(QHideEvent *event) override
  {
    if (renderTimer_) renderTimer_->stop();
    setHovered(false);
    QTextEdit::hideEvent(event);
  }
  void enterEvent(QEnterEvent *event) override
  {
    QTextEdit::enterEvent(event);
    setHovered(true);
  }
  void mouseMoveEvent(QMouseEvent *event) override
  {
    setHovered(true);
    QTextEdit::mouseMoveEvent(event);
  }
  bool event(QEvent *e) override
  {
    if (e->type() == QEvent::HoverEnter || e->type() == QEvent::HoverMove)
      setHovered(true);
    else if (e->type() == QEvent::HoverLeave) {
      setHovered(false);
    }
    return QTextEdit::event(e);
  }
  void leaveEvent(QEvent *event) override
  {
    QTextEdit::leaveEvent(event);
    refreshHoverFromCursor();
  }

  bool eventFilter(QObject *watched, QEvent *event) override
  {
    if (watched == viewport() || watched == cmdCopy_ || watched == outCopy_) {
      if (event->type() == QEvent::Enter || event->type() == QEvent::MouseMove
          || event->type() == QEvent::HoverEnter || event->type() == QEvent::HoverMove) {
        setHovered(true);
      } else if (event->type() == QEvent::Leave || event->type() == QEvent::HoverLeave) {
        refreshHoverFromCursor();
      }
    }
    return QTextEdit::eventFilter(watched, event);
  }

private:
  // Mouse may move between the viewport and the Copy chips that live inside
  // it; only hide the hover controls once the cursor really leaves the card.
  void refreshHoverFromCursor()
  {
    const QPoint local = mapFromGlobal(QCursor::pos());
    setHovered(rect().contains(local));
  }

  void setHovered(bool hovered)
  {
    if (hovered_ == hovered) return;
    hovered_ = hovered;
    updateButtons();
  }

  void updateButtons()
  {
    const int scroll = verticalScrollBar() ? verticalScrollBar()->value() : 0;
    const qreal ruleY = ruleYDoc_ - scroll;
    const int vw = viewport()->width();
    const int vh = viewport()->height();
    const int cmdW = cmdCopy_->sizeHint().width();
    const int outW = outCopy_->sizeHint().width();
    cmdCopy_->move(vw - cmdW - 8, 8);
    const int outY = ruleY > 0 ? int(ruleY) + 8 : 8;
    outCopy_->move(vw - outW - 8, outY);
    const bool cmdVisible = hovered_ && ruleY > 26;
    const bool outVisible = hovered_ && outY + 20 <= vh - 4;
    cmdCopy_->setVisible(cmdVisible);
    outCopy_->setVisible(outVisible);
    if (cmdVisible) cmdCopy_->raise();
    if (outVisible) outCopy_->raise();
  }

  void scheduleRender()
  {
    if (!isVisible()) return;
    if (!renderTimer_->isActive()) renderTimer_->start();
  }

  void renderNow()
  {
    renderTimer_->stop();
    dirty_ = false;
    hasRendered_ = true;
    const bool follow = atBottom();
    const int oldScroll = verticalScrollBar() ? verticalScrollBar()->value() : 0;
    const Theme &t = theme();
    const QString outputBody = running_
        ? buffer_.text()
        : (finishedOutput_.isEmpty() ? QString() : finishedOutput_);
    const bool emptyOutput = outputBody.trimmed().isEmpty();
    QString shownOutput;
    if (running_) {
      if (emptyOutput) shownOutput = QStringLiteral("Waiting for output…");
      else shownOutput = lastLines(outputBody, 500);
    } else {
      if (emptyOutput) shownOutput = QStringLiteral("(no output)");
      else shownOutput = outputBody;
    }
    if (running_ && emptyOutput) displayedOutput_ = QString();
    else displayedOutput_ = shownOutput;

    document()->clear();
    QTextCursor cursor(document());
    cursor.beginEditBlock();
    QTextBlockFormat cmdFmt;
    cmdFmt.setLeftMargin(12);
    cmdFmt.setRightMargin(12);
    cmdFmt.setTopMargin(10);
    cmdFmt.setBottomMargin(0);
    cmdFmt.setLineHeight(20, QTextBlockFormat::FixedHeight);
    QTextCharFormat cmdChar;
    cmdChar.setFont(codeFont(13));
    cmdChar.setForeground(t.textPrimary);
    const QStringList cmdLines = (commandText_.isEmpty() ? QStringLiteral("$")
                                                        : commandText_).split(QLatin1Char('\n'));
    for (int i = 0; i < cmdLines.size(); ++i) {
      QTextBlockFormat fmt = cmdFmt;
      if (i > 0) fmt.setTopMargin(0);
      if (i > 0) cursor.insertBlock(fmt, cmdChar);
      else {
        cursor.setBlockFormat(fmt);
        cursor.setCharFormat(cmdChar);
      }
      cursor.insertText(cmdLines[i]);
    }
    QTextBlockFormat spacerFmt;
    spacerFmt.setLeftMargin(0);
    spacerFmt.setRightMargin(0);
    spacerFmt.setTopMargin(0);
    spacerFmt.setBottomMargin(0);
    spacerFmt.setLineHeight(21, QTextBlockFormat::FixedHeight);
    cursor.insertBlock(spacerFmt);
    const int spacerPos = cursor.position();

    QTextBlockFormat outFmt;
    outFmt.setLeftMargin(12);
    outFmt.setRightMargin(12);
    outFmt.setTopMargin(0);
    outFmt.setBottomMargin(0);
    outFmt.setLineHeight(20, QTextBlockFormat::FixedHeight);
    QTextCharFormat outChar;
    outChar.setFont(codeFont(13));
    outChar.setForeground((running_ && emptyOutput) ? t.textMuted : t.textSecondary);
    if (running_ && emptyOutput) outChar.setFontItalic(true);
    QStringList outLines = shownOutput.split(QLatin1Char('\n'));
    if (outLines.size() > 1 && outLines.last().isEmpty()) outLines.removeLast();
    for (int i = 0; i < outLines.size(); ++i) {
      QTextBlockFormat fmt = outFmt;
      if (i == outLines.size() - 1) fmt.setBottomMargin(10);
      cursor.insertBlock(fmt, outChar);
      cursor.insertText(outLines[i]);
    }
    cursor.endEditBlock();
    document()->setDefaultFont(codeFont(13));
    document()->setTextWidth(qMax(80, viewport()->width()));
    QAbstractTextDocumentLayout *layout = document()->documentLayout();
    QTextBlock spacerBlock = document()->findBlock(spacerPos);
    if (spacerBlock.isValid()) {
      const QRectF sr = layout->blockBoundingRect(spacerBlock);
      ruleYDoc_ = sr.center().y();
    } else {
      ruleYDoc_ = 40.0;
    }
    const qreal docH = document()->size().height();
    const int targetH = qMin(240, qMax(1, int(std::ceil(docH))));
    if (height() != targetH) setFixedHeight(targetH);
    updateButtons();
    if (follow) {
      QTimer::singleShot(0, this, [this] {
        if (auto *bar = verticalScrollBar()) bar->setValue(bar->maximum());
      });
    } else {
      QTimer::singleShot(0, this, [this, oldScroll] {
        if (auto *bar = verticalScrollBar()) bar->setValue(qMin(oldScroll, bar->maximum()));
      });
    }
    update();
  }

  bool atBottom() const
  {
    const auto *bar = verticalScrollBar();
    return !bar || bar->maximum() == 0 || bar->value() >= bar->maximum() - 1;
  }

  static QString lastLines(const QString &text, int maxLines)
  {
    const QStringList lines = text.split(QLatin1Char('\n'));
    if (lines.size() <= maxLines) return text;
    return lines.mid(lines.size() - maxLines).join(QLatin1Char('\n'));
  }

  bool running_ = false;
  bool finished_ = false;
  bool wasStreaming_ = false;
  bool hasStream_ = false;
  bool hasRendered_ = false;
  bool dirty_ = false;
  bool hovered_ = false;
  QString commandText_;
  QString rawCommand_;
  QString finishedOutput_;
  QString displayedOutput_;
  TerminalBuffer buffer_;
  qreal ruleYDoc_ = 40.0;
  QTimer *renderTimer_ = nullptr;
  CopyChip *cmdCopy_ = nullptr;
  CopyChip *outCopy_ = nullptr;
};

// ---------------------------------------------------------------- ToolRow
class ToolHead : public RowHead {
public:
  explicit ToolHead(QWidget *parent = nullptr) : RowHead(parent) {}
  void setData(const QString &title, const QString &subtitle, const QString &tag, bool tagDanger,
               bool failed, bool running, bool stopped, qint64 elapsedMs)
  {
    title_ = title;
    subtitle_ = subtitle;
    tag_ = tag;
    tagDanger_ = tagDanger;
    failed_ = failed;
    running_ = running;
    stopped_ = stopped;
    elapsedMs_ = elapsedMs;
    setShimmer(running);
    update();
  }
  void setRunningElapsed(qint64 elapsedMs)
  {
    if (elapsedMs_ == elapsedMs) return;
    elapsedMs_ = elapsedMs;
    if (running_) update();
  }

protected:
  void paintHead(QPainter &p) override
  {
    const Theme &t = theme();
    const QFont titleFont = uiFont(13, QFont::Medium);
    const QFont subFont = uiFont(13);
    const QFontMetricsF titleFm(titleFont);
    const QFontMetricsF subFm(subFont);
    int right = width() - chevronReserve();
    if (!tag_.isEmpty()) {
      const QFont tagFont = uiFont(11, QFont::Medium);
      const QFontMetricsF tagFm(tagFont);
      const int tagW = int(std::ceil(tagFm.horizontalAdvance(tag_))) + 10;
      const QRectF tagRect(right - tagW, (height() - 20) / 2.0, tagW, 20);
      const QColor tagColor = tagDanger_ ? t.danger : (stopped_ ? t.textMuted : t.textSecondary);
      if (!backdrop::surface(this, p, tagRect, 4, backdrop::Level::Control)) {
        p.setPen(Qt::NoPen);
        p.setBrush(t.alpha(tagDanger_ ? t.danger : t.textMuted, tagDanger_ ? 0.14 : 0.10));
        p.drawRoundedRect(tagRect, 4, 4);
      }
      p.setFont(tagFont);
      p.setPen(tagColor);
      p.drawText(tagRect, Qt::AlignCenter, tag_);
      right -= tagW + 8;
    }
    if (running_) {
      const QFont timeFont = uiFont(11);
      const QFontMetricsF timeFm(timeFont);
      const QString elapsed = formatDurationShort(elapsedMs_);
      const int timeW = int(std::ceil(timeFm.horizontalAdvance(elapsed))) + 2;
      p.setFont(timeFont);
      p.setPen(t.textMuted);
      p.drawText(QRectF(right - timeW, 0, timeW, height()), Qt::AlignVCenter | Qt::AlignRight,
                 elapsed);
      right -= timeW + 8;
    }
    qreal left = 0;
    if (running_ || failed_ || stopped_) {
      const QPointF center(6.0, height() / 2.0);
      p.setPen(Qt::NoPen);
      if (running_) {
        const qreal phase = QDateTime::currentMSecsSinceEpoch() / 260.0;
        const qreal pulse = 0.5 + 0.5 * std::sin(phase);
        p.setBrush(t.alpha(t.violet, 0.18 + 0.22 * pulse));
        p.drawEllipse(center, 5.4, 5.4);
        p.setBrush(t.violet);
        p.drawEllipse(center, 2.9 + 0.3 * pulse, 2.9 + 0.3 * pulse);
      } else if (failed_) {
        p.setBrush(t.danger);
        p.drawEllipse(center, 3.4, 3.4);
      } else {
        p.setBrush(t.alpha(t.textMuted, 0.85));
        p.drawRoundedRect(QRectF(center.x() - 3.2, center.y() - 3.2, 6.4, 6.4), 1.4, 1.4);
      }
      left = 15;
    }
    const QString shownTitle = title_;
    const qreal titleW = titleFm.horizontalAdvance(shownTitle);
    const QRectF titleRect(left, 0, qMin<qreal>(titleW + 2, qMax<qreal>(0, right - left)), height());
    p.setFont(titleFont);
    const QColor titleColor = failed_ ? t.danger : (stopped_ ? t.textMuted : t.textSecondary);
    if (shimmer_) {
      paintShimmer(p, titleRect, shownTitle, titleColor, t.textPrimary,
                   QDateTime::currentMSecsSinceEpoch());
    } else {
      p.setPen(titleColor);
      p.drawText(titleRect, Qt::AlignVCenter | Qt::AlignLeft, shownTitle);
    }
    const qreal subX = left + titleW + 8;
    const qreal avail = right - 8 - subX;
    if (!subtitle_.isEmpty() && avail > 8) {
      const QString shownSub = subFm.elidedText(subtitle_, Qt::ElideRight, avail);
      p.setFont(subFont);
      p.setPen(failed_ ? t.danger : (stopped_ ? t.textMuted : t.textPrimary));
      p.drawText(QRectF(subX, 0, avail, height()), Qt::AlignVCenter | Qt::AlignLeft, shownSub);
    }
  }

private:
  QString title_;
  QString subtitle_;
  QString tag_;
  bool tagDanger_ = false;
  bool failed_ = false;
  bool running_ = false;
  bool stopped_ = false;
  qint64 elapsedMs_ = 0;
};

class ThinkingPanel::ToolRow : public QWidget {
public:
  explicit ToolRow(QWidget *parent = nullptr) : QWidget(parent)
  {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    head_ = new ToolHead(this);
    head_->onClick = [this] {
      const QString subId = calls_.isEmpty() ? QString()
          : calls_.first().extra.value(QStringLiteral("subagentSessionId")).toString();
      if (!subId.isEmpty() && onOpenSubagent) {
        onOpenSubagent(subId);
        return;
      }
      toggle();
    };
    head_->onDoubleClick = [this] {
      if (!calls_.isEmpty() && onOpenFile) {
        const QString path = toolTargetPath(calls_.first());
        if (!path.isEmpty()) onOpenFile(path);
      }
    };
    layout->addWidget(head_);
    thumb_ = new QLabel(this);
    thumb_->setObjectName(QStringLiteral("toolScreenshotThumb"));
    thumb_->setContentsMargins(20, 6, 0, 0);
    thumb_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    thumb_->hide();
    layout->addWidget(thumb_);
    fileCard_ = new QWidget(this);
    fileCard_->setObjectName(QStringLiteral("threadFileCard"));
    fileCard_->setProperty("fileCard", true);
    auto *cardLayout = new QHBoxLayout(fileCard_);
    cardLayout->setContentsMargins(20, 4, 0, 4);
    cardLayout->setSpacing(8);
    fileCardThumb_ = new QLabel(fileCard_);
    fileCardThumb_->setObjectName(QStringLiteral("fileCardThumb"));
    fileCardThumb_->setFixedSize(44, 44);
    fileCardThumb_->setAlignment(Qt::AlignCenter);
    cardLayout->addWidget(fileCardThumb_);
    auto *cardText = new QVBoxLayout;
    cardText->setContentsMargins(0, 0, 0, 0);
    cardText->setSpacing(0);
    fileCardName_ = new QLabel(fileCard_);
    fileCardName_->setObjectName(QStringLiteral("fileCardName"));
    fileCardName_->setFont(uiFont(11, QFont::DemiBold));
    fileCardMeta_ = new QLabel(fileCard_);
    fileCardMeta_->setObjectName(QStringLiteral("fileCardMeta"));
    fileCardMeta_->setFont(uiFont(10));
    {
      QPalette metaPal = fileCardMeta_->palette();
      metaPal.setColor(QPalette::WindowText, theme().textMuted);
      fileCardMeta_->setPalette(metaPal);
    }
    cardText->addWidget(fileCardName_);
    cardText->addWidget(fileCardMeta_);
    cardLayout->addLayout(cardText, 1);
    fileCardOpen_ = new QPushButton(QStringLiteral("Open"), fileCard_);
    fileCardOpen_->setObjectName(QStringLiteral("fileCardOpen"));
    fileCardOpen_->setCursor(Qt::PointingHandCursor);
    fileCardOpen_->setFont(uiFont(11));
    fileCardFolder_ = new QPushButton(QStringLiteral("Show in folder"), fileCard_);
    fileCardFolder_->setObjectName(QStringLiteral("fileCardShowInFolder"));
    fileCardFolder_->setCursor(Qt::PointingHandCursor);
    fileCardFolder_->setFont(uiFont(11));
    cardLayout->addWidget(fileCardOpen_);
    cardLayout->addWidget(fileCardFolder_);
    fileCard_->hide();
    connect(fileCardOpen_, &QPushButton::clicked, this, [this] {
      if (!fileCardPath_.isEmpty() && onOpenFile) onOpenFile(fileCardPath_);
    });
    connect(fileCardFolder_, &QPushButton::clicked, this, [this] {
      if (!fileCardPath_.isEmpty()) revealInFolder(fileCardPath_);
    });
    layout->addWidget(fileCard_);
    bodyHost_ = new QWidget(this);
    auto *bodyLayout = new QVBoxLayout(bodyHost_);
    bodyLayout->setContentsMargins(20, 6, 0, 0);
    bodyLayout->setSpacing(0);
    bodyWidget_ = nullptr;
    bodyHost_->hide();
    layout->addWidget(bodyHost_);
    elapsedTimer_ = new QTimer(this);
    elapsedTimer_->setInterval(500);
    connect(elapsedTimer_, &QTimer::timeout, this, [this] {
      if (!running_ || !isVisible()) return;
      if (elapsedStartedMs_ <= 0) return;
      elapsedMs_ = qMax<qint64>(0, QDateTime::currentMSecsSinceEpoch() - elapsedStartedMs_);
      if (head_) head_->setRunningElapsed(elapsedMs_);
    });
    repaintOnThemeChange(this);
  }

  std::function<void(const QString &)> onOpenSubagent;
  std::function<void(const QString &)> onOpenFile;

  bool hasCall(const QString &id) const
  {
    for (const ToolCall &call : calls_) if (call.id == id) return true;
    return false;
  }

  bool anyRunning() const
  {
    for (const ToolCall &call : calls_) if (call.status == QStringLiteral("running")) return true;
    return false;
  }

  void setCalls(const QVector<ToolCall> &calls, bool turnEnded, bool defaultOpen, bool compact)
  {
    if (calls.isEmpty()) return;
    BodyMode desired = BodyMode::Code;
    if (isShellToolName(calls.first().name)) {
      desired = BodyMode::Shell;
    } else if (calls.size() == 1) {
      QVector<DiffDisplayLine> tmp;
      bool truncated = false;
      if (diffLinesForCall(calls.first(), tmp, &truncated)) desired = BodyMode::Diff;
    }
    if (bodyWidget_ == nullptr || desired != bodyMode_) {
      if (auto *old = bodyWidget_) {
        old->deleteLater();
        bodyWidget_ = nullptr;
      }
      bodyMode_ = desired;
      isShell_ = bodyMode_ == BodyMode::Shell;
      if (bodyMode_ == BodyMode::Shell) {
        bodyWidget_ = new ShellCard(bodyHost_);
      } else if (bodyMode_ == BodyMode::Diff) {
        bodyWidget_ = new DiffBodyView(bodyHost_);
      } else {
        bodyWidget_ = new CodeBodyView(bodyHost_);
      }
      if (auto *bodyLayout = qobject_cast<QVBoxLayout *>(bodyHost_->layout()))
        bodyLayout->addWidget(bodyWidget_);
    }
    setProperty("toolCallId", calls.first().id);
    calls_ = calls;
    turnEnded_ = turnEnded;
    compact_ = compact;
    if (!initialized_) {
      initialized_ = true;
      defaultOpen_ = defaultOpen;
      setExpanded(defaultOpen, false);
    } else if (!userToggled_ && defaultOpen_ != defaultOpen) {
      defaultOpen_ = defaultOpen;
      setExpanded(defaultOpen, true);
    }
    refreshBody();
    refreshHead();
  }

  void updateSingleCall(const ToolCall &call)
  {
    for (ToolCall &existing : calls_) {
      if (existing.id == call.id) {
        existing = call;
        refreshBody();
        refreshHead();
        return;
      }
    }
  }

  void appendOutput(const QString &chunk)
  {
    if (!isShell_ || turnEnded_) return;
    if (auto *card = static_cast<ShellCard *>(bodyWidget_)) card->appendOutput(chunk);
  }

protected:
  void showEvent(QShowEvent *event) override
  {
    QWidget::showEvent(event);
    if (running_ && elapsedTimer_ && !elapsedTimer_->isActive()) elapsedTimer_->start();
  }
  void hideEvent(QHideEvent *event) override
  {
    if (elapsedTimer_) elapsedTimer_->stop();
    QWidget::hideEvent(event);
  }
  void resizeEvent(QResizeEvent *event) override
  {
    QWidget::resizeEvent(event);
  }

private:
  enum class BodyMode { None, Shell, Diff, Code };

  void setExpanded(bool expanded, bool animated = true)
  {
    const bool wasExpanded = expanded_;
    expanded_ = expanded;
    if (head_) head_->setOpen(expanded_);
    if (bodyHost_) {
      const bool open = expanded_ && hasBody_;
      const bool visible = isVisible() && uiAnimationsEnabled() && animated;
      if (open) {
        if (visible) {
          motion::animateBodyOpen(bodyHost_);
        } else if (!wasExpanded || !bodyHost_->isVisible()) {
          bodyHost_->setMaximumHeight(QWIDGETSIZE_MAX);
          bodyHost_->show();
        }
      } else {
        if (visible && bodyHost_->isVisible()) {
          motion::animateBodyClose(bodyHost_);
        } else {
          bodyHost_->hide();
          bodyHost_->setMaximumHeight(QWIDGETSIZE_MAX);
        }
      }
    }
    if (expanded_ && isShell_ && bodyWidget_ && bodyWidget_->isVisible()) update();
  }

  void toggle()
  {
    if (!hasBody_) return;
    holdThreadScroll(this);
    userToggled_ = true;
    setExpanded(!expanded_, true);
    refreshHead();
  }

  void refreshHead()
  {
    if (calls_.isEmpty()) return;
    const ToolCall &first = calls_.first();
    const bool stoppedByEnd = turnEnded_ && first.status == QStringLiteral("running");
    const bool failed = !stoppedByEnd && toolCallFailed(first);
    const bool running = first.status == QStringLiteral("running") && !turnEnded_;
    QString subtitle;
    if (isShell_) {
      subtitle = expanded_ ? QString() : toolSubtitleFor(first);
    } else if (calls_.size() > 1) {
      QStringList names;
      for (const ToolCall &call : calls_) {
        const QString path = diffPathOfCall(call);
        if (!path.isEmpty()) names << path;
      }
      subtitle = names.join(QStringLiteral(", "));
    } else {
      subtitle = toolSubtitleFor(first);
    }
    bool tagDanger = false;
    const QString tag = toolRowTag(first, turnEnded_, &tagDanger);
    const bool stopped = tag == QStringLiteral("Stopped");
    if (running && !running_) {
      elapsedStartedMs_ = first.startedAt > 0 ? first.startedAt
                                              : QDateTime::currentMSecsSinceEpoch();
      elapsedMs_ = qMax<qint64>(0, QDateTime::currentMSecsSinceEpoch() - elapsedStartedMs_);
    } else if (!running && running_) {
      elapsedStartedMs_ = 0;
    }
    running_ = running;
    if (elapsedTimer_) {
      if (running_ && isVisible()) {
        if (!elapsedTimer_->isActive()) elapsedTimer_->start();
      } else {
        elapsedTimer_->stop();
      }
    }
    setProperty("toolTitle", toolRowTitle(first.name));
    setProperty("toolSubtitle", subtitle);
    setProperty("toolTag", tag);
    setProperty("toolFailed", failed);
    setProperty("toolRunning", running);
    setProperty("toolStopped", stopped);
    setProperty("toolElapsedMs", elapsedMs_);
    head_->setData(toolRowTitle(first.name), subtitle, tag, tagDanger, failed, running, stopped,
                   elapsedMs_);
    refreshThumb(first);
    refreshFileCard(first);
    head_->setChevronVisible(hasBody_);
    head_->setOpen(expanded_);
  }

  void refreshThumb(const ToolCall &call)
  {
    if (!thumb_) return;
    const QString path = screenshotPathForCall(call);
    if (path == thumbPath_) {
      if (path.isEmpty()) thumb_->hide();
      return;
    }
    thumbPath_ = path;
    setProperty("screenshotPath", path);
    if (path.isEmpty() || !QFileInfo::exists(path)) {
      thumb_->clear();
      thumb_->hide();
      return;
    }
    QPixmap pixmap(path);
    if (pixmap.isNull()) {
      thumb_->clear();
      thumb_->hide();
      return;
    }
    const QPixmap scaled = pixmap.width() > 280
        ? pixmap.scaledToWidth(280, Qt::SmoothTransformation)
        : pixmap;
    thumb_->setPixmap(scaled);
    thumb_->setToolTip(QStringLiteral("Agent browser screenshot"));
    thumb_->show();
  }

  void refreshFileCard(const ToolCall &call)
  {
    if (!fileCard_) return;
    const bool running = call.status == QStringLiteral("running") && !turnEnded_;
    const bool failed = !running && toolCallFailed(call);
    QString path = toolTargetPath(call);
    if (running || failed || path.isEmpty() || !isEditToolName(call.name)) {
      fileCard_->hide();
      fileCardPath_.clear();
      return;
    }
    if (!QFileInfo(path).isAbsolute()) {
      const QString cwdPath = QDir::current().filePath(path);
      if (QFileInfo::exists(cwdPath)) path = cwdPath;
    }
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) {
      fileCard_->hide();
      fileCardPath_.clear();
      return;
    }
    const FileKind kind = classifyFile(path);
    // Cards cover documents, images, video/media and web pages created or
    // changed by the agent (plain source text stays in the diff/editor).
    if (kind == FileKind::Text || kind == FileKind::Json || kind == FileKind::Binary) {
      fileCard_->hide();
      fileCardPath_.clear();
      return;
    }
    fileCardPath_ = info.absoluteFilePath();
    fileCardName_->setText(info.fileName());
    fileCardMeta_->setText(QStringLiteral("%1 \u00b7 %2").arg(fileKindLabel(kind), humanFileSize(info.size())));
    if (kind == FileKind::Image) {
      QPixmap pix(path);
      if (!pix.isNull()) {
        fileCardThumb_->setPixmap(pix.scaled(44, 44, Qt::KeepAspectRatio, Qt::SmoothTransformation));
      } else {
        fileCardThumb_->setPixmap(iconPixmap(fileTypeIcon(path, false), 22, theme().primary));
      }
    } else {
      fileCardThumb_->setPixmap(iconPixmap(fileTypeIcon(path, false), 22, theme().primary));
    }
    fileCard_->show();
  }

  void refreshBody()
  {
    if (calls_.isEmpty() || !bodyWidget_) return;
    bool hasBody = false;
    if (bodyMode_ == BodyMode::Shell) {
      if (auto *card = static_cast<ShellCard *>(bodyWidget_)) card->setCall(calls_.first(), turnEnded_);
      hasBody = true;
    } else if (bodyMode_ == BodyMode::Diff) {
      QVector<DiffDisplayLine> lines;
      bool truncated = false;
      diffLinesForCall(calls_.first(), lines, &truncated);
      if (auto *view = static_cast<DiffBodyView *>(bodyWidget_)) view->setLines(lines, truncated);
      hasBody = !lines.isEmpty();
    } else {
      QString text;
      if (calls_.size() == 1) {
        bool diffMode = false;
        text = toolBodyText(calls_.first(), &diffMode);
      } else {
        QStringList parts;
        for (const ToolCall &call : calls_) {
          const QString path = diffPathOfCall(call);
          QString body = call.output;
          if (!path.isEmpty()) body = QStringLiteral("── %1 ──\n%2").arg(path, body);
          parts.append(body);
        }
        text = parts.join(QStringLiteral("\n\n"));
      }
      hasBody = !text.trimmed().isEmpty();
      if (auto *view = static_cast<CodeBodyView *>(bodyWidget_)) view->setContent(text, false);
    }
    hasBody_ = hasBody;
    setProperty("hasDiffBody", bodyMode_ == BodyMode::Diff && hasBody_);
    if (!hasBody_ && expanded_) setExpanded(false, false);
    if (bodyHost_) bodyHost_->setVisible(expanded_ && hasBody_);
    if (head_) head_->setChevronVisible(hasBody_);
  }

  ToolHead *head_ = nullptr;
  QLabel *thumb_ = nullptr;
  QString thumbPath_;
  QWidget *fileCard_ = nullptr;
  QLabel *fileCardThumb_ = nullptr;
  QLabel *fileCardName_ = nullptr;
  QLabel *fileCardMeta_ = nullptr;
  QPushButton *fileCardOpen_ = nullptr;
  QPushButton *fileCardFolder_ = nullptr;
  QString fileCardPath_;
  QWidget *bodyHost_ = nullptr;
  QWidget *bodyWidget_ = nullptr;
  QVector<ToolCall> calls_;
  QTimer *elapsedTimer_ = nullptr;
  qint64 elapsedStartedMs_ = 0;
  qint64 elapsedMs_ = 0;
  bool turnEnded_ = false;
  bool compact_ = false;
  bool isShell_ = false;
  bool expanded_ = false;
  bool defaultOpen_ = false;
  bool userToggled_ = false;
  bool initialized_ = false;
  bool hasBody_ = false;
  bool running_ = false;
  BodyMode bodyMode_ = BodyMode::None;
};

// ---------------------------------------------------------------- ThoughtRow
class DashRailBody : public QWidget {
public:
  explicit DashRailBody(QWidget *parent = nullptr) : QWidget(parent)
  {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    if (backdrop::active()) return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    QPen pen(theme().borderTertiary, 1.0);
    pen.setCapStyle(Qt::FlatCap);
    QVector<qreal> pattern;
    pattern << 2.0 << 2.0;
    pen.setDashPattern(pattern);
    p.setPen(pen);
    p.drawLine(QPointF(1.0, 0.0), QPointF(1.0, height()));
  }
};

class ThoughtHead : public RowHead {
public:
  explicit ThoughtHead(QWidget *parent = nullptr) : RowHead(parent)
  {
    setChevronHoverOnly(true);
  }
  void setTitle(const QString &title) { title_ = title; update(); }
  void setHeading(const QString &heading) { heading_ = heading; update(); }
  void setDuration(qint64 ms)
  {
    duration_ = ms;
    update();
  }
  void setStreaming(bool streaming)
  {
    streaming_ = streaming;
    setShimmer(streaming);
    update();
  }

protected:
  void paintHead(QPainter &p) override
  {
    const Theme &t = theme();
    const QFont titleFont = uiFont(13, QFont::Medium);
    const QFontMetricsF titleFm(titleFont);
    int right = width() - chevronReserve();
    const qreal titleW = titleFm.horizontalAdvance(title_);
    p.setFont(titleFont);
    if (streaming_) {
      paintShimmer(p, QRectF(0, 0, titleW + 2, height()), title_, t.textSecondary, t.textPrimary,
                   QDateTime::currentMSecsSinceEpoch());
    } else {
      p.setPen(t.textSecondary);
      p.drawText(QRectF(0, 0, titleW + 2, height()), Qt::AlignVCenter | Qt::AlignLeft, title_);
    }
    qreal x = titleW;
    if (!streaming_ && duration_ > 0) {
      const QFont hintFont = uiFont(12);
      const QFontMetricsF hintFm(hintFont);
      const QString hint = QStringLiteral(" · ") + formatDurationShort(duration_);
      p.setFont(hintFont);
      p.setPen(t.textMuted);
      p.drawText(QRectF(x, 0, hintFm.horizontalAdvance(hint) + 2, height()),
                 Qt::AlignVCenter | Qt::AlignLeft, hint);
      x += hintFm.horizontalAdvance(hint);
    } else if (streaming_ && !heading_.isEmpty()) {
      x += 10;
      const qreal avail = qMax<qreal>(0, right - 8 - x);
      if (avail > 16) {
        const QFont headFont = uiFont(13);
        const QFontMetricsF headFm(headFont);
        const QString shown = headFm.elidedText(heading_, Qt::ElideRight, avail);
        p.setFont(headFont);
        p.setPen(t.textSecondary);
        p.drawText(QRectF(x, 0, avail, height()), Qt::AlignVCenter | Qt::AlignLeft, shown);
      }
    }
  }

private:
  QString title_ = QStringLiteral("Thought");
  QString heading_;
  qint64 duration_ = 0;
  bool streaming_ = false;
};

class ThinkingPanel::ThoughtRow : public QWidget {
public:
  explicit ThoughtRow(QWidget *parent = nullptr) : QWidget(parent)
  {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    head_ = new ThoughtHead(this);
    head_->onClick = [this] {
      holdThreadScroll(this);
      setExpanded(!expanded_, true);
    };
    layout->addWidget(head_);
    body_ = new DashRailBody(this);
    auto *bodyLayout = new QHBoxLayout(body_);
    bodyLayout->setContentsMargins(20, 4, 0, 2);
    bodyLayout->setSpacing(0);
    view_ = new MarkdownStepView(true, 12, body_);
    bodyLayout->addWidget(view_, 1);
    body_->hide();
    layout->addWidget(body_);
  }

  bool isStreaming() const { return streaming_; }

  void setContent(const QString &text, bool streaming, qint64 durationMs)
  {
    if (text != text_) {
      text_ = text;
      view_->setMarkdown(text_);
      const QString heading = reasoningHeading(text_);
      head_->setHeading(heading);
      head_->setChevronVisible(!text_.trimmed().isEmpty());
    }
    if (durationMs > 0) passedDuration_ = durationMs;
    if (streaming_ != streaming) {
      streaming_ = streaming;
      head_->setStreaming(streaming_);
      if (streaming_) {
        startedMs_ = QDateTime::currentMSecsSinceEpoch();
        measured_ = 0;
      } else {
        if (startedMs_ > 0) measured_ = QDateTime::currentMSecsSinceEpoch() - startedMs_;
        startedMs_ = 0;
        view_->finalizeStreaming();
        if (openedWhileStreaming_) {
          openedWhileStreaming_ = false;
          setExpanded(false, true);
        }
      }
    }
    if (streaming_) {
      setProperty("rowKind", QStringLiteral("thought"));
      setProperty("rowTitle", QStringLiteral("Thinking"));
      setProperty("heading", reasoningHeading(text_));
      head_->setTitle(QStringLiteral("Thinking"));
    } else {
      const qint64 duration = passedDuration_ > 0 ? passedDuration_ : measured_;
      setProperty("rowKind", QStringLiteral("thought"));
      setProperty("rowTitle", QStringLiteral("Thought"));
      setProperty("rowDuration", duration);
      setProperty("heading", QString());
      head_->setTitle(QStringLiteral("Thought"));
      head_->setDuration(duration);
      head_->setHeading(QString());
    }
  }

private:
  void setExpanded(bool expanded, bool fromUser)
  {
    if (fromUser && streaming_ && expanded) openedWhileStreaming_ = true;
    if (!expanded) openedWhileStreaming_ = false;
    const bool wasExpanded = expanded_;
    expanded_ = expanded;
    head_->setOpen(expanded_);
    if (expanded_) {
      if (view_) view_->setVisible(true);
      if (fromUser && isVisible() && uiAnimationsEnabled() && !wasExpanded) {
        motion::animateBodyOpen(body_);
      } else if (!body_->isVisible()) {
        body_->setMaximumHeight(QWIDGETSIZE_MAX);
        body_->show();
      }
    } else {
      if (wasExpanded && isVisible() && uiAnimationsEnabled() && body_->isVisible()) {
        motion::animateBodyClose(body_);
      } else {
        body_->hide();
        body_->setMaximumHeight(QWIDGETSIZE_MAX);
      }
    }
  }

  ThoughtHead *head_ = nullptr;
  DashRailBody *body_ = nullptr;
  MarkdownStepView *view_ = nullptr;
  QString text_;
  qint64 passedDuration_ = 0;
  qint64 measured_ = 0;
  qint64 startedMs_ = 0;
  bool streaming_ = false;
  bool expanded_ = false;
  bool openedWhileStreaming_ = false;
};

// ---------------------------------------------------------------- GroupRow
class ThinkingPanel::GroupRow : public RowHead {
public:
  explicit GroupRow(QWidget *parent = nullptr) : RowHead(parent)
  {
    setChevronVisible(true);
  }

  std::function<void()> onToggled;

  void updateGroup(bool running, const QString &summary)
  {
    title_ = running ? QStringLiteral("Exploring") : QStringLiteral("Explored");
    summary_ = summary;
    if (!userToggled_) {
      const bool nextOpen = running;
      if (open_ != nextOpen) {
        open_ = nextOpen;
        animateChevronTo(open_ ? 90.0 : 0.0);
      }
    }
    setProperty("rowKind", QStringLiteral("group"));
    setProperty("rowTitle", title_);
    setProperty("groupSummary", summary_);
    setProperty("groupOpen", open_);
    update();
  }

  void toggleFromUser()
  {
    userToggled_ = true;
    userOpen_ = !open_;
    open_ = userOpen_;
    animateChevronTo(open_ ? 90.0 : 0.0);
    setProperty("groupOpen", open_);
    update();
    if (onToggled) onToggled();
  }

  bool isOpen() const { return open_; }

protected:
  void paintHead(QPainter &p) override
  {
    const Theme &t = theme();
    const QFont titleFont = uiFont(13, QFont::Medium);
    const QFont subFont = uiFont(13);
    const QFontMetricsF titleFm(titleFont);
    const QFontMetricsF subFm(subFont);
    int right = width() - chevronReserve();
    const qreal titleW = titleFm.horizontalAdvance(title_);
    p.setFont(titleFont);
    p.setPen(t.textSecondary);
    p.drawText(QRectF(0, 0, qMin<qreal>(titleW + 2, qMax(0, right)), height()),
               Qt::AlignVCenter | Qt::AlignLeft, title_);
    const qreal subX = titleW + 8;
    const qreal avail = right - 8 - subX;
    if (!summary_.isEmpty() && avail > 8) {
      const QString shown = subFm.elidedText(summary_, Qt::ElideRight, avail);
      p.setFont(subFont);
      p.setPen(t.textMuted);
      p.drawText(QRectF(subX, 0, avail, height()), Qt::AlignVCenter | Qt::AlignLeft, shown);
    }
  }

private:
  QString title_ = QStringLiteral("Explored");
  QString summary_;
  bool userToggled_ = false;
  bool userOpen_ = false;
};

// ---------------------------------------------------------------- Note / Retry
class ThinkingPanel::NoteStep : public QWidget {
public:
  explicit NoteStep(QWidget *parent = nullptr) : QWidget(parent)
  {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *layout = new QVBoxLayout(this);
    // 4px outer margin plus the panel's 16px row gap gives the 20px
    // text/activity separation from the layout rules.
    layout->setContentsMargins(0, 4, 0, 4);
    layout->setSpacing(0);
    view_ = new MarkdownStepView(false, 7, this);
    layout->addWidget(view_);
  }
  void setText(const QString &text) { view_->setMarkdown(text); }

private:
  MarkdownStepView *view_ = nullptr;
};

class ThinkingPanel::RetryStep : public QWidget {
public:
  explicit RetryStep(QWidget *parent = nullptr) : QWidget(parent)
  {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    repaintOnThemeChange(this);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(10, 8, 10, 8);
    layout->setSpacing(8);
    label_ = new QLabel(this);
    label_->setTextFormat(Qt::RichText);
    label_->setWordWrap(true);
    label_->setFont(uiFont(13));
    QPalette palette;
    palette.setColor(QPalette::WindowText, theme().textPrimary);
    label_->setPalette(palette);
    layout->addWidget(label_, 1);
  }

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

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (!backdrop::surface(this, painter, bounds, 9, backdrop::Level::Card)) {
      painter.setPen(QPen(t.alpha(t.warning, 0.40), 1));
      painter.setBrush(t.alpha(t.warning, 0.10));
      painter.drawRoundedRect(bounds, 9, 9);
    }
  }

private:
  QLabel *label_ = nullptr;
};

// ---- end helpers

// ---------------------------------------------------------------- WorkingLine
WorkingLine::WorkingLine(QWidget *parent) : QWidget(parent)
{
  setObjectName(QStringLiteral("workingLine"));
  setFixedHeight(36);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  orb_ = new LogoOrb(this);
  orb_->move(0, 8);
  repaintOnThemeChange(this);
  elapsedTimer_ = new QTimer(this);
  elapsedTimer_->setInterval(1000);
  connect(elapsedTimer_, &QTimer::timeout, this, [this] {
    if (!running_) return;
    if (startedMs_ <= 0) startedMs_ = QDateTime::currentMSecsSinceEpoch() - elapsed_;
    elapsed_ = qMax<qint64>(0, QDateTime::currentMSecsSinceEpoch() - startedMs_);
    update();
  });
  statusTimer_ = new QTimer(this);
  statusTimer_->setSingleShot(true);
  connect(statusTimer_, &QTimer::timeout, this, [this] { maybeApplyStatus(); });
  connect(&shimmerClock(), &ShimmerClock::tick, this, [this] {
    if (running_) update();
  });
  shownAt_ = QDateTime::currentMSecsSinceEpoch();
  setProperty("status", displayedStatus_);
}

QSize WorkingLine::sizeHint() const
{
  return QSize(200, 36);
}

void WorkingLine::setRunning(bool running)
{
  if (running_ == running) return;
  running_ = running;
  if (running) {
    startedMs_ = QDateTime::currentMSecsSinceEpoch() - elapsed_;
    orb_->setRunning(true);
    shimmerClock().setActive(this, isVisible());
  } else {
    orb_->setRunning(false);
    shimmerClock().setActive(this, false);
  }
  refreshTimers();
  update();
}

void WorkingLine::setElapsed(qint64 milliseconds)
{
  elapsed_ = qMax<qint64>(0, milliseconds);
  if (running_) startedMs_ = QDateTime::currentMSecsSinceEpoch() - elapsed_;
  update();
}

void WorkingLine::setHeading(const QString &heading)
{
  if (heading_ == heading) return;
  heading_ = heading;
  update();
}

void WorkingLine::setStatus(const QString &status)
{
  const QString candidate = status.isEmpty() ? QStringLiteral("Thinking") : status;
  if (candidate == displayedStatus_) {
    pendingStatus_.clear();
    if (statusTimer_) statusTimer_->stop();
    return;
  }
  if (candidate == pendingStatus_) return;
  pendingStatus_ = candidate;
  pendingSince_ = QDateTime::currentMSecsSinceEpoch();
  if (isVisible()) maybeApplyStatus();
}

void WorkingLine::scheduleStatusCheck()
{
  if (pendingStatus_.isEmpty() || !statusTimer_) return;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  const qint64 waitShown = qMax<qint64>(0, 500 - (now - shownAt_));
  const qint64 waitPending = qMax<qint64>(0, 250 - (now - pendingSince_));
  const qint64 delay = qMax(waitShown, waitPending);
  if (delay > 0) statusTimer_->start(int(delay));
  else maybeApplyStatus();
}

void WorkingLine::maybeApplyStatus()
{
  if (pendingStatus_.isEmpty() || pendingStatus_ == displayedStatus_) return;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  const qint64 waitShown = 500 - (now - shownAt_);
  const qint64 waitPending = 250 - (now - pendingSince_);
  if (waitShown > 0 || waitPending > 0) {
    statusTimer_->start(int(qMax(waitShown, waitPending)));
    return;
  }
  displayedStatus_ = pendingStatus_;
  pendingStatus_.clear();
  shownAt_ = now;
  setProperty("status", displayedStatus_);
  update();
}

void WorkingLine::refreshTimers()
{
  if (!elapsedTimer_) return;
  if (running_ && isVisible()) {
    if (!elapsedTimer_->isActive()) elapsedTimer_->start();
  } else {
    elapsedTimer_->stop();
  }
  if (!running_ || !isVisible()) {
    if (statusTimer_ && statusTimer_->isActive()) statusTimer_->stop();
  } else if (!pendingStatus_.isEmpty()) {
    scheduleStatusCheck();
  }
}

void WorkingLine::showEvent(QShowEvent *event)
{
  QWidget::showEvent(event);
  shownAt_ = QDateTime::currentMSecsSinceEpoch();
  if (running_) shimmerClock().setActive(this, true);
  refreshTimers();
}

void WorkingLine::hideEvent(QHideEvent *event)
{
  if (elapsedTimer_) elapsedTimer_->stop();
  if (statusTimer_) statusTimer_->stop();
  shimmerClock().setActive(this, false);
  QWidget::hideEvent(event);
}

void WorkingLine::resizeEvent(QResizeEvent *event)
{
  QWidget::resizeEvent(event);
  if (orb_) orb_->move(0, (height() - 20) / 2);
}

void WorkingLine::paintEvent(QPaintEvent *)
{
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  const QFont wordFont = uiFont(13, QFont::Medium);
  const QFont headingFont = uiFont(13);
  const QFont timeFont = uiFont(12);
  const QFontMetricsF wordFm(wordFont);
  const QFontMetricsF headingFm(headingFont);
  const QFontMetricsF timeFm(timeFont);
  const qreal wordW = wordFm.horizontalAdvance(displayedStatus_);
  const QString timeText = elapsed_ < 60000
      ? QStringLiteral("%1s").arg(elapsed_ / 1000)
      : QStringLiteral("%1m %2s").arg(elapsed_ / 60000).arg((elapsed_ / 1000) % 60);
  const QString timeSuffix = QStringLiteral("· ") + timeText;
  const qreal timeW = timeFm.horizontalAdvance(timeSuffix);

  qreal x = 28.0;
  p.setFont(wordFont);
  if (running_) {
    paintShimmer(p, QRectF(x, 0, wordW + 2, height()), displayedStatus_, t.textSecondary,
                 t.textPrimary, QDateTime::currentMSecsSinceEpoch());
  } else {
    p.setPen(t.textSecondary);
    p.drawText(QRectF(x, 0, wordW + 2, height()), Qt::AlignVCenter | Qt::AlignLeft, displayedStatus_);
  }
  x += wordW;
  const qreal avail = qMax<qreal>(0.0, width() - x - timeW - 16);
  if (!heading_.isEmpty() && avail > 20) {
    x += 10;
    const QFontMetricsF hf(headingFont);
    const QString shown = hf.elidedText(heading_, Qt::ElideRight, avail);
    p.setFont(headingFont);
    p.setPen(t.textSecondary);
    p.drawText(QRectF(x, 0, avail, height()), Qt::AlignVCenter | Qt::AlignLeft, shown);
    x += hf.horizontalAdvance(shown) + 8;
  } else {
    x += 8;
  }
  p.setFont(timeFont);
  p.setPen(t.textMuted);
  p.drawText(QRectF(x, 0, timeW + 2, height()), Qt::AlignVCenter | Qt::AlignLeft, timeSuffix);
  Q_UNUSED(timeW);
}

// ---------------------------------------------------------------- ThinkingPanel
ThinkingPanel::ThinkingPanel(QWidget *parent) : QWidget(parent)
{
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  repaintOnThemeChange(this);
  auto *layout = new QVBoxLayout(this);
  const auto syncMargins = [layout] {
    if (backdrop::active()) layout->setContentsMargins(12, 10, 12, 10);
    else layout->setContentsMargins(0, 0, 0, 0);
  };
  syncMargins();
  connect(&ThemeManager::instance(), &ThemeManager::changed, this, syncMargins);
  layout->setSpacing(0);
  browserBanner_ = new QWidget(this);
  browserBanner_->setObjectName(QStringLiteral("browserUseMarker"));
  auto *bannerLayout = new QHBoxLayout(browserBanner_);
  bannerLayout->setContentsMargins(8, 5, 8, 5);
  bannerLayout->setSpacing(8);
  browserLabel_ = new QLabel(QStringLiteral("Agent is using the browser"), browserBanner_);
  browserLabel_->setFont(uiFont(11, QFont::Medium));
  bannerLayout->addWidget(browserLabel_, 1);
  browserStop_ = new QPushButton(QStringLiteral("Stop"), browserBanner_);
  browserStop_->setObjectName(QStringLiteral("browserStopButton"));
  browserStop_->setCursor(Qt::PointingHandCursor);
  connect(browserStop_, &QPushButton::clicked, this, [this] {
    if (onStopBrowser) onStopBrowser();
    browserBanner_->hide();
  });
  bannerLayout->addWidget(browserStop_);
  browserBanner_->hide();
  layout->addWidget(browserBanner_);
  stepsHost_ = new QWidget(this);
  stepsLayout_ = new QVBoxLayout(stepsHost_);
  stepsLayout_->setContentsMargins(0, 0, 0, 0);
  stepsLayout_->setSpacing(16);
  layout->addWidget(stepsHost_);
}

void ThinkingPanel::updateBrowserBanner()
{
  if (!browserBanner_) return;
  bool active = false;
  if (running_) {
    for (const ToolCall &tool : lastTools_) {
      if (tool.status == QStringLiteral("running")
          && (tool.name.startsWith(QStringLiteral("preview_"))
              || (tool.name.startsWith(QStringLiteral("app_"))
                  && tool.name != QStringLiteral("app_list") && tool.name != QStringLiteral("app_logs")))) {
        active = true;
        break;
      }
    }
  }
  browserBanner_->setVisible(active);
  setProperty("browserActive", active);
}

void ThinkingPanel::paintEvent(QPaintEvent *)
{
  if (!backdrop::active()) return;
  QPainter p(this);
  backdrop::paintGlass(this, p, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 95);
}

QSize ThinkingPanel::sizeHint() const
{
  return QWidget::sizeHint();
}

void ThinkingPanel::setElapsed(qint64 milliseconds) { elapsed_ = milliseconds; }
void ThinkingPanel::tick() {}

void ThinkingPanel::setTimelineDetail(const QString &mode)
{
  setTimelineDetailMode(mode);
  reconcile(lastParts_, lastTools_);
}

void ThinkingPanel::hideEvent(QHideEvent *event)
{
  QWidget::hideEvent(event);
}

void ThinkingPanel::showEvent(QShowEvent *event)
{
  QWidget::showEvent(event);
}

void ThinkingPanel::setRunning(bool running)
{
  if (running_ == running) return;
  running_ = running;
  reconcile(lastParts_, lastTools_);
  updateBrowserBanner();
}

void ThinkingPanel::setSteps(const QVector<ThinkingPart> &parts, const QVector<ToolCall> &tools)
{
  lastParts_ = parts;
  lastTools_ = tools;
  reconcile(parts, tools);
  hasSteps_ = !parts.isEmpty();
  updateBrowserBanner();
  setVisible(!parts.isEmpty() || running_);
}

void ThinkingPanel::updateTool(const ToolCall &tool)
{
  for (ToolCall &existing : lastTools_) {
    if (existing.id == tool.id) { existing = tool; break; }
  }
  if (auto *row = toolByCallId_.value(tool.id)) row->updateSingleCall(tool);
  updateBrowserBanner();
}

void ThinkingPanel::appendToolOutput(const QString &callId, const QString &chunk)
{
  if (auto *row = toolByCallId_.value(callId)) row->appendOutput(chunk);
}

QWidget *ThinkingPanel::rowForItemKey(const QString &key) const
{
  if (key.startsWith(QStringLiteral("thought:"))) return thoughtNodes_.value(key);
  if (key.startsWith(QStringLiteral("tool:"))) return toolNodes_.value(key);
  if (key.startsWith(QStringLiteral("note:"))) return noteNodes_.value(key);
  if (key.startsWith(QStringLiteral("retry:"))) return retryNodes_.value(key);
  return nullptr;
}

void ThinkingPanel::reconcile(const QVector<ThinkingPart> &parts, const QVector<ToolCall> &tools)
{
  struct Item {
    enum Kind { Thought, Tool, Note, Retry };
    Kind kind = Thought;
    QString key;
    QString text;
    QVector<ToolCall> calls;
    int attempt = 1;
    QString message;
    qint64 delayMs = 0;
    qint64 durationMs = 0;
  };

  QHash<QString, ToolCall> toolMap;
  for (const ToolCall &tool : tools) toolMap.insert(tool.id, tool);

  QVector<Item> items;
  QSet<QString> seenToolIds;
  int reasoningIndex = 0, noteIndex = 0, retryIndex = 0;
  for (const ThinkingPart &part : parts) {
    if (part.kind == ThinkingPart::Reasoning) {
      if (!items.isEmpty() && items.last().kind == Item::Thought) {
        Item &last = items.last();
        if (!part.text.isEmpty()) {
          if (!last.text.isEmpty() && !last.text.endsWith(QStringLiteral("\n\n")))
            last.text += QStringLiteral("\n\n");
          last.text += part.text;
        }
        if (part.durationMs > last.durationMs) last.durationMs = part.durationMs;
      } else {
        Item item;
        item.kind = Item::Thought;
        item.key = QStringLiteral("thought:") + QString::number(reasoningIndex++);
        item.text = part.text;
        item.durationMs = part.durationMs;
        items.append(item);
      }
    } else if (part.kind == ThinkingPart::Note) {
      if (!items.isEmpty() && items.last().kind == Item::Note) {
        Item &last = items.last();
        if (!last.text.isEmpty() && !last.text.endsWith(QStringLiteral("\n\n")))
          last.text += QStringLiteral("\n\n");
        last.text += part.text;
      } else {
        Item item;
        item.kind = Item::Note;
        item.key = QStringLiteral("note:") + QString::number(noteIndex++);
        item.text = part.text;
        items.append(item);
      }
    } else if (part.kind == ThinkingPart::Retry) {
      Item item;
      item.kind = Item::Retry;
      item.key = QStringLiteral("retry:") + QString::number(retryIndex++);
      item.attempt = part.attempt;
      item.message = part.message;
      item.delayMs = part.delayMs;
      items.append(item);
    } else {
      const auto it = toolMap.constFind(part.toolId);
      if (it == toolMap.constEnd()) continue;
      const ToolCall &tool = it.value();
      if (seenToolIds.contains(tool.id)) continue;
      seenToolIds.insert(tool.id);
      if (isReadFileTool(tool.name) && !items.isEmpty() && items.last().kind == Item::Tool
          && items.last().key.startsWith(QStringLiteral("tool:"))
          && isReadFileTool(items.last().calls.first().name)) {
        items.last().calls.append(tool);
      } else {
        Item item;
        item.kind = Item::Tool;
        item.key = QStringLiteral("tool:") + tool.id;
        item.calls.append(tool);
        items.append(item);
      }
    }
  }
  // Merge consecutive read rows after another read row if they are adjacent
  // in the processed list (handles multiple read parts in a row).
  {
    QVector<Item> merged;
    for (const Item &item : items) {
      if (item.kind == Item::Tool && item.calls.size() == 1
          && isReadFileTool(item.calls.first().name) && !merged.isEmpty()
          && merged.last().kind == Item::Tool && merged.last().key.startsWith(QStringLiteral("tool:"))
          && isReadFileTool(merged.last().calls.first().name)) {
        merged.last().calls.append(item.calls.first());
      } else {
        merged.append(item);
      }
    }
    items = merged;
  }

  const bool compact = timelineDetailMode() == QStringLiteral("compact");
  QSet<QString> wantedThought, wantedTool, wantedNote, wantedRetry;
  QVector<QWidget *> itemWidgets;
  itemWidgets.reserve(items.size());
  toolByCallId_.clear();

  const bool lastThoughtStreaming = running_ && !items.isEmpty()
      && items.last().kind == Item::Thought;

  for (int i = 0; i < items.size(); ++i) {
    const Item &item = items[i];
    QWidget *widget = nullptr;
    if (item.kind == Item::Thought) {
      wantedThought.insert(item.key);
      ThoughtRow *row = thoughtNodes_.value(item.key, nullptr);
      if (!row) {
        row = new ThoughtRow(stepsHost_);
        thoughtNodes_.insert(item.key, row);
      }
      const bool streaming = lastThoughtStreaming && i == items.size() - 1;
      row->setContent(item.text, streaming, item.durationMs);
      widget = row;
    } else if (item.kind == Item::Note) {
      wantedNote.insert(item.key);
      NoteStep *row = noteNodes_.value(item.key, nullptr);
      if (!row) {
        row = new NoteStep(stepsHost_);
        noteNodes_.insert(item.key, row);
      }
      row->setText(item.text);
      widget = row;
    } else if (item.kind == Item::Retry) {
      wantedRetry.insert(item.key);
      RetryStep *row = retryNodes_.value(item.key, nullptr);
      if (!row) {
        row = new RetryStep(stepsHost_);
        retryNodes_.insert(item.key, row);
      }
      row->setRetry(item.attempt, item.message, item.delayMs);
      widget = row;
    } else {
      wantedTool.insert(item.key);
      ToolRow *row = toolNodes_.value(item.key, nullptr);
      if (!row) {
        row = new ToolRow(stepsHost_);
        row->onOpenSubagent = [this](const QString &childId) {
          if (onOpenSubagent) onOpenSubagent(childId);
        };
        row->onOpenFile = [this](const QString &path) {
          if (onOpenFile) onOpenFile(path);
        };
        toolNodes_.insert(item.key, row);
      }
      // Shell rows stay collapsed by default; edit rows still open in
      // detailed mode (compact groups start collapsed).
      const bool defaultOpen = !compact && isEditToolName(item.calls.first().name);
      row->setCalls(item.calls, !running_, defaultOpen, compact);
      for (const ToolCall &call : item.calls) toolByCallId_.insert(call.id, row);
      widget = row;
    }
    itemWidgets.append(widget);
  }

  // Delete stale rows.
  const auto prune = [](auto &map, const QSet<QString> &wanted) {
    for (auto it = map.begin(); it != map.end();) {
      if (!wanted.contains(it.key())) {
        it.value()->hide();
        it.value()->deleteLater();
        it = map.erase(it);
      } else {
        ++it;
      }
    }
  };
  prune(thoughtNodes_, wantedThought);
  prune(toolNodes_, wantedTool);
  prune(noteNodes_, wantedNote);
  prune(retryNodes_, wantedRetry);

  // Grouping.
  struct Entry {
    QWidget *widget = nullptr;
    int itemIndex = -1;
    QString groupKey;
    bool groupHead = false;
  };
  QVector<Entry> entries;
  QSet<QString> wantedGroups;
  QHash<QString, bool> groupOpen;
  QHash<QString, QStringList> groupMembers; // groupKey -> item keys? we use itemIndex->widget

  const auto canGroup = [compact](const Item &item) {
    if (item.kind == Item::Note || item.kind == Item::Retry) return false;
    if (item.kind == Item::Thought) return true;
    if (item.calls.isEmpty()) return false;
    if (compact) return true;
    return isGroupableDetailed(item.calls.first().name);
  };
  const auto groupSummary = [](const QVector<Item> &all, int start, int end) {
    int reads = 0, searches = 0, edits = 0, shells = 0, others = 0, thoughts = 0;
    for (int k = start; k < end; ++k) {
      const Item &it = all[k];
      if (it.kind == Item::Thought) { ++thoughts; continue; }
      for (const ToolCall &call : it.calls) {
        if (readToolNames().contains(call.name)) ++reads;
        else if (isSearchTool(call.name)) ++searches;
        else if (isEditToolName(call.name)) ++edits;
        else if (isShellToolName(call.name)) ++shells;
        else ++others;
      }
    }
    QStringList parts;
    if (reads) parts << plural(reads, QStringLiteral("read"), QStringLiteral("reads"));
    if (searches) parts << plural(searches, QStringLiteral("search"), QStringLiteral("searches"));
    if (edits) parts << plural(edits, QStringLiteral("edit"), QStringLiteral("edits"));
    if (shells) parts << plural(shells, QStringLiteral("shell"), QStringLiteral("shells"));
    if (others) parts << plural(others, QStringLiteral("tool"), QStringLiteral("tools"));
    if (thoughts) parts << plural(thoughts, QStringLiteral("thought"), QStringLiteral("thoughts"));
    return parts.join(QStringLiteral(" · "));
  };

  int i = 0;
  while (i < items.size()) {
    if (!canGroup(items[i])) {
      entries.append({itemWidgets[i], i, QString(), false});
      ++i;
      continue;
    }
    const int start = i;
    while (i < items.size() && canGroup(items[i])) ++i;
    const int end = i;
    const bool makeGroup = compact || (end - start) > 1;
    if (!makeGroup) {
      entries.append({itemWidgets[start], start, QString(), false});
      continue;
    }
    const QString key = QStringLiteral("group:") + (compact ? QStringLiteral("c:") : QStringLiteral("d:"))
        + items[start].key;
    wantedGroups.insert(key);
    GroupRow *group = groupNodes_.value(key, nullptr);
    const bool isNew = group == nullptr;
    if (isNew) {
      group = new GroupRow(stepsHost_);
      group->onClick = [this, key] {
        if (auto *g = groupNodes_.value(key)) {
          holdThreadScroll(g);
          g->toggleFromUser();
          reconcile(lastParts_, lastTools_);
        }
      };
      groupNodes_.insert(key, group);
    }
    bool runningGroup = false;
    for (int k = start; k < end; ++k) {
      if (items[k].kind == Item::Thought) {
        if (lastThoughtStreaming && k == end - 1) runningGroup = true;
      } else {
        for (const ToolCall &call : items[k].calls) {
          if (call.status == QStringLiteral("running")) runningGroup = true;
        }
      }
    }
    if (!running_) runningGroup = false;
    group->updateGroup(runningGroup, groupSummary(items, start, end));
    groupOpen.insert(key, group->isOpen());
    entries.append({group, start, key, true});
    for (int k = start; k < end; ++k) {
      entries.append({itemWidgets[k], k, key, false});
    }
  }
  // Remove stale groups.
  for (auto it = groupNodes_.begin(); it != groupNodes_.end();) {
    if (!wantedGroups.contains(it.key())) {
      it.value()->hide();
      it.value()->deleteLater();
      it = groupNodes_.erase(it);
    } else {
      ++it;
    }
  }

  // Visibility and layout order.
  QVector<QWidget *> desired;
  QVector<QWidget *> appeared;
  desired.reserve(entries.size());
  for (const Entry &entry : entries) {
    if (!entry.widget) continue;
    const bool wasVisible = entry.widget->isVisible();
    if (entry.groupHead) {
      entry.widget->setVisible(true);
    } else if (!entry.groupKey.isEmpty()) {
      const bool open = groupOpen.value(entry.groupKey, false);
      entry.widget->setVisible(open);
    } else {
      entry.widget->setVisible(true);
    }
    if (running_ && !wasVisible && entry.widget->isVisible()) appeared.append(entry.widget);
    desired.append(entry.widget);
  }
  QSet<QWidget *> desiredSet;
  for (QWidget *w : desired) desiredSet.insert(w);
  for (int idx = stepsLayout_->count() - 1; idx >= 0; --idx) {
    QWidget *w = stepsLayout_->itemAt(idx)->widget();
    if (!w || !desiredSet.contains(w)) {
      QLayoutItem *taken = stepsLayout_->takeAt(idx);
      delete taken;
    }
  }
  for (int idx = 0; idx < desired.size(); ++idx) {
    QWidget *w = desired[idx];
    const int current = stepsLayout_->indexOf(w);
    if (current == idx) continue;
    if (current >= 0) {
      QLayoutItem *taken = stepsLayout_->takeAt(current);
      delete taken;
    }
    stepsLayout_->insertWidget(idx, w);
  }
  rowOrder_.clear();
  for (const Item &item : items) rowOrder_.append(item.key);
  groupOrder_.clear();
  for (const QString &key : wantedGroups) groupOrder_.append(key);
  for (QWidget *row : appeared) motion::animateRowIn(row);
  updateGeometry();
}

} // namespace lazycoder
