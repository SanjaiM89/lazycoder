#include "ui/codeeditor.h"
#include "ui/glass_surfaces.h"

#include "ui/widgets.h"

#include <QFile>
#include <QFileInfo>
#include <QPainter>
#include <QSaveFile>
#include <QSet>
#include <QSyntaxHighlighter>
#include <QTextBlock>

namespace lazycoder {

class LineNumberArea : public QWidget {
public:
  explicit LineNumberArea(CodeEditor *editor) : QWidget(editor), editor_(editor) {}

  QSize sizeHint() const override { return QSize(editor_->lineNumberAreaWidth(), 0); }

protected:
  void paintEvent(QPaintEvent *event) override { editor_->lineNumberAreaPaintEvent(event); }

private:
  CodeEditor *editor_;
};


// editor.js highlightSource tokenizer ported to a QSyntaxHighlighter.
// Token colours are the fixed stylesheet values (styles.css .tok-*).
class SyntaxHighlighter : public QSyntaxHighlighter {
public:
  SyntaxHighlighter(QTextDocument *document, bool python, bool html, bool dark)
      : QSyntaxHighlighter(document), python_(python), html_(html), dark_(dark)
  {
    rebuildKeywords();
    refreshFormats();
  }

  void setMode(bool python, bool html)
  {
    if (python_ == python && html_ == html) return;
    python_ = python;
    html_ = html;
    rebuildKeywords();
    rehighlight();
  }

  void setDark(bool dark)
  {
    if (dark_ == dark) return;
    dark_ = dark;
    refreshFormats();
    rehighlight();
  }

protected:
  void highlightBlock(const QString &text) override
  {
    if (document()->characterCount() > 160000) return;
    int state = previousBlockState(); // 0 normal, 1 block comment, 2 template string
    const int n = int(text.size());
    int i = 0;
    const auto applyFmt = [this](int from, int length, const QTextCharFormat &format) {
      if (length > 0) setFormat(from, length, format);
    };
    while (i < n) {
      if (state == 1) {
        const int end = int(text.indexOf(QStringLiteral("*/"), i));
        if (end < 0) {
          applyFmt(i, n - i, comFormat_);
          setCurrentBlockState(1);
          return;
        }
        applyFmt(i, end + 2 - i, comFormat_);
        i = end + 2;
        state = 0;
        continue;
      }
      if (state == 2) {
        int j = i;
        bool closed = false;
        while (j < n) {
          if (text[j] == QLatin1Char('\\')) { j += 2; continue; }
          if (text[j] == QLatin1Char('`')) { ++j; closed = true; break; }
          ++j;
        }
        applyFmt(i, j - i, strFormat_);
        i = j;
        if (!closed) {
          setCurrentBlockState(2);
          return;
        }
        state = 0;
        continue;
      }
      const QChar ch = text[i];
      const QChar next = i + 1 < n ? text[i + 1] : QChar();
      if (!python_ && ch == QLatin1Char('/') && next == QLatin1Char('/')) {
        applyFmt(i, n - i, comFormat_);
        break;
      }
      if (python_ && ch == QLatin1Char('#')) {
        applyFmt(i, n - i, comFormat_);
        break;
      }
      if (!python_ && ch == QLatin1Char('/') && next == QLatin1Char('*')) {
        state = 1;
        continue;
      }
      if (ch == QLatin1Char('"') || ch == QLatin1Char('\'') || ch == QLatin1Char('`')) {
        const QChar quote = ch;
        int j = i + 1;
        bool closed = false;
        while (j < n) {
          if (text[j] == QLatin1Char('\\')) { j += 2; continue; }
          if (text[j] == quote) { ++j; closed = true; break; }
          if (text[j] == QLatin1Char('\n') && quote != QLatin1Char('`')) break;
          ++j;
        }
        applyFmt(i, j - i, quote == QLatin1Char('`') ? strFormat_ : strFormat_);
        i = j;
        if (!closed && quote == QLatin1Char('`')) {
          setCurrentBlockState(2);
          return;
        }
        continue;
      }
      if (ch.isDigit() && (i == 0 || !(text[i - 1].isLetter() || text[i - 1] == QLatin1Char('_')
                                       || text[i - 1] == QLatin1Char('$')))) {
        int j = i + 1;
        while (j < n && (text[j].isDigit() || (text[j] >= QLatin1Char('a') && text[j] <= QLatin1Char('f'))
                         || (text[j] >= QLatin1Char('A') && text[j] <= QLatin1Char('F'))
                         || text[j] == QLatin1Char('x') || text[j] == QLatin1Char('X')
                         || text[j] == QLatin1Char('.') || text[j] == QLatin1Char('_'))) {
          ++j;
        }
        applyFmt(i, j - i, numFormat_);
        i = j;
        continue;
      }
      if (ch.isLetter() || ch == QLatin1Char('_') || ch == QLatin1Char('$')) {
        int j = i + 1;
        while (j < n && (text[j].isLetterOrNumber() || text[j] == QLatin1Char('_')
                         || text[j] == QLatin1Char('$'))) {
          ++j;
        }
        const QString word = text.mid(i, j - i);
        int k = j;
        while (k < n && text[k].isSpace()) ++k;
        if (keywords_.contains(word)) {
          applyFmt(i, j - i, keyFormat_);
        } else if (k < n && text[k] == QLatin1Char('(')) {
          applyFmt(i, j - i, fnFormat_);
        }
        i = j;
        continue;
      }
      if (ch == QLatin1Char('<') && html_) {
        int j = int(text.indexOf(QLatin1Char('>'), i));
        if (j < 0) j = n - 1;
        applyFmt(i, j + 1 - i, tagFormat_);
        i = j + 1;
        continue;
      }
      ++i;
    }
    setCurrentBlockState(state);
  }

private:
  void rebuildKeywords()
  {
    // editor.js KEYWORDS / PY_KEYWORDS.
    keywords_.clear();
    const QStringList words = python_
        ? QStringList{QStringLiteral("def"), QStringLiteral("class"), QStringLiteral("return"),
                      QStringLiteral("if"), QStringLiteral("elif"), QStringLiteral("else"),
                      QStringLiteral("for"), QStringLiteral("while"), QStringLiteral("in"),
                      QStringLiteral("import"), QStringLiteral("from"), QStringLiteral("as"),
                      QStringLiteral("pass"), QStringLiteral("raise"), QStringLiteral("try"),
                      QStringLiteral("except"), QStringLiteral("finally"), QStringLiteral("with"),
                      QStringLiteral("lambda"), QStringLiteral("yield"), QStringLiteral("async"),
                      QStringLiteral("await"), QStringLiteral("None"), QStringLiteral("True"),
                      QStringLiteral("False"), QStringLiteral("and"), QStringLiteral("or"),
                      QStringLiteral("not"), QStringLiteral("is"), QStringLiteral("global"),
                      QStringLiteral("nonlocal"), QStringLiteral("assert"), QStringLiteral("del")}
        : QStringLiteral("const let var function return if else for while do switch case break "
                         "continue new class extends super import export from default async await "
                         "try catch finally throw typeof instanceof in of this null undefined true "
                         "false interface type enum public private protected readonly static void "
                         "string number boolean any unknown never as satisfies implements namespace "
                         "declare abstract yield delete")
              .split(QLatin1Char(' '));
    for (const QString &word : words) {
      if (!word.isEmpty()) keywords_.insert(word);
    }
  }

  void refreshFormats()
  {
    comFormat_.setForeground(QColor(dark_ ? "#697372" : "#8b938c"));
    comFormat_.setFontItalic(true);
    strFormat_.setForeground(QColor(dark_ ? "#a4bc7d" : "#4b6f47"));
    numFormat_.setForeground(QColor(dark_ ? "#d4b880" : "#9a773c"));
    keyFormat_.setForeground(QColor(dark_ ? "#cf828b" : "#a8525c"));
    keyFormat_.setFontWeight(QFont::DemiBold);
    fnFormat_.setForeground(QColor(dark_ ? "#8eb8ab" : "#3f756d"));
    tagFormat_.setForeground(QColor(dark_ ? "#cf828b" : "#a8525c"));
  }

  bool python_ = false;
  bool html_ = false;
  bool dark_ = false;
  QTextCharFormat comFormat_, strFormat_, numFormat_, keyFormat_, fnFormat_, tagFormat_;
  QSet<QString> keywords_;
};

QString editorLanguageLabel(const QString &path)
{
  const QString base = QFileInfo(path).fileName().toLower();
  if (base == QStringLiteral("dockerfile")) return QStringLiteral("dockerfile");
  if (base == QStringLiteral("makefile")) return QStringLiteral("makefile");
  if (base == QStringLiteral("cmakelists.txt")) return QStringLiteral("cmake");
  static const QHash<QString, QString> labels{
      {QStringLiteral(".js"), QStringLiteral("javascript")}, {QStringLiteral(".mjs"), QStringLiteral("javascript")},
      {QStringLiteral(".cjs"), QStringLiteral("javascript")}, {QStringLiteral(".jsx"), QStringLiteral("jsx")},
      {QStringLiteral(".ts"), QStringLiteral("typescript")}, {QStringLiteral(".tsx"), QStringLiteral("tsx")},
      {QStringLiteral(".json"), QStringLiteral("json")},     {QStringLiteral(".css"), QStringLiteral("css")},
      {QStringLiteral(".scss"), QStringLiteral("scss")},     {QStringLiteral(".html"), QStringLiteral("html")},
      {QStringLiteral(".htm"), QStringLiteral("html")},      {QStringLiteral(".md"), QStringLiteral("markdown")},
      {QStringLiteral(".py"), QStringLiteral("python")},     {QStringLiteral(".go"), QStringLiteral("go")},
      {QStringLiteral(".rs"), QStringLiteral("rust")},       {QStringLiteral(".java"), QStringLiteral("java")},
      {QStringLiteral(".kt"), QStringLiteral("kotlin")},     {QStringLiteral(".c"), QStringLiteral("c")},
      {QStringLiteral(".h"), QStringLiteral("c")},           {QStringLiteral(".cpp"), QStringLiteral("cpp")},
      {QStringLiteral(".cc"), QStringLiteral("cpp")},        {QStringLiteral(".hpp"), QStringLiteral("cpp")},
      {QStringLiteral(".cs"), QStringLiteral("csharp")},     {QStringLiteral(".rb"), QStringLiteral("ruby")},
      {QStringLiteral(".php"), QStringLiteral("php")},       {QStringLiteral(".sh"), QStringLiteral("shell")},
      {QStringLiteral(".bash"), QStringLiteral("shell")},    {QStringLiteral(".yml"), QStringLiteral("yaml")},
      {QStringLiteral(".yaml"), QStringLiteral("yaml")},     {QStringLiteral(".toml"), QStringLiteral("toml")},
      {QStringLiteral(".sql"), QStringLiteral("sql")},       {QStringLiteral(".xml"), QStringLiteral("xml")},
      {QStringLiteral(".svg"), QStringLiteral("svg")},       {QStringLiteral(".txt"), QStringLiteral("text")},
      {QStringLiteral(".log"), QStringLiteral("text")},      {QStringLiteral(".vue"), QStringLiteral("vue")},
      {QStringLiteral(".svelte"), QStringLiteral("svelte")}, {QStringLiteral(".dart"), QStringLiteral("dart")},
      {QStringLiteral(".swift"), QStringLiteral("swift")},   {QStringLiteral(".ex"), QStringLiteral("elixir")},
      {QStringLiteral(".exs"), QStringLiteral("elixir")},    {QStringLiteral(".lua"), QStringLiteral("lua")},
      {QStringLiteral(".ini"), QStringLiteral("ini")},       {QStringLiteral(".conf"), QStringLiteral("config")},
  };
  const QString ext = QFileInfo(base).suffix().prepend(QLatin1Char('.'));
  return labels.value(ext, QStringLiteral("text"));
}

CodeEditor::CodeEditor(QWidget *parent) : QPlainTextEdit(parent)
{
  setFont(codeFont(12));
  setFrameShape(QFrame::NoFrame);
  setLineWrapMode(QPlainTextEdit::NoWrap);
  setTabStopDistance(fontMetrics().horizontalAdvance(QLatin1Char(' ')) * 2); // tab-size: 2
  lineNumberArea_ = new LineNumberArea(this);
  viewport()->setAutoFillBackground(false);

  const auto applyPalette = [this] {
    QPalette palette = this->palette();
    palette.setColor(QPalette::Base, backdrop::active() ? QColor(Qt::transparent)
                                                         : theme().bgBase);
    palette.setColor(QPalette::Text, theme().textPrimary);
    palette.setColor(QPalette::Highlight, theme().selection);
    palette.setColor(QPalette::HighlightedText, theme().textPrimary);
    setPalette(palette);
  };
  applyPalette();

  connect(this, &QPlainTextEdit::blockCountChanged, this, &CodeEditor::updateLineNumberAreaWidth);
  connect(this, &QPlainTextEdit::updateRequest, this, &CodeEditor::updateLineNumberArea);
  connect(this, &QPlainTextEdit::cursorPositionChanged, this, &CodeEditor::highlightCurrentLine);
  connect(this, &QPlainTextEdit::cursorPositionChanged, this, &CodeEditor::updateCursorPosition);
  connect(this, &QPlainTextEdit::textChanged, this, &CodeEditor::updateDirtyState);
  highlighter_ = new SyntaxHighlighter(document(), false, false, theme().dark);
  connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this, applyPalette] {
    applyPalette();
    if (highlighter_) highlighter_->setDark(theme().dark);
    highlightCurrentLine();
  });

  updateLineNumberAreaWidth(0);
  highlightCurrentLine();
}

int CodeEditor::lineNumberAreaWidth() const
{
  return 46; // .editor-gutter flex-basis
}

void CodeEditor::updateLineNumberAreaWidth(int)
{
  setViewportMargins(lineNumberAreaWidth(), 0, 0, 0);
}

void CodeEditor::updateLineNumberArea(const QRect &rect, int dy)
{
  if (dy) lineNumberArea_->scroll(0, dy);
  else lineNumberArea_->update(0, rect.y(), lineNumberArea_->width(), rect.height());
  if (rect.contains(viewport()->rect())) updateLineNumberAreaWidth(0);
}

void CodeEditor::resizeEvent(QResizeEvent *event)
{
  QPlainTextEdit::resizeEvent(event);
  const QRect contents = contentsRect();
  lineNumberArea_->setGeometry(QRect(contents.left(), contents.top(), lineNumberAreaWidth(),
                                    contents.height()));
}

void CodeEditor::lineNumberAreaPaintEvent(QPaintEvent *event)
{
  QPainter painter(lineNumberArea_);
  const Theme &t = theme();
  if (backdrop::active()) {
    // Clear the gutter and re-apply a single translucent control wash so
    // repeated partial repaints never stack alpha or leave ghost digits.
    const QRectF gutter(0, 0, lineNumberArea_->width(), lineNumberArea_->height());
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(gutter, Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    backdrop::surface(lineNumberArea_, painter, gutter, 0, backdrop::Level::Card);
  } else {
    painter.fillRect(event->rect(), t.bgBase);
  }
  if (!backdrop::active()) {
    painter.setPen(t.borderTertiary);
    painter.drawLine(lineNumberArea_->width() - 1, event->rect().top(),
                     lineNumberArea_->width() - 1, event->rect().bottom());
  }
  painter.setFont(codeFont(11));

  QTextBlock block = firstVisibleBlock();
  int number = block.blockNumber();
  int top = int(blockBoundingGeometry(block).translated(contentOffset()).top());
  int bottom = top + int(blockBoundingRect(block).height());
  while (block.isValid() && top <= event->rect().bottom()) {
    if (block.isVisible() && bottom >= event->rect().top()) {
      painter.setPen(block.isVisible() && textCursor().blockNumber() == number
                         ? t.textSecondary : t.textMuted);
      painter.drawText(0, top, lineNumberArea_->width() - 8, fontMetrics().height(),
                       Qt::AlignRight, QString::number(number + 1));
    }
    block = block.next();
    top = bottom;
    bottom = top + int(blockBoundingRect(block).height());
    ++number;
  }
}

void CodeEditor::highlightCurrentLine()
{
  QList<QTextEdit::ExtraSelection> selections;
  if (!isReadOnly()) {
    QTextEdit::ExtraSelection selection;
    selection.format.setBackground(theme().bgHover);
    selection.format.setProperty(QTextFormat::FullWidthSelection, true);
    selection.cursor = textCursor();
    selection.cursor.clearSelection();
    selections.append(selection);
  }
  setExtraSelections(selections);
  lineNumberArea_->update();
}

void CodeEditor::updateCursorPosition()
{
  const QTextCursor cursor = textCursor();
  emit cursorMoved(cursor.blockNumber() + 1, cursor.positionInBlock() + 1);
}

void CodeEditor::updateDirtyState()
{
  const bool dirty = toPlainText() != savedText_;
  if (dirty == dirty_) return;
  dirty_ = dirty;
  emit dirtyChanged(dirty_);
}

void CodeEditor::keyPressEvent(QKeyEvent *event)
{
  if (event->key() == Qt::Key_Tab && !event->modifiers().testFlag(Qt::ControlModifier)) {
    textCursor().insertText(QStringLiteral("  "));
    return;
  }
  QPlainTextEdit::keyPressEvent(event);
}

bool CodeEditor::loadFile(const QString &path)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return false;
  // Unbounded readAll()+layout on huge files freezes the UI; refuse like
  // binary files (editing a truncated view would clobber content on save).
  const qint64 fileSize = file.size();
  if (fileSize > 100 * 1024 * 1024) return false; // too large to handle
  const bool largeFile = fileSize > 8 * 1024 * 1024;
  largeFile_ = largeFile;
  QByteArray data;
  if (largeFile) {
    data = file.read(4 * 1024 * 1024); // head only; rest streamed on demand
  } else {
    data = file.readAll();
  }
  if (data.startsWith("\xEF\xBB\xBF")) data.remove(0, 3); // strip UTF-8 BOM
  if (data.contains('\0')) return false;
  path_ = path;
  languageLabel_ = editorLanguageLabel(path);
  if (highlighter_) {
    const bool python = languageLabel_ == QStringLiteral("python") || languageLabel_ == QStringLiteral("shell");
    const bool html = languageLabel_ == QStringLiteral("html") || languageLabel_ == QStringLiteral("xml")
        || languageLabel_ == QStringLiteral("svg");
    highlighter_->setMode(python, html);
  }
  const QString text = QString::fromUtf8(data);
  setPlainText(text);
  savedText_ = text;
  dirty_ = false;
  emit dirtyChanged(false);
  document()->setModified(false);
  return true;
}

QString CodeEditor::content() const
{
  return toPlainText();
}

bool CodeEditor::reloadPreservingState()
{
  if (dirty_ || path_.isEmpty()) return false;
  const int cursorPos = textCursor().position();
  const int scroll = verticalScrollBar()->value();
  if (!loadFile(path_)) return false;
  QTextCursor cursor(document());
  cursor.setPosition(qMin(cursorPos, document()->characterCount()));
  setTextCursor(cursor);
  verticalScrollBar()->setValue(scroll);
  return true;
}

bool CodeEditor::saveFile(QString *error)
{
  if (largeFile_) {
    if (error) *error = QStringLiteral("File too large to save from this editor");
    return false;
  }
  if (path_.isEmpty()) {
    if (error) *error = QStringLiteral("No file is open");
    return false;
  }
  const QString before = savedText_;
  const QString after = toPlainText();
  QSaveFile file(path_);
  if (!file.open(QIODevice::WriteOnly)) {
    if (error) *error = file.errorString();
    return false;
  }
  file.write(after.toUtf8());
  if (!file.commit()) {
    if (error) *error = file.errorString();
    return false;
  }
  savedText_ = after;
  dirty_ = false;
  emit dirtyChanged(false);
  document()->setModified(false);
  emit fileSaved(path_, before, after);
  return true;
}

} // namespace lazycoder
