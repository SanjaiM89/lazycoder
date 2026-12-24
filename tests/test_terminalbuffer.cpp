#include "ui/terminalbuffer.h"

#include <QtTest>
#include <QStringConverter>

using namespace lazycoder;

class TestTerminalBuffer : public QObject {
  Q_OBJECT
private slots:
  void carriageReturnProgressRewritesLine()
  {
    TerminalBuffer buffer;
    buffer.feed(u"10%\r");
    QCOMPARE(buffer.text(), QStringLiteral("10%"));
    buffer.feed(u"20%\r");
    QCOMPARE(buffer.text(), QStringLiteral("20%"));
    buffer.feed(u"50%\r100%\ndone\n");
    QCOMPARE(buffer.text(), QStringLiteral("100%\ndone\n"));
  }

  void ansiCodesSplitAcrossChunks()
  {
    TerminalBuffer buffer;
    buffer.feed(u"before \x1b[3");
    buffer.feed(u"1mred\x1b[0m after\n");
    buffer.feed(u"\x1b]0;title\x07");
    buffer.feed(u"\x1b]2;other");
    buffer.feed(u"\x07tail\n");
    QCOMPARE(buffer.text(), QStringLiteral("before red after\ntail\n"));
  }

  void backspaceAndControlCharacters()
  {
    TerminalBuffer buffer;
    buffer.feed(u"abc\bX\n");
    const QString ctrl = QString(QChar(0x01)) + QStringLiteral("ok\t!\n");
    buffer.feed(ctrl);
    QCOMPARE(buffer.text(), QStringLiteral("abX\nok\t!\n"));
    buffer.clear();
    QCOMPARE(buffer.text(), QString());
  }

  void splitUtf8DecodesCleanly()
  {
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QByteArray bytes = QStringLiteral("héllo ✓").toUtf8();
    QString out;
    for (const char byte : bytes) {
      out += decoder(QByteArrayView(&byte, 1));
    }
    QCOMPARE(out, QStringLiteral("héllo ✓"));
  }

  void longOutputIsTrimmed()
  {
    TerminalBuffer buffer;
    const QString line = QString(1000, QLatin1Char('x')) + QLatin1Char('\n');
    for (int i = 0; i < 260; ++i) buffer.feed(line);
    QVERIFY(buffer.text().size() <= 180001);
  }
};

QTEST_MAIN(TestTerminalBuffer)
#include "test_terminalbuffer.moc"
