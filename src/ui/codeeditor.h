// Plain-text code editor with a line-number gutter, current-line highlight,
// dirty tracking and atomic saves. Used by the context panel's file view.
#pragma once

#include <QKeyEvent>
#include <QPlainTextEdit>

namespace lazycoder {

class LineNumberArea;
class SyntaxHighlighter;

// editor.js languageLabel equivalent (extension -> display name).
QString editorLanguageLabel(const QString &path);

class CodeEditor : public QPlainTextEdit {
  Q_OBJECT
public:
  explicit CodeEditor(QWidget *parent = nullptr);

  bool loadFile(const QString &path);
  bool saveFile(QString *error = nullptr);
  bool isDirty() const { return dirty_; }
  bool isLargeFile() const { return largeFile_; }
  QString filePath() const { return path_; }
  QString content() const;
  QString originalContent() const { return savedText_; }
  QString languageLabel() const { return languageLabel_; }
  // Reloads from disk when clean, preserving cursor/scroll (external writes).
  bool reloadPreservingState();

  int lineNumberAreaWidth() const;
  void lineNumberAreaPaintEvent(QPaintEvent *event);

signals:
  void dirtyChanged(bool dirty);
  void fileSaved(const QString &path, const QString &before, const QString &after);
  void cursorMoved(int line, int column);

protected:
  void resizeEvent(QResizeEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;

private:
  void updateLineNumberAreaWidth(int blockCount);
  void updateLineNumberArea(const QRect &rect, int dy);
  void highlightCurrentLine();
  void updateDirtyState();
  void updateCursorPosition();

  LineNumberArea *lineNumberArea_ = nullptr;
  class SyntaxHighlighter *highlighter_ = nullptr;
  QString languageLabel_;
  QString path_;
  QString savedText_;
  bool dirty_ = false;
  bool largeFile_ = false;
};

} // namespace lazycoder
