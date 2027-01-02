#include "core/theme.h"
#include "ui/threadview.h"

#include <QtTest>
#include <QAbstractButton>
#include <QApplication>
#include <QBuffer>
#include <QDateTime>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalSpy>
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

QWidget *rowWithProperty(const QWidget *root, const char *name, const QString &value = QString())
{
  for (QWidget *widget : root->findChildren<QWidget *>()) {
    const QVariant v = widget->property(name);
    if (!v.isValid()) continue;
    if (value.isEmpty() ? v.toBool() : v.toString() == value) return widget;
  }
  return nullptr;
}

QWidget *rowWithText(const QWidget *root, const char *name, const QString &needle)
{
  for (QWidget *widget : root->findChildren<QWidget *>()) {
    const QVariant v = widget->property(name);
    if (v.isValid() && v.toString().contains(needle)) return widget;
  }
  return nullptr;
}

QWidget *headOf(QWidget *row)
{
  if (!row) return nullptr;
  for (QObject *child : row->children()) {
    if (auto *w = qobject_cast<QWidget *>(child)) {
      if (w->height() == 28 && w->width() > 0) return w;
    }
  }
  return row;
}

} // namespace

class TestThreadView : public QObject {
  Q_OBJECT
private slots:
  void init() { setTimelineDetailMode(QStringLiteral("detailed")); }

  void rendersFinalBlocks()
  {
    ThreadView view;
    view.resize(900, 1000);
    view.setSession(richSession());
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    // New timeline rows: grouped exploring work (thought + read), standalone
    // open edit row, changes card, retry note and error card.
    QWidget *readRow = rowWithProperty(&view, "toolCallId", QStringLiteral("call_1"));
    QVERIFY(readRow);
    QCOMPARE(readRow->property("toolTitle").toString(), QStringLiteral("Read"));
    QCOMPARE(readRow->property("toolSubtitle").toString(), QStringLiteral("src/lexer.cpp"));
    QWidget *writeRow = rowWithProperty(&view, "toolCallId", QStringLiteral("call_2"));
    QVERIFY(writeRow);
    QCOMPARE(writeRow->property("toolTitle").toString(), QStringLiteral("Write"));
    QVERIFY(writeRow->property("toolSubtitle").toString().contains(QStringLiteral("src/lexer.cpp")));
    QWidget *group = rowWithProperty(&view, "rowKind", QStringLiteral("group"));
    QVERIFY(group);
    QCOMPARE(group->property("rowTitle").toString(), QStringLiteral("Explored"));
    QVERIFY(group->property("groupSummary").toString().contains(QStringLiteral("1 read")));
    QWidget *thoughtRow = rowWithProperty(&view, "rowKind", QStringLiteral("thought"));
    QVERIFY(thoughtRow);
    QCOMPARE(thoughtRow->property("rowDuration").toLongLong(), 4500LL);
    QVERIFY(hasLabelText(view, QStringLiteral("1 file changed")));
    QVERIFY(hasLabelText(view, QStringLiteral("Retrying (attempt 2)")));
    QVERIFY(hasLabelText(view, QStringLiteral("Network unreachable")));
    QVERIFY(hasLabelText(view, QStringLiteral("lexer.cpp")));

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

    // Tool details carry output (expand the group, then the row).
    QTest::mouseClick(group, Qt::LeftButton, Qt::NoModifier, QPoint(10, 14));
    QTest::qWait(40);
    QVERIFY(readRow->isVisible());
    ToolCall readExpand;
    readExpand.id = QStringLiteral("call_1");
    QTest::mouseClick(headOf(readRow), Qt::LeftButton, Qt::NoModifier, QPoint(20, 14));
    QTest::qWait(40);
    bool sawArgs = false;
    for (const QPlainTextEdit *edit : readRow->findChildren<QPlainTextEdit *>()) {
      if (edit->isVisible() && edit->toPlainText().contains(QStringLiteral("line one"))) sawArgs = true;
    }
    QVERIFY(sawArgs);

    const QPixmap shot = view.grab();
    QVERIFY(!shot.isNull());
    shot.save(QStringLiteral("/tmp/opencode/thread-fixture.png"));

    // Light charcoal theme: no dark fill spots (chips/pills/buttons that
    // used the dark fillSecondary in light mode). Fresh view constructed
    // under the light theme, like a launch with charcoal-light saved.
    ThemeManager::instance().setTheme(QStringLiteral("charcoal-light"));
    {
      ThreadView lightView;
      lightView.resize(900, 1000);
      lightView.setSession(richSession());
      lightView.show();
      QVERIFY(QTest::qWaitForWindowExposed(&lightView));
      const QPixmap lightShot = lightView.grab();
      QVERIFY(!lightShot.isNull());
      lightShot.save(QStringLiteral("/tmp/opencode/thread-light-fixture.png"));
    }
    ThemeManager::instance().setTheme(QStringLiteral("charcoal-dark"));
  }

  // Tool rows respond to hover through their text and chevron, never a
  // full-row button wash; leaving eases the ink back instead of snapping.
  void rowHeadHoverLiftsTextWithoutWash()
  {
    ThreadView view;
    view.resize(900, 1000);
    view.setSession(richSession());
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    QWidget *group = rowWithProperty(&view, "rowKind", QStringLiteral("group"));
    QVERIFY(group);
    QTest::mouseClick(group, Qt::LeftButton, Qt::NoModifier, QPoint(10, 14));
    QTest::qWait(60);
    QWidget *row = rowWithProperty(&view, "toolCallId", QStringLiteral("call_1"));
    QVERIFY(row);
    QVERIFY(row->isVisible());
    QWidget *head = headOf(row);
    QVERIFY(head);
    QVERIFY(head->isVisible());
    QVERIFY(!head->property("hoverWash").isValid());

    const auto brightest = [](const QImage &image, const QRect &area) {
      int best = 0;
      for (int y = area.top(); y <= area.bottom() && y < image.height(); ++y) {
        for (int x = area.left(); x <= area.right() && x < image.width(); ++x) {
          const QColor color = image.pixelColor(x, y);
          best = qMax(best, color.red() + color.green() + color.blue());
        }
      }
      return best;
    };
    const QRect titleRect(30, 6, 34, 16);
    const QPoint blankProbe(head->width() - 60, 4);
    const QImage before = head->grab().toImage();
    const int baseline = brightest(before, titleRect);
    const QColor blankBefore = before.pixelColor(blankProbe);

    QHoverEvent enter(QEvent::HoverEnter, QPointF(40, 14), QPointF(40, 14), QPointF(40, 14));
    QCoreApplication::sendEvent(head, &enter);
    QTest::qWait(180);
    const QImage hovered = head->grab().toImage();
    const int lit = brightest(hovered, titleRect);
    QVERIFY2(lit > baseline + 8,
             qPrintable(QStringLiteral("hover text lift %1 -> %2").arg(baseline).arg(lit)));
    QCOMPARE(hovered.pixelColor(blankProbe), blankBefore);

    QHoverEvent leave(QEvent::HoverLeave, QPointF(40, 14), QPointF(40, 14), QPointF(40, 14));
    QCoreApplication::sendEvent(head, &leave);
    const int justLeft = brightest(head->grab().toImage(), titleRect);
    QVERIFY2(justLeft >= lit - 2,
             qPrintable(QStringLiteral("leave snapped: %1 -> %2").arg(lit).arg(justLeft)));
    QTest::qWait(240);
    const int settled = brightest(head->grab().toImage(), titleRect);
    QVERIFY2(settled <= baseline + 2,
             qPrintable(QStringLiteral("hover settle %1 -> %2").arg(baseline).arg(settled)));
  }

  // Regression: the usage popover is a translucent popup whose card fill
  // must be painted - labels used to float transparently over the thread.
  void usagePopoverIsOpaque()
  {
    ThreadView view;
    view.resize(900, 1000);
    view.setSession(richSession());
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    QAbstractButton *pill = nullptr;
    for (QAbstractButton *button : view.findChildren<QAbstractButton *>()) {
      if (button->toolTip() == QStringLiteral("Token usage for this turn")) pill = button;
    }
    QVERIFY(pill);
    QTest::mouseClick(pill, Qt::LeftButton);
    QTest::qWait(150);

    QWidget *pop = nullptr;
    for (QWidget *top : QApplication::topLevelWidgets()) {
      if (top == &view || !top->isVisible()) continue;
      if (hasLabelText(*top, QStringLiteral("TURN USAGE"))) pop = top;
    }
    QVERIFY(pop);
    const QImage image = pop->grab().toImage();
    QVERIFY(!image.isNull());
    // Card interior (away from text/shadow) must be fully opaque.
    QCOMPARE(image.pixelColor(12, 10).alpha(), 255);
    image.save(QStringLiteral("/tmp/opencode/usage-popover.png"));
  }

  void usagePopoverLabelsModelAndCost()
  {
    Session session = richSession();
    session.messages[1].extra[QStringLiteral("model")] = QStringLiteral("opencode/iceman-free");
    session.messages[1].usage[QStringLiteral("costUsd")] = 0.0123;
    ThreadView view;
    view.resize(900, 1000);
    view.setSession(session);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    QAbstractButton *pill = nullptr;
    for (QAbstractButton *button : view.findChildren<QAbstractButton *>()) {
      if (button->toolTip() == QStringLiteral("Token usage for this turn")) pill = button;
    }
    QVERIFY(pill);
    QTest::mouseClick(pill, Qt::LeftButton);
    QTest::qWait(150);
    QWidget *pop = nullptr;
    for (QWidget *top : QApplication::topLevelWidgets()) {
      if (top == &view || !top->isVisible()) continue;
      if (hasLabelText(*top, QStringLiteral("TURN USAGE"))) pop = top;
    }
    QVERIFY(pop);
    QVERIFY(hasLabelText(*pop, QStringLiteral("Model")));
    QVERIFY(hasLabelText(*pop, QStringLiteral("opencode/iceman-free")));
    QVERIFY(hasLabelText(*pop, QStringLiteral("Cost")));
    QVERIFY(hasLabelText(*pop, QStringLiteral("$0.0123")));
    pop->close();
  }

  // The entanglement brand mark: embedded SVG rasterizes (boot overlay
  // loads it via QImage) and the PNG slots are present and non-empty.
  void brandMarkLoads()
  {
    const QImage boot(QStringLiteral(":/resources/loading-mark.svg"));
    QVERIFY(!boot.isNull());
    bool sawOpaque = false;
    bool sawTransparent = false;
    for (int y = 0; y < boot.height() && !(sawOpaque && sawTransparent); y += 4) {
      for (int x = 0; x < boot.width() && !(sawOpaque && sawTransparent); x += 4) {
        const int alpha = boot.pixelColor(x, y).alpha();
        sawOpaque = sawOpaque || alpha > 200;
        sawTransparent = sawTransparent || alpha < 10;
      }
    }
    QVERIFY(sawOpaque);
    QVERIFY(sawTransparent);
    QVERIFY(!QPixmap(QStringLiteral(":/resources/app.png")).isNull());
    QVERIFY(!QPixmap(QStringLiteral(":/resources/mark.png")).isNull());
  }

  // Finished command calls render the terminal panel: chrome header with
  // status chip + copy action, split prompt lines, inset output.
  void finishedTerminalPanel()
  {
    ToolCall call;
    call.id = QStringLiteral("call_ls");
    call.name = QStringLiteral("bash");
    call.input = QJsonObject{{QStringLiteral("command"), QStringLiteral("ls src")}};
    call.output = QStringLiteral("main.cpp\nthreadview.cpp\n");
    call.status = QStringLiteral("done");

    Session session;
    session.id = QStringLiteral("s1");
    Message assistant;
    assistant.id = QStringLiteral("m1");
    assistant.role = QStringLiteral("assistant");
    assistant.content = QStringLiteral("Done.");
    assistant.toolCalls = {call};
    session.messages = {assistant};

    ThreadView view;
    view.resize(900, 700);
    view.setSession(session);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    QWidget *row = rowWithProperty(&view, "toolCallId", call.id);
    QVERIFY(row);
    QCOMPARE(row->property("toolTitle").toString(), QStringLiteral("Shell"));
    QTest::mouseClick(headOf(row), Qt::LeftButton, Qt::NoModifier, QPoint(20, 14));
    QTest::qWait(40);
    QTextEdit *card = nullptr;
    for (QTextEdit *edit : row->findChildren<QTextEdit *>()) {
      if (edit->isVisible()) { card = edit; break; }
    }
    QVERIFY(card); // opened by clicking the row head
    QVERIFY(card->toPlainText().contains(QStringLiteral("$ ls src")));
    QVERIFY(card->toPlainText().contains(QStringLiteral("main.cpp")));
    QVERIFY(card->height() <= 240);
    QHoverEvent hover(QEvent::HoverEnter, QPointF(10, 12), QPointF(10, 12), QPointF(10, 12));
    QCoreApplication::sendEvent(card, &hover);
    QTest::qWait(40);
    bool sawCopyButton = false;
    for (const QAbstractButton *button : card->findChildren<QAbstractButton *>()) {
      if (button->isVisible() && button->toolTip().startsWith(QStringLiteral("Copy "))) sawCopyButton = true;
    }
    QVERIFY(sawCopyButton);
    view.grab().save(QStringLiteral("/tmp/opencode/terminal-finished.png"));
  }

  // A replayed assistantStarted for the same request used to create a second
  // live bubble; the first stayed orphaned with its "Working for" timer.
  void duplicateBeginAssistantKeepsOneLiveBubble()
  {
    ThreadView view;
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    view.beginAssistant(QStringLiteral("req-1"), QStringLiteral("msg-1"));
    QVERIFY(view.hasLiveAssistant(QStringLiteral("req-1")));
    view.beginAssistant(QStringLiteral("req-1"), QStringLiteral("msg-1"));
    view.appendText(QStringLiteral("req-1"), QStringLiteral("hello"));
    QTest::qWait(20);

    int working = 0;
    for (QWidget *widget : view.findChildren<QWidget *>()) {
      if (widget->objectName() == QStringLiteral("workingLine") && widget->isVisible()) ++working;
    }
    QCOMPARE(working, 1);

    view.failAssistant(QStringLiteral("req-1"), QStringLiteral("Stopped"));
    QVERIFY(!view.hasLiveAssistant(QStringLiteral("req-1")));
  }

  void rateLimitWaitUsesWorkingLineWithoutRetryNotice()
  {
    ThreadView view;
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    view.beginAssistant(QStringLiteral("req-1"), QStringLiteral("msg-1"));
    const qint64 resetAt = QDateTime::currentMSecsSinceEpoch() + 60 * 1000;
    view.rateLimitStatus(QStringLiteral("req-1"), resetAt, QStringLiteral("Gateway rate limit exceeded"));
    QTest::qWait(650);

    QWidget *working = nullptr;
    for (QWidget *widget : view.findChildren<QWidget *>()) {
      if (widget->objectName() == QStringLiteral("workingLine") && widget->isVisible()) working = widget;
    }
    QVERIFY(working);
    QCOMPARE(working->property("status").toString(), QStringLiteral("Waiting"));
    QVERIFY(!hasLabelText(view, QStringLiteral("Retrying")));

    view.rateLimitStatus(QStringLiteral("req-1"), 0, QString());
    QTest::qWait(650);
    QCOMPARE(working->property("status").toString(), QStringLiteral("Thinking"));
    view.failAssistant(QStringLiteral("req-1"), QStringLiteral("Stopped"));
  }

  // A call left "running" when the turn dies must settle (no spinner, no
  // present-tense label) instead of shimmering forever above the error.
  void failedTurnSettlesRunningTools()
  {
    ThreadView view;
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    view.beginAssistant(QStringLiteral("req-1"), QStringLiteral("msg-1"));
    ToolCall call;
    call.id = QStringLiteral("call_1");
    call.name = QStringLiteral("bash");
    call.input = QJsonObject{{QStringLiteral("command"), QStringLiteral("sleep 5")}};
    call.status = QStringLiteral("running");
    view.toolStarted(QStringLiteral("req-1"), call);
    view.failAssistant(QStringLiteral("req-1"), QStringLiteral("Network unreachable"));

    QWidget *row = rowWithProperty(&view, "toolCallId", QStringLiteral("call_1"));
    QVERIFY(row);
    QCOMPARE(row->property("toolTag").toString(), QStringLiteral("Stopped"));
    QVERIFY(!row->property("toolRunning").toBool());
  }

  // A replayed tool part used to duplicate the row and inflate the group
  // summary ("Read 2 files" for one file).
  void replayedToolPartRendersOnce()
  {
    ToolCall read;
    read.id = QStringLiteral("call_1");
    read.name = QStringLiteral("read_file");
    read.input = QJsonObject{{QStringLiteral("path"), QStringLiteral("src/lexer.cpp")}};
    read.status = QStringLiteral("done");

    Session session;
    session.id = QStringLiteral("s1");
    Message assistant;
    assistant.id = QStringLiteral("m1");
    assistant.role = QStringLiteral("assistant");
    assistant.parts = QJsonArray{
        QJsonObject{{QStringLiteral("type"), QStringLiteral("reasoning")},
                    {QStringLiteral("text"), QStringLiteral("checking")}},
        QJsonObject{{QStringLiteral("type"), QStringLiteral("tool")}, {QStringLiteral("id"), QStringLiteral("call_1")}},
        QJsonObject{{QStringLiteral("type"), QStringLiteral("tool")}, {QStringLiteral("id"), QStringLiteral("call_1")}},
    };
    assistant.toolCalls = {read};
    session.messages = {assistant};

    ThreadView view;
    view.resize(900, 700);
    view.setSession(session);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    QWidget *group = rowWithProperty(&view, "rowKind", QStringLiteral("group"));
    QVERIFY(group);
    QCOMPARE(group->property("groupSummary").toString(), QStringLiteral("1 read · 1 thought"));
    QVERIFY(rowWithProperty(&view, "toolCallId", QStringLiteral("call_1")));
  }

  // Expanding the work-group head must only unfold the group; the rows
  // inside keep their own collapsed bodies.
  void expandingWorkGroupDoesNotExpandRows()
  {
    setTimelineDetailMode(QStringLiteral("compact"));
    Session session;
    session.id = QStringLiteral("s1");
    Message assistant;
    assistant.id = QStringLiteral("m1");
    assistant.role = QStringLiteral("assistant");
    QJsonArray parts;
    for (int i = 0; i < 3; ++i) {
      ToolCall call;
      call.id = QStringLiteral("call_%1").arg(i);
      call.name = QStringLiteral("bash");
      call.input = QJsonObject{{QStringLiteral("command"), QStringLiteral("echo %1").arg(i)}};
      call.output = QStringLiteral("line one\nline two\nline three");
      call.status = QStringLiteral("done");
      assistant.toolCalls.append(call);
      parts.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("tool")},
                               {QStringLiteral("id"), call.id}});
    }
    assistant.parts = parts;
    session.messages = {assistant};

    ThreadView view;
    view.resize(900, 700);
    view.setSession(session);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    QWidget *group = rowWithProperty(&view, "rowKind", QStringLiteral("group"));
    QVERIFY(group);
    QCOMPARE(group->property("groupSummary").toString(), QStringLiteral("3 shells"));
    QTest::mouseClick(group, Qt::LeftButton, Qt::NoModifier, QPoint(6, group->height() / 2));
    QTest::qWait(150);

    int visibleRows = 0;
    for (QWidget *row : view.findChildren<QWidget *>()) {
      if (row->property("toolCallId").isValid() && row->isVisible()) ++visibleRows;
    }
    QCOMPARE(visibleRows, 3);
    int visibleBodies = 0;
    for (const QPlainTextEdit *edit : view.findChildren<QPlainTextEdit *>()) {
      if (edit->isVisible()) ++visibleBodies;
    }
    QCOMPARE(visibleBodies, 0);
  }

  // Clicking a group head to expand it must not yank the transcript to the
  // bottom of the newly grown content.
  void expandingGroupKeepsScrollPosition()
  {
    setTimelineDetailMode(QStringLiteral("compact"));
    Session session;
    session.id = QStringLiteral("s1");
    Message assistant;
    assistant.id = QStringLiteral("m1");
    assistant.role = QStringLiteral("assistant");
    QJsonArray parts;
    for (int i = 0; i < 8; ++i) {
      ToolCall call;
      call.id = QStringLiteral("call_%1").arg(i);
      call.name = QStringLiteral("bash");
      call.input = QJsonObject{{QStringLiteral("command"), QStringLiteral("echo %1").arg(i)}};
      call.output = QStringLiteral("out");
      call.status = QStringLiteral("done");
      assistant.toolCalls.append(call);
      parts.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("tool")},
                               {QStringLiteral("id"), call.id}});
    }
    // A tall text block above the group so the transcript actually scrolls
    // even while the group is collapsed.
    QString tall;
    for (int i = 0; i < 40; ++i) tall += QStringLiteral("paragraph %1 with some words\n\n").arg(i);
    assistant.parts = QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                             {QStringLiteral("text"), tall}}};
    for (const QJsonValue &part : parts) assistant.parts.append(part);
    session.messages = {assistant};

    ThreadView view;
    view.resize(900, 260);
    view.setSession(session);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    auto *scroll = view.findChild<QScrollArea *>();
    QVERIFY(scroll);
    QScrollBar *bar = scroll->verticalScrollBar();
    bar->setValue(bar->maximum());
    const int before = bar->value();
    QVERIFY(before > 0);

    QWidget *group = rowWithProperty(&view, "rowKind", QStringLiteral("group"));
    QVERIFY(group);
    QCOMPARE(group->property("groupSummary").toString(), QStringLiteral("8 shells"));
    QTest::mouseClick(group, Qt::LeftButton, Qt::NoModifier, QPoint(6, group->height() / 2));
    QTest::qWait(200);
    QCOMPARE(bar->value(), before);
  }

  void rendersGoalRoundContinuationRow()
  {
    Session session;
    session.id = QStringLiteral("goal");
    session.title = QStringLiteral("Goal task");
    session.mode = QStringLiteral("agent");
    Message round;
    round.id = QStringLiteral("round-1");
    round.role = QStringLiteral("user");
    round.content = QStringLiteral("<goal_round>continue</goal_round>");
    round.extra[QStringLiteral("goalRound")] = true;
    round.extra[QStringLiteral("objective")] = QStringLiteral("Ship the native build");
    round.extra[QStringLiteral("roundsStarted")] = 1.0;
    round.extra[QStringLiteral("maxRounds")] = 8.0;
    session.messages = {round};

    ThreadView view;
    view.resize(900, 400);
    view.setSession(session);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    QTest::qWait(50);

    QLabel *rowLabel = nullptr;
    for (QLabel *label : view.findChildren<QLabel *>()) {
      if (label->text().contains(QStringLiteral("Goal round 1/8"))) rowLabel = label;
    }
    QVERIFY(rowLabel);
    QVERIFY2(rowLabel->width() > 100, "goal-round label must not collapse to zero width");
    QVERIFY(rowLabel->text().contains(QStringLiteral("continuing")));
  }

  void expandingLiveGroupHasNoStaleBottomSpace()
  {
    Session session;
    session.id = QStringLiteral("s1");
    for (int i = 0; i < 4; ++i) {
      Message u;
      u.id = QStringLiteral("u%1").arg(i);
      u.role = QStringLiteral("user");
      u.content = QStringLiteral("Continue from where you left off. The previous turn was interrupted. Do not repeat steps that already completed.");
      session.messages.append(u);
      Message hist;
      hist.id = QStringLiteral("h%1").arg(i);
      hist.role = QStringLiteral("assistant");
      QString tall;
      for (int k = 0; k < 12; ++k) tall += QStringLiteral("paragraph %1 with some words\n\n").arg(k);
      hist.content = tall;
      hist.parts = QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                          {QStringLiteral("text"), hist.content}}};
      session.messages.append(hist);
    }

    ThreadView view;
    view.resize(1000, 600);
    view.setSession(session);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    view.beginAssistant(QStringLiteral("r1"), QStringLiteral("m1"));
    for (int i = 0; i < 3; ++i) {
      ToolCall call;
      call.id = QStringLiteral("c%1").arg(i);
      call.name = QStringLiteral("bash");
      call.input = QJsonObject{{QStringLiteral("command"), QStringLiteral("echo %1").arg(i)}};
      call.output = QStringLiteral("out");
      call.status = QStringLiteral("done");
      view.toolStarted(QStringLiteral("r1"), call);
      view.toolFinished(QStringLiteral("r1"), call);
    }
    view.appendText(QStringLiteral("r1"),
                    QStringLiteral("The routine candidate arrives on TaskUpdated. Let me see how the Qt session handles that event and the surrounding wiring."));
    ToolCall tail;
    tail.id = QStringLiteral("ct");
    tail.name = QStringLiteral("read_file");
    tail.input = QJsonObject{{QStringLiteral("path"), QStringLiteral("src/session.cpp")}};
    tail.status = QStringLiteral("running");
    view.toolStarted(QStringLiteral("r1"), tail);
    QTest::qWait(150);

    auto *scroll = view.findChild<QScrollArea *>();
    QVERIFY(scroll);
    QScrollBar *bar = scroll->verticalScrollBar();
    bar->setValue(bar->maximum());
    QWidget *content = scroll->widget();

    ThinkingPanel *livePanel = nullptr;
    for (ThinkingPanel *p : view.findChildren<ThinkingPanel *>()) {
      if (p->isVisible()) livePanel = p;
    }
    QVERIFY(livePanel);
    QWidget *head = nullptr;
    for (QWidget *w : livePanel->findChildren<QWidget *>()) {
      if (!w->isVisible() || w->height() != 28 || w->width() < 100) continue;
      if (!head || w->mapTo(livePanel, QPoint(0, 0)).y() < head->mapTo(livePanel, QPoint(0, 0)).y()) head = w;
    }
    QVERIFY(head);
    QTest::mouseClick(head, Qt::LeftButton, Qt::NoModifier, QPoint(6, head->height() / 2));
    QTest::qWait(40);

    // The note row is built while the group is collapsed. It must report its
    // real one/two-line height as soon as the group expands, not the 384px cap
    // from a hidden narrow-width render.
    QTextEdit *note = nullptr;
    for (QTextEdit *edit : view.findChildren<QTextEdit *>()) {
      if (edit->isVisible() && edit->toPlainText().contains(QStringLiteral("routine candidate"))) note = edit;
    }
    QVERIFY(note);
    QVERIFY2(note->height() < 100, qPrintable(QString::number(note->height())));

    // No stale blank space after the last widget at the bottom of the transcript.
    bar->setValue(bar->maximum());
    QTest::qWait(150);
    QWidget *working = nullptr;
    for (QWidget *widget : view.findChildren<QWidget *>()) {
      if (widget->objectName() == QStringLiteral("workingLine") && widget->isVisible()) working = widget;
    }
    QWidget *last = working ? working : livePanel;
    const int bottom = last->mapTo(content, QPoint(0, last->height())).y();
    QVERIFY2(content->height() - bottom <= 80,
             qPrintable(QStringLiteral("content %1 bottom %2").arg(content->height()).arg(bottom)));
  }

  void shortUserMessageStaysOneLine()
  {
    // A wrapping QLabel's default size hint is roughly square, which wrapped
    // short user messages two lines early. The bubble must use the width its
    // text needs (up to the bubble cap) instead.
    Session session;
    session.id = QStringLiteral("s1");
    Message user;
    user.id = QStringLiteral("u1");
    user.role = QStringLiteral("user");
    user.content = QStringLiteral("understand this codebase");
    session.messages = {user};

    ThreadView view;
    view.resize(900, 700);
    view.setSession(session);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    QLabel *bubble = nullptr;
    for (QLabel *label : view.findChildren<QLabel *>()) {
      if (label->text().contains(QStringLiteral("understand this codebase"))) bubble = label;
    }
    QVERIFY(bubble);
    const QFontMetrics metrics(bubble->font());
    QVERIFY2(bubble->height() < metrics.lineSpacing() * 2,
             qPrintable(QStringLiteral("bubble %1x%2 line %3")
                            .arg(bubble->width()).arg(bubble->height()).arg(metrics.lineSpacing())));
  }

void clickingAttachmentChipRequestsFileOpen()
  {
    Session session;
    session.id = QStringLiteral("s1");
    Message user;
    user.id = QStringLiteral("u1");
    user.role = QStringLiteral("user");
    user.content = QStringLiteral("Here is the log");
    user.attachments = QJsonArray{
        QJsonObject{{QStringLiteral("name"), QStringLiteral("app.log")},
                    {QStringLiteral("path"), QStringLiteral("/tmp/app.log")}}};
    session.messages = {user};

    ThreadView view;
    view.resize(900, 700);
    view.setSession(session);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    QLabel *chipLabel = nullptr;
    for (QLabel *label : view.findChildren<QLabel *>()) {
      if (label->text() == QStringLiteral("app.log")) chipLabel = label;
    }
    QVERIFY(chipLabel);
    QSignalSpy spy(&view, &ThreadView::fileOpenRequested);
    QTest::mouseClick(chipLabel->parentWidget(), Qt::LeftButton);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.first().first().toString(), QStringLiteral("/tmp/app.log"));
  }

  void clickingAttachmentImageRequestsFileOpen()
  {
    QImage image(4, 4, QImage::Format_ARGB32);
    image.fill(Qt::red);
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    QVERIFY(image.save(&buffer, "PNG"));

    Session session;
    session.id = QStringLiteral("s1");
    Message user;
    user.id = QStringLiteral("u1");
    user.role = QStringLiteral("user");
    user.content = QStringLiteral("Here is a shot");
    user.attachments = QJsonArray{QJsonObject{
        {QStringLiteral("name"), QStringLiteral("shot.png")},
        {QStringLiteral("mime"), QStringLiteral("image/png")},
        {QStringLiteral("dataUrl"),
         QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64())}}};
    session.messages = {user};

    ThreadView view;
    view.resize(900, 700);
    view.setSession(session);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    QLabel *thumb = nullptr;
    for (QLabel *label : view.findChildren<QLabel *>()) {
      if (label->toolTip() == QStringLiteral("shot.png")) thumb = label;
    }
    QVERIFY(thumb);
    QSignalSpy spy(&view, &ThreadView::fileOpenRequested);
    QTest::mouseClick(thumb, Qt::LeftButton);
    QCOMPARE(spy.count(), 1);
    const QString path = spy.first().first().toString();
    QVERIFY(path.endsWith(QStringLiteral(".png")));
    QVERIFY(QFileInfo::exists(path));
  }

  void doubleClickingToolRowRequestsFileOpen()
  {
    Session session;
    session.id = QStringLiteral("s1");
    Message assistant;
    assistant.id = QStringLiteral("a1");
    assistant.role = QStringLiteral("assistant");
    ToolCall read;
    read.id = QStringLiteral("c1");
    read.name = QStringLiteral("read_file");
    read.input = QJsonObject{{QStringLiteral("path"), QStringLiteral("src/lexer.cpp")}};
    read.output = QStringLiteral("line one");
    read.status = QStringLiteral("done");
    assistant.toolCalls = {read};
    assistant.parts = QJsonArray{
        QJsonObject{{QStringLiteral("type"), QStringLiteral("tool")}, {QStringLiteral("id"), QStringLiteral("c1")}}};
    session.messages = {assistant};

    ThreadView view;
    view.resize(900, 700);
    view.setSession(session);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    QWidget *row = rowWithProperty(&view, "toolCallId", QStringLiteral("c1"));
    QVERIFY(row);
    QSignalSpy spy(&view, &ThreadView::fileOpenRequested);
    QTest::mouseDClick(headOf(row), Qt::LeftButton);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.first().first().toString(), QStringLiteral("src/lexer.cpp"));
  }

  void contentColumnMatchesDeepseekWidths()
  {
    // DeepSeek Harness: clamp(680, 64% of the conversation area, 880), with
    // the dragged preference overriding within 176px of the edges.
    ThreadView view;
    QSignalSpy columnSpy(&view, &ThreadView::columnWidthChanged);
    view.resize(1600, 800);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    QCOMPARE(view.contentWidth(), 880); // 64% of 1600 is 1024, capped
    // The composer bars follow the resolved column: MainWindow relies on
    // this signal after the thread receives its real size.
    QVERIFY(!columnSpy.isEmpty());
    QCOMPARE(columnSpy.last().first().toInt(), 880);

    view.resize(900, 800);
    QCOMPARE(view.contentWidth(), 680); // 64% of 900 is 576, floored
    QCOMPARE(columnSpy.last().first().toInt(), 680);

    view.resize(1600, 800);
    view.setContentWidthPreference(1200);
    QCOMPARE(view.contentWidth(), 1200);
    QCOMPARE(view.contentWidthPreference(), 1200);

    // The preference can never eat the edge budget.
    view.setContentWidthPreference(5000);
    QVERIFY(view.contentWidth() < 1500);
    QVERIFY(view.contentWidth() >= 1300);

    view.setContentWidthPreference(0); // back to adaptive
    QCOMPARE(view.contentWidth(), 880);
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
