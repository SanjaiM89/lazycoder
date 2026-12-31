#pragma once
#include <QFrame>
#include <QList>
#include <QRegularExpression>
#include <QTextCursor>

class CodeEditor;
class QLabel;
class QLineEdit;
class QPushButton;
class QToolButton;

// VS Code-style in-editor find/replace widget. Floats at the top-right of the
// editor, highlights every match, supports case/whole-word/regex toggles and
// regex replacement with $1 backreferences.
class FindReplaceBar : public QFrame {
    Q_OBJECT
public:
    explicit FindReplaceBar(CodeEditor *editor);

    void open(bool showReplace);
    void closeBar();
    void focusSearch();
    void applyTheme();

    QString searchText() const;
    void setSearchText(const QString &text);
    bool replaceVisible() const;
    int matchCount() const { return m_matches.size(); }
    int currentMatchIndex() const { return m_current; }
    bool regexValid() const { return m_regexValid; }

    void refreshSearch(bool moveSelection = true);
    void findNext();
    void findPrevious();
    void replaceCurrent();
    void replaceAll();

signals:
    void closed();
    void layoutChanged();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    void setReplaceVisible(bool visible);
    QRegularExpression buildPattern() const;
    void collectMatches();
    void chooseCurrentFromEditor();
    void selectCurrent();
    void updateCountLabel();
    void updateHighlights();
    QString replacementForText(const QString &selected, const QRegularExpression &pattern) const;

    CodeEditor *m_editor = nullptr;
    QLineEdit *m_search = nullptr;
    QLineEdit *m_replace = nullptr;
    QLabel *m_count = nullptr;
    QToolButton *m_toggleReplace = nullptr;
    QToolButton *m_prev = nullptr;
    QToolButton *m_next = nullptr;
    QToolButton *m_case = nullptr;
    QToolButton *m_word = nullptr;
    QToolButton *m_regex = nullptr;
    QToolButton *m_close = nullptr;
    QWidget *m_replaceRow = nullptr;
    QPushButton *m_replaceButton = nullptr;
    QPushButton *m_replaceAllButton = nullptr;

    QList<QTextCursor> m_matches;
    int m_current = -1;
    bool m_regexValid = true;
    bool m_replacing = false;
};
