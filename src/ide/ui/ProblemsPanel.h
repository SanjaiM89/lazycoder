#pragma once
#include <QWidget>

class QLabel;
class QLineEdit;
class QListWidget;

// VS Code-style Problems panel: collects LSP publishDiagnostics, built-in
// syntax checks, and compiler/runner errors. Single- or double-click navigates
// directly to file:line:column.
struct Diagnostic {
    QString file;
    int line = 1;
    int column = 1;
    QString severity; // "1"=error, "2"=warning, "3"=info, "4"=hint
    QString message;
};

class ProblemsPanel : public QWidget {
    Q_OBJECT
public:
    explicit ProblemsPanel(QWidget *parent = nullptr);
    void push(const Diagnostic &d);
    // Replace all entries for one file (multi-file safe; push() appends).
    void setFileDiagnostics(const QString &file, const QList<Diagnostic> &diags);
    void clearFile(const QString &file);
    void clearAll();
    // True when the file has at least one error-severity (LSP severity 1) entry.
    bool hasErrors(const QString &file) const;
    int errorCount() const;
    int warningCount() const;

signals:
    void openDiagnostic(const QString &file, int line, int column);
    void countChanged(int n);
    void reanalyzeRequested();

private:
    void rebuild();

    QLabel *m_summary = nullptr;
    QLineEdit *m_filter = nullptr;
    QListWidget *m_list = nullptr;
    QList<Diagnostic> m_items;
};
