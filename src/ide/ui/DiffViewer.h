#pragma once
#include "ide/ui/CodeEditor.h"
#include <QWidget>

// Two-pane diff viewer for git + agent-proposed edits.
// setTexts() highlights differing lines (simple prefix-diff, no Myers).
class DiffViewer : public QWidget {
    Q_OBJECT
public:
    explicit DiffViewer(QWidget *parent = nullptr);
    void setTexts(const QString &left, const QString &right, const QString &leftTitle = {},
                  const QString &rightTitle = {});

private:
    CodeEditor *m_left = nullptr;
    CodeEditor *m_right = nullptr;
};
