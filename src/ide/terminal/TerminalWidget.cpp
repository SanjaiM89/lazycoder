#include "ide/terminal/TerminalWidget.h"
#include "core/theme.h"
#include "ide/ui/Theme.h"
#include "ide/ui/ThemeManager.h"
#include <QApplication>
#include <QClipboard>
#include <QKeyEvent>
#include <QScrollBar>
#include <QTextBlock>
#include <QDir>
#include <QTextCursor>

namespace {
const QColor kPalette[8] = {QColor(0, 0, 0),       QColor(205, 49, 49),  QColor(13, 188, 121),
                            QColor(229, 229, 16),  QColor(36, 114, 200), QColor(188, 63, 188),
                            QColor(17, 168, 205),  QColor(229, 229, 229)};
}

// ANSI colour for an index, taken from the active theme so the terminal always
// matches the rest of the workbench. Falls back to the legacy table if the
// theme does not define one.
static QColor themeTerminalColor(int index) {
    const QColor themed = ThemeManager::instance().terminalColor(index);
    if (themed.isValid()) return themed;
    return kPalette[index >= 0 && index < 8 ? index : 0];
}

TerminalWidget::TerminalWidget(QWidget *parent) : QPlainTextEdit(parent) {

    setUndoRedoEnabled(false);
    setReadOnly(false); // keystrokes captured, echoed by the pty
    setLineWrapMode(QPlainTextEdit::NoWrap);
    setTabChangesFocus(false);
    setMaximumBlockCount(m_scrollbackLines);
    applyTerminalFont();
    applyTerminalStyle();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this](const QString &) { applyTerminalStyle(); });
    m_pty = new PtyProcess(this);
    m_shell = textCursor(); // shell cursor starts at the prompt
    connect(m_pty, &PtyProcess::output, this, &TerminalWidget::onPtyOutput);
    connect(m_pty, &PtyProcess::finished, this, [this](int code) {
        putText(QStringLiteral("\r\n[process exited with code %1]").arg(code), isTracking());
        emit exited(code);
    });
    // Note: caller starts the session via restart() after setProfile().
}

bool TerminalWidget::isRunning() const {
    return m_pty && m_pty->isRunning();
}

void TerminalWidget::applyTerminalFont() {
    QFont f = lazycoder::codeFont(m_fontSize);
    if (!m_fontFamily.trimmed().isEmpty()) f.setFamily(m_fontFamily.trimmed());
    f.setPointSize(m_fontSize);
    setFont(f);
}

void TerminalWidget::applyTerminalStyle() {
    const ThemeManager &t = ThemeManager::instance();
    const QString family = (m_fontFamily.trimmed().isEmpty()
                                ? lazycoder::codeFont(m_fontSize).family()
                                : m_fontFamily.trimmed())
                               .replace(QLatin1Char('\''), QStringLiteral("\\'"));
    setStyleSheet(QStringLiteral(
        "QPlainTextEdit { background:%1; color:%2; border:0; "
        "font-family:'%5'; font-size:%6pt; "
        "selection-background-color:%3; selection-color:%4; padding:8px; }")
        .arg(t.color(ThemeKeys::terminalBackground).name(),
             t.color(ThemeKeys::terminalForeground).name(),
             t.color(ThemeKeys::terminalSelection).name(),
             t.color(ThemeKeys::text).name(),
             family,
             QString::number(m_fontSize)));
}

void TerminalWidget::setTerminalFontSize(int pt) {
    const int clamped = qBound(6, pt, 32);
    if (m_fontSize == clamped) return;
    m_fontSize = clamped;
    applyTerminalFont();
    applyTerminalStyle();
}

void TerminalWidget::setTerminalFontFamily(const QString &family) {
    if (m_fontFamily == family) return;
    m_fontFamily = family;
    applyTerminalFont();
    applyTerminalStyle();
}

void TerminalWidget::setScrollbackLines(int lines) {
    const int clamped = qBound(100, lines, 200000);
    if (m_scrollbackLines == clamped) return;
    m_scrollbackLines = clamped;
    setMaximumBlockCount(m_scrollbackLines);
}

void TerminalWidget::restart() {
    m_pty->stop();
    clear();
    m_shell = textCursor(); // document reset: caret and shell cursor meet at 0
    if (!m_pty->start(m_profile.shell, m_profile.args, m_workingDirectory))
        putText(QStringLiteral("\r\n[terminal unavailable: no PTY backend on this platform]\r\n"),
                true);
}

void TerminalWidget::changeDirectory(const QString &directory) {
    m_workingDirectory = directory.isEmpty() ? QDir::rootPath() : QDir::cleanPath(directory);
    if (!isRunning()) return;
#ifdef Q_OS_WIN
    if (m_profile.shell.contains(QStringLiteral("powershell"), Qt::CaseInsensitive)) {
        QString escaped = m_workingDirectory;
        escaped.replace(QLatin1Char('\''), QStringLiteral("''"));
        m_pty->write(QStringLiteral("Set-Location -LiteralPath '%1'\r").arg(escaped).toUtf8());
    } else {
        QString escaped = m_workingDirectory;
        escaped.replace(QLatin1Char('"'), QStringLiteral("\\\""));
        m_pty->write(QStringLiteral("cd /d \"%1\"\r").arg(escaped).toUtf8());
    }
#else
    QString escaped = m_workingDirectory;
    escaped.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    m_pty->write(QStringLiteral("cd -- '%1'\r").arg(escaped).toUtf8());
#endif
}

bool TerminalWidget::isTracking() const {
    // Selection active => user is copying; caret elsewhere => reading
    // scrollback. Only a caret parked exactly on the shell cursor follows
    // output.
    return !textCursor().hasSelection() && textCursor().position() == m_shell.position();
}

void TerminalWidget::syncCaret(bool tracking) {
    if (!tracking) return;
    QTextCursor c = textCursor();
    if (c.position() == m_shell.position()) return;
    c.setPosition(m_shell.position());
    setTextCursor(c);
}

int TerminalWidget::screenTopBlock() const {
    return qMax(0, document()->blockCount() - qMax(1, m_rows));
}

void TerminalWidget::putText(const QString &text, bool tracking) {
    // Terminal cell semantics: output overwrites cells under the shell
    // cursor (this is what makes prompt redraws and `\b \b` erase
    // correctly), keeping anything beyond the written span on the line.
    if (text.isEmpty()) return;
    QTextCursor c = m_shell;
    QTextCursor del = c;
    del.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
    // Replace only the cells being written. Deleting the rest of the line
    // when a redraw is longer than the tail erased the prompt and cwd on
    // Backspace (bash commonly redraws with "\b \b" and CSI K).
    const int remaining = del.selectedText().size();
    del = c;
    del.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor,
                     qMin(remaining, text.size()));
    if (del.hasSelection()) del.removeSelectedText();
    c.insertText(text, m_format);
    m_shell = c;
    syncCaret(tracking);
    if (tracking && m_shell.atEnd())
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
}

void TerminalWidget::handleCsi(const QString &params, char final, bool tracking) {
    const QStringList nums = params.split(QLatin1Char(';'));
    auto num = [&](int i, int dflt) {
        if (i >= nums.size() || nums[i].isEmpty()) return dflt;
        return nums[i].toInt();
    };
    if (final == 'm') { // SGR colors
        if (params.isEmpty()) m_format = QTextCharFormat();
        for (const QString &n : nums) {
            const int v = n.toInt();
            if (v == 0) m_format = QTextCharFormat();
            else if (v == 1)
                m_format.setFontWeight(QFont::Bold);
            else if (v >= 30 && v <= 37)
                m_format.setForeground(themeTerminalColor(v - 30));
            else if (v >= 90 && v <= 97)
                m_format.setForeground(themeTerminalColor(v - 90).lighter(115));
        }
    } else if (final == 'K') { // erase in line: 0=cursor→end, 1=start→cursor, 2=whole line
        const int mode = num(0, 0);
        if (mode == 1)
            m_shell.movePosition(QTextCursor::StartOfBlock, QTextCursor::KeepAnchor);
        else if (mode == 2) {
            m_shell.movePosition(QTextCursor::StartOfBlock, QTextCursor::MoveAnchor);
            m_shell.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        } else
            m_shell.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        if (m_shell.hasSelection()) m_shell.removeSelectedText();
        syncCaret(tracking);
    } else if (final == 'J') { // erase in display (screen = last m_rows blocks)
        const int mode = num(0, 0);
        if (mode == 3) {
            clear(); // ED3: screen + scrollback
            m_shell = textCursor();
        } else {
            QTextCursor c(document());
            if (mode == 2) { // screen only: keep scrollback above it
                c.setPosition(document()->findBlockByNumber(screenTopBlock()).position());
                c.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
            } else if (mode == 1) { // screen top → cursor
                c.setPosition(document()->findBlockByNumber(screenTopBlock()).position());
                c.setPosition(m_shell.position(), QTextCursor::KeepAnchor);
            } else { // 0: cursor → end
                c.setPosition(m_shell.position());
                c.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
            }
            if (c.hasSelection()) c.removeSelectedText();
            // m_shell auto-adjusts to the removal edge.
        }
        syncCaret(tracking);
    } else if (final == 'H') { // cursor position: [row;col], 1-based, default 1;1
        const int top = screenTopBlock();
        const int row = qBound(top, top + num(0, 1) - 1,
                               qMax(top, document()->blockCount() - 1));
        QTextCursor c(document());
        c.setPosition(document()->findBlockByNumber(row).position());
        c.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, qMax(0, num(1, 1) - 1));
        m_shell = c;
        syncCaret(tracking);
    } else if (final == 'A') { // up
        m_shell.movePosition(QTextCursor::Up, QTextCursor::MoveAnchor, num(0, 1));
        syncCaret(tracking);
    } else if (final == 'B') { // down
        m_shell.movePosition(QTextCursor::Down, QTextCursor::MoveAnchor, num(0, 1));
        syncCaret(tracking);
    } else if (final == 'C') { // right (stops at end of line)
        const int lineLen = m_shell.block().length() - 1;
        for (int i = 0, n = num(0, 1); i < n && m_shell.positionInBlock() < lineLen; ++i)
            m_shell.movePosition(QTextCursor::Right);
        syncCaret(tracking);
    } else if (final == 'D') { // left (stops at start of line)
        for (int i = 0, n = num(0, 1); i < n && m_shell.positionInBlock() > 0; ++i)
            m_shell.movePosition(QTextCursor::Left);
        syncCaret(tracking);
    }
}

void TerminalWidget::onPtyOutput(const QByteArray &outputBytes) {
    const SavedSelection sel = saveSelection();
    const bool tracking = isTracking();
    QString plain;
    const QString s = QString::fromUtf8(outputBytes);
    for (int i = 0; i < s.size(); ++i) {
        const QChar ch = s[i];
        if (m_inOsc) {
            if (ch == QChar(0x07)) m_inOsc = false; // BEL ends OSC
            continue;
        }
        if (m_inCsi) {
            if (ch.isLetter()) {
                handleCsi(m_csiParams, ch.toLatin1(), tracking);
                m_inCsi = false;
                m_inEscape = false;
            } else {
                m_csiParams += ch;
            }
            continue;
        }
        if (m_inEscape) {
            if (ch == QLatin1Char('[')) {
                m_inCsi = true;
                m_csiParams.clear();
            } else if (ch == QLatin1Char(']')) {
                m_inOsc = true;
                m_inEscape = false;
            } else if (ch == QLatin1Char('c')) {
                clear(); // full reset
                m_shell = textCursor();
                m_inEscape = false;
            } else {
                m_inEscape = false; // ignore other escapes
            }
            continue;
        }
        if (ch == QChar(0x1b)) {
            if (!plain.isEmpty()) {
                putText(plain, tracking);
                plain.clear();
            }
            m_inEscape = true;
        } else if (ch == QLatin1Char('\r')) {
            if (!plain.isEmpty()) {
                putText(plain, tracking);
                plain.clear();
            }
            m_shell.movePosition(QTextCursor::StartOfBlock);
            syncCaret(tracking);
        } else if (ch == QLatin1Char('\n')) {
            if (!plain.isEmpty()) {
                putText(plain, tracking);
                plain.clear();
            }
            // Line feed: same column, one row down. pty ONLCR usually
            // delivers "\r\n" first (column already 0). Append below the
            // current line rather than splitting it — splitting would drag
            // the echoed input of the previous line down with it.
            const int col = m_shell.positionInBlock();
            QTextBlock next = m_shell.block().next();
            if (next.isValid()) {
                QTextCursor c(document());
                c.setPosition(next.position());
                c.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor,
                               qMin(col, qMax(0, next.length() - 1)));
                m_shell = c;
            } else {
                QTextCursor c(document());
                c.movePosition(QTextCursor::End);
                c.insertBlock();
                c.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, col);
                m_shell = c;
            }
            syncCaret(tracking);
            if (tracking && m_shell.atEnd())
                verticalScrollBar()->setValue(verticalScrollBar()->maximum());
        } else if (ch == QChar(0x07)) {
            QApplication::beep(); // bell
        } else if (ch == QChar(0x08)) {
            if (!plain.isEmpty()) {
                putText(plain, tracking);
                plain.clear();
            }
            // Clamp to the current line: never wander into history above.
            if (m_shell.positionInBlock() > 0) m_shell.movePosition(QTextCursor::Left);
            syncCaret(tracking);
        } else if (ch == QLatin1Char('\t')) {
            plain += QStringLiteral("    ");
        } else if (ch.isPrint()) {
            plain += ch;
        }
    }
    if (!plain.isEmpty()) putText(plain, tracking);
    restoreSelection(sel);
}

void TerminalWidget::keyPressEvent(QKeyEvent *event) {
    const int key = event->key();
    const Qt::KeyboardModifiers mod = event->modifiers();
    const QString text = event->text();

    // Clipboard first: terminal emulators own these, never the shell.
    if (((mod & (Qt::ControlModifier | Qt::ShiftModifier)) == (Qt::ControlModifier | Qt::ShiftModifier)
         && key == Qt::Key_V)
        || (mod == Qt::ShiftModifier && key == Qt::Key_Insert)) {
        QString clip = QApplication::clipboard()->text();
        clip.replace(QLatin1Char('\n'), QStringLiteral("\r"));
        if (!clip.isEmpty()) {
            // Bracketed paste so shells treat multiline as one unit.
            m_pty->write("\x1b[200~" + clip.toUtf8() + "\x1b[201~");
            // Input belongs to the shell: park the caret on it so the echo
            // lands visibly instead of wherever the user last clicked.
            QTextCursor c(textCursor());
            c.setPosition(m_shell.position());
            setTextCursor(c);
            ensureCursorVisible();
        }
        return;
    }
    if (((mod & (Qt::ControlModifier | Qt::ShiftModifier)) == (Qt::ControlModifier | Qt::ShiftModifier)
         && key == Qt::Key_C)
        || (mod == Qt::ControlModifier && key == Qt::Key_Insert)) {
        const QString sel = textCursor().selectedText().replace(QChar(0x2029), QStringLiteral("\n"));
        if (!sel.isEmpty()) QApplication::clipboard()->setText(sel);
        return;
    }

    // Snap the caret to the shell cursor before forwarding: motion keys
    // must be visible here (the shell echoes its own moves relative to
    // its cursor), and the click position never receives shell output.
    if (textCursor().position() != m_shell.position()) {
        QTextCursor c(textCursor());
        c.setPosition(m_shell.position());
        setTextCursor(c);
    }
    ensureCursorVisible();
    // Navigation / function keys as xterm sequences (else they die silently).
    const char *seq = nullptr;
    switch (key) {
    case Qt::Key_Up: seq = "\x1b[A"; break;
    case Qt::Key_Down: seq = "\x1b[B"; break;
    case Qt::Key_Right: seq = "\x1b[C"; break;
    case Qt::Key_Left: seq = "\x1b[D"; break;
    case Qt::Key_Home: seq = "\x1b[H"; break;
    case Qt::Key_End: seq = "\x1b[F"; break;
    case Qt::Key_PageUp: seq = "\x1b[5~"; break;
    case Qt::Key_PageDown: seq = "\x1b[6~"; break;
    case Qt::Key_Insert: seq = "\x1b[2~"; break;
    case Qt::Key_Delete: seq = "\x1b[3~"; break;
    case Qt::Key_F1: seq = "\x1bOP"; break;
    case Qt::Key_F2: seq = "\x1bOQ"; break;
    case Qt::Key_F3: seq = "\x1bOR"; break;
    case Qt::Key_F4: seq = "\x1bOS"; break;
    case Qt::Key_F5: seq = "\x1b[15~"; break;
    case Qt::Key_F6: seq = "\x1b[17~"; break;
    case Qt::Key_F7: seq = "\x1b[18~"; break;
    case Qt::Key_F8: seq = "\x1b[19~"; break;
    case Qt::Key_F9: seq = "\x1b[20~"; break;
    case Qt::Key_F10: seq = "\x1b[21~"; break;
    case Qt::Key_F11: seq = "\x1b[23~"; break;
    case Qt::Key_F12: seq = "\x1b[24~"; break;
    default: break;
    }
    if (seq) {
        m_pty->write(seq);
        return;
    }
    if (key == Qt::Key_Return || key == Qt::Key_Enter) {
        m_pty->write("\r");
    } else if (key == Qt::Key_Backspace) {
        m_pty->write("\x7f");
    } else if ((mod & Qt::AltModifier) && !text.isEmpty()) {
        m_pty->write("\x1b" + text.toUtf8()); // Alt == ESC prefix
    } else if ((mod & Qt::ControlModifier) && !text.isEmpty()) {
        // Ctrl+letter as the raw control byte (0x01-0x1A). Qt usually
        // delivers the control character itself (text "\x03" for Ctrl+C),
        // some layouts deliver the letter ("c"/"C"): accept both, otherwise
        // the old `letter - '@'` math sent garbage (e.g. 0xC3 for Ctrl+C)
        // and SIGINT/SIGTSTP never reached the pty foreground process.
        const ushort u = text[0].toUpper().unicode();
        const char code = static_cast<char>(u < 0x20 ? u : u - '@');
        m_pty->write(QByteArray(1, code));
    } else if (!(mod & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) && !text.isEmpty()) {
        m_pty->write(text.toUtf8());
    }
    // Other modifier combos (e.g. Ctrl+Shift+letter) are ignored on purpose:
    // forwarding them sent garbage control codes to the shell.
}

void TerminalWidget::resizeEvent(QResizeEvent *event) {
    QPlainTextEdit::resizeEvent(event);
    const int rows = qMax(10, height() / (fontMetrics().height() + 2));
    const int cols = qMax(40, width() / (fontMetrics().horizontalAdvance(QLatin1Char('M')) + 1));
    m_rows = rows;
    m_pty->resize(rows, qMin(cols, 500));
}

TerminalWidget::SavedSelection TerminalWidget::saveSelection() const {
    SavedSelection sel;
    const QTextCursor c = textCursor();
    if (!c.hasSelection()) return sel;
    sel.start = qMin(c.selectionStart(), c.selectionEnd());
    sel.end = qMax(c.selectionStart(), c.selectionEnd());
    return sel;
}

void TerminalWidget::restoreSelection(const SavedSelection &sel) {
    if (sel.start < 0 || sel.end <= sel.start) return;
    if (document()->characterCount() - 1 < sel.end) return; // screen cleared: stale
    QTextCursor c(document());
    c.setPosition(sel.start);
    c.setPosition(sel.end, QTextCursor::KeepAnchor);
    setTextCursor(c);
}
