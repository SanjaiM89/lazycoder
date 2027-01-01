#include "ide/lsp/BuiltInDiagnostics.h"

#include "ide/core/ChildEnv.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QVector>

namespace {

QJsonObject makeDiagnostic(int line1, int col1, int severity, const QString &message,
                           const QString &source = QStringLiteral("analyzer"))
{
    const int l = qMax(0, line1 - 1);
    const int c = qMax(0, col1 - 1);
    QJsonObject pos{{QStringLiteral("line"), l}, {QStringLiteral("character"), c}};
    QJsonObject range{{QStringLiteral("start"), pos}, {QStringLiteral("end"), pos}};
    return QJsonObject{
        {QStringLiteral("range"), range},
        {QStringLiteral("severity"), severity},
        {QStringLiteral("message"), message.trimmed()},
        {QStringLiteral("source"), source},
    };
}

QString findAnyTool(const QStringList &names)
{
    for (const QString &n : names) {
        const QString p = QStandardPaths::findExecutable(n);
        if (!p.isEmpty()) return p;
    }
    return {};
}

bool isCLikeSuffix(const QString &sfx)
{
    static const QStringList list{
        QStringLiteral("c"),   QStringLiteral("cc"),  QStringLiteral("cpp"), QStringLiteral("cxx"),
        QStringLiteral("h"),   QStringLiteral("hh"),  QStringLiteral("hpp"), QStringLiteral("hxx"),
        QStringLiteral("js"),  QStringLiteral("mjs"), QStringLiteral("cjs"), QStringLiteral("jsx"),
        QStringLiteral("ts"),  QStringLiteral("mts"), QStringLiteral("cts"), QStringLiteral("tsx"),
        QStringLiteral("java"),QStringLiteral("go"),  QStringLiteral("rs"),  QStringLiteral("cs"),
        QStringLiteral("kt"),  QStringLiteral("swift"),QStringLiteral("php"),QStringLiteral("css"),
        QStringLiteral("scss"),QStringLiteral("less")};
    return list.contains(sfx);
}

bool isHashCommentSuffix(const QString &sfx)
{
    static const QStringList list{
        QStringLiteral("py"), QStringLiteral("pyw"), QStringLiteral("sh"), QStringLiteral("bash"),
        QStringLiteral("zsh"),QStringLiteral("rb"),  QStringLiteral("pl"), QStringLiteral("toml"),
        QStringLiteral("yaml"),QStringLiteral("yml")};
    return list.contains(sfx);
}

bool matchingBracket(QChar open, QChar close)
{
    return (open == QLatin1Char('(') && close == QLatin1Char(')'))
        || (open == QLatin1Char('[') && close == QLatin1Char(']'))
        || (open == QLatin1Char('{') && close == QLatin1Char('}'));
}

QChar expectedClose(QChar open)
{
    if (open == QLatin1Char('(')) return QLatin1Char(')');
    if (open == QLatin1Char('[')) return QLatin1Char(']');
    return QLatin1Char('}');
}

} // namespace

BuiltInDiagnostics::BuiltInDiagnostics(QObject *parent) : QObject(parent) {}

BuiltInDiagnostics::~BuiltInDiagnostics()
{
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        m_proc->kill();
        m_proc->waitForFinished(500);
    }
}

QList<QJsonObject> BuiltInDiagnostics::analyzeStatic(const QString &filePath, const QString &text)
{
    QList<QJsonObject> out;
    if (text.size() > 2 * 1024 * 1024) return out;
    const QString sfx = QFileInfo(filePath).suffix().toLower();

    // JSON exact validation.
    if (sfx == QStringLiteral("json")) {
        QJsonParseError err;
        QJsonDocument::fromJson(text.toUtf8(), &err);
        if (err.error != QJsonParseError::NoError) {
            int line = 1, col = 1;
            const int lim = qBound(0, err.offset, text.size());
            for (int i = 0; i < lim; ++i) {
                if (text.at(i) == QLatin1Char('\n')) {
                    ++line;
                    col = 1;
                } else {
                    ++col;
                }
            }
            out.append(makeDiagnostic(line, col, 1, err.errorString(), QStringLiteral("json")));
        }
        return out;
    }

    const bool cLike = isCLikeSuffix(sfx);
    const bool hashComment = isHashCommentSuffix(sfx);
    const bool isPython = (sfx == QStringLiteral("py") || sfx == QStringLiteral("pyw"));
    if (!cLike && !hashComment) return out;

    const bool isJsLike = (sfx == QStringLiteral("js") || sfx == QStringLiteral("mjs")
                           || sfx == QStringLiteral("cjs") || sfx == QStringLiteral("jsx")
                           || sfx == QStringLiteral("ts") || sfx == QStringLiteral("mts")
                           || sfx == QStringLiteral("cts") || sfx == QStringLiteral("tsx"));

    // Helper: after which previous non-space character can '/' start a JS regex literal?
    auto canStartRegexAfter = [&](qsizetype pos) -> bool {
        qsizetype j = pos - 1;
        while (j >= 0 && text.at(j).isSpace() && text.at(j) != QLatin1Char('\n')) --j;
        if (j < 0 || text.at(j) == QLatin1Char('\n')) return true;
        const QChar prev = text.at(j);
        static const QString regexPrev = QStringLiteral("(=,:;[!?&|{}~^+-*%<>");
        if (regexPrev.contains(prev)) return true;
        if (prev.isLetterOrNumber() || prev == QLatin1Char('_')) {
            qsizetype start = j;
            while (start > 0 && (text.at(start - 1).isLetterOrNumber() || text.at(start - 1) == QLatin1Char('_')))
                --start;
            const QString word = text.mid(start, j - start + 1);
            static const QStringList kRegexKeywords{
                QStringLiteral("return"), QStringLiteral("case"), QStringLiteral("throw"),
                QStringLiteral("typeof"), QStringLiteral("void"), QStringLiteral("delete"),
                QStringLiteral("new"),    QStringLiteral("in"),   QStringLiteral("of"),
                QStringLiteral("yield"),  QStringLiteral("await"),QStringLiteral("else")};
            return kRegexKeywords.contains(word);
        }
        return false;
    };

    // Bracket/string/comment balance check.
    struct Frame {
        QChar ch;
        int line = 1;
        int col = 1;
    };
    QVector<Frame> stack;
    bool inLineComment = false;
    bool inBlockComment = false;
    bool inRegex = false;
    bool inRegexCharClass = false;
    int blockCommentLine = 1, blockCommentCol = 1;
    QChar quote;
    bool inTripleQuote = false;
    int quoteLine = 1, quoteCol = 1;
    int line = 1, col = 1;

    for (qsizetype i = 0; i < text.size() && out.size() < 40; ++i) {
        const QChar c = text.at(i);
        const QChar next = (i + 1 < text.size()) ? text.at(i + 1) : QChar();

        if (c == QLatin1Char('\n')) {
            if (inRegex) {
                inRegex = false;
                inRegexCharClass = false;
            }
            if (!quote.isNull() && !inTripleQuote && sfx != QStringLiteral("go")) {
                // Single-line string left open at EOL (skip shell/multiline templates).
                if (quote != QLatin1Char('`') && !isHashCommentSuffix(sfx)) {
                    out.append(makeDiagnostic(quoteLine, quoteCol, 1,
                                              QStringLiteral("Unterminated string literal")));
                    quote = QChar();
                } else if (isPython) {
                    out.append(makeDiagnostic(quoteLine, quoteCol, 1,
                                              QStringLiteral("Unterminated string literal")));
                    quote = QChar();
                }
            }
            inLineComment = false;
            ++line;
            col = 1;
            continue;
        }

        if (inLineComment) {
            ++col;
            continue;
        }
        if (inRegex) {
            if (c == QLatin1Char('\\') && i + 1 < text.size()) {
                ++i;
                col += 2;
                continue;
            }
            if (c == QLatin1Char('[')) inRegexCharClass = true;
            else if (c == QLatin1Char(']')) inRegexCharClass = false;
            else if (c == QLatin1Char('/') && !inRegexCharClass) inRegex = false;
            ++col;
            continue;
        }
        if (inBlockComment) {
            if (c == QLatin1Char('*') && next == QLatin1Char('/')) {
                inBlockComment = false;
                ++i;
                col += 2;
            } else {
                ++col;
            }
            continue;
        }
        if (!quote.isNull()) {
            if (c == QLatin1Char('\\') && i + 1 < text.size()) {
                ++i;
                col += 2;
                continue;
            }
            if (inTripleQuote && c == quote && next == quote && i + 2 < text.size()
                && text.at(i + 2) == quote) {
                quote = QChar();
                inTripleQuote = false;
                i += 2;
                col += 3;
                continue;
            }
            if (!inTripleQuote && c == quote) {
                quote = QChar();
            }
            ++col;
            continue;
        }

        if (cLike && c == QLatin1Char('/') && next == QLatin1Char('/')) {
            inLineComment = true;
            ++i;
            col += 2;
            continue;
        }
        if (cLike && c == QLatin1Char('/') && next == QLatin1Char('*')) {
            inBlockComment = true;
            blockCommentLine = line;
            blockCommentCol = col;
            ++i;
            col += 2;
            continue;
        }
        if (isJsLike && c == QLatin1Char('/') && next != QLatin1Char('/') && next != QLatin1Char('*')
            && canStartRegexAfter(i)) {
            inRegex = true;
            inRegexCharClass = false;
            ++col;
            continue;
        }
        if (hashComment && c == QLatin1Char('#')) {
            inLineComment = true;
            ++col;
            continue;
        }
        if (c == QLatin1Char('"') || (c == QLatin1Char('\'') && sfx != QStringLiteral("rs"))
            || (c == QLatin1Char('`') && (sfx == QStringLiteral("js") || sfx == QStringLiteral("ts")
                                          || sfx == QStringLiteral("jsx") || sfx == QStringLiteral("tsx")
                                          || sfx == QStringLiteral("go")))) {
            quote = c;
            quoteLine = line;
            quoteCol = col;
            inTripleQuote = isPython && next == c && i + 2 < text.size() && text.at(i + 2) == c;
            if (inTripleQuote) {
                i += 2;
                col += 3;
                continue;
            }
            ++col;
            continue;
        }

        if (c == QLatin1Char('(') || c == QLatin1Char('[') || c == QLatin1Char('{')) {
            stack.append(Frame{c, line, col});
        } else if (c == QLatin1Char(')') || c == QLatin1Char(']') || c == QLatin1Char('}')) {
            if (stack.isEmpty()) {
                out.append(makeDiagnostic(line, col, 1,
                                          QStringLiteral("Unmatched closing '%1'").arg(c)));
            } else if (!matchingBracket(stack.last().ch, c)) {
                const Frame open = stack.takeLast();
                out.append(makeDiagnostic(line, col, 1,
                                          QStringLiteral("Mismatched bracket: expected '%1' for '%2' (line %3), found '%4'")
                                              .arg(expectedClose(open.ch))
                                              .arg(open.ch)
                                              .arg(open.line)
                                              .arg(c)));
            } else {
                stack.removeLast();
            }
        }
        ++col;
    }

    if (inBlockComment) {
        out.append(makeDiagnostic(blockCommentLine, blockCommentCol, 1,
                                  QStringLiteral("Unterminated block comment '/*'")));
    }
    if (!quote.isNull()) {
        out.append(makeDiagnostic(quoteLine, quoteCol, 1,
                                  QStringLiteral("Unterminated string literal")));
    }
    for (int k = stack.size() - 1; k >= 0 && out.size() < 40; --k) {
        out.append(makeDiagnostic(stack[k].line, stack[k].col, 1,
                                  QStringLiteral("Unclosed '%1' (expected '%2')")
                                      .arg(stack[k].ch)
                                      .arg(expectedClose(stack[k].ch))));
    }

    // Basic Python structural checks (missing ':' and mixed tabs/spaces).
    if (isPython) {
        static const QRegularExpression pyHeader(
            QStringLiteral("^\\s*(?:async\\s+def|def|class|if|elif|else|for|while|try|except|finally|with)\\b"));
        const QStringList lines = text.split(QLatin1Char('\n'));
        bool hasTabIndent = false, hasSpaceIndent = false;
        for (int idx = 0; idx < lines.size() && out.size() < 60; ++idx) {
            const QString &ln = lines.at(idx);
            if (ln.startsWith(QLatin1Char('\t'))) hasTabIndent = true;
            else if (ln.startsWith(QStringLiteral("    "))) hasSpaceIndent = true;
            if (hasTabIndent && hasSpaceIndent) {
                out.append(makeDiagnostic(idx + 1, 1, 2,
                                          QStringLiteral("Mixed tabs and spaces in indentation"),
                                          QStringLiteral("python")));
                hasTabIndent = false;
            }
            if (pyHeader.match(ln).hasMatch()) {
                QString stripped = ln;
                const int hash = stripped.indexOf(QLatin1Char('#'));
                if (hash >= 0) stripped = stripped.left(hash);
                stripped = stripped.trimmed();
                if (!stripped.isEmpty() && !stripped.endsWith(QLatin1Char(':'))
                    && !stripped.endsWith(QLatin1Char('\\')) && !stripped.endsWith(QLatin1Char('('))
                    && !stripped.endsWith(QLatin1Char(','))) {
                    // Only flag single-line headers whose parens balance.
                    if (stripped.count(QLatin1Char('(')) == stripped.count(QLatin1Char(')'))) {
                        out.append(makeDiagnostic(idx + 1, int(ln.size()), 1,
                                                  QStringLiteral("Expected ':' at end of statement"),
                                                  QStringLiteral("python")));
                    }
                }
            }
        }
    }
    return out;
}

void BuiltInDiagnostics::analyzeFile(const QString &filePath, const QString &text, bool runToolCheck)
{
    if (filePath.isEmpty()) return;
    const QList<QJsonObject> staticItems = analyzeStatic(filePath, text);
    emit diagnosticsReady(filePath, staticItems);
    if (runToolCheck && QFileInfo::exists(filePath)) {
        runExternalCheck(filePath, staticItems);
    }
}

void BuiltInDiagnostics::runExternalCheck(const QString &filePath,
                                          const QList<QJsonObject> &staticItems)
{
    const quint64 gen = ++m_generation;
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        m_proc->kill();
        m_proc->waitForFinished(300);
    }

    const QString sfx = QFileInfo(filePath).suffix().toLower();
    QString prog;
    QStringList args;
    QString toolKind;

    if (sfx == QStringLiteral("c")) {
        prog = findAnyTool({QStringLiteral("gcc"), QStringLiteral("clang")});
        args = {QStringLiteral("-fsyntax-only"), QStringLiteral("-Wall"), QStringLiteral("-Wextra"), filePath};
        toolKind = QStringLiteral("gcc");
    } else if (sfx == QStringLiteral("cpp") || sfx == QStringLiteral("cc") || sfx == QStringLiteral("cxx")) {
        prog = findAnyTool({QStringLiteral("g++"), QStringLiteral("clang++")});
        args = {QStringLiteral("-fsyntax-only"), QStringLiteral("-std=c++20"),
                QStringLiteral("-Wall"), QStringLiteral("-Wextra"), filePath};
        toolKind = QStringLiteral("gcc");
    } else if (sfx == QStringLiteral("py") || sfx == QStringLiteral("pyw")) {
        prog = findAnyTool({QStringLiteral("python3"), QStringLiteral("python")});
        args = {QStringLiteral("-c"),
                QStringLiteral("import ast,sys; ast.parse(open(sys.argv[1],'rb').read(), sys.argv[1])"),
                filePath};
        toolKind = QStringLiteral("python");
    } else if (sfx == QStringLiteral("js") || sfx == QStringLiteral("mjs") || sfx == QStringLiteral("cjs")) {
        prog = findAnyTool({QStringLiteral("node")});
        args = {QStringLiteral("--check"), filePath};
        toolKind = QStringLiteral("node");
    } else if (sfx == QStringLiteral("sh") || sfx == QStringLiteral("bash")) {
        prog = findAnyTool({QStringLiteral("bash"), QStringLiteral("sh")});
        args = {QStringLiteral("-n"), filePath};
        toolKind = QStringLiteral("sh");
    } else if (sfx == QStringLiteral("go")) {
        prog = findAnyTool({QStringLiteral("gofmt")});
        args = {QStringLiteral("-e"), filePath};
        toolKind = QStringLiteral("gcc");
    } else if (sfx == QStringLiteral("rs")) {
        prog = findAnyTool({QStringLiteral("rustc")});
        args = {QStringLiteral("--emit=metadata"), QStringLiteral("-o"), QStringLiteral("/dev/null"), filePath};
        toolKind = QStringLiteral("gcc");
    } else if (sfx == QStringLiteral("java")) {
        prog = findAnyTool({QStringLiteral("javac")});
        args = {QStringLiteral("-d"), QDir::tempPath(), QStringLiteral("-Xlint:all"), filePath};
        toolKind = QStringLiteral("gcc");
    }

    if (prog.isEmpty()) return;

    auto *proc = new QProcess(this);
    m_proc = proc;
    proc->setProcessEnvironment(ChildEnv::sanitized());
    proc->setWorkingDirectory(QFileInfo(filePath).absolutePath());
    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, proc, gen, filePath, toolKind, staticItems](int code, QProcess::ExitStatus) {
                const QString errText = QString::fromUtf8(proc->readAllStandardError());
                proc->deleteLater();
                if (gen != m_generation) return;
                QList<QJsonObject> toolItems = parseToolOutput(filePath, toolKind, errText);
                if (!toolItems.isEmpty()) {
                    emit diagnosticsReady(filePath, toolItems);
                } else if (code == 0 && !staticItems.isEmpty()) {
                    // Compiler succeeded: keep empty (avoid false positives from static heuristic).
                    emit diagnosticsReady(filePath, {});
                }
            });
    proc->start(prog, args);
}

QList<QJsonObject> BuiltInDiagnostics::parseToolOutput(const QString &filePath,
                                                       const QString &toolKind,
                                                       const QString &stderrText) const
{
    QList<QJsonObject> items;
    if (stderrText.isEmpty()) return items;
    const QString base = QFileInfo(filePath).fileName();

    if (toolKind == QStringLiteral("gcc")) {
        static const QRegularExpression re(
            QStringLiteral("^(.+?):(\\d+):(?:(\\d+):)?\\s*(fatal error|error|warning|note):\\s*(.+)$"));
        for (const QString &line : stderrText.split(QLatin1Char('\n'))) {
            const auto m = re.match(line);
            if (!m.hasMatch()) continue;
            if (!m.captured(1).endsWith(base)) continue;
            const QString kind = m.captured(4);
            if (kind == QStringLiteral("note")) continue;
            const int sev = (kind == QStringLiteral("warning")) ? 2 : 1;
            items.append(makeDiagnostic(m.captured(2).toInt(),
                                        m.captured(3).isEmpty() ? 1 : m.captured(3).toInt(),
                                        sev, m.captured(5), QStringLiteral("compiler")));
            if (items.size() >= 100) break;
        }
        return items;
    }

    if (toolKind == QStringLiteral("python")) {
        static const QRegularExpression reLine(QStringLiteral("line (\\d+)"));
        int ln = 1;
        QString msg;
        for (const QString &line : stderrText.split(QLatin1Char('\n'))) {
            if (const auto m = reLine.match(line); m.hasMatch() && line.contains(base))
                ln = m.captured(1).toInt();
            if (line.contains(QStringLiteral("SyntaxError:")) || line.contains(QStringLiteral("IndentationError:"))
                || line.contains(QStringLiteral("TabError:"))) {
                msg = line.trimmed();
            }
        }
        if (!msg.isEmpty()) items.append(makeDiagnostic(ln, 1, 1, msg, QStringLiteral("python")));
        return items;
    }

    if (toolKind == QStringLiteral("node")) {
        static const QRegularExpression reLine(QStringLiteral(":(\\d+)$"));
        int ln = 1;
        QString msg;
        for (const QString &line : stderrText.split(QLatin1Char('\n'))) {
            if (line.contains(base)) {
                if (const auto m = reLine.match(line.trimmed()); m.hasMatch())
                    ln = m.captured(1).toInt();
            } else if (line.contains(QStringLiteral("SyntaxError:"))) {
                msg = line.trimmed();
            }
        }
        if (!msg.isEmpty()) items.append(makeDiagnostic(ln, 1, 1, msg, QStringLiteral("node")));
        return items;
    }

    if (toolKind == QStringLiteral("sh")) {
        static const QRegularExpression re(QStringLiteral("line (\\d+):\\s*(.+)$"));
        for (const QString &line : stderrText.split(QLatin1Char('\n'))) {
            const auto m = re.match(line);
            if (!m.hasMatch()) continue;
            items.append(makeDiagnostic(m.captured(1).toInt(), 1, 1, m.captured(2), QStringLiteral("shell")));
            if (items.size() >= 50) break;
        }
        return items;
    }

    return items;
}
