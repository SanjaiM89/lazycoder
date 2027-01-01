#pragma once
#include <QWidget>

class QLabel;
class QLineEdit;
class QToolButton;
class QTreeWidget;

// VS Code-style Problems panel: collects LSP publishDiagnostics, built-in
// syntax checks, and compiler/runner errors. Groups entries by file with
// expandable headers, severity counts, filtering, and a one-click "Fix with
// Agent" button that sends full problem context to the built-in AI chat.
struct Diagnostic {
    QString file;
    int line = 1;
    int column = 1;
    QString severity; // "1"=error, "2"=warning, "3"=info, "4"=hint
    QString message;
    QString source;   // optional source label (e.g. "analyzer", "compiler", "node")
};

class ProblemsPanel : public QWidget {
    Q_OBJECT
public:
    explicit ProblemsPanel(QWidget *parent = nullptr);
    void setWorkspaceRoot(const QString &root);
    void push(const Diagnostic &d);
    // Replace all entries for one file (multi-file safe; push() appends).
    void setFileDiagnostics(const QString &file, const QList<Diagnostic> &diags);
    void clearFile(const QString &file);
    void clearAll();
    // True when the file has at least one error-severity (LSP severity 1) entry.
    bool hasErrors(const QString &file) const;
    int errorCount() const;
    int warningCount() const;
    const QList<Diagnostic> &allDiagnostics() const { return m_items; }

signals:
    void openDiagnostic(const QString &file, int line, int column);
    void countChanged(int n);
    void reanalyzeRequested();
    void fixAllWithAgentRequested(const QList<Diagnostic> &items);

private:
    void rebuild();

    QString m_workspaceRoot;
    QLabel *m_summary = nullptr;
    QLineEdit *m_filter = nullptr;
    QToolButton *m_fixBtn = nullptr;
    QTreeWidget *m_tree = nullptr;
    QList<Diagnostic> m_items;
};
