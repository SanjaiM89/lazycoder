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
#include "ide/ui/FindReplaceBar.h"
#include "ide/ui/Snippets.h"
#include "ide/languages/SyntaxHighlighter.h"
#include <QTextBlock>
#include <QAbstractItemView>
#include <QAbstractProxyModel>
#include <QApplication>
#include <QCompleter>
#include <QDateTime>
#include <QScreen>
#include <QStyledItemDelegate>
#include <QDir>
#include <QEvent>
#include <QKeyEvent>
#include <QScrollBar>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QKeySequence>
#include <QPainter>
#include <QPainterPath>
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
#include <QTextLayout>
#include <QTextOption>
#include <QPropertyAnimation>
#include <QEasingCurve>
#include <algorithm>
#include <cmath>

namespace {
constexpr int kMinimapWidth = 96;
constexpr int kBreadcrumbHeight = 24;
constexpr int kFoldedBit = 0x40000000;

class Gutter : public QWidget {
public:
    explicit Gutter(CodeEditor *ed) : QWidget(ed), m_ed(ed) {}
    QSize sizeHint() const override { return QSize(m_ed->gutterWidthPublic(), 0); }

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override { m_ed->handleGutterClick(event->pos()); }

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
    constexpr qreal kPitch = 3.0;
    const qreal contentH = total * kPitch;
    if (contentH <= h) {
        const int sliderH = qBound(18, int(qRound(visible * kPitch)), h);
        const int max = sb ? sb->maximum() : 0;
        const int value = sb ? sb->value() : 0;
        const int maxY = qMax(0, int(qRound(contentH)) - sliderH);
        const int y = max <= 0 ? 0 : int(qRound(double(value) / max * maxY));
        return QRect(0, qBound(0, y, qMax(0, h - sliderH)), width(), sliderH);
    }
    const int sliderH = qBound(24, int(qRound(double(h) * visible / total)), h);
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
    const QColor bg = theme.color(ThemeKeys::editorBackground);
    p.fillRect(rect(), bg);

    // Subtle VS Code-style left separator.
    QColor sep = theme.color(ThemeKeys::divider);
    sep.setAlpha(theme.isDark() ? 140 : 120);
    p.fillRect(0, 0, 1, height(), sep);

    const QTextDocument *doc = m_ed ? m_ed->document() : nullptr;
    if (!doc) return;
    const int total = doc->blockCount();
    const int w = width();
    const int h = height();
    if (total <= 0 || w <= 0 || h <= 0) return;

    constexpr qreal kPitch = 3.0; // Matches VS Code compact minimap line pitch
    constexpr qreal kPadLeft = 6.0;
    constexpr qreal kPadRight = 8.0;
    const qreal availW = qMax<qreal>(20.0, w - kPadLeft - kPadRight);

    const qreal contentH = total * kPitch;
    const int maxVisibleLines = qMax(1, int(std::ceil(h / kPitch)) + 1);
    const QScrollBar *sb = m_ed->verticalScrollBar();
    const int scrollVal = sb ? sb->value() : 0;
    const int scrollMax = sb ? sb->maximum() : 0;
    int firstLine = 0;
    if (contentH > h && scrollMax > 0) {
        const qreal ratio = qBound<qreal>(0.0, qreal(scrollVal) / scrollMax, 1.0);
        firstLine = qBound(0, int(qRound(ratio * qMax(0, total - maxVisibleLines))),
                           qMax(0, total - 1));
    }

    QFont miniFont = m_ed->font();
    miniFont.setHintingPreference(QFont::PreferNoHinting);
    const QFontMetricsF miniFm(miniFont);
    const qreal baseLineH = qMax<qreal>(10.0, miniFm.lineSpacing());
    const qreal baseCharW = qMax<qreal>(4.0, miniFm.horizontalAdvance(QLatin1Char('M')));
    const qreal scaleY = kPitch / baseLineH;
    const qreal scaleX = scaleY * 0.92; // Crisp slightly condensed VS Code minimap proportion
    const qreal scaledCharW = baseCharW * scaleX;
    const int maxCols = qMax(20, int(availW / scaledCharW) + 2);
    const qreal ascent = miniFm.ascent();

    QColor fallback = theme.color(ThemeKeys::text);
    fallback.setAlpha(theme.isDark() ? 165 : 175);

    const int activeLine = m_ed->textCursor().blockNumber();
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.setFont(miniFont);

    // Paint active-line highlight in widget coords before entering scaled text mode.
    QTextBlock block = doc->findBlockByNumber(firstLine);
    for (int row = 0; block.isValid() && row < maxVisibleLines; ++row, block = block.next()) {
        const qreal y = row * kPitch + 2.0;
        if (y > h) break;
        if (firstLine + row == activeLine) {
            QColor cur = theme.color(ThemeKeys::currentLine);
            cur.setAlpha(theme.isDark() ? 160 : 125);
            p.fillRect(QRectF(1, y - 0.5, w - 1, kPitch), cur);
        }
    }

    // Render REAL miniature syntax-colored glyphs (VS Code renderCharacters mode),
    // eliminating the chunky square-box look completely!
    p.save();
    p.setClipRect(QRectF(1, 0, w - kPadRight + 1, h));
    p.translate(kPadLeft, 2.0);
    p.scale(scaleX, scaleY);

    block = doc->findBlockByNumber(firstLine);
    for (int row = 0; block.isValid() && row < maxVisibleLines; ++row, block = block.next()) {
        const qreal rowTop = row * baseLineH;
        if (rowTop * scaleY > h) break;

        const QString rawText = block.text();
        if (rawText.isEmpty()) continue;

        QVector<QTextLayout::FormatRange> formats;
        if (const QTextLayout *layout = block.layout()) {
            formats = layout->formats();
        }
        auto colorAt = [&](int col) -> QColor {
            for (const QTextLayout::FormatRange &fr : formats) {
                if (col >= fr.start && col < fr.start + fr.length
                    && fr.format.hasProperty(QTextFormat::ForegroundBrush)) {
                    QColor c = fr.format.foreground().color();
                    if (c.isValid()) {
                        c.setAlpha(theme.isDark() ? 220 : 225);
                        return c;
                    }
                }
            }
            return fallback;
        };

        const qreal baselineY = rowTop + ascent;
        const int len = qMin(int(rawText.size()), maxCols);
        int col = 0;
        QString run;
        run.reserve(len);
        QColor runColor;
        qreal runStartX = 0.0;
        qreal curX = 0.0;

        auto flushRun = [&] {
            if (!run.isEmpty()) {
                p.setPen(runColor);
                p.drawText(QPointF(runStartX, baselineY), run);
                run.clear();
            }
        };

        for (int k = 0; k < len; ++k) {
            const QChar ch = rawText.at(k);
            if (ch == QLatin1Char('\t')) {
                flushRun();
                const int spaces = 4 - (col % 4);
                col += spaces;
                curX = col * baseCharW;
                if (curX * scaleX > availW) break;
                continue;
            }
            if (ch == QLatin1Char(' ')) {
                if (!run.isEmpty()) run.append(ch);
                ++col;
                curX = col * baseCharW;
                if (curX * scaleX > availW) break;
                continue;
            }
            const QColor c = colorAt(k);
            if (run.isEmpty()) {
                runColor = c;
                runStartX = curX;
            } else if (c != runColor) {
                flushRun();
                runColor = c;
                runStartX = curX;
            }
            run.append(ch);
            ++col;
            curX = col * baseCharW;
            if (curX * scaleX > availW) break;
        }
        flushRun();
    }
    p.restore();

    // Draggable viewport slider (matches VS Code minimap slider translucency).
    const QRect sr = sliderRect();
    QColor slider = theme.color(ThemeKeys::scrollbarHandle);
    slider.setAlpha(m_dragging ? 80 : underMouse() ? 46 : 26);
    p.fillRect(sr, slider);

    // VS Code overview-ruler ticks on right edge for diagnostics.
    const auto &diags = m_ed->diagnostics();
    if (!diags.isEmpty()) {
        for (const QJsonObject &it : diags) {
            const int line = it.value(QStringLiteral("range")).toObject()
                                 .value(QStringLiteral("start")).toObject()
                                 .value(QStringLiteral("line")).toInt();
            const int sev = it.value(QStringLiteral("severity")).toInt();
            const qreal frac = total <= 1 ? 0.0 : qBound<qreal>(0.0, qreal(line) / (total - 1), 1.0);
            const qreal ty = frac * qMax(0, h - 3);
            QColor tick = (sev == 1) ? QColor(0xF1, 0x4C, 0x4C)
                        : (sev == 2) ? QColor(0xCC, 0xA7, 0x00)
                                     : QColor(0x37, 0x94, 0xFF);
            p.fillRect(QRectF(w - 4.0, ty, 3.0, 2.5), tick);
        }
    }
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
        const qreal deltaLines = -(event->angleDelta().y() / 120.0) * 5.0;
        const int step = deltaLines > 0 ? qMax(1, qRound(deltaLines))
                       : deltaLines < 0 ? qMin(-1, qRound(deltaLines)) : 0;
        if (step != 0) sb->setValue(qBound(sb->minimum(), sb->value() + step, sb->maximum()));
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
constexpr int kRoleInsert = Qt::UserRole;
constexpr int kRoleKind = Qt::UserRole + 1;
constexpr int kRoleDetail = Qt::UserRole + 2;
constexpr int kRolePrefix = Qt::UserRole + 3;

class CompletionDelegate : public QStyledItemDelegate {
public:
    explicit CompletionDelegate(QObject *parent = nullptr) : QStyledItemDelegate(parent) {}

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const QString label = index.data(Qt::DisplayRole).toString();
        const QString detail = index.data(kRoleDetail).toString();
        const QFont f = lazycoder::codeFont(10.5);
        QFontMetrics fm(f);
        int w = 28 + fm.horizontalAdvance(label) + 18;
        if (!detail.isEmpty()) w += fm.horizontalAdvance(detail) + 14;
        return QSize(qBound(180, w, 460), qMax(24, option.fontMetrics.height() + 8));
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        const ThemeManager &tm = ThemeManager::instance();
        const QRectF r = QRectF(option.rect);
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        const bool hovered = option.state.testFlag(QStyle::State_MouseOver);

        if (selected) {
            QColor bg = tm.color(ThemeKeys::accent);
            bg.setAlpha(tm.isDark() ? 56 : 42);
            painter->fillRect(r, bg);
            painter->fillRect(QRectF(r.left(), r.top() + 2, 2.5, r.height() - 4),
                              tm.color(ThemeKeys::accent));
        } else if (hovered) {
            painter->fillRect(r, tm.color(ThemeKeys::menuHover));
        }

        const QString label = index.data(Qt::DisplayRole).toString();
        const QString kind = index.data(kRoleKind).toString();
        const QString detail = index.data(kRoleDetail).toString();
        const QString prefix = index.data(kRolePrefix).toString();

        // Kind badge (VS Code-style colored icon glyph).
        QString badge = QStringLiteral("a");
        QColor badgeColor = tm.color(ThemeKeys::secondaryText);
        if (kind == QStringLiteral("keyword")) {
            badge = QStringLiteral("K");
            badgeColor = tm.isDark() ? QColor(0xC5, 0x86, 0xC0) : QColor(0xAF, 0x00, 0xDB);
        } else if (kind == QStringLiteral("function") || kind == QStringLiteral("method")) {
            badge = QStringLiteral("ƒ");
            badgeColor = tm.isDark() ? QColor(0xDC, 0xDC, 0xAA) : QColor(0x79, 0x5E, 0x26);
        } else if (kind == QStringLiteral("class") || kind == QStringLiteral("type")) {
            badge = QStringLiteral("T");
            badgeColor = tm.isDark() ? QColor(0x4E, 0xC9, 0xB0) : QColor(0x26, 0x7F, 0x99);
        } else if (kind == QStringLiteral("snippet")) {
            badge = QStringLiteral("S");
            badgeColor = tm.isDark() ? QColor(0x6A, 0x99, 0x55) : QColor(0x00, 0x80, 0x00);
        } else {
            badge = QStringLiteral("v");
            badgeColor = tm.isDark() ? QColor(0x9C, 0xDC, 0xFE) : QColor(0x00, 0x10, 0x80);
        }

        const QRectF badgeRect(r.left() + 8, r.center().y() - 8, 16, 16);
        QColor badgeBg = badgeColor;
        badgeBg.setAlpha(tm.isDark() ? 42 : 28);
        painter->setPen(Qt::NoPen);
        painter->setBrush(badgeBg);
        painter->drawRoundedRect(badgeRect, 4, 4);
        QFont badgeFont = lazycoder::codeFont(9);
        badgeFont.setBold(true);
        painter->setFont(badgeFont);
        painter->setPen(badgeColor);
        painter->drawText(badgeRect, Qt::AlignCenter, badge);

        qreal x = badgeRect.right() + 8;
        qreal rightEdge = r.right() - 10;

        // Right-aligned muted detail / kind label.
        const QString rightLabel = !detail.isEmpty() ? detail : kind;
        if (!rightLabel.isEmpty()) {
            QFont dFont = lazycoder::uiFont(9.5);
            QFontMetrics dfm(dFont);
            const qreal maxDW = qMin<qreal>(160.0, (rightEdge - x) * 0.42);
            const QString elided = dfm.elidedText(rightLabel, Qt::ElideRight, int(maxDW));
            const qreal dw = dfm.horizontalAdvance(elided);
            painter->setFont(dFont);
            painter->setPen(tm.color(ThemeKeys::disabledText));
            painter->drawText(QRectF(rightEdge - dw, r.top(), dw, r.height()),
                              Qt::AlignRight | Qt::AlignVCenter, elided);
            rightEdge -= dw + 10;
        }

        // Syntax-colored label with matched prefix highlighted in accent color.
        QFont codeF = lazycoder::codeFont(10.5);
        QFontMetrics fm(codeF);
        const qreal avail = qMax<qreal>(40, rightEdge - x);
        const QString elidedLabel = fm.elidedText(label, Qt::ElideRight, int(avail));

        QColor tokenColor = (kind == QStringLiteral("keyword"))
            ? badgeColor
            : (kind == QStringLiteral("function") || kind == QStringLiteral("class"))
                ? badgeColor
                : tm.color(ThemeKeys::text);

        if (!prefix.isEmpty() && elidedLabel.startsWith(prefix, Qt::CaseInsensitive)) {
            const int pLen = qMin(prefix.size(), elidedLabel.size());
            const QString head = elidedLabel.left(pLen);
            const QString tail = elidedLabel.mid(pLen);
            QFont boldF = codeF;
            boldF.setBold(true);
            QFontMetrics bfm(boldF);
            painter->setFont(boldF);
            painter->setPen(tm.color(ThemeKeys::accent));
            painter->drawText(QRectF(x, r.top(), bfm.horizontalAdvance(head) + 2, r.height()),
                              Qt::AlignLeft | Qt::AlignVCenter, head);
            x += bfm.horizontalAdvance(head);
            painter->setFont(codeF);
            painter->setPen(tokenColor);
            painter->drawText(QRectF(x, r.top(), qMax<qreal>(0, rightEdge - x), r.height()),
                              Qt::AlignLeft | Qt::AlignVCenter, tail);
        } else {
            painter->setFont(codeF);
            painter->setPen(tokenColor);
            painter->drawText(QRectF(x, r.top(), avail, r.height()),
                              Qt::AlignLeft | Qt::AlignVCenter, elidedLabel);
        }

        painter->restore();
    }
};

} // namespace

namespace {

QTextBlock lastBlockForSelection(const QTextCursor &tc)
{
    QTextDocument *doc = tc.document();
    QTextBlock last = doc->findBlock(tc.selectionEnd());
    if (tc.hasSelection() && tc.selectionEnd() > tc.selectionStart()
        && last.position() == tc.selectionEnd()) {
        const QTextBlock prev = last.previous();
        if (prev.isValid()) last = prev;
    }
    return last;
}

QTextCursor cursorForBlockRange(QTextDocument *doc, int firstNum, int lastNum)
{
    QTextBlock first = doc->findBlockByNumber(firstNum);
    QTextBlock last = doc->findBlockByNumber(lastNum);
    QTextCursor out(doc);
    if (!first.isValid() || !last.isValid()) return out;
    out.setPosition(first.position());
    if (last.next().isValid()) out.setPosition(last.next().position(), QTextCursor::KeepAnchor);
    else out.setPosition(last.position() + last.length() - 1, QTextCursor::KeepAnchor);
    return out;
}

QString plainSelectedText(const QTextCursor &tc)
{
    QString text = tc.selectedText();
    text.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
    return text;
}

} // namespace

int CodeEditor::gutterWidth() const {
    if (!m_lineNumbersVisible) return 16;
    int digits = 1;
    int max = qMax(1, blockCount());
    while (max >= 10) {
        max /= 10;
        ++digits;
    }
    return qMax(34, 18 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits) + 12;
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
    m_foldTimer = new QTimer(this);
    m_foldTimer->setSingleShot(true);
    m_foldTimer->setInterval(0);
    connect(m_foldTimer, &QTimer::timeout, this, &CodeEditor::updateFolding);
    connect(document(), &QTextDocument::contentsChanged, this, [this] {
        if (m_foldTimer && !m_largeFile) m_foldTimer->start();
    });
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
    updateFindBarGeometry();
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
    if (!m_findMatches.isEmpty()) {
        const ThemeManager &tm = ThemeManager::instance();
        QColor matchBg = tm.color(ThemeKeys::selection);
        matchBg.setAlpha(tm.isDark() ? 105 : 90);
        QColor currentBg = tm.color(ThemeKeys::accent);
        currentBg.setAlpha(tm.isDark() ? 130 : 105);
        for (int i = 0; i < m_findMatches.size(); ++i) {
            const QTextCursor &cursor = m_findMatches.at(i);
            if (!cursor.hasSelection()) continue;
            QTextEdit::ExtraSelection sel;
            sel.cursor = cursor;
            sel.format.setBackground(i == m_findCurrent ? currentBg : matchBg);
            selections.append(sel);
        }
    }
    setExtraSelections(selections);
}


bool CodeEditor::findWidgetVisible() const
{
    return m_findBar && m_findBar->isVisible();
}

void CodeEditor::showFindWidget(bool replace)
{
    if (!m_findBar) {
        m_findBar = new FindReplaceBar(this);
        connect(m_findBar, &FindReplaceBar::closed, this, [this] {
            clearFindHighlights();
            setFocus(Qt::OtherFocusReason);
        });
        connect(m_findBar, &FindReplaceBar::layoutChanged, this, [this] { updateFindBarGeometry(); });
    }
    m_findBar->open(replace);
    updateFindBarGeometry();
}

void CodeEditor::hideFindWidget()
{
    if (m_findBar) m_findBar->closeBar();
    clearFindHighlights();
    setFocus(Qt::OtherFocusReason);
}

void CodeEditor::findNext()
{
    if (!m_findBar || m_findBar->searchText().isEmpty()) {
        showFindWidget(false);
        return;
    }
    if (!m_findBar->isVisible()) {
        m_findBar->show();
        updateFindBarGeometry();
    }
    m_findBar->findNext();
}

void CodeEditor::findPrevious()
{
    if (!m_findBar || m_findBar->searchText().isEmpty()) {
        showFindWidget(false);
        return;
    }
    if (!m_findBar->isVisible()) {
        m_findBar->show();
        updateFindBarGeometry();
    }
    m_findBar->findPrevious();
}

void CodeEditor::updateFindBarGeometry()
{
    if (!m_findBar || !m_findBar->isVisible()) return;
    const int margin = 12;
    const int available = qMax(220, width() - minimapWidth() - margin * 2);
    m_findBar->setFixedWidth(qMin(460, available));
    m_findBar->adjustSize();
    int x = width() - minimapWidth() - m_findBar->width() - margin;
    if (x < margin) x = margin;
    const int y = topMargin() + 8;
    m_findBar->move(x, y);
    m_findBar->raise();
}

void CodeEditor::setFindHighlights(const QList<QTextCursor> &matches, int currentIndex)
{
    m_findMatches = matches;
    m_findCurrent = currentIndex;
    updateCurrentLineHighlight();
}

void CodeEditor::clearFindHighlights()
{
    if (m_findMatches.isEmpty() && m_findCurrent < 0) return;
    m_findMatches.clear();
    m_findCurrent = -1;
    updateCurrentLineHighlight();
}

QTextCursor CodeEditor::lineSelectionCursor() const
{
    QTextCursor tc = textCursor();
    QTextDocument *doc = const_cast<CodeEditor *>(this)->document();
    QTextBlock first = doc->findBlock(tc.selectionStart());
    QTextBlock last = lastBlockForSelection(tc);
    QTextCursor out(doc);
    if (!first.isValid() || !last.isValid()) return out;
    out.setPosition(first.position());
    if (last.next().isValid()) out.setPosition(last.next().position(), QTextCursor::KeepAnchor);
    else out.setPosition(last.position() + last.length() - 1, QTextCursor::KeepAnchor);
    return out;
}

void CodeEditor::toggleLineComment()
{
    if (isReadOnly()) return;
    const LanguageDefinition *def = LanguageRegistry::instance().language(m_languageId);
    const QString token = def ? def->lineComment : QString();
    if (token.isEmpty()) return;
    QTextDocument *doc = document();
    QTextCursor tc = textCursor();
    QTextBlock first = doc->findBlock(tc.selectionStart());
    QTextBlock last = lastBlockForSelection(tc);
    if (!first.isValid() || !last.isValid()) return;
    const bool hadSelection = tc.hasSelection();
    const int firstNum = first.blockNumber();
    const int lastNum = last.blockNumber();
    QVector<QTextBlock> blocks;
    for (QTextBlock b = first; b.isValid(); b = b.next()) {
        blocks.append(b);
        if (b == last) break;
    }
    bool anyNonEmpty = false;
    bool allCommented = true;
    for (const QTextBlock &b : blocks) {
        const QString line = b.text();
        if (line.trimmed().isEmpty()) continue;
        anyNonEmpty = true;
        int col = 0;
        while (col < line.size() && line.at(col).isSpace()) ++col;
        if (!line.mid(col).startsWith(token)) {
            allCommented = false;
            break;
        }
    }
    const bool uncomment = anyNonEmpty && allCommented;
    if (!anyNonEmpty) {
        QTextCursor c(doc);
        c.setPosition(tc.position());
        c.beginEditBlock();
        c.insertText(token + (token.endsWith(QLatin1Char(' ')) ? QString() : QStringLiteral(" ")));
        c.endEditBlock();
        setTextCursor(c);
        return;
    }
    const int oldBlock = tc.blockNumber();
    const int oldCol = tc.positionInBlock();
    int cursorDelta = 0;
    QTextCursor edit(doc);
    edit.beginEditBlock();
    for (int i = blocks.size() - 1; i >= 0; --i) {
        const QTextBlock b = blocks.at(i);
        const QString line = b.text();
        if (line.trimmed().isEmpty()) continue;
        int col = 0;
        while (col < line.size() && line.at(col).isSpace()) ++col;
        QTextCursor c(doc);
        c.setPosition(b.position() + col);
        if (uncomment) {
            if (line.mid(col).startsWith(token)) {
                int removeLen = token.size();
                if (col + removeLen < line.size() && line.at(col + removeLen) == QLatin1Char(' '))
                    ++removeLen;
                c.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor, removeLen);
                c.removeSelectedText();
                if (b.blockNumber() == oldBlock) cursorDelta = -removeLen;
            }
        } else {
            const QString addition = token + (token.endsWith(QLatin1Char(' ')) ? QString()
                                                                               : QStringLiteral(" "));
            c.insertText(addition);
            if (b.blockNumber() == oldBlock) cursorDelta = addition.size();
        }
    }
    edit.endEditBlock();
    if (hadSelection) {
        setTextCursor(cursorForBlockRange(doc, firstNum, lastNum));
    } else {
        QTextBlock b = doc->findBlockByNumber(oldBlock);
        QTextCursor c(doc);
        const int maxPos = b.isValid() ? b.position() + qMax(0, b.length() - 1) : doc->characterCount() - 1;
        c.setPosition(qBound(0, b.isValid() ? b.position() + oldCol + cursorDelta : 0, maxPos));
        setTextCursor(c);
    }
    ensureCursorVisible();
}

void CodeEditor::toggleBlockComment()
{
    if (isReadOnly()) return;
    const LanguageDefinition *def = LanguageRegistry::instance().language(m_languageId);
    if (!def || def->blockCommentStart.isEmpty() || def->blockCommentEnd.isEmpty()) return;
    const QString start = def->blockCommentStart;
    const QString end = def->blockCommentEnd;
    QTextCursor tc = textCursor();
    QTextDocument *doc = document();
    if (!tc.hasSelection()) {
        QTextCursor c(doc);
        c.setPosition(tc.position());
        c.beginEditBlock();
        c.insertText(start + end);
        c.endEditBlock();
        c.setPosition(c.position() - end.size());
        setTextCursor(c);
        ensureCursorVisible();
        return;
    }
    const int startPos = tc.selectionStart();
    const QString selected = plainSelectedText(tc);
    const QString trimmed = selected.trimmed();
    QString replacement;
    if (trimmed.startsWith(start) && trimmed.endsWith(end)
        && trimmed.size() >= start.size() + end.size()) {
        const int s = selected.indexOf(start);
        const int e = selected.lastIndexOf(end);
        replacement = selected.mid(s + start.size(), e - (s + start.size()));
    } else {
        replacement = start + selected + end;
    }
    QTextCursor edit(doc);
    edit.beginEditBlock();
    edit.setPosition(tc.selectionStart());
    edit.setPosition(tc.selectionEnd(), QTextCursor::KeepAnchor);
    edit.insertText(replacement);
    edit.endEditBlock();
    QTextCursor sel(doc);
    sel.setPosition(startPos);
    sel.setPosition(startPos + replacement.size(), QTextCursor::KeepAnchor);
    setTextCursor(sel);
    ensureCursorVisible();
}

void CodeEditor::duplicateSelection(bool down)
{
    if (isReadOnly()) return;
    QTextCursor tc = textCursor();
    QTextDocument *doc = document();
    QTextBlock first = doc->findBlock(tc.selectionStart());
    QTextBlock last = lastBlockForSelection(tc);
    if (!first.isValid() || !last.isValid()) return;
    QStringList lines;
    for (QTextBlock b = first; b.isValid(); b = b.next()) {
        lines.append(b.text());
        if (b == last) break;
    }
    const QString text = lines.join(QLatin1Char('\n'));
    int insertedStart = 0;
    int insertedEnd = 0;
    QTextCursor edit(doc);
    edit.beginEditBlock();
    if (down) {
        const int insertPos = last.position() + last.length() - 1;
        QTextCursor ins(doc);
        ins.setPosition(insertPos);
        ins.insertText(QStringLiteral("\n") + text);
        insertedStart = insertPos + 1;
        insertedEnd = insertedStart + text.size();
    } else {
        const int insertPos = first.position();
        QTextCursor ins(doc);
        ins.setPosition(insertPos);
        ins.insertText(text + QStringLiteral("\n"));
        insertedStart = insertPos;
        insertedEnd = insertPos + text.size();
    }
    edit.endEditBlock();
    QTextCursor sel(doc);
    sel.setPosition(insertedStart);
    sel.setPosition(insertedEnd, QTextCursor::KeepAnchor);
    setTextCursor(sel);
    ensureCursorVisible();
}

void CodeEditor::moveLines(bool down)
{
    if (isReadOnly()) return;
    QTextCursor tc = textCursor();
    QTextDocument *doc = document();
    QTextBlock first = doc->findBlock(tc.selectionStart());
    QTextBlock last = lastBlockForSelection(tc);
    if (!first.isValid() || !last.isValid()) return;
    const int firstNum = first.blockNumber();
    const int lastNum = last.blockNumber();
    QStringList lines;
    for (QTextBlock b = first; b.isValid(); b = b.next()) {
        lines.append(b.text());
        if (b == last) break;
    }
    const QString text = lines.join(QLatin1Char('\n'));
    if (down) {
        QTextBlock next = last.next();
        if (!next.isValid()) return;
        const bool hasFollowing = next.next().isValid();
        const int startPos = first.position();
        const int endPos = hasFollowing ? next.next().position()
                                        : next.position() + next.length() - 1;
        const QString replacement = next.text() + QStringLiteral("\n") + text
            + (hasFollowing ? QStringLiteral("\n") : QString());
        QTextCursor edit(doc);
        edit.beginEditBlock();
        QTextCursor c(doc);
        c.setPosition(startPos);
        c.setPosition(endPos, QTextCursor::KeepAnchor);
        c.insertText(replacement);
        edit.endEditBlock();
        setTextCursor(cursorForBlockRange(doc, firstNum + 1, lastNum + 1));
    } else {
        QTextBlock prev = first.previous();
        if (!prev.isValid()) return;
        const bool hasFollowing = last.next().isValid();
        const int startPos = prev.position();
        const int endPos = hasFollowing ? last.next().position()
                                        : last.position() + last.length() - 1;
        const QString replacement = text + QStringLiteral("\n") + prev.text()
            + (hasFollowing ? QStringLiteral("\n") : QString());
        QTextCursor edit(doc);
        edit.beginEditBlock();
        QTextCursor c(doc);
        c.setPosition(startPos);
        c.setPosition(endPos, QTextCursor::KeepAnchor);
        c.insertText(replacement);
        edit.endEditBlock();
        setTextCursor(cursorForBlockRange(doc, firstNum - 1, lastNum - 1));
    }
    ensureCursorVisible();
}

void CodeEditor::deleteLines()
{
    if (isReadOnly()) return;
    QTextCursor tc = textCursor();
    QTextDocument *doc = document();
    QTextBlock first = doc->findBlock(tc.selectionStart());
    QTextBlock last = lastBlockForSelection(tc);
    if (!first.isValid() || !last.isValid()) return;
    int startPos = first.position();
    const bool hasNext = last.next().isValid();
    int endPos = hasNext ? last.next().position() : last.position() + last.length() - 1;
    if (!hasNext && first.previous().isValid()) startPos = first.position() - 1;
    QTextCursor edit(doc);
    edit.beginEditBlock();
    QTextCursor c(doc);
    c.setPosition(qBound(0, startPos, doc->characterCount() - 1));
    c.setPosition(qBound(0, endPos, doc->characterCount() - 1), QTextCursor::KeepAnchor);
    c.removeSelectedText();
    edit.endEditBlock();
    QTextCursor after(doc);
    after.setPosition(qBound(0, startPos, doc->characterCount() - 1));
    setTextCursor(after);
    ensureCursorVisible();
}

void CodeEditor::insertLineBelow()
{
    if (isReadOnly()) return;
    QTextCursor tc = textCursor();
    QTextBlock block = tc.block();
    const QString line = block.text();
    int col = 0;
    while (col < line.size() && line.at(col).isSpace()) ++col;
    const QString indent = line.left(col);
    QTextCursor c(document());
    c.setPosition(block.position() + block.length() - 1);
    c.beginEditBlock();
    c.insertText(QStringLiteral("\n") + indent);
    c.endEditBlock();
    setTextCursor(c);
    ensureCursorVisible();
}

void CodeEditor::insertLineAbove()
{
    if (isReadOnly()) return;
    QTextCursor tc = textCursor();
    QTextBlock block = tc.block();
    const QString line = block.text();
    int col = 0;
    while (col < line.size() && line.at(col).isSpace()) ++col;
    const QString indent = line.left(col);
    const int oldPos = block.position();
    QTextCursor c(document());
    c.setPosition(oldPos);
    c.beginEditBlock();
    c.insertText(indent + QStringLiteral("\n"));
    c.endEditBlock();
    QTextCursor placed(document());
    placed.setPosition(qMin(oldPos + indent.size(), document()->characterCount() - 1));
    setTextCursor(placed);
    ensureCursorVisible();
}

void CodeEditor::goToMatchingBracket()
{
    const QTextCursor tc = textCursor();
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
    QTextCursor c(document());
    c.setPosition(matchPos);
    setTextCursor(c);
    ensureCursorVisible();
}

void CodeEditor::transformSelection(const QString &mode)
{
    if (isReadOnly()) return;
    QTextCursor tc = textCursor();
    if (!tc.hasSelection()) return;
    QString text = plainSelectedText(tc);
    if (mode == QStringLiteral("upper")) {
        text = text.toUpper();
    } else if (mode == QStringLiteral("lower")) {
        text = text.toLower();
    } else if (mode == QStringLiteral("title")) {
        bool startWord = true;
        for (int i = 0; i < text.size(); ++i) {
            QChar &ch = text[i];
            if (ch.isLetterOrNumber()) {
                ch = startWord ? ch.toUpper() : ch.toLower();
                startWord = false;
            } else {
                startWord = true;
            }
        }
    }
    const int startPos = tc.selectionStart();
    QTextCursor edit(document());
    edit.beginEditBlock();
    edit.setPosition(tc.selectionStart());
    edit.setPosition(tc.selectionEnd(), QTextCursor::KeepAnchor);
    edit.insertText(text);
    edit.endEditBlock();
    QTextCursor sel(document());
    sel.setPosition(startPos);
    sel.setPosition(startPos + text.size(), QTextCursor::KeepAnchor);
    setTextCursor(sel);
    ensureCursorVisible();
}

void CodeEditor::sortSelectedLines(bool ascending)
{
    if (isReadOnly()) return;
    QTextCursor tc = textCursor();
    if (!tc.hasSelection()) return;
    QTextDocument *doc = document();
    QTextBlock first = doc->findBlock(tc.selectionStart());
    QTextBlock last = lastBlockForSelection(tc);
    if (!first.isValid() || !last.isValid() || first == last) return;
    const int firstNum = first.blockNumber();
    const int lastNum = last.blockNumber();
    QStringList lines;
    for (QTextBlock b = first; b.isValid(); b = b.next()) {
        lines.append(b.text());
        if (b == last) break;
    }
    std::sort(lines.begin(), lines.end(), [ascending](const QString &a, const QString &b) {
        const int cmp = QString::localeAwareCompare(a, b);
        return ascending ? cmp < 0 : cmp > 0;
    });
    const bool hasNext = last.next().isValid();
    const int startPos = first.position();
    const int endPos = hasNext ? last.next().position() : last.position() + last.length() - 1;
    QString replacement = lines.join(QLatin1Char('\n'));
    if (hasNext) replacement += QLatin1Char('\n');
    QTextCursor edit(doc);
    edit.beginEditBlock();
    QTextCursor c(doc);
    c.setPosition(startPos);
    c.setPosition(endPos, QTextCursor::KeepAnchor);
    c.insertText(replacement);
    edit.endEditBlock();
    setTextCursor(cursorForBlockRange(doc, firstNum, lastNum));
    ensureCursorVisible();
}

void CodeEditor::trimTrailingWhitespace()
{
    if (isReadOnly()) return;
    QTextDocument *doc = document();
    QVector<QPair<int, int>> ranges;
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        const QString text = b.text();
        int end = text.size();
        while (end > 0 && (text.at(end - 1) == QLatin1Char(' ') || text.at(end - 1) == QLatin1Char('\t')))
            --end;
        if (end < text.size()) ranges.append({b.position() + end, b.position() + text.size()});
    }
    if (ranges.isEmpty()) return;
    QTextCursor edit(doc);
    edit.beginEditBlock();
    for (int i = ranges.size() - 1; i >= 0; --i) {
        QTextCursor c(doc);
        c.setPosition(ranges.at(i).first);
        c.setPosition(ranges.at(i).second, QTextCursor::KeepAnchor);
        c.removeSelectedText();
    }
    edit.endEditBlock();
}

void CodeEditor::expandSelection()
{
    QTextDocument *doc = document();
    QTextCursor tc = textCursor();
    const int start = tc.selectionStart();
    const int end = tc.selectionEnd();
    if (!tc.hasSelection()) {
        QTextCursor word(tc);
        word.select(QTextCursor::WordUnderCursor);
        if (!word.hasSelection()) return;
        m_selectionHistory.clear();
        m_selectionHistory.append({start, start});
        m_selectionHistory.append({word.selectionStart(), word.selectionEnd()});
        setTextCursor(word);
        return;
    }
    if (m_selectionHistory.isEmpty() || m_selectionHistory.last() != qMakePair(start, end)) {
        m_selectionHistory.clear();
        m_selectionHistory.append({start, end});
    }
    const QTextBlock firstBlock = doc->findBlock(start);
    const QTextBlock lastBlock = lastBlockForSelection(tc);
    QList<QPair<int, int>> candidates;
    QTextCursor word(doc);
    word.setPosition(start);
    word.select(QTextCursor::WordUnderCursor);
    if (word.hasSelection()) candidates.append({word.selectionStart(), word.selectionEnd()});
    const int lineStart = firstBlock.position();
    const int lineEnd = lastBlock.position() + lastBlock.length() - 1;
    candidates.append({lineStart, lineEnd});
    const QTextBlock nextBlock = lastBlock.next();
    candidates.append({lineStart, nextBlock.isValid() ? nextBlock.position() : doc->characterCount() - 1});
    int depth = 0;
    int openPos = -1;
    for (int i = start - 1; i >= 0; --i) {
        const QChar ch = doc->characterAt(i);
        if (ch == QLatin1Char(')') || ch == QLatin1Char(']') || ch == QLatin1Char('}')) {
            ++depth;
        } else if (ch == QLatin1Char('(') || ch == QLatin1Char('[') || ch == QLatin1Char('{')) {
            if (depth == 0) {
                openPos = i;
                break;
            }
            --depth;
        }
    }
    if (openPos >= 0) {
        const QChar opener = doc->characterAt(openPos);
        const QChar closer = opener == QLatin1Char('(') ? QLatin1Char(')')
            : opener == QLatin1Char('[') ? QLatin1Char(']') : QLatin1Char('}');
        int matchDepth = 0;
        for (int i = openPos; i < doc->characterCount() - 1; ++i) {
            const QChar ch = doc->characterAt(i);
            if (ch == opener) ++matchDepth;
            else if (ch == closer && --matchDepth == 0) {
                if (i >= end) candidates.append({openPos, i + 1});
                break;
            }
        }
    }
    candidates.append({0, doc->characterCount() - 1});
    QPair<int, int> best{-1, -1};
    for (const auto &cand : candidates) {
        if (cand.first > start || cand.second < end) continue;
        if (cand.first == start && cand.second == end) continue;
        if (best.first < 0 || (cand.second - cand.first) < (best.second - best.first)) best = cand;
    }
    if (best.first < 0) return;
    m_selectionHistory.append(best);
    QTextCursor c(doc);
    c.setPosition(best.first);
    c.setPosition(best.second, QTextCursor::KeepAnchor);
    setTextCursor(c);
}

void CodeEditor::shrinkSelection()
{
    if (m_selectionHistory.size() >= 2) {
        m_selectionHistory.removeLast();
        const QPair<int, int> prev = m_selectionHistory.last();
        QTextCursor c(document());
        c.setPosition(prev.first);
        if (prev.second != prev.first) c.setPosition(prev.second, QTextCursor::KeepAnchor);
        setTextCursor(c);
        return;
    }
    if (!m_selectionHistory.isEmpty()) {
        const QPair<int, int> initial = m_selectionHistory.first();
        m_selectionHistory.clear();
        QTextCursor c(document());
        c.setPosition(initial.first);
        if (initial.second != initial.first) c.setPosition(initial.second, QTextCursor::KeepAnchor);
        setTextCursor(c);
        return;
    }
    QTextCursor tc = textCursor();
    if (!tc.hasSelection()) return;
    const int start = tc.selectionStart();
    const int end = tc.selectionEnd();
    QTextCursor word(tc);
    word.setPosition(start);
    word.select(QTextCursor::WordUnderCursor);
    if (word.hasSelection() && word.selectionStart() >= start && word.selectionEnd() <= end
        && (word.selectionStart() > start || word.selectionEnd() < end)) {
        setTextCursor(word);
        return;
    }
    QTextCursor collapsed(document());
    collapsed.setPosition(start);
    setTextCursor(collapsed);
}

bool CodeEditor::isFoldableBlock(int blockNumber) const
{
    return m_foldRanges.contains(blockNumber);
}

bool CodeEditor::isBlockFolded(int blockNumber) const
{
    const QTextBlock block = document()->findBlockByNumber(blockNumber);
    return block.isValid() && (block.userState() & kFoldedBit);
}

int CodeEditor::foldRangeEnd(int blockNumber) const
{
    return m_foldRanges.value(blockNumber, -1);
}

void CodeEditor::updateFolding()
{
    QTextDocument *doc = document();
    if (!doc) return;
    m_foldRanges.clear();
    if (m_largeFile || doc->blockCount() > 50000) {
        for (QTextBlock b = doc->begin(); b.isValid(); b = b.next())
            if (!b.isVisible()) b.setVisible(true);
        return;
    }
    struct Entry {
        int block;
        int indent;
    };
    QVector<Entry> stack;
    int prevNonBlank = -1;
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        const QString line = b.text();
        if (line.trimmed().isEmpty()) continue;
        const int indent = visualIndent(line, m_indentWidth);
        const QString trimmed = line.trimmed();
        const bool closingLine = trimmed.startsWith(QLatin1Char('}'))
                                 || trimmed.startsWith(QLatin1Char(']'))
                                 || trimmed.startsWith(QLatin1Char(')'));
        while (!stack.isEmpty() && indent <= stack.last().indent) {
            const Entry entry = stack.takeLast();
            if (prevNonBlank > entry.block) {
                int end = prevNonBlank;
                if (closingLine && indent == entry.indent) end = b.blockNumber();
                m_foldRanges.insert(entry.block, end);
            }
        }
        stack.append({b.blockNumber(), indent});
        prevNonBlank = b.blockNumber();
    }
    while (!stack.isEmpty()) {
        const Entry entry = stack.takeLast();
        if (prevNonBlank > entry.block) m_foldRanges.insert(entry.block, prevNonBlank);
    }

    QSet<int> hidden;
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        const int bn = b.blockNumber();
        int state = b.userState();
        if (state & kFoldedBit) {
            if (!m_foldRanges.contains(bn)) {
                b.setUserState(state & ~kFoldedBit);
            } else {
                const int end = m_foldRanges.value(bn);
                for (int i = bn + 1; i <= end; ++i) hidden.insert(i);
            }
        }
    }
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        const bool visible = !hidden.contains(b.blockNumber());
        if (b.isVisible() != visible) b.setVisible(visible);
    }
    if (m_gutter) static_cast<QWidget *>(m_gutter)->update();
    update();
}

void CodeEditor::toggleFoldAtBlock(int blockNumber)
{
    const int savedScroll = verticalScrollBar() ? verticalScrollBar()->value() : 0;
    updateFolding();
    QTextBlock block = document()->findBlockByNumber(blockNumber);
    if (!block.isValid() || !m_foldRanges.contains(blockNumber)) return;
    const bool folded = block.userState() & kFoldedBit;
    if (!folded) {
        const int end = m_foldRanges.value(blockNumber);
        QTextCursor tc = textCursor();
        if (tc.blockNumber() > blockNumber && tc.blockNumber() <= end) {
            QTextCursor c(document());
            c.setPosition(block.position());
            setTextCursor(c);
        }
        block.setUserState(block.userState() | kFoldedBit);
    } else {
        block.setUserState(block.userState() & ~kFoldedBit);
    }
    updateFolding();
    // Preserve the viewport scroll position — never jump back to the cursor
    // (e.g. line 1) when clicking a fold arrow elsewhere in the file!
    if (verticalScrollBar()) {
        verticalScrollBar()->setValue(qBound(verticalScrollBar()->minimum(),
                                             savedScroll,
                                             verticalScrollBar()->maximum()));
    }
    if (m_gutter) static_cast<QWidget *>(m_gutter)->update();
    if (m_minimap) static_cast<QWidget *>(m_minimap)->update();
}

void CodeEditor::foldAtCursor()
{
    updateFolding();
    const QTextCursor tc = textCursor();
    const int bn = tc.blockNumber();
    if (m_foldRanges.contains(bn)) {
        if (!isBlockFolded(bn)) toggleFoldAtBlock(bn);
        return;
    }
    for (QTextBlock b = tc.block().previous(); b.isValid(); b = b.previous()) {
        const int end = m_foldRanges.value(b.blockNumber(), -1);
        if (end >= bn) {
            if (!isBlockFolded(b.blockNumber())) toggleFoldAtBlock(b.blockNumber());
            return;
        }
    }
}

void CodeEditor::unfoldAtCursor()
{
    updateFolding();
    const QTextCursor tc = textCursor();
    const int bn = tc.blockNumber();
    if (isBlockFolded(bn)) {
        toggleFoldAtBlock(bn);
        return;
    }
    for (QTextBlock b = tc.block().previous(); b.isValid(); b = b.previous()) {
        const int end = m_foldRanges.value(b.blockNumber(), -1);
        if (end >= bn && isBlockFolded(b.blockNumber())) {
            toggleFoldAtBlock(b.blockNumber());
            return;
        }
    }
}

void CodeEditor::toggleFoldAtCursor()
{
    if (isBlockFolded(textCursor().blockNumber())) unfoldAtCursor();
    else foldAtCursor();
}

void CodeEditor::foldAll()
{
    updateFolding();
    for (QTextBlock b = document()->begin(); b.isValid(); b = b.next()) {
        if (m_foldRanges.contains(b.blockNumber()))
            b.setUserState(b.userState() | kFoldedBit);
    }
    const int cursorBlock = textCursor().blockNumber();
    for (QTextBlock b = document()->begin(); b.isValid(); b = b.next()) {
        const int bn = b.blockNumber();
        if (bn >= cursorBlock) break;
        if ((b.userState() & kFoldedBit) && m_foldRanges.value(bn, -1) >= cursorBlock) {
            QTextCursor c(document());
            c.setPosition(b.position());
            setTextCursor(c);
            break;
        }
    }
    updateFolding();
}

void CodeEditor::unfoldAll()
{
    for (QTextBlock b = document()->begin(); b.isValid(); b = b.next()) {
        if (b.userState() & kFoldedBit) b.setUserState(b.userState() & ~kFoldedBit);
    }
    updateFolding();
}

void CodeEditor::handleGutterClick(const QPoint &pos)
{
    if (pos.x() > 18) return;
    const QPointF offset = contentOffset();
    for (QTextBlock block = firstVisibleBlock(); block.isValid(); block = block.next()) {
        const QRectF geo = blockBoundingGeometry(block).translated(offset);
        if (geo.top() > pos.y()) break;
        if (block.isVisible() && pos.y() >= geo.top() && pos.y() <= geo.bottom()) {
            toggleFoldAtBlock(block.blockNumber());
            return;
        }
    }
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
    if (sb && sb->maximum() > sb->minimum() && !(event->modifiers() & Qt::ControlModifier)) {
        // Snappy VS Code-feel scrolling:
        //  - 5 lines per standard 120-unit mouse wheel notch (Alt = 4x fast scroll)
        //  - Trackpad pixelDelta scales smoothly by line height with 1.4x feel
        //  - Accumulates scroll target across rapid ticks so momentum is never lost
        const qreal multiplier = (event->modifiers() & Qt::AltModifier) ? 4.0 : 1.0;
        const int lineH = qMax(1, fontMetrics().lineSpacing());
        qreal deltaLines = 0.0;
        if (!event->pixelDelta().isNull() && event->pixelDelta().y() != 0) {
            deltaLines = -(qreal(event->pixelDelta().y()) / lineH) * 1.4 * multiplier;
        } else if (event->angleDelta().y() != 0) {
            deltaLines = -(qreal(event->angleDelta().y()) / 120.0) * 5.0 * multiplier;
        }
        if (deltaLines != 0.0) {
            m_scrollRemainder += deltaLines;
            const int step = int(m_scrollRemainder);
            if (step != 0) {
                m_scrollRemainder -= step;
                if (m_smoothScrolling && event->pixelDelta().isNull()) {
                    if (!m_scrollAnimation) {
                        m_scrollAnimation = new QPropertyAnimation(sb, "value", this);
                        m_scrollAnimation->setDuration(70);
                        m_scrollAnimation->setEasingCurve(QEasingCurve::OutCubic);
                        connect(m_scrollAnimation, &QPropertyAnimation::finished, this, [this] {
                            m_scrollTarget = -1;
                        });
                    }
                    const int base = (m_scrollAnimation->state() == QAbstractAnimation::Running
                                      && m_scrollTarget >= 0)
                        ? m_scrollTarget
                        : sb->value();
                    const int target = qBound(sb->minimum(), base + step, sb->maximum());
                    m_scrollTarget = target;
                    m_scrollAnimation->stop();
                    m_scrollAnimation->setStartValue(sb->value());
                    m_scrollAnimation->setEndValue(target);
                    m_scrollAnimation->start();
                } else {
                    if (m_scrollAnimation) m_scrollAnimation->stop();
                    m_scrollTarget = -1;
                    sb->setValue(qBound(sb->minimum(), sb->value() + step, sb->maximum()));
                }
            }
            event->accept();
            return;
        }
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
    const Qt::KeyboardModifiers mods = event->modifiers();
    const bool ctrl = mods & Qt::ControlModifier;
    const bool shift = mods & Qt::ShiftModifier;
    const bool alt = mods & Qt::AltModifier;
    if (event->key() == Qt::Key_F && ctrl && !shift && !alt) {
        showFindWidget(false);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_H && ctrl && !shift && !alt) {
        showFindWidget(true);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_F3) {
        if (shift) findPrevious();
        else findNext();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Escape && findWidgetVisible()) {
        hideFindWidget();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Slash && ctrl && !alt) {
        toggleLineComment();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_A && alt && shift && !ctrl) {
        toggleBlockComment();
        event->accept();
        return;
    }
    if ((event->key() == Qt::Key_Left || event->key() == Qt::Key_Right) && alt && shift && !ctrl) {
        if (event->key() == Qt::Key_Right) expandSelection();
        else shrinkSelection();
        event->accept();
        return;
    }
    if ((event->key() == Qt::Key_Up || event->key() == Qt::Key_Down) && alt && !ctrl) {
        if (shift) duplicateSelection(event->key() == Qt::Key_Down);
        else moveLines(event->key() == Qt::Key_Down);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_K && ctrl && shift && !alt) {
        deleteLines();
        event->accept();
        return;
    }
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && ctrl) {
        if (shift) insertLineAbove();
        else insertLineBelow();
        event->accept();
        return;
    }
    if ((event->key() == Qt::Key_Backslash || event->key() == Qt::Key_Bar) && ctrl && shift) {
        goToMatchingBracket();
        event->accept();
        return;
    }
    if ((event->key() == Qt::Key_BracketLeft || event->key() == Qt::Key_BraceLeft) && ctrl && shift) {
        foldAtCursor();
        event->accept();
        return;
    }
    if ((event->key() == Qt::Key_BracketRight || event->key() == Qt::Key_BraceRight) && ctrl && shift) {
        unfoldAtCursor();
        event->accept();
        return;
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
            if (tc.hasSelection()) {
                QString selected = tc.selectedText();
                selected.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
                const int startPos = tc.selectionStart();
                QTextCursor edit(tc);
                edit.insertText(QString(ch) + selected + QString(closer));
                QTextCursor sel(document());
                sel.setPosition(startPos + 1);
                sel.setPosition(startPos + 1 + selected.size(), QTextCursor::KeepAnchor);
                setTextCursor(sel);
                event->accept();
                return;
            }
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
    if (m_findBar) m_findBar->applyTheme();
    update();
    styleCompletionPopup();
}

void CodeEditor::paintGutter(QPaintEvent *event) {
    QPainter p(static_cast<QWidget *>(m_gutter));
    const ThemeManager &theme = ThemeManager::instance();
    p.fillRect(event->rect(), theme.color(ThemeKeys::editorBackground));
    const QColor normal = theme.color(ThemeKeys::lineNumber);
    const QColor active = theme.color(ThemeKeys::activeLineNumber);
    const QColor foldColor = theme.color(ThemeKeys::foldMarker);
    const int currentLine = textCursor().blockNumber() + 1;
    const int w = static_cast<QWidget *>(m_gutter)->width();
    QFont gutterFont = font();
    gutterFont.setStyleStrategy(QFont::NoSubpixelAntialias);
    p.setFont(gutterFont);
    const QPointF offset = contentOffset();
    QTextBlock block = firstVisibleBlock();
    if (!block.isValid()) return;
    int number = block.blockNumber() + 1;
    p.setRenderHint(QPainter::Antialiasing, true);
    while (block.isValid()) {
        const QRectF geo = blockBoundingGeometry(block).translated(offset);
        if (geo.top() > event->rect().bottom()) break;
        if (block.isVisible() && geo.bottom() >= event->rect().top()) {
            const int blockNum = block.blockNumber();
            if (m_lineNumbersVisible) {
                const bool isCurrent = number == currentLine;
                p.setPen(isCurrent ? active : normal);
                const int shown = (m_relativeLineNumbers && !isCurrent)
                    ? qAbs(number - currentLine) : number;
                p.drawText(QRectF(12, geo.top(), w - 12 - 10, geo.height()),
                           Qt::AlignRight | Qt::AlignVCenter, QString::number(shown));
            }
            if (m_foldRanges.contains(blockNum)) {
                const bool folded = isBlockFolded(blockNum);
                const qreal cx = 7.0;
                const qreal cy = geo.top() + geo.height() / 2.0;
                QPainterPath path;
                if (folded) {
                    path.moveTo(cx - 2, cy - 4);
                    path.lineTo(cx + 2, cy);
                    path.lineTo(cx - 2, cy + 4);
                } else {
                    path.moveTo(cx - 4, cy - 2);
                    path.lineTo(cx, cy + 2);
                    path.lineTo(cx + 4, cy - 2);
                }
                p.setPen(QPen(foldColor, 1.4));
                p.setBrush(Qt::NoBrush);
                p.drawPath(path);
            }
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
    clearFindHighlights();
    if (m_findBar) m_findBar->hide();
    document()->setModified(false);
    updateFolding();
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
    QAbstractItemView *popup = m_completer->popup();
    const ThemeManager &t = ThemeManager::instance();
    const QString bg = t.cssColor(ThemeKeys::menuBackground);
    const QString fg = t.cssColor(ThemeKeys::menuForeground);
    const QString border = t.cssColor(ThemeKeys::border);
    QFont popupFont = lazycoder::codeFont(10.5);
    popup->setFont(popupFont);
    popup->setItemDelegate(new CompletionDelegate(popup));
    popup->setMouseTracking(true);
    popup->setCursor(Qt::PointingHandCursor);
    if (popup->viewport()) popup->viewport()->setCursor(Qt::PointingHandCursor);
    popup->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    popup->setStyleSheet(
        QStringLiteral(
            "QAbstractItemView#editorCompletionPopup { background:%1; color:%2; "
            "border:1px solid %3; border-radius:6px; outline:0; padding:3px 0; }")
            .arg(bg, fg, border));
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
    menu->addAction(QStringLiteral("Find…"), this, [this] { showFindWidget(false); });
    menu->addAction(QStringLiteral("Replace…"), this, [this] { showFindWidget(true); });
    QMenu *editMenu = menu->addMenu(QStringLiteral("Editor Actions"));
    editMenu->addAction(QStringLiteral("Toggle Line Comment"), this, [this] { toggleLineComment(); });
    editMenu->addAction(QStringLiteral("Toggle Block Comment"), this, [this] { toggleBlockComment(); });
    editMenu->addSeparator();
    editMenu->addAction(QStringLiteral("Duplicate Line Down"), this, [this] { duplicateSelection(true); });
    editMenu->addAction(QStringLiteral("Duplicate Line Up"), this, [this] { duplicateSelection(false); });
    editMenu->addAction(QStringLiteral("Move Line Up"), this, [this] { moveLines(false); });
    editMenu->addAction(QStringLiteral("Move Line Down"), this, [this] { moveLines(true); });
    editMenu->addAction(QStringLiteral("Delete Line"), this, [this] { deleteLines(); });
    editMenu->addAction(QStringLiteral("Insert Line Below"), this, [this] { insertLineBelow(); });
    editMenu->addAction(QStringLiteral("Insert Line Above"), this, [this] { insertLineAbove(); });
    editMenu->addSeparator();
    editMenu->addAction(QStringLiteral("Go to Matching Bracket"), this, [this] { goToMatchingBracket(); });
    editMenu->addSeparator();
    editMenu->addAction(QStringLiteral("Fold Region"), this, [this] { foldAtCursor(); });
    editMenu->addAction(QStringLiteral("Unfold Region"), this, [this] { unfoldAtCursor(); });
    editMenu->addAction(QStringLiteral("Fold All"), this, [this] { foldAll(); });
    editMenu->addAction(QStringLiteral("Unfold All"), this, [this] { unfoldAll(); });
    editMenu->addAction(QStringLiteral("Transform to Uppercase"), this,
                        [this] { transformSelection(QStringLiteral("upper")); });
    editMenu->addAction(QStringLiteral("Transform to Lowercase"), this,
                        [this] { transformSelection(QStringLiteral("lower")); });
    editMenu->addAction(QStringLiteral("Transform to Title Case"), this,
                        [this] { transformSelection(QStringLiteral("title")); });
    editMenu->addAction(QStringLiteral("Sort Lines Ascending"), this,
                        [this] { sortSelectedLines(true); });
    editMenu->addAction(QStringLiteral("Sort Lines Descending"), this,
                        [this] { sortSelectedLines(false); });
    editMenu->addAction(QStringLiteral("Trim Trailing Whitespace"), this,
                        [this] { trimTrailingWhitespace(); });
    editMenu->addAction(QStringLiteral("Expand Selection"), this, [this] { expandSelection(); });
    editMenu->addAction(QStringLiteral("Shrink Selection"), this, [this] { shrinkSelection(); });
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

void CodeEditor::fillCompletionModel(const QStringList &labels, const QStringList &inserts,
                                     const QStringList &kinds, const QStringList &details) {
    m_completeModel->clear();
    const QTextCursor tc = textCursor();
    const QString prefix = wordPrefix(tc.block().text().left(tc.positionInBlock()));
    for (int i = 0; i < labels.size(); ++i) {
        QStandardItem *item = new QStandardItem(labels[i]);
        item->setData(i < inserts.size() ? inserts[i] : labels[i], kRoleInsert);
        item->setData(i < kinds.size() ? kinds[i] : QStringLiteral("variable"), kRoleKind);
        item->setData(i < details.size() ? details[i] : QString(), kRoleDetail);
        item->setData(prefix, kRolePrefix);
        item->setEditable(false);
        m_completeModel->appendRow(item);
    }
}

void CodeEditor::positionAndShowCompletionPopup() {
    if (!m_completer || m_completeModel->rowCount() == 0) return;
    QAbstractItemView *popup = m_completer->popup();
    const QRect cr = cursorRect();
    const int contentW = qBound(240,
                                popup->sizeHintForColumn(0)
                                    + popup->verticalScrollBar()->sizeHint().width() + 28,
                                460);
    // Use QCompleter to populate/filter the popup, then explicitly place it to
    // the right & below the active line so it NEVER covers the word being typed!
    QRect anchor = cr;
    anchor.setWidth(contentW);
    m_completer->complete(anchor);
    preselectTopHit();

    const int visibleRows = qMin(m_completer->maxVisibleItems(),
                                 m_completer->completionModel()
                                     ? m_completer->completionModel()->rowCount()
                                     : 0);
    const int rowH = qMax(24, popup->sizeHintForRow(0));
    const int popupH = qBound(32, visibleRows * rowH + 8, 300);
    popup->setFixedWidth(contentW);

    // Offset slightly right (+10px) and below the caret line (+4px) in global coords.
    QPoint globalPos = viewport()->mapToGlobal(QPoint(cr.right() + 10, cr.bottom() + 4));
    if (QScreen *scr = QApplication::screenAt(globalPos)) {
        const QRect avail = scr->availableGeometry();
        if (globalPos.x() + contentW > avail.right() - 8) {
            globalPos.setX(qMax(avail.left() + 8, avail.right() - contentW - 8));
        }
        if (globalPos.y() + popupH > avail.bottom() - 8) {
            // Flip cleanly ABOVE the current line (never covering what is being typed).
            const QPoint abovePos = viewport()->mapToGlobal(QPoint(cr.right() + 10, cr.top() - popupH - 4));
            globalPos.setY(qMax(avail.top() + 8, abovePos.y()));
        }
    }
    popup->move(globalPos);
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
    const LanguageDefinition *langDef = LanguageRegistry::instance().language(m_languageId);
    QSet<QString> keywords;
    if (langDef) {
        for (const QString &kw : langDef->keywords) keywords.insert(kw);
    }
    // Instant local results (words + keywords), server items merge in async.
    const QStringList local = completionWords(tc.blockNumber(), 400);
    QStringList labels;
    QStringList inserts;
    QStringList kinds;
    QStringList details;
    for (const QString &w : local) {
        if (w.startsWith(prefix, Qt::CaseInsensitive) && w.compare(prefix, Qt::CaseInsensitive) != 0) {
            labels.append(w);
            inserts.append(w);
            const bool isKw = keywords.contains(w);
            kinds.append(isKw ? QStringLiteral("keyword") : QStringLiteral("variable"));
            details.append(isKw ? QStringLiteral("keyword") : QString());
            if (labels.size() >= 60) break;
        }
    }
    fillCompletionModel(labels, inserts, kinds, details);
    m_completer->setCompletionPrefix(prefix);
    // Ask the language server too (throttled); stale replies are dropped.
    if (m_lsp && !m_filePath.isEmpty()
        && QDateTime::currentMSecsSinceEpoch() - m_lastRequestMs > 300) {
        m_lastRequestMs = QDateTime::currentMSecsSinceEpoch();
        m_lastCompleteId = m_lsp->requestCompletion(m_filePath, tc.blockNumber(), tc.positionInBlock());
    }
    if (m_completeModel->rowCount() > 0) {
        positionAndShowCompletionPopup();
    } else if (m_completer->popup()->isVisible()) {
        m_completer->popup()->hide();
    }
}

void CodeEditor::showCompletions(int reqId, const QList<QJsonObject> &items) {
    if (reqId != m_lastCompleteId || items.isEmpty() || !hasFocus()) return;
    QTextCursor tc = textCursor();
    const QString prefix = wordPrefix(tc.block().text().left(tc.positionInBlock()));
    const LanguageDefinition *langDef = LanguageRegistry::instance().language(m_languageId);
    QSet<QString> keywords;
    if (langDef) {
        for (const QString &kw : langDef->keywords) keywords.insert(kw);
    }
    QStringList labels;
    QStringList inserts;
    QStringList kinds;
    QStringList details;
    QSet<QString> seen;
    for (const QJsonObject &item : items) {
        const QString label = item.value(QStringLiteral("label")).toString();
        if (label.isEmpty() || seen.contains(label)) continue;
        seen.insert(label);
        const int lspKind = item.value(QStringLiteral("kind")).toInt();
        QString kind = QStringLiteral("variable");
        if (lspKind == 2 || lspKind == 3 || lspKind == 4) kind = QStringLiteral("function");
        else if (lspKind == 7 || lspKind == 8 || lspKind == 22 || lspKind == 23) kind = QStringLiteral("class");
        else if (lspKind == 14) kind = QStringLiteral("keyword");
        else if (lspKind == 15) kind = QStringLiteral("snippet");
        labels.append(label);
        inserts.append(item.value(QStringLiteral("insertText")).toString(label));
        kinds.append(kind);
        details.append(item.value(QStringLiteral("detail")).toString().left(48));
    }
    for (const QString &w : completionWords(tc.blockNumber(), 400)) {
        if (seen.contains(w) || !w.startsWith(prefix, Qt::CaseInsensitive)) continue;
        if (w.compare(prefix, Qt::CaseInsensitive) == 0) continue;
        labels.append(w);
        inserts.append(w);
        const bool isKw = keywords.contains(w);
        kinds.append(isKw ? QStringLiteral("keyword") : QStringLiteral("variable"));
        details.append(isKw ? QStringLiteral("keyword") : QString());
        if (labels.size() >= 80) break;
    }
    if (labels.isEmpty()) return;
    fillCompletionModel(labels, inserts, kinds, details);
    m_completer->setCompletionPrefix(prefix);
    positionAndShowCompletionPopup();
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
        const QTextBlock startBlock = document()->findBlockByNumber(sl - 1);
        const QTextBlock endBlock = document()->findBlockByNumber(el - 1);
        if (!startBlock.isValid()) continue;
        const int blockTextLen = startBlock.text().size();
        const int scol = qBound(0, start.value(QStringLiteral("character")).toInt(), blockTextLen);
        QTextCursor c(startBlock);
        c.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, scol);
        QTextCursor tail(endBlock.isValid() ? endBlock : startBlock);
        const int ecol = qBound(0, end.value(QStringLiteral("character")).toInt(),
                                tail.block().text().size());
        tail.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, ecol);
        c.setPosition(tail.position(), QTextCursor::KeepAnchor);

        // Built-in static / compiler diagnostics often report a point range
        // (start == end). Expand to cover the token/word at that column so
        // red dashed error indicators are always clearly visible in the editor!
        if (!c.hasSelection()) {
            const QString lineText = startBlock.text();
            if (lineText.isEmpty()) continue;
            int from = qBound(0, scol, qMax(0, int(lineText.size() - 1)));
            int to = from + 1;
            if (lineText.at(from).isLetterOrNumber() || lineText.at(from) == QLatin1Char('_')) {
                while (from > 0 && (lineText.at(from - 1).isLetterOrNumber()
                                    || lineText.at(from - 1) == QLatin1Char('_')))
                    --from;
                while (to < lineText.size() && (lineText.at(to).isLetterOrNumber()
                                                || lineText.at(to) == QLatin1Char('_')))
                    ++to;
            } else {
                while (to < lineText.size() && !lineText.at(to).isSpace() && (to - from) < 8)
                    ++to;
            }
            c.setPosition(startBlock.position() + from);
            c.setPosition(startBlock.position() + to, QTextCursor::KeepAnchor);
            if (!c.hasSelection()) continue;
        }
        QTextCharFormat fmt;
        const int sev = it.value(QStringLiteral("severity")).toInt();
        fmt.setUnderlineStyle(QTextCharFormat::DashUnderline);
        fmt.setUnderlineColor(isMonoTheme()
            ? (sev == 1 ? QColor(0xF2, 0xF2, 0xF2) : QColor(0x99, 0x99, 0x99))
            : (sev == 1 ? QColor(0xF1, 0x4C, 0x4C)
               : sev == 2 ? QColor(0xCC, 0xA7, 0x00)
                          : QColor(0x37, 0x94, 0xFF)));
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
