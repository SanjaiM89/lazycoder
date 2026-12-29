#pragma once
#include <QWidget>

// Problems panel: collects LSP publishDiagnostics + tool errors.
// Row double-click navigates to file:line.
struct Diagnostic {
    QString file;
    int line = 1;
    int column = 1;
    QString severity;
    QString message;
};

class ProblemsPanel : public QWidget {
    Q_OBJECT
public:
    explicit ProblemsPanel(QWidget *parent = nullptr);
    void push(const Diagnostic &d);
    // Replace all entries for one file (multi-file safe; push() appends).
    void setFileDiagnostics(const QString &file, const QList<Diagnostic> &diags);
    void clearAll();
    // True when the file has at least one error-severity (LSP severity 1) entry.
    bool hasErrors(const QString &file) const;
signals:
    void openDiagnostic(const QString &file, int line, int column);
    void countChanged(int n);

private:
    void rebuild();

    class QListWidget *m_list = nullptr;
    QList<Diagnostic> m_items;
};
