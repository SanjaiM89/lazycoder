#pragma once

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QString>

// Automatic built-in syntax and basic error analyzer that populates the
// Problems tab (and inline editor squiggles) even when no external LSP server
// (clangd, basedpyright, typescript-language-server, etc.) is installed.
class BuiltInDiagnostics : public QObject {
    Q_OBJECT
public:
    explicit BuiltInDiagnostics(QObject *parent = nullptr);
    ~BuiltInDiagnostics() override;

    // Runs instant pure-C++ analysis synchronously (brackets, strings, comments,
    // JSON parse errors, Python indentation/colon checks).
    static QList<QJsonObject> analyzeStatic(const QString &filePath, const QString &text);

    // Runs static analysis immediately and, when a matching compiler/checker is
    // installed (g++/clang++/python3/node/bash/javac/rustc/gofmt), schedules an
    // async syntax check on the saved file.
    void analyzeFile(const QString &filePath, const QString &text, bool runToolCheck = true);

signals:
    void diagnosticsReady(const QString &filePath, const QList<QJsonObject> &items);

private:
    void runExternalCheck(const QString &filePath, const QList<QJsonObject> &staticItems);
    QList<QJsonObject> parseToolOutput(const QString &filePath, const QString &toolKind,
                                       const QString &stderrText) const;

    QPointer<QProcess> m_proc;
    quint64 m_generation = 0;
};
