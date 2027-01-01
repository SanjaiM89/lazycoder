#pragma once
#include "ide/languages/LanguageRegistry.h"
#include <QHash>
#include <QJsonObject>
#include <QPair>
#include <QPlainTextEdit>
#include <QString>
#include <QStringList>
#include <QTextEdit>

class FindReplaceBar;
class QContextMenuEvent;
class QMouseEvent;

// Editor tab with file backing, dirty tracking, keyword highlighting,
// line-number gutter, current-line highlight, and VSCodium-style autocomplete
// (local words + keywords instantly, LSP items merged in async).
class CodeEditor : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit CodeEditor(const QString &filePath = {}, QWidget *parent = nullptr);

    QString filePath() const { return m_filePath; }
    // Retarget the tab after the file was moved in the explorer: keeps saving
    // (and LSP/auto-save) writing to the new location, not the old path.
    void setFilePath(const QString &path) { m_filePath = path; }
    bool isDirty() const { return document()->isModified(); }
    bool load(const QString &path);

    // Large-file handling. Above the threshold the document is highlighted by
    // viewport instead of in full, and only the head is materialised up front.
    // Measured: the whole-document rehighlight triggered by setPlainText() was
    // the dominant cost of opening a file (211ms for 1MB / 41k blocks).
    static constexpr qint64 kLargeFileThresholdBytes = 8LL * 1024 * 1024;
    // Enough to paint many viewports of a normal-density file.
    static constexpr qint64 kLargeFileHeadBytes = 4LL * 1024 * 1024;
    bool isLargeFile() const { return m_largeFile; }
    // True once the whole file is present in the document.
    bool isLargeFileComplete() const { return m_largeFileComplete; }
    void setLargeFileThreshold(qint64 bytes) { m_largeFileThreshold = bytes; }
    qint64 largeFileThreshold() const { return m_largeFileThreshold; }
    // Pull in more of the file so the given document line exists. Off-GUI.
    void ensureLargeFileLoaded(int documentLine);
    // Load everything that is still missing (used before saving).
    void loadRemainingLargeFile();
    // Highlight the visible region (large files only).
    void refreshLargeFileHighlighting();
    // Re-read theme colours and repaint. Connected to ThemeManager::themeChanged,
    // so switching theme updates open editors without reloading a document.
    void retheme();
    bool save();
    bool saveAs(const QString &path);
    void formatDocument();
    // Start a background save; returns immediately. See DocumentWriter.
    void saveAsync(const QString &path);
    // Save a lazily-loaded large file without materialising its tail.
    bool saveLargeFileStreaming(const QString &path);
    void setLanguage(const QString &ext);
    void setLanguageId(const QString &id, bool persistForFile = false);
    // Re-detect language after extensions are installed/enabled/removed.
    void reloadLanguageFromRegistry();
    QString languageId() const { return m_languageId; }
    // Rebuild highlighting + popup style for the active theme (call after
    // applyTheme so open editors follow immediately).
    void refreshHighlighting();
    void setFontSize(int pt);
    void setFontFamily(const QString &family);
    void setFontWeight(const QString &weight);
    void setFontLigatures(bool enabled);
    void setLetterSpacing(int px);
    void setInsertSpaces(bool spaces);
    void setAutoIndentEnabled(bool enabled);
    void setWordWrapEnabled(bool enabled);
    void setRenderWhitespace(const QString &mode);
    void setLineNumbersMode(const QString &mode);
    void setRenderLineHighlight(const QString &mode);
    void setBracketMatchingEnabled(bool enabled);
    void setIndentGuidesVisible(bool visible);
    void setAutoClosingBrackets(bool enabled);
    void setQuickSuggestions(bool enabled);
    void setSmoothScrolling(bool enabled);
    void setMouseWheelZoom(bool enabled);
    void setBreadcrumbVisible(bool visible);
    void setTrimTrailingWhitespace(bool on);
    void setInsertFinalNewline(bool on);
    void setFindLoopEnabled(bool on) { m_findLoop = on; }
    bool findLoopEnabled() const { return m_findLoop; }
    void setSeedFindFromSelection(bool on) { m_seedFindFromSelection = on; }
    bool seedFindFromSelection() const { return m_seedFindFromSelection; }

    // In-editor find/replace (Ctrl+F / Ctrl+H / F3 / Shift+F3).
    void showFindWidget(bool replace = false);
    void hideFindWidget();
    void findNext();
    void findPrevious();
    bool findWidgetVisible() const;
    FindReplaceBar *findReplaceBar() const { return m_findBar; }
    void setFindHighlights(const QList<QTextCursor> &matches, int currentIndex);
    void clearFindHighlights();

    // VS Code editing commands.
    void toggleLineComment();
    void toggleBlockComment();
    void duplicateSelection(bool down = true);
    void moveLines(bool down);
    void deleteLines();
    void insertLineBelow();
    void insertLineAbove();
    void goToMatchingBracket();
    void transformSelection(const QString &mode);
    void sortSelectedLines(bool ascending);
    void trimTrailingWhitespace();
    void expandSelection();
    void shrinkSelection();

    // Indentation-based code folding (VS Code Ctrl+Shift+[ / ]).
    bool isFoldableBlock(int blockNumber) const;
    bool isBlockFolded(int blockNumber) const;
    int foldRangeEnd(int blockNumber) const;
    void toggleFoldAtBlock(int blockNumber);
    void toggleFoldAtCursor();
    void foldAtCursor();
    void unfoldAtCursor();
    void foldAll();
    void unfoldAll();
    void updateFolding();
    void handleGutterClick(const QPoint &pos);

    void setLsp(class LspServerManager *servers) { m_lsp = servers; }
    void setSnippetStore(class SnippetStore *store) { m_snippets = store; }
    // Show server results for a previous requestCompletion call; stale ids ignored.
    void showCompletions(int reqId, const QList<QJsonObject> &items);
    // Pure helper (tested): sorted unique words from doc + language keywords.
    static QStringList wordCompletions(const QString &docText, const QString &ext);
    // Words from a bounded block window around the cursor (keystroke path).
    QStringList completionWords(int centreBlock, int radiusBlocks) const;
    // Show server diagnostics (VS Code squiggles) + hover lookup.
    void showDiagnostics(const QList<QJsonObject> &items);
    // 1-based message at position, or empty.
    QString diagnosticAt(int line, int column) const;
    const QList<QJsonObject> &diagnostics() const { return m_diags; }
    // Outline: top-level symbols via lightweight regex (class/def/function).
    QStringList outline() const;
    int gutterWidthPublic() const { return gutterWidth(); }
    void paintGutter(QPaintEvent *event);
    // VS Code-style editor chrome: breadcrumb bar painted in the top margin
    // and a minimap on the right. Both are opt-in for IDE editors so other
    // CodeEditor surfaces (diff panes, embedded viewers) stay compact.
    void setBreadcrumbPath(const QString &relativePath);
    QString breadcrumbPath() const { return m_breadcrumbPath; }
    QStringList breadcrumbSegments() const { return m_breadcrumbSegments; }
    void setMinimapVisible(bool visible);
    bool minimapVisible() const { return m_minimapVisible; }
    int minimapWidthPublic() const { return minimapWidth(); }
    int topMarginPublic() const { return topMargin(); }
    // Indent level width in spaces (VS Code editor.tabSize). Drives Tab,
    // Shift+Tab, auto-indent, smart backspace and the indent guides.
    void setIndentWidth(int spaces);
    int indentWidth() const { return m_indentWidth; }
    // Visual guide columns (0-based, space units) for a block: every
    // indent-level boundary left of the line's first non-blank character.
    // Whitespace-only blocks inherit the nearest non-blank line above so a
    // blank line inside a block keeps its rails. (tested)
    QList<int> indentGuideColumns(int blockNumber) const;
    // Viewport-space rect of a block (includes the current scroll offset).
    // (tested)
    QRectF blockViewportRect(int blockNumber) const;

signals:
    void dirtyChanged(bool dirty);
    void zoomRequested(int delta);

protected:
    void resizeEvent(QResizeEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;

private slots:
    void updateGutterWidth(int newBlockCount);
    void updateGutter(const QRect &rect, int dy);
    void updateCurrentLineHighlight();
    void onTextChangedForCompletion();
    void onCompletionActivated(const QModelIndex &index);

private:
    int gutterWidth() const;
    int minimapWidth() const;
    int topMargin() const;
    void updateViewportMargins();
    void applyEditorStyle();
    QFont buildEditorFont() const;
    void applyEditorFont();
    QString editorFamily() const;
    void updateEditorGeometry();
    void updateBracketHighlight();
    void updateFindBarGeometry();
    QTextCursor lineSelectionCursor() const;
    static QString wordPrefix(const QString &lineBeforeCursor);
    // Visual width of `text`'s leading whitespace (tabs advance to the next
    // indent stop); stops at the first non-blank character.
    static int visualIndent(const QString &text, int indentWidth);
    void fillCompletionModel(const QStringList &labels, const QStringList &inserts,
                             const QStringList &kinds = {}, const QStringList &details = {});
    void positionAndShowCompletionPopup();
    void styleCompletionPopup();
    void triggerCompletion(bool force);
    void preselectTopHit();
    void acceptCompletion(const QModelIndex &index);
    void runLanguageTool(const LanguageDefinition::ExternalTool &tool);

    QString m_filePath;
    QString m_languageId;
    QString m_breadcrumbPath;
    QStringList m_breadcrumbSegments;
    bool m_minimapVisible = true;
    bool m_breadcrumbsVisible = true;
    bool m_lineNumbersVisible = true;
    bool m_relativeLineNumbers = false;
    bool m_indentGuidesVisible = true;
    bool m_bracketMatchingEnabled = true;
    bool m_autoClosingBrackets = true;
    bool m_autoIndent = true;
    bool m_insertSpaces = true;
    bool m_quickSuggestions = true;
    bool m_smoothScrolling = true;
    bool m_mouseWheelZoom = false;
    bool m_fontLigatures = false;
    bool m_trimTrailingWhitespace = false;
    bool m_insertFinalNewline = false;
    bool m_findLoop = true;
    bool m_seedFindFromSelection = true;
    int m_letterSpacing = 0;
    int m_fontSizePt = 11;
    QString m_fontFamily;
    QString m_fontWeight = QStringLiteral("normal");
    QString m_lineHighlightMode = QStringLiteral("line");
    qreal m_scrollRemainder = 0.0;
    int m_scrollTarget = -1;
    class QPropertyAnimation *m_scrollAnimation = nullptr;
    class QWidget *m_gutter = nullptr;
    class QWidget *m_minimap = nullptr;
    class QWidget *m_breadcrumbBar = nullptr;
    class SyntaxHighlighter *m_highlighter = nullptr;
    class LspServerManager *m_lsp = nullptr;
    class SnippetStore *m_snippets = nullptr;
    QList<QJsonObject> m_diags;
    QList<QTextEdit::ExtraSelection> m_diagSelections;
    QList<QTextEdit::ExtraSelection> m_bracketSelections;
    QList<QTextCursor> m_findMatches;
    int m_findCurrent = -1;
    FindReplaceBar *m_findBar = nullptr;
    QHash<int, int> m_foldRanges;
    QList<QPair<int, int>> m_selectionHistory;
    class QTimer *m_foldTimer = nullptr;
    class QCompleter *m_completer = nullptr;
    class QStandardItemModel *m_completeModel = nullptr;
    int m_lastCompleteId = 0;
    qint64 m_lastRequestMs = 0;
    bool m_inserting = false;
    int m_indentWidth = 4;
    class FormatterManager *m_formatter = nullptr;
    int m_formatRevision = -1;
    bool m_largeFile = false;
    bool m_largeFileComplete = true;
    qint64 m_largeFileSize = 0;
    qint64 m_largeFileLoadedBytes = 0;
    qint64 m_largeFileThreshold = kLargeFileThresholdBytes;
    class QTimer *m_largeFileTimer = nullptr;
    class DocumentWriter *m_writer = nullptr; // background save
};
