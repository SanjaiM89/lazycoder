#include "core/theme.h"
#include "ui/markdown.h"

#include <QtTest>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextTable>
#include <QTextEdit>

using namespace lazycoder;

class TestMarkdown : public QObject {
  Q_OBJECT
private slots:
  void rendersParagraphsHeadingsAndCode()
  {
    QTextDocument document;
    MarkdownRenderer renderer(Theme::charcoalDark());
    renderer.render(&document, QStringLiteral(
        "# Title\n\nHello **bold** and `code`.\n\n- one\n- two\n\n```cpp\nint x = 1;\n```\n"));

    const QString text = document.toPlainText();
    QVERIFY(text.contains(QStringLiteral("Title")));
    QVERIFY(text.contains(QStringLiteral("bold")));
    QVERIFY(text.contains(QStringLiteral("• one")));
    QVERIFY(text.contains(QStringLiteral("int x = 1;")));
    QVERIFY(!text.contains(QStringLiteral("**")));
  }

  void appliesCharacterFormats()
  {
    QTextDocument document;
    MarkdownRenderer renderer(Theme::charcoalDark());
    renderer.render(&document, QStringLiteral("Plain **strong** _soft_ [link](https://example.com) `mono`"));

    bool sawBold = false;
    bool sawItalic = false;
    bool sawLink = false;
    bool sawMono = false;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment fragment = it.fragment();
        if (!fragment.isValid()) continue;
        const QTextCharFormat format = fragment.charFormat();
        if (fragment.text() == QStringLiteral("strong")) sawBold = format.fontWeight() >= QFont::DemiBold;
        if (fragment.text() == QStringLiteral("soft")) sawItalic = format.fontItalic();
        if (fragment.text() == QStringLiteral("link")) {
          sawLink = format.isAnchor() && format.anchorHref() == QStringLiteral("https://example.com");
        }
        if (fragment.text() == QStringLiteral("mono")) sawMono = format.fontFixedPitch() || format.font().styleHint() == QFont::Monospace;
      }
    }
    QVERIFY(sawBold);
    QVERIFY(sawItalic);
    QVERIFY(sawLink);
    QVERIFY(sawMono);
  }

  void headingIsLargerThanBody()
  {
    QTextDocument document;
    MarkdownRenderer renderer(Theme::charcoalDark());
    renderer.render(&document, QStringLiteral("# Big\n\nsmall"));
    const qreal headingSize = document.firstBlock().begin().fragment().charFormat().font().pointSizeF();
    const qreal bodySize = document.lastBlock().begin().fragment().charFormat().font().pointSizeF();
    QVERIFY(headingSize > bodySize);
  }

  void rendersAlertsTaskListsAndSetext()
  {
    QTextDocument document;
    MarkdownRenderer renderer(Theme::charcoalDark());
    renderer.render(&document, QStringLiteral(
        "Title\n===\n\n> [!WARNING]\n> Careful here.\n\n- [ ] todo item\n- [x] done item\n"));
    const QString text = document.toPlainText();
    QVERIFY(text.contains(QStringLiteral("Title")));
    QVERIFY(text.contains(QStringLiteral("WARNING")));
    QVERIFY(text.contains(QStringLiteral("Careful here.")));
    QVERIFY(text.contains(QChar(0x2610))); // ballot box
    QVERIFY(text.contains(QChar(0x2611))); // ballot box with check
    QVERIFY(text.contains(QStringLiteral("done item")));
    // The alert body sits on the 8% danger tint.
    bool sawTint = false;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
      if (block.text().contains(QStringLiteral("Careful"))) {
        sawTint = block.blockFormat().background().color().alpha() > 0;
      }
    }
    QVERIFY(sawTint);
  }

  void resolvesReferenceLinksAndAutolinks()
  {
    QTextDocument document;
    MarkdownRenderer renderer(Theme::charcoalDark());
    renderer.render(&document, QStringLiteral(
        "See [the docs][docs] and https://example.com/path_(x), plus [shortcut].\n\n"
        "[docs]: https://example.com/docs\n[shortcut]: https://example.com/s\n"));
    bool sawRef = false;
    bool sawAuto = false;
    bool sawShortcut = false;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat format = it.fragment().charFormat();
        if (it.fragment().text() == QStringLiteral("the docs"))
          sawRef = format.isAnchor() && format.anchorHref() == QStringLiteral("https://example.com/docs");
        if (it.fragment().text() == QStringLiteral("https://example.com/path_(x)"))
          sawAuto = format.isAnchor();
        if (it.fragment().text() == QStringLiteral("shortcut"))
          sawShortcut = format.isAnchor() && format.anchorHref() == QStringLiteral("https://example.com/s");
      }
    }
    QVERIFY(sawRef);
    QVERIFY(sawAuto);
    QVERIFY(sawShortcut);
    QVERIFY(!document.toPlainText().contains(QStringLiteral("[docs]:")));
  }

  void remoteImageBecomesImageFragment()
  {
    QTextDocument document;
    MarkdownRenderer renderer(Theme::charcoalDark());
    renderer.render(&document,
                    QStringLiteral("before ![cat](http://127.0.0.1:9/cat.png) after"));
    bool sawImage = false;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextImageFormat image = it.fragment().charFormat().toImageFormat();
        if (image.isValid() && image.name() == QStringLiteral("http://127.0.0.1:9/cat.png")) {
          sawImage = true;
        }
      }
    }
    QVERIFY(sawImage);
    QVERIFY(document.toPlainText().contains(QStringLiteral("before")));
    // Let the (refused) remote fetch finish and delete its reply before
    // the process exits, so sanitizers don't report in-flight QtNetwork
    // internals as leaks.
    QTest::qWait(1500);
  }

  void rendersModernCardTable()
  {
    QTextDocument document;
    document.setTextWidth(800);
    MarkdownRenderer renderer(Theme::charcoalDark());
    renderer.render(&document, QStringLiteral(
        "| Entity | Amount |\n"
        "| --- | ---: |\n"
        "| Rent | - 58.00 EUR |\n"
        "| Salary | + 4,800.00 EUR |\n"));
    // A real table frame (not tab-stop text), header uppercased by the
    // renderer, numeric column right-aligned by the separator.
    QTextFrame *root = document.rootFrame();
    QTextTable *table = nullptr;
    for (auto it = root->begin(); !it.atEnd(); ++it) {
      if (auto *candidate = qobject_cast<QTextTable *>(it.currentFrame())) table = candidate;
    }
    QVERIFY(table);
    QCOMPARE(table->rows(), 3);
    QCOMPARE(table->columns(), 2);
    QCOMPARE(table->cellAt(0, 0).firstCursorPosition().block().text(), QStringLiteral("ENTITY"));
    QCOMPARE(table->cellAt(1, 1).firstCursorPosition().block().text(), QStringLiteral("- 58.00 EUR"));
    QVERIFY(table->cellAt(0, 0).firstCursorPosition().block().blockFormat().alignment() & Qt::AlignLeft);
    QVERIFY(table->cellAt(1, 1).firstCursorPosition().block().blockFormat().alignment() & Qt::AlignRight);
    // Header row carries the muted wash; body rows carry bottom dividers.
    QVERIFY(table->cellAt(0, 0).format().background().color().alpha() > 0);
    QVERIFY(table->cellAt(1, 0).format().toTableCellFormat().bottomBorder() > 0);

    QTextEdit view;
    view.setDocument(&document);
    view.resize(820, 300);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.grab().save(QStringLiteral("/tmp/opencode/markdown-table.png"));
  }

  void partialStreamingInputDoesNotCrash()
  {
    QTextDocument document;
    MarkdownRenderer renderer(Theme::charcoalDark());
    const QVector<QString> prefixes{
        QStringLiteral("Hello"),
        QStringLiteral("Hello **wor"),
        QStringLiteral("Hello **world**\n\n```cpp\nint a"),
        QStringLiteral("Hello **world**\n\n```cpp\nint a = 1;\n```\n\n- item"),
    };
    for (const QString &prefix : prefixes) renderer.render(&document, prefix);
    QVERIFY(document.toPlainText().contains(QStringLiteral("item")));
  }
};

QTEST_MAIN(TestMarkdown)
#include "test_markdown.moc"
