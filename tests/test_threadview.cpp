#include "ui/threadview.h"

#include <QtTest>
#include <QLabel>
#include <QPlainTextEdit>
#include <QTextDocument>

using namespace lazycoder;

namespace {

Session richSession()
{
  Session session;
  session.id = QStringLiteral("s1");
  session.title = QStringLiteral("Fix the lexer");
  session.mode = QStringLiteral("agent");

  Message user;
  user.id = QStringLiteral("m1");
  user.role = QStringLiteral("user");
  user.content = QStringLiteral("Fix the lexer and run the tests");
  session.messages.append(user);

  ToolCall read;
  read.id = QStringLiteral("call_1");
  read.name = QStringLiteral("read_file");
  read.input = QJsonObject{{QStringLiteral("path"), QStringLiteral("src/lexer.cpp")}};
  read.output = QStringLiteral("line one\nline two\nline three");
  read.status = QStringLiteral("done");

  ToolCall write;
  write.id = QStringLiteral("call_2");
  write.name = QStringLiteral("write_file");
  write.input = QJsonObject{{QStringLiteral("path"), QStringLiteral("src/lexer.cpp")},
                            {QStringLiteral("content"), QStringLiteral("new line\nkeep\n")}};
  write.output = QStringLiteral("ok");
  write.status = QStringLiteral("done");
  write.extra[QStringLiteral("diff")] = QJsonObject{
      {QStringLiteral("path"), QStringLiteral("src/lexer.cpp")},
      {QStringLiteral("before"), QStringLiteral("old line\nkeep\n")},
      {QStringLiteral("after"), QStringLiteral("new line\nkeep\n")}};

  Message assistant;
  assistant.id = QStringLiteral("m2");
  assistant.role = QStringLiteral("assistant");
  assistant.content = QStringLiteral("I found the issue in the lexer.\n\nDone — the fix is in place.");
  assistant.reasoning = QStringLiteral("Need to check the lexer first.");
  assistant.parts = QJsonArray{
      QJsonObject{{QStringLiteral("type"), QStringLiteral("reasoning")},
                  {QStringLiteral("text"), QStringLiteral("Need to check the lexer first.")}},
      QJsonObject{{QStringLiteral("type"), QStringLiteral("tool")}, {QStringLiteral("id"), QStringLiteral("call_1")}},
      QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                  {QStringLiteral("text"), QStringLiteral("I found the issue in the lexer.\n\n")}},
      QJsonObject{{QStringLiteral("type"), QStringLiteral("retry")},
                  {QStringLiteral("attempt"), 2.0},
                  {QStringLiteral("message"), QStringLiteral("HTTP 429")},
                  {QStringLiteral("delayMs"), 1200.0}},
      QJsonObject{{QStringLiteral("type"), QStringLiteral("tool")}, {QStringLiteral("id"), QStringLiteral("call_2")}},
      QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                  {QStringLiteral("text"), QStringLiteral("Done — the fix is in place.")}},
  };
  assistant.toolCalls = {read, write};
  assistant.usage = QJsonObject{{QStringLiteral("inputTokens"), 1200.0},
                                {QStringLiteral("cacheReadTokens"), 200.0},
                                {QStringLiteral("outputTokens"), 340.0},
                                {QStringLiteral("totalTokens"), 1540.0}};
  assistant.extra[QStringLiteral("timing")] = QJsonObject{
      {QStringLiteral("durationMs"), 4500.0},
      {QStringLiteral("ttftMs"), 300.0},
      {QStringLiteral("tokensPerSecond"), 42.5}};

  Change change;
  change.id = QStringLiteral("c1");
  change.path = QStringLiteral("src/lexer.cpp");
  change.before = QStringLiteral("old line\nkeep\n");
  change.after = QStringLiteral("new line\nkeep\n");
  assistant.extra[QStringLiteral("changes")] = QJsonArray{change.toJson()};
  session.messages.append(assistant);

  Message failed;
  failed.id = QStringLiteral("m3");
  failed.role = QStringLiteral("assistant");
  failed.content = QStringLiteral("Working on it");
  failed.error = QStringLiteral("Network unreachable");
  failed.canContinue = true;
  session.messages.append(failed);
  return session;
}

bool hasLabelText(const QWidget &root, const QString &needle)
{
  for (const QLabel *label : root.findChildren<QLabel *>()) {
    if (label->text().contains(needle)) return true;
  }
  return false;
}

} // namespace

class TestThreadView : public QObject {
  Q_OBJECT
private slots:
  void rendersFinalBlocks()
  {
    ThreadView view;
    view.resize(900, 1000);
    view.setSession(richSession());
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    // T3 flat rows: lone calls are plain rows ("Read <path>"), the finished
    // reasoning row shows its flattened preview, plus changes card, retry
    // note and error card.
    QVERIFY(hasLabelText(view, QStringLiteral("Read src/lexer.cpp")));
    QVERIFY(hasLabelText(view, QStringLiteral("Wrote src/lexer.cpp")));
    QVERIFY(hasLabelText(view, QStringLiteral("Need to check the lexer first.")));
    QVERIFY(hasLabelText(view, QStringLiteral("Edited 1 file")));
    QVERIFY(hasLabelText(view, QStringLiteral("Retrying (attempt 2)")));
    QVERIFY(hasLabelText(view, QStringLiteral("Network unreachable")));
    QVERIFY(hasLabelText(view, QStringLiteral("src/lexer.cpp")));

    // Markdown bodies carry the interleaved text.
    bool sawText = false;
    bool sawReasoning = false;
    for (const QTextEdit *edit : view.findChildren<QTextEdit *>()) {
      const QString text = edit->document()->toPlainText();
      if (text.contains(QStringLiteral("I found the issue"))) sawText = true;
      if (text.contains(QStringLiteral("check the lexer first"))) sawReasoning = true;
    }
    QVERIFY(sawText);
    QVERIFY(sawReasoning);

    // Tool details carry arguments/output.
    bool sawArgs = false;
    for (const QPlainTextEdit *edit : view.findChildren<QPlainTextEdit *>()) {
      if (edit->toPlainText().contains(QStringLiteral("src/lexer.cpp"))) sawArgs = true;
    }
    QVERIFY(sawArgs);

    const QPixmap shot = view.grab();
    QVERIFY(!shot.isNull());
    shot.save(QStringLiteral("/tmp/opencode/thread-fixture.png"));
  }

  void partsRoundTripThroughJson()
  {
    const Session session = richSession();
    const QJsonObject json = session.messages[1].toJson();
    const Message restored = Message::fromJson(json);
    QCOMPARE(restored.parts.size(), 6);
    QCOMPARE(restored.parts[3].toObject().value(QStringLiteral("type")).toString(),
             QStringLiteral("retry"));
    QCOMPARE(restored.extra.value(QStringLiteral("changes")).toArray().size(), 1);
  }
};

QTEST_MAIN(TestThreadView)
#include "test_threadview.moc"
