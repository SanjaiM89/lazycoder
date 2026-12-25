#include "tui.h"

#include "agent/context.h"
#include "agent/skills.h"
#include "catalog.h"
#include "cliapp.h"
#include "clipboardimage.h"
#include "core/diff.h"
#include "core/logger.h"
#include "core/tokens.h"
#include "pickeritems.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QPoint>
#include <QPointer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QtConcurrentRun>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace lazycoder {
namespace {

// Periodic full repaint (see renderNow): heals a terminal-side clear or
// scroll that the row diff cannot detect.
constexpr qint64 kFullRedrawMs = 30000;

// T3 Code INLINE_AGENT_LIMIT: stacked subagent rows above the composer.
constexpr int kInlineSubagentLimit = 3;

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
  ST_USER_BAND,
  ST_BG,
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
  if (name == QStringLiteral("read_file") || name == QStringLiteral("read")) return QStringLiteral("Read");
  if (name == QStringLiteral("write_file") || name == QStringLiteral("write")
      || name == QStringLiteral("write_to_file")) {
    return QStringLiteral("Write");
  }
  if (name == QStringLiteral("edit_file") || name == QStringLiteral("edit")
      || name == QStringLiteral("replace_file_content")
      || name == QStringLiteral("multi_replace_file_content")
      || name == QStringLiteral("multiedit") || name == QStringLiteral("patch")
      || name == QStringLiteral("apply_patch")) {
    return QStringLiteral("Edit");
  }
  if (name == QStringLiteral("run_command") || name == QStringLiteral("bash")
      || name == QStringLiteral("shell")) {
    return QStringLiteral("Shell");
  }
  if (name == QStringLiteral("search_files") || name == QStringLiteral("grep")) return QStringLiteral("Search");
  if (name == QStringLiteral("glob_files") || name == QStringLiteral("glob")) return QStringLiteral("Glob");
  if (name == QStringLiteral("list_files") || name == QStringLiteral("list_directory")
      || name == QStringLiteral("list") || name == QStringLiteral("ls")) {
    return QStringLiteral("List");
  }
  if (name == QStringLiteral("question") || name == QStringLiteral("AskUserQuestion")) return QStringLiteral("Ask");
  if (name == QStringLiteral("todo_write") || name == QStringLiteral("todowrite")) return QStringLiteral("Todos");
  if (name == QStringLiteral("task") || name == QStringLiteral("subagent")
      || name == QStringLiteral("spawn_agent")) {
    return QStringLiteral("Subagent");
  }
  if (name == QStringLiteral("wait_agents")) return QStringLiteral("Wait");
  if (name == QStringLiteral("list_agents")) return QStringLiteral("Agents");
  if (name == QStringLiteral("cancel_agent")) return QStringLiteral("Cancel");
  if (name == QStringLiteral("swarm_board")) return QStringLiteral("Board");
  if (name == QStringLiteral("message_agent")) return QStringLiteral("Message");
  if (name == QStringLiteral("review_agent")) return QStringLiteral("Review");
  if (name == QStringLiteral("skill")) return QStringLiteral("Skill");
  if (name == QStringLiteral("exit_plan")) return QStringLiteral("Plan");
  if (name == QStringLiteral("create_goal") || name == QStringLiteral("set_goal"))
    return QStringLiteral("Goal");
  if (name == QStringLiteral("webfetch") || name == QStringLiteral("web_fetch")) return QStringLiteral("Fetch");
  if (name == QStringLiteral("websearch") || name == QStringLiteral("web_search")) return QStringLiteral("Web search");
  if (name.startsWith(QStringLiteral("docker_"))) return QStringLiteral("Docker");
  if (name.startsWith(QStringLiteral("preview_"))) return QStringLiteral("Preview");
  if (name.startsWith(QStringLiteral("background_process"))) return QStringLiteral("Background");
  if (name.startsWith(QStringLiteral("memory_"))) return QStringLiteral("Memory");
  return name;
}

// Compact permission state for the footer / Shift+Tab toast.
QString permissionSummary(bool read, bool write, bool commands)
{
  if (read && write && commands) return QStringLiteral("Full access");
  QStringList parts;
  if (read) parts << QStringLiteral("read");
  if (write) parts << QStringLiteral("write");
  if (commands) parts << QStringLiteral("run");
  return parts.isEmpty() ? QStringLiteral("No access") : parts.join(QStringLiteral(" · "));
}

// The LazyCode quantum mark for the terminal: two entangled photons (● and
// ○) orbit a pulsing nucleus (◆), always 180° apart - the same rotational
// symmetry as the crescent logo. Hand-tuned orbit slots on a 5x11 grid so
// the pair traces a smooth ellipse; one frame per call.
QStringList quantumMarkLines(int frame)
{
  // Orbit slots as QPoint(col, row), clockwise from the top, symmetric
  // about the centre (col 7, row 2).
  static const QVector<QPoint> kOrbit{
      {5, 0}, {6, 0}, {7, 0}, {8, 0}, {9, 0},
      {11, 1}, {12, 2}, {11, 3},
      {9, 4}, {8, 4}, {7, 4}, {6, 4}, {5, 4},
      {3, 3}, {2, 2}, {3, 1},
  };
  const int n = int(kOrbit.size());
  const int a = ((frame % n) + n) % n;
  const int b = (a + n / 2) % n;
  QStringList grid;
  for (int r = 0; r < 5; ++r) grid.append(QString(15, QLatin1Char(' ')));
  const auto plot = [&grid](QPoint p, QChar ch) {
    if (p.y() >= 0 && p.y() < grid.size() && p.x() >= 0 && p.x() < grid.at(0).size())
      grid[p.y()][p.x()] = ch;
  };
  for (const QPoint &slot : kOrbit) plot(slot, QChar(0x00b7)); // faint orbit
  plot(kOrbit.at(a), QChar(0x25cf)); // ● photon A
  plot(kOrbit.at(b), QChar(0x25cb)); // ○ photon B (entangled partner)
  // Nucleus pulses with the same frame clock.
  static const QStringList kNucleus{QStringLiteral("◆"), QStringLiteral("✦"),
                                    QStringLiteral("✧"), QStringLiteral("◇")};
  const QString nucleus = kNucleus.at((frame / 2) % kNucleus.size());
  grid[2][7] = nucleus.at(0);
  // One common trim for every row: trimming rows independently would shift
  // each row and destroy the ellipse.
  int first = grid.at(0).size();
  int last = 0;
  for (const QString &line : grid) {
    for (int i = 0; i < line.size(); ++i) {
      if (line.at(i) == QLatin1Char(' ')) continue;
      first = qMin(first, i);
      last = qMax(last, i);
    }
  }
  QStringList out;
  if (first > last) {
    for (int r = 0; r < 5; ++r) out.append(QString());
    return out;
  }
  for (const QString &line : grid) out.append(line.mid(first, last - first + 1));
  return out;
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
    // Amber in its ink grade: #fcc773 is 1.7:1 on a light canvas.
    p.primary = QStringLiteral("#a66200");
    p.accent = QStringLiteral("#b97200");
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
    // Charcoal dark: the same layered neutrals as the desktop theme
    // (#161616 canvas, #202020 code wells) with amber #fcc773 accents.
    p.primary = QStringLiteral("#fcc773");
    p.accent = QStringLiteral("#ffd696");
    p.text = QStringLiteral("#f5f5f5");
    p.secondary = QStringLiteral("#c2c2c2");
    p.tertiary = QStringLiteral("#9a9a9a");
    p.muted = QStringLiteral("#858585");
    p.border = QStringLiteral("#3a3a3a");
    p.bg = QStringLiteral("#161616");
    p.danger = QStringLiteral("#fb7185");
    p.success = QStringLiteral("#34d399");
    p.warning = QStringLiteral("#fbbf24");
    p.codeBg = QStringLiteral("#202020");
  }
  return p;
}

QString CliTui::sgrFor(int style) const
{
  if (colorsOff()) return QString();
  const Palette p = palette();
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
  // Neutral code/headings: amber is reserved for small accents (prompt,
  // spinner, selection marker) so code-heavy replies don't drown in it.
  case ST_CODE: fg = p.secondary; bg = p.codeBg; break;
  case ST_HEADING: fg = p.text; bold = true; break;
  case ST_BOLD: fg = p.text; bold = true; break;
  case ST_USER: fg = p.text; bold = true; break;
  // User turns sit on an amber-tinted charcoal band so "what I sent" reads
  // apart from the model's plain reply (Claude Code / pi composer style).
  case ST_USER_BAND:
    fg = p.text;
    bg = p.light ? QStringLiteral("#f6ead2") : QStringLiteral("#2a2318");
    break;
  case ST_BG: bg = p.bg; break;
  case ST_SELECTED:
    fg = p.text;
    bg = p.light ? QStringLiteral("#efdfbb") : QStringLiteral("#33291a");
    bold = true;
    break;
  case ST_ITALIC_DIM: fg = p.tertiary; italic = true; break;
  default: return QString();
  }
  QStringList params;
  if (bold) params << QStringLiteral("1");
  if (italic) params << QStringLiteral("3");
  if (!fg.isEmpty()) params << rgbEscape(fg, 38);
  if (!bg.isEmpty()) params << rgbEscape(bg, 48);
  if (params.isEmpty()) return QString();
  return QStringLiteral("\x1b[%1m").arg(params.join(QLatin1Char(';')));
}

CliLine CliTui::styledLine(const QString &text, int style) const
{
  return Line{Seg{text, sgrFor(style)}};
}

QString CliTui::toolArgsSummary(const ToolCall &call) const
{
  const QJsonObject &input = call.input;
  // Subagent / swarm cards: prefer persisted description, then label/role.
  const QString subDesc = call.extra.value(QStringLiteral("subagentDescription")).toString();
  const QString subRole = call.extra.value(QStringLiteral("subagentRole")).toString();
  if (!subDesc.isEmpty()) {
    return (!subRole.isEmpty() && subRole != subDesc)
        ? QStringLiteral("%1 [%2]").arg(subDesc.left(60), subRole)
        : subDesc.left(70);
  }
  for (const char *key : {"path", "filePath", "file_path", "file"}) {
    const QString v = input.value(QLatin1String(key)).toString();
    if (!v.isEmpty()) return v;
  }
  const QString command = input.value(QStringLiteral("command")).toString();
  if (!command.isEmpty()) return command.simplified().left(70);
  for (const char *key : {"pattern", "query", "url", "label", "description", "role", "agent_id", "objective"}) {
    const QString v = input.value(QLatin1String(key)).toString();
    if (!v.isEmpty()) return v.simplified().left(70);
  }
  return QString();
}

// ------------------------------------------------------------------ lifecycle

void CliTui::start()
{
  if (started_) return;
  started_ = true;
  // Keep log chatter off the screen: stderr is the display here. Logger
  // file sink stays on; Qt's own warnings (e.g. qt.network.*) are routed
  // into it instead of the default stderr handler.
  Logger::instance().setEchoToStderr(false);
  previousMessageHandler_ = qInstallMessageHandler(
      [](QtMsgType type, const QMessageLogContext &context, const QString &message) {
        const QString line = context.category != nullptr
            ? QStringLiteral("%1: %2").arg(QString::fromLatin1(context.category), message)
            : message;
        if (type == QtCriticalMsg || type == QtFatalMsg) Logger::instance().error(line);
        else if (type == QtWarningMsg) Logger::instance().warn(line);
        else Logger::instance().info(line);
      });
  terminal_.enterRaw();
  // ?7l disables autowrap: full-width lines (borders, padded rows) must
  // not wrap and shift every row below them (the old clipped-header /
  // stray-cursor alignment bugs). Restored in restoreTerminal().
  cliWriteStdout(QStringLiteral("\x1b[?1049h\x1b[?25l\x1b[?7l\x1b[?2004h\x1b[?1002h\x1b[?1006h\x1b[2J\x1b[H"));
  // xterm modifyOtherKeys level 1: the terminal reports Shift/Ctrl+Enter
  // distinctly (CSI 27;mod;13~) instead of sending a bare CR that submits.
  // Level 1 leaves plain keys (Esc, Ctrl+C, …) untouched. Terminals that
  // don't support it ignore the sequence.
  cliWriteStdout(QStringLiteral("\x1b[>4;1m"));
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
  tick_->setInterval(50); // snappy streaming updates (diff rendering keeps it cheap)
  connect(tick_, &QTimer::timeout, this, [this] {
    pollResize();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const bool running = app_->isRunning() || app_->sideIsRunning() || app_->isCompacting();
    // The intro and the welcome mark animate on their own clock (nothing
    // marks them dirty).
    if (introEndMs_ == 0 && app_->transcript().blocks().isEmpty() && !running
        && now - lastRenderMs_ >= 120) {
      dirty_ = true;
    }
    if (toastUntilMs_ > 0 && now >= toastUntilMs_) {
      toastUntilMs_ = 0;
      toastText_.clear();
      dirty_ = true;
    }
    if ((introEndMs_ > now && now - lastRenderMs_ >= 50)
        || (dirty_ && now - lastRenderMs_ >= 50) || (running && now - lastRenderMs_ >= 120)
        || (now < toastUntilMs_ && now - lastRenderMs_ >= 240)) {
      renderNow();
    }
  });
  tick_->start();

  connect(app_, &CliApp::transcriptChanged, this, [this] {
    ctxDirty_ = true;
    dirty_ = true;
  });
  connect(app_, &CliApp::stateChanged, this, [this] {
    if (overlay_ == Overlay::Picker && pickerKind_ == PickerKind::Agents) {
      refreshAgentsPicker();
    }
    ctxDirty_ = true;
    dirty_ = true;
  });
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
    sideBlockCache_.clear();
    pinned_ = true;
    scrollFromBottom_ = 0;
    ctxDirty_ = true;
    cachedCtxMs_ = 0;
    dirty_ = true;
  });
  connect(app_, &CliApp::toast, this, [this](const QString &message, bool error) {
    toastUi(message, error);
  });
  connect(app_, &CliApp::signInUrlReady, this, [this](const QUrl &url) {
    toastUi(QStringLiteral("LazyCode sign-in opened in your browser (check the tab)"), false);
    app_->noteSystem(QStringLiteral("Sign in to LazyCode: %1").arg(url.toString()));
    (void)cliTryOpenBrowser(url);
  });
  connect(app_, &CliApp::usageReady, this, [this](const QString &text) { app_->noteSystem(text); });
  connect(app_, &CliApp::catalogChanged, this, [this] {
    if (overlay_ == Overlay::Picker && pickerKind_ != PickerKind::Agents) {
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

  // Brand splash for the first ~850ms (skippable via env for tests).
  if (cliStdoutIsTty() && !qEnvironmentVariableIsSet("LAZYCODER_CLI_NO_INTRO")) {
    introEndMs_ = QDateTime::currentMSecsSinceEpoch() + 850;
  }
  app_->startDeferred();
  // Explicit resume flags: -c reopens the last task, --resume [id] opens the
  // session (picker without an id). A positional prompt keeps its old
  // meaning (start a new turn) and wins over resume.
  if (opts_.prompt.isEmpty()) {
    if (opts_.continueLast) dispatchOutcome(app_->dispatchSlash(QStringLiteral("/continue"), {}));
    else if (opts_.hasResume)
      dispatchOutcome(app_->dispatchSlash(QStringLiteral("/resume"), opts_.resumeId));
  }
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
  if (tick_) tick_->stop();
  if (escapeTimer_) escapeTimer_->stop();
  if (stdinNotifier_) stdinNotifier_->setEnabled(false);
  cliWriteStdout(QStringLiteral("\x1b[>4;0m\x1b[?1006l\x1b[?1003l\x1b[?1002l\x1b[?2004l\x1b[?7h\x1b[?25h\x1b[?1049l"));
  if (previousMessageHandler_ != nullptr) {
    qInstallMessageHandler(previousMessageHandler_);
    previousMessageHandler_ = nullptr;
  }
  Logger::instance().setEchoToStderr(true);
  terminal_.leaveRaw();
  // Clear what the terminal restores: on terminals that don't implement the
  // alternate screen (or restore it late), the last TUI frame stayed visible
  // with the shell prompt printed over it. `clear` is what users expect on
  // quit, so erase the screen and park the cursor at the top.
  cliWriteStdout(QStringLiteral("\x1b[2J\x1b[H"));
}

void CliTui::finish(int code)
{
  if (finished_) return;
  // Restore BEFORE marking finished: restoreTerminal() early-returns once
  // finished_ is set, which left the alternate screen (and the whole TUI
  // frame) on the terminal after quitting.
  restoreTerminal();
  finished_ = true;
  exitCode_ = code;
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

QString lineToAnsi(const CliLine &line, const QString &bgSgr = QString())
{
  QString out;
  for (const auto &seg : line) {
    out += bgSgr;
    if (!seg.sgr.isEmpty()) out += seg.sgr + seg.text + QStringLiteral("\x1b[0m");
    else out += seg.text;
  }
  // Leave the canvas background active so the caller's erase-to-EOL also
  // paints the rest of the row; the frame emission resets at the end.
  return out + bgSgr;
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
  const auto splitCells = [](const QString &line) {
    QStringList cells;
    for (const QString &part : line.split(QLatin1Char('|'))) cells.append(part.trimmed());
    if (!cells.isEmpty() && cells.first().isEmpty()) cells.removeFirst();
    if (!cells.isEmpty() && cells.last().isEmpty()) cells.removeLast();
    return cells;
  };
  const auto stripInline = [](QString s) {
    s.remove(QLatin1Char('`'));
    s.replace(QStringLiteral("**"), QString());
    s.replace(QStringLiteral("__"), QString());
    return s;
  };
  const auto elideToWidth = [](QString s, int maxCells) {
    if (cliTextWidth(s) <= maxCells) return s;
    int cells = 0;
    int cut = 0;
    while (cut < s.size()) {
      const int w = cliTextWidth(QString(s.at(cut)));
      if (cells + w > maxCells - 1) break;
      cells += w;
      ++cut;
    }
    return s.left(cut) + QStringLiteral("…");
  };
  for (int li = 0; li < sourceLines.size(); ++li) {
    const QString &raw = sourceLines.at(li);
    if (raw.startsWith(QStringLiteral("```"))) {
      inFence = !inFence;
      out.append(styledLine(raw, ST_MUTED));
      continue;
    }
    if (inFence) {
      out.append(styledLine(raw, ST_CODE));
      continue;
    }
    // Markdown table: header row + separator row (|---|---|), then rows.
    if (raw.contains(QLatin1Char('|')) && li + 1 < sourceLines.size()) {
      const QStringList header = splitCells(raw);
      const QStringList separator = splitCells(sourceLines.at(li + 1));
      bool isTable = !header.isEmpty() && separator.size() == header.size();
      if (isTable) {
        for (const QString &cell : separator) {
          QString t = cell;
          if (t.startsWith(QLatin1Char(':'))) t = t.mid(1);
          if (!t.isEmpty() && t.endsWith(QLatin1Char(':'))) t = t.left(t.size() - 1);
          if (t.isEmpty() || t.trimmed() != t) { isTable = false; break; }
          for (const QChar ch : t) {
            if (ch != QLatin1Char('-')) { isTable = false; break; }
          }
          if (!isTable) break;
        }
      }
      if (isTable) {
        enum class Align { Left, Right, Center };
        QVector<Align> aligns;
        for (const QString &cell : separator) {
          const bool l = cell.startsWith(QLatin1Char(':'));
          const bool r = cell.endsWith(QLatin1Char(':'));
          aligns.append(l && r ? Align::Center : r ? Align::Right : Align::Left);
        }
        QVector<QStringList> rows;
        int lastRow = li + 1;
        for (int rj = li + 2; rj < sourceLines.size(); ++rj) {
          const QString &rowLine = sourceLines.at(rj);
          if (!rowLine.contains(QLatin1Char('|')) || rowLine.trimmed().isEmpty()) break;
          QStringList cells = splitCells(rowLine);
          while (cells.size() > header.size()) cells.removeLast();
          while (cells.size() < header.size()) cells.append(QString());
          rows.append(cells);
          lastRow = rj;
        }
        const int colsN = header.size();
        QVector<int> widths(colsN, 1);
        const auto measure = [&](const QStringList &cells) {
          for (int c = 0; c < colsN; ++c)
            widths[c] = qMax(widths[c], cliTextWidth(stripInline(cells.at(c))));
        };
        measure(header);
        for (const QStringList &row : rows) measure(row);
        int total = 0;
        for (int w : widths) total += w;
        total += 2 * (colsN - 1);
        while (total > inner) {
          int widest = -1;
          for (int c = 0; c < colsN; ++c)
            if (widths[c] > 3 && (widest < 0 || widths[c] > widths.at(widest))) widest = c;
          if (widest < 0) break;
          widths[widest] -= 1;
          total -= 1;
        }
        const auto renderRow = [&](const QStringList &cells, int style) {
          Line line;
          for (int c = 0; c < colsN; ++c) {
            if (c > 0) line.append(Seg{QStringLiteral("  "), QString()});
            const QString cell = elideToWidth(stripInline(cells.at(c)), widths.at(c));
            const int pad = widths.at(c) - cliTextWidth(cell);
            const Align align = aligns.at(c);
            if (align == Align::Right) {
              line.append(Seg{QString(qMax(0, pad), QLatin1Char(' ')), QString()});
              line.append(Seg{cell, sgrFor(style)});
            } else if (align == Align::Center) {
              line.append(Seg{QString(qMax(0, pad / 2), QLatin1Char(' ')), QString()});
              line.append(Seg{cell, sgrFor(style)});
              line.append(Seg{QString(qMax(0, pad - pad / 2), QLatin1Char(' ')), QString()});
            } else {
              line.append(Seg{cell, sgrFor(style)});
              line.append(Seg{QString(qMax(0, pad), QLatin1Char(' ')), QString()});
            }
          }
          out.append(line);
        };
        renderRow(header, ST_BOLD);
        Line rule;
        for (int c = 0; c < colsN; ++c) {
          if (c > 0) rule.append(Seg{QStringLiteral("  "), QString()});
          rule.append(Seg{QString(widths.at(c), QChar(0x2500)), sgrFor(ST_TERTIARY)});
        }
        out.append(rule);
        for (const QStringList &row : rows) renderRow(row, ST_TEXT);
        li = lastRow;
        continue;
      }
    }
    // Horizontal rule.
    {
      const QString trimmed = raw.trimmed();
      if (trimmed.size() >= 3) {
        const QChar hc = trimmed.at(0);
        bool hr = hc == QLatin1Char('-') || hc == QLatin1Char('*') || hc == QLatin1Char('_');
        if (hr) {
          for (const QChar ch : trimmed) {
            if (ch != hc && ch != QLatin1Char(' ')) { hr = false; break; }
          }
        }
        if (hr) {
          out.append(styledLine(QString(inner, QChar(0x2500)), ST_TERTIARY));
          continue;
        }
      }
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
            segments.append(Seg{raw.mid(i + 1, close - i - 1), sgrFor(ST_TEXT)});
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
  const bool failed = call.status == QStringLiteral("failed") || call.status == QStringLiteral("error");
  const bool cancelled = call.status == QStringLiteral("cancelled") || call.status == QStringLiteral("canceled");
  const bool isSubagent = call.name == QStringLiteral("task")
      || call.name == QStringLiteral("subagent")
      || call.name == QStringLiteral("spawn_agent")
      || call.name == QStringLiteral("review_agent");
  Line line;
  if (running) {
    // Stepped spinner set (· ✢ * ✶ ✻ ✽ …) matching T3/Claude activity rhythm.
    static const QStringList kPingPong = {
        QStringLiteral("·"), QStringLiteral("✢"), QStringLiteral("*"),
        QStringLiteral("✶"), QStringLiteral("✻"), QStringLiteral("✽"),
        QStringLiteral("✻"), QStringLiteral("✶"), QStringLiteral("*"),
        QStringLiteral("✢")};
    line.append(Seg{kPingPong.at(int((now / 120) % kPingPong.size())) + QLatin1Char(' '),
                    sgrFor(ST_PRIMARY)});
  } else if (failed) {
    line.append(Seg{QStringLiteral("✗ "), sgrFor(ST_DANGER)});
  } else if (cancelled) {
    line.append(Seg{QStringLiteral("■ "), sgrFor(ST_MUTED)});
  } else if (isSubagent) {
    line.append(Seg{QStringLiteral("✓ "), sgrFor(ST_SUCCESS)});
  } else {
    line.append(Seg{QStringLiteral("● "), sgrFor(ST_ACCENT)});
  }
  line.append(Seg{toolVerb(call.name), sgrFor(failed ? ST_DANGER : isSubagent ? ST_BOLD : ST_PRIMARY)});
  const QString summary = toolArgsSummary(call);
  if (!summary.isEmpty()) {
    line.append(Seg{isSubagent ? QStringLiteral("  ") + summary
                               : QStringLiteral("(") + summary + QLatin1Char(')'),
                    sgrFor(ST_SECONDARY)});
  }
  // Exit code badge (Shell/Command across all 3 engines).
  if (!running) {
    bool hasExit = false;
    int exitCode = 0;
    if (call.extra.contains(QStringLiteral("exitCode"))) {
      exitCode = call.extra.value(QStringLiteral("exitCode")).toInt();
      hasExit = true;
    } else if (call.name == QStringLiteral("run_command") || call.name == QStringLiteral("bash")
               || call.name == QStringLiteral("shell")) {
      static const QRegularExpression exitRe(QStringLiteral("(?:\\[exit\\s+|exit=)(\\d+)"));
      auto it = exitRe.globalMatch(call.output);
      QRegularExpressionMatch last;
      while (it.hasNext()) last = it.next();
      if (last.hasMatch()) {
        exitCode = last.captured(1).toInt();
        hasExit = true;
      }
    }
    if (hasExit && exitCode != 0) {
      line.append(Seg{QStringLiteral("  exit %1").arg(exitCode), sgrFor(ST_DANGER)});
    }
  }
  if (!running && call.finishedAt > call.startedAt) {
    line.append(Seg{QStringLiteral("  (%1)").arg(formatElapsed(call.finishedAt - call.startedAt)),
                    sgrFor(ST_MUTED)});
  } else if (running && call.startedAt > 0) {
    line.append(Seg{QStringLiteral("  (%1)").arg(formatElapsed(qMax<qint64>(0, now - call.startedAt))),
                    sgrFor(ST_MUTED)});
  }
  if (isSubagent && !call.extra.value(QStringLiteral("subagentSessionId")).toString().isEmpty()) {
    line.append(Seg{QStringLiteral("  · /agents"), sgrFor(ST_MUTED)});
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
      line.append(Seg{i == 0 ? QStringLiteral("❯ ") : QStringLiteral("  "), sgrFor(ST_PRIMARY)});
      // Pad the band to the full row so the user's turn reads as one block,
      // clearly apart from the model's plain reply.
      const QString text = wrapped.at(i);
      line.append(Seg{text + QString(qMax(0, inner - 2 - cliTextWidth(text)), QLatin1Char(' ')),
                      sgrFor(ST_USER_BAND)});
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
      if (block.streaming) {
        static const QStringList kThinkFrames = {
            QStringLiteral("·"), QStringLiteral("✢"), QStringLiteral("*"),
            QStringLiteral("✶"), QStringLiteral("✻"), QStringLiteral("✽")};
        line.append(Seg{kThinkFrames.at(int((now / 120) % kThinkFrames.size())) + QStringLiteral(" Thinking"),
                        sgrFor(ST_PRIMARY)});
      } else {
        line.append(Seg{QStringLiteral("✻ Thought"), sgrFor(ST_ITALIC_DIM)});
      }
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
    // File change under a write/edit card: unified diff + accurate +N/-M stats.
    const QJsonObject diff = block.tool.extra.value(QStringLiteral("diff")).toObject();
    if (!diff.isEmpty()) {
      const QString before = diff.value(QStringLiteral("before")).toString();
      const QString after = diff.value(QStringLiteral("after")).toString();
      const QString path = diff.value(QStringLiteral("path")).toString(QStringLiteral("file"));
      const QPair<int, int> stats = diffStats(before, after);
      Line summaryLine;
      summaryLine.append(Seg{QStringLiteral("  \u00b1 "), sgrFor(ST_ACCENT)});
      summaryLine.append(Seg{path, sgrFor(ST_SECONDARY)});
      summaryLine.append(Seg{QStringLiteral("  +%1").arg(stats.first), sgrFor(ST_SUCCESS)});
      summaryLine.append(Seg{QStringLiteral(" -%1").arg(stats.second), sgrFor(ST_DANGER)});
      out.append(summaryLine);
      const QStringList hunks = unifiedDiff(before, after, 1);
      const int maxDiffLines = expandTools_ ? 30 : 10;
      int shown = 0;
      for (const QString &hunk : hunks) {
        if (shown >= maxDiffLines) break;
        int style = ST_TERTIARY;
        if (hunk.startsWith(QLatin1Char('+'))) style = ST_SUCCESS;
        else if (hunk.startsWith(QLatin1Char('-'))) style = ST_DANGER;
        else if (hunk.startsWith(QStringLiteral("@@"))) style = ST_ACCENT;
        QString body = hunk;
        if (cliTextWidth(body) > inner - 4) body = body.left(qMax(1, inner - 5)) + QStringLiteral("\u2026");
        Line line;
        line.append(Seg{QStringLiteral("    "), QString()});
        line.append(Seg{body, sgrFor(style)});
        out.append(line);
        ++shown;
      }
      if (hunks.size() > shown) {
        out.append(styledLine(QStringLiteral("    \u2026 %1 more diff lines (Ctrl+O %2)")
                                  .arg(hunks.size() - shown)
                                  .arg(expandTools_ ? QStringLiteral("collapses") : QStringLiteral("expands")),
                              ST_MUTED));
      }
    }
    const QString output = block.tool.output.trimmed();
    if (!output.isEmpty()) {
      const QStringList outputLines = output.split(QLatin1Char('\n'));
      // Read/search/list results are noise by default (Claude Code collapses
      // them): the header already names the file or pattern, so the body only
      // shows on Ctrl+O.
      const QString toolName = block.tool.name.toLower();
      const bool quietTool = toolName == QStringLiteral("read") || toolName == QStringLiteral("read_file")
          || toolName == QStringLiteral("grep") || toolName == QStringLiteral("search_files")
          || toolName == QStringLiteral("glob") || toolName == QStringLiteral("glob_files")
          || toolName == QStringLiteral("list") || toolName == QStringLiteral("ls")
          || toolName == QStringLiteral("list_files") || toolName == QStringLiteral("list_directory");
      const int maxLines = expandTools_ ? 40 : quietTool ? 0 : 6;
      int shown = 0;
      for (const QString &outputLine : outputLines) {
        if (shown >= maxLines) break;
        for (const QString &wrapped : wrapText(outputLine, inner - 5)) {
          Line line;
          // Claude Code result gutter: ⎿ on the first line, aligned
          // spaces on continuations.
          line.append(Seg{shown == 0 ? QStringLiteral("  ⎿  ") : QStringLiteral("     "),
                          sgrFor(shown == 0 ? ST_ACCENT : ST_TERTIARY)});
          line.append(Seg{wrapped, sgrFor(ST_TERTIARY)});
          out.append(line);
          ++shown;
          if (shown >= maxLines) break;
        }
      }
      if (outputLines.size() > maxLines) {
        out.append(styledLine(QStringLiteral("     … %1 %2 (Ctrl+O %3)")
                                  .arg(outputLines.size() - maxLines)
                                  .arg(outputLines.size() - maxLines == 1 ? QStringLiteral("line")
                                                                         : QStringLiteral("lines"))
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
  return renderTranscriptLines(app_->transcript(), blockCache_, width);
}

QVector<CliLine> CliTui::renderTranscriptLines(const Transcript &transcript,
                                              QVector<CachedBlock> &cache, int width)
{
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  QVector<Line> out;
  const QVector<TranscriptBlock> &blocks = transcript.blocks();
  const int startBlock = qMax(0, int(blocks.size()) - 400);
  if (int(cache.size()) < int(blocks.size())) cache.resize(blocks.size());
  // Release cached rendered lines for scrolled-out history beyond 400 blocks.
  for (int j = 0; j < startBlock; ++j) {
    if (!cache[j].lines.isEmpty()) {
      cache[j].lines.clear();
      cache[j].signature.clear();
    }
  }
  for (int i = startBlock; i < blocks.size(); ++i) {
    const TranscriptBlock &block = blocks.at(i);
    QString signature = block.messageId + QLatin1Char('|') + QString::number(int(block.kind))
        + QLatin1Char('|') + QString::number(width) + QLatin1Char('|')
        + QString::number(palette().light ? 1 : 0) + QLatin1Char('|')
        + QString::number(block.streaming ? 1 : 0) + QLatin1Char('|')
        + QString::number(showReasoning_ ? 1 : 0) + QString::number(expandTools_ ? 1 : 0)
        + QLatin1Char('|') + QString::number(block.attempt)
        + QLatin1Char('|') + QString::number(qHash(block.text)) + QLatin1Char('|')
        + block.tool.id + block.tool.name + block.tool.status
        + QString::number(qHash(block.tool.output))
        + QLatin1Char('|') + QString::number(qHash(QJsonDocument(block.tool.extra.value(QStringLiteral("diff")).toObject()).toJson(QJsonDocument::Compact)))
        + QLatin1Char('|') + QString::number(qHash(QJsonDocument(block.tool.input).toJson(QJsonDocument::Compact)))
        + QLatin1Char('|') + QString::number(block.tool.startedAt)
        + QLatin1Char('|') + QString::number(block.tool.finishedAt);
    CachedBlock &cached = cache[i];
    if (cached.signature != signature) {
      cached.signature = signature;
      cached.lines = renderBlockLines(block, width, now);
    } else if (block.kind == TranscriptBlock::Kind::Tool
               && block.tool.status == QStringLiteral("running")) {
      // Spinner glyph depends on time; refresh the header line only.
      // Kind guard matters: TranscriptBlock::tool default-constructs with
      // status "running", so without it EVERY block's first line was
      // overwritten by an empty tool header (glyph-only) once its cache
      // signature stabilized — replies visibly vanished at turn end.
      if (!cached.lines.isEmpty()) cached.lines[0] = toolHeaderLine(block, now);
    } else if (block.kind == TranscriptBlock::Kind::Reasoning && block.streaming && !showReasoning_) {
      cached.lines = renderBlockLines(block, width, now);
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
  } else if (app_->hasPendingQuestion() && questionActive_ && !questionList_.isEmpty()) {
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
  // Claude Code-style command suggestions: "/command" in a fixed column,
  // dimmed one-line description after it, the selected row in the accent
  // colour (no chip), at most 6 rows windowed around the selection.
  QVector<Line> out;
  const QStringList matches = slashMatches();
  if (matches.isEmpty()) return out;
  constexpr int kMaxVisible = 6;
  const int total = int(matches.size());
  const int visibleCount = qMin(kMaxVisible, total);
  int start = 0;
  if (total > visibleCount) start = qBound(0, slashSelected_ - visibleCount / 2, total - visibleCount);
  int nameColumn = 0;
  for (int i = start; i < start + visibleCount; ++i) {
    nameColumn = qMax(nameColumn, cliTextWidth(matches.at(i)));
  }
  nameColumn = qMin(nameColumn, qMax(10, width / 3));
  for (int i = start; i < start + visibleCount; ++i) {
    const bool selected = i == slashSelected_;
    const QString name = matches.at(i);
    Line line;
    line.append(Seg{QStringLiteral("  "), QString()});
    QString shownName = name;
    while (cliTextWidth(shownName) > nameColumn && shownName.size() > 1) shownName.chop(1);
    line.append(Seg{shownName, sgrFor(selected ? ST_ACCENT : ST_SECONDARY)});
    const int pad = nameColumn - cliTextWidth(shownName) + 2;
    line.append(Seg{QString(qMax(1, pad), QLatin1Char(' ')), QString()});
    QString description = CliApp::slashCommandDescription(name);
    const int used = lineWidth(line);
    const int budget = width - used - 1;
    if (!description.isEmpty() && budget > 4) {
      if (cliTextWidth(description) > budget) {
        int cells = 0;
        int cut = 0;
        while (cut < description.size()) {
          const int w = cliTextWidth(QString(description.at(cut)));
          if (cells + w > budget - 1) break;
          cells += w;
          ++cut;
        }
        description = description.left(cut) + QStringLiteral("…");
      }
      line.append(Seg{description, sgrFor(selected ? ST_ACCENT : ST_MUTED)});
    }
    out.append(line);
  }
  return out;
}

namespace {

} // namespace

// Antigravity-style collapsible Queued Messages card above the composer:
// header with count badge + subtitle + chevron, and rows with [→] send now,
// [✎] edit into composer, [✕] delete.
QVector<CliLine> CliTui::renderQueuedMessagesLines(int width)
{
  QVector<Line> out;
  queuedVisibleCount_ = 0;
  const QVector<CliApp::QueuedMessage> items = app_->queuedMessages();
  if (items.isEmpty() || width < 28) return out;

  const QString borderSgr = sgrFor(ST_TERTIARY);
  const QString countText = QStringLiteral(" %1 ").arg(items.size());
  const QString title = QStringLiteral(" Queued Messages ");
  const QString subtitle = app_->isCompacting()
      ? QStringLiteral(" Waiting for compaction ")
      : QStringLiteral(" Sends after agent finishes working ");
  const QString chev = queueExpanded_ ? QStringLiteral(" ⌄ ") : QStringLiteral(" › ");

  Line top;
  top.append(Seg{QStringLiteral("╭"), borderSgr});
  top.append(Seg{title, sgrFor(ST_BOLD)});
  top.append(Seg{countText, sgrFor(ST_PRIMARY)});
  int used = 1 + cliTextWidth(title) + cliTextWidth(countText);
  const int chevW = cliTextWidth(chev);
  if (used + cliTextWidth(subtitle) + chevW + 3 <= width) {
    top.append(Seg{subtitle, sgrFor(ST_MUTED)});
    used += cliTextWidth(subtitle);
  }
  const int fill = qMax(0, width - used - chevW - 1);
  if (fill > 0) top.append(Seg{QString(fill, QChar(0x2500)), borderSgr});
  top.append(Seg{chev, sgrFor(ST_TERTIARY)});
  top.append(Seg{QStringLiteral("╮"), borderSgr});
  out.append(top);

  if (queueExpanded_) {
    constexpr int kMaxRows = 4;
    const int shown = qMin(kMaxRows, int(items.size()));
    queuedVisibleCount_ = shown;
    // Fixed right-side action controls: " →  ✎  ✕ " (width 11)
    const QString actions = QStringLiteral(" →  ✎  ✕ ");
    const int actW = cliTextWidth(actions);
    const int maxTextW = qMax(4, width - 4 - actW);
    for (int i = 0; i < shown; ++i) {
      QString preview = items[i].content.simplified();
      if (preview.isEmpty() && !items[i].attachments.isEmpty())
        preview = QStringLiteral("[%1 attachment%2]")
                      .arg(items[i].attachments.size())
                      .arg(items[i].attachments.size() == 1 ? QString() : QStringLiteral("s"));
      if (cliTextWidth(preview) > maxTextW) {
        int cut = preview.size();
        while (cut > 1 && cliTextWidth(preview.left(cut)) > maxTextW - 1) --cut;
        preview = preview.left(cut) + QStringLiteral("…");
      }
      const int pad = qMax(0, maxTextW - cliTextWidth(preview));
      Line row;
      row.append(Seg{QStringLiteral("│ "), borderSgr});
      row.append(Seg{preview, sgrFor(ST_TEXT)});
      if (pad > 0) row.append(Seg{QString(pad, QLatin1Char(' ')), QString()});
      row.append(Seg{QStringLiteral(" → "), sgrFor(ST_ACCENT)});
      row.append(Seg{QStringLiteral(" ✎ "), sgrFor(ST_SECONDARY)});
      row.append(Seg{QStringLiteral(" ✕ "), sgrFor(ST_DANGER)});
      row.append(Seg{QStringLiteral(" │"), borderSgr});
      out.append(row);
    }
    if (items.size() > shown) {
      const QString more = QStringLiteral("+%1 more queued").arg(items.size() - shown);
      const int pad = qMax(0, width - 4 - cliTextWidth(more));
      Line moreLine;
      moreLine.append(Seg{QStringLiteral("│ "), borderSgr});
      moreLine.append(Seg{more, sgrFor(ST_MUTED)});
      if (pad > 0) moreLine.append(Seg{QString(pad, QLatin1Char(' ')), QString()});
      moreLine.append(Seg{QStringLiteral(" │"), borderSgr});
      out.append(moreLine);
    }
  }

  Line bot;
  bot.append(Seg{QStringLiteral("╰") + QString(qMax(0, width - 2), QChar(0x2500)) + QStringLiteral("╯"),
                 borderSgr});
  out.append(bot);
  return out;
}

QVector<SubagentRow> CliTui::inlineSubagentRows() const
{
  QVector<SubagentRow> visible;
  for (const SubagentRow &row : app_->activeSubagents()) {
    if (row.active || row.state == QStringLiteral("failed")) visible.append(row);
  }
  return visible;
}

QVector<CliLine> CliTui::renderSubagentStripLines(int width, qint64 now)
{
  QVector<Line> out;
  if (app_->isViewingSubagent()) {
    const Session *active = app_->activeSession();
    const QString title = active && !active->title.isEmpty() ? active->title : QStringLiteral("Subagent");
    Line banner;
    banner.append(Seg{QStringLiteral(" ↩ "), sgrFor(ST_PRIMARY)});
    banner.append(Seg{QStringLiteral("Viewing subagent: ") + title, sgrFor(ST_BOLD)});
    banner.append(Seg{QStringLiteral("  (/back or Esc to return to parent task)"), sgrFor(ST_MUTED)});
    out.append(banner);
    return out;
  }
  const QVector<SubagentRow> visible = inlineSubagentRows();
  if (visible.isEmpty()) return out;
  // T3 Code INLINE_AGENT_LIMIT = 3 stacked rows in chat above the composer.
  const int showCount = qMin(kInlineSubagentLimit, int(visible.size()));
  for (int i = 0; i < showCount; ++i) {
    const SubagentRow &row = visible.at(i);
    Line line;
    line.append(Seg{QStringLiteral(" "), QString()});
    if (row.active) {
      static const QStringList kSubFrames = {
          QStringLiteral("●·○·"), QStringLiteral("·●·○"),
          QStringLiteral("○·●·"), QStringLiteral("·○·●")};
      line.append(Seg{kSubFrames.at(int((now / 120) % kSubFrames.size())) + QLatin1Char(' '),
                      sgrFor(ST_PRIMARY)});
    } else if (row.state == QStringLiteral("failed")) {
      line.append(Seg{QStringLiteral("✗ "), sgrFor(ST_DANGER)});
    } else if (row.state == QStringLiteral("cancelled") || row.state == QStringLiteral("interrupted")) {
      line.append(Seg{QStringLiteral("■ "), sgrFor(ST_MUTED)});
    } else {
      line.append(Seg{QStringLiteral("✓ "), sgrFor(ST_SUCCESS)});
    }
    line.append(Seg{row.label, sgrFor(ST_BOLD)});
    if (!row.role.isEmpty() && row.role != row.label) {
      line.append(Seg{QStringLiteral(" [%1]").arg(row.role), sgrFor(ST_MUTED)});
    }
    QString right;
    if (row.tokens > 0) right += formatTokens(row.tokens) + QStringLiteral(" tok");
    if (row.elapsedMs > 0) {
      if (!right.isEmpty()) right += QStringLiteral(" · ");
      right += formatElapsed(row.elapsedMs);
    }
    if (showCount == 1 && i == 0) {
      if (!right.isEmpty()) right += QStringLiteral(" · ");
      right += QStringLiteral("/agents");
    }
    const int leftBase = lineWidth(line);
    const int rightW = cliTextWidth(right);
    const int previewBudget = qMax(0, width - leftBase - rightW - 4);
    if (!row.action.isEmpty() && previewBudget > 8) {
      QString preview = row.action.simplified();
      if (cliTextWidth(preview) > previewBudget) preview = preview.left(qMax(1, previewBudget - 1)) + QStringLiteral("…");
      line.append(Seg{QStringLiteral("  ") + preview, sgrFor(row.state == QStringLiteral("failed") ? ST_DANGER : ST_TERTIARY)});
    }
    const int used = lineWidth(line);
    if (!right.isEmpty() && used + 2 + rightW <= width) {
      line.append(Seg{QString(width - used - rightW, QLatin1Char(' ')), QString()});
      line.append(Seg{right, sgrFor(ST_MUTED)});
    }
    out.append(line);
  }
  if (visible.size() > showCount) {
    out.append(styledLine(QStringLiteral("   +%1 more subagent%2 — /agents to inspect or cancel")
                              .arg(visible.size() - showCount)
                              .arg(visible.size() - showCount == 1 ? QString() : QStringLiteral("s")),
                          ST_MUTED));
  }
  return out;
}

QVector<CliLine> CliTui::renderPickerLines(int width, int rows, int *cursorCol)
{
  *cursorCol = -1;
  const QString title = pickerKind_ == PickerKind::Model ? QStringLiteral("Select model")
      : pickerKind_ == PickerKind::Effort ? QStringLiteral("Reasoning effort")
      : pickerKind_ == PickerKind::Session ? QStringLiteral("Sessions")
      : pickerKind_ == PickerKind::Agents ? QStringLiteral("Subagents & workers (Enter open · x cancel)")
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

// Welcome panel for an empty thread: our quantum mark animating at the top,
// then who you are, the active model and the workspace - plus a "what's new"
// column when the terminal is wide enough. Unique to the LazyCode CLI.
QVector<CliLine> CliTui::welcomeLines(int width, qint64 now)
{
  QVector<Line> out;
  const QStringList mark = quantumMarkLines(int(now / 120));
  const QString profile = app_->settings().profileName;
  const QString welcome = profile.isEmpty()
      ? QStringLiteral("Welcome to LazyCode!")
      : QStringLiteral("Welcome back %1!").arg(profile);
  const QString effort = app_->settings().reasoningEffort;
  const QString modelLine = app_->effectiveModelDisplay()
      + (effort == QStringLiteral("auto") ? QString() : QStringLiteral(" · ") + effort.left(1).toUpper() + effort.mid(1));
  QString workspace = app_->workspaceRoot();
  const QString home = QDir::homePath();
  if (!home.isEmpty() && workspace.startsWith(home)) workspace = QStringLiteral("~") + workspace.mid(home.size());

  const int w = qMax(40, width);
  // Left panel: welcome + mark + model + workspace. Right panel (wide
  // terminals): what's new / tips.
  const bool twoColumn = w >= 78;
  const int leftW = twoColumn ? qMin(46, w / 2) : w;
  const int rightW = twoColumn ? w - leftW : 0;

  QStringList leftBody;
  leftBody << QString();
  leftBody << welcome;
  leftBody << QString();
  leftBody += mark;
  leftBody << QString();
  leftBody << modelLine;
  leftBody << workspace;
  QStringList rightBody;
  if (twoColumn) {
    rightBody << QStringLiteral("What's new");
    rightBody << QStringLiteral(" · /model picker with live catalogs");
    rightBody << QStringLiteral(" · markdown tables in replies");
    rightBody << QStringLiteral(" · scrollable multi-line composer");
    rightBody << QStringLiteral(" · Shift+Enter for a new line");
    rightBody << QString();
    rightBody << QStringLiteral("Tips");
    rightBody << QStringLiteral(" · Ctrl+O expands tool output");
    rightBody << QStringLiteral(" · Ctrl+R toggles reasoning");
    rightBody << QStringLiteral(" · /help for every command");
  }
  const int bodyRows = qMax(int(leftBody.size()), int(rightBody.size()));
  const int innerLeft = leftW - 4;
  const int innerRight = rightW > 0 ? rightW - 3 : 0;
  const auto centered = [](const QString &text, int cells) {
    const int pad = qMax(0, (cells - cliTextWidth(text)) / 2);
    QString t = text;
    while (cliTextWidth(t) > cells && t.size() > 1) t.chop(1);
    return QString(pad, QLatin1Char(' ')) + t;
  };
  // Top border with the brand on it.
  {
    Line top;
    const QString label = QStringLiteral(" ◆ LazyCode CLI %1 ").arg(QStringLiteral(LAZYCODER_VERSION));
    top.append(Seg{QStringLiteral("╭"), sgrFor(ST_TERTIARY)});
    top.append(Seg{QChar(0x2500) + label, sgrFor(ST_PRIMARY)});
    top.append(Seg{QString(qMax(0, leftW - 3 - cliTextWidth(label)), QChar(0x2500)), sgrFor(ST_TERTIARY)});
    top.append(Seg{QStringLiteral("╮"), sgrFor(ST_TERTIARY)});
    if (twoColumn) top.append(Seg{QString(qMax(0, rightW - 1), QChar(0x2500)) + QChar(0x256e), sgrFor(ST_TERTIARY)});
    out.append(top);
  }
  for (int i = 0; i < bodyRows; ++i) {
    Line line;
    line.append(Seg{QStringLiteral("│ "), sgrFor(ST_TERTIARY)});
    const bool markRow = i >= 3 && i < 3 + mark.size();
    QString leftText;
    int leftStyle = ST_SECONDARY;
    if (markRow) {
      leftText = centered(mark.at(i - 3), innerLeft - 1);
      leftStyle = ST_PRIMARY;
    } else if (i == 1) {
      leftText = centered(i < leftBody.size() ? leftBody.at(i) : QString(), innerLeft - 1);
      leftStyle = ST_BOLD;
    } else {
      leftText = i < leftBody.size() ? leftBody.at(i) : QString();
      if (cliTextWidth(leftText) > innerLeft - 1) {
        int cut = leftText.size();
        while (cut > 1 && cliTextWidth(leftText.left(cut)) > innerLeft - 2) --cut;
        leftText = leftText.left(cut) + QStringLiteral("…");
      }
    }
    line.append(Seg{leftText, sgrFor(leftStyle)});
    line.append(Seg{QString(qMax(0, innerLeft - cliTextWidth(leftText)), QLatin1Char(' ')), QString()});
    line.append(Seg{QStringLiteral(" │"), sgrFor(ST_TERTIARY)});
    if (twoColumn) {
      line.append(Seg{QStringLiteral(" "), QString()});
      const QString right = i < rightBody.size() ? rightBody.at(i) : QString();
      const bool section = right == QStringLiteral("What's new") || right == QStringLiteral("Tips");
      QString rightText = right;
      if (cliTextWidth(rightText) > innerRight - 1) {
        int cut = rightText.size();
        while (cut > 1 && cliTextWidth(rightText.left(cut)) > innerRight - 2) --cut;
        rightText = rightText.left(cut) + QStringLiteral("…");
      }
      line.append(Seg{rightText, sgrFor(section ? ST_PRIMARY : ST_SECONDARY)});
      line.append(Seg{QString(qMax(0, innerRight - cliTextWidth(rightText)), QLatin1Char(' ')), QString()});
      line.append(Seg{QStringLiteral(" │"), sgrFor(ST_TERTIARY)});
    }
    out.append(line);
  }
  {
    Line bottom;
    bottom.append(Seg{QStringLiteral("╰") + QString(qMax(0, leftW - 2), QChar(0x2500)) + QChar(0x256f),
                      sgrFor(ST_TERTIARY)});
    if (twoColumn)
      bottom.append(Seg{QString(qMax(0, rightW - 1), QChar(0x2500)) + QChar(0x256f), sgrFor(ST_TERTIARY)});
    out.append(bottom);
  }
  return out;
}

// /btw split pane: bordered side transcript with a visible close hint.
// Only this pane is cancellable - the main screen is the main thing.
int CliTui::sideWidth(int avail) const
{
  const int minSide = qMin(24, avail / 2);
  return qBound(minSide, int(avail * splitRatio_), qMax(minSide, avail - minSide));
}

// Shared loading spinner (Claude Code style): an entangled pair orbiting
// while a verb names what the model is doing.
static QString spinnerGlyph(qint64 now)
{
  static const QStringList kEntangle = {QStringLiteral("●·○·"), QStringLiteral("·●·○"),
                                        QStringLiteral("○·●·"), QStringLiteral("·○·●")};
  return kEntangle.at(int((now / 120) % kEntangle.size()));
}

static QString spinnerVerb(const QString &key, qint64 now)
{
  static const QStringList kVerbs = {QStringLiteral("Working"), QStringLiteral("Thinking"),
                                     QStringLiteral("Levitating"), QStringLiteral("Pondering"),
                                     QStringLiteral("Cogitating"), QStringLiteral("Cooking"),
                                     QStringLiteral("Crafting"), QStringLiteral("Orchestrating"),
                                     QStringLiteral("Synthesizing"), QStringLiteral("Reasoning")};
  return kVerbs.at(int((now / 8000 + qHash(key) % 997) % kVerbs.size()));
}

QVector<CliLine> CliTui::renderBtwLines(int width, int rows, bool highlight)
{
  QVector<Line> out;
  if (rows < 3) return out;
  // The pane's left border doubles as the split divider: it lights up
  // (hover) and brightens while dragged, since terminals can't change the
  // mouse cursor into a resize pointer.
  const int border = highlight ? ST_PRIMARY : ST_TERTIARY;
  QString title =
      QStringLiteral(" btw · Context from · %1 ").arg(app_->sideContextLabel());
  const QString close = app_->sideIsRunning() ? QStringLiteral(" ⇔ drag · ✕ Esc cancels ")
                                              : QStringLiteral(" ⇔ drag · ✕ Esc closes ");
  // A narrow split must keep the box intact: elide the context label first.
  const int room = width - 2 - cliTextWidth(close);
  while (!title.isEmpty() && cliTextWidth(title) > room) title.chop(1);
  Line top;
  top.append(Seg{QStringLiteral("╭"), sgrFor(border)});
  top.append(Seg{title, sgrFor(ST_ACCENT)});
  const int used = 1 + cliTextWidth(title);
  const int dashes = width - used - cliTextWidth(close) - 1;
  top.append(Seg{QString(qMax(0, dashes), QChar(0x2500)), sgrFor(border)});
  top.append(Seg{close, sgrFor(ST_MUTED)});
  top.append(Seg{QStringLiteral("╮"), sgrFor(border)});
  out.append(top);

  const bool sideRunning = app_->sideIsRunning();
  const int contentRows = rows - 2 - (sideRunning ? 1 : 0);
  const QVector<Line> sideLines = renderTranscriptLines(app_->sideTranscript(), sideBlockCache_, width - 4);
  const int total = int(sideLines.size());
  const int start = qMax(0, total - contentRows);
  for (int i = 0; i < contentRows; ++i) {
    Line line;
    line.append(Seg{QStringLiteral("│ "), sgrFor(border)});
    if (start + i < total) line += sideLines.at(start + i);
    const int w = lineWidth(line);
    if (w < width - 2) line.append(Seg{QString(width - 2 - w, QLatin1Char(' ')), QString()});
    line.append(Seg{QStringLiteral("│"), sgrFor(border)});
    out.append(line);
  }
  if (sideRunning) {
    // In-flow loading row for the btw turn, like the main spinner.
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    Line spinner;
    spinner.append(Seg{QStringLiteral("│ "), sgrFor(border)});
    spinner.append(Seg{spinnerGlyph(now) + QLatin1Char(' '), sgrFor(ST_PRIMARY)});
    spinner.append(Seg{spinnerVerb(app_->sideSessionId(), now) + QStringLiteral("…"),
                       sgrFor(ST_SECONDARY)});
    const qint64 elapsed = app_->sideElapsedMs();
    if (elapsed > 0)
      spinner.append(Seg{QStringLiteral(" (%1)").arg(formatElapsed(elapsed)), sgrFor(ST_MUTED)});
    const int w = lineWidth(spinner);
    if (w < width - 2) spinner.append(Seg{QString(width - 2 - w, QLatin1Char(' ')), QString()});
    spinner.append(Seg{QStringLiteral("│"), sgrFor(border)});
    out.append(spinner);
  }
  Line bottom;
  bottom.append(Seg{QStringLiteral("╰") + QString(qMax(0, width - 2), QChar(0x2500)) + QChar(0x256f),
                    sgrFor(border)});
  out.append(bottom);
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

// Brand splash: pulsing diamond above a typewriter "LazyCode" with a
// shimmering underline. Runs on the same 50ms tick; renderNow() hands
// over to the real UI once introEndMs_ passes.
void CliTui::renderIntro(qint64 now, int cols, int rows)
{
  const qint64 elapsed = introEndMs_ - now; // ms remaining
  const int frame = int((850 - elapsed) / 50);
  const QString name = QStringLiteral("LazyCode");
  const int revealed = qBound(0, (frame - 3) * 2, int(name.size()));
  const QString shown = name.left(revealed);
  const QString cursorMark = revealed < name.size() ? QStringLiteral("▏") : QString();

  QVector<Line> frameLines;
  for (int i = 0; i < rows; ++i) frameLines.append(Line());
  const QStringList mark = quantumMarkLines(int(now / 120));
  const int mid = rows / 2 - 2 - mark.size() / 2;
  for (int m = 0; m < mark.size(); ++m) {
    const int row = mid + m;
    if (row < 0 || row >= rows) continue;
    const int pad = qMax(0, (cols - cliTextWidth(mark.at(m))) / 2);
    frameLines[row] = Line{Seg{QString(pad, QLatin1Char(' ')), QString()},
                           Seg{mark.at(m), sgrFor(m == mark.size() / 2 ? ST_PRIMARY : ST_ACCENT)}};
  }
  {
    Line title;
    title.append(Seg{shown, sgrFor(ST_BOLD)});
    if (!cursorMark.isEmpty()) title.append(Seg{cursorMark, sgrFor(ST_PRIMARY)});
    int w = 0;
    for (const auto &seg : title) w += cliTextWidth(seg.text);
    title.insert(0, Seg{QString(qMax(0, (cols - w) / 2), QLatin1Char(' ')), QString()});
    const int titleRow = mid + mark.size() + 1;
    if (titleRow >= 0 && titleRow < rows) frameLines[titleRow] = title;
  }
  if (revealed >= name.size()) {
    // Shimmer underline sweeping across the width of the name.
    const int span = qMin(24, cols - 4);
    const int head = frame % (span * 2);
    Line shimmer;
    shimmer.append(Seg{QString(qMax(0, (cols - span) / 2), QLatin1Char(' ')), QString()});
    for (int i = 0; i < span; ++i) {
      const int dist = qAbs(i - head);
      const QString ch = QStringLiteral("─");
      shimmer.append(Seg{ch, sgrFor(dist < 3 ? ST_PRIMARY : ST_MUTED)});
    }
    const int shimmerRow = mid + mark.size() + 2;
    if (shimmerRow >= 0 && shimmerRow < rows) frameLines[shimmerRow] = shimmer;
  }
  QString out = QStringLiteral("\x1b[H");
  const QString bg = sgrFor(ST_BG);
  for (int i = 0; i < frameLines.size(); ++i) {
    if (i > 0) out += QStringLiteral("\r\n");
    out += lineToAnsi(frameLines.at(i), bg) + QStringLiteral("\x1b[K");
  }
  out += QStringLiteral("\x1b[0m\x1b[?25l");
  cliWriteStdout(out);
  prevFrame_.clear(); // force a full redraw when the real UI takes over
}

// One composer box: rounded border, ❯ prompt, live markdown tinting of the
// line being typed, windowed around the cursor when taller than
// kMaxEditorRows. Shared by the single composer and the /btw split's two.
QVector<CliLine> CliTui::renderComposerBox(const QString &text, int cursor, int boxW, int scroll,
                                          const QString &placeholder, bool focused,
                                          int *cursorRow, int *cursorCol)
{
  QVector<Line> out;
  const EditorLayout layout = layoutFor(text, cursor, boxW - 5);
  const int totalRows = qMax(1, int(layout.lines.size()));
  const int visibleRows = qMin(kMaxEditorRows, totalRows);
  int windowStart = 0;
  if (totalRows > kMaxEditorRows) {
    const int maxStart = totalRows - kMaxEditorRows;
    if (scroll >= 0) {
      windowStart = qBound(0, scroll, maxStart);
    } else {
      windowStart = qBound(0, layout.cursorLine - kMaxEditorRows + 1, maxStart);
      if (layout.cursorLine < windowStart) windowStart = layout.cursorLine;
      if (layout.cursorLine >= windowStart + kMaxEditorRows)
        windowStart = layout.cursorLine - kMaxEditorRows + 1;
    }
  }
  if (cursorRow) *cursorRow = 1 + layout.cursorLine - windowStart;
  if (cursorCol) *cursorCol = 5 + layout.cursorCol;

  const auto styledEditorLine = [&](const QString &lineText, bool heading) {
    Line line;
    if (heading) {
      line.append(Seg{lineText, sgrFor(ST_HEADING)});
      return line;
    }
    QString pending;
    const auto flushPending = [&]() {
      if (!pending.isEmpty()) {
        line.append(Seg{pending, sgrFor(ST_TEXT)});
        pending.clear();
      }
    };
    int i = 0;
    while (i < lineText.size()) {
      const QChar ch = lineText.at(i);
      if (ch == QLatin1Char('`')) {
        const int end = lineText.indexOf(QLatin1Char('`'), i + 1);
        if (end > i) {
          flushPending();
          line.append(Seg{lineText.mid(i, end - i + 1), sgrFor(ST_CODE)});
          i = end + 1;
          continue;
        }
      } else if (ch == QLatin1Char('*') && i + 1 < lineText.size()
                 && lineText.at(i + 1) == QLatin1Char('*')) {
        const int end = lineText.indexOf(QStringLiteral("**"), i + 2);
        const int after = lineText.indexOf(QLatin1Char('*'), i + 2);
        if (end > i + 1 && after == end) {
          flushPending();
          line.append(Seg{lineText.mid(i, end - i + 2), sgrFor(ST_BOLD)});
          i = end + 2;
          continue;
        }
      }
      pending += ch;
      ++i;
    }
    flushPending();
    return line;
  };

  Line top;
  {
    // ╭────╮ with hidden-line markers: ▲N above, ▼N below.
    const int hiddenAbove = windowStart;
    const int hiddenBelow = totalRows - (windowStart + visibleRows);
    QString above = hiddenAbove > 0 ? QStringLiteral(" ▲%1").arg(hiddenAbove) : QString();
    QString below = hiddenBelow > 0 ? QStringLiteral("▼%1 ").arg(hiddenBelow) : QString();
    const int used = 2 + cliTextWidth(above) + cliTextWidth(below);
    top.append(Seg{QStringLiteral(" ╭"), sgrFor(ST_TERTIARY)});
    if (!above.isEmpty()) top.append(Seg{above, sgrFor(ST_PRIMARY)});
    top.append(Seg{QString(qMax(0, boxW - used), QChar(0x2500)), sgrFor(ST_TERTIARY)});
    if (!below.isEmpty()) top.append(Seg{below, sgrFor(ST_PRIMARY)});
    top.append(Seg{QString(QChar(0x256e)), sgrFor(ST_TERTIARY)});
  }
  out.append(top);
  const QStringList &allEditorLines = layout.lines.isEmpty()
      ? QStringList{QString()}
      : layout.lines;
  for (int vi = 0; vi < visibleRows; ++vi) {
    const int i = windowStart + vi;
    Line line;
    line.append(Seg{QStringLiteral(" │ "), sgrFor(ST_TERTIARY)});
    line.append(Seg{vi == 0 && windowStart == 0 ? QStringLiteral("❯ ") : QStringLiteral("  "),
                    sgrFor(focused ? ST_PRIMARY : ST_MUTED)});
    if (text.isEmpty()) {
      line.append(Seg{placeholder, sgrFor(ST_MUTED)});
    } else {
      const QString &lineText = allEditorLines.at(qMin(i, int(allEditorLines.size()) - 1));
      const int charStart = i < layout.lineStarts.size() ? layout.lineStarts.at(i) : 0;
      const bool logicalStart = charStart == 0
          || (charStart < text.size() && text.at(charStart - 1) == QLatin1Char('\n'));
      const bool heading = logicalStart && lineText.startsWith(QLatin1Char('#'));
      line += styledEditorLine(lineText, heading);
    }
    const int usedCells = lineWidth(line);
    const int padTo = boxW; // margin + box interior (excl. right border)
    if (usedCells < padTo) line.append(Seg{QString(padTo - usedCells, QLatin1Char(' ')), QString()});
    line.append(Seg{QStringLiteral("│"), sgrFor(ST_TERTIARY)});
    out.append(line);
  }
  Line bottom;
  bottom.append(Seg{QStringLiteral(" ╰") + QString(qMax(0, boxW - 2), QChar(0x2500))
                        + QChar(0x256f),
                    sgrFor(ST_TERTIARY)});
  out.append(bottom);
  return out;
}

void CliTui::renderNow()
{
  if (!started_ || finished_) return;
  const QSize size = terminal_.screenSize();
  const int cols = qMax(20, size.width());
  const int rows = qMax(8, size.height());
  const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
  if (introEndMs_ > nowMs) {
    renderIntro(nowMs, cols, rows);
    return;
  }
  if (introEndMs_ > 0) {
    introEndMs_ = 0;
    cliWriteStdout(QStringLiteral("\x1b[2J"));
  }
  // Usable width: keep the last column spare so no line ever reaches the
  // edge column (autowrap/clip hazard on some terminals).
  const int avail = qMax(10, cols - 1);
  lastSize_ = size;
  const bool light = palette().light;
  Q_UNUSED(light);
  const qint64 now = QDateTime::currentMSecsSinceEpoch();

  // Claude Code-style layout: no persistent header. The thread owns the
  // screen; model/effort/context live in the footer right and the
  // spinner runs in-flow above the prompt. The composer itself is a full
  // rounded rectangle (like the desktop app) that grows with
  // Shift+Enter lines instead of scrolling away.
  QVector<Line> frame;

  // Composer geometry first (thread height depends on it). With the /btw
  // split open there are two composers side by side, one under each pane.
  const bool showSide = app_->btwOpen() && overlay_ == Overlay::None;
  // A split closed via session switch leaves sideFocused_ set until the
  // next keypress syncs it (handleKey); render as main-focused meanwhile.
  const bool effectiveSideFocused = sideFocused_ && app_->btwOpen();
  const int sideCols = showSide ? sideWidth(avail) : 0;
  const int mainCols = showSide ? qMax(10, avail - sideCols) : avail;
  const int mainBoxW = qMax(3, (showSide ? mainCols : avail) - 1);
  const int sideBoxW = showSide ? qMax(3, sideCols - 1) : 0;
  const EditorDraft mainEditor = draftFor(false);
  const EditorDraft sideEditor = showSide ? draftFor(true) : EditorDraft{};
  const int editorVisibleRows = qMin(
      kMaxEditorRows, qMax(1, int(layoutFor(mainEditor.text, mainEditor.cursor, mainBoxW - 5).lines.size())));
  const int sideVisibleRows = showSide ? qMin(
      kMaxEditorRows, qMax(1, int(layoutFor(sideEditor.text, sideEditor.cursor, sideBoxW - 5).lines.size()))) : 0;
  const int composerRows = qMax(editorVisibleRows, sideVisibleRows) + 2; // lines + top/bottom borders
  const bool showSlashMenu = !effectiveSideFocused && overlay_ == Overlay::None && !app_->hasPendingApproval()
      && !app_->hasPendingPlan() && !app_->hasPendingQuestion() && !slashMatches().isEmpty()
      && !editor_.contains(QLatin1Char('\n'));
  const int slashRows = showSlashMenu ? int(renderSlashMenuLines(avail).size()) : 0;

  // Pending panel (above composer, capped).
  int pendingCursorRow = -1;
  int pendingCursorCol = -1;
  QVector<Line> pendingLines;
  const int pendingCap = qMax(4, rows / 3);
  if (overlay_ == Overlay::None) {
    pendingLines = renderPendingLines(avail, pendingCap, &pendingCursorRow, &pendingCursorCol);
  }
  const int pendingRows = int(pendingLines.size());

  // Subagent inline strip / child-transcript return banner (above composer).
  const QVector<Line> subagentLines =
      overlay_ == Overlay::None ? renderSubagentStripLines(avail, now) : QVector<Line>();
  const int subagentRows = int(subagentLines.size());

  // Queued Messages panel (above composer, right under subagent/pending).
  const QVector<Line> queuedLines =
      overlay_ == Overlay::None ? renderQueuedMessagesLines(mainBoxW) : QVector<Line>();
  const int queuedRows = int(queuedLines.size());

  const int footerRows = 2;
  const bool compacting = overlay_ == Overlay::None && app_->isCompacting();
  const bool running = overlay_ == Overlay::None && (app_->isRunning() || compacting);
  const int spinnerRows = running ? 1 : 0;
  const int threadRows =
      qMax(1, rows - footerRows - composerRows - slashRows - pendingRows - subagentRows - queuedRows - spinnerRows);

  int pickerCursorCol = -1;
  QVector<Line> mainLines;
  if (overlay_ == Overlay::Picker) {
    const QVector<Line> pickerLines = renderPickerLines(avail, threadRows, &pickerCursorCol);
    mainLines += pickerLines;
    while (int(mainLines.size()) < threadRows) mainLines.append(Line());
  } else if (overlay_ == Overlay::Help) {
    mainLines = renderHelpLines(avail, threadRows);
  } else {
    // spinnerRows was already subtracted from threadRows above (avoid double subtraction).
    const int bodyRows = qMax(1, threadRows);
    QVector<Line> threadLines = renderThreadLines(qMax(10, mainCols - 1));
    if (threadLines.isEmpty()) {
      threadLines = welcomeLines(qMax(10, mainCols - 1), now);
    }
    const int total = int(threadLines.size());
    int start = 0;
    if (pinned_) {
      start = qMax(0, total - bodyRows);
    } else {
      const int maxScroll = qMax(0, total - bodyRows);
      scrollFromBottom_ = qBound(0, scrollFromBottom_, maxScroll);
      start = qMax(0, total - bodyRows - scrollFromBottom_);
    }
    for (int i = start; i < total && int(mainLines.size()) < bodyRows; ++i) {
      Line line;
      line.append(Seg{QStringLiteral(" "), QString()});
      line += threadLines.at(i);
      mainLines.append(line);
    }
    while (int(mainLines.size()) < bodyRows) mainLines.append(Line());
  }

  // In-flow spinner (T3/Claude style): ✻ Verb… (elapsed · ↓ tokens).
  if (running) {
    Line spinner;
    spinner.append(Seg{QStringLiteral(" "), QString()});
    spinner.append(Seg{spinnerGlyph(now) + QLatin1Char(' '), sgrFor(ST_PRIMARY)});
    if (compacting && !app_->isRunning()) {
      const qint64 elapsed = app_->compactionElapsedMs();
      spinner.append(Seg{QStringLiteral("Compacting context…"), sgrFor(ST_SECONDARY)});
      if (elapsed > 0) {
        spinner.append(Seg{QStringLiteral(" (%1)").arg(formatElapsed(elapsed)), sgrFor(ST_MUTED)});
      }
    } else {
      int activeSubCount = 0;
      for (const SubagentRow &sr : app_->activeSubagents()) {
        if (sr.active) ++activeSubCount;
      }
      const QString sessionKey = app_->activeSession() ? app_->activeSession()->id : QString();
      const QString verb = activeSubCount > 0
          ? (activeSubCount == 1 ? QStringLiteral("Waiting on a subagent")
                                 : QStringLiteral("Waiting on %1 subagents").arg(activeSubCount))
          : spinnerVerb(sessionKey, now);
      const qint64 liveTokens = app_->liveOutputTokens();
      QString detail = QStringLiteral(" (%1").arg(formatElapsed(app_->turnElapsedMs()));
      if (liveTokens > 0) detail += QStringLiteral(" · ↓ %1 tokens").arg(formatTokens(liveTokens));
      const double speed = app_->liveTokensPerSecond();
      if (speed > 0) detail += QStringLiteral(" · %1 tok/s").arg(speed, 0, 'f', 0);
      detail += QLatin1Char(')');
      spinner.append(Seg{verb + QStringLiteral("…"), sgrFor(ST_SECONDARY)});
      spinner.append(Seg{detail, sgrFor(ST_MUTED)});
    }
    mainLines.append(spinner);
  }
  while (int(mainLines.size()) < threadRows + spinnerRows) mainLines.append(Line());

  // /btw split pane (its own transcript, closable with Esc - the main
  // screen is never closed): rendered beside the thread, sharing its rows.
  const int paneRows = threadRows + spinnerRows;
  if (showSide) {
    const QVector<Line> sideLines = renderBtwLines(sideCols, paneRows, hoverDivider_ || splitDrag_);
    for (int i = 0; i < paneRows; ++i) {
      Line row = mainLines.at(i);
      const int width = lineWidth(row);
      if (width < mainCols) row.append(Seg{QString(mainCols - width, QLatin1Char(' ')), QString()});
      row += sideLines.value(i);
      frame.append(row);
    }
  } else {
    frame += mainLines;
  }

  // Slash menu (above composer)
  if (showSlashMenu) {
    const QVector<Line> menu = renderSlashMenuLines(avail);
    frame += menu;
  }

  // Subagent inline strip / child banner (above composer)
  subagentTopRow_ = int(frame.size());
  subagentStripRows_ = int(subagentLines.size());
  frame += subagentLines;

  // Pending panel (above composer)
  frame += pendingLines;

  // Queued Messages panel (right above composer)
  if (!queuedLines.isEmpty()) {
    queuedTopRow_ = int(frame.size());
    queuedRows_ = int(queuedLines.size());
    queuedWidth_ = mainBoxW;
    frame += queuedLines;
  } else {
    queuedTopRow_ = -1;
    queuedRows_ = 0;
    queuedWidth_ = 0;
  }

  // Composer(s): rounded rectangle(s) aligned with the panes above - one when
  // the /btw split is closed, one under each pane when it is open.
  const int composerTopRow = int(frame.size());
  int composerCursorRow = -1;
  int composerCursorCol = -1;
  {
    int leftCursorRow = -1;
    int leftCursorCol = -1;
    const QVector<Line> left = renderComposerBox(
        mainEditor.text, mainEditor.cursor, mainBoxW, mainEditor.scroll,
        QStringLiteral("Ask LazyCode anything…  (/ for commands)"), !effectiveSideFocused,
        &leftCursorRow, &leftCursorCol);
    if (!showSide) {
      frame += left;
      composerCursorRow = composerTopRow + leftCursorRow;
      composerCursorCol = leftCursorCol;
    } else {
      int rightCursorRow = -1;
      int rightCursorCol = -1;
      const QVector<Line> right = renderComposerBox(
          sideEditor.text, sideEditor.cursor, sideBoxW, sideEditor.scroll,
          QStringLiteral("Ask btw…"), effectiveSideFocused, &rightCursorRow, &rightCursorCol);
      // Equal-height boxes: pad the shorter one with empty interior rows
      // so both bottom borders stay on the same row.
      const int targetRows = qMax(int(left.size()), int(right.size()));
      const auto padBox = [&](QVector<Line> box, int boxWidth) {
        while (int(box.size()) < targetRows) {
          Line blank;
          blank.append(Seg{QStringLiteral(" │ "), sgrFor(ST_TERTIARY)});
          if (3 < boxWidth) blank.append(Seg{QString(boxWidth - 3, QLatin1Char(' ')), QString()});
          blank.append(Seg{QStringLiteral("│"), sgrFor(ST_TERTIARY)});
          box.insert(box.size() - 1, blank);
        }
        return box;
      };
      const QVector<Line> leftRows = padBox(left, mainBoxW);
      const QVector<Line> rightRows = padBox(right, sideBoxW);
      for (int i = 0; i < targetRows; ++i) {
        Line row = leftRows.value(i);
        const int width = lineWidth(row);
        if (width < mainCols) row.append(Seg{QString(mainCols - width, QLatin1Char(' ')), QString()});
        row += rightRows.value(i);
        frame.append(row);
      }
      if (effectiveSideFocused) {
        composerCursorRow = composerTopRow + rightCursorRow;
        composerCursorCol = mainCols + rightCursorCol;
      } else {
        composerCursorRow = composerTopRow + leftCursorRow;
        composerCursorCol = leftCursorCol;
      }
    }
  }
  composerTopRow_ = composerTopRow;
  composerRows_ = int(frame.size()) - composerTopRow;
  composerSideStart_ = showSide ? mainCols + 1 : -1;

  // Footer (2 rows): status left, model/effort/context right (CC style).
  {
    Line status;
    status.append(Seg{QStringLiteral(" "), QString()});
    if (now < toastUntilMs_ && !toastText_.isEmpty()) {
      status.append(Seg{toastError_ ? QStringLiteral("✗ ") : QStringLiteral("• "), sgrFor(toastError_ ? ST_DANGER : ST_ACCENT)});
      QString text = toastText_.simplified();
      if (cliTextWidth(text) > avail - 4) text = text.left(avail - 6) + QStringLiteral("…");
      status.append(Seg{text, sgrFor(toastError_ ? ST_DANGER : ST_SECONDARY)});
    } else {
      // Permission state lives where "Ready" used to be (it is what the
      // next turn will run with): Full access is flagged in warning colour.
      const AppSettings &permissions = app_->settings();
      const bool full = permissions.permissionRead && permissions.permissionWrite
          && permissions.permissionCommands;
      const QString label = permissionSummary(permissions.permissionRead,
                                              permissions.permissionWrite,
                                              permissions.permissionCommands);
      status.append(Seg{QStringLiteral("● %1").arg(label),
                        sgrFor(full ? ST_WARNING
                                    : permissions.permissionRead ? ST_SUCCESS : ST_MUTED)});
      if (app_->isCompacting()) {
        status.append(Seg{QStringLiteral(" · compacting"), sgrFor(ST_TERTIARY)});
      } else if (app_->isRunning()) {
        status.append(Seg{QStringLiteral(" · working"), sgrFor(ST_TERTIARY)});
      }
      if (app_->queuedCount() > 0) {
        status.append(Seg{QStringLiteral(" · %1 queued").arg(app_->queuedCount()), sgrFor(ST_TERTIARY)});
      }
    }
    // Right-aligned: effort glyph + model + context size.
    {
      const QString effort = app_->settings().reasoningEffort;
      const QString glyph = effort == QStringLiteral("minimal") || effort == QStringLiteral("low")
          ? QStringLiteral("○")
          : effort == QStringLiteral("medium") ? QStringLiteral("◐")
          : effort == QStringLiteral("max")     ? QStringLiteral("◉")
          : effort == QStringLiteral("high") || effort == QStringLiteral("xhigh")
              ? QStringLiteral("●")
              : QString();
      QString right = app_->effectiveModelDisplay();
      if (!glyph.isEmpty()) right += QStringLiteral(" ") + glyph + effort;
      if (const Session *session = app_->activeSession()) {
        if (session->id != cachedCtxSessionId_ || cachedCtxMs_ == 0
            || (ctxDirty_ && now - cachedCtxMs_ >= 1000)) {
          // Exact context only: the engine's per-request prompt or a
          // plausible provider prompt; no character approximation.
          cachedCtxTokens_ = contextPromptTokens(session->messages,
                                                 app_->modelConfig().contextLimit);
          cachedCtxSessionId_ = session->id;
          cachedCtxMs_ = now;
          ctxDirty_ = false;
        }
        if (cachedCtxTokens_ > 0) right += QStringLiteral(" · ctx ") + formatTokens(cachedCtxTokens_);
      } else {
        cachedCtxSessionId_.clear();
        cachedCtxTokens_ = 0;
        cachedCtxMs_ = 0;
      }
      if (!app_->updatedVersion().isEmpty()) {
        status.append(Seg{QStringLiteral(" · "), sgrFor(ST_MUTED)});
        status.append(Seg{QStringLiteral("\u2191 v%1 ready (restart)").arg(app_->updatedVersion()), sgrFor(ST_SUCCESS)});
      }
      const int usedLeft = lineWidth(status);
      const int rightWidth = cliTextWidth(right);
      if (usedLeft + 2 + rightWidth <= avail) {
        status.append(Seg{QString(avail - usedLeft - rightWidth, QLatin1Char(' ')), QString()});
        status.append(Seg{right, sgrFor(ST_TERTIARY)});
      }
    }
    frame.append(status);
    const QString hints = selectionMode_
        ? QStringLiteral("Selection mode · drag to select · copy with the terminal shortcut · Ctrl+G recaptures the mouse")
        : app_->isCompacting()
            ? QStringLiteral("Ctrl+C stop · type to queue · Ctrl+R reasoning · Ctrl+G select text")
        : app_->isRunning()
            ? QStringLiteral("Ctrl+C stop · type to steer/queue · Ctrl+R reasoning · Ctrl+G select text")
            : QStringLiteral("Enter send · Shift+Enter newline · Ctrl+C stop · Ctrl+R reasoning · PgUp scroll · Ctrl+G select · /help");
    frame.append(styledLine(QStringLiteral(" ") + hints, ST_MUTED));
  }

  // Pad/truncate to exactly rows.
  while (int(frame.size()) < rows) frame.append(Line());
  if (int(frame.size()) > rows) frame.resize(rows);

  // Emit: diff against the previous frame when geometry is unchanged —
  // only changed rows are rewritten (streaming touches the tail block
  // and the footer, not the whole screen). Full redraws join lines with
  // \r\n and never emit a trailing newline (that scrolled the frame).
  // A periodic full repaint self-heals desyncs the diff can't see: a clear
  // or scroll done by the terminal (or a stray escape sequence) leaves
  // unchanged rows - composer, footer - invisible forever otherwise.
  QString out;
  const QString bgSgr = sgrFor(ST_BG);
  const bool forceFull = !selectionMode_ && now - lastFullRedrawMs_ >= kFullRedrawMs;
  const bool canDiff = !forceFull && prevSize_ == size && int(prevFrame_.size()) == int(frame.size());
  if (canDiff) {
    for (int i = 0; i < frame.size(); ++i) {
      if (frame.at(i) == prevFrame_.at(i)) continue;
      out += QStringLiteral("\x1b[%1;1H").arg(i + 1) + lineToAnsi(frame.at(i), bgSgr) + QStringLiteral("\x1b[K");
    }
  } else {
    out += QStringLiteral("\x1b[H");
    for (int i = 0; i < frame.size(); ++i) {
      if (i > 0) out += QStringLiteral("\r\n");
      out += lineToAnsi(frame.at(i), bgSgr) + QStringLiteral("\x1b[K");
    }
    lastFullRedrawMs_ = now;
  }
  out += QStringLiteral("\x1b[0m"); // never leave attributes active past the frame
  prevFrame_ = frame;
  prevSize_ = size;
  // Cursor placement.
  int cursorRow = -1;
  int cursorCol = -1;
  if (overlay_ == Overlay::Picker && pickerCursorCol >= 0) {
    cursorRow = 1; // picker box top border is row 0, search row is 1
    cursorCol = pickerCursorCol;
  } else if (pendingCursorRow >= 0) {
    // pending lines start right after the thread area (+ spinner + slash + subagent rows)
    cursorRow = threadRows + spinnerRows + slashRows + subagentRows + pendingCursorRow;
    cursorCol = pendingCursorCol;
  } else if (overlay_ == Overlay::None) {
    cursorRow = composerCursorRow;
    cursorCol = composerCursorCol;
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

void CliTui::refreshAgentsPicker()
{
  const QVector<SubagentRow> rows = app_->activeSubagents();
  CliPickerGroup activeGroup{QStringLiteral("Active"), QStringLiteral("running"), {}};
  CliPickerGroup doneGroup{QStringLiteral("Completed"), QStringLiteral("history"), {}};
  for (const SubagentRow &row : rows) {
    CliPickerItem item;
    const QString badge = row.active ? QStringLiteral("◉ ")
        : row.state == QStringLiteral("failed") ? QStringLiteral("✗ ")
        : (row.state == QStringLiteral("cancelled") || row.state == QStringLiteral("interrupted"))
            ? QStringLiteral("■ ")
            : QStringLiteral("✓ ");
    item.label = badge + row.label + (!row.role.isEmpty() && row.role != row.label
                                          ? QStringLiteral(" [%1]").arg(row.role)
                                          : QString());
    QStringList meta;
    meta << row.state;
    if (row.tokens > 0) meta << formatTokens(row.tokens) + QStringLiteral(" tok");
    if (row.elapsedMs > 0) meta << formatElapsed(row.elapsedMs);
    if (!row.action.isEmpty()) meta << row.action.simplified().left(45);
    item.note = meta.join(QStringLiteral(" · "));
    item.provider = row.id;      // agent id (for x cancel)
    item.value = row.sessionId;  // child session id (for Enter open)
    if (row.active) activeGroup.items.append(item);
    else doneGroup.items.append(item);
  }
  pickerGroups_.clear();
  if (!activeGroup.items.isEmpty()) pickerGroups_.append(activeGroup);
  if (!doneGroup.items.isEmpty()) pickerGroups_.append(doneGroup);
  if (pickerGroups_.isEmpty()) {
    CliPickerItem empty;
    empty.label = QStringLiteral("No subagents for this task yet");
    empty.note = QStringLiteral("spawn_agent / task workers appear here");
    pickerGroups_.append(CliPickerGroup{QStringLiteral("Subagents"), QString(), {empty}});
  }
  rebuildPickerFlat();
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
  case PickerKind::Agents: refreshAgentsPicker(); break;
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
  case PickerKind::Agents:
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
    else if (item->value == QStringLiteral("full")) {
      // One row for "everything": turn all on, or step back to Read-only.
      if (read && write && commands) {
        read = true;
        write = false;
        commands = false;
      } else {
        read = write = commands = true;
      }
    }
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
    if (pickerKind_ == PickerKind::Agents && pickerFilter_.isEmpty()
        && event.text.compare(QStringLiteral("x"), Qt::CaseInsensitive) == 0
        && !pickerFlat_.isEmpty()) {
      const CliPickerItem *item = pickerFlat_.at(qBound(0, pickerSelected_, pickerFlat_.size() - 1));
      if (!item->provider.isEmpty() && app_->cancelSubagent(item->provider)) {
        toastUi(QStringLiteral("Cancelling subagent…"), false);
        refreshAgentsPicker();
        dirty_ = true;
      }
      return true;
    }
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
  bool eof = false;
  const QByteArray chunk = cliReadStdin(65536, &eof);
  if (chunk.isEmpty()) {
    if (eof) {
      if (stdinNotifier_) stdinNotifier_->setEnabled(false);
      if (!app_->isRunning() && !app_->isCompacting()) finish(0);
    }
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
  // Ctrl+G toggles selection mode: mouse reporting is what stops the
  // terminal from selecting text (drags become app events), so releasing it
  // hands selection/copy back to the terminal until Ctrl+G recaptures.
  if (event.kind == Kind::Ctrl && event.ctrl == 'g') {
    setSelectionMode(!selectionMode_);
    return;
  }
  // The split can be closed behind the TUI's back (session switch in
  // CliApp). If the side composer still holds focus without a split,
  // hand the editor back to the main draft and stop hover tracking.
  if (sideFocused_ && !app_->btwOpen()) {
    focusComposer(false);
    setHoverTracking(false);
  }
  // /btw divider drag: the side pane's left border is resizable with the
  // mouse, whatever has keyboard focus.
  if (app_->btwOpen() && overlay_ == Overlay::None) {
    const int cols = qMax(20, terminal_.screenSize().width());
    const int avail = qMax(10, cols - 1);
    const int divider = avail - sideWidth(avail) + 1; // 1-based column of the pane border
    if (event.kind == Kind::MousePress && event.button == 0 && qAbs(event.x - divider) <= 1) {
      splitDrag_ = true;
      dirty_ = true;
      return;
    }
    if (event.kind == Kind::MouseDrag && event.button == 3) {
      // Motion without a held button: highlight the divider when the
      // pointer is on it (terminals can't change the mouse cursor shape,
      // so the border itself lights up as the grab affordance).
      const bool hover = qAbs(event.x - divider) <= 1;
      if (hover != hoverDivider_) {
        hoverDivider_ = hover;
        dirty_ = true;
      }
      return;
    }
    if (event.kind == Kind::MouseDrag && splitDrag_) {
      // Dragging the border to column x leaves x-1 columns to the main pane.
      splitRatio_ = qBound(0.15, double(avail - (event.x - 1)) / double(avail), 0.85);
      dirty_ = true;
      return;
    }
    if (event.kind == Kind::MouseRelease && splitDrag_) {
      splitDrag_ = false;
      return;
    }
  }
  // Clicking a row of the inline subagent strip opens that subagent's
  // transcript (same as Enter in /agents); Esc there returns to the parent.
  if (event.kind == Kind::MousePress && event.button == 0 && overlay_ == Overlay::None
      && !app_->isViewingSubagent() && subagentTopRow_ >= 0 && subagentStripRows_ > 0) {
    const int row = event.y - 1;
    const QVector<SubagentRow> rows = inlineSubagentRows();
    const int shown = qMin(kInlineSubagentLimit, int(rows.size()));
    if (row >= subagentTopRow_ && row < subagentTopRow_ + shown) {
      const SubagentRow &target = rows.at(row - subagentTopRow_);
      if (!target.sessionId.isEmpty()) {
        (void)app_->openSession(target.sessionId);
        return;
      }
    }
  }
  // Mouse interactions on the Queued Messages card (collapse / send now / edit / delete).
  if (event.kind == Kind::MousePress && event.button == 0 && overlay_ == Overlay::None
      && queuedTopRow_ >= 0 && queuedRows_ > 0) {
    const int row = event.y - 1;
    if (row >= queuedTopRow_ && row < queuedTopRow_ + queuedRows_ && event.x <= queuedWidth_) {
      if (row == queuedTopRow_) {
        queueExpanded_ = !queueExpanded_;
        dirty_ = true;
        return;
      }
      const int idx = row - (queuedTopRow_ + 1);
      if (queueExpanded_ && idx >= 0 && idx < queuedVisibleCount_) {
        // Right action slots (1-based column x): " →  ✎  ✕  │"
        // Rightmost border is at queuedWidth_, preceding 11 cols hold the 3 buttons.
        const int rightEdge = queuedWidth_ - 2; // last cell before " │"
        if (event.x >= rightEdge - 2 && event.x <= rightEdge) {
          app_->removeQueued(idx);
          toastUi(QStringLiteral("Removed queued message"), false);
          dirty_ = true;
          return;
        }
        if (event.x >= rightEdge - 5 && event.x < rightEdge - 2) {
          CliApp::QueuedMessage item;
          if (app_->takeQueued(idx, &item)) {
            if (app_->btwOpen() && sideFocused_) focusComposer(false);
            editor_ = item.content;
            cursor_ = editor_.size();
            editorScroll_ = -1;
            toastUi(QStringLiteral("Editing queued message"), false);
            dirty_ = true;
          }
          return;
        }
        if (event.x >= rightEdge - 8 && event.x < rightEdge - 5) {
          app_->sendQueuedNow(idx);
          dirty_ = true;
          return;
        }
      }
    }
  }
  // Clicking a composer focuses it (the split has one under each pane).
  if (event.kind == Kind::MousePress && event.button == 0 && overlay_ == Overlay::None
      && composerTopRow_ >= 0) {
    const int row = event.y - 1;
    if (row >= composerTopRow_ && row < composerTopRow_ + composerRows_) {
      focusComposer(composerSideStart_ > 0 && event.x >= composerSideStart_);
      return;
    }
  }
  // Alt+Q toggles Queued Messages collapse; Alt+S sends first queued now; Alt+E edits it; Alt+X deletes it.
  if (event.kind == Kind::Char && event.alt && overlay_ == Overlay::None && app_->queuedCount() > 0) {
    const QString ch = event.text.toLower();
    if (ch == QStringLiteral("q")) {
      queueExpanded_ = !queueExpanded_;
      dirty_ = true;
      return;
    }
    if (ch == QStringLiteral("s")) {
      app_->sendQueuedNow(0);
      dirty_ = true;
      return;
    }
    if (ch == QStringLiteral("e")) {
      CliApp::QueuedMessage item;
      if (app_->takeQueued(0, &item)) {
        if (app_->btwOpen() && sideFocused_) focusComposer(false);
        editor_ = item.content;
        cursor_ = editor_.size();
        editorScroll_ = -1;
        dirty_ = true;
      }
      return;
    }
    if (ch == QStringLiteral("x")) {
      app_->removeQueued(0);
      dirty_ = true;
      return;
    }
  }
  if (event.kind == Kind::Ctrl && event.ctrl == 'c' && (app_->isRunning() || app_->isCompacting())) {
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
  return layoutFor(editor_, cursor_, width);
}

CliTui::EditorLayout CliTui::layoutFor(const QString &text, int cursor, int width)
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
  for (int i = 0; i < text.size();) {
    if (i == cursor) {
      layout.cursorLine = int(layout.lines.size());
      layout.cursorCol = currentWidth;
    }
    const QChar ch = text.at(i);
    if (ch == QLatin1Char('\n')) {
      const int next = nextCodePoint(text, i);
      pushLine(next);
      i = next;
      continue;
    }
    const int step = nextCodePoint(text, i) - i;
    const int cw = cliCharWidth(codePointAt(text, i));
    if (currentWidth + cw > width && currentWidth > 0) pushLine(i);
    current += text.mid(i, step);
    currentWidth += cw;
    i += step;
  }
  if (cursor >= text.size()) {
    layout.cursorLine = int(layout.lines.size());
    layout.cursorCol = currentWidth;
  }
  pushLine(text.size());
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

int CliTui::editorVisualLines() const
{
  const int cols = qMax(20, terminal_.screenSize().width());
  const int boxW = qMax(3, qMax(10, cols - 1) - 1);
  return qMax(1, int(layoutEditor(boxW - 5).lines.size()));
}

void CliTui::scrollEditorBy(int delta)
{
  const int total = editorVisualLines();
  const int maxStart = qMax(0, total - kMaxEditorRows);
  if (maxStart == 0) return;
  int start = editorScroll_;
  if (start < 0) {
    // Detach from the cursor where the follow window currently is.
    const int cols = qMax(20, terminal_.screenSize().width());
    const EditorLayout layout = layoutEditor(qMax(3, cols - 6) - 3);
    start = qBound(0, layout.cursorLine - kMaxEditorRows + 1, maxStart);
    if (layout.cursorLine < start) start = layout.cursorLine;
  }
  editorScroll_ = qBound(0, start + delta, maxStart);
  dirty_ = true;
}

CliTui::EditorDraft CliTui::draftFor(bool side) const
{
  if (side == sideFocused_) return {editor_, cursor_, editorScroll_};
  return side ? sideDraft_ : mainDraft_;
}

void CliTui::focusComposer(bool side)
{
  if (side == sideFocused_) return;
  EditorDraft &leaving = sideFocused_ ? sideDraft_ : mainDraft_;
  leaving = {editor_, cursor_, editorScroll_};
  sideFocused_ = side;
  const EditorDraft next = side ? sideDraft_ : mainDraft_;
  editor_ = next.text;
  cursor_ = next.cursor;
  editorScroll_ = next.scroll;
  dirty_ = true;
}

void CliTui::setHoverTracking(bool on)
{
  if (selectionMode_) return; // the mouse is released: keep it that way
  // ?1003 adds plain pointer motion (hover) on top of ?1002's reports.
  // Turning it back on with ?1002h alone would leave ?1003 active, so
  // disabling must turn 1003 off first, then re-enable button-event tracking.
  cliWriteStdout(on ? QStringLiteral("\x1b[?1003h")
                    : QStringLiteral("\x1b[?1003l\x1b[?1002h"));
  if (!on) hoverDivider_ = false;
}

void CliTui::setSelectionMode(bool on)
{
  if (selectionMode_ == on) return;
  selectionMode_ = on;
  if (on) {
    // Release every tracking mode the UI may hold: while any is active the
    // terminal forwards drags to the app instead of selecting text.
    cliWriteStdout(QStringLiteral("\x1b[?1003l\x1b[?1002l"));
  } else {
    // Restore what the UI normally uses: button events, plus hover motion
    // while the /btw split is open.
    cliWriteStdout(app_->btwOpen() && overlay_ == Overlay::None
                       ? QStringLiteral("\x1b[?1002h\x1b[?1003h\x1b[?1006h")
                       : QStringLiteral("\x1b[?1002h\x1b[?1006h"));
  }
  dirty_ = true;
}

void CliTui::editorKey(const KeyEvent &event)
{
  using Kind = KeyEvent::Kind;
  const bool effectiveSideFocused = sideFocused_ && app_->btwOpen();
  const QStringList matches = slashMatches();
  const bool menuOpen = !effectiveSideFocused && !matches.isEmpty() && overlay_ == Overlay::None;
  const auto trySubmit = [this, menuOpen, matches]() {
    if (menuOpen && editor_ != matches.at(qBound(0, slashSelected_, matches.size() - 1))) {
      editor_ = matches.at(qBound(0, slashSelected_, matches.size() - 1));
      cursor_ = editor_.size();
      dirty_ = true;
      return;
    }
    submitEditor();
  };

  // Any edit or cursor move re-attaches the composer window to the cursor
  // (scrolling keys are not listed, so a scrolled-up draft stays readable).
  switch (event.kind) {
  case Kind::Char:
  case Kind::Backspace:
  case Kind::Delete:
  case Kind::Left:
  case Kind::Right:
  case Kind::Up:
  case Kind::Down:
  case Kind::Home:
  case Kind::End:
  case Kind::Enter:
  case Kind::Paste:
    editorScroll_ = -1;
    break;
  default:
    break;
  }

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
    } else if (event.shift || event.alt) {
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
      // Claude Code semantics: running turn -> stop it (handled earlier);
      // a draft -> clear it; empty prompt -> visible hint, second press
      // within 2s quits. Never silently ignore a Ctrl+C.
      const qint64 now = QDateTime::currentMSecsSinceEpoch();
      if (!editor_.isEmpty()) {
        editor_.clear();
        cursor_ = 0;
        pastedImages_.clear();
        pasteCounter_ = 0;
        lastCtrlCMs_ = now;
        dirty_ = true;
      } else if (now - lastCtrlCMs_ <= 2000) {
        finish(130);
        return;
      } else {
        lastCtrlCMs_ = now;
        toastUi(QStringLiteral("Press Ctrl+C again to quit"), false);
      }
    } else if (event.ctrl == 'd') {
      if (editor_.isEmpty()) {
        finish(0);
        return;
      }
      const int next = nextCodePoint(editor_, cursor_);
      editor_.remove(cursor_, next - cursor_);
      dirty_ = true;
    } else if (event.ctrl == 'v') {
      // Clipboard image paste runs off the UI thread so a hung wl-paste/xclip
      // owner cannot freeze the terminal event loop.
      if (pasteInFlight_) return;
      pasteInFlight_ = true;
      QPointer<CliTui> self(this);
      (void)QtConcurrent::run([self] {
        QByteArray bytes;
        QString mime;
        QString error;
        const bool ok = readClipboardImage(&bytes, &mime, &error);
        QCoreApplication *app = QCoreApplication::instance();
        if (!app) return;
        QMetaObject::invokeMethod(
            app,
            [self, ok, bytes = std::move(bytes), mime = std::move(mime), error = std::move(error)] {
              if (!self) return;
              self->pasteInFlight_ = false;
              if (self->finished_) return;
              if (ok) {
                const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
                const QString marker = QStringLiteral("[image%1]").arg(++self->pasteCounter_);
                self->pastedImages_.append(QJsonObject{
                    {QStringLiteral("marker"), marker},
                    {QStringLiteral("attachment"),
                     QJsonObject{{QStringLiteral("name"), QStringLiteral("pasted-image-%1.png").arg(stamp)},
                                 {QStringLiteral("mime"), mime},
                                 {QStringLiteral("dataUrl"),
                                  QStringLiteral("data:%1;base64,%2").arg(mime, QString::fromLatin1(bytes.toBase64()))}}}});
                self->insertText(marker + QLatin1Char(' '));
                self->toastUi(QStringLiteral("Image attached (%1)").arg(self->pasteCounter_), false);
              } else {
                self->toastUi(error.isEmpty() ? QStringLiteral("No image in the clipboard") : error, true);
              }
            },
            Qt::QueuedConnection);
      });
    } else if (event.ctrl == 'r') {
      showReasoning_ = !showReasoning_;
      dirty_ = true;
    } else if (event.ctrl == 'o') {
      expandTools_ = !expandTools_;
      dirty_ = true;
    } else if (event.ctrl == 'l') {
      // Repaint from scratch: clearing the screen while the diff renderer
      // still holds the old frame leaves every unchanged row blank (the
      // composer and footer stayed invisible until something repainted them).
      cliWriteStdout(QStringLiteral("\x1b[2J"));
      prevFrame_.clear();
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
      if (layoutEditor(width).cursorLine > 0) {
        moveCursorVisual(-1);
      } else if (editor_.isEmpty() && app_->queuedCount() > 0) {
        // Claude Code parity: Up on an empty prompt pulls the queued
        // message back into the editor instead of opening history.
        const QString popped = app_->popQueuedForEditing();
        if (!popped.isEmpty()) {
          editor_ = popped;
          cursor_ = editor_.size();
          dirty_ = true;
        }
      } else {
        historyPrev();
      }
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
  case Kind::BackTab: {
    // Shift+Tab cycles permissions (Claude Code-style): Read →
    // Read & write → Full access → Read.
    const AppSettings &s = app_->settings();
    bool read = s.permissionRead;
    bool write = s.permissionWrite;
    bool commands = s.permissionCommands;
    if (read && write && commands) {
      read = true;
      write = false;
      commands = false;
    } else if (read && write) {
      commands = true;
    } else if (read) {
      write = true;
    } else {
      read = true;
    }
    app_->setPermissions(read, write, commands);
    toastUi(QStringLiteral("Permissions: %1").arg(permissionSummary(read, write, commands)), false);
    dirty_ = true;
    return;
  }
    return;
  case Kind::PageUp:
    // A draft taller than the composer window scrolls the input first;
    // otherwise PgUp scrolls the thread (as the hint line says).
    if (editorVisualLines() > kMaxEditorRows) {
      scrollEditorBy(-(kMaxEditorRows - 1));
      return;
    }
    pinned_ = false;
    scrollFromBottom_ += qMax(4, terminal_.screenSize().height() * 3 / 4);
    dirty_ = true;
    return;
  case Kind::PageDown:
    if (editorVisualLines() > kMaxEditorRows) {
      scrollEditorBy(kMaxEditorRows - 1);
      return;
    }
    scrollFromBottom_ = qMax(0, scrollFromBottom_ - qMax(4, terminal_.screenSize().height() * 3 / 4));
    if (scrollFromBottom_ == 0) pinned_ = true;
    dirty_ = true;
    return;
  case Kind::MouseWheelUp:
    if (editorVisualLines() > kMaxEditorRows) {
      scrollEditorBy(-3);
      return;
    }
    pinned_ = false;
    scrollFromBottom_ += 3;
    dirty_ = true;
    return;
  case Kind::MouseWheelDown:
    if (editorVisualLines() > kMaxEditorRows) {
      scrollEditorBy(3);
      return;
    }
    scrollFromBottom_ = qMax(0, scrollFromBottom_ - 3);
    if (scrollFromBottom_ == 0) pinned_ = true;
    dirty_ = true;
    return;
  case Kind::Escape:
    // The /btw split closes first (cancelling its turn); the main screen
    // and its turn are never touched by this.
    if (app_->btwOpen()) {
      app_->closeBtw();
      sideBlockCache_.clear();
      focusComposer(false);
      setHoverTracking(false);
      return;
    }
    if (app_->isViewingSubagent()) {
      (void)app_->returnToParentSession();
      return;
    }
    // Claude Code parity: with messages queued, Esc edits them instead of
    // cancelling the running turn (they would otherwise send afterwards).
    if (editor_.isEmpty() && app_->queuedCount() > 0) {
      const QString popped = app_->popQueuedForEditing();
      if (!popped.isEmpty()) {
        editor_ = popped;
        cursor_ = editor_.size();
        dirty_ = true;
        return;
      }
    }
    if (app_->isRunning() || app_->isCompacting()) app_->cancelActive();
    else {
      editor_.clear();
      cursor_ = 0;
      pastedImages_.clear();
      pasteCounter_ = 0;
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
  QString text = editor_;
  if (text.trimmed().isEmpty()) return;
  // Clipboard images pasted with Ctrl+V ride along like @image mentions:
  // strip their [imageN] markers from the text and collect the records.
  // A marker erased from the draft (backspace) drops its image too.
  QJsonArray pastedAttachments;
  if (!pastedImages_.isEmpty()) {
    for (const QJsonObject &pasted : std::as_const(pastedImages_)) {
      const QString marker = pasted.value(QStringLiteral("marker")).toString();
      if (!text.contains(marker)) continue;
      text.remove(marker);
      pastedAttachments.append(pasted.value(QStringLiteral("attachment")).toObject());
    }
    pastedImages_.clear();
    pasteCounter_ = 0;
  }
  const auto withPasted = [pastedAttachments](QJsonArray attachments) {
    for (const QJsonValue &value : pastedAttachments) attachments.append(value);
    return attachments;
  };
  if (history_.isEmpty() || history_.last() != text) {
    history_.append(text);
    while (history_.size() > 200) history_.removeFirst();
  }
  historyIndex_ = -1;
  historyDraft_.clear();
  editor_.clear();
  cursor_ = 0;
  slashSelected_ = 0;

  const QString trimmed = text.trimmed();
  // The side composer talks to the btw session; the left composer always
  // talks to the main session (both can run at once).
  if (app_->btwOpen() && sideFocused_) {
    const MentionExpansion expansion = app_->expandMentions(trimmed);
    (void)app_->submitSide(expansion.content, withPasted(expansion.attachments));
    return;
  }
  // /btw: open (or reuse) the side split pane; text after the command is the
  // first side question. The side composer takes focus when it opens.
  if (trimmed.startsWith(QLatin1Char('/'))) {
    int end = 0;
    while (end < trimmed.size() && !trimmed.at(end).isSpace()) ++end;
    const QString command = trimmed.left(end);
    const QString argument = trimmed.mid(end).trimmed();
    if (command == QStringLiteral("/btw")) {
      app_->openBtw(argument);
      // The side composer takes focus, matching the old "input goes to btw
      // while it is open" flow; click the left bar to type there instead.
      focusComposer(true);
      setHoverTracking(true);
      return;
    }
    if (command == QStringLiteral("/close") || command == QStringLiteral("/btwdone")) {
      if (app_->btwOpen()) {
        app_->closeBtw();
        sideBlockCache_.clear();
        focusComposer(false);
        setHoverTracking(false);
        return;
      }
    }
    dispatchOutcome(app_->dispatchSlash(command, argument));
    return;
  }
  // A known slash command alone on the last line of a multi-line draft
  // (Shift+Enter lines or a paste, e.g. "...\n/exit") runs as a command
  // instead of being sent to the model as chat text: send the preceding
  // lines first, then dispatch it.
  const TrailingSlashCommand trailing = CliApp::splitTrailingSlashCommand(trimmed);
  if (trailing.found) {
    if (!trailing.body.isEmpty()) {
      const MentionExpansion expansion = app_->expandMentions(trailing.body);
      (void)app_->submit(expansion.content, withPasted(expansion.attachments));
    }
    dispatchOutcome(app_->dispatchSlash(trailing.command, trailing.argument));
    return;
  }
  const MentionExpansion expansion = app_->expandMentions(trimmed);
  (void)app_->submit(expansion.content, withPasted(expansion.attachments));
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
                 : outcome.picker == SlashOutcome::Picker::Agents ? PickerKind::Agents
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
      // Manual LazyCode token entry: suspend the TUI (timers + alt screen +
      // mouse capture) so the animation timer never paints over the prompt.
      if (tick_) tick_->stop();
      if (escapeTimer_) escapeTimer_->stop();
      if (stdinNotifier_) stdinNotifier_->setEnabled(false);
      cliWriteStdout(QStringLiteral("\x1b[?1006l\x1b[?1003l\x1b[?1002l\x1b[?7h\x1b[?25h\x1b[?1049l"));
      terminal_.leaveRaw();
      const std::optional<QString> token =
          cliPromptHiddenLine(QStringLiteral("Paste your LazyCode token: "));
      terminal_.enterRaw();
      cliWriteStdout(QStringLiteral("\x1b[?1049h\x1b[?25l\x1b[?7l\x1b[?1002h\x1b[?1006h\x1b[2J\x1b[H"));
      if (app_->btwOpen() && overlay_ == Overlay::None) {
        cliWriteStdout(QStringLiteral("\x1b[?1003h"));
      }
      prevFrame_.clear();
      if (stdinNotifier_) stdinNotifier_->setEnabled(true);
      if (tick_) tick_->start();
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
