#pragma once
#include <QWidget>

// Workspace text search (Ctrl+Shift+F subset). Uses rg if present,
// falls back to `grep -rn`. Click result opens file:line in editor.
class SearchPanel : public QWidget {
    Q_OBJECT
public:
    explicit SearchPanel(QWidget *parent = nullptr);
    void setRoot(const QString &path) { m_root = path; }
    void setSmartCase(bool on) { m_smartCase = on; }
    void setUseIgnoreFiles(bool on) { m_useIgnoreFiles = on; }
    // Pure helper (tested): replace query with repl on the given 1-based lines.
    static QString replaceInLines(const QString &text, const QList<int> &lines, const QString &query,
                                  const QString &repl);
signals:
    void openResult(const QString &file, int line);

private slots:
    void runSearch();
    void runReplace();

private:
    QString m_root;
    bool m_smartCase = true;
    bool m_useIgnoreFiles = true;
    class QLineEdit *m_query = nullptr;
    class QLineEdit *m_replaceEdit = nullptr;
    class QListWidget *m_results = nullptr;
};
