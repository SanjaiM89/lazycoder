#pragma once

#include "ide/languages/LanguageRegistry.h"
#include <QRegularExpression>
#include <QSyntaxHighlighter>
#include <QSet>

// Qt's block-based rehighlighting keeps edits local to changed paragraphs. This
// lightweight backend provides useful lexical highlighting without requiring
// a language server; richer parser backends can implement the same ownership
// boundary later without changing CodeEditor.
class SyntaxHighlighter final : public QSyntaxHighlighter {
public:
    SyntaxHighlighter(QTextDocument *document, LanguageDefinition language);

    // Large-file mode: highlight only what the viewport needs instead of the
    // whole document. QSyntaxHighlighter::rehighlight() walks every block, which
    // profiling showed to be the single largest cost of opening a file.
    void setViewportLimited(bool on) { m_viewportLimited = on; }
    bool viewportLimited() const { return m_viewportLimited; }
    // Highlight [firstBlock, lastBlock] only. Cheap enough to call on scroll.
    void highlightRange(int firstBlock, int lastBlock);
    // Highlight the blocks a viewport currently covers, with a margin.
    void highlightVisible(int firstVisible, int visibleCount, int margin = 200);

protected:
    void highlightBlock(const QString &text) override;

private:
    // Every pattern is compiled once, in the constructor or as a function-local
    // static. Building these per block made each line cost one PCRE2 JIT
    // compile per keyword, which profiling showed dominating the load path.
    void rebuildKeywordMatchers();
    // Re-read the theme palette and recolour existing blocks.
    void applyThemeColors();
public:
    // Called by the editor when the active theme changes.
    void rehighlightFromTheme();
    // Actual highlighting pass; highlightBlock() bounds the scanned length.
    void highlightLine(const QString &text);

    LanguageDefinition m_language;
    QTextCharFormat m_keyword;
    QTextCharFormat m_string;
    QTextCharFormat m_comment;
    QTextCharFormat m_number;
    QTextCharFormat m_type;
    QTextCharFormat m_function;
    QTextCharFormat m_variable;
    QTextCharFormat m_constant;
    QTextCharFormat m_property;
    QTextCharFormat m_parameter;
    QTextCharFormat m_operator;
    QTextCharFormat m_punctuation;
    QTextCharFormat m_preprocessor;
    QTextCharFormat m_tag;
    QTextCharFormat m_attribute;
    QTextCharFormat m_builtin;
    QTextCharFormat m_escapeSequence;
    // Lower-cased keyword set for the fast path that tokenizes a line once and
    // looks identifiers up, instead of running one regex per keyword.
    QSet<QString> m_keywordSet;
    bool m_viewportLimited = false;
};
