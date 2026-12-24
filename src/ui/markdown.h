// Markdown to QTextDocument, built with QTextCursor and character formats -
// no HTML is generated or parsed. Handles streaming partial input.
#pragma once

#include "core/theme.h"

#include <QString>
#include <QTextCharFormat>
#include <QHash>
#include <QStringList>
#include <QTextFormat>

class QTextDocument;
class QTextCursor;

namespace lazycoder {

// Block property that holds the source of a fenced code block. It is set on
// the language header block so the view can copy the code on click.
constexpr int CodeBlockProperty = QTextFormat::UserProperty + 1;

class MarkdownRenderer {
public:
  explicit MarkdownRenderer(const Theme &theme, int baseSize = 14, int paragraphGap = 7);

  void render(QTextDocument *document, const QString &markdown);

private:
  void flushParagraph(QTextDocument *document, QStringList &paragraph);
  void addBlock(QTextDocument *document, const QString &text, const QTextBlockFormat &format);
  void addInline(QTextCursor &cursor, const QString &text, const QTextCharFormat &base);
  QTextCharFormat baseFormat() const;

  Theme theme_; // by value: binding a reference to a caller's temporary Theme dangles
  int baseSize_ = 14;
  int paragraphGap_ = 7;
  QHash<QString, QString> refs_;
};

} // namespace lazycoder
