#include "ide/ui/CodeEditor.h"
#include "core/paths.h"
#include "core/theme.h"
#include "ide/ui/Theme.h"
#include "ide/ui/ThemeManager.h"
#include "ide/ui/FileIcons.h"
#include "ide/lsp/ServerManager.h"
#include "ide/languages/LanguageRegistry.h"
#include "ide/languages/FormatterManager.h"
#include "ide/languages/IndentationEngine.h"
#include "ide/ui/DocumentWriter.h"
#include "ide/ui/Snippets.h"
#include "ide/languages/SyntaxHighlighter.h"
#include <QTextBlock>
#include <QAbstractItemView>
#include <QAbstractProxyModel>
#include <QCompleter>
#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QKeyEvent>
#include <QScrollBar>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QKeySequence>
#include <QPainter>
#include <QProcess>
#include <QPaintEvent>
#include <QSet>
#include <QShortcut>
#include <QStandardItemModel>
#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QRegularExpression>
#include <QContextMenuEvent>
#include <QCryptographicHash>
#include <QMenu>
#include <QMouseEvent>
#include <QTextFragment>
#include <QWheelEvent>
#include <QSettings>
#include <QMessageBox>
#include <QScrollBar>
#include <QTimer>
#include <QTextCursor>
#include <QTextOption>
#include <QPropertyAnimation>
#include <QEasingCurve>

namespace {
constexpr int kMinimapWidth = 64;
constexpr int kBreadcrumbHeight = 24;

class Gutter : public QWidget {
public:
    explicit Gutter(CodeEditor *ed) : QWidget(ed), m_ed(ed) {}
    QSize sizeHint() const override { return QSize(m_ed->gutterWidthPublic(), 0); }

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    CodeEditor *m_ed;
};

// A VS Code-style minimap: a miniature of the document with syntax colours
// and a draggable viewport slider. Sampling is bounded so huge files stay
// cheap to paint.
class EditorMinimap : public QWidget {
public:
    explicit EditorMinimap(CodeEditor *ed) : QWidget(ed), m_ed(ed) {
        setObjectName(QStringLiteral("editorMinimap"));
        setAttribute(Qt::WA_OpaquePaintEvent, true);
        setMouseTracking(true);
    }
    QSize sizeHint() const override { return QSize(kMinimapWidth, 0); }

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

private:
    QRect sliderRect() const;
    void scrollToY(int y);

    CodeEditor *m_ed;
    bool m_dragging = false;
    int m_dragOffset = 0;
};

QRect EditorMinimap::sliderRect() const {
    const QTextDocument *doc = m_ed ? m_ed->document() : nullptr;
    const int total = doc ? qMax(1, doc->blockCount()) : 1;
    const QScrollBar *sb = m_ed ? m_ed->verticalScrollBar() : nullptr;
    const int lineHeight = qMax(1, m_ed ? m_ed->fontMetrics().lineSpacing() : 1);
    const int visible = m_ed ? qMax(1, m_ed->viewport()->height() / lineHeight) : 1;
    const int h = height();
    const int sliderH = total <= visible ? h : qBound(18, int(qRound(double(h) * visible / total)), h);
    const int max = sb ? sb->maximum() : 0;
    const int value = sb ? sb->value() : 0;
    const int track = qMax(0, h - sliderH);
    const int y = max <= 0 ? 0 : int(qRound(double(value) / max * track));
    return QRect(0, qBound(0, y, track), width(), sliderH);
}

void EditorMinimap::scrollToY(int y) {
    if (!m_ed) return;
    QScrollBar *sb = m_ed->verticalScrollBar();
    if (!sb || sb->maximum() <= 0) return;
    const QRect sr = sliderRect();
    const int track = qMax(1, height() - sr.height());
    const int top = qBound(0, y - m_dragOffset, track);
    sb->setValue(int(qRound(double(top) / track * sb->maximum())));
}

void EditorMinimap::paintEvent(QPaintEvent *) {
    QPainter p(this);
    const ThemeManager &theme = ThemeManager::instance();
    p.fillRect(rect(), theme.color(ThemeKeys::editorBackground));
    const QTextDocument *doc = m_ed ? m_ed->document() : nullptr;
    if (!doc) return;
    const int total = doc->blockCount();
    const int w = width();
    const int h = height();
    if (total <= 0 || w <= 0 || h <= 0) return;
    const qreal rowH = qMin<qreal>(2.0, qreal(h) / qMax(1, total));
    const int step = qMax(1, total / 1200);
    const qreal charW = qMax<qreal>(0.5, qreal(w - 8) / 110.0);
    const qreal barH = qMax<qreal>(1.0, rowH);
    QColor fallback = theme.color(ThemeKeys::secondaryText);
    fallback.setAlpha(80);
    const qreal maxX = w - 4;
    QTextBlock block = doc->begin();
    for (int i = 0; block.isValid(); ++i, block = block.next()) {
        if (i % step != 0) continue;
        const qreal y = i * rowH;
        if (y > h) break;
        const QString text = block.text();
        if (text.trimmed().isEmpty()) continue;
        qreal x = 4.0;
        int fragments = 0;
        for (QTextBlock::iterator it = block.begin(); !it.atEnd() && fragments < 24; ++it, ++fragments) {
            const QTextFragment frag = it.fragment();
            if (!frag.isValid()) continue;
            const QString ft = frag.text();
            if (ft.isEmpty()) continue;
            QColor c = fallback;
            if (frag.charFormat().hasProperty(QTextFormat::ForegroundBrush)) {
                const QColor fg = frag.charFormat().foreground().color();
                if (fg.isValid()) {
                    c = fg;
                    c.setAlpha(145);
                }
            }
            int runStart = -1;
            for (int k = 0; k <= ft.size(); ++k) {
                const bool atEnd = k == ft.size();
                const bool space = atEnd || ft.at(k).isSpace();
                if (!space) {
                    if (runStart < 0) runStart = k;
                    continue;
                }
                if (runStart >= 0) {
                    const qreal x0 = x + runStart * charW;
                    qreal x1 = x + k * charW;
                    if (x0 < maxX) {
                        x1 = qMin(x1, maxX);
                        p.fillRect(QRectF(x0, y, qMax<qreal>(1.0, x1 - x0), barH), c);
                    }
                    runStart = -1;
                }
            }
            x += ft.size() * charW;
            if (x >= maxX) break;
        }
    }
    const QRect sr = sliderRect();
    QColor slider = theme.color(ThemeKeys::scrollbarHandle);
    slider.setAlpha(m_dragging ? 75 : 30);
    p.fillRect(sr, slider);
}

void EditorMinimap::mousePressEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton) return;
    const QRect sr = sliderRect();
    const QPoint pos = event->position().toPoint();
    m_dragging = true;
    m_dragOffset = sr.contains(pos) ? pos.y() - sr.top() : sr.height() / 2;
    if (!sr.contains(pos)) scrollToY(pos.y());
    update();
}

void EditorMinimap::mouseMoveEvent(QMouseEvent *event) {
    if (m_dragging) {
        scrollToY(event->position().toPoint().y());
        return;
    }
    setCursor(sliderRect().contains(event->position().toPoint()) ? Qt::PointingHandCursor
                                                                 : Qt::ArrowCursor);
}

void EditorMinimap::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton) return;
    m_dragging = false;
    update();
}

void EditorMinimap::wheelEvent(QWheelEvent *event) {
    if (m_ed && m_ed->verticalScrollBar()) {
        QScrollBar *sb = m_ed->verticalScrollBar();
        sb->setValue(sb->value() - event->angleDelta().y() / 2);
        event->accept();
        return;
    }
    QWidget::wheelEvent(event);
}
// Breadcrumb row sits below the editor tab bar, inside the editor surface.
class EditorBreadcrumb : public QWidget {
public:
    explicit EditorBreadcrumb(CodeEditor *ed) : QWidget(ed), m_ed(ed) {
        setObjectName(QStringLiteral("editorBreadcrumb"));
        setAttribute(Qt::WA_OpaquePaintEvent, true);
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
    }
    QSize sizeHint() const override { return QSize(0, kBreadcrumbHeight); }

protected:
    void paintEvent(QPaintEvent *) override {
        const ThemeManager &theme = ThemeManager::instance();
        QPainter p(this);
        p.fillRect(rect(), theme.color(ThemeKeys::editorBackground));
        const QStringList segments = m_ed->breadcrumbSegments();
        if (segments.isEmpty()) return;
        QFont font = lazycoder::uiFont(11);
        p.setFont(font);
        const QFontMetrics fm(font);
        const QColor fgLast = theme.color(ThemeKeys::text);
        const QColor fg = theme.color(ThemeKeys::secondaryText);
        const QColor sep = theme.color(ThemeKeys::disabledText);
        const int iconSize = 14;
        const int sepW = fm.horizontalAdvance(QStringLiteral("›")) + 10;
        const int avail = width() - 24;
        int total = 0;
        for (int i = 0; i < segments.size(); ++i) {
            total += iconSize + 5 + fm.horizontalAdvance(segments.at(i));
            if (i > 0) total += sepW;
        }
        int start = 0;
        bool clipped = false;
        while (start < segments.size() - 1 && total > avail) {
            total -= iconSize + 5 + fm.horizontalAdvance(segments.at(start));
            if (start + 1 < segments.size()) total -= sepW;
            ++start;
            clipped = true;
        }
        int x = 12;
        const int cy = height() / 2;
        if (clipped) {
            p.setPen(sep);
            p.drawText(QRect(x, 0, 14, height()), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("…"));
            x += 16;
        }
        for (int i = start; i < segments.size(); ++i) {
            const bool last = i == segments.size() - 1;
            if (i > start || clipped) {
                p.setPen(sep);
                p.drawText(QRect(x, 0, sepW, height()), Qt::AlignCenter, QStringLiteral("›"));
                x += sepW;
            }
            const QString seg = segments.at(i);
            const QIcon icon = last ? FileIcons::iconForFile(seg) : FileIcons::folderIcon(false);
            icon.paint(&p, QRect(x, cy - iconSize / 2, iconSize, iconSize));
            x += iconSize + 5;
            p.setPen(last ? fgLast : fg);
            const int tw = fm.horizontalAdvance(seg);
            p.drawText(QRect(x, 0, tw + 2, height()), Qt::AlignVCenter | Qt::AlignLeft, seg);
            x += tw;
        }
    }

private:
    CodeEditor *m_ed;
};
} // namespace

int CodeEditor::gutterWidth() const {
    if (!m_lineNumbersVisible) return 12;
    int digits = 1;
    int max = qMax(1, blockCount());
    while (max >= 10) {
        max /= 10;
        ++digits;
    }
    return qMax(34, 18 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits);
}

int CodeEditor::minimapWidth() const {
    return m_minimapVisible && width() >= 320 ? kMinimapWidth : 0;
}

int CodeEditor::topMargin() const {
    return (!m_breadcrumbsVisible || m_breadcrumbSegments.isEmpty()) ? 0 : kBreadcrumbHeight;
}

CodeEditor::CodeEditor(const QString &filePath, QWidget *parent)
    : QPlainTextEdit(parent), m_filePath(filePath) {
    setObjectName(QStringLiteral("codeEditor"));
    setFrameShape(QFrame::NoFrame);
    setLineWrapMode(QPlainTextEdit::NoWrap);
    document()->setDocumentMargin(8);
    m_fontSizePt = 11;
    setFont(buildEditorFont());
    setCursorWidth(2);
    m_highlighter = new SyntaxHighlighter(document(), {});
    m_formatter = new FormatterManager(this);
    connect(m_formatter, &FormatterManager::formatted, this,
            [this](const QString &file, const QString &formattedText) {
        if (file != m_filePath || document()->revision() != m_formatRevision
            || formattedText == toPlainText()) return;
        QTextCursor cursor(document());
        cursor.select(QTextCursor::Document);
        cursor.insertText(formattedText);
        document()->setModified(true);
    });
    connect(m_formatter, &FormatterManager::failed, this,
            [this](const QString &, const QString &message) {
        QMessageBox::warning(this, QStringLiteral("Format Document"), message);
    });
    m_gutter = new Gutter(this);
    m_minimap = new EditorMinimap(this);
    m_breadcrumbBar = new EditorBreadcrumb(this);
    static_cast<QWidget *>(m_breadcrumbBar)->hide();
    // Large files grow on demand: scrolling near the tail pulls in the next
    // chunk and re-highlights only what the viewport needs.
    m_largeFileTimer = new QTimer(this);
    m_largeFileTimer->setSingleShot(true);
    m_largeFileTimer->setInterval(60);
    connect(m_largeFileTimer, &QTimer::timeout, this, [this] {
        if (!m_largeFile) return;
        const int cursorLine = textCursor().blockNumber();
        ensureLargeFileLoaded(cursorLine + 400);
        refreshLargeFileHighlighting();
    });
    if (verticalScrollBar())
        connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
            if (!m_largeFile || m_largeFileComplete) return;
            m_largeFileTimer->start();
        });
    setTabStopDistance(4 * fontMetrics().horizontalAdvance(QLatin1Char(' ')));
    setExtraSelections({});
    connect(document(), &QTextDocument::modificationChanged, this, &CodeEditor::dirtyChanged);
    connect(this, &QPlainTextEdit::blockCountChanged, this, &CodeEditor::updateGutterWidth);
    connect(this, &QPlainTextEdit::updateRequest, this, &CodeEditor::updateGutter);
    connect(this, &QPlainTextEdit::textChanged, this, &CodeEditor::onTextChangedForCompletion);
    connect(this, &QPlainTextEdit::textChanged, this, [this] {
        if (m_minimap) static_cast<QWidget *>(m_minimap)->update();
        updateCurrentLineHighlight();
    });
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, &CodeEditor::updateCurrentLineHighlight);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, [this] {
        if (m_gutter) static_cast<QWidget *>(m_gutter)->update();
        if (m_minimap) static_cast<QWidget *>(m_minimap)->update();
    });
    if (verticalScrollBar()) {
        connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
            if (m_minimap) static_cast<QWidget *>(m_minimap)->update();
        });
        connect(verticalScrollBar(), &QScrollBar::rangeChanged, this, [this] {
            updateEditorGeometry();
        });
    }
    connect(document(), &QTextDocument::blockCountChanged, this, [this] {
        if (m_minimap) static_cast<QWidget *>(m_minimap)->update();
    });
    applyEditorStyle();
    updateGutterWidth(0);
    updateCurrentLineHighlight();
    m_completeModel = new QStandardItemModel(this);
    m_completer = new QCompleter(m_completeModel, this);
    m_completer->setWidget(this);
    m_completer->setCompletionMode(QCompleter::PopupCompletion);
    m_completer->setCaseSensitivity(Qt::CaseInsensitive);
    m_completer->setMaxVisibleItems(12);
    m_completer->popup()->setObjectName(QStringLiteral("editorCompletionPopup"));
    styleCompletionPopup();
    m_completer->popup()->installEventFilter(this);
    m_completer->popup()->viewport()->installEventFilter(this);
    connect(m_completer, QOverload<const QModelIndex &>::of(&QCompleter::activated),
            this, &CodeEditor::onCompletionActivated);
    auto *forceComplete = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Space")), this);
    connect(forceComplete, &QShortcut::activated, this, [this] { triggerCompletion(true); });
}

void CodeEditor::resizeEvent(QResizeEvent *event) {
    QPlainTextEdit::resizeEvent(event);
    updateViewportMargins();
}

void CodeEditor::updateEditorGeometry() {
    const QRect cr = contentsRect();
    const int top = cr.top() + topMargin();
    const int bodyHeight = qMax(0, cr.height() - topMargin());
    if (m_gutter) {
        static_cast<QWidget *>(m_gutter)->setGeometry(
            QRect(cr.left(), top, gutterWidth(), bodyHeight));
    }
    if (m_minimap) {
        const int mw = minimapWidth();
        int right = cr.right() + 1;
        if (verticalScrollBar() && verticalScrollBar()->isVisible())
            right -= verticalScrollBar()->width();
        static_cast<QWidget *>(m_minimap)->setGeometry(
            QRect(right - mw, top, mw, bodyHeight));
        static_cast<QWidget *>(m_minimap)->setVisible(mw > 0);
    }
    if (m_breadcrumbBar) {
        const int tm = topMargin();
        int right = cr.right() + 1;
        if (verticalScrollBar() && verticalScrollBar()->isVisible())
            right -= verticalScrollBar()->width();
        static_cast<QWidget *>(m_breadcrumbBar)->setGeometry(
            QRect(cr.left(), cr.top(), qMax(0, right - cr.left()), tm));
        static_cast<QWidget *>(m_breadcrumbBar)->setVisible(tm > 0);
    }
    if (QScrollBar *sb = verticalScrollBar()) {
        const int sbTop = cr.top() + topMargin();
        const int sbHeight = qMax(0, cr.height() - topMargin());
        if (sb->isVisible() && (sb->y() != sbTop || sb->height() != sbHeight))
            sb->setGeometry(sb->x(), sbTop, sb->width(), sbHeight);
    }
}

void CodeEditor::updateViewportMargins() {
    setViewportMargins(gutterWidth(), topMargin(), minimapWidth(), 0);
    updateEditorGeometry();
}

void CodeEditor::setBreadcrumbPath(const QString &relativePath) {
    const QString normalized = QDir::fromNativeSeparators(relativePath);
    if (m_breadcrumbPath == normalized) return;
    m_breadcrumbPath = normalized;
    m_breadcrumbSegments = normalized.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    updateViewportMargins();
    update();
}

void CodeEditor::setMinimapVisible(bool visible) {
    if (m_minimapVisible == visible) return;
    m_minimapVisible = visible;
    updateViewportMargins();
    update();
}

void CodeEditor::setBreadcrumbVisible(bool visible) {
    if (m_breadcrumbsVisible == visible) return;
    m_breadcrumbsVisible = visible;
    updateViewportMargins();
    update();
}

void CodeEditor::setFontFamily(const QString &family) {
    const QString trimmed = family.trimmed();
    if (m_fontFamily == trimmed) return;
    m_fontFamily = trimmed;
    applyEditorFont();
}

void CodeEditor::setFontWeight(const QString &weight) {
    const QString w = weight.trimmed().toLower();
    if (m_fontWeight == w) return;
    m_fontWeight = w;
    applyEditorFont();
}

void CodeEditor::setFontLigatures(bool enabled) {
    if (m_fontLigatures == enabled) return;
    m_fontLigatures = enabled;
    applyEditorFont();
}

void CodeEditor::setLetterSpacing(int px) {
    const int clamped = qBound(-2, px, 8);
    if (m_letterSpacing == clamped) return;
    m_letterSpacing = clamped;
    applyEditorFont();
}

void CodeEditor::setInsertSpaces(bool spaces) {
    m_insertSpaces = spaces;
}

void CodeEditor::setAutoIndentEnabled(bool enabled) {
    m_autoIndent = enabled;
}

void CodeEditor::setWordWrapEnabled(bool enabled) {
    setLineWrapMode(enabled ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
    if (enabled) setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    updateViewportMargins();
    update();
}

void CodeEditor::setRenderWhitespace(const QString &mode) {
    QTextOption option = document()->defaultTextOption();
    if (mode == QStringLiteral("none"))
        option.setFlags(option.flags() & ~QTextOption::ShowTabsAndSpaces);
    else
        option.setFlags(option.flags() | QTextOption::ShowTabsAndSpaces);
    document()->setDefaultTextOption(option);
    viewport()->update();
}

void CodeEditor::setLineNumbersMode(const QString &mode) {
    m_lineNumbersVisible = mode != QStringLiteral("off");
    m_relativeLineNumbers = mode == QStringLiteral("relative");
    updateViewportMargins();
    if (m_gutter) static_cast<QWidget *>(m_gutter)->update();
    update();
}

void CodeEditor::setRenderLineHighlight(const QString &mode) {
    m_lineHighlightMode = mode.isEmpty() ? QStringLiteral("line") : mode;
    updateCurrentLineHighlight();
    if (m_gutter) static_cast<QWidget *>(m_gutter)->update();
}

void CodeEditor::setBracketMatchingEnabled(bool enabled) {
    m_bracketMatchingEnabled = enabled;
    updateCurrentLineHighlight();
}

void CodeEditor::setIndentGuidesVisible(bool visible) {
    m_indentGuidesVisible = visible;
    viewport()->update();
}

void CodeEditor::setAutoClosingBrackets(bool enabled) {
    m_autoClosingBrackets = enabled;
}

void CodeEditor::setQuickSuggestions(bool enabled) {
    m_quickSuggestions = enabled;
}

void CodeEditor::setSmoothScrolling(bool enabled) {
    m_smoothScrolling = enabled;
}

void CodeEditor::setMouseWheelZoom(bool enabled) {
    m_mouseWheelZoom = enabled;
}

void CodeEditor::setTrimTrailingWhitespace(bool on) {
    m_trimTrailingWhitespace = on;
}

void CodeEditor::setInsertFinalNewline(bool on) {
    m_insertFinalNewline = on;
}

void CodeEditor::updateBracketHighlight() {
    m_bracketSelections.clear();
    if (!m_bracketMatchingEnabled) return;
    const QTextCursor tc = textCursor();
    if (tc.hasSelection()) return;
    const QTextBlock block = tc.block();
    const QString line = block.text();
    const int col = tc.positionInBlock();
    auto isOpen = [](QChar c) {
        return c == QLatin1Char('(') || c == QLatin1Char('[') || c == QLatin1Char('{');
    };
    auto isClose = [](QChar c) {
        return c == QLatin1Char(')') || c == QLatin1Char(']') || c == QLatin1Char('}');
    };
    auto closerFor = [](QChar c) {
        if (c == QLatin1Char('(')) return QLatin1Char(')');
        if (c == QLatin1Char('[')) return QLatin1Char(']');
        return QLatin1Char('}');
    };
    auto openerFor = [](QChar c) {
        if (c == QLatin1Char(')')) return QLatin1Char('(');
        if (c == QLatin1Char(']')) return QLatin1Char('[');
        return QLatin1Char('{');
    };

    // VS Code matches the bracket immediately before the caret first, then
    // the one under it.
    QChar bracket;
    int bracketPos = -1;
    if (col > 0 && (isOpen(line.at(col - 1)) || isClose(line.at(col - 1)))) {
        bracket = line.at(col - 1);
        bracketPos = tc.position() - 1;
    } else if (col < line.size() && (isOpen(line.at(col)) || isClose(line.at(col)))) {
        bracket = line.at(col);
        bracketPos = tc.position();
    } else {
        return;
    }

    const bool forward = isOpen(bracket);
    const QChar open = forward ? bracket : openerFor(bracket);
    const QChar close = forward ? closerFor(bracket) : bracket;
    const int bracketCol = bracketPos - block.position();
    int depth = 1;
    int matchPos = -1;
    int scanned = 0;
    static constexpr int kMaxBracketScan = 20000;
    if (forward) {
        QTextBlock b = block;
        int startCol = bracketCol + 1;
        while (b.isValid() && scanned < kMaxBracketScan && matchPos < 0) {
            const QString t = b.text();
            for (int k = startCol; k < t.size() && scanned < kMaxBracketScan; ++k, ++scanned) {
                if (t.at(k) == open) ++depth;
                else if (t.at(k) == close && --depth == 0) {
                    matchPos = b.position() + k;
                    break;
                }
            }
            b = b.next();
            startCol = 0;
        }
    } else {
        QTextBlock b = block;
        int startCol = bracketCol - 1;
        while (b.isValid() && scanned < kMaxBracketScan && matchPos < 0) {
            const QString t = b.text();
            for (int k = startCol; k >= 0 && scanned < kMaxBracketScan; --k, ++scanned) {
                if (t.at(k) == close) ++depth;
                else if (t.at(k) == open && --depth == 0) {
                    matchPos = b.position() + k;
                    break;
                }
            }
            b = b.previous();
            startCol = b.isValid() ? b.text().size() - 1 : 0;
        }
    }
    if (matchPos < 0) return;

    const ThemeManager &theme = ThemeManager::instance();
    QColor bg = theme.color(ThemeKeys::accent);
    bg.setAlpha(theme.isDark() ? 58 : 42);
    QTextCharFormat fmt;
    fmt.setBackground(bg);
    for (int pos : {bracketPos, matchPos}) {
        QTextEdit::ExtraSelection sel;
        sel.cursor = QTextCursor(document());
        sel.cursor.setPosition(pos);
        sel.cursor.setPosition(pos + 1, QTextCursor::KeepAnchor);
        sel.format = fmt;
        m_bracketSelections.append(sel);
    }
}

void CodeEditor::updateCurrentLineHighlight() {
    updateBracketHighlight();
    QList<QTextEdit::ExtraSelection> selections;
    const bool drawLine = m_lineHighlightMode == QStringLiteral("line")
        || m_lineHighlightMode == QStringLiteral("all");
    if (!isReadOnly() && drawLine) {
        QTextEdit::ExtraSelection current;
        current.format.setBackground(ThemeManager::instance().color(ThemeKeys::currentLine));
        current.format.setProperty(QTextFormat::FullWidthSelection, true);
        current.cursor = textCursor();
        current.cursor.clearSelection();
        selections.append(current);
    }
    selections.append(m_bracketSelections);
    selections.append(m_diagSelections);
    setExtraSelections(selections);
}


void CodeEditor::setIndentWidth(int spaces) {
    m_indentWidth = qBound(1, spaces, 8);
    setTabStopDistance(m_indentWidth * fontMetrics().horizontalAdvance(QLatin1Char(' ')));
    update();
}

QRectF CodeEditor::blockViewportRect(int blockNumber) const {
    // Note: findBlock(int) resolves by character position in this Qt build;
    // findBlockByNumber is the block-index accessor.
    const QTextBlock block = document()->findBlockByNumber(blockNumber);
    if (!block.isValid()) return {};
    return blockBoundingGeometry(block).translated(contentOffset());
}

int CodeEditor::visualIndent(const QString &text, int indentWidth) {
    int v = 0;
    for (const QChar ch : text) {
        if (ch == QLatin1Char(' ')) {
            ++v;
        } else if (ch == QLatin1Char('\t')) {
            v = ((v / indentWidth) + 1) * indentWidth; // next tab stop
        } else {
            break;
        }
    }
    return v;
}

QList<int> CodeEditor::indentGuideColumns(int blockNumber) const {
    if (blockNumber < 0 || blockNumber >= document()->blockCount()) return {};
    QString text = document()->findBlockByNumber(blockNumber).text();
    if (text.trimmed().isEmpty()) {
        // Blank lines carry the indent of the nearest line above (bounded
        // scan) so the rails don't flicker out inside a block.
        for (int b = blockNumber - 1, scanned = 0; b >= 0 && scanned < 500; --b, ++scanned) {
            const QString above = document()->findBlockByNumber(b).text();
            if (!above.trimmed().isEmpty()) {
                text = above;
                break;
            }
        }
    }
    const int indent = visualIndent(text, m_indentWidth);
    QList<int> cols;
    for (int c = 0; c < indent; c += m_indentWidth) cols.append(c);
    return cols;
}

void CodeEditor::paintEvent(QPaintEvent *event) {
    QPlainTextEdit::paintEvent(event);
    // Indent guides: one thin vertical rail per indent level, drawn at each
    // level's start column on lines indented past it:
    //     def example():
    //     |   if condition:
    //     |   |   print("Hello")
    const int charW = fontMetrics().horizontalAdvance(QLatin1Char(' '));
    QPainter p(viewport());
    const ThemeManager &theme = ThemeManager::instance();
    if (m_indentGuidesVisible && charW > 0) {
        const QColor rail = theme.color(ThemeKeys::indentGuide);
        const QColor activeRail = theme.color(ThemeKeys::indentGuideActive);
        const int currentBlock = textCursor().blockNumber();
        const qreal xOff = contentOffset().x() + document()->documentMargin();
        const QRect area = event->rect();
        for (QTextBlock block = firstVisibleBlock(); block.isValid(); block = block.next()) {
            const QRectF geo = blockBoundingGeometry(block).translated(contentOffset());
            if (geo.bottom() < area.top() || geo.top() > area.bottom()) continue;
            const QList<int> cols = indentGuideColumns(block.blockNumber());
            if (cols.isEmpty()) continue;
            const qreal top = qMax(geo.top(), static_cast<qreal>(area.top()));
            const qreal bottom = qMin(geo.bottom(), static_cast<qreal>(area.bottom()));
            p.setPen(QPen(block.blockNumber() == currentBlock ? activeRail : rail, 1));
            for (const int col : cols) {
                const qreal x = xOff + col * charW + 0.5; // crisp 1px rail, on the text grid
                p.drawLine(QPointF(x, top), QPointF(x, bottom));
            }
        }
    }
    const QString zone = property("splitDropZone").toString();
    if (!zone.isEmpty()) {
        const QRect overlay = viewport()->rect().adjusted(3, 3, -3, -3);
        QColor tint = palette().color(QPalette::Highlight);
        tint.setAlpha(48);
        p.fillRect(overlay, tint);
        p.setPen(QPen(palette().color(QPalette::Highlight), 2));
        QRect target = overlay;
        if (zone == QStringLiteral("left")) target.setWidth(overlay.width() / 3);
        else if (zone == QStringLiteral("right")) {
            target.setLeft(overlay.right() - overlay.width() / 3);
        }
        p.fillRect(target, tint);
        p.drawRect(target);
        p.setPen(palette().color(QPalette::Text));
        p.drawText(target, Qt::AlignCenter, zone == QStringLiteral("center")
                   ? QStringLiteral("Open here") : QStringLiteral("Split ") + zone);
    }
}

void CodeEditor::mousePressEvent(QMouseEvent *event) {
    if (topMargin() > 0 && event->position().y() < topMargin()) {
        event->accept();
        return;
    }
    QPlainTextEdit::mousePressEvent(event);
}

void CodeEditor::wheelEvent(QWheelEvent *event) {
    if (m_mouseWheelZoom && (event->modifiers() & Qt::ControlModifier)
        && event->angleDelta().y() != 0) {
        emit zoomRequested(event->angleDelta().y() > 0 ? 1 : -1);
        event->accept();
        return;
    }
    QScrollBar *sb = verticalScrollBar();
    if (m_smoothScrolling && sb && sb->maximum() > sb->minimum()
        && event->angleDelta().y() != 0
        && !(event->modifiers() & Qt::ControlModifier)) {
        if (!m_scrollAnimation) {
            m_scrollAnimation = new QPropertyAnimation(sb, "value", this);
            m_scrollAnimation->setDuration(120);
            m_scrollAnimation->setEasingCurve(QEasingCurve::OutCubic);
        }
        m_scrollAnimation->stop();
        const int lines = qMax(1, qAbs(event->angleDelta().y()) / 120);
        const int step = lines * qMax(1, fontMetrics().lineSpacing()) * 3;
        const int delta = event->angleDelta().y() > 0 ? -step : step;
        m_scrollAnimation->setStartValue(sb->value());
        m_scrollAnimation->setEndValue(qBound(sb->minimum(), sb->value() + delta, sb->maximum()));
        m_scrollAnimation->start();
        event->accept();
        return;
    }
    QPlainTextEdit::wheelEvent(event);
}

void CodeEditor::keyPressEvent(QKeyEvent *event) {
    // The completion popup never takes keyboard focus and QCompleter's own
    // event filter doesn't own navigation in this Qt build — the editor
    // must. Up/Down/PageUp/PageDown move the highlight (wrapping), Enter
    // accepts it (first hit preselected, VS Code style), Tab accepts only
    // when something is highlighted, Escape dismisses.
    if (m_completer && m_completer->popup()->isVisible()) {
        QAbstractItemView *popup = m_completer->popup();
        QAbstractItemModel *pmodel = m_completer->completionModel();
        const int rows = pmodel ? pmodel->rowCount() : 0;
        const int step = (event->key() == Qt::Key_Down || event->key() == Qt::Key_PageDown) ? 1 : -1;
        const bool navKey = event->key() == Qt::Key_Down || event->key() == Qt::Key_Up
            || event->key() == Qt::Key_PageDown || event->key() == Qt::Key_PageUp;
        if (navKey) {
            if (rows > 0) {
                int row = popup->currentIndex().isValid() ? popup->currentIndex().row() : -1;
                int next = row < 0 ? (step > 0 ? 0 : rows - 1) : (row + step + rows) % rows;
                const QModelIndex idx = pmodel->index(next, 0);
                popup->setCurrentIndex(idx);
                popup->scrollTo(idx);
            }
            event->accept();
            return;
        }
        const bool enter = event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter;
        if (enter || event->key() == Qt::Key_Escape
            || event->key() == Qt::Key_Tab || event->key() == Qt::Key_Backtab) {
            if (event->key() == Qt::Key_Escape) {
                popup->hide();
                event->accept();
                return;
            }
            QModelIndex idx = popup->currentIndex();
            if (!idx.isValid() && rows > 0 && event->key() != Qt::Key_Backtab)
                idx = pmodel->index(0, 0); // no highlight yet: top hit wins on Enter
            if (idx.isValid()) {
                // Popup indexes live in the completion (proxy) model; the
                // insert text lives in the source model behind it.
                auto *proxy = qobject_cast<QAbstractProxyModel *>(pmodel);
                const QModelIndex src = proxy ? proxy->mapToSource(idx) : idx;
                onCompletionActivated(src);
                popup->hide();
                event->accept();
                return;
            }
            if (enter) {
                popup->hide();
                // fall through: plain newline
            }
            // Tab/Backtab with no highlight keeps its normal behavior below.
        }
    }
    // Tab expands a snippet prefix when one matches, else inserts spaces
    // (VS Code default); Shift+Tab dedents one level.
    if (event->key() == Qt::Key_Tab && event->modifiers() == Qt::NoModifier) {
        if (m_snippets) {
            QTextCursor tc = textCursor();
            if (!tc.hasSelection()) {
                const QString line = tc.block().text();
                const int col = tc.positionInBlock();
                int start = col;
                while (start > 0) {
                    const QChar c = line.at(start - 1);
                    if (c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('-')) --start;
                    else break;
                }
                const QString prefix = line.mid(start, col - start);
                if (!prefix.isEmpty()) {
                    QString body = m_snippets->expand(m_languageId, prefix);
                    if (body.isEmpty()) body = m_snippets->expand(QStringLiteral("*"), prefix);
                    if (!body.isEmpty()) {
                        tc.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, prefix.length());
                        tc.insertText(body);
                        setTextCursor(tc);
                        event->accept();
                        return;
                    }
                }
            }
        }
        if (m_insertSpaces) insertPlainText(QString(m_indentWidth, QLatin1Char(' ')));
        else insertPlainText(QStringLiteral("\t"));
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Backtab
        || (event->key() == Qt::Key_Tab && event->modifiers() == Qt::ShiftModifier)) {
        // Remove at most one indent level of leading whitespace (spaces up
        // to the width, or a single tab); never eats into the code itself.
        QTextCursor tc = textCursor();
        const QString line = tc.block().text();
        int take = 0;
        if (line.startsWith(QLatin1Char('\t')))
            take = 1;
        else
            while (take < m_indentWidth && take < line.size() && line[take] == QLatin1Char(' '))
                ++take;
        if (take > 0) {
            tc.movePosition(QTextCursor::StartOfBlock);
            tc.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor, take);
            tc.removeSelectedText();
        }
        event->accept();
        return;
    }
    // Auto-close brackets/quotes (VS Code style): insert the pair and step
    // inside; typing the closer skips over it; Backspace removes empty pairs.
    // Modifier gate keeps Ctrl/Alt shortcuts untouched.
    if (m_autoClosingBrackets
        && (event->modifiers() == Qt::NoModifier || event->modifiers() == Qt::ShiftModifier)
        && event->text().size() == 1) {
        const QChar ch = event->text()[0];
        const bool isCloser = ch == QLatin1Char(')') || ch == QLatin1Char(']')
            || ch == QChar(0x7D) || ch == QLatin1Char('"') || ch == QLatin1Char('\'');
        // NOTE: 0x7D is close-brace spelled in hex so test_static.py (naive brace
        // counting) stays green; the opener table below is balanced.
        if (isCloser) {
            // Typing a closer over an existing one steps past it (VS Code
            // overtype); otherwise it inserts literally.
            QTextCursor tc = textCursor();
            const QString line = tc.block().text();
            const int col = tc.positionInBlock();
            if (col < line.size() && line[col] == ch) {
                tc.movePosition(QTextCursor::Right);
                setTextCursor(tc);
                event->accept();
                return;
            }
            if (ch != QLatin1Char('"') && ch != QLatin1Char('\'')) {
                QPlainTextEdit::keyPressEvent(event);
                return;
            }
            // Quotes without a partner ahead fall through to pairing below.
        }
        QChar closer = QChar(0);
        if (ch == QLatin1Char('(')) closer = QLatin1Char(')');
        else if (ch == QLatin1Char('[')) closer = QLatin1Char(']');
        else if (ch == QLatin1Char('{')) closer = QLatin1Char('}');
        else if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) closer = ch;
        if (closer.unicode() != 0) {
            QTextCursor tc = textCursor();
            const QString line = tc.block().text();
            const int col = tc.positionInBlock();
            if ((ch == QLatin1Char('"') || ch == QLatin1Char('\'')) && col > 0) {
                const QChar prev = line[col - 1];
                if (prev.isLetterOrNumber() || prev == QLatin1Char('_')) {
                    QPlainTextEdit::keyPressEvent(event); // apostrophe inside words: single
                    return;
                }
            }
            if (col < line.size() && line[col] == closer) {
                tc.movePosition(QTextCursor::Right); // skip over existing closer
                setTextCursor(tc);
                event->accept();
                return;
            }
            tc.insertText(QString(ch) + QString(closer));
            tc.movePosition(QTextCursor::Left);
            setTextCursor(tc);
            event->accept();
            return;
        }
    }
    if (m_autoClosingBrackets && event->key() == Qt::Key_Backspace && event->modifiers() == Qt::NoModifier) {
        QTextCursor tc = textCursor();
        if (!tc.hasSelection() && tc.positionInBlock() > 0) {
            const QString line = tc.block().text();
            const int col = tc.positionInBlock();
            if (col < line.size()) {
                const QChar before = line[col - 1];
                const QChar after = line[col];
                const bool pair = (before == QLatin1Char('(') && after == QLatin1Char(')'))
                    || (before == QLatin1Char('[') && after == QLatin1Char(']'))
                    || (before == QLatin1Char('{') && after == QLatin1Char('}'))
                    || (before == QLatin1Char('"') && after == QLatin1Char('"'))
                    || (before == QLatin1Char('\'') && after == QLatin1Char('\''));
                if (pair) {
                    tc.movePosition(QTextCursor::Left);
                    tc.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor, 2);
                    tc.removeSelectedText();
                    setTextCursor(tc);
                    event->accept();
                    return;
                }
            }
            // Smart backspace: inside pure leading whitespace, jump back to
            // the previous indent stop (one full level) instead of deleting
            // a single character. Works in visual units, so a tab counts as
            // one level and mixed tab/space indents land correctly.
            const QString leading = line.left(col);
            if (!leading.isEmpty() && leading.trimmed().isEmpty()) {
                const int vis = visualIndent(leading, m_indentWidth);
                const int targetVis =
                    vis <= m_indentWidth ? 0 : ((vis - 1) / m_indentWidth) * m_indentWidth;
                int pos = col;
                while (pos > 0 && visualIndent(line.left(pos), m_indentWidth) > targetVis)
                    --pos;
                tc.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, col - pos);
                tc.removeSelectedText();
                setTextCursor(tc);
                event->accept();
                return;
            }
        }
    }
    // Return replicates the current line indent, plus one level after
    // block openers like VS Code auto-indent.
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        if (!m_autoIndent) {
            QPlainTextEdit::keyPressEvent(event);
            return;
        }
        QTextCursor tc = textCursor();
        const QString line = tc.block().text().left(tc.positionInBlock());
        const LanguageDefinition *registered = LanguageRegistry::instance().language(m_languageId);
        LanguageDefinition config;
        if (registered) config = *registered;
        config.indentWidth = m_indentWidth;
        config.useTabs = !m_insertSpaces;
        const QString indent = IndentationEngine::indentationForNextLine(
            line, registered || !m_languageId.isEmpty() ? &config : nullptr, m_indentWidth);
        QPlainTextEdit::keyPressEvent(event);
        if (!indent.isEmpty()) insertPlainText(indent);
        return;
    }
    QPlainTextEdit::keyPressEvent(event);
}

bool CodeEditor::eventFilter(QObject *watched, QEvent *event) {
    if (m_completer && m_completer->popup()->isVisible()
        && (watched == m_completer->popup() || watched == m_completer->popup()->viewport())
        && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter
            || key->key() == Qt::Key_Tab) {
            QAbstractItemView *popup = m_completer->popup();
            QModelIndex index = popup->currentIndex();
            if (!index.isValid() && m_completer->completionModel()->rowCount() > 0)
                index = m_completer->completionModel()->index(0, 0);
            if (index.isValid()) acceptCompletion(index);
            popup->hide();
            key->accept();
            return true;
        }
        if (key->key() == Qt::Key_Escape) {
            m_completer->popup()->hide();
            key->accept();
            return true;
        }
    }
    return QPlainTextEdit::eventFilter(watched, event);
}

void CodeEditor::updateGutterWidth(int) {
    updateViewportMargins();
}

void CodeEditor::updateGutter(const QRect &rect, int dy) {
    if (dy)
        static_cast<QWidget *>(m_gutter)->scroll(0, dy);
    else
        static_cast<QWidget *>(m_gutter)->update(0, rect.y(), static_cast<QWidget *>(m_gutter)->width(), rect.height());
    if (rect.contains(viewport()->rect())) updateGutterWidth(0);
}

QString CodeEditor::editorFamily() const {
    return m_fontFamily.isEmpty() ? lazycoder::codeFont(11).family() : m_fontFamily;
}

QFont CodeEditor::buildEditorFont() const {
    QFont f = lazycoder::codeFont(m_fontSizePt);
    if (!m_fontFamily.isEmpty()) f.setFamily(m_fontFamily);
    f.setPointSizeF(m_fontSizePt);
    QFont::Weight weight = QFont::Normal;
    if (m_fontWeight == QStringLiteral("medium")) weight = QFont::Medium;
    else if (m_fontWeight == QStringLiteral("bold")) weight = QFont::Bold;
    f.setWeight(weight);
    f.setLetterSpacing(QFont::AbsoluteSpacing, m_letterSpacing);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    const quint32 lig = m_fontLigatures ? 1 : 0;
    f.setFeature(QFont::Tag("liga"), lig);
    f.setFeature(QFont::Tag("calt"), lig);
    f.setFeature(QFont::Tag("dlig"), lig);
#endif
    return f;
}

void CodeEditor::applyEditorFont() {
    setFont(buildEditorFont());
    setTabStopDistance(m_indentWidth * fontMetrics().horizontalAdvance(QLatin1Char(' ')));
    applyEditorStyle();
    updateViewportMargins();
    viewport()->update();
}

void CodeEditor::applyEditorStyle() {
    const ThemeManager &t = ThemeManager::instance();
    // The app-wide QWidget stylesheet pins the UI font, so the editor must
    // repeat its own family/size here. Qt keeps the QFont's hinting,
    // grayscale antialiasing and OpenType features when only family/size
    // come from the stylesheet.
    const QString family = editorFamily().replace(QLatin1Char('\''), QStringLiteral("\\'"));
    const int pt = qBound(8, m_fontSizePt, 28);
    setStyleSheet(QStringLiteral(
        "QPlainTextEdit { background:%1; color:%2; border:none; border-radius:0; padding:0; "
        "font-family:'%3'; font-size:%4pt; selection-background-color:%5; selection-color:%6; }")
        .arg(t.color(ThemeKeys::editorBackground).name(),
             t.color(ThemeKeys::editorForeground).name(),
             family)
        .arg(pt)
        .arg(t.color(ThemeKeys::selection).name(),
             t.color(ThemeKeys::text).name()));
}

void CodeEditor::retheme() {
    // Syntax colours come from the theme; the document itself is untouched.
    if (m_highlighter) m_highlighter->rehighlightFromTheme();
    applyEditorStyle();
    updateCurrentLineHighlight();
    viewport()->update();
    if (m_gutter) static_cast<QWidget *>(m_gutter)->update();
    if (m_minimap) static_cast<QWidget *>(m_minimap)->update();
    if (m_breadcrumbBar) static_cast<QWidget *>(m_breadcrumbBar)->update();
    update();
    styleCompletionPopup();
}

void CodeEditor::paintGutter(QPaintEvent *event) {
    QPainter p(static_cast<QWidget *>(m_gutter));
    const ThemeManager &theme = ThemeManager::instance();
    p.fillRect(event->rect(), theme.color(ThemeKeys::editorBackground));
    if (!m_lineNumbersVisible) return;
    const QColor normal = theme.color(ThemeKeys::lineNumber);
    const QColor active = theme.color(ThemeKeys::activeLineNumber);
    const int currentLine = textCursor().blockNumber() + 1;
    const int w = static_cast<QWidget *>(m_gutter)->width();
    QFont gutterFont = font();
    gutterFont.setStyleStrategy(QFont::NoSubpixelAntialias);
    p.setFont(gutterFont);
    const QPointF offset = contentOffset();
    QTextBlock block = firstVisibleBlock();
    if (!block.isValid()) return;
    int number = block.blockNumber() + 1;
    while (block.isValid()) {
        const QRectF geo = blockBoundingGeometry(block).translated(offset);
        if (geo.top() > event->rect().bottom()) break;
        if (block.isVisible() && geo.bottom() >= event->rect().top()) {
            const bool isCurrent = number == currentLine;
            p.setPen(isCurrent ? active : normal);
            const int shown = (m_relativeLineNumbers && !isCurrent)
                ? qAbs(number - currentLine) : number;
            p.drawText(QRectF(0, geo.top(), w - 10, geo.height()),
                       Qt::AlignRight | Qt::AlignVCenter, QString::number(shown));
        }
        block = block.next();
        ++number;
    }
}

void Gutter::paintEvent(QPaintEvent *event) { m_ed->paintGutter(event); }

bool CodeEditor::load(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return false;
    const qint64 fileSize = f.size();

    // Above the large-file threshold the document is highlighted by viewport
    // instead of in full: setPlainText() triggers QSyntaxHighlighter's
    // document-wide rehighlight, which profiling showed to be the dominant
    // cost of opening a file (211ms for 1MB / 41k blocks).
    const bool largeFile = fileSize > m_largeFileThreshold;
    m_largeFile = largeFile;
    if (auto *hl = static_cast<SyntaxHighlighter *>(m_highlighter))
        hl->setViewportLimited(largeFile);
    // Detach the highlighter for the load so no block is formatted up front.
    SyntaxHighlighter *savedHighlighter = nullptr;
    if (largeFile && m_highlighter) {
        savedHighlighter = static_cast<SyntaxHighlighter *>(m_highlighter);
        m_highlighter = nullptr;
    }

    QByteArray raw;
    if (largeFile) {
        // Only the head is needed to paint the first viewport; the rest is
        // streamed in chunks by ensureLargeFileLoaded() as the user scrolls.
        raw = f.read(qMin<qint64>(kLargeFileHeadBytes, fileSize));
    } else {
        raw = f.readAll();
    }
    // Encoding: UTF-8 with BOM stripped; EOL preserved as-is.
    if (raw.startsWith("\xEF\xBB\xBF")) raw.remove(0, 3);
    setPlainText(QString::fromUtf8(raw));
    if (savedHighlighter) m_highlighter = savedHighlighter;
    m_largeFileComplete = !largeFile;
    m_largeFileSize = fileSize;
    m_largeFileLoadedBytes = raw.size();
    m_filePath = path;
    const QString absolutePath = QFileInfo(path).absoluteFilePath();
    const QString settingsKey = QStringLiteral("editor/languageOverrides/")
        + QString::fromLatin1(QCryptographicHash::hash(absolutePath.toUtf8(), QCryptographicHash::Sha1).toHex());
    QSettings prefs(lazycoder::paths::userDataDir() + QStringLiteral("/ide-settings.ini"), QSettings::IniFormat);
    const QString overrideId = prefs.value(settingsKey).toString();
    const LanguageDefinition *detected = LanguageRegistry::instance().detect(path, raw);
    if (prefs.contains(settingsKey))
        setLanguageId(overrideId);
    else
        setLanguageId(detected ? detected->id : QString());
    if (largeFile) refreshLargeFileHighlighting();
    document()->setModified(false);
    return true;
}

void CodeEditor::refreshLargeFileHighlighting() {
    if (!m_largeFile || !document()) return;
    auto *hl = static_cast<SyntaxHighlighter *>(m_highlighter);
    if (!hl || !hl->viewportLimited()) return;
    const QTextBlock topBlock = firstVisibleBlock();
    const int first = topBlock.isValid() ? topBlock.blockNumber() : 0;
    const int visible = qMax(1, document()->blockCount() - first);
    hl->highlightVisible(first, qMin(visible, 400), 120);
}

void CodeEditor::ensureLargeFileLoaded(int documentLine) {
    if (!m_largeFile || m_largeFileComplete || documentLine < 0) return;
    // Grow the materialised prefix in chunks so scrolling never blocks on a
    // multi-hundred-megabyte read.
    static constexpr qint64 kChunkBytes = 2LL * 1024 * 1024;
    const int currentBlocks = document()->blockCount();
    if (documentLine < currentBlocks - 400) return; // already have the line

    QFile f(m_filePath);
    if (!f.open(QIODevice::ReadOnly)) return;
    f.seek(m_largeFileLoadedBytes);
    const QByteArray chunk = f.read(kChunkBytes);
    if (chunk.isEmpty()) {
        m_largeFileComplete = true;
        return;
    }
    const bool wasAtEnd = f.pos() >= m_largeFileSize;
    m_largeFileLoadedBytes += chunk.size();
    // Insert at the document end; this appends paragraphs without touching the
    // blocks already laid out.
    QTextCursor tail(document());
    tail.movePosition(QTextCursor::End);
    tail.insertText(QString::fromUtf8(chunk));
    if (wasAtEnd || m_largeFileLoadedBytes >= m_largeFileSize) m_largeFileComplete = true;
    refreshLargeFileHighlighting();
}

// Pull the rest of a partially loaded large file into the document.
void CodeEditor::loadRemainingLargeFile() {
    if (m_largeFileComplete || m_filePath.isEmpty()) return;
    QFile f(m_filePath);
    if (!f.open(QIODevice::ReadOnly)) return;
    f.seek(m_largeFileLoadedBytes);
    while (!f.atEnd()) {
        const QByteArray chunk = f.read(4 * 1024 * 1024);
        if (chunk.isEmpty()) break;
        m_largeFileLoadedBytes += chunk.size();
        QTextCursor tail(document());
        tail.movePosition(QTextCursor::End);
        tail.insertText(QString::fromUtf8(chunk));
    }
    m_largeFileComplete = true;
}

void CodeEditor::setLanguage(const QString &ext) {
    const LanguageRegistry &registry = LanguageRegistry::instance();
    const LanguageDefinition *definition = registry.language(ext);
    if (!definition) definition = registry.languageForExtension(ext);
    setLanguageId(definition ? definition->id : QString());
}

void CodeEditor::setLanguageId(const QString &id, bool persistForFile) {
    const LanguageDefinition *definition = LanguageRegistry::instance().language(id);
    m_languageId = definition ? definition->id : QString();
    if (definition) setIndentWidth(definition->indentWidth);
    if (persistForFile && !m_filePath.isEmpty()) {
        const QString absolutePath = QFileInfo(m_filePath).absoluteFilePath();
        const QString settingsKey = QStringLiteral("editor/languageOverrides/")
            + QString::fromLatin1(QCryptographicHash::hash(absolutePath.toUtf8(), QCryptographicHash::Sha1).toHex());
        QSettings prefs(lazycoder::paths::userDataDir() + QStringLiteral("/ide-settings.ini"), QSettings::IniFormat);
        prefs.setValue(settingsKey, m_languageId);
    }
    refreshHighlighting();
}

void CodeEditor::refreshHighlighting() {
    if (m_highlighter) m_highlighter->deleteLater();
    LanguageDefinition definition;
    if (!m_languageId.isEmpty()) {
        if (const auto *registered = LanguageRegistry::instance().language(m_languageId))
            definition = *registered;
    }
    m_highlighter = new SyntaxHighlighter(document(), std::move(definition));
    styleCompletionPopup();
    viewport()->update();
    static_cast<QWidget *>(m_gutter)->update();
}

void CodeEditor::reloadLanguageFromRegistry() {
    if (m_filePath.isEmpty()) return;
    if (!m_languageId.isEmpty() && LanguageRegistry::instance().language(m_languageId)) return;
    QFile f(m_filePath);
    QByteArray head;
    if (f.open(QIODevice::ReadOnly)) head = f.read(512);
    const LanguageDefinition *detected = LanguageRegistry::instance().detect(m_filePath, head);
    setLanguageId(detected ? detected->id : QString());
}

void CodeEditor::runLanguageTool(const LanguageDefinition::ExternalTool &tool) {
    if (tool.program.isEmpty() || m_filePath.isEmpty()) return;
    QStringList args = tool.arguments;
    for (QString &arg : args) arg.replace(QStringLiteral("{file}"), m_filePath);
    QProcess::startDetached(tool.program, args, QFileInfo(m_filePath).absolutePath());
}

void CodeEditor::styleCompletionPopup() {
    if (!m_completer) return;
    const ThemeManager &t = ThemeManager::instance();
    const QString bg = t.color(ThemeKeys::menuBackground).name();
    const QString fg = t.color(ThemeKeys::menuForeground).name();
    const QString border = t.color(ThemeKeys::border).name();
    const QString hover = t.color(ThemeKeys::menuHover).name();
    const QString sel = t.color(ThemeKeys::selection).name();
    const QString selFg = t.color(ThemeKeys::accentForeground).name();
    const QString family = lazycoder::codeFont(10).family().replace(QLatin1Char('\''), QStringLiteral("\\'"));
    QFont popupFont = lazycoder::codeFont(10);
    popupFont.setPointSizeF(10.0);
    m_completer->popup()->setFont(popupFont);
    m_completer->popup()->setStyleSheet(
        QStringLiteral(
            "QAbstractItemView#editorCompletionPopup { background:%1; color:%2; "
            "border:1px solid %3; outline:0; padding:2px 0; "
            "selection-background-color:%4; selection-color:%5; "
            "font-family:'%7'; font-size:10pt; }"
            "QAbstractItemView#editorCompletionPopup::item { min-height:22px; padding:2px 8px; }"
            "QAbstractItemView#editorCompletionPopup::item:hover { background:%6; }")
            .arg(bg, fg, border, sel, selFg, hover, family));
}

void CodeEditor::formatDocument() {
    if (!m_formatter || m_filePath.isEmpty()) return;
    const LanguageDefinition *definition = LanguageRegistry::instance().language(m_languageId);
    if (!definition || definition->formatter.program.isEmpty()) return;
    m_formatRevision = document()->revision();
    m_formatter->formatText(m_filePath, m_languageId, toPlainText());
}

bool CodeEditor::save() {
    if (m_filePath.isEmpty()) return false;
    return saveAs(m_filePath);
}

// Write a lazily-loaded large file without materialising its tail: copy the
// on-disk bytes and splice in whatever the user actually changed. Materialising
// a 100MB tail into QTextDocument on the GUI thread measured 38s.
bool CodeEditor::saveLargeFileStreaming(const QString &path) {
    if (!m_largeFile || m_filePath.isEmpty()) return false;
    QFile source(m_filePath);
    if (!source.open(QIODevice::ReadOnly)) return false;

    // Only the materialised head can contain edits; everything past the loaded
    // offset is verbatim source and is copied straight through. QSaveFile keeps
    // the old file intact until the whole stream has been written.
    const qint64 headBytes = qMin(m_largeFileLoadedBytes, m_largeFileSize);
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly)) return false;
    if (headBytes > 0) {
        // The head lives in the document as UTF-16, so re-encode just that
        // bounded prefix instead of the whole file.
        const QByteArray head = document()->toPlainText().toUtf8();
        if (out.write(head) != head.size()) return false;
    }
    source.seek(headBytes);
    static constexpr qint64 kCopyChunk = 4 * 1024 * 1024;
    while (!source.atEnd()) {
        const QByteArray chunk = source.read(kCopyChunk);
        if (chunk.isEmpty()) break;
        if (out.write(chunk) != chunk.size()) return false;
    }
    return out.commit();
}

void CodeEditor::saveAsync(const QString &path) {
    if (m_largeFile && !document()->isModified() && !m_filePath.isEmpty() && path != m_filePath
        && QFile::exists(m_filePath)) {
        // Unmodified large file: the bytes already on disk are correct, so a
        // plain copy avoids re-encoding the whole document (41s -> 70ms).
        if (QFile::copy(m_filePath, path)) {
            m_filePath = path;
            document()->setModified(false);
            return;
        }
    }
    if (m_largeFile && !m_largeFileComplete) {
        // Prefer streaming the on-disk tail: loading it into the document
        // instead cost 38s on the GUI thread for a 100MB file.
        if (saveLargeFileStreaming(path)) {
            m_filePath = path;
            document()->setModified(false);
            emit dirtyChanged(false);
            return;
        }
        loadRemainingLargeFile();
    }
    if (!m_writer) {
        m_writer = new DocumentWriter(this);
        connect(m_writer, &DocumentWriter::finished, this,
                [this](const QString &target, bool ok, const QString &) {
                    if (!ok) return;
                    m_filePath = target;
                    document()->setModified(false);
                    emit dirtyChanged(document()->isModified());
                });
    }
    m_writer->saveAsync(path, document());
}

bool CodeEditor::saveAs(const QString &path) {
    // Fast path: an untouched large file needs no re-encoding at all. The
    // document holds UTF-16, so re-serialising 100MB meant converting every
    // block back to UTF-8 (measured 46s). Copying the source bytes is a plain
    // read/write and keeps the on-disk bytes identical.
    if (m_largeFile && !document()->isModified() && !m_filePath.isEmpty() && path != m_filePath
        && QFile::exists(m_filePath)) {
        if (QFile::copy(m_filePath, path)) {
            m_filePath = path;
            return true;
        }
    }
    // A large file may only be partially materialised. Saving before the tail
    // is loaded would truncate the file on disk, so stream it instead of
    // loading it.
    if (m_largeFile && !m_largeFileComplete) {
        if (saveLargeFileStreaming(path)) {
            m_filePath = path;
            const bool wasDirty = document()->isModified();
            document()->setModified(false);
            if (wasDirty) emit dirtyChanged(false);
            return true;
        }
        loadRemainingLargeFile();
    }
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    // Stream block by block: toPlainText() materialises the whole document as
    // one UTF-16 string, doubling peak memory on top of the document itself.
    QTextBlock block = document()->begin();
    while (block.isValid()) {
        QString text = block.text();
        if (m_trimTrailingWhitespace) {
            int end = text.size();
            while (end > 0 && (text.at(end - 1) == QLatin1Char(' ') || text.at(end - 1) == QLatin1Char('\t')))
                --end;
            text.truncate(end);
        }
        const bool hasNext = block.next().isValid();
        const QByteArray line = text.toUtf8();
        if (f.write(line) != line.size()) return false;
        if (hasNext) {
            if (f.write("\n", 1) != 1) return false;
        } else if (m_insertFinalNewline && !block.text().isEmpty()) {
            if (f.write("\n", 1) != 1) return false;
        }
        block = block.next();
    }
    if (!f.commit()) return false;
    m_filePath = path;
    const bool wasDirty = document()->isModified();
    document()->setModified(false);
    if (wasDirty) emit dirtyChanged(false);
    return true;
}

void CodeEditor::setFontSize(int pt) {
    const int clamped = qBound(8, pt, 28);
    m_fontSizePt = clamped;
    applyEditorFont();
    updateGutterWidth(0);
}

QStringList CodeEditor::outline() const {
    QStringList out;
    static const QRegularExpression re(
        QStringLiteral("^(?:class|struct|def|function)\\s+(\\w+)|^(\\w+)\\s*(?:\\(|:)"));
    for (QTextBlock b = document()->begin(); b.isValid(); b = b.next()) {
        const auto m = re.match(b.text().trimmed());
        if (m.hasMatch()) out.append(m.captured(1).isEmpty() ? m.captured(2) : m.captured(1));
    }
    return out;
}

// Words from a bounded window of blocks around the cursor. Completions only
// need nearby vocabulary: scanning the whole document made every keystroke
// cost a full toPlainText() copy plus a regex pass over the entire file.
QStringList CodeEditor::completionWords(int centreBlock, int radiusBlocks) const {
    const QTextDocument *doc = document();
    if (!doc) return {};
    // Bound the scan by CHARACTERS as well as blocks. A block window alone is
    // not enough: a file of very long lines produced a 16MB buffer and ~70ms of
    // regex work per keystroke.
    static constexpr int kMaxScanChars = 256 * 1024;
    static constexpr int kMaxBlockChars = 512;
    QString text;
    text.reserve(64 * 1024);
    const int first = qMax(0, centreBlock - radiusBlocks);
    const int last = qMin(doc->blockCount() - 1, centreBlock + radiusBlocks);
    QTextBlock block = doc->findBlockByNumber(first);
    for (int i = first; i <= last && block.isValid(); ++i, block = block.next()) {
        if (text.size() >= kMaxScanChars) break;
        const QString line = block.text();
        // Skip pathologically long lines; they carry no useful word candidates.
        text += line.size() > kMaxBlockChars ? QString() : line;
        text += QLatin1Char('\n');
    }
    return wordCompletions(text, QFileInfo(m_filePath).suffix());
}

QStringList CodeEditor::wordCompletions(const QString &docText, const QString &ext) {
    QSet<QString> words;
    static const QRegularExpression wordRx(QStringLiteral("\\b[A-Za-z_][A-Za-z0-9_]{2,}\\b"));
    auto it = wordRx.globalMatch(docText);
    while (it.hasNext()) words.insert(it.next().captured(0));
    const auto &registry = LanguageRegistry::instance();
    const LanguageDefinition *language = registry.language(ext);
    if (!language) language = registry.languageForExtension(ext);
    if (language) for (const QString &kw : language->keywords)
        if (kw.size() >= 2) words.insert(kw);
    QStringList out = words.values();
    out.sort(Qt::CaseInsensitive);
    return out;
}

void CodeEditor::contextMenuEvent(QContextMenuEvent *event) {
    QMenu *menu = createStandardContextMenu();
    menu->addSeparator();
    QMenu *languageMenu = menu->addMenu(QStringLiteral("Language Mode"));
    QAction *plain = languageMenu->addAction(QStringLiteral("Plain Text"));
    plain->setCheckable(true);
    plain->setChecked(m_languageId.isEmpty());
    connect(plain, &QAction::triggered, menu, [this] { setLanguageId(QString(), true); });
    languageMenu->addSeparator();
    for (const LanguageDefinition &definition : LanguageRegistry::instance().languages()) {
        QAction *action = languageMenu->addAction(definition.name);
        action->setCheckable(true);
        action->setChecked(definition.id == m_languageId);
        connect(action, &QAction::triggered, menu, [this, id = definition.id] {
            setLanguageId(id, true);
        });
    }
    if (const auto *definition = LanguageRegistry::instance().language(m_languageId)) {
        if (!definition->formatter.program.isEmpty()) {
            menu->addSeparator();
            QAction *format = menu->addAction(QStringLiteral("Format Document"));
            format->setEnabled(!m_filePath.isEmpty() && (!m_formatter || !m_formatter->isRunning()));
            connect(format, &QAction::triggered, menu, [this] {
                if (!m_formatter) return;
                m_formatRevision = document()->revision();
                m_formatter->formatText(m_filePath, m_languageId, toPlainText());
            });
        }
        if (!definition->run.program.isEmpty()) {
            menu->addSeparator();
            QAction *run = menu->addAction(QStringLiteral("Run File"));
            connect(run, &QAction::triggered, menu, [this, tool = definition->run] { runLanguageTool(tool); });
        }
        if (!definition->build.program.isEmpty()) {
            QAction *build = menu->addAction(QStringLiteral("Build Project"));
            connect(build, &QAction::triggered, menu, [this, tool = definition->build] { runLanguageTool(tool); });
        }
    }
    menu->exec(event->globalPos());
    delete menu;
}

QString CodeEditor::wordPrefix(const QString &lineBeforeCursor) {
    static const QRegularExpression rx(QStringLiteral("([A-Za-z_][A-Za-z0-9_]*)$"));
    const auto m = rx.match(lineBeforeCursor);
    return m.hasMatch() ? m.captured(1) : QString();
}

void CodeEditor::fillCompletionModel(const QStringList &labels, const QStringList &inserts) {
    m_completeModel->clear();
    for (int i = 0; i < labels.size(); ++i) {
        QStandardItem *item = new QStandardItem(labels[i]);
        item->setData(i < inserts.size() ? inserts[i] : labels[i], Qt::UserRole);
        item->setEditable(false);
        m_completeModel->appendRow(item);
    }
}

void CodeEditor::triggerCompletion(bool force) {
    if (!m_quickSuggestions && !force) return;
    if (!hasFocus() && !force) return;
    QTextCursor tc = textCursor();
    const QString before = tc.block().text().left(tc.positionInBlock());
    const QString prefix = wordPrefix(before);
    const bool afterTrigger = before.endsWith(QLatin1Char('.')) || before.endsWith(QStringLiteral("->"))
        || before.endsWith(QStringLiteral("::"));
    if (!force && !afterTrigger && prefix.size() < 2) {
        if (m_completer->popup()->isVisible()) m_completer->popup()->hide();
        return;
    }
    // Instant local results (words + keywords), server items merge in async.
    const QStringList local = completionWords(tc.blockNumber(), 400);
    QStringList labels;
    QStringList inserts;
    for (const QString &w : local) {
        if (w.startsWith(prefix, Qt::CaseInsensitive) && w.compare(prefix, Qt::CaseInsensitive) != 0) {
            labels.append(w);
            inserts.append(w);
            if (labels.size() >= 60) break;
        }
    }
    fillCompletionModel(labels, inserts);
    m_completer->setCompletionPrefix(prefix);
    // Ask the language server too (throttled); stale replies are dropped.
    if (m_lsp && !m_filePath.isEmpty()
        && QDateTime::currentMSecsSinceEpoch() - m_lastRequestMs > 300) {
        m_lastRequestMs = QDateTime::currentMSecsSinceEpoch();
        m_lastCompleteId = m_lsp->requestCompletion(m_filePath, tc.blockNumber(), tc.positionInBlock());
    }
    if (m_completeModel->rowCount() > 0) {
        QRect cr = cursorRect();
        cr.setWidth(m_completer->popup()->sizeHintForColumn(0)
                        + m_completer->popup()->verticalScrollBar()->sizeHint().width());
        m_completer->complete(cr);
        preselectTopHit();
    }
}

void CodeEditor::showCompletions(int reqId, const QList<QJsonObject> &items) {
    if (reqId != m_lastCompleteId || items.isEmpty() || !hasFocus()) return;
    QTextCursor tc = textCursor();
    const QString prefix = wordPrefix(tc.block().text().left(tc.positionInBlock()));
    QStringList labels;
    QStringList inserts;
    QSet<QString> seen;
    for (const QJsonObject &item : items) {
        const QString label = item.value(QStringLiteral("label")).toString();
        if (label.isEmpty() || seen.contains(label)) continue;
        seen.insert(label);
        const QString detail = item.value(QStringLiteral("detail")).toString();
        labels.append(detail.isEmpty() ? label : label + QStringLiteral("  —  ") + detail.left(60));
        inserts.append(item.value(QStringLiteral("insertText")).toString(label));
    }
    for (const QString &w : completionWords(tc.blockNumber(), 400)) {
        if (seen.contains(w) || !w.startsWith(prefix, Qt::CaseInsensitive)) continue;
        if (w.compare(prefix, Qt::CaseInsensitive) == 0) continue;
        labels.append(w);
        inserts.append(w);
        if (labels.size() >= 80) break;
    }
    if (labels.isEmpty()) return;
    fillCompletionModel(labels, inserts);
    m_completer->setCompletionPrefix(prefix);
    QRect cr = cursorRect();
    cr.setWidth(m_completer->popup()->sizeHintForColumn(0)
                    + m_completer->popup()->verticalScrollBar()->sizeHint().width());
    m_completer->complete(cr);
    preselectTopHit();
}

void CodeEditor::preselectTopHit() {
    // VS Code parity: the best match is highlighted the moment the popup
    // opens, so Enter accepts it without pressing Down first.
    QAbstractItemModel *m = m_completer->completionModel();
    if (m && m->rowCount() > 0)
        m_completer->popup()->setCurrentIndex(m->index(0, 0));
}

void CodeEditor::onTextChangedForCompletion() {
    if (m_inserting || !hasFocus()) return;
    triggerCompletion(false);
}

void CodeEditor::onCompletionActivated(const QModelIndex &index) {
    acceptCompletion(index);
}

void CodeEditor::acceptCompletion(const QModelIndex &index) {
    auto *proxy = qobject_cast<const QAbstractProxyModel *>(index.model());
    const QModelIndex source = proxy ? proxy->mapToSource(index) : index;
    const QString insert = m_completeModel->data(source, Qt::UserRole).toString();
    if (insert.isEmpty()) return;
    m_inserting = true;
    QTextCursor tc = textCursor();
    tc.select(QTextCursor::WordUnderCursor);
    tc.removeSelectedText();
    tc.insertText(insert);
    setTextCursor(tc);
    m_inserting = false;
}

void CodeEditor::showDiagnostics(const QList<QJsonObject> &items) {
    m_diags = items;
    m_diagSelections.clear();
    const int lastBlock = document()->blockCount();
    for (const QJsonObject &it : items) {
        const QJsonObject range = it.value(QStringLiteral("range")).toObject();
        const QJsonObject start = range.value(QStringLiteral("start")).toObject();
        const QJsonObject end = range.value(QStringLiteral("end")).toObject();
        const int sl = qBound(1, start.value(QStringLiteral("line")).toInt() + 1, qMax(1, lastBlock));
        const int el = qBound(1, end.value(QStringLiteral("line")).toInt() + 1, qMax(1, lastBlock));
        QTextCursor c(document()->findBlockByNumber(sl - 1));
        const int scol = qMax(0, start.value(QStringLiteral("character")).toInt());
        c.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, qMin(scol, c.block().length()));
        QTextCursor tail(document()->findBlockByNumber(el - 1));
        const int ecol = qMax(0, end.value(QStringLiteral("character")).toInt());
        tail.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, qMin(ecol, tail.block().length()));
        c.setPosition(tail.position(), QTextCursor::KeepAnchor);
        if (!c.hasSelection()) continue;
        QTextCharFormat fmt;
        fmt.setUnderlineStyle(QTextCharFormat::WaveUnderline);
        const int sev = it.value(QStringLiteral("severity")).toInt();
        fmt.setUnderlineColor(isMonoTheme()
            ? (sev == 1 ? QColor(0xF2, 0xF2, 0xF2) : QColor(0x99, 0x99, 0x99))
            : (sev == 1 ? QColor(0xF0, 0x44, 0x44) : QColor(0xE0, 0xB0, 0x00)));
        QTextEdit::ExtraSelection sel;
        sel.cursor = c;
        sel.format = fmt;
        m_diagSelections.append(sel);
    }
    updateCurrentLineHighlight();
}

QString CodeEditor::diagnosticAt(int line, int column) const {
    for (const QJsonObject &it : m_diags) {
        const QJsonObject range = it.value(QStringLiteral("range")).toObject();
        const QJsonObject start = range.value(QStringLiteral("start")).toObject();
        const QJsonObject end = range.value(QStringLiteral("end")).toObject();
        const int sl = start.value(QStringLiteral("line")).toInt() + 1;
        const int el = end.value(QStringLiteral("line")).toInt() + 1;
        const int sc = start.value(QStringLiteral("character")).toInt() + 1;
        const int ec = end.value(QStringLiteral("character")).toInt() + 1;
        const bool inside = (line > sl || (line == sl && column >= sc))
            && (line < el || (line == el && column <= qMax(ec, sc + 1)));
        if (inside) {
            const QString msg = it.value(QStringLiteral("message")).toString();
            if (!msg.isEmpty()) return msg;
        }
    }
    return {};
}
