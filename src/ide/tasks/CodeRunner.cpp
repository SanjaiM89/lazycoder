#include "ide/tasks/CodeRunner.h"

#include "ide/core/ChildEnv.h"
#include "ide/languages/LanguageRegistry.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>

namespace {

QString findAny(const QStringList &names)
{
    for (const QString &n : names) {
        const QString found = QStandardPaths::findExecutable(n);
        if (!found.isEmpty()) return found;
    }
    return {};
}

QString findAncestorWith(const QString &startDir, const QString &fileName)
{
    QDir d(startDir);
    for (int i = 0; i < 8; ++i) {
        if (d.exists(fileName)) return d.absolutePath();
        if (!d.cdUp()) break;
    }
    return {};
}

QJsonObject makeDiag(int line1, int col1, int severity, const QString &msg)
{
    const int l = qMax(0, line1 - 1);
    const int c = qMax(0, col1 - 1);
    QJsonObject pos{{QStringLiteral("line"), l}, {QStringLiteral("character"), c}};
    QJsonObject range{{QStringLiteral("start"), pos}, {QStringLiteral("end"), pos}};
    return QJsonObject{
        {QStringLiteral("range"), range},
        {QStringLiteral("severity"), severity},
        {QStringLiteral("message"), msg.trimmed()},
        {QStringLiteral("source"), QStringLiteral("runner")},
    };
}

} // namespace

CodeRunner::CodeRunner(QObject *parent) : QObject(parent)
{
    m_proc = new QProcess(this);
    m_proc->setProcessEnvironment(ChildEnv::sanitized());
    connect(m_proc, &QProcess::readyReadStandardOutput, this, [this] {
        const QString text = QString::fromUtf8(m_proc->readAllStandardOutput());
        if (!text.isEmpty()) emit output(text, false);
    });
    connect(m_proc, &QProcess::readyReadStandardError, this, [this] {
        const QString text = QString::fromUtf8(m_proc->readAllStandardError());
        if (!text.isEmpty()) {
            m_stderrAccum += text;
            emit output(text, true);
        }
    });
    connect(m_proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus status) {
                if (m_inCompile) {
                    m_inCompile = false;
                    if (status != QProcess::NormalExit || code != 0) {
                        parseStderrDiagnostics(m_stderrAccum);
                        emit finished(false, code, m_timer.elapsed());
                        return;
                    }
                    launchRun(m_activeSpec);
                    return;
                }
                if (code != 0 && !m_stderrAccum.isEmpty())
                    parseStderrDiagnostics(m_stderrAccum);
                emit finished(status == QProcess::NormalExit && code == 0, code, m_timer.elapsed());
            });
}

CodeRunner::~CodeRunner()
{
    stop();
    delete m_tempDir;
}

bool CodeRunner::canRunFile(const QString &filePath)
{
    static const QStringList runnable{
        QStringLiteral("c"),   QStringLiteral("cc"),   QStringLiteral("cpp"),  QStringLiteral("cxx"),
        QStringLiteral("py"),  QStringLiteral("pyw"),  QStringLiteral("rs"),   QStringLiteral("go"),
        QStringLiteral("js"),  QStringLiteral("mjs"),  QStringLiteral("cjs"),  QStringLiteral("ts"),
        QStringLiteral("mts"), QStringLiteral("cts"),  QStringLiteral("java"), QStringLiteral("sh"),
        QStringLiteral("bash"),QStringLiteral("zsh"),  QStringLiteral("rb"),   QStringLiteral("php"),
        QStringLiteral("pl"),  QStringLiteral("lua")};
    return runnable.contains(QFileInfo(filePath).suffix().toLower());
}

bool CodeRunner::buildSpec(const QString &filePath, const QString &workspaceRoot, RunSpec *out,
                           QString *errorOut)
{
    const QFileInfo fi(filePath);
    const QString sfx = fi.suffix().toLower();
    const QString fileDir = fi.absolutePath();
    out->workDir = !workspaceRoot.isEmpty() && QDir(workspaceRoot).exists() ? workspaceRoot : fileDir;

    delete m_tempDir;
    m_tempDir = new QTemporaryDir;
    const QString tempOut = m_tempDir->isValid() ? m_tempDir->path() : QDir::tempPath();
    const QString exePath = QDir(tempOut).filePath(fi.completeBaseName()
#ifdef Q_OS_WIN
                                                   + QStringLiteral(".exe")
#endif
    );

    // C / C++
    if (sfx == QStringLiteral("c")) {
        const QString cc = findAny({QStringLiteral("gcc"), QStringLiteral("clang"), QStringLiteral("cc")});
        if (cc.isEmpty()) {
            *errorOut = QStringLiteral("No C compiler found (install gcc or clang).");
            return false;
        }
        out->compileFirst = true;
        out->compileProg = cc;
        out->compileArgs = {QStringLiteral("-std=c17"), QStringLiteral("-Wall"), filePath,
                            QStringLiteral("-o"), exePath};
        out->runProg = exePath;
        out->label = QStringLiteral("C");
        return true;
    }
    if (sfx == QStringLiteral("cpp") || sfx == QStringLiteral("cc") || sfx == QStringLiteral("cxx")) {
        const QString cxx = findAny({QStringLiteral("g++"), QStringLiteral("clang++"), QStringLiteral("c++")});
        if (cxx.isEmpty()) {
            *errorOut = QStringLiteral("No C++ compiler found (install g++ or clang++).");
            return false;
        }
        out->compileFirst = true;
        out->compileProg = cxx;
        out->compileArgs = {QStringLiteral("-std=c++20"), QStringLiteral("-Wall"), filePath,
                            QStringLiteral("-o"), exePath};
        out->runProg = exePath;
        out->label = QStringLiteral("C++");
        return true;
    }
    // Python
    if (sfx == QStringLiteral("py") || sfx == QStringLiteral("pyw")) {
        const QString py = findAny({QStringLiteral("python3"), QStringLiteral("python")});
        if (py.isEmpty()) {
            *errorOut = QStringLiteral("Python interpreter not found.");
            return false;
        }
        out->runProg = py;
        out->runArgs = {QStringLiteral("-u"), filePath};
        out->label = QStringLiteral("Python");
        return true;
    }
    // Rust
    if (sfx == QStringLiteral("rs")) {
        const QString cargoRoot = findAncestorWith(fileDir, QStringLiteral("Cargo.toml"));
        const QString cargo = findAny({QStringLiteral("cargo")});
        if (!cargoRoot.isEmpty() && !cargo.isEmpty()) {
            out->workDir = cargoRoot;
            out->runProg = cargo;
            out->runArgs = {QStringLiteral("run")};
            out->label = QStringLiteral("Rust (cargo)");
            return true;
        }
        const QString rustc = findAny({QStringLiteral("rustc")});
        if (rustc.isEmpty()) {
            *errorOut = QStringLiteral("Rust toolchain not found (install rustc / cargo).");
            return false;
        }
        out->compileFirst = true;
        out->compileProg = rustc;
        out->compileArgs = {filePath, QStringLiteral("-o"), exePath};
        out->runProg = exePath;
        out->label = QStringLiteral("Rust");
        return true;
    }
    // Go
    if (sfx == QStringLiteral("go")) {
        const QString go = findAny({QStringLiteral("go")});
        if (go.isEmpty()) {
            *errorOut = QStringLiteral("Go compiler not found.");
            return false;
        }
        out->runProg = go;
        out->runArgs = {QStringLiteral("run"), filePath};
        out->label = QStringLiteral("Go");
        return true;
    }
    // JavaScript
    if (sfx == QStringLiteral("js") || sfx == QStringLiteral("mjs") || sfx == QStringLiteral("cjs")) {
        const QString node = findAny({QStringLiteral("node")});
        if (node.isEmpty()) {
            *errorOut = QStringLiteral("Node.js not found.");
            return false;
        }
        out->runProg = node;
        out->runArgs = {filePath};
        out->label = QStringLiteral("Node.js");
        return true;
    }
    // TypeScript
    if (sfx == QStringLiteral("ts") || sfx == QStringLiteral("mts") || sfx == QStringLiteral("cts")) {
        if (const QString tsx = findAny({QStringLiteral("tsx")}); !tsx.isEmpty()) {
            out->runProg = tsx;
            out->runArgs = {filePath};
            out->label = QStringLiteral("TypeScript (tsx)");
            return true;
        }
        if (const QString tsnode = findAny({QStringLiteral("ts-node")}); !tsnode.isEmpty()) {
            out->runProg = tsnode;
            out->runArgs = {filePath};
            out->label = QStringLiteral("TypeScript (ts-node)");
            return true;
        }
        const QString node = findAny({QStringLiteral("node")});
        if (!node.isEmpty()) {
            out->runProg = node;
            out->runArgs = {QStringLiteral("--experimental-strip-types"), filePath};
            out->label = QStringLiteral("TypeScript (node)");
            return true;
        }
        *errorOut = QStringLiteral("No TypeScript runner found (install tsx, ts-node, or Node 22+).");
        return false;
    }
    // Java
    if (sfx == QStringLiteral("java")) {
        const QString javac = findAny({QStringLiteral("javac")});
        const QString java = findAny({QStringLiteral("java")});
        if (javac.isEmpty() || java.isEmpty()) {
            *errorOut = QStringLiteral("Java JDK not found (install javac and java).");
            return false;
        }
        out->compileFirst = true;
        out->compileProg = javac;
        out->compileArgs = {QStringLiteral("-d"), tempOut, filePath};
        out->runProg = java;
        out->runArgs = {QStringLiteral("-cp"), tempOut, fi.completeBaseName()};
        out->label = QStringLiteral("Java");
        return true;
    }
    // Shell
    if (sfx == QStringLiteral("sh") || sfx == QStringLiteral("bash") || sfx == QStringLiteral("zsh")) {
        const QString sh = findAny({sfx, QStringLiteral("bash"), QStringLiteral("sh")});
        if (sh.isEmpty()) {
            *errorOut = QStringLiteral("Shell interpreter not found.");
            return false;
        }
        out->runProg = sh;
        out->runArgs = {filePath};
        out->label = QStringLiteral("Shell");
        return true;
    }
    // Ruby / PHP / Perl / Lua
    auto simple = [&](const QString &bin, const QString &label) {
        const QString p = findAny({bin});
        if (p.isEmpty()) {
            *errorOut = QStringLiteral("%1 interpreter not found.").arg(label);
            return false;
        }
        out->runProg = p;
        out->runArgs = {filePath};
        out->label = label;
        return true;
    };
    if (sfx == QStringLiteral("rb")) return simple(QStringLiteral("ruby"), QStringLiteral("Ruby"));
    if (sfx == QStringLiteral("php")) return simple(QStringLiteral("php"), QStringLiteral("PHP"));
    if (sfx == QStringLiteral("pl")) return simple(QStringLiteral("perl"), QStringLiteral("Perl"));
    if (sfx == QStringLiteral("lua")) return simple(QStringLiteral("lua"), QStringLiteral("Lua"));

    // Registry fallback
    if (const LanguageDefinition *def = LanguageRegistry::instance().detect(filePath)) {
        if (!def->run.program.isEmpty()) {
            const QString prog = findAny({def->run.program});
            if (!prog.isEmpty()) {
                out->runProg = prog;
                for (QString a : def->run.arguments) {
                    a.replace(QStringLiteral("{file}"), filePath);
                    out->runArgs.append(a);
                }
                out->label = def->name;
                return true;
            }
        }
    }
    *errorOut = QStringLiteral("No runner configured for '*.%1' files.").arg(sfx);
    return false;
}

bool CodeRunner::runFile(const QString &filePath, const QString &workspaceRoot)
{
    stop();
    if (filePath.isEmpty() || !QFileInfo::exists(filePath)) {
        emit output(QStringLiteral("Save the file before running.\n"), true);
        emit finished(false, -1, 0);
        return false;
    }
    RunSpec spec;
    QString err;
    if (!buildSpec(filePath, workspaceRoot, &spec, &err)) {
        emit output(err + QLatin1Char('\n'), true);
        emit finished(false, -1, 0);
        return false;
    }
    m_currentFile = filePath;
    m_activeSpec = spec;
    m_stderrAccum.clear();
    m_timer.restart();

    if (spec.compileFirst) {
        m_inCompile = true;
        const QString cmdLine = spec.compileProg + QLatin1Char(' ') + spec.compileArgs.join(QLatin1Char(' '));
        emit started(cmdLine);
        emit output(QStringLiteral("[Running %1] $ %2\n").arg(spec.label, cmdLine), false);
        m_proc->setWorkingDirectory(spec.workDir);
        m_proc->start(spec.compileProg, spec.compileArgs);
        if (!m_proc->waitForStarted(3000)) {
            m_inCompile = false;
            emit output(QStringLiteral("Failed to start %1.\n").arg(spec.compileProg), true);
            emit finished(false, -1, m_timer.elapsed());
            return false;
        }
        return true;
    }
    launchRun(spec);
    return true;
}

void CodeRunner::launchRun(const RunSpec &spec)
{
    m_inCompile = false;
    const QString cmdLine = spec.runProg + (spec.runArgs.isEmpty() ? QString() : QLatin1Char(' ') + spec.runArgs.join(QLatin1Char(' ')));
    emit started(cmdLine);
    emit output(QStringLiteral("[Running %1] $ %2\n").arg(spec.label, cmdLine), false);
    m_proc->setWorkingDirectory(spec.workDir);
    m_proc->start(spec.runProg, spec.runArgs);
    if (!m_proc->waitForStarted(3000)) {
        emit output(QStringLiteral("Failed to start %1.\n").arg(spec.runProg), true);
        emit finished(false, -1, m_timer.elapsed());
    }
}

void CodeRunner::stop()
{
    m_inCompile = false;
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        m_proc->kill();
        m_proc->waitForFinished(1500);
    }
}

bool CodeRunner::isRunning() const
{
    return m_proc && m_proc->state() != QProcess::NotRunning;
}

void CodeRunner::parseStderrDiagnostics(const QString &stderrText)
{
    if (m_currentFile.isEmpty() || stderrText.isEmpty()) return;
    QList<QJsonObject> items;
    const QString base = QFileInfo(m_currentFile).fileName();

    // GCC / Clang / Rust / Java: path:line:col: error|warning: msg
    static const QRegularExpression reGcc(
        QStringLiteral("^(.+?):(\\d+):(?:(\\d+):)?\\s*(fatal error|error|warning|note):\\s*(.+)$"));
    // Python traceback: File "...", line N
    static const QRegularExpression rePy(
        QStringLiteral("^\\s*File \"(.+?)\", line (\\d+)"));
    // Last non-empty Python exception line
    QString lastPyErr;
    int lastPyLine = 0;

    for (const QString &line : stderrText.split(QLatin1Char('\n'))) {
        if (const auto m = reGcc.match(line); m.hasMatch()) {
            const QString f = m.captured(1);
            if (!f.endsWith(base) && QFileInfo(f).canonicalFilePath() != QFileInfo(m_currentFile).canonicalFilePath())
                continue;
            const int l = m.captured(2).toInt();
            const int c = m.captured(3).isEmpty() ? 1 : m.captured(3).toInt();
            const QString kind = m.captured(4);
            const int sev = (kind == QStringLiteral("warning")) ? 2
                            : (kind == QStringLiteral("note"))  ? 3
                                                                : 1;
            items.append(makeDiag(l, c, sev, m.captured(5)));
            if (items.size() >= 100) break;
        } else if (const auto pm = rePy.match(line); pm.hasMatch()) {
            if (pm.captured(1).endsWith(base)) lastPyLine = pm.captured(2).toInt();
        } else if (lastPyLine > 0 && line.contains(QLatin1Char(':')) && !line.startsWith(QLatin1Char(' '))) {
            lastPyErr = line.trimmed();
        }
    }
    if (!lastPyErr.isEmpty() && lastPyLine > 0) items.append(makeDiag(lastPyLine, 1, 1, lastPyErr));
    if (!items.isEmpty()) emit diagnosticsParsed(m_currentFile, items);
}
