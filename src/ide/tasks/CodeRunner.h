#pragma once

#include <QElapsedTimer>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QTemporaryDir>

// Automatic multi-language code runner for the Output panel.
// Supports C, C++, Python, Rust, Go, JavaScript, TypeScript, Java, Bash/Shell,
// Ruby, PHP, Perl, and Lua, using LanguageRegistry definitions when present
// and auto-detected system toolchains otherwise.
class CodeRunner : public QObject {
    Q_OBJECT
public:
    explicit CodeRunner(QObject *parent = nullptr);
    ~CodeRunner() override;

    bool runFile(const QString &filePath, const QString &workspaceRoot = {});
    void stop();
    bool isRunning() const;
    QString currentFile() const { return m_currentFile; }
    static bool canRunFile(const QString &filePath);

signals:
    void started(const QString &commandLine);
    void output(const QString &text, bool isError);
    void finished(bool ok, int exitCode, qint64 elapsedMs);
    void diagnosticsParsed(const QString &filePath, const QList<QJsonObject> &items);

private:
    struct RunSpec {
        bool compileFirst = false;
        QString compileProg;
        QStringList compileArgs;
        QString runProg;
        QStringList runArgs;
        QString workDir;
        QString label;
    };

    bool buildSpec(const QString &filePath, const QString &workspaceRoot, RunSpec *out,
                   QString *errorOut);
    void launchRun(const RunSpec &spec);
    void parseStderrDiagnostics(const QString &stderrText);

    QProcess *m_proc = nullptr;
    QTemporaryDir *m_tempDir = nullptr;
    RunSpec m_activeSpec;
    bool m_inCompile = false;
    QString m_currentFile;
    QString m_stderrAccum;
    QElapsedTimer m_timer;
};
