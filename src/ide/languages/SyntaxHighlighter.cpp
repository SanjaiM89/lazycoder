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

const QRegularExpression &typeRx() {
    static const QRegularExpression rx(QStringLiteral("\\b[A-Z][A-Za-z0-9_]*\\b"));
    return rx;
}

const QRegularExpression &functionRx() {
    static const QRegularExpression rx(QStringLiteral("\\b[A-Za-z_][A-Za-z0-9_]*(?=\\s*\\()"));
    return rx;
}

const QRegularExpression &stringRx() {
    static const QRegularExpression rx(
        QStringLiteral("(?:\"(?:\\\\.|[^\"\\\\])*\"|'(?:\\\\.|[^'\\\\])*')"));
    return rx;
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
    m_keyword.setFontWeight(QFont::Bold);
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
    // Comments and strings win over keywords, so they are collected first and
    // the identifier pass skips anything inside them. Previously every keyword
    // ran its own regex over the whole block.
    QVector<QPair<int, int>> spans; // comment/string ranges to protect
    spans.reserve(4);

    auto strings = stringRx().globalMatch(text);
    while (strings.hasNext()) {
        const auto match = strings.next();
        setFormat(match.capturedStart(), match.capturedLength(), m_string);
        spans.append({match.capturedStart(), match.capturedLength()});
    }

    if (!m_language.lineComment.isEmpty()) {
        const int commentStart = text.indexOf(m_language.lineComment);
        if (commentStart >= 0) {
            setFormat(commentStart, text.size() - commentStart, m_comment);
            spans.append({commentStart, text.size() - commentStart});
        }
    }

    if (!m_language.blockCommentStart.isEmpty() && !m_language.blockCommentEnd.isEmpty()) {
        int pos = 0;
        bool endsInsideComment = false;
        if (previousBlockState() == 1) {
            const int end = text.indexOf(m_language.blockCommentEnd, 0);
            if (end < 0) {
                if (!text.isEmpty()) {
                    setFormat(0, text.size(), m_comment);
                    spans.append({0, text.size()});
                }
                setCurrentBlockState(1);
                endsInsideComment = true;
            } else {
                const int length = end + m_language.blockCommentEnd.size();
                if (length > 0) {
                    setFormat(0, length, m_comment);
                    spans.append({0, length});
                }
                pos = length;
            }
        }
        int guard = 0;
        while (!endsInsideComment && pos <= text.size() && guard++ <= text.size() + 1) {
            const int start = text.indexOf(m_language.blockCommentStart, pos);
            if (start < 0) break;
            const int from = start + m_language.blockCommentStart.size();
            const int end = text.indexOf(m_language.blockCommentEnd, from);
            if (end < 0) {
                const int length = text.size() - start;
                if (length > 0) {
                    setFormat(start, length, m_comment);
                    spans.append({start, length});
                }
                setCurrentBlockState(1);
                endsInsideComment = true;
                break;
            }
            const int length = end + m_language.blockCommentEnd.size() - start;
            if (length > 0) {
                setFormat(start, length, m_comment);
                spans.append({start, length});
            }
            const int next = end + m_language.blockCommentEnd.size();
            if (next <= pos) break;
            pos = next;
        }
        if (!endsInsideComment) setCurrentBlockState(0);
    } else {
        setCurrentBlockState(0);
    }

    // Skip ranges already claimed by strings/comments.
    auto inProtected = [&spans](int position) {
        for (const auto &span : spans)
            if (position >= span.first && position < span.first + span.second) return true;
        return false;
    };

    // Single pass over identifiers: one regex, then a hash lookup, instead of
    // one compiled regex per keyword.
    auto identifiers = identifierRx().globalMatch(text);
    while (identifiers.hasNext()) {
        const auto match = identifiers.next();
        const int start = match.capturedStart();
        if (inProtected(start)) continue;
        const QString word = match.captured(0);
        if (m_keywordSet.contains(word.toLower())) {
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
        if (!inProtected(match.capturedStart()))
            setFormat(match.capturedStart(), match.capturedLength(), m_function);
    }
}
