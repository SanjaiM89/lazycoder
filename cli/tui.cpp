#include "tui.h"

#include "agent/skills.h"
#include "catalog.h"
#include "cliapp.h"
#include "core/tokens.h"
#include "pickeritems.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcessEnvironment>
#include <QRegularExpression>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace lazycoder {
namespace {

enum Style {
  ST_DEFAULT = 0,
  ST_PRIMARY,
  ST_ACCENT,
  ST_TEXT,
  ST_SECONDARY,
  ST_TERTIARY,
  ST_MUTED,
  ST_DANGER,
  ST_SUCCESS,
  ST_WARNING,
  ST_CODE,
  ST_HEADING,
  ST_BOLD,
  ST_USER,
  ST_SELECTED,
  ST_ITALIC_DIM,
};

bool colorsOff()
{
  static const bool off = !cliStdoutIsTty() || qEnvironmentVariableIsSet("NO_COLOR")
      || qEnvironmentVariable("TERM") == QStringLiteral("dumb");
  return off;
}

QString rgbEscape(const QString &hex, int layer)
{
  // "#rrggbb" -> "38;2;r;g;b" (layer 38 fg / 48 bg)
  if (hex.size() != 7 || hex.at(0) != QLatin1Char('#')) return QString();
  const int r = hex.mid(1, 2).toInt(nullptr, 16);
  const int g = hex.mid(3, 2).toInt(nullptr, 16);
  const int b = hex.mid(5, 2).toInt(nullptr, 16);
  return QStringLiteral("%1;2;%2;%3;%4").arg(layer).arg(r).arg(g).arg(b);
}

int nextCodePoint(const QString &text, int index)
{
  if (index >= text.size()) return text.size();
  const QChar ch = text.at(index);
  if (ch.isHighSurrogate() && index + 1 < text.size() && text.at(index + 1).isLowSurrogate()) {
    return index + 2;
  }
  return index + 1;
}

int prevCodePoint(const QString &text, int index)
{
  if (index <= 0) return 0;
  if (index >= 2 && text.at(index - 1).isLowSurrogate() && text.at(index - 2).isHighSurrogate()) {
    return index - 2;
  }
  return index - 1;
}

char32_t codePointAt(const QString &text, int index)
{
  const QChar ch = text.at(index);
  if (ch.isHighSurrogate() && index + 1 < text.size() && text.at(index + 1).isLowSurrogate()) {
    return 0x10000 + ((char32_t(ch.unicode()) - 0xD800) << 10)
        + (char32_t(text.at(index + 1).unicode()) - 0xDC00);
  }
  return ch.unicode();
}

QString formatElapsed(qint64 ms)
{
  const qint64 seconds = ms / 1000;
  if (seconds < 60) return QStringLiteral("%1s").arg(seconds);
  return QStringLiteral("%1m%2s").arg(seconds / 60).arg(seconds % 60, 2, 10, QLatin1Char('0'));
}

QString toolVerb(const QString &name)
{
  if (name == QStringLiteral("read_file")) return QStringLiteral("Read");
  if (name == QStringLiteral("write_file")) return QStringLiteral("Write");
  if (name == QStringLiteral("edit_file")) return QStringLiteral("Edit");
  if (name == QStringLiteral("run_command")) return QStringLiteral("Run");
  if (name == QStringLiteral("search_files")) return QStringLiteral("Search");
  if (name == QStringLiteral("glob_files")) return QStringLiteral("Glob");
  if (name == QStringLiteral("list_files") || name == QStringLiteral("list_directory"))
    return QStringLiteral("List");
  if (name == QStringLiteral("question")) return QStringLiteral("Ask");
  if (name == QStringLiteral("todo_write")) return QStringLiteral("Todos");
  if (name == QStringLiteral("task")) return QStringLiteral("Subagent");
  if (name == QStringLiteral("skill")) return QStringLiteral("Skill");
  if (name == QStringLiteral("exit_plan")) return QStringLiteral("Plan");
  if (name == QStringLiteral("create_goal") || name == QStringLiteral("set_goal"))
    return QStringLiteral("Goal");
  if (name.startsWith(QStringLiteral("docker_"))) return QStringLiteral("Docker");
  if (name.startsWith(QStringLiteral("preview_"))) return QStringLiteral("Preview");
  if (name.startsWith(QStringLiteral("background_process"))) return QStringLiteral("Background");
  if (name.startsWith(QStringLiteral("memory_"))) return QStringLiteral("Memory");
  return name;
}

QString displayTail(const QString &text, int maxChars)
{
  if (text.size() <= maxChars) return text;
  const int tail = maxChars - 200;
  int start = text.size() - tail;
  while (start < text.size() && text.at(start).isLowSurrogate()) ++start;
  return QStringLiteral("… earlier output scrolled off (still stored in the session)\n")
      + text.mid(start);
}

} // namespace

CliTui::CliTui(CliApp *app, const CliOptions &options, QObject *parent)
    : QObject(parent), app_(app), opts_(options)
{
}

CliTui::~CliTui()
{
  restoreTerminal();
}

CliTui::Palette CliTui::palette() const
{
  Palette p;
  if (app_ && app_->settings().theme == QStringLiteral("quantum-light")) {
    p.light = true;
    p.primary = QStringLiteral("#7c3aed");
    p.accent = QStringLiteral("#7c3aed");
    p.text = QStringLiteral("#17181c");
    p.secondary = QStringLiteral("#55565f");
    p.tertiary = QStringLiteral("#76777f");
    p.muted = QStringLiteral("#a3a3ad");
    p.border = QStringLiteral("#d8d8de");
    p.bg = QStringLiteral("#f4f4f6");
    p.danger = QStringLiteral("#e11d48");
    p.success = QStringLiteral("#059669");
    p.warning = QStringLiteral("#b45309");
    p.codeBg = QStringLiteral("#ececf0");
  } else {
    // LazyCoder quantum-dark: charcoal + void violet (theme.cpp).
    p.primary = QStringLiteral("#8b5cf6");
    p.accent = QStringLiteral("#a78bfa");
    p.text = QStringLiteral("#f4f4f6");
    p.secondary = QStringLiteral("#b9b9c2");
    p.tertiary = QStringLiteral("#8e8e99");
    p.muted = QStringLiteral("#6d6d78");
    p.border = QStringLiteral("#33343c");
    p.bg = QStringLiteral("#17181c");
    p.danger = QStringLiteral("#fb7185");
    p.success = QStringLiteral("#34d399");
    p.warning = QStringLiteral("#fbbf24");
    p.codeBg = QStringLiteral("#141519");
  }
  return p;
}

QString CliTui::sgrFor(int style) const
{
  if (colorsOff()) return QString();
  const Palette p = palette();
  QString attrs;
  QString fg;
  QString bg;
  bool bold = false;
  bool italic = false;
  switch (style) {
  case ST_PRIMARY: fg = p.primary; bold = true; break;
  case ST_ACCENT: fg = p.accent; break;
  case ST_TEXT: fg = p.text; break;
  case ST_SECONDARY: fg = p.secondary; break;
  case ST_TERTIARY: fg = p.tertiary; break;
  case ST_MUTED: fg = p.muted; break;
  case ST_DANGER: fg = p.danger; bold = true; break;
  case ST_SUCCESS: fg = p.success; break;
  case ST_WARNING: fg = p.warning; break;
  case ST_CODE: fg = p.accent; bg = p.codeBg; break;
  case ST_HEADING: fg = p.primary; bold = true; break;
  case ST_BOLD: fg = p.text; bold = true; break;
  case ST_USER: fg = p.text; bold = true; break;
  case ST_SELECTED: fg = QStringLiteral("#ffffff"); bg = p.primary; bold = true; break;
  case ST_ITALIC_DIM: fg = p.tertiary; italic = true; break;
  default: return QString();
  }
  attrs = bold ? QStringLiteral("1;") : QString();
  if (italic) attrs += QStringLiteral("3;");
  attrs += rgbEscape(fg, 38);
  if (!bg.isEmpty()) attrs += QLatin1Char(';') + rgbEscape(bg, 48);
  return QStringLiteral("\x1b[%1m").arg(attrs);
}

CliLine CliTui::styledLine(const QString &text, int style) const
{
  return Line{Seg{text, sgrFor(style)}};
}

QString CliTui::toolArgsSummary(const ToolCall &call) const
{
  const QJsonObject &input = call.input;
  const QString path = input.value(QStringLiteral("path")).toString();
  if (!path.isEmpty()) return path;
  const QString command = input.value(QStringLiteral("command")).toString();
  if (!command.isEmpty()) return command.simplified().left(70);
  const QString pattern = input.value(QStringLiteral("pattern")).toString();
  const QString query = input.value(QStringLiteral("query")).toString();
  if (!pattern.isEmpty()) return pattern;
  if (!query.isEmpty()) return query.left(70);
  const QString url = input.value(QStringLiteral("url")).toString();
  if (!url.isEmpty()) return url;
  return QString();
}

// ------------------------------------------------------------------ lifecycle

void CliTui::start()
{
  if (started_) return;
  started_ = true;
  terminal_.enterRaw();
  cliWriteStdout(QStringLiteral("\x1b[?1049h\x1b[?25l\x1b[?2004h\x1b[?1000h\x1b[?1006h\x1b[2J\x1b[H"));
  lastSize_ = terminal_.screenSize();

#ifndef Q_OS_WIN
  // QSocketNotifier cannot watch console stdin on Windows (and
  // STDIN_FILENO doesn't exist in MSVC). Until a ReadConsoleInput pump
  // lands, the Windows TUI renders but takes no keyboard input; print
  // mode (-p) is unaffected. All stdinNotifier_ uses null-check.
  stdinNotifier_ = new QSocketNotifier(STDIN_FILENO, QSocketNotifier::Read, this);
  connect(stdinNotifier_, &QSocketNotifier::activated, this, &CliTui::onStdinReady);
#endif

  escapeTimer_ = new QTimer(this);
  escapeTimer_->setSingleShot(true);
  escapeTimer_->setInterval(120);
  connect(escapeTimer_, &QTimer::timeout, this, [this] {
    for (const KeyEvent &event : decoder_.flushPending()) handleKey(event);
  });

  tick_ = new QTimer(this);
  tick_->setInterval(100);
  connect(tick_, &QTimer::timeout, this, [this] {
    pollResize();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const bool running = app_->isRunning();
    if ((dirty_ && now - lastRenderMs_ >= 50) || (running && now - lastRenderMs_ >= 240)
        || (now < toastUntilMs_ && now - lastRenderMs_ >= 240)) {
      renderNow();
    }
  });
  tick_->start();

  connect(app_, &CliApp::transcriptChanged, this, [this] { dirty_ = true; });
  connect(app_, &CliApp::stateChanged, this, [this] { dirty_ = true; });
  connect(app_, &CliApp::pendingChanged, this, [this] {
    // (Re)initialise the question wizard when a new question arrives.
    if (app_->hasPendingQuestion() && !questionActive_) {
      questionList_.clear();
      for (const QJsonValue &value : app_->pendingQuestion().questions) {
        questionList_.append(value.toObject());
      }
      questionIndex_ = 0;
      questionCursor_ = 0;
      questionSelections_.clear();
      questionCustoms_.clear();
      questionActive_ = true;
    }
    if (!app_->hasPendingQuestion()) questionActive_ = false;
    if (!app_->hasPendingPlan()) {
      planFeedbackMode_ = false;
      planFeedback_.clear();
    }
    dirty_ = true;
  });
  connect(app_, &CliApp::sessionOpened, this, [this](const QString &) {
    blockCache_.clear();
    pinned_ = true;
    scrollFromBottom_ = 0;
    dirty_ = true;
  });
  connect(app_, &CliApp::toast, this, [this](const QString &message, bool error) {
    toastUi(message, error);
  });
  connect(app_, &CliApp::signInUrlReady, this, [this](const QUrl &url) {
    toastUi(QStringLiteral("LazyChat sign-in opened in your browser (check the tab)"), false);
    app_->noteSystem(QStringLiteral("Sign in to LazyChat: %1").arg(url.toString()));
    (void)cliTryOpenBrowser(url);
  });
  connect(app_, &CliApp::usageReady, this, [this](const QString &text) { app_->noteSystem(text); });
  connect(app_, &CliApp::catalogChanged, this, [this] {
    if (overlay_ == Overlay::Picker) {
      const int selected = pickerSelected_;
      pickerGroups_ = pickerKind_ == PickerKind::Model ? cliModelGroups(*app_)
          : pickerKind_ == PickerKind::Effort ? cliEffortGroups(*app_)
          : pickerKind_ == PickerKind::Session ? cliSessionGroups(*app_)
                                                : cliPermissionGroups(*app_);
      pickerSelected_ = qMin(selected, 100000);
      rebuildPickerFlat();
    }
    dirty_ = true;
  });
  connect(app_, &CliApp::signedInChanged, this, [this] { dirty_ = true; });

  app_->startDeferred();
  renderNow();

  if (!opts_.prompt.isEmpty()) {
    editor_ = opts_.prompt;
    cursor_ = editor_.size();
    submitEditor();
  }
}

void CliTui::restoreTerminal()
{
  if (!started_ || finished_) {
    if (started_) terminal_.leaveRaw();
    return;
  }
  cliWriteStdout(QStringLiteral("\x1b[?1006l\x1b[?1000l\x1b[?2004l\x1b[?25h\x1b[?1049l"));
  terminal_.leaveRaw();
}

void CliTui::finish(int code)
{
  if (finished_) return;
  finished_ = true;
  exitCode_ = code;
  restoreTerminal();
  QCoreApplication::exit(code);
}

void CliTui::pollResize()
{
  const QSize size = terminal_.screenSize();
  if (size != lastSize_ && size.width() > 0 && size.height() > 0) {
    const bool grew = size.width() != lastSize_.width();
    lastSize_ = size;
    dirty_ = true;
    if (grew) cliWriteStdout(QStringLiteral("\x1b[2J"));
  }
}

void CliTui::toastUi(const QString &message, bool error)
{
  toastText_ = message;
  toastError_ = error;
  toastUntilMs_ = QDateTime::currentMSecsSinceEpoch() + 4000;
  dirty_ = true;
}

// -------------------------------------------------------------------- rendering

namespace {

CliLine padLine(const CliLine &line, int width)
{
  int plain = 0;
  for (const auto &seg : line) plain += cliTextWidth(seg.text);
  CliLine out = line;
  if (plain < width) out.append(CliSeg{QString(width - plain, QLatin1Char(' ')), QString()});
  return out;
}

QString lineToAnsi(const CliLine &line)
{
  QString out;
  for (const auto &seg : line) {
    if (seg.sgr.isEmpty()) out += seg.text;
    else out += seg.sgr + seg.text + QStringLiteral("\x1b[0m");
  }
  return out;
}

int lineWidth(const CliLine &line)
{
  int width = 0;
  for (const auto &seg : line) width += cliTextWidth(seg.text);
  return width;
}

// Word-wrap styled segments (words keep their style; spaces are tokens too).
QVector<CliLine> wrapSegments(const QVector<CliSeg> &segments, int width, int indent)
{
  struct Word {
    QString text;
    QString sgr;
    bool space = false;
  };
  QVector<Word> words;
  for (const auto &seg : segments) {
    int start = 0;
    for (int i = 0; i <= seg.text.size(); ++i) {
      if (i == seg.text.size() || seg.text.at(i) == QLatin1Char(' ')) {
        if (i > start) words.append(Word{seg.text.mid(start, i - start), seg.sgr, false});
        if (i < seg.text.size()) words.append(Word{QStringLiteral(" "), seg.sgr, true});
        start = i + 1;
      }
    }
  }
  QVector<CliLine> lines;
  CliLine current;
  int currentWidth = indent;
  const auto flush = [&] {
    lines.append(current);
    current.clear();
    currentWidth = indent;
  };
  for (const Word &word : words) {
    const int wordWidth = cliTextWidth(word.text);
    if (word.space) {
      if (currentWidth + 1 <= width && !current.isEmpty()) {
        current.append(CliSeg{word.text, word.sgr});
        currentWidth += 1;
      }
      continue;
    }
    if (!current.isEmpty() && currentWidth + wordWidth > width) flush();
    if (wordWidth <= width - indent) {
      current.append(CliSeg{word.text, word.sgr});
      currentWidth += wordWidth;
      continue;
    }
    // Hard-break long words.
    int segmentWidth = 0;
    QString chunk;
    for (int i = 0; i < word.text.size();) {
      const char32_t cp = codePointAt(word.text, i);
      const int step = nextCodePoint(word.text, i) - i;
      const int cw = cliCharWidth(cp);
      if (currentWidth + cw > width && (!chunk.isEmpty() || !current.isEmpty())) {
        if (!chunk.isEmpty()) current.append(CliSeg{chunk, word.sgr});
        flush();
        chunk.clear();
        segmentWidth = 0;
      }
      chunk += word.text.mid(i, step);
      segmentWidth += cw;
      currentWidth += cw;
      i += step;
    }
    if (!chunk.isEmpty()) current.append(CliSeg{chunk, word.sgr});
  }
  flush();
  if (lines.isEmpty()) lines.append(CliLine());
  return lines;
}

} // namespace

QVector<CliLine> CliTui::markdownLines(const QString &text, int width) const
{
  const int inner = qMax(8, width);
  QVector<Line> out;
  bool inFence = false;
  const QStringList sourceLines = text.split(QLatin1Char('\n'));
  for (const QString &raw : sourceLines) {
    if (raw.startsWith(QStringLiteral("```"))) {
      inFence = !inFence;
      out.append(styledLine(raw, ST_MUTED));
      continue;
    }
    if (inFence) {
      out.append(styledLine(raw, ST_CODE));
      continue;
    }
    // Heading?
    int hashes = 0;
    while (hashes < raw.size() && raw.at(hashes) == QLatin1Char('#')) ++hashes;
    if (hashes > 0 && hashes < raw.size() && raw.at(hashes) == QLatin1Char(' ')) {
      const auto wrapped = wrapSegments({Seg{raw.mid(hashes + 1), sgrFor(ST_HEADING)}}, inner, 0);
      out += wrapped;
      continue;
    }
    // Inline tokenise: `code`, **bold**, [text](url), plain.
    QVector<Seg> segments;
    int i = 0;
    QString pending;
    const auto flushPending = [&] {
      if (!pending.isEmpty()) {
        segments.append(Seg{pending, sgrFor(ST_TEXT)});
        pending.clear();
      }
    };
    while (i < raw.size()) {
      const QChar ch = raw.at(i);
      if (ch == QLatin1Char('`')) {
        const int end = raw.indexOf(QLatin1Char('`'), i + 1);
        if (end > i) {
          flushPending();
          segments.append(Seg{raw.mid(i + 1, end - i - 1), sgrFor(ST_CODE)});
          i = end + 1;
          continue;
        }
      } else if (ch == QLatin1Char('*') && i + 1 < raw.size() && raw.at(i + 1) == QLatin1Char('*')) {
        const int end = raw.indexOf(QStringLiteral("**"), i + 2);
        if (end > i + 1) {
          flushPending();
          segments.append(Seg{raw.mid(i + 2, end - i - 2), sgrFor(ST_BOLD)});
          i = end + 2;
          continue;
        }
      } else if (ch == QLatin1Char('[')) {
        const int close = raw.indexOf(QLatin1Char(']'), i + 1);
        if (close > i && close + 1 < raw.size() && raw.at(close + 1) == QLatin1Char('(')) {
          const int endParen = raw.indexOf(QLatin1Char(')'), close + 2);
          if (endParen > close) {
            flushPending();
            segments.append(Seg{raw.mid(i + 1, close - i - 1), sgrFor(ST_ACCENT)});
            const QString url = raw.mid(close + 2, endParen - close - 2);
            segments.append(Seg{QStringLiteral(" (%1)").arg(url), sgrFor(ST_TERTIARY)});
            i = endParen + 1;
            continue;
          }
        }
      }
      pending += ch;
      ++i;
    }
    flushPending();
    const auto wrapped = wrapSegments(segments, inner, 0);
    out += wrapped;
  }
  return out;
}

CliLine CliTui::toolHeaderLine(const TranscriptBlock &block, qint64 now) const
{
  const ToolCall &call = block.tool;
  const bool running = call.status == QStringLiteral("running");
  const bool failed = call.status == QStringLiteral("failed");
  Line line;
  if (running) {
    static const QString frames = QStringLiteral("⠋⠙⠹⠸⠼⠴⠦⠧⠇⠏");
    const int frame = int((now / 90) % 10);
    line.append(Seg{QString(frames.at(frame)) + QLatin1Char(' '), sgrFor(ST_ACCENT)});
  } else if (failed) {
    line.append(Seg{QStringLiteral("✗ "), sgrFor(ST_DANGER)});
  } else {
    line.append(Seg{QStringLiteral("✓ "), sgrFor(ST_SUCCESS)});
  }
  line.append(Seg{toolVerb(call.name), sgrFor(ST_BOLD)});
  const QString summary = toolArgsSummary(call);
  if (!summary.isEmpty()) line.append(Seg{QLatin1Char(' ') + summary, sgrFor(ST_SECONDARY)});
  if (!running && call.finishedAt > call.startedAt) {
    line.append(Seg{QStringLiteral("  (%1)").arg(formatElapsed(call.finishedAt - call.startedAt)),
                    sgrFor(ST_MUTED)});
  }
  return line;
}

QVector<CliLine> CliTui::renderBlockLines(const TranscriptBlock &block, int width, qint64 now)
{
  const int inner = qMax(10, width);
  QVector<Line> out;
  switch (block.kind) {
  case TranscriptBlock::Kind::User: {
    const QString shown = displayTail(block.text, 6000);
    const QStringList wrapped = wrapText(shown, inner - 2);
    for (int i = 0; i < wrapped.size(); ++i) {
      Line line;
      line.append(Seg{i == 0 ? QStringLiteral("❯ ") : QStringLiteral("  "),
                      sgrFor(i == 0 ? ST_PRIMARY : ST_USER)});
      line.append(Seg{wrapped.at(i), sgrFor(ST_USER)});
      out.append(line);
    }
    break;
  }
  case TranscriptBlock::Kind::AssistantText: {
    const QString shown =
        block.streaming ? displayTail(block.text, 20000) : displayTail(block.text, 60000);
    out = markdownLines(shown, inner);
    break;
  }
  case TranscriptBlock::Kind::Reasoning: {
    if (!showReasoning_) {
      const QString firstLine = [&] {
        for (const QString &candidate : block.text.split(QLatin1Char('\n'))) {
          if (!candidate.trimmed().isEmpty()) return candidate.trimmed();
        }
        return QString();
      }();
      const int words = block.text.split(QLatin1Char(' '), Qt::SkipEmptyParts).size();
      QString preview = firstLine.left(90);
      if (firstLine.size() > 90) preview += QStringLiteral("…");
      Line line;
      line.append(Seg{QStringLiteral("✦ Thought"), sgrFor(ST_ITALIC_DIM)});
      if (!preview.isEmpty()) line.append(Seg{QStringLiteral(" — ") + preview, sgrFor(ST_ITALIC_DIM)});
      line.append(Seg{QStringLiteral(" (%1 words, Ctrl+R)").arg(words), sgrFor(ST_MUTED)});
      out.append(line);
    } else {
      const QStringList wrapped = wrapText(displayTail(block.text, 20000), inner - 2);
      for (const QString &lineText : wrapped) {
        Line line;
        line.append(Seg{QStringLiteral("│ "), sgrFor(ST_TERTIARY)});
        line.append(Seg{lineText, sgrFor(ST_ITALIC_DIM)});
        out.append(line);
      }
    }
    break;
  }
  case TranscriptBlock::Kind::Tool: {
    out.append(toolHeaderLine(block, now));
    const QString output = block.tool.output.trimmed();
    if (!output.isEmpty()) {
      const QStringList outputLines = output.split(QLatin1Char('\n'));
      const int maxLines = expandTools_ ? 40 : 6;
      int shown = 0;
      for (const QString &outputLine : outputLines) {
        if (shown >= maxLines) break;
        for (const QString &wrapped : wrapText(outputLine, inner - 4)) {
          Line line;
          line.append(Seg{QStringLiteral("    "), QString()});
          line.append(Seg{wrapped, sgrFor(ST_SECONDARY)});
          out.append(line);
          ++shown;
          if (shown >= maxLines) break;
        }
      }
      if (outputLines.size() > maxLines) {
        out.append(styledLine(QStringLiteral("    … %1 more lines (Ctrl+O %2)")
                                  .arg(outputLines.size() - maxLines)
                                  .arg(expandTools_ ? QStringLiteral("collapses") : QStringLiteral("expands")),
                              ST_MUTED));
      }
    }
    break;
  }
  case TranscriptBlock::Kind::Retry: {
    out.append(styledLine(QStringLiteral("↻ Retry %1: %2").arg(block.attempt).arg(block.text), ST_WARNING));
    break;
  }
  case TranscriptBlock::Kind::System: {
    for (const QString &lineText : wrapText(block.text, inner)) {
      out.append(styledLine(lineText, ST_SECONDARY));
    }
    break;
  }
  case TranscriptBlock::Kind::Error: {
    for (const QString &lineText : wrapText(block.text, inner)) {
      Line line;
      line.append(Seg{QStringLiteral("✗ "), sgrFor(ST_DANGER)});
      line.append(Seg{lineText, sgrFor(ST_SECONDARY)});
      out.append(line);
    }
    break;
  }
  }
  return out;
}

QVector<CliLine> CliTui::renderThreadLines(int width)
{
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  QVector<Line> out;
  const QVector<TranscriptBlock> &blocks = app_->transcript().blocks();
  const int startBlock = qMax(0, int(blocks.size()) - 400);
  if (int(blockCache_.size()) < int(blocks.size())) blockCache_.resize(blocks.size());
  for (int i = startBlock; i < blocks.size(); ++i) {
    const TranscriptBlock &block = blocks.at(i);
    QString signature = block.messageId + QLatin1Char('|') + QString::number(int(block.kind))
        + QLatin1Char('|') + QString::number(width) + QLatin1Char('|')
        + QString::number(block.streaming ? 1 : 0) + QLatin1Char('|')
        + QString::number(showReasoning_ ? 1 : 0) + QString::number(expandTools_ ? 1 : 0)
        + QLatin1Char('|') + QString::number(qHash(block.text)) + QLatin1Char('|')
        + block.tool.id + block.tool.status + QString::number(qHash(block.tool.output))
        + QString::number(block.tool.finishedAt);
    CachedBlock &cached = blockCache_[i];
    if (cached.signature != signature) {
      cached.signature = signature;
      cached.lines = renderBlockLines(block, width, now);
    } else if (block.tool.status == QStringLiteral("running")) {
      // Spinner glyph depends on time; refresh the header line only.
      if (!cached.lines.isEmpty()) cached.lines[0] = toolHeaderLine(block, now);
    }
    out += cached.lines;
    const bool last = i + 1 >= blocks.size();
    if (!last && blocks.at(i + 1).messageId != block.messageId) out.append(Line());
  }
  return out;
}

QVector<CliLine> CliTui::renderPendingLines(int width, int maxRows, int *cursorRow, int *cursorCol)
{
  *cursorRow = -1;
  *cursorCol = -1;
  QVector<Line> content;
  QString title;
  if (app_->hasPendingApproval()) {
    const PendingApprovalUi pending = app_->pendingApproval();
    title = QStringLiteral("Permission required");
    const QString kindLabel = pending.kind == QStringLiteral("write") ? QStringLiteral("Write files")
        : pending.kind == QStringLiteral("command") ? QStringLiteral("Run commands")
                                                     : QStringLiteral("Read files");
    content.append(styledLine(kindLabel, ST_BOLD));
    for (const QString &lineText : wrapText(pending.description, width - 4)) {
      content.append(styledLine(lineText, ST_SECONDARY));
    }
    content.append(styledLine(QStringLiteral("[y] Allow once    [a] Allow for session    [n] Deny"), ST_ACCENT));
  } else if (app_->hasPendingPlan()) {
    title = QStringLiteral("Plan proposal");
    QVector<Line> planLines = markdownLines(app_->pendingPlan().planMarkdown, width - 4);
    if (planLines.size() > 9) planLines.resize(9);
    content += planLines;
    if (planFeedbackMode_) {
      Line line;
      line.append(Seg{QStringLiteral("Feedback: "), sgrFor(ST_BOLD)});
      line.append(Seg{planFeedback_, sgrFor(ST_TEXT)});
      content.append(line);
      *cursorRow = content.size() - 1;
      *cursorCol = 2 + cliTextWidth(QStringLiteral("Feedback: ")) + cliTextWidth(planFeedback_);
    } else {
      content.append(styledLine(QStringLiteral("[y] Approve and execute    [n] Reject"), ST_ACCENT));
    }
  } else if (app_->hasPendingQuestion() && questionActive_) {
    const QJsonObject &question = questionList_.at(qMin(questionIndex_, questionList_.size() - 1));
    title = QStringLiteral("Question %1/%2").arg(questionIndex_ + 1).arg(questionList_.size());
    content.append(styledLine(question.value(QStringLiteral("header")).toString(), ST_PRIMARY));
    for (const QString &lineText : wrapText(question.value(QStringLiteral("question")).toString(), width - 4)) {
      content.append(styledLine(lineText, ST_BOLD));
    }
    const QString qid = question.value(QStringLiteral("id")).toString();
    const QJsonArray options = question.value(QStringLiteral("options")).toArray();
    const bool multi = question.value(QStringLiteral("multiSelect")).toBool(false);
    const QStringList selected = questionSelections_.value(qid);
    for (int i = 0; i < options.size(); ++i) {
      const QJsonObject option = options.at(i).toObject();
      const QString label = option.value(QStringLiteral("label")).toString();
      const bool isSelected = selected.contains(label);
      Line line;
      line.append(Seg{questionCursor_ == i ? QStringLiteral("› ") : QStringLiteral("  "),
                      sgrFor(questionCursor_ == i ? ST_PRIMARY : ST_DEFAULT)});
      line.append(Seg{multi ? (isSelected ? QStringLiteral("[✓] ") : QStringLiteral("[ ] "))
                            : (isSelected ? QStringLiteral("● ") : QStringLiteral("○ ")),
                      sgrFor(isSelected ? ST_ACCENT : ST_MUTED)});
      line.append(Seg{label, sgrFor(questionCursor_ == i ? ST_BOLD : ST_TEXT)});
      content.append(line);
      const QString description = option.value(QStringLiteral("description")).toString();
      if (!description.isEmpty()) {
        content.append(styledLine(QStringLiteral("    ") + description, ST_TERTIARY));
      }
    }
    const QString custom = questionCustoms_.value(qid);
    Line customLine;
    const bool customCursor = questionCursor_ >= options.size();
    customLine.append(Seg{customCursor ? QStringLiteral("› ") : QStringLiteral("  "),
                          sgrFor(customCursor ? ST_PRIMARY : ST_DEFAULT)});
    customLine.append(Seg{QStringLiteral("Other: "), sgrFor(ST_SECONDARY)});
    customLine.append(Seg{custom.isEmpty() ? QStringLiteral("(type to answer)") : custom,
                          sgrFor(custom.isEmpty() ? ST_MUTED : ST_TEXT)});
    content.append(customLine);
    if (customCursor) {
      *cursorRow = content.size() - 1;
      *cursorCol = 2 + cliTextWidth(QStringLiteral("Other: "))
          + (custom.isEmpty() ? 0 : cliTextWidth(custom));
    }
    content.append(styledLine(multi
                                  ? QStringLiteral("↑↓ choose · Space toggle · Enter next · Esc dismiss")
                                  : QStringLiteral("↑↓ choose · Enter answer · type for custom · Esc dismiss"),
                              ST_MUTED));
  } else {
    return {};
  }

  // Box it (title in the top border), capped at maxRows.
  QVector<Line> boxed;
  {
    Line top;
    top.append(Seg{QStringLiteral("╭─ "), sgrFor(ST_PRIMARY)});
    top.append(Seg{title + QLatin1Char(' '), sgrFor(ST_PRIMARY)});
    const int used = 3 + cliTextWidth(title) + 1;
    top.append(Seg{QString(qMax(0, width - used - 1), QChar(0x2500)) + QChar(0x256e),
                   sgrFor(ST_PRIMARY)});
    boxed.append(top);
  }
  const int wantedRow = *cursorRow;
  for (int i = 0; i < content.size(); ++i) {
    Line row;
    row.append(Seg{QStringLiteral("│ "), sgrFor(ST_PRIMARY)});
    row += content.at(i);
    boxed.append(row);
    if (wantedRow == i) {
      *cursorRow = int(boxed.size()) - 1;
      if (*cursorCol >= 0) *cursorCol += 2;
    }
  }
  {
    Line bottom;
    bottom.append(Seg{QStringLiteral("╰") + QString(qMax(0, width - 2), QChar(0x2500))
                          + QChar(0x256f),
                      sgrFor(ST_PRIMARY)});
    boxed.append(bottom);
  }
  while (int(boxed.size()) > maxRows && boxed.size() > 2) {
    // Drop middle content rows (keep title border + keys footer if possible).
    boxed.removeAt(boxed.size() / 2);
  }
  return boxed;
}

QVector<CliLine> CliTui::renderSlashMenuLines(int width)
{
  QVector<Line> out;
  const QStringList matches = slashMatches();
  if (matches.isEmpty()) return out;
  const int show = qMin<int>(matches.size(), 8);
  for (int i = 0; i < show; ++i) {
    const bool selected = i == slashSelected_;
    Line line;
    line.append(Seg{selected ? QStringLiteral(" › ") : QStringLiteral("   "),
                    sgrFor(selected ? ST_PRIMARY : ST_MUTED)});
    line.append(Seg{matches.at(i), sgrFor(selected ? ST_SELECTED : ST_SECONDARY)});
    out.append(padLine(line, width));
  }
  Q_UNUSED(width);
  return out;
}

namespace {

} // namespace

QVector<CliLine> CliTui::renderPickerLines(int width, int rows, int *cursorCol)
{
  *cursorCol = -1;
  const QString title = pickerKind_ == PickerKind::Model ? QStringLiteral("Select model")
      : pickerKind_ == PickerKind::Effort ? QStringLiteral("Reasoning effort")
      : pickerKind_ == PickerKind::Session ? QStringLiteral("Sessions")
                                           : QStringLiteral("Permissions");
  // Flatten with group headers, respecting the filter.
  struct Row {
    bool header = false;
    QString headerText;
    const CliPickerItem *item = nullptr;
    int flatIndex = -1;
  };
  QVector<Row> display;
  int flatCounter = 0;
  for (const CliPickerGroup &group : pickerGroups_) {
    QVector<const CliPickerItem *> visible;
    for (const CliPickerItem &item : group.items) {
      if (pickerFilter_.isEmpty() || item.label.contains(pickerFilter_, Qt::CaseInsensitive)
          || item.model.contains(pickerFilter_, Qt::CaseInsensitive)) {
        visible.append(&item);
      }
    }
    if (visible.isEmpty()) continue;
    Row header;
    header.header = true;
    header.headerText = group.label + (group.note.isEmpty() ? QString() : QStringLiteral(" — ") + group.note);
    display.append(header);
    for (const CliPickerItem *item : visible) {
      Row row;
      row.item = item;
      row.flatIndex = flatCounter++;
      display.append(row);
    }
  }
  pickerFlat_.clear();
  for (const CliPickerGroup &group : pickerGroups_) {
    for (const CliPickerItem &item : group.items) {
      if (pickerFilter_.isEmpty() || item.label.contains(pickerFilter_, Qt::CaseInsensitive)
          || item.model.contains(pickerFilter_, Qt::CaseInsensitive)) {
        pickerFlat_.append(&item);
      }
    }
  }
  pickerSelected_ = qBound(0, pickerSelected_, qMax(0, pickerFlat_.size() - 1));

  const int boxWidth = qMin(width, qMax(40, width - 6));
  const int leftPad = qMax(0, (width - boxWidth) / 2);
  const int contentRows = qMax(3, rows - 5);
  // Window over display rows keeping the selected item visible.
  int selectedRow = 0;
  for (int i = 0; i < display.size(); ++i) {
    if (!display.at(i).header && display.at(i).flatIndex == pickerSelected_) selectedRow = i;
  }
  int startRow = qBound(0, selectedRow - contentRows / 2,
                        qMax(0, int(display.size()) - contentRows));
  QVector<Line> out;
  const auto prefix = [&] {
    Line line;
    if (leftPad > 0) line.append(Seg{QString(leftPad, QLatin1Char(' ')), QString()});
    return line;
  };
  {
    Line top = prefix();
    top.append(Seg{QStringLiteral("╭─ "), sgrFor(ST_PRIMARY)});
    top.append(Seg{title + QLatin1Char(' '), sgrFor(ST_BOLD)});
    const int used = leftPad + 3 + cliTextWidth(title) + 1;
    top.append(Seg{QString(qMax(0, boxWidth - (3 + cliTextWidth(title) + 1) - 1), QChar(0x2500))
                       + QChar(0x256e),
                   sgrFor(ST_PRIMARY)});
    Q_UNUSED(used);
    out.append(top);
  }
  {
    Line filterLine = prefix();
    filterLine.append(Seg{QStringLiteral("│ "), sgrFor(ST_PRIMARY)});
    filterLine.append(Seg{QStringLiteral("Search: "), sgrFor(ST_SECONDARY)});
    filterLine.append(Seg{pickerFilter_, sgrFor(ST_TEXT)});
    out.append(filterLine);
    *cursorCol = leftPad + 2 + cliTextWidth(QStringLiteral("Search: ")) + cliTextWidth(pickerFilter_);
  }
  int shownRows = 0;
  for (int i = startRow; i < display.size() && shownRows < contentRows; ++i, ++shownRows) {
    const Row &row = display.at(i);
    Line line = prefix();
    line.append(Seg{QStringLiteral("│ "), sgrFor(ST_PRIMARY)});
    if (row.header) {
      line.append(Seg{row.headerText.toUpper(), sgrFor(ST_TERTIARY)});
    } else {
      const bool selected = row.flatIndex == pickerSelected_;
      line.append(Seg{selected ? QStringLiteral("› ") : QStringLiteral("  "),
                      sgrFor(selected ? ST_PRIMARY : ST_MUTED)});
      line.append(Seg{row.item->label, sgrFor(selected ? ST_SELECTED : ST_TEXT)});
      if (row.item->current) {
        line.append(Seg{QStringLiteral("  ●"), sgrFor(ST_ACCENT)});
      }
      if (!row.item->note.isEmpty()) {
        line.append(Seg{QStringLiteral("  ") + row.item->note, sgrFor(ST_MUTED)});
      }
    }
    out.append(padLine(line, width));
  }
  while (shownRows < contentRows) {
    Line line = prefix();
    line.append(Seg{QStringLiteral("│"), sgrFor(ST_PRIMARY)});
    out.append(padLine(line, width));
    ++shownRows;
  }
  {
    Line footer = prefix();
    footer.append(Seg{QStringLiteral("│ "), sgrFor(ST_PRIMARY)});
    footer.append(Seg{pickerKind_ == PickerKind::Permissions
                          ? QStringLiteral("Enter toggles · Esc closes")
                          : QStringLiteral("↑↓ navigate · Enter select · Esc closes"),
                      sgrFor(ST_MUTED)});
    out.append(footer);
    Line bottom = prefix();
    bottom.append(Seg{QStringLiteral("╰") + QString(qMax(0, boxWidth - 2), QChar(0x2500))
                          + QChar(0x256f),
                      sgrFor(ST_PRIMARY)});
    out.append(bottom);
  }
  return out;
}

QVector<CliLine> CliTui::renderHelpLines(int width, int rows)
{
  QVector<Line> out;
  out.append(styledLine(QStringLiteral("Commands — Esc or q closes, PgUp/PgDn scrolls"), ST_PRIMARY));
  out.append(Line());
  const QStringList wrapped = wrapText(CliApp::slashHelpText(), width - 2);
  const int maxScroll = qMax(0, int(wrapped.size()) - (rows - 2));
  helpScroll_ = qBound(0, helpScroll_, maxScroll);
  for (int i = helpScroll_; i < wrapped.size() && int(out.size()) < rows; ++i) {
    out.append(styledLine(wrapped.at(i), ST_SECONDARY));
  }
  while (int(out.size()) < rows) out.append(Line());
  return out;
}

void CliTui::renderNow()
{
  if (!started_ || finished_) return;
  const QSize size = terminal_.screenSize();
  const int cols = qMax(20, size.width());
  const int rows = qMax(8, size.height());
  lastSize_ = size;
  const bool light = palette().light;
  Q_UNUSED(light);
  const qint64 now = QDateTime::currentMSecsSinceEpoch();

  // Header (3 rows)
  QVector<Line> frame;
  {
    Line first;
    first.append(Seg{QStringLiteral(" ◆ "), sgrFor(ST_PRIMARY)});
    first.append(Seg{QStringLiteral("LazyCoder"), sgrFor(ST_BOLD)});
    first.append(Seg{QStringLiteral(" CLI %1").arg(QStringLiteral(LAZYCODER_VERSION)), sgrFor(ST_SECONDARY)});
    const QString right = app_->effectiveModelDisplay();
    const int used = lineWidth(first);
    const int rightWidth = cliTextWidth(right);
    if (used + 2 + rightWidth <= cols) {
      first.append(Seg{QString(cols - used - rightWidth, QLatin1Char(' ')), QString()});
      first.append(Seg{right, sgrFor(ST_ACCENT)});
    }
    frame.append(first);
    Line second;
    second.append(Seg{QStringLiteral("   %1 · effort %2 · %3 · %4")
                          .arg(app_->engineDisplay(), app_->settings().reasoningEffort,
                               app_->mode() == QStringLiteral("agent") ? QStringLiteral("Agent")
                               : app_->mode() == QStringLiteral("plan") ? QStringLiteral("Plan")
                                                                        : QStringLiteral("Ask"),
                               QFileInfo(app_->workspaceRoot()).fileName()),
                      sgrFor(ST_TERTIARY)});
    const Session *session = app_->activeSession();
    if (session) {
      QString title = session->title;
      if (cliTextWidth(title) > 34) title = title.left(31) + QStringLiteral("…");
      const int used2 = lineWidth(second);
      const int tw = cliTextWidth(title);
      if (used2 + 2 + tw <= cols) {
        second.append(Seg{QString(cols - used2 - tw, QLatin1Char(' ')), QString()});
        second.append(Seg{title, sgrFor(ST_MUTED)});
      }
    }
    frame.append(second);
    frame.append(styledLine(QString(cols, QChar(0x2500)), ST_MUTED));
  }

  // Composer geometry first (thread height depends on it).
  const EditorLayout layout = layoutEditor(cols - 4);
  const int composerRows = int(layout.lines.size()) + 2;
  const bool showSlashMenu = overlay_ == Overlay::None && !app_->hasPendingApproval()
      && !app_->hasPendingPlan() && !app_->hasPendingQuestion() && !slashMatches().isEmpty()
      && !editor_.contains(QLatin1Char('\n'));
  const int slashRows = showSlashMenu ? int(renderSlashMenuLines(cols).size()) : 0;

  // Pending panel (above composer, capped).
  int pendingCursorRow = -1;
  int pendingCursorCol = -1;
  QVector<Line> pendingLines;
  const int pendingCap = qMax(4, rows / 3);
  if (overlay_ == Overlay::None) {
    pendingLines = renderPendingLines(cols, pendingCap, &pendingCursorRow, &pendingCursorCol);
  }
  const int pendingRows = int(pendingLines.size());

  const int footerRows = 2;
  const int threadRows = qMax(1, rows - 3 - footerRows - composerRows - slashRows - pendingRows);

  int pickerCursorCol = -1;
  if (overlay_ == Overlay::Picker) {
    const QVector<Line> pickerLines = renderPickerLines(cols, threadRows, &pickerCursorCol);
    frame += pickerLines;
    while (int(frame.size()) < 3 + threadRows) frame.append(Line());
  } else if (overlay_ == Overlay::Help) {
    const QVector<Line> helpLines = renderHelpLines(cols, threadRows);
    frame += helpLines;
  } else {
    QVector<Line> threadLines = renderThreadLines(cols - 2);
    const int total = int(threadLines.size());
    int start = 0;
    if (pinned_) {
      start = qMax(0, total - threadRows);
    } else {
      const int maxScroll = qMax(0, total - threadRows);
      scrollFromBottom_ = qBound(0, scrollFromBottom_, maxScroll);
      start = qMax(0, total - threadRows - scrollFromBottom_);
    }
    for (int i = start; i < total && int(frame.size()) < 3 + threadRows; ++i) {
      Line line;
      line.append(Seg{QStringLiteral(" "), QString()});
      line += threadLines.at(i);
      frame.append(line);
    }
    while (int(frame.size()) < 3 + threadRows) frame.append(Line());
  }

  // Slash menu (above composer)
  if (showSlashMenu) {
    const QVector<Line> menu = renderSlashMenuLines(cols);
    frame += menu;
  }

  // Pending panel (above composer)
  frame += pendingLines;

  // Composer box
  const int composerTopRow = int(frame.size());
  {
    Line top;
    top.append(Seg{QStringLiteral("╭"), sgrFor(ST_PRIMARY)});
    const QString label = QStringLiteral(" Message ");
    top.append(Seg{label, sgrFor(ST_PRIMARY)});
    top.append(Seg{QString(qMax(0, cols - 2 - cliTextWidth(label)), QChar(0x2500)) + QChar(0x256e),
                   sgrFor(ST_PRIMARY)});
    frame.append(top);
    const QStringList &editorLines = layout.lines.isEmpty()
        ? QStringList{QString()}
        : layout.lines;
    for (int i = 0; i < editorLines.size(); ++i) {
      Line line;
      line.append(Seg{QStringLiteral("│ "), sgrFor(ST_PRIMARY)});
      if (editor_.isEmpty()) {
        line.append(Seg{QStringLiteral("Ask LazyCoder anything…  (/ for commands)"), sgrFor(ST_MUTED)});
      } else {
        line.append(Seg{editorLines.at(i), sgrFor(ST_TEXT)});
      }
      const int usedCells = lineWidth(line);
      if (usedCells < cols - 1) line.append(Seg{QString(cols - 1 - usedCells, QLatin1Char(' ')), QString()});
      line.append(Seg{QStringLiteral("│"), sgrFor(ST_PRIMARY)});
      frame.append(line);
    }
    Line bottom;
    bottom.append(Seg{QStringLiteral("╰") + QString(qMax(0, cols - 2), QChar(0x2500))
                          + QChar(0x256f),
                      sgrFor(ST_PRIMARY)});
    frame.append(bottom);
  }

  // Footer (2 rows)
  {
    Line status;
    if (now < toastUntilMs_ && !toastText_.isEmpty()) {
      status.append(Seg{toastError_ ? QStringLiteral("✗ ") : QStringLiteral("• "), sgrFor(toastError_ ? ST_DANGER : ST_ACCENT)});
      QString text = toastText_.simplified();
      if (cliTextWidth(text) > cols - 4) text = text.left(cols - 6) + QStringLiteral("…");
      status.append(Seg{text, sgrFor(toastError_ ? ST_DANGER : ST_SECONDARY)});
    } else if (app_->isRunning()) {
      static const QString frames = QStringLiteral("⠋⠙⠹⠸⠼⠴⠦⠧⠇⠏");
      const int frameIndex = int((now / 90) % 10);
      status.append(Seg{QString(frames.at(frameIndex)) + QLatin1Char(' '), sgrFor(ST_PRIMARY)});
      status.append(Seg{QStringLiteral("Working… %1").arg(formatElapsed(app_->turnElapsedMs())),
                        sgrFor(ST_SECONDARY)});
      const double speed = app_->liveTokensPerSecond();
      if (speed > 0) {
        status.append(Seg{QStringLiteral(" · %1 tok/s").arg(speed, 0, 'f', 0), sgrFor(ST_TERTIARY)});
      }
      if (app_->queuedCount() > 0) {
        status.append(Seg{QStringLiteral(" · %1 queued").arg(app_->queuedCount()), sgrFor(ST_TERTIARY)});
      }
      if (const Session *session = app_->activeSession()) {
        const AgentLoop::ContextBreakdown breakdown = app_->agentLoop()->contextBreakdown(*session);
        const qint64 estTokens = (breakdown.system + breakdown.tools + breakdown.messages) / 4;
        status.append(Seg{QStringLiteral(" · ctx ~%1").arg(formatTokens(estTokens)), sgrFor(ST_MUTED)});
      }
    } else {
      status.append(Seg{QStringLiteral("● Ready"), sgrFor(ST_SUCCESS)});
      if (app_->queuedCount() > 0) {
        status.append(Seg{QStringLiteral(" · %1 queued").arg(app_->queuedCount()), sgrFor(ST_TERTIARY)});
      }
    }
    frame.append(status);
    const QString hints = app_->isRunning()
        ? QStringLiteral("Ctrl+C stop · type to steer/queue · Ctrl+R reasoning")
        : QStringLiteral("Enter send · Shift+Enter newline · Ctrl+C stop · Ctrl+R reasoning · PgUp scroll · /help");
    frame.append(styledLine(QStringLiteral(" ") + hints, ST_MUTED));
  }

  // Pad/truncate to exactly rows.
  while (int(frame.size()) < rows) frame.append(Line());
  if (int(frame.size()) > rows) frame.resize(rows);

  QString out = QStringLiteral("\x1b[H");
  for (const Line &line : frame) {
    out += lineToAnsi(line);
    out += QStringLiteral("\x1b[K\r\n");
  }
  // Cursor placement.
  int cursorRow = -1;
  int cursorCol = -1;
  if (overlay_ == Overlay::Picker && pickerCursorCol >= 0) {
    cursorRow = 3 + 1; // header + top border
    cursorCol = pickerCursorCol;
  } else if (pendingCursorRow >= 0) {
    // pending lines start right after thread area (+ slash menu rows)
    cursorRow = 3 + threadRows + slashRows + pendingCursorRow;
    cursorCol = pendingCursorCol;
  } else if (overlay_ == Overlay::None) {
    cursorRow = composerTopRow + 1 + layout.cursorLine;
    cursorCol = 2 + layout.cursorCol;
    if (editor_.isEmpty()) cursorCol = 2;
  }
  if (cursorRow >= 0 && cursorRow < rows) {
    out += QStringLiteral("\x1b[%1;%2H\x1b[?25h").arg(cursorRow + 1).arg(qMax(1, cursorCol + 1));
  } else {
    out += QStringLiteral("\x1b[?25l");
  }
  cliWriteStdout(out);
  lastRenderMs_ = now;
  dirty_ = false;
}

// ---------------------------------------------------------------------- pickers

void CliTui::rebuildPickerFlat()
{
  pickerFlat_.clear();
  for (const CliPickerGroup &group : pickerGroups_) {
    for (const CliPickerItem &item : group.items) {
      if (pickerFilter_.isEmpty() || item.label.contains(pickerFilter_, Qt::CaseInsensitive)
          || item.model.contains(pickerFilter_, Qt::CaseInsensitive)) {
        pickerFlat_.append(&item);
      }
    }
  }
  pickerSelected_ = qBound(0, pickerSelected_, qMax(0, pickerFlat_.size() - 1));
}

void CliTui::openPicker(PickerKind kind)
{
  pickerKind_ = kind;
  pickerFilter_.clear();
  switch (kind) {
  case PickerKind::Model:
    pickerGroups_ = cliModelGroups(*app_);
    app_->catalog()->refresh(app_->settings().baseUrl, app_->endpointApiKey(),
                             app_->settings().opencodePath, app_->settings().antigravityPath);
    break;
  case PickerKind::Effort: pickerGroups_ = cliEffortGroups(*app_); break;
  case PickerKind::Session: pickerGroups_ = cliSessionGroups(*app_); break;
  case PickerKind::Permissions: pickerGroups_ = cliPermissionGroups(*app_); break;
  }
  rebuildPickerFlat();
  pickerSelected_ = 0;
  for (int i = 0; i < pickerFlat_.size(); ++i) {
    if (pickerFlat_.at(i)->current) {
      pickerSelected_ = i;
      break;
    }
  }
  overlay_ = Overlay::Picker;
  dirty_ = true;
}

void CliTui::closeOverlay()
{
  overlay_ = Overlay::None;
  dirty_ = true;
}

void CliTui::applyPickerSelection()
{
  if (pickerFlat_.isEmpty()) return;
  const CliPickerItem *item = pickerFlat_.at(qBound(0, pickerSelected_, pickerFlat_.size() - 1));
  switch (pickerKind_) {
  case PickerKind::Model:
    app_->selectProviderModel(item->provider, item->model);
    closeOverlay();
    break;
  case PickerKind::Effort:
    app_->selectEffort(item->value);
    closeOverlay();
    break;
  case PickerKind::Session:
    if (!item->value.isEmpty()) (void)app_->openSession(item->value);
    closeOverlay();
    break;
  case PickerKind::Permissions: {
    bool read = app_->settings().permissionRead;
    bool write = app_->settings().permissionWrite;
    bool commands = app_->settings().permissionCommands;
    if (item->value == QStringLiteral("read")) read = !read;
    else if (item->value == QStringLiteral("write")) write = !write;
    else if (item->value == QStringLiteral("commands")) commands = !commands;
    app_->setPermissions(read, write, commands);
    pickerGroups_ = cliPermissionGroups(*app_);
    rebuildPickerFlat();
    dirty_ = true;
    break;
  }
  }
}

bool CliTui::handlePickerKey(const KeyEvent &event)
{
  using Kind = KeyEvent::Kind;
  switch (event.kind) {
  case Kind::Escape:
    if (!pickerFilter_.isEmpty()) {
      pickerFilter_.clear();
      pickerSelected_ = 0;
      rebuildPickerFlat();
    } else {
      closeOverlay();
    }
    return true;
  case Kind::Up:
    pickerSelected_ = qMax(0, pickerSelected_ - 1);
    dirty_ = true;
    return true;
  case Kind::Down:
    pickerSelected_ = qMin(qMax(0, pickerFlat_.size() - 1), pickerSelected_ + 1);
    dirty_ = true;
    return true;
  case Kind::PageUp:
    pickerSelected_ = qMax(0, pickerSelected_ - 10);
    dirty_ = true;
    return true;
  case Kind::PageDown:
    pickerSelected_ = qMin(qMax(0, pickerFlat_.size() - 1), pickerSelected_ + 10);
    dirty_ = true;
    return true;
  case Kind::MouseWheelUp:
    pickerSelected_ = qMax(0, pickerSelected_ - 3);
    dirty_ = true;
    return true;
  case Kind::MouseWheelDown:
    pickerSelected_ = qMin(qMax(0, pickerFlat_.size() - 1), pickerSelected_ + 3);
    dirty_ = true;
    return true;
  case Kind::Enter:
    applyPickerSelection();
    return true;
  case Kind::Backspace:
    if (!pickerFilter_.isEmpty()) {
      pickerFilter_.chop(pickerFilter_.size() - prevCodePoint(pickerFilter_, pickerFilter_.size()));
      pickerSelected_ = 0;
      rebuildPickerFlat();
      dirty_ = true;
    }
    return true;
  case Kind::Char:
    if (event.alt) return true;
    pickerFilter_ += event.text;
    pickerSelected_ = 0;
    rebuildPickerFlat();
    dirty_ = true;
    return true;
  case Kind::Ctrl:
    if (event.ctrl == 'u') {
      pickerFilter_.clear();
      pickerSelected_ = 0;
      rebuildPickerFlat();
      dirty_ = true;
    }
    return true;
  default:
    return true;
  }
}

bool CliTui::handleHelpKey(const KeyEvent &event)
{
  using Kind = KeyEvent::Kind;
  switch (event.kind) {
  case Kind::Escape:
    closeOverlay();
    return true;
  case Kind::Char:
    if (event.text == QStringLiteral("q")) closeOverlay();
    return true;
  case Kind::PageDown:
  case Kind::MouseWheelDown:
    helpScroll_ += event.kind == Kind::PageDown ? 10 : 3;
    dirty_ = true;
    return true;
  case Kind::PageUp:
  case Kind::MouseWheelUp:
    helpScroll_ = qMax(0, helpScroll_ - (event.kind == Kind::PageUp ? 10 : 3));
    dirty_ = true;
    return true;
  case Kind::Down:
    helpScroll_ += 1;
    dirty_ = true;
    return true;
  case Kind::Up:
    helpScroll_ = qMax(0, helpScroll_ - 1);
    dirty_ = true;
    return true;
  default:
    return true;
  }
}

// ------------------------------------------------------------------------ input

void CliTui::onStdinReady()
{
  const QByteArray chunk = cliReadStdin();
  if (chunk.isEmpty()) {
    if (stdinNotifier_) stdinNotifier_->setEnabled(false);
    if (!app_->isRunning()) finish(0);
    return;
  }
  const QVector<KeyEvent> events = decoder_.feed(chunk);
  for (const KeyEvent &event : events) {
    handleKey(event);
    if (finished_) return;
  }
  if (escapeTimer_) escapeTimer_->start();
}

void CliTui::handleKey(const KeyEvent &event)
{
  if (finished_) return;
  using Kind = KeyEvent::Kind;
  if (event.kind == Kind::Ctrl && event.ctrl == 'c' && app_->isRunning()) {
    app_->cancelActive();
    return;
  }
  if (handlePendingKey(event)) return;
  if (overlay_ == Overlay::Picker) {
    if (handlePickerKey(event)) return;
  } else if (overlay_ == Overlay::Help) {
    if (handleHelpKey(event)) return;
  }
  editorKey(event);
}

bool CliTui::handlePendingKey(const KeyEvent &event)
{
  using Kind = KeyEvent::Kind;
  if (event.kind == Kind::Ctrl) return false; // editor toggles still work

  if (app_->hasPendingQuestion() && questionActive_ && !questionList_.isEmpty()) {
    const int index = qMin(questionIndex_, questionList_.size() - 1);
    const QJsonObject question = questionList_.at(index);
    const QString qid = question.value(QStringLiteral("id")).toString();
    const QJsonArray options = question.value(QStringLiteral("options")).toArray();
    const bool multi = question.value(QStringLiteral("multiSelect")).toBool(false);
    const auto advance = [this] {
      if (questionIndex_ + 1 >= questionList_.size()) {
        QJsonObject answers;
        for (const QJsonObject &q : questionList_) {
          const QString id = q.value(QStringLiteral("id")).toString();
          const QString custom = questionCustoms_.value(id);
          answers[id] = !custom.trimmed().isEmpty()
              ? custom
              : questionSelections_.value(id).join(QStringLiteral(", "));
        }
        questionActive_ = false;
        app_->answerQuestion(answers, false);
      } else {
        ++questionIndex_;
        questionCursor_ = 0;
      }
      dirty_ = true;
    };
    const auto toggleOption = [this, qid, multi](int optionIndex) {
      const QJsonObject q = questionList_.at(qMin(questionIndex_, questionList_.size() - 1));
      const QJsonArray opts = q.value(QStringLiteral("options")).toArray();
      if (optionIndex < 0 || optionIndex >= opts.size()) return;
      const QString label = opts.at(optionIndex).toObject().value(QStringLiteral("label")).toString();
      QStringList &selected = questionSelections_[qid];
      if (multi) {
        if (selected.contains(label)) selected.removeAll(label);
        else selected.append(label);
      } else {
        selected = QStringList{label};
      }
    };
    switch (event.kind) {
    case Kind::Up:
      questionCursor_ = qMax(0, questionCursor_ - 1);
      dirty_ = true;
      return true;
    case Kind::Down:
      questionCursor_ = qMin(options.size(), questionCursor_ + 1);
      dirty_ = true;
      return true;
    case Kind::Char:
      if (event.alt) return true;
      if (event.text == QStringLiteral(" ") && questionCursor_ < options.size()) {
        toggleOption(questionCursor_);
      } else {
        questionCustoms_[qid] += event.text;
        questionCursor_ = options.size();
      }
      dirty_ = true;
      return true;
    case Kind::Backspace: {
      QString &custom = questionCustoms_[qid];
      custom.chop(custom.size() - prevCodePoint(custom, custom.size()));
      dirty_ = true;
      return true;
    }
    case Kind::Enter:
      if (questionCursor_ < options.size() && !multi) toggleOption(questionCursor_);
      advance();
      return true;
    case Kind::Tab:
      advance();
      return true;
    case Kind::Escape:
      questionActive_ = false;
      app_->answerQuestion({}, true);
      dirty_ = true;
      return true;
    default:
      return true;
    }
  }

  if (app_->hasPendingPlan()) {
    if (planFeedbackMode_) {
      switch (event.kind) {
      case Kind::Char:
        if (!event.alt) planFeedback_ += event.text;
        dirty_ = true;
        return true;
      case Kind::Backspace:
        planFeedback_.chop(planFeedback_.size() - prevCodePoint(planFeedback_, planFeedback_.size()));
        dirty_ = true;
        return true;
      case Kind::Enter:
        app_->answerPlan(false, planFeedback_);
        planFeedbackMode_ = false;
        planFeedback_.clear();
        dirty_ = true;
        return true;
      case Kind::Escape:
        planFeedbackMode_ = false;
        planFeedback_.clear();
        dirty_ = true;
        return true;
      default:
        return true;
      }
    }
    if (event.kind == Kind::Escape) {
      app_->answerPlan(false, QString());
      dirty_ = true;
      return true;
    }
    if (event.kind == Kind::Char && !event.alt) {
      const QString lower = event.text.toLower();
      if (lower.startsWith(QLatin1Char('y'))) {
        app_->answerPlan(true, QString());
        dirty_ = true;
        return true;
      }
      if (lower.startsWith(QLatin1Char('n'))) {
        planFeedbackMode_ = true;
        dirty_ = true;
        return true;
      }
    }
    return true;
  }

  if (app_->hasPendingApproval()) {
    if (event.kind == Kind::Escape) {
      app_->answerApproval(AgentLoop::ApprovalDecision::Deny);
      dirty_ = true;
      return true;
    }
    if (event.kind == Kind::Enter) {
      app_->answerApproval(AgentLoop::ApprovalDecision::AllowOnce);
      dirty_ = true;
      return true;
    }
    if (event.kind == Kind::Char && !event.alt) {
      const QString lower = event.text.toLower();
      if (lower.startsWith(QLatin1Char('y'))) {
        app_->answerApproval(AgentLoop::ApprovalDecision::AllowOnce);
        dirty_ = true;
        return true;
      }
      if (lower.startsWith(QLatin1Char('a'))) {
        app_->answerApproval(AgentLoop::ApprovalDecision::AllowSession);
        dirty_ = true;
        return true;
      }
      if (lower.startsWith(QLatin1Char('n'))) {
        app_->answerApproval(AgentLoop::ApprovalDecision::Deny);
        dirty_ = true;
        return true;
      }
    }
    return true;
  }
  return false;
}

// ------------------------------------------------------------------------ editor

CliTui::EditorLayout CliTui::layoutEditor(int width) const
{
  EditorLayout layout;
  width = qMax(4, width);
  QString current;
  int currentWidth = 0;
  int lineStart = 0;
  const auto pushLine = [&](int nextStart) {
    layout.lines.append(current);
    layout.lineStarts.append(lineStart);
    current.clear();
    currentWidth = 0;
    lineStart = nextStart;
  };
  for (int i = 0; i < editor_.size();) {
    if (i == cursor_) {
      layout.cursorLine = int(layout.lines.size());
      layout.cursorCol = currentWidth;
    }
    const QChar ch = editor_.at(i);
    if (ch == QLatin1Char('\n')) {
      const int next = nextCodePoint(editor_, i);
      pushLine(next);
      i = next;
      continue;
    }
    const int step = nextCodePoint(editor_, i) - i;
    const int cw = cliCharWidth(codePointAt(editor_, i));
    if (currentWidth + cw > width && currentWidth > 0) pushLine(i);
    current += editor_.mid(i, step);
    currentWidth += cw;
    i += step;
  }
  if (cursor_ >= editor_.size()) {
    layout.cursorLine = int(layout.lines.size());
    layout.cursorCol = currentWidth;
  }
  pushLine(editor_.size());
  return layout;
}

void CliTui::insertText(const QString &text)
{
  if (text.isEmpty()) return;
  editor_.insert(cursor_, text);
  cursor_ += text.size();
  slashSelected_ = 0;
  dirty_ = true;
}

namespace {

int wordLeftPos(const QString &text, int index)
{
  int i = index;
  while (i > 0 && text.at(prevCodePoint(text, i) == i - 1 ? i - 1 : prevCodePoint(text, i)).isSpace()) {
    i = prevCodePoint(text, i);
  }
  while (i > 0 && !text.at(prevCodePoint(text, i)).isSpace()) i = prevCodePoint(text, i);
  return i;
}

int wordRightPos(const QString &text, int index)
{
  int i = index;
  while (i < text.size() && text.at(i).isSpace()) i = nextCodePoint(text, i);
  while (i < text.size() && !text.at(i).isSpace()) i = nextCodePoint(text, i);
  return i;
}

} // namespace

void CliTui::deleteWordBack()
{
  const int target = wordLeftPos(editor_, cursor_);
  editor_.remove(target, cursor_ - target);
  cursor_ = target;
  dirty_ = true;
}

void CliTui::deleteWordForward()
{
  const int target = wordRightPos(editor_, cursor_);
  editor_.remove(cursor_, target - cursor_);
  dirty_ = true;
}

void CliTui::wordLeft()
{
  cursor_ = wordLeftPos(editor_, cursor_);
  dirty_ = true;
}

void CliTui::wordRight()
{
  cursor_ = wordRightPos(editor_, cursor_);
  dirty_ = true;
}

void CliTui::historyPrev()
{
  if (history_.isEmpty()) return;
  if (historyIndex_ < 0) {
    historyDraft_ = editor_;
    historyIndex_ = history_.size() - 1;
  } else {
    historyIndex_ = qMax(0, historyIndex_ - 1);
  }
  editor_ = history_.at(historyIndex_);
  cursor_ = editor_.size();
  dirty_ = true;
}

void CliTui::historyNext()
{
  if (historyIndex_ < 0) return;
  if (historyIndex_ + 1 >= history_.size()) {
    historyIndex_ = -1;
    editor_ = historyDraft_;
  } else {
    editor_ = history_.at(++historyIndex_);
  }
  cursor_ = editor_.size();
  dirty_ = true;
}

void CliTui::moveCursorVisual(int dLine)
{
  const int width = qMax(4, terminal_.screenSize().width() - 4);
  const EditorLayout layout = layoutEditor(width);
  const int target = qBound(0, layout.cursorLine + dLine, layout.lines.size() - 1);
  if (target == layout.cursorLine) return;
  const QString &lineText = layout.lines.at(target);
  int index = layout.lineStarts.at(target);
  int col = 0;
  for (int i = 0; i < lineText.size();) {
    const int step = nextCodePoint(lineText, i) - i;
    const int cw = cliCharWidth(codePointAt(lineText, i));
    if (col + cw > layout.cursorCol) break;
    col += cw;
    index += step;
    i += step;
  }
  cursor_ = index;
  dirty_ = true;
}

QStringList CliTui::slashMatches() const
{
  if (editor_.isEmpty() || editor_.at(0) != QLatin1Char('/')
      || editor_.contains(QLatin1Char('\n')) || editor_.contains(QLatin1Char(' '))) {
    return {};
  }
  const QString token = editor_;
  QStringList matches;
  for (const QString &command : CliApp::slashCommands()) {
    if (command.startsWith(token, Qt::CaseInsensitive)) matches.append(command);
  }
  if (token.startsWith(QStringLiteral("/skill:"), Qt::CaseInsensitive)) {
    const_cast<CliTui *>(this)->skillsCacheMs_ = skillsCacheMs_; // no-op, cache below
    if (QDateTime::currentMSecsSinceEpoch() - skillsCacheMs_ > 15000) {
      const_cast<CliTui *>(this)->skillsCache_.clear();
      for (const Skill &skill : discoverSkills(app_->workspaceRoot())) {
        const_cast<CliTui *>(this)->skillsCache_.append(skill.name);
      }
      const_cast<CliTui *>(this)->skillsCacheMs_ = QDateTime::currentMSecsSinceEpoch();
    }
    for (const QString &name : skillsCache_) {
      const QString candidate = QStringLiteral("/skill:") + name;
      if (candidate.startsWith(token, Qt::CaseInsensitive)) matches.append(candidate);
    }
  }
  if (slashSelected_ >= matches.size()) const_cast<CliTui *>(this)->slashSelected_ = qMax(0, matches.size() - 1);
  return matches;
}

void CliTui::editorKey(const KeyEvent &event)
{
  using Kind = KeyEvent::Kind;
  const QStringList matches = slashMatches();
  const bool menuOpen = !matches.isEmpty() && overlay_ == Overlay::None;
  const auto trySubmit = [this, menuOpen, matches]() {
    if (menuOpen && editor_ != matches.at(qBound(0, slashSelected_, matches.size() - 1))) {
      editor_ = matches.at(qBound(0, slashSelected_, matches.size() - 1));
      cursor_ = editor_.size();
      dirty_ = true;
      return;
    }
    submitEditor();
  };

  switch (event.kind) {
  case Kind::Char:
    if (event.alt) {
      if (event.text == QStringLiteral("b")) wordLeft();
      else if (event.text == QStringLiteral("f")) wordRight();
      else if (event.text == QStringLiteral("d")) deleteWordForward();
      else if (event.text == QStringLiteral("\x7f")) deleteWordBack();
      return;
    }
    insertText(event.text);
    return;
  case Kind::Paste: {
    QString cleaned = event.text;
    cleaned.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    cleaned.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    cleaned.replace(QLatin1Char('\t'), QStringLiteral("    "));
    QString filtered;
    for (int i = 0; i < cleaned.size();) {
      const char32_t cp = codePointAt(cleaned, i);
      const int step = nextCodePoint(cleaned, i) - i;
      if (cp == '\n' || cp == ' ' || cp >= 0x20) filtered += cleaned.mid(i, step);
      i += step;
    }
    insertText(filtered);
    return;
  }
  case Kind::Enter:
    if (event.control) {
      trySubmit();
    } else if (event.shift) {
      insertText(QStringLiteral("\n"));
    } else if (app_->settings().sendKey == QStringLiteral("mod-enter")) {
      insertText(QStringLiteral("\n"));
    } else {
      trySubmit();
    }
    return;
  case Kind::Ctrl:
    if (event.ctrl == 'j') {
      if (app_->settings().sendKey == QStringLiteral("mod-enter")) trySubmit();
      else insertText(QStringLiteral("\n"));
    } else if (event.ctrl == 'c') {
      const qint64 now = QDateTime::currentMSecsSinceEpoch();
      if (editor_.isEmpty() && now - lastCtrlCMs_ <= 1500) {
        finish(0);
        return;
      }
      lastCtrlCMs_ = now;
      editor_.clear();
      cursor_ = 0;
      dirty_ = true;
    } else if (event.ctrl == 'd') {
      if (editor_.isEmpty()) {
        finish(0);
        return;
      }
      const int next = nextCodePoint(editor_, cursor_);
      editor_.remove(cursor_, next - cursor_);
      dirty_ = true;
    } else if (event.ctrl == 'r') {
      showReasoning_ = !showReasoning_;
      dirty_ = true;
    } else if (event.ctrl == 'o') {
      expandTools_ = !expandTools_;
      dirty_ = true;
    } else if (event.ctrl == 'l') {
      cliWriteStdout(QStringLiteral("\x1b[2J"));
      dirty_ = true;
    } else if (event.ctrl == 'a') {
      cursor_ = 0;
      dirty_ = true;
    } else if (event.ctrl == 'e') {
      cursor_ = editor_.size();
      dirty_ = true;
    } else if (event.ctrl == 'k') {
      editor_.remove(cursor_, editor_.size() - cursor_);
      dirty_ = true;
    } else if (event.ctrl == 'u') {
      editor_.remove(0, cursor_);
      cursor_ = 0;
      dirty_ = true;
    } else if (event.ctrl == 'w') {
      deleteWordBack();
    } else if (event.ctrl == 'b') {
      cursor_ = prevCodePoint(editor_, cursor_);
      dirty_ = true;
    } else if (event.ctrl == 'f') {
      cursor_ = nextCodePoint(editor_, cursor_);
      dirty_ = true;
    } else if (event.ctrl == 'h') {
      const int prev = prevCodePoint(editor_, cursor_);
      editor_.remove(prev, cursor_ - prev);
      cursor_ = prev;
      dirty_ = true;
    } else if (event.ctrl == 'p') {
      historyPrev();
    } else if (event.ctrl == 'n') {
      historyNext();
    }
    return;
  case Kind::Backspace: {
    const int prev = prevCodePoint(editor_, cursor_);
    editor_.remove(prev, cursor_ - prev);
    cursor_ = prev;
    slashSelected_ = 0;
    dirty_ = true;
    return;
  }
  case Kind::Delete: {
    const int next = nextCodePoint(editor_, cursor_);
    editor_.remove(cursor_, next - cursor_);
    dirty_ = true;
    return;
  }
  case Kind::Left:
    if (event.control) wordLeft();
    else cursor_ = prevCodePoint(editor_, cursor_);
    dirty_ = true;
    return;
  case Kind::Right:
    if (event.control) wordRight();
    else cursor_ = nextCodePoint(editor_, cursor_);
    dirty_ = true;
    return;
  case Kind::Up:
    if (menuOpen) {
      slashSelected_ = qMax(0, slashSelected_ - 1);
      dirty_ = true;
    } else {
      const int width = qMax(4, terminal_.screenSize().width() - 4);
      if (layoutEditor(width).cursorLine > 0) moveCursorVisual(-1);
      else historyPrev();
    }
    return;
  case Kind::Down:
    if (menuOpen) {
      slashSelected_ = qMin(matches.size() - 1, slashSelected_ + 1);
      dirty_ = true;
    } else {
      const int width = qMax(4, terminal_.screenSize().width() - 4);
      const EditorLayout layout = layoutEditor(width);
      if (layout.cursorLine < layout.lines.size() - 1) moveCursorVisual(1);
      else historyNext();
    }
    return;
  case Kind::Home:
    cursor_ = layoutEditor(qMax(4, terminal_.screenSize().width() - 4))
                  .lineStarts.at(layoutEditor(qMax(4, terminal_.screenSize().width() - 4)).cursorLine);
    dirty_ = true;
    return;
  case Kind::End: {
    const int width = qMax(4, terminal_.screenSize().width() - 4);
    const EditorLayout layout = layoutEditor(width);
    cursor_ = layout.lineStarts.at(layout.cursorLine) + layout.lines.at(layout.cursorLine).size();
    dirty_ = true;
    return;
  }
  case Kind::Tab:
    if (menuOpen) {
      editor_ = matches.at(qBound(0, slashSelected_, matches.size() - 1));
      cursor_ = editor_.size();
      dirty_ = true;
      return;
    }
    if (editor_.isEmpty()) {
      const QString current = app_->mode();
      const QString next = !app_->activeSession() || current == QStringLiteral("agent")
          ? QStringLiteral("plan")
          : current == QStringLiteral("plan") ? QStringLiteral("ask")
                                              : QStringLiteral("agent");
      app_->setMode(next);
      return;
    }
    insertText(QStringLiteral("    "));
    return;
  case Kind::BackTab:
    if (editor_.isEmpty() && app_->activeSession()) {
      const QString current = app_->mode();
      const QString next = current == QStringLiteral("agent") ? QStringLiteral("ask")
          : current == QStringLiteral("ask") ? QStringLiteral("plan")
                                             : QStringLiteral("agent");
      app_->setMode(next);
    }
    return;
  case Kind::PageUp:
    pinned_ = false;
    scrollFromBottom_ += qMax(4, terminal_.screenSize().height() * 3 / 4);
    dirty_ = true;
    return;
  case Kind::PageDown:
    scrollFromBottom_ = qMax(0, scrollFromBottom_ - qMax(4, terminal_.screenSize().height() * 3 / 4));
    if (scrollFromBottom_ == 0) pinned_ = true;
    dirty_ = true;
    return;
  case Kind::MouseWheelUp:
    pinned_ = false;
    scrollFromBottom_ += 3;
    dirty_ = true;
    return;
  case Kind::MouseWheelDown:
    scrollFromBottom_ = qMax(0, scrollFromBottom_ - 3);
    if (scrollFromBottom_ == 0) pinned_ = true;
    dirty_ = true;
    return;
  case Kind::Escape:
    if (app_->isRunning()) app_->cancelActive();
    else {
      editor_.clear();
      cursor_ = 0;
      dirty_ = true;
    }
    return;
  default:
    return;
  }
}

// --------------------------------------------------------------------- dispatch

void CliTui::submitEditor()
{
  const QString text = editor_;
  if (text.trimmed().isEmpty()) return;
  if (history_.isEmpty() || history_.last() != text) history_.append(text);
  historyIndex_ = -1;
  historyDraft_.clear();
  editor_.clear();
  cursor_ = 0;
  slashSelected_ = 0;

  const QString trimmed = text.trimmed();
  if (trimmed.startsWith(QLatin1Char('/'))) {
    int end = 0;
    while (end < trimmed.size() && !trimmed.at(end).isSpace()) ++end;
    const QString command = trimmed.left(end);
    const QString argument = trimmed.mid(end).trimmed();
    dispatchOutcome(app_->dispatchSlash(command, argument));
    return;
  }
  const MentionExpansion expansion = app_->expandMentions(trimmed);
  (void)app_->submit(expansion.content, expansion.attachments);
}

void CliTui::dispatchOutcome(const SlashOutcome &outcome)
{
  if (!outcome.handled) return;
  if (outcome.exitRequested) {
    finish(0);
    return;
  }
  if (outcome.picker != SlashOutcome::Picker::None) {
    openPicker(outcome.picker == SlashOutcome::Picker::Model ? PickerKind::Model
                 : outcome.picker == SlashOutcome::Picker::Effort ? PickerKind::Effort
                 : outcome.picker == SlashOutcome::Picker::Session ? PickerKind::Session
                                                                     : PickerKind::Permissions);
    return;
  }
  if (outcome.showHelp) {
    overlay_ = Overlay::Help;
    helpScroll_ = 0;
    dirty_ = true;
    return;
  }
  if (!outcome.payloadText.isEmpty()) {
    if (outcome.payloadText.startsWith(QChar(0x01))) {
      // Manual LazyChat token entry: suspend the TUI, read hidden on /dev/tty.
      if (stdinNotifier_) stdinNotifier_->setEnabled(false);
      terminal_.leaveRaw();
      const std::optional<QString> token =
          cliPromptHiddenLine(QStringLiteral("Paste your LazyChat token: "));
      terminal_.enterRaw();
      if (stdinNotifier_) stdinNotifier_->setEnabled(true);
      decoder_.reset();
      if (token && !token->trimmed().isEmpty()) (void)app_->completeSignInWithToken(*token);
      dirty_ = true;
      return;
    }
    app_->noteSystem(outcome.payloadText);
    return;
  }
  if (!outcome.submitContent.isEmpty()) {
    if (!outcome.submitMode.isEmpty() && app_->activeSession()) app_->setMode(outcome.submitMode);
    (void)app_->submit(outcome.submitContent, outcome.submitAttachments);
  }
}

} // namespace lazycoder
