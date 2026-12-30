#include "ide/languages/SyntaxHighlighter.h"
#include "ide/ui/Theme.h"
#include "ide/ui/ThemeManager.h"

#include <QRegularExpression>

namespace {

// One identifier per token, compiled once.
const QRegularExpression &identifierRx() {
    static const QRegularExpression rx(QStringLiteral("[A-Za-z_][A-Za-z0-9_]*"));
    return rx;
}

const QRegularExpression &numberRx() {
    static const QRegularExpression rx(
        QStringLiteral("\\b(?:0[xX][\\da-fA-F]+|0[bB][01]+|\\d+(?:\\.\\d+)?(?:[eE][+-]?\\d+)?)\\b"));
    return rx;
}

const QRegularExpression &functionRx() {
    static const QRegularExpression rx(QStringLiteral("\\b[A-Za-z_][A-Za-z0-9_]*(?=\\s*\\()"));
    return rx;
}

const QSet<QString> &builtinTypes() {
    static const QSet<QString> types = {
        QStringLiteral("auto"), QStringLiteral("bool"), QStringLiteral("char"),
        QStringLiteral("char8_t"), QStringLiteral("char16_t"), QStringLiteral("char32_t"),
        QStringLiteral("double"), QStringLiteral("float"), QStringLiteral("int"),
        QStringLiteral("long"), QStringLiteral("short"), QStringLiteral("signed"),
        QStringLiteral("unsigned"), QStringLiteral("void"), QStringLiteral("wchar_t"),
        QStringLiteral("size_t"), QStringLiteral("ssize_t"), QStringLiteral("int8_t"),
        QStringLiteral("int16_t"), QStringLiteral("int32_t"), QStringLiteral("int64_t"),
        QStringLiteral("uint8_t"), QStringLiteral("uint16_t"), QStringLiteral("uint32_t"),
        QStringLiteral("uint64_t"), QStringLiteral("intptr_t"), QStringLiteral("uintptr_t"),
        QStringLiteral("nullptr_t")
    };
    return types;
}

const QSet<QString> &literalWords() {
    static const QSet<QString> words = {
        QStringLiteral("true"), QStringLiteral("false"), QStringLiteral("nullptr"),
        QStringLiteral("NULL"), QStringLiteral("None"), QStringLiteral("True"),
        QStringLiteral("False")
    };
    return words;
}

bool isAllCapsConstant(const QString &word) {
    if (word.size() < 2) return false;
    bool hasUpper = false;
    for (const QChar ch : word) {
        if (ch.isLower()) return false;
        if (ch.isUpper()) hasUpper = true;
        else if (!ch.isDigit() && ch != QLatin1Char('_')) return false;
    }
    return hasUpper;
}

bool isCFamily(const LanguageDefinition &language) {
    const QString id = language.id.toLower();
    return id == QStringLiteral("cpp") || id == QStringLiteral("c++") || id == QStringLiteral("c")
        || id == QStringLiteral("cuda") || id == QStringLiteral("objc")
        || id == QStringLiteral("objective-c") || id == QStringLiteral("objective-cpp");
}

} // namespace

SyntaxHighlighter::SyntaxHighlighter(QTextDocument *document, LanguageDefinition language)
    : QSyntaxHighlighter(document), m_language(std::move(language)) {
    applyThemeColors();
    rebuildKeywordMatchers();
}

// Pull the syntax palette from the active theme. Called on construction and
// again whenever the theme changes, so switching theme recolours the editor
// without touching the document.
void SyntaxHighlighter::applyThemeColors() {
    const ThemeManager &theme = ThemeManager::instance();
    const auto c = [&theme](const QString &key) { return theme.color(key); };

    m_keyword.setForeground(c(ThemeKeys::keyword));
    m_keyword.setFontWeight(QFont::Normal);
    m_string.setForeground(c(ThemeKeys::string));
    m_comment.setForeground(c(ThemeKeys::comment));
    m_number.setForeground(c(ThemeKeys::number));
    m_type.setForeground(c(ThemeKeys::type));
    m_function.setForeground(c(ThemeKeys::function));
    m_variable.setForeground(c(ThemeKeys::variable));
    m_constant.setForeground(c(ThemeKeys::constant));
    m_property.setForeground(c(ThemeKeys::property));
    m_parameter.setForeground(c(ThemeKeys::parameter));
    m_operator.setForeground(c(ThemeKeys::operator_));
    m_punctuation.setForeground(c(ThemeKeys::punctuation));
    m_preprocessor.setForeground(c(ThemeKeys::preprocessor));
    m_tag.setForeground(c(ThemeKeys::tag));
    m_attribute.setForeground(c(ThemeKeys::attribute));
    m_builtin.setForeground(c(ThemeKeys::builtin));
    m_escapeSequence.setForeground(c(ThemeKeys::escapeSequence));

    // Re-run so existing blocks pick the new colours up. Only blocks that are
    // actually present are touched, so this stays cheap on large files (the
    // viewport-limited path is unaffected: those blocks re-highlight lazily).
    if (document()) rehighlight();
}

void SyntaxHighlighter::rehighlightFromTheme() {
    applyThemeColors();
}

void SyntaxHighlighter::rebuildKeywordMatchers() {
    m_keywordSet.clear();
    m_keywordSet.reserve(m_language.keywords.size());
    for (const QString &word : m_language.keywords) m_keywordSet.insert(word.toLower());
}

void SyntaxHighlighter::highlightRange(int firstBlock, int lastBlock) {
    if (!document() || m_viewportLimited) return;
    QTextBlock block = document()->findBlockByNumber(qMax(0, firstBlock));
    const int last = lastBlock;
    while (block.isValid() && block.blockNumber() <= last) {
        highlightBlock(block.text());
        QTextBlock next = block.next();
        // Formatting a block invalidates layout, so re-resolve positionally.
        if (next.position() <= block.position() && block != document()->lastBlock()) break;
        block = next;
    }
}

void SyntaxHighlighter::highlightVisible(int firstVisible, int visibleCount, int margin) {
    if (!document()) return;
    const int total = document()->blockCount();
    const int first = qBound(0, firstVisible - margin, qMax(0, total - 1));
    const int last = qBound(first, firstVisible + visibleCount + margin, qMax(0, total - 1));
    highlightRange(first, last);
}

void SyntaxHighlighter::highlightBlock(const QString &text) {
    // A single very long line makes every regex pass over the whole line, so a
    // 200k-character line cost ~70ms per keystroke. Truncating the scanned
    // region keeps typing responsive; the visible tail still renders as plain
    // text rather than freezing the editor.
    static constexpr int kMaxScanChars = 4096;
    if (text.size() <= kMaxScanChars) {
        highlightLine(text);
        return;
    }
    highlightLine(text.left(kMaxScanChars));
}

void SyntaxHighlighter::highlightLine(const QString &text) {
    // Uninstalled/plain-text files stay visually plain until a language
    // extension contributes syntax metadata.
    if (m_language.id.isEmpty()) {
        setCurrentBlockState(0);
        return;
    }

    // Comments and strings win over keywords, so scan them first in one pass
    // and let every later pass skip their ranges. A scanner (instead of
    // independent regexes) keeps comment markers inside strings and string
    // markers inside comments from corrupting the rest of the line.
    QVector<QPair<int, int>> spans; // comment/string/preprocessor ranges to protect
    spans.reserve(6);

    const QString lineComment = m_language.lineComment;
    const QString blockStart = m_language.blockCommentStart;
    const QString blockEnd = m_language.blockCommentEnd;
    bool inBlockComment = previousBlockState() == 1;

    auto matchesAt = [&text](int pos, const QString &needle) {
        if (pos + needle.size() > text.size()) return false;
        for (int k = 0; k < needle.size(); ++k)
            if (text.at(pos + k) != needle.at(k)) return false;
        return true;
    };

    auto formatEscapes = [this, &text](int start, int end) {
        for (int k = start; k < end - 1; ++k) {
            if (text.at(k) != QLatin1Char('\\')) continue;
            const QChar next = text.at(k + 1);
            int len = 2;
            if (next == QLatin1Char('x')) {
                int digits = 0;
                while (k + 2 + digits < end && digits < 2) {
                    const QChar c = text.at(k + 2 + digits).toLower();
                    if (!c.isDigit() && (c < QLatin1Char('a') || c > QLatin1Char('f'))) break;
                    ++digits;
                }
                len = 2 + digits;
            } else if (next == QLatin1Char('u') || next == QLatin1Char('U')) {
                const int want = next == QLatin1Char('u') ? 4 : 8;
                int digits = 0;
                while (k + 2 + digits < end && digits < want) {
                    const QChar c = text.at(k + 2 + digits).toLower();
                    if (!c.isDigit() && (c < QLatin1Char('a') || c > QLatin1Char('f'))) break;
                    ++digits;
                }
                len = 2 + digits;
            }
            setFormat(k, len, m_escapeSequence);
            k += len - 1;
        }
    };

    int i = 0;
    while (i < text.size()) {
        if (inBlockComment) {
            if (blockEnd.isEmpty()) {
                setFormat(i, text.size() - i, m_comment);
                spans.append({i, text.size() - i});
                i = text.size();
                break;
            }
            const int end = text.indexOf(blockEnd, i);
            if (end < 0) {
                setFormat(i, text.size() - i, m_comment);
                spans.append({i, text.size() - i});
                i = text.size();
                break;
            }
            const int len = end + blockEnd.size() - i;
            setFormat(i, len, m_comment);
            spans.append({i, len});
            i += len;
            inBlockComment = false;
            continue;
        }
        if (!lineComment.isEmpty() && matchesAt(i, lineComment)) {
            setFormat(i, text.size() - i, m_comment);
            spans.append({i, text.size() - i});
            break;
        }
        if (!blockStart.isEmpty() && !blockEnd.isEmpty() && matchesAt(i, blockStart)) {
            const int end = text.indexOf(blockEnd, i + blockStart.size());
            if (end < 0) {
                setFormat(i, text.size() - i, m_comment);
                spans.append({i, text.size() - i});
                inBlockComment = true;
                break;
            }
            const int len = end + blockEnd.size() - i;
            setFormat(i, len, m_comment);
            spans.append({i, len});
            i += len;
            continue;
        }
        const QChar ch = text.at(i);
        if (ch == QLatin1Char('\'') && i > 0 && text.at(i - 1).isDigit()) {
            // C++14 digit separator (1'000'000), not a character literal.
            ++i;
            continue;
        }
        if (ch == QLatin1Char('"') || ch == QLatin1Char('\'') || ch == QLatin1Char('`')) {
            int j = i + 1;
            while (j < text.size()) {
                if (text.at(j) == QLatin1Char('\\') && j + 1 < text.size()) {
                    j += 2;
                    continue;
                }
                if (text.at(j) == ch) {
                    ++j;
                    break;
                }
                ++j;
            }
            const int end = qMin(j, text.size());
            setFormat(i, end - i, m_string);
            formatEscapes(i, end);
            spans.append({i, end - i});
            i = end;
            continue;
        }
        ++i;
    }
    setCurrentBlockState(inBlockComment ? 1 : 0);

    auto inProtected = [&spans](int position) {
        for (const auto &span : spans)
            if (position >= span.first && position < span.first + span.second) return true;
        return false;
    };

    // Preprocessor directives (C/C++ family): colour the directive itself and
    // the angle-bracket header path of #include like VS Code, while keeping
    // keywords inside directives from overwriting the directive colour.
    if (isCFamily(m_language)) {
        int p = 0;
        while (p < text.size() && text.at(p).isSpace()) ++p;
        if (p < text.size() && text.at(p) == QLatin1Char('#') && !inProtected(p)) {
            int d = p + 1;
            while (d < text.size() && text.at(d).isSpace()) ++d;
            int nameEnd = d;
            while (nameEnd < text.size()
                   && (text.at(nameEnd).isLetterOrNumber() || text.at(nameEnd) == QLatin1Char('_'))) {
                ++nameEnd;
            }
            if (nameEnd > d) {
                setFormat(p, nameEnd - p, m_preprocessor);
                spans.append({p, nameEnd - p});
                if (text.mid(d, nameEnd - d) == QStringLiteral("include")) {
                    int lt = nameEnd;
                    while (lt < text.size() && text.at(lt).isSpace()) ++lt;
                    if (lt < text.size() && text.at(lt) == QLatin1Char('<')) {
                        const int gt = text.indexOf(QLatin1Char('>'), lt + 1);
                        if (gt > lt) {
                            setFormat(lt, gt - lt + 1, m_string);
                            spans.append({lt, gt - lt + 1});
                        }
                    }
                }
            }
        }
    }

    // Single pass over identifiers: one regex, then hash lookups, instead of
    // one compiled regex per keyword.
    auto identifiers = identifierRx().globalMatch(text);
    while (identifiers.hasNext()) {
        const auto match = identifiers.next();
        const int start = match.capturedStart();
        if (inProtected(start)) continue;
        const QString word = match.captured(0);
        const QString lower = word.toLower();
        if (literalWords().contains(word) || isAllCapsConstant(word)) {
            setFormat(start, match.capturedLength(), m_constant);
            continue;
        }
        if (builtinTypes().contains(lower)) {
            setFormat(start, match.capturedLength(), m_builtin);
            continue;
        }
        if (m_keywordSet.contains(lower)) {
            setFormat(start, match.capturedLength(), m_keyword);
            continue;
        }
        if (!word.isEmpty() && word.at(0).isUpper())
            setFormat(start, match.capturedLength(), m_type);
    }

    auto numbers = numberRx().globalMatch(text);
    while (numbers.hasNext()) {
        const auto match = numbers.next();
        if (!inProtected(match.capturedStart()))
            setFormat(match.capturedStart(), match.capturedLength(), m_number);
    }

    auto functions = functionRx().globalMatch(text);
    while (functions.hasNext()) {
        const auto match = functions.next();
        const int start = match.capturedStart();
        if (inProtected(start)) continue;
        const QString word = match.captured(0);
        const QString lower = word.toLower();
        // Control keywords, builtin types, literals and types (constructors)
        // keep their own colour; only real function/method names get function.
        if (m_keywordSet.contains(lower) || builtinTypes().contains(lower)
            || literalWords().contains(word) || isAllCapsConstant(word))
            continue;
        if (!word.isEmpty() && word.at(0).isUpper()) continue;
        setFormat(start, match.capturedLength(), m_function);
    }
}
