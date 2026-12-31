#pragma once
#include <QWidget>
#include "ide/terminal/TerminalWidget.h"

// One terminal tab: single pane, splittable side-by-side (VS Code split).
class TermTab : public QWidget {
    Q_OBJECT
public:
    explicit TermTab(const TermProfile &profile, const QString &workingDirectory = {}, QWidget *parent = nullptr);

    QList<TerminalWidget *> terms() const;
    bool isSplit() const { return m_split; }
    void split();
    QString title() const;
    void setTerminalFontSize(int pt);
    void setTerminalFontFamily(const QString &family);
    void setScrollbackLines(int lines);

private:
    void applyToTerms();

    TermProfile m_profile;
    QString m_workingDirectory;
    int m_fontSize = 10;
    QString m_fontFamily;
    int m_scrollbackLines = 12000;
    class QSplitter *m_splitter = nullptr;
    bool m_split = false;
};
