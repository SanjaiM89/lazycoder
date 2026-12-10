#include "agent/sse.h"

#include <QtTest>

using namespace lazycoder;

class TestSse : public QObject {
  Q_OBJECT
private slots:
  void parsesEventsSplitAcrossChunks()
  {
    SseParser parser;
    QVector<SseEvent> events = parser.feed("data: {\"a\":");
    QCOMPARE(events.size(), 0);
    events = parser.feed("1}\n\ndata: second\n\n");
    QCOMPARE(events.size(), 2);
    QCOMPARE(events[0].data, QStringLiteral("{\"a\":1}"));
    QCOMPARE(events[1].data, QStringLiteral("second"));
  }

  void handlesCrlfCommentsAndNamedEvents()
  {
    SseParser parser;
    const QVector<SseEvent> events = parser.feed(": keep-alive\r\nevent: delta\r\ndata: hello\r\n\r\n");
    QCOMPARE(events.size(), 1);
    QCOMPARE(events[0].event, QStringLiteral("delta"));
    QCOMPARE(events[0].data, QStringLiteral("hello"));
  }

  void joinsMultilineData()
  {
    SseParser parser;
    const QVector<SseEvent> events = parser.feed("data: line one\ndata: line two\n\n");
    QCOMPARE(events.size(), 1);
    QCOMPARE(events[0].data, QStringLiteral("line one\nline two"));
  }

  void ignoresEmptyDispatch()
  {
    SseParser parser;
    QCOMPARE(parser.feed("\n\n\n").size(), 0);
  }
};

QTEST_MAIN(TestSse)
#include "test_sse.moc"
