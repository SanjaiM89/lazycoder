#include <QFontInfo>
#include "ui/markdown.h"

#include <QCoreApplication>
#include <QImage>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextImageFormat>
#include <QTextBlockFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextOption>

namespace lazycoder {

namespace {

bool isFence(const QString &line)
{
  const QString trimmed = line.trimmed();
  return trimmed.startsWith(QStringLiteral("```")) || trimmed.startsWith(QStringLiteral("~~~"));
}

QString fenceLanguage(const QString &line)
{
  return line.trimmed().mid(3).trimmed();
}

// Remote images (`![alt](https://…)`) load asynchronously into a shared
// cache, the way the Electron build loads <img loading="lazy">. Fragments
// reference the URL as the image name; once the bytes arrive the document
// resource is added and the view repaints with the real image.
struct RemoteImageCache {
  QHash<QString, QImage> images;
  QSet<QString> pending;
  QNetworkAccessManager *manager = nullptr;
};

RemoteImageCache &remoteImages()
{
  static RemoteImageCache cache;
  return cache;
}

bool isSafeHref(const QString &dest)
{
  const QString url = dest.trimmed();
  return url.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)
      || url.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)
      || url.startsWith(QStringLiteral("mailto:"), Qt::CaseInsensitive)
      || url.startsWith(QStringLiteral("file://"), Qt::CaseInsensitive)
      || url.startsWith(QLatin1Char('/')) || url.startsWith(QStringLiteral("./"))
      || url.startsWith(QStringLiteral("../"));
}

bool isSafeImageSrc(const QString &dest)
{
  const QString url = dest.trimmed();
  return url.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)
      || url.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive);
}

void fetchRemoteImage(const QString &url, QTextDocument *document)
{
  RemoteImageCache &cache = remoteImages();
  if (cache.images.contains(url) || cache.pending.contains(url)) return;
  if (!QCoreApplication::instance()) return;
  if (!cache.manager) cache.manager = new QNetworkAccessManager(QCoreApplication::instance());
  cache.pending.insert(url);
  QPointer<QTextDocument> guard(document);
  QNetworkRequest request{QUrl(url)};
  request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("LazyCoder"));
  QNetworkReply *reply = cache.manager->get(request);
  QObject::connect(reply, &QNetworkReply::finished, QCoreApplication::instance(),
                   [url, guard, reply] {
                     RemoteImageCache &store = remoteImages();
                     store.pending.remove(url);
                     QNetworkReply *done = reply;
                     if (!done) return;
                     if (done->error() == QNetworkReply::NoError) {
                       QImage image;
                       if (image.loadFromData(done->readAll())) {
                         store.images.insert(url, image);
                         if (guard) {
                           guard->addResource(QTextDocument::ImageResource, QUrl(url), image);
                         }
                       }
                     }
                     done->deleteLater();
                   });
}

} // namespace

MarkdownRenderer::MarkdownRenderer(const Theme &theme) : theme_(theme) {}

QTextCharFormat MarkdownRenderer::baseFormat() const
{
  QTextCharFormat format;
  format.setFont(uiFont(13.5));
  format.setForeground(theme_.textPrimary);
  return format;
}

void MarkdownRenderer::render(QTextDocument *document, const QString &markdown)
{
  document->clear();
  document->setDocumentMargin(0);
  document->setDefaultFont(uiFont(13.5));

  QTextCursor cursor(document);
  cursor.movePosition(QTextCursor::Start);

  const QStringList lines = markdown.split(QLatin1Char('\n'));

  // Link reference definitions ([id]: destination), collected outside fences,
  // exactly like extractLinkDefinitions in markdown.js.
  refs_.clear();
  QSet<int> definitionLines;
  {
    static const QRegularExpression definition(
        QStringLiteral("^ {0,3}\\[([^\\]]+)\\]:\\s*(<[^>\\n]+>|\\S+)(?:\\s+(?:\"[^\"]*\"|'[^']*'))?\\s*$"));
    bool fenced = false;
    for (int i = 0; i < lines.size(); ++i) {
      if (isFence(lines[i])) {
        fenced = !fenced;
        continue;
      }
      if (fenced) continue;
      const QRegularExpressionMatch match = definition.match(lines[i]);
      if (match.hasMatch()) {
        QString dest = match.captured(2);
        if (dest.startsWith(QLatin1Char('<')) && dest.endsWith(QLatin1Char('>'))) {
          dest = dest.mid(1, dest.size() - 2);
        }
        refs_.insert(match.captured(1).trimmed().toLower(), dest);
        definitionLines.insert(i);
      }
    }
  }
  QStringList paragraph;
  bool inFence = false;
  QString language;
  bool firstBlock = true;

  auto blockFormat = [&](int topMargin, int bottomMargin, int leftMargin = 0) {
    QTextBlockFormat format;
    format.setTopMargin(topMargin);
    format.setBottomMargin(bottomMargin);
    format.setLeftMargin(leftMargin);
    format.setLineHeight(170, QTextBlockFormat::ProportionalHeight);
    return format;
  };

  auto startBlock = [&](const QTextBlockFormat &format) {
    // flushParagraph writes through its own cursor, so always append at the
    // end of the document; only reuse the first block when it is empty.
    cursor.movePosition(QTextCursor::End);
    if (firstBlock && document->isEmpty()) {
      cursor.setBlockFormat(format);
    } else {
      cursor.insertBlock(format);
    }
    firstBlock = false;
  };

  auto addTextBlock = [&](const QString &text, const QTextBlockFormat &format,
                          const QTextCharFormat &charFormat) {
    startBlock(format);
    cursor.setCharFormat(charFormat);
    cursor.insertText(text);
  };

  QStringList codeLines;

  // markdown.js renderCodeBlock: a language header with a Copy button above
  // the fence body. The header block carries the code in a custom property so
  // MarkdownView can copy it on click.
  auto emitCode = [&](const QString &lang, const QStringList &body) {
    // flushParagraph appends through its own cursor, so the loop cursor may
    // trail behind it; code always goes at the end of the document.
    cursor.movePosition(QTextCursor::End);
    QTextBlockFormat head = blockFormat(8, 0, 14);
    head.setRightMargin(14);
    head.setBackground(theme_.codeBg);
    const qreal contentWidth = document->textWidth() > 40 ? qMax<qreal>(140, document->textWidth() - 34) : 600;
    QList<QTextOption::Tab> tabs;
    tabs.append(QTextOption::Tab(contentWidth, QTextOption::RightTab, QChar(QLatin1Char(' '))));
    head.setTabPositions(tabs);
    startBlock(head);
    QTextCharFormat labelFormat;
    labelFormat.setFont(codeFont(10));
    labelFormat.setForeground(theme_.textTertiary);
    cursor.setCharFormat(labelFormat);
    cursor.insertText(lang.isEmpty() ? QStringLiteral("code") : lang);
    QTextCharFormat copyFormat;
    copyFormat.setFont(codeFont(9.5));
    copyFormat.setForeground(theme_.textSecondary);
    copyFormat.setBackground(theme_.fillTertiary);
    cursor.insertText(QStringLiteral("\t"));
    cursor.insertText(QStringLiteral(" Copy "), copyFormat);

    QTextBlockFormat headerFormat = cursor.block().blockFormat();
    headerFormat.setProperty(CodeBlockProperty, body.join(QLatin1Char('\n')));
    QTextCursor headerCursor(document);
    headerCursor.setPosition(cursor.block().position());
    headerCursor.setBlockFormat(headerFormat);

    QTextCharFormat code;
    code.setFont(codeFont(11.5));
    code.setForeground(theme_.textSecondary);
    for (int line = 0; line < body.size(); ++line) {
      QTextBlockFormat format = blockFormat(line == 0 ? 4 : 0, line == body.size() - 1 ? 8 : 0, 14);
      format.setRightMargin(14);
      format.setBackground(theme_.codeBg);
      format.setLineHeight(160, QTextBlockFormat::ProportionalHeight);
      startBlock(format);
      cursor.setCharFormat(code);
      cursor.insertText(body[line].isEmpty() ? QStringLiteral(" ") : body[line]);
    }
    if (body.isEmpty()) {
      QTextBlockFormat format = blockFormat(4, 8, 14);
      format.setRightMargin(14);
      format.setBackground(theme_.codeBg);
      startBlock(format);
    }
  };

  // markdown.js tables: a header row, a `---` separator and body rows. Cells
  // are laid out on tab stops so columns line up without an HTML table.
  const auto splitRow = [](const QString &row) {
    QStringList cells;
    QString current;
    for (int i = 0; i < row.size(); ++i) {
      const QChar ch = row[i];
      if (ch == QLatin1Char('\\') && i + 1 < row.size() && row[i + 1] == QLatin1Char('|')) {
        current += QLatin1Char('|');
        ++i;
        continue;
      }
      if (ch == QLatin1Char('|')) {
        cells << current.trimmed();
        current.clear();
        continue;
      }
      current += ch;
    }
    cells << current.trimmed();
    if (!cells.isEmpty() && cells.first().isEmpty()) cells.removeFirst();
    if (!cells.isEmpty() && cells.last().isEmpty()) cells.removeLast();
    return cells;
  };
  static const QRegularExpression tableSeparator(
      QStringLiteral("^\\s*\\|?\\s*:?-{2,}:?\\s*(\\|\\s*:?-{2,}:?\\s*)*\\|?\\s*$"));

  const auto emitTable = [&](const QString &headerLine, const QString &separator,
                             const QStringList &rows) {
    const QStringList headerCells = splitRow(headerLine);
    const int columns = qMax(1, int(headerCells.size()));
    const QStringList aligns = splitRow(separator);
    const qreal contentWidth = document->textWidth() > 40 ? document->textWidth() - 30 : 600;
    QList<QTextOption::Tab> tabs;
    for (int i = 1; i < columns; ++i) {
      const QString align = aligns.value(i);
      const QTextOption::TabType type = align.endsWith(QLatin1Char(':')) ? QTextOption::RightTab
          : align.startsWith(QLatin1Char(':'))                         ? QTextOption::CenterTab
                                                                       : QTextOption::LeftTab;
      tabs.append(QTextOption::Tab(contentWidth * i / columns, type));
    }

    const auto emitRow = [&](const QStringList &cells, bool headerRow) {
      QTextBlockFormat format = blockFormat(headerRow ? 8 : 2, headerRow ? 5 : 2, 12);
      format.setRightMargin(12);
      format.setTabPositions(tabs);
      if (headerRow) format.setBackground(theme_.fillTertiary);
      startBlock(format);
      for (int c = 0; c < columns; ++c) {
        QTextCharFormat cellFormat;
        cellFormat.setFont(codeFont(headerRow ? 11 : 11.5));
        cellFormat.setForeground(headerRow ? theme_.textPrimary : theme_.textSecondary);
        if (headerRow) cellFormat.setFontWeight(QFont::DemiBold);
        if (c > 0) {
          QTextCharFormat tabFormat = cellFormat;
          cursor.setCharFormat(tabFormat);
          cursor.insertText(QStringLiteral("\t"));
        }
        cursor.setCharFormat(cellFormat);
        addInline(cursor, cells.value(c), cellFormat);
      }
    };

    emitRow(headerCells, true);
    for (const QString &row : rows) emitRow(splitRow(row), false);
  };

  for (int index = 0; index < lines.size(); ++index) {
    const QString &line = lines[index];

    if (inFence) {
      if (isFence(line)) {
        inFence = false;
        emitCode(language, codeLines);
        codeLines.clear();
        continue;
      }
      codeLines.append(line);
      continue;
    }

    if (isFence(line)) {
      flushParagraph(document, paragraph);
      inFence = true;
      language = fenceLanguage(line);
      codeLines.clear();
      continue;
    }

    if (definitionLines.contains(index)) continue;

    if (line.trimmed().isEmpty()) {
      flushParagraph(document, paragraph);
      continue;
    }

    // Setext heading: a one-line paragraph underlined with === or ---.
    {
      const QString trimmed = line.trimmed();
      static const QRegularExpression setext(QStringLiteral("^=+$|^-+$"));
      if (paragraph.size() == 1 && setext.match(trimmed).hasMatch()) {
        const bool levelOne = trimmed.startsWith(QLatin1Char('='));
        const QString title = paragraph.takeFirst();
        QTextCharFormat format;
        format.setFont(uiFont(levelOne ? 19 : 16, QFont::DemiBold));
        format.setForeground(theme_.textPrimary);
        startBlock(blockFormat(12, 6));
        cursor.setCharFormat(format);
        addInline(cursor, title, format);
        continue;
      }
    }

    static const QRegularExpression headingExpression(QStringLiteral("^(#{1,6})\\s+(.*)$"));
    const QRegularExpressionMatch heading = headingExpression.match(line);
    if (heading.hasMatch()) {
      flushParagraph(document, paragraph);
      const int level = int(heading.captured(1).size());
      const QString text = heading.captured(2);
      QTextCharFormat format;
      const double sizes[] = {0, 19, 16, 14, 13, 12, 11.5};
      QFont headingFont = uiFont(sizes[level], QFont::DemiBold);
      headingFont.setLetterSpacing(QFont::AbsoluteSpacing, -0.015 * qreal(QFontInfo(headingFont).pixelSize()));
      format.setFont(headingFont);
      format.setForeground(theme_.textPrimary);
      QTextBlockFormat block = blockFormat(level == 1 ? 16 : 12, 6);
      startBlock(block);
      cursor.setCharFormat(format);
      addInline(cursor, text, format);
      continue;
    }

    {
      static const QRegularExpression rule(QStringLiteral("^\\s*([-*_])(\\s*\\1){2,}\\s*$"));
      const bool isRule = rule.match(line).hasMatch();
      if (isRule) {
      flushParagraph(document, paragraph);
      QTextCharFormat rule;
      rule.setForeground(theme_.border);
      addTextBlock(QString(48, QChar(0x2500)), blockFormat(8, 8), rule);
      continue;
      }
    }

    if (line.trimmed().startsWith(QLatin1Char('>'))) {
      flushParagraph(document, paragraph);
      QStringList quoteLines;
      static const QRegularExpression quoteMarker(QStringLiteral("^\\s*>\\s?"));
      static const QRegularExpression lazyExcluded(
          QStringLiteral("^(#{1,6}\\s|```|~~~|\\s*[-*+]\\s|\\s*\\d+[.)]\\s)"));
      while (index < lines.size()) {
        const QString current = lines[index];
        const QRegularExpressionMatch marker = quoteMarker.match(current);
        if (marker.hasMatch()) {
          quoteLines.append(current.mid(marker.capturedStart(0) + marker.capturedLength(0)));
        } else if (!quoteLines.isEmpty() && !current.trimmed().isEmpty()
                   && !lazyExcluded.match(current).hasMatch()) {
          quoteLines.append(current); // lazy continuation line
        } else {
          break;
        }
        ++index;
      }
      --index;

      QTextCharFormat body;
      body.setFont(uiFont(13.5));
      body.setForeground(theme_.textSecondary);

      // GitHub alert: > [!NOTE] … with the styles.css .md-alert colours.
      static const QRegularExpression alertTitle(
          QStringLiteral("^\\[!(NOTE|TIP|IMPORTANT|WARNING|CAUTION)\\]\\s*(.*)$"),
          QRegularExpression::CaseInsensitiveOption);
      const QRegularExpressionMatch alert = quoteLines.isEmpty()
          ? QRegularExpressionMatch() : alertTitle.match(quoteLines.first());
      if (alert.hasMatch()) {
        const QString kindLower = alert.captured(1).toLower();
        const QColor accent = (kindLower == QStringLiteral("warning")
                               || kindLower == QStringLiteral("caution")) ? theme_.danger
            : kindLower == QStringLiteral("tip")                     ? theme_.success
                                                                     : theme_.accent;
        const QColor tint = theme_.alpha(accent, 0.08);
        QTextCharFormat bar;
        bar.setForeground(accent);
        QTextBlockFormat titleBlock = blockFormat(10, 2, 12);
        titleBlock.setBackground(tint);
        startBlock(titleBlock);
        cursor.setCharFormat(bar);
        cursor.insertText(QStringLiteral("│ "));
        QTextCharFormat titleFormat;
        QFont titleFont = uiFont(10.5, QFont::Bold);
        titleFont.setLetterSpacing(QFont::AbsoluteSpacing, 0.42); // .04em
        titleFormat.setFont(titleFont);
        titleFormat.setForeground(theme_.textSecondary);
        cursor.setCharFormat(titleFormat);
        cursor.insertText(alert.captured(1).toUpper());
        QStringList rest;
        if (!alert.captured(2).trimmed().isEmpty()) rest.append(alert.captured(2));
        rest += quoteLines.mid(1);
        for (int i = 0; i < rest.size(); ++i) {
          QTextBlockFormat bodyBlock = blockFormat(i == 0 ? 2 : 0, i == rest.size() - 1 ? 10 : 2, 12);
          bodyBlock.setBackground(tint);
          startBlock(bodyBlock);
          cursor.setCharFormat(bar);
          cursor.insertText(QStringLiteral("│ "));
          cursor.setCharFormat(body);
          addInline(cursor, rest[i], body);
        }
        continue;
      }

      for (int i = 0; i < quoteLines.size(); ++i) {
        QTextCharFormat bar;
        bar.setForeground(theme_.borderStrong);
        QTextBlockFormat block = blockFormat(i == 0 ? 4 : 0, i == quoteLines.size() - 1 ? 6 : 2, 12);
        startBlock(block);
        cursor.setCharFormat(bar);
        cursor.insertText(QStringLiteral("│ "));
        cursor.setCharFormat(body);
        addInline(cursor, quoteLines[i], body);
      }
      continue;
    }

    static const QRegularExpression listExpression(QStringLiteral("^(\\s*)([-*+]|\\d+[.)])\\s+(.*)$"));
    const QRegularExpressionMatch list = listExpression.match(line);
    if (list.hasMatch()) {
      flushParagraph(document, paragraph);
      const int level = int(list.captured(1).size() / 2);
      const QString marker = list.captured(2);
      QString item = list.captured(3);
      // Task-list items: - [ ] todo / - [x] done render as boxes, like
      // markdown.js (☐ / ☑) with the .task-list-item hanging indent.
      QString bullet = (marker.endsWith(QLatin1Char('.')) || marker.endsWith(QLatin1Char(')')))
          ? marker : QStringLiteral("•");
      static const QRegularExpression taskOpen(QStringLiteral("^\\[ \\]\\s+"));
      static const QRegularExpression taskDone(QStringLiteral("^\\[[xX]\\]\\s+"));
      bool isTask = false;
      if (taskOpen.match(item).hasMatch()) {
        item = item.replace(taskOpen, QString());
        bullet = QStringLiteral("☐");
        isTask = true;
      } else if (taskDone.match(item).hasMatch()) {
        item = item.replace(taskDone, QString());
        bullet = QStringLiteral("☑");
        isTask = true;
      }
      QTextCharFormat format = baseFormat();
      QTextBlockFormat block = blockFormat(1, 4, 10 + level * 16 + (isTask ? 4 : 0));
      block.setTextIndent(-12);
      startBlock(block);
      cursor.setCharFormat(format);
      cursor.insertText(bullet + QLatin1Char(' '));
      addInline(cursor, item, format);
      continue;
    }

    if (line.contains(QLatin1Char('|')) && index + 1 < lines.size()
        && lines[index + 1].contains(QLatin1Char('-'))
        && tableSeparator.match(lines[index + 1]).hasMatch()) {
      flushParagraph(document, paragraph);
      const QString headerLine = line;
      const QString separator = lines[index + 1];
      QStringList rows;
      index += 2;
      while (index < lines.size() && lines[index].contains(QLatin1Char('|'))
             && !lines[index].trimmed().isEmpty()) {
        rows << lines[index];
        ++index;
      }
      --index;
      emitTable(headerLine, separator, rows);
      continue;
    }

    paragraph.append(line.trimmed());
  }
  if (inFence) emitCode(language, codeLines);
  flushParagraph(document, paragraph);
  cursor.movePosition(QTextCursor::Start);
}

void MarkdownRenderer::flushParagraph(QTextDocument *document, QStringList &paragraph)
{
  if (paragraph.isEmpty()) return;
  const QString text = paragraph.join(QLatin1Char(' '));
  paragraph.clear();
  QTextCursor cursor(document);
  cursor.movePosition(QTextCursor::End);
  QTextBlockFormat format;
  format.setTopMargin(0);
  format.setBottomMargin(7);
  format.setLineHeight(170, QTextBlockFormat::ProportionalHeight);
  if (document->isEmpty() || document->firstBlock().text().isEmpty()) {
    cursor.setBlockFormat(format);
  } else {
    cursor.insertBlock(format);
  }
  const QTextCharFormat base = baseFormat();
  cursor.setCharFormat(base);
  addInline(cursor, text, base);
}

void MarkdownRenderer::addBlock(QTextDocument *document, const QString &text,
                                const QTextBlockFormat &format)
{
  QTextCursor cursor(document);
  cursor.movePosition(QTextCursor::End);
  cursor.insertBlock(format);
  cursor.insertText(text);
}

void MarkdownRenderer::addInline(QTextCursor &cursor, const QString &text,
                                 const QTextCharFormat &base)
{
  int index = 0;
  const int size = int(text.size());
  auto plain = [&](int from, int to) {
    if (to <= from) return;
    cursor.insertText(text.mid(from, to - from), base);
  };

  // Parse `[label](destination "title")` with balanced parentheses so URLs
  // like https://en.wikipedia.org/wiki/Foo_(bar) survive, as in markdown.js.
  const auto parseDestination = [&](int openBracket, QString &label, QString &dest, int &end) {
    const qsizetype labelEnd = text.indexOf(QLatin1Char(']'), openBracket + 1);
    if (labelEnd < 0 || labelEnd + 1 >= size || text[labelEnd + 1] != QLatin1Char('(')) return false;
    int depth = 1;
    qsizetype cursorPos = labelEnd + 2;
    while (cursorPos < size && depth > 0 && text[cursorPos] != QLatin1Char('\n')) {
      if (text[cursorPos] == QLatin1Char('(')) ++depth;
      else if (text[cursorPos] == QLatin1Char(')')) --depth;
      if (depth > 0) ++cursorPos;
    }
    if (depth != 0) return false;
    label = text.mid(openBracket + 1, labelEnd - openBracket - 1);
    dest = text.mid(labelEnd + 2, cursorPos - labelEnd - 2).trimmed();
    static const QRegularExpression titleTail(QStringLiteral("^\\S+\\s+(\"[^\"]*\"|'[^']*')$"));
    if (titleTail.match(dest).hasMatch()) dest = dest.split(QLatin1Char(' ')).first();
    if (dest.startsWith(QStringLiteral("&lt;")) && dest.endsWith(QStringLiteral("&gt;"))) {
      dest = dest.mid(4, dest.size() - 8);
    }
    end = int(cursorPos) + 1;
    return true;
  };

  const auto linkFormatFor = [&](const QString &dest) {
    QTextCharFormat format = base;
    format.setForeground(theme_.info);
    format.setFontUnderline(true);
    format.setAnchor(true);
    format.setAnchorHref(dest);
    // .md-file-link: local destinations render in the mono font.
    const bool local = dest.startsWith(QStringLiteral("file://"), Qt::CaseInsensitive)
        || dest.startsWith(QLatin1Char('/')) || dest.startsWith(QStringLiteral("./"))
        || dest.startsWith(QStringLiteral("../"));
    if (local) format.setFont(codeFont(11));
    return format;
  };

  while (index < size) {
    const QChar current = text[index];

    // Backslash-escaped ASCII punctuation stays literal.
    if (current == QLatin1Char('\\') && index + 1 < size
        && QStringLiteral("!\"/#$%&'()*+,-./:;<=>?@[\\]^_`{|}~").contains(text[index + 1])) {
      plain(index + 1, index + 2);
      index += 2;
      continue;
    }

    // Code spans with matching backtick runs (`` `x` ``).
    if (current == QLatin1Char('`')) {
      int run = 0;
      while (index + run < size && text[index + run] == QLatin1Char('`')) ++run;
      const QString ticks(run, QLatin1Char('`'));
      const qsizetype close = text.indexOf(ticks, index + run);
      if (close > index) {
        QString inner = text.mid(index + run, close - index - run);
        if (inner.size() >= 2 && inner.startsWith(QLatin1Char(' '))
            && inner.endsWith(QLatin1Char(' ')) && inner.trimmed().size() > 0) {
          inner = inner.mid(1, inner.size() - 2);
        }
        QTextCharFormat format = base;
        format.setFont(codeFont(12));
        format.setBackground(theme_.codeBg);
        format.setForeground(theme_.textPrimary);
        cursor.insertText(inner, format);
        index = int(close) + run;
        continue;
      }
    }

    // Remote images: ![alt](https://…) loads into the document asynchronously.
    if (current == QLatin1Char('!') && index + 1 < size && text[index + 1] == QLatin1Char('[')) {
      QString label;
      QString dest;
      int end = -1;
      if (parseDestination(index + 1, label, dest, end) && isSafeImageSrc(dest)) {
        QTextImageFormat image;
        image.setName(dest);
        const QImage cached = remoteImages().images.value(dest);
        if (!cached.isNull()) {
          QTextDocument *doc = cursor.document();
          if (doc) doc->addResource(QTextDocument::ImageResource, QUrl(dest), cached);
          const qreal maxWidth = doc && doc->textWidth() > 40 ? doc->textWidth() : 600;
          const qreal scale = cached.width() > maxWidth ? maxWidth / cached.width() : 1.0;
          image.setWidth(cached.width() * scale);
          image.setHeight(cached.height() * scale);
        } else {
          if (QTextDocument *doc = cursor.document()) fetchRemoteImage(dest, doc);
          image.setWidth(1);
          image.setHeight(1);
        }
        cursor.insertImage(image);
        index = end;
        continue;
      }
    }

    // Bold italic ***text*** before **text**.
    if (current == QLatin1Char('*') && index + 2 < size && text[index + 1] == QLatin1Char('*')
        && text[index + 2] == QLatin1Char('*')) {
      const qsizetype close = text.indexOf(QStringLiteral("***"), index + 3);
      if (close > index) {
        QTextCharFormat format = base;
        format.setFontWeight(QFont::DemiBold);
        format.setFontItalic(true);
        cursor.insertText(text.mid(index + 3, close - index - 3), format);
        index = int(close) + 3;
        continue;
      }
    }
    if (current == QLatin1Char('*') && index + 1 < size && text[index + 1] == QLatin1Char('*')) {
      const qsizetype close = text.indexOf(QStringLiteral("**"), index + 2);
      if (close > index) {
        QTextCharFormat format = base;
        format.setFontWeight(QFont::DemiBold);
        cursor.insertText(text.mid(index + 2, close - index - 2), format);
        index = int(close) + 2;
        continue;
      }
    }
    if (current == QLatin1Char('_') && index + 1 < size && text[index + 1] == QLatin1Char('_')) {
      const qsizetype close = text.indexOf(QStringLiteral("__"), index + 2);
      if (close > index) {
        QTextCharFormat format = base;
        format.setFontWeight(QFont::DemiBold);
        cursor.insertText(text.mid(index + 2, close - index - 2), format);
        index = int(close) + 2;
        continue;
      }
    }
    if (current == QLatin1Char('~') && index + 1 < size && text[index + 1] == QLatin1Char('~')) {
      const qsizetype close = text.indexOf(QStringLiteral("~~"), index + 2);
      if (close > index) {
        QTextCharFormat format = base;
        format.setFontStrikeOut(true);
        cursor.insertText(text.mid(index + 2, close - index - 2), format);
        index = int(close) + 2;
        continue;
      }
    }
    if (current == QLatin1Char('[')) {
      QString label;
      QString dest;
      int end = -1;
      if (parseDestination(index, label, dest, end)) {
        if (isSafeHref(dest)) {
          addInline(cursor, label, linkFormatFor(dest));
        } else {
          addInline(cursor, label, base);
        }
        index = end;
        continue;
      }
      // Reference links: [label][id], [label][] and the [label] shortcut.
      const qsizetype labelEnd = text.indexOf(QLatin1Char(']'), index + 1);
      if (labelEnd > index && !refs_.isEmpty()) {
        const QString refLabel = text.mid(index + 1, labelEnd - index - 1);
        QString key = refLabel.trimmed().toLower();
        qsizetype refEnd = labelEnd + 1;
        if (refEnd < size && text[refEnd] == QLatin1Char('[')) {
          const qsizetype idEnd = text.indexOf(QLatin1Char(']'), refEnd + 1);
          if (idEnd > refEnd) {
            const QString idText = text.mid(refEnd + 1, idEnd - refEnd - 1);
            if (!idText.trimmed().isEmpty()) key = idText.trimmed().toLower();
            refEnd = idEnd + 1;
          }
        }
        const QString refDest = refs_.value(key);
        if (!refDest.isEmpty()) {
          if (isSafeHref(refDest)) {
            addInline(cursor, refLabel, linkFormatFor(refDest));
          } else {
            addInline(cursor, refLabel, base);
          }
          index = int(refEnd);
          continue;
        }
      }
    }
    if (current == QLatin1Char('*') || current == QLatin1Char('_')) {
      const qsizetype close = text.indexOf(current, index + 1);
      if (close > index + 1) {
        QTextCharFormat format = base;
        format.setFontItalic(true);
        cursor.insertText(text.mid(index + 1, close - index - 1), format);
        index = int(close) + 1;
        continue;
      }
    }

    // Bare URLs autolink, trimming trailing punctuation like markdown.js.
    const bool boundary = index == 0 || text[index - 1].isSpace()
        || text[index - 1] == QLatin1Char('(');
    if (boundary && (QStringView{text}.mid(index).startsWith(u"https://")
                     || QStringView{text}.mid(index).startsWith(u"http://"))) {
      int next = index;
      while (next < size && !text[next].isSpace() && text[next] != QLatin1Char('<')
             && text[next] != QLatin1Char('>') && text[next] != QLatin1Char('\'')) {
        ++next;
      }
      int urlEnd = next;
      while (urlEnd > index && QStringLiteral(".,;:!?").contains(text[urlEnd - 1])) --urlEnd;
      while (urlEnd > index && text[urlEnd - 1] == QLatin1Char(')')
             && text.mid(index, urlEnd - index).count(QLatin1Char(')'))
                 > text.mid(index, urlEnd - index).count(QLatin1Char('('))) {
        --urlEnd;
      }
      const QString url = text.mid(index, urlEnd - index);
      if (url.size() > 8) {
        cursor.insertText(url, linkFormatFor(url));
        plain(urlEnd, next);
        index = next;
        continue;
      }
    }

    // Plain run up to the next special character (or a bare URL start).
    const auto isUrlStart = [&](int pos) {
      const bool atBoundary = pos == 0 || text[pos - 1].isSpace()
          || text[pos - 1] == QLatin1Char('(');
      return atBoundary
          && (QStringView{text}.mid(pos).startsWith(u"https://")
              || QStringView{text}.mid(pos).startsWith(u"http://"));
    };
    int next = index + 1;
    while (next < size && !QStringLiteral("`*_~[![\\").contains(text[next]) && !isUrlStart(next)) ++next;
    plain(index, next);
    index = next;
  }
}

} // namespace lazycoder
