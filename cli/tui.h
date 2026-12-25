// Full-screen terminal front-end (Claude Code-style): alternate screen,
// virtual thread with streaming text/reasoning/tool cards, inline approval /
// question / plan panels, model/effort/session/permissions pickers, slash
// autocomplete, multiline composer with history, and the charcoal + amber
// palette shared with the desktop theme. All behaviour (engines, tools,
// sessions, auth) comes from
// CliApp; this class only renders state and translates keys into CliApp calls.
#pragma once

#include "cliapp.h"
#include "clioptions.h"
#include "pickeritems.h"
#include "termkeys.h"
#include "terminal.h"
#include "transcript.h"

#include <QDateTime>
#include <QObject>
#include <QSocketNotifier>
#include <QTimer>

namespace lazycoder {

class CliApp;

// One styled run of text on a terminal line (shared by member renderers and
// the free wrap/pad helpers in tui.cpp).
struct CliSeg {
  QString text;
  QString sgr; // complete escape sequence ("" = default)
  bool operator==(const CliSeg &other) const { return text == other.text && sgr == other.sgr; }
};
using CliLine = QVector<CliSeg>;

class CliTui : public QObject {
  Q_OBJECT
public:
  CliTui(CliApp *app, const CliOptions &options, QObject *parent = nullptr);
  ~CliTui() override;

  void start();
  int exitCode() const { return exitCode_; }

private:
  struct Palette {
    bool light = false;
    QString primary; // #fcc773 dark / #a66200 light
    QString accent; // #ffd696 / #b97200
    QString text;
    QString secondary;
    QString tertiary;
    QString muted;
    QString border;
    QString bg;
    QString danger;
    QString success;
    QString warning;
    QString codeBg;
  };

  using Seg = CliSeg;
  using Line = CliLine;

  enum class Overlay { None, Picker, Help };
  enum class PickerKind { Model, Effort, Session, Permissions, Agents };

  void pollResize();
  void scheduleRender();
  void renderNow();
  void restoreTerminal();
  void finish(int code);

  // Frame sections
  Palette palette() const;
  QString sgrFor(int style) const; // style indexes below
  Line styledLine(const QString &text, int style) const;
  struct CachedBlock {
    QString signature;
    QVector<Line> lines;
  };
  QVector<Line> renderThreadLines(int width);
  // Shared renderer for the main thread and the /btw side transcript.
  QVector<Line> renderTranscriptLines(const Transcript &transcript,
                                      QVector<CachedBlock> &cache, int width);
  QVector<Line> renderBlockLines(const TranscriptBlock &block, int width, qint64 now);
  QVector<Line> renderPendingLines(int width, int maxRows, int *cursorRow, int *cursorCol);
  QVector<Line> renderSlashMenuLines(int width);
  QVector<Line> renderSubagentStripLines(int width, qint64 now);
  // Rows the inline strip shows (running or failed, T3 order) - shared by the
  // renderer and the click hit-test.
  QVector<SubagentRow> inlineSubagentRows() const;
  QVector<Line> renderQueuedMessagesLines(int width);
  QVector<Line> renderPickerLines(int width, int rows, int *cursorCol);
  QVector<Line> renderHelpLines(int width, int rows);
  // Empty-thread welcome panel with the animated quantum mark.
  QVector<Line> welcomeLines(int width, qint64 now);
  // /btw split pane: the side transcript in a bordered box.
  QVector<Line> renderBtwLines(int width, int rows, bool highlight);
  // Animated brand splash shown for the first ~850ms of a TUI run
  // (diamond pulse + typewriter name + shimmer line).
  void renderIntro(qint64 now, int cols, int rows);
  QVector<Line> markdownLines(const QString &text, int width) const;
  Line toolHeaderLine(const TranscriptBlock &block, qint64 now) const;
  QString toolArgsSummary(const ToolCall &call) const;

  // Input
  void onStdinReady();
  void handleKey(const KeyEvent &event);
  bool handlePendingKey(const KeyEvent &event);
  bool handlePickerKey(const KeyEvent &event);
  bool handleHelpKey(const KeyEvent &event);
  void editorKey(const KeyEvent &event);
  void submitEditor();
  void dispatchOutcome(const SlashOutcome &outcome);
  void openPicker(PickerKind kind);
  void closeOverlay();
  void rebuildPickerFlat();
  void refreshAgentsPicker();
  void applyPickerSelection();
  void toastUi(const QString &message, bool error);
  // /btw split width: the side pane's columns for a given usable width.
  int sideWidth(int avail) const;

  // Editor helpers (char-wrapped composer)
  struct EditorLayout {
    QStringList lines;
    QVector<int> lineStarts; // char index (UTF-16 units) at each visual line start
    int cursorLine = 0;
    int cursorCol = 0; // cells
  };
  EditorLayout layoutEditor(int width) const;
  static EditorLayout layoutFor(const QString &text, int cursor, int width);
  // Two composers share editor_/cursor_: only the focused one edits them,
  // the other side's draft waits here and swaps in on focus change.
  struct EditorDraft {
    QString text;
    int cursor = 0;
    int scroll = -1;
  };
  EditorDraft draftFor(bool side) const;
  void focusComposer(bool side);
  void setHoverTracking(bool on);
  // Ctrl+G: release the terminal's mouse capture so text can be selected
  // and copied natively; toggling back restores the UI's mouse modes.
  void setSelectionMode(bool on);
  // One composer box (rounded border, ❯ prompt, markdown-tinted lines,
  // windowed around the cursor). cursorRow/Col are relative to its first row.
  QVector<CliLine> renderComposerBox(const QString &text, int cursor, int boxW, int scroll,
                                    const QString &placeholder, bool focused,
                                    int *cursorRow, int *cursorCol);
  // Composer windowing: the box shows at most kMaxEditorRows lines.
  // editorScroll_ < 0 follows the cursor; scrolling keys detach it so
  // earlier lines stay readable, and any edit re-attaches.
  static constexpr int kMaxEditorRows = 10;
  int editorVisualLines() const;
  void scrollEditorBy(int delta);
  void insertText(const QString &text);
  void deleteWordBack();
  void deleteWordForward();
  void wordLeft();
  void wordRight();
  void historyPrev();
  void historyNext();
  QStringList slashMatches() const;
  void moveCursorVisual(int dLine);

  CliApp *app_ = nullptr;
  CliOptions opts_;
  PosixTerminal terminal_;
  QSocketNotifier *stdinNotifier_ = nullptr;
  QtMessageHandler previousMessageHandler_ = nullptr;
  QTimer *tick_ = nullptr;
  QTimer *escapeTimer_ = nullptr;
  KeyDecoder decoder_;

  QString editor_;
  int cursor_ = 0;
  int editorScroll_ = -1; // first visible editor line; -1 = follow cursor
  EditorDraft mainDraft_; // stored while the side composer has focus
  EditorDraft sideDraft_; // stored while the main composer has focus
  bool sideFocused_ = false;
  bool hoverDivider_ = false;
  bool selectionMode_ = false; // Ctrl+G released the mouse for text selection
  // Composer geometry from the last render (mouse hit testing).
  int composerTopRow_ = -1;
  int composerRows_ = 0;
  int composerSideStart_ = -1; // 1-based column where the side composer begins
  QStringList history_;
  int historyIndex_ = -1;
  QString historyDraft_;

  // Clipboard images pasted with Ctrl+V. The editor carries an [imageN]
  // marker for each; markers are stripped and their records sent as
  // attachments on submit (same shape as @image mentions).
  QVector<QJsonObject> pastedImages_;
  int pasteCounter_ = 0;
  bool pasteInFlight_ = false;

  bool pinned_ = true;
  int scrollFromBottom_ = 0;
  bool showReasoning_ = false;
  bool expandTools_ = false;

  // /btw split: share of the width taken by the side pane, and whether its
  // divider is being dragged with the mouse.
  double splitRatio_ = 0.5;
  bool splitDrag_ = false;

  Overlay overlay_ = Overlay::None;
  PickerKind pickerKind_ = PickerKind::Model;
  QVector<CliPickerGroup> pickerGroups_;
  QVector<const CliPickerItem *> pickerFlat_;
  int pickerSelected_ = 0;
  QString pickerFilter_;
  int helpScroll_ = 0;

  // Pending question wizard state.
  bool questionActive_ = false;
  QVector<QJsonObject> questionList_;
  int questionIndex_ = 0;
  int questionCursor_ = 0; // option index, options.size() = custom-answer row
  QHash<QString, QStringList> questionSelections_;
  QHash<QString, QString> questionCustoms_;
  bool planFeedbackMode_ = false;
  QString planFeedback_;

  QString toastText_;
  bool toastError_ = false;
  qint64 toastUntilMs_ = 0;
  qint64 lastCtrlCMs_ = 0;

  int slashSelected_ = 0;
  bool dirty_ = true;
  qint64 lastRenderMs_ = 0;
  qint64 lastFullRedrawMs_ = 0; // last non-diff frame (periodic self-heal)
  QSize lastSize_;
  // Previous emitted frame for row-diff rendering: unchanged rows are
  // not rewritten (streaming turns only touch the tail + footer).
  QVector<Line> prevFrame_;
  QSize prevSize_;
  bool started_ = false;
  bool finished_ = false;
  qint64 introEndMs_ = 0;
  int exitCode_ = 0;

  QStringList skillsCache_;
  qint64 skillsCacheMs_ = 0;

  QVector<CachedBlock> blockCache_;
  QVector<CachedBlock> sideBlockCache_;

  // Cached footer ctx estimate (avoids re-serializing all tool schemas/inputs
  // on every 50ms render frame).
  QString cachedCtxSessionId_;
  qint64 cachedCtxTokens_ = 0;
  qint64 cachedCtxMs_ = 0;
  bool ctxDirty_ = true;

  // Queued Messages panel geometry (0-based row indices from last frame)
  bool queueExpanded_ = true;
  int queuedTopRow_ = -1;
  int queuedRows_ = 0;
  int queuedWidth_ = 0;
  int queuedVisibleCount_ = 0;

  // Inline subagent strip geometry (click a row to open that subagent)
  int subagentTopRow_ = -1;
  int subagentStripRows_ = 0;
};

} // namespace lazycoder
