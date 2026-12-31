#pragma once
#include <QWidget>
#include "ide/terminal/TerminalWidget.h"

// Terminal panel: PTY sessions shown directly in the panel body, with a
// VS Code-style session rail docked on the right edge (icon + label per
// session; the rail appears only once >1 session exists). The new/split/
// kill actions live on the panel tab bar row and are owned by MainWindow,
// wired to the public API below. VS Code panel subset.
class TerminalPanel : public QWidget {
    Q_OBJECT
public:
    explicit TerminalPanel(QWidget *parent = nullptr, const QString &workingDirectory = {});

    int count() const;
    void newTerminal(const QString &profileName = {});
    void splitCurrent();
    void killCurrent();
    void setWorkingDirectory(const QString &directory);
    QStringList profileNames() const;
    void setTerminalFontSize(int pt);
    void setTerminalFontFamily(const QString &family);
    void setScrollbackLines(int lines);

signals:
    void terminalAdded();

private slots:
    void onTermExited(int code);

private:
    class TermTab *currentTab() const;
    void closeSession(int index);
    void refreshSessionRail(); // right rail only while >1 session exists
    void focusCurrentTerm();

    class QStackedWidget *m_stack = nullptr;
    class QListWidget *m_list = nullptr; // right-side session rail
    int m_nextTerminal = 1;
    int m_fontSize = 10;
    int m_scrollbackLines = 12000;
    QString m_fontFamily;
    QString m_workingDirectory;
#ifdef Q_OS_WIN
    QList<TermProfile> m_profiles = {
        {QStringLiteral("PowerShell"), QStringLiteral("powershell.exe"), {QStringLiteral("-NoLogo")}},
        {QStringLiteral("Command Prompt"), QStringLiteral("cmd.exe"), {QStringLiteral("/Q")}},
    };
#else
    QList<TermProfile> m_profiles = {
        {QStringLiteral("bash"), QStringLiteral("bash"), {}},
        {QStringLiteral("sh"), QStringLiteral("sh"), {}},
    };
#endif
};
