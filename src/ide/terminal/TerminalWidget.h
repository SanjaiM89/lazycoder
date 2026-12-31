#pragma once
#include "ide/terminal/PtyProcess.h"
#include <QPlainTextEdit>
#include <QTextCursor>

// Minimal terminal widget: PTY-backed, SGR colors, shell profiles.
// Not full xterm (no alt-screen/scrollback regions/mouse), but a real
// interactive shell replacing the old merged-output pane.
struct TermProfile {
    QString name;
    QString shell;
    QStringList args;
};

class TerminalWidget : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit TerminalWidget(QWidget *parent = nullptr);
    void setProfile(const TermProfile &profile) { m_profile = profile; }
    void setWorkingDirectory(const QString &directory) { m_workingDirectory = directory; }
    void changeDirectory(const QString &directory);
    TermProfile profile() const { return m_profile; }
    void restart();
    bool isRunning() const;
    PtyProcess *pty() const { return m_pty; }
    void setTerminalFontSize(int pt);
    void setTerminalFontFamily(const QString &family);
    void setScrollbackLines(int lines);
    int terminalFontSize() const { return m_fontSize; }

signals:
    void exited(int code);

private slots:
    void onPtyOutput(const QByteArray &data);

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    // Output writes at m_shell (the shell's cursor), never at the user's
    // clicked caret — clicking around must not corrupt scrollback or make
    // shell redraws erase the wrong line.
    void putText(const QString &text, bool tracking);
    void handleCsi(const QString &params, char final, bool tracking);
    // Caret follows m_shell only when it was already there (and no
    // selection is active); otherwise the user is reading scrollback.
    bool isTracking() const;
    void syncCaret(bool tracking);
    // First block of the visible screen (scrollback sits above it).
    int screenTopBlock() const;
    // Selection guard: shell output must never destroy a selection the user
    // is about to copy (Ctrl+Shift+C). Snapshot integer positions around
    // output handling; restore only if the document still covers them
    // (a screen clear invalidates the snapshot instead of reselecting).
    struct SavedSelection {
        int start = -1;
        int end = -1;
    };
    SavedSelection saveSelection() const;
    void restoreSelection(const SavedSelection &sel);
    void applyTerminalFont();
    void applyTerminalStyle();

    int m_fontSize = 10;
    QString m_fontFamily;
    int m_scrollbackLines = 12000;
    PtyProcess *m_pty = nullptr;
    TermProfile m_profile = {QStringLiteral("bash"), QStringLiteral("/bin/bash"), {}};
    QString m_workingDirectory;
    QTextCharFormat m_format;
    // Shell-side cursor: all PTY output is applied here.
    QTextCursor m_shell;
    int m_rows = 24;
    // CSI parse state
    bool m_inEscape = false;
    bool m_inCsi = false;
    bool m_inOsc = false; // ESC ] ... BEL (window title etc.)
    QString m_csiParams;
};
