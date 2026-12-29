#include "ui/thinkingpanel.h"
#include "ui/logoorb.h"
#include "ui/threadview.h"
#include "ui/widgets.h"

#include "filetesthelpers.h"

#include <QtTest>
#include <QAbstractButton>
#include <QClipboard>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QPushButton>
#include <QTemporaryDir>
#include <QLabel>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <QScrollBar>
#include <QTextEdit>
#include <QWheelEvent>

using namespace lazycoder;

namespace {

ToolCall makeTool(const QString &name, const QJsonObject &input, const QString &status = QStringLiteral("done"),
                  const QString &output = {})
{
  ToolCall call;
  call.id = QStringLiteral("call_") + name;
  call.name = name;
  call.input = input;
  call.status = status;
  call.output = output;
  return call;
}

ToolCall readCall(const QString &path, const QString &status = QStringLiteral("done"))
{
  return makeTool(QStringLiteral("read_file"), {{QStringLiteral("path"), path}}, status);
}

int countOverlappingWidgets(const QWidget &root)
{
  const QList<QWidget *> widgets = root.findChildren<QWidget *>();
  int overlaps = 0;
  for (int i = 0; i < widgets.size(); ++i) {
    const QWidget *a = widgets[i];
    if (!a->isVisible() || a->width() <= 0 || a->height() <= 0) continue;
    if (a->objectName() == QStringLiteral("conversationWidthHandle")) continue;
    const QRect ra = QRect(a->mapToGlobal(QPoint(0, 0)), a->size());
    for (int j = i + 1; j < widgets.size(); ++j) {
      const QWidget *b = widgets[j];
      if (!b->isVisible() || b->width() <= 0 || b->height() <= 0) continue;
      if (b->objectName() == QStringLiteral("conversationWidthHandle")) continue;
      if (a->isAncestorOf(b) || b->isAncestorOf(a)) continue;
      const QRect inter = ra.intersected(QRect(b->mapToGlobal(QPoint(0, 0)), b->size()));
      if (inter.width() > 8 && inter.height() > 4) ++overlaps;
    }
  }
  return overlaps;
}

QWidget *rowWithProperty(const QWidget *root, const char *name, const QString &value = QString())
{
  for (QWidget *widget : root->findChildren<QWidget *>()) {
    if (!widget->property(name).isValid()) continue;
    if (value.isEmpty() ? widget->property(name).toBool() : widget->property(name).toString() == value)
      return widget;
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

struct CardSnapshot {
  bool visible = false;
  bool thumbOk = false;
  QString name;
  QString meta;
  QString code;
};

CardSnapshot inspectFileCard(const QString &path, const QString &toolName,
                             const QString &status = QStringLiteral("done"),
                             const QString &output = QString(), bool turnRunning = false)
{
  CardSnapshot snapshot;
  ThinkingPanel panel;
  panel.resize(720, 320);
  panel.setRunning(turnRunning);
  ToolCall call = makeTool(toolName, {{QStringLiteral("path"), path}}, status, output);
  call.id = QStringLiteral("call_card_") + toolName;
  ThinkingPart part;
  part.kind = ThinkingPart::Tool;
  part.toolId = call.id;
  panel.setSteps({part}, {call});
  panel.show();
  if (!QTest::qWaitForWindowExposed(&panel)) {
    snapshot.code = QStringLiteral("not-exposed");
    return snapshot;
  }
  QWidget *row = rowWithProperty(&panel, "toolCallId", call.id);
  if (!row) {
    snapshot.code = QStringLiteral("no-row");
    return snapshot;
  }
  QWidget *card = row->findChild<QWidget *>(QStringLiteral("threadFileCard"));
  if (!card) {
    snapshot.code = QStringLiteral("no-card");
    return snapshot;
  }
  snapshot.visible = card->isVisible();
  auto *name = card->findChild<QLabel *>(QStringLiteral("fileCardName"));
  auto *meta = card->findChild<QLabel *>(QStringLiteral("fileCardMeta"));
  auto *thumb = card->findChild<QLabel *>(QStringLiteral("fileCardThumb"));
  snapshot.name = name ? name->text() : QString();
  snapshot.meta = meta ? meta->text() : QString();
  snapshot.thumbOk = thumb && !thumb->pixmap().isNull();
  return snapshot;
}

} // namespace

class TestThinkingPanel : public QObject {
  Q_OBJECT
private slots:
  void init() { setTimelineDetailMode(QStringLiteral("detailed")); }

  void toolRowTableTitlesAndSubtitles()
  {
    QCOMPARE(toolRowTitle(QStringLiteral("run_command")), QStringLiteral("Shell"));
    QCOMPARE(toolRowTitle(QStringLiteral("read_file")), QStringLiteral("Read"));
    QCOMPARE(toolRowTitle(QStringLiteral("list_files")), QStringLiteral("List"));
    QCOMPARE(toolRowTitle(QStringLiteral("glob_files")), QStringLiteral("Glob"));
    QCOMPARE(toolRowTitle(QStringLiteral("grep")), QStringLiteral("Grep"));
    QCOMPARE(toolRowTitle(QStringLiteral("search_files")), QStringLiteral("Grep"));
    QCOMPARE(toolRowTitle(QStringLiteral("edit_file")), QStringLiteral("Edit"));
    QCOMPARE(toolRowTitle(QStringLiteral("write_file")), QStringLiteral("Write"));
    QCOMPARE(toolRowTitle(QStringLiteral("patch")), QStringLiteral("Patch"));
    QCOMPARE(toolRowTitle(QStringLiteral("web_fetch")), QStringLiteral("Webfetch"));
    QCOMPARE(toolRowTitle(QStringLiteral("web_search")), QStringLiteral("Web Search"));
    QCOMPARE(toolRowTitle(QStringLiteral("preview_open")), QStringLiteral("Browser open"));
    QCOMPARE(toolRowTitle(QStringLiteral("preview_screenshot")), QStringLiteral("Browser screenshot"));
    QCOMPARE(toolRowTitle(QStringLiteral("preview_wait")), QStringLiteral("Browser wait"));
    QCOMPARE(toolRowTitle(QStringLiteral("preview_viewport")), QStringLiteral("Browser viewport"));

    QCOMPARE(toolRowSubtitle(makeTool(QStringLiteral("run_command"),
                                      {{QStringLiteral("command"), QStringLiteral("for i in 1 2 3; do echo $i; done")}})),
             QStringLiteral("for i in 1 2 3; do echo $i; done"));
    QCOMPARE(toolRowSubtitle(readCall(QStringLiteral("src/lexer.cpp"))), QStringLiteral("src/lexer.cpp"));
    QCOMPARE(toolRowSubtitle(makeTool(QStringLiteral("list_files"), {{QStringLiteral("path"), QStringLiteral("src")}})),
             QStringLiteral("src"));
    QCOMPARE(toolRowSubtitle(makeTool(QStringLiteral("glob_files"), {{QStringLiteral("pattern"), QStringLiteral("**/*.cpp")}})),
             QStringLiteral("**/*.cpp"));
    QCOMPARE(toolRowSubtitle(makeTool(QStringLiteral("grep"), {{QStringLiteral("pattern"), QStringLiteral("TODO")}},
                                      QStringLiteral("done"), QStringLiteral("a.cpp:1: TODO\nb.cpp:2: TODO"))),
             QStringLiteral("TODO · 2 matches"));
    QCOMPARE(toolRowSubtitle(makeTool(QStringLiteral("edit_file"), {{QStringLiteral("path"), QStringLiteral("src/main.cpp")}})),
             QStringLiteral("src/main.cpp, +0 -0"));
    const ToolCall edited = makeTool(QStringLiteral("edit_file"),
                                     {{QStringLiteral("path"), QStringLiteral("src/main.cpp")}});
    QJsonObject d{{QStringLiteral("path"), QStringLiteral("src/main.cpp")}};
    d[QStringLiteral("before")] = QStringLiteral("a\n");
    d[QStringLiteral("after")] = QStringLiteral("a\nb\n");
    ToolCall editedWithDiff = edited;
    editedWithDiff.extra[QStringLiteral("diff")] = d;
    QCOMPARE(toolRowSubtitle(editedWithDiff), QStringLiteral("src/main.cpp, +1 -0"));
    QCOMPARE(toolRowSubtitle(makeTool(QStringLiteral("web_fetch"), {{QStringLiteral("url"), QStringLiteral("https://example.test")}})),
             QStringLiteral("https://example.test"));
    QCOMPARE(toolRowSubtitle(makeTool(QStringLiteral("web_search"), {{QStringLiteral("query"), QStringLiteral("qt6 widgets")}})),
             QStringLiteral("qt6 widgets"));
  }

  void screenshotThumbParsesAcpImageSuffix()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString shot = dir.filePath(QStringLiteral("shot.png"));
    QImage image(320, 180, QImage::Format_ARGB32);
    image.fill(Qt::red);
    QVERIFY(image.save(shot, "PNG"));

    ThinkingPanel panel;
    panel.resize(720, 300);
    ToolCall call = makeTool(QStringLiteral("preview_screenshot"), QJsonObject(),
                             QStringLiteral("done"),
                             QStringLiteral("{\n  \"screenshotPath\": \"%1\"\n}\n[ACP image (image/png)]")
                                 .arg(shot));
    ThinkingPart part;
    part.kind = ThinkingPart::Tool;
    part.toolId = call.id;
    panel.setRunning(false);
    panel.setSteps({part}, {call});
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));

    QWidget *row = rowWithProperty(&panel, "screenshotPath", shot);
    QVERIFY(row);
    auto *thumb = panel.findChild<QLabel *>(QStringLiteral("toolScreenshotThumb"));
    QVERIFY(thumb);
    QVERIFY(!thumb->pixmap().isNull());
  }

  void browserMarkerThumbnailAndStop()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString shot = dir.filePath(QStringLiteral("shot.png"));
    QImage image(320, 180, QImage::Format_ARGB32);
    image.fill(Qt::red);
    QVERIFY(image.save(shot, "PNG"));

    ThinkingPanel panel;
    panel.resize(720, 500);
    bool stopped = false;
    panel.onStopBrowser = [&stopped] { stopped = true; };

    ToolCall call = makeTool(QStringLiteral("preview_screenshot"), QJsonObject(),
                             QStringLiteral("running"));
    call.extra[QStringLiteral("screenshotPath")] = shot;
    ThinkingPart part;
    part.kind = ThinkingPart::Tool;
    part.toolId = call.id;
    panel.setRunning(true);
    panel.setSteps({part}, {call});
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));

    auto *marker = panel.findChild<QWidget *>(QStringLiteral("browserUseMarker"));
    QVERIFY(marker);
    QVERIFY(marker->isVisible());
    QVERIFY(panel.property("browserActive").toBool());
    auto *stop = panel.findChild<QPushButton *>(QStringLiteral("browserStopButton"));
    QVERIFY(stop);
    QVERIFY(stop->isVisible());
    QTest::mouseClick(stop, Qt::LeftButton);
    QVERIFY(stopped);

    QWidget *row = rowWithProperty(&panel, "screenshotPath", shot);
    QVERIFY(row);
    auto *thumb = panel.findChild<QLabel *>(QStringLiteral("toolScreenshotThumb"));
    QVERIFY(thumb);
    QVERIFY(thumb->isVisible());
    QVERIFY(!thumb->pixmap().isNull());
    QVERIFY(thumb->pixmap().width() <= 280);

    ToolCall done = call;
    done.status = QStringLiteral("done");
    panel.setSteps({part}, {done});
    QCoreApplication::processEvents();
    QVERIFY(!marker->isVisible());
    QVERIFY(!panel.property("browserActive").toBool());

    // Non-browser tools never show the browser-use marker.
    ToolCall shell = makeTool(QStringLiteral("run_command"),
                              QJsonObject{{QStringLiteral("command"), QStringLiteral("sleep 1")}},
                              QStringLiteral("running"));
    ThinkingPart shellPart;
    shellPart.kind = ThinkingPart::Tool;
    shellPart.toolId = shell.id;
    panel.setSteps({shellPart}, {shell});
    QCoreApplication::processEvents();
    QVERIFY(!marker->isVisible());
  }

  void toolRowTagsAndHeading()
  {
    bool danger = false;
    ToolCall nonzero = makeTool(QStringLiteral("run_command"), {{QStringLiteral("command"), QStringLiteral("false")}},
                                QStringLiteral("done"), QStringLiteral("boom\n[exit 2]"));
    QCOMPARE(toolRowTag(nonzero, false, &danger), QStringLiteral("Exit 2"));
    QVERIFY(danger);
    ToolCall zero = makeTool(QStringLiteral("run_command"), {{QStringLiteral("command"), QStringLiteral("true")}},
                             QStringLiteral("done"), QStringLiteral("[exit 0]"));
    QCOMPARE(toolRowTag(zero, false, &danger), QString());
    QVERIFY(!danger);
    ToolCall timedOut = makeTool(QStringLiteral("run_command"), {{QStringLiteral("command"), QStringLiteral("sleep 99")}},
                                 QStringLiteral("failed"), QStringLiteral("Command timed out after 20s.\n[exit signal]"));
    QCOMPARE(toolRowTag(timedOut, false, &danger), QStringLiteral("Timed out"));
    QVERIFY(danger);
    ToolCall stuck = makeTool(QStringLiteral("run_command"), {}, QStringLiteral("running"));
    QCOMPARE(toolRowTag(stuck, true, &danger), QStringLiteral("Stopped"));
    QVERIFY(!danger);

    QCOMPARE(reasoningHeading(QStringLiteral("intro\n## Plan the fix\nmore\n**Bold heading**\nbody")),
             QStringLiteral("Bold heading"));
    QCOMPARE(reasoningHeading(QStringLiteral("no heading here")), QString());
  }

  void livePanelRendersSteps()
  {
    ThinkingPanel panel;
    panel.resize(720, 400);
    panel.setRunning(true);
    panel.setElapsed(3000);

    const ToolCall running = readCall(QStringLiteral("src/lexer.cpp"), QStringLiteral("running"));
    QVector<ThinkingPart> parts;
    ThinkingPart reasoning;
    reasoning.kind = ThinkingPart::Reasoning;
    reasoning.text = QStringLiteral("## Reading the lexer\nNeed to check the lexer first.");
    parts.append(reasoning);
    ThinkingPart tool;
    tool.kind = ThinkingPart::Tool;
    tool.toolId = running.id;
    parts.append(tool);

    panel.setSteps(parts, {running});
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QVERIFY(panel.isVisible());
    QVERIFY(panel.sizeHint().height() >= 0);
    QTest::qWait(120);

    const QPixmap shot = panel.grab();
    QVERIFY(!shot.isNull());
    shot.save(QStringLiteral("/tmp/opencode/thinkingpanel-fixture.png"));
  }

  void streamingStepsDoNotOverlap()
  {
    ThreadView view;
    view.resize(1100, 900);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    view.beginAssistant(QStringLiteral("r1"), QStringLiteral("m1"));
    const QString chunk =
        QStringLiteral("Exploring the codebase structure. I need to read the key files in parallel "
                       "to get a clear picture of how this project fits together before I explain it. ");
    const auto commandCall = [](const QString &id, const QString &status) {
      ToolCall call;
      call.id = id;
      call.name = QStringLiteral("run_command");
      call.input = {{QStringLiteral("command"), QStringLiteral("sed -n 1,5 file.txt")}};
      call.status = status;
      return call;
    };
    for (int i = 0; i < 6; ++i) view.appendReasoning(QStringLiteral("r1"), chunk);
    view.toolStarted(QStringLiteral("r1"), commandCall(QStringLiteral("c1"), QStringLiteral("running")));
    for (int i = 0; i < 4; ++i) view.appendReasoning(QStringLiteral("r1"), chunk);
    view.toolStarted(QStringLiteral("r1"), commandCall(QStringLiteral("c2"), QStringLiteral("running")));
    view.appendText(QStringLiteral("r1"), QStringLiteral("Here is the summary of the codebase. "));

    QTest::qWait(400);
    QCOMPARE(countOverlappingWidgets(view), 0);
    QVERIFY(view.grab().save(QStringLiteral("/tmp/opencode/thread-live-fixture.png")));
  }

  void thoughtRowStreamingAndCloseOnEnd()
  {
    ThinkingPanel panel;
    panel.resize(700, 400);
    panel.setRunning(true);
    ThinkingPart reasoning;
    reasoning.kind = ThinkingPart::Reasoning;
    reasoning.text = QStringLiteral("## Heading one\nStreaming thought body text.");
    QVector<ThinkingPart> parts{reasoning};
    panel.setSteps(parts, {});
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QWidget *row = rowWithProperty(&panel, "rowKind", QStringLiteral("thought"));
    QVERIFY(row);
    QCOMPARE(row->property("rowTitle").toString(), QStringLiteral("Thinking"));
    QCOMPARE(row->property("heading").toString(), QStringLiteral("Heading one"));

    QTextEdit *body = nullptr;
    for (QTextEdit *edit : panel.findChildren<QTextEdit *>()) {
      if (edit->document()->toPlainText().contains(QStringLiteral("Streaming thought body"))
          && edit->objectName() != QStringLiteral("workingLine")) {
        body = edit;
        break;
      }
    }
    QVERIFY(body);
    QVERIFY(!body->isVisible()); // collapsed by default

    QTest::mouseClick(headOf(row), Qt::LeftButton, Qt::NoModifier, QPoint(10, 14));
    QTest::qWait(30);
    QVERIFY(body->isVisible());

    // A tool after the thought ends streaming: the Kimi rule closes it.
    ToolCall tool = readCall(QStringLiteral("a.cpp"), QStringLiteral("running"));
    tool.id = QStringLiteral("call_a");
    ThinkingPart toolPart;
    toolPart.kind = ThinkingPart::Tool;
    toolPart.toolId = tool.id;
    panel.setSteps({reasoning, toolPart}, {tool});
    QTRY_VERIFY_WITH_TIMEOUT(!body->isVisible(), 400);
    QCOMPARE(row->property("rowTitle").toString(), QStringLiteral("Thought"));
  }

  void workingLineStatusHoldAndOrb()
  {
    WorkingLine line;
    line.resize(520, 36);
    line.show();
    QVERIFY(QTest::qWaitForWindowExposed(&line));
    LogoOrb *orb = line.findChild<LogoOrb *>();
    QVERIFY(orb);
    QCOMPARE(orb->size(), QSize(20, 20));
    line.setRunning(true);
    line.setHeading(QStringLiteral("Reading files"));
    QCOMPARE(line.height(), 36);

    QTest::qWait(550);
    line.setStatus(QStringLiteral("Working"));
    QTest::qWait(120);
    QCOMPARE(line.statusText(), QStringLiteral("Thinking")); // 250 ms hold
    QTRY_COMPARE_WITH_TIMEOUT(line.statusText(), QStringLiteral("Working"), 800);
    // Shown status holds for at least 500 ms.
    line.setStatus(QStringLiteral("Thinking"));
    QTest::qWait(200);
    QCOMPARE(line.statusText(), QStringLiteral("Working"));
    QTRY_COMPARE_WITH_TIMEOUT(line.statusText(), QStringLiteral("Thinking"), 900);
    line.setRunning(false);
    line.hide();
    QVERIFY(!orb->isRunning());
  }

  void subagentRowOpensChild()
  {
    ToolCall task = makeTool(QStringLiteral("task"),
                             {{QStringLiteral("prompt"), QStringLiteral("look into it")},
                              {QStringLiteral("description"), QStringLiteral("Investigate")}},
                             QStringLiteral("done"), QStringLiteral("findings"));
    task.id = QStringLiteral("call_task");
    task.extra[QStringLiteral("subagentSessionId")] = QStringLiteral("child-1");

    ThreadView view;
    QSignalSpy spy(&view, &ThreadView::openSubagentRequested);
    view.resize(900, 600);
    Session session;
    Message assistant;
    assistant.role = QStringLiteral("assistant");
    assistant.content = QStringLiteral("done");
    assistant.toolCalls = {task};
    session.messages = {assistant};
    view.setSession(session);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    QWidget *card = rowWithProperty(&view, "toolCallId", task.id);
    QVERIFY(card);
    QWidget *head = card;
    for (QObject *child : card->children()) {
      if (auto *childWidget = qobject_cast<QWidget *>(child)) {
        if (childWidget->height() >= 20 && childWidget->height() <= 32 && childWidget->width() > 0) {
          head = childWidget;
          break;
        }
      }
    }
    QTest::mouseClick(head, Qt::LeftButton, Qt::NoModifier,
                      QPoint(head->width() / 2, head->height() / 2));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("child-1"));

    ThinkingPanel panel;
    QString opened;
    panel.onOpenSubagent = [&opened](const QString &id) { opened = id; };
    panel.resize(900, 400);
    panel.setRunning(true);
    ThinkingPart part;
    part.kind = ThinkingPart::Tool;
    part.toolId = task.id;
    panel.setSteps({part}, {task});
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QTest::qWait(60);
    QWidget *step = rowWithProperty(&panel, "toolCallId", task.id);
    QVERIFY(step);
    QTest::mouseClick(headOf(step), Qt::LeftButton, Qt::NoModifier,
                      QPoint(step->width() / 2, 14));
    QCOMPARE(opened, QStringLiteral("child-1"));
  }

  void shellCardStreamsAndCopies()
  {
    ToolCall call = makeTool(QStringLiteral("run_command"),
                             {{QStringLiteral("command"), QStringLiteral("echo one")}},
                             QStringLiteral("running"));
    call.id = QStringLiteral("call_shell");
    ThinkingPart part;
    part.kind = ThinkingPart::Tool;
    part.toolId = call.id;

    ThinkingPanel panel;
    panel.resize(800, 500);
    panel.setRunning(true);
    panel.setSteps({part}, {call});
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QTest::qWait(80);

    QWidget *row = rowWithProperty(&panel, "toolCallId", call.id);
    QVERIFY(row);
    QCOMPARE(row->property("toolTitle").toString(), QStringLiteral("Shell"));
    QCOMPARE(row->property("toolSubtitle").toString(), QStringLiteral("echo one"));

    QTextEdit *card = nullptr;
    for (QTextEdit *edit : row->findChildren<QTextEdit *>()) {
      if (edit->isVisible()) { card = edit; break; }
    }
    QVERIFY(!card); // shell rows start collapsed
    QTest::mouseClick(headOf(row), Qt::LeftButton, Qt::NoModifier, QPoint(20, 14));
    QTest::qWait(30);
    QCOMPARE(row->property("toolSubtitle").toString(), QString()); // expanded hides subtitle
    for (QTextEdit *edit : row->findChildren<QTextEdit *>()) {
      if (edit->isVisible()) { card = edit; break; }
    }
    QVERIFY(card);
    QVERIFY2(card->toPlainText().contains(QStringLiteral("$ echo one")), qPrintable(card->toPlainText()));
    QVERIFY(card->toPlainText().contains(QStringLiteral("Waiting for output…")));
    QVERIFY(card->height() <= 240);

    panel.appendToolOutput(call.id, QStringLiteral("one\n"));
    QTRY_VERIFY_WITH_TIMEOUT(card->toPlainText().contains(QStringLiteral("one")), 1000);
    panel.appendToolOutput(call.id, QStringLiteral("two\n"));
    QTRY_VERIFY_WITH_TIMEOUT(card->toPlainText().contains(QStringLiteral("two")), 1000);

    ToolCall done = call;
    done.status = QStringLiteral("done");
    done.output = QStringLiteral("one\ntwo\n[exit 0]");
    panel.updateTool(done);
    QTRY_VERIFY_WITH_TIMEOUT(card->toPlainText().contains(QStringLiteral("two")), 1000);
    QVERIFY(!card->toPlainText().contains(QStringLiteral("[exit 0]")));
    QVERIFY(card->height() <= 240);

    // Hover reveals the per-section copy buttons.
    QHoverEvent hover(QEvent::HoverEnter, QPointF(10, 12), QPointF(10, 12), QPointF(10, 12));
    QCoreApplication::sendEvent(card, &hover);
    QTest::qWait(30);
    QAbstractButton *outCopy = nullptr;
    QAbstractButton *cmdCopy = nullptr;
    for (QAbstractButton *button : card->findChildren<QAbstractButton *>()) {
      if (!button->isVisible()) continue;
      if (button->toolTip() == QStringLiteral("Copy output")) outCopy = button;
      if (button->toolTip() == QStringLiteral("Copy command")) cmdCopy = button;
    }
    QVERIFY(cmdCopy);
    QVERIFY(outCopy);
    QTest::mouseClick(outCopy, Qt::LeftButton);
    QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("one\ntwo"));
    QCOMPARE(outCopy->text(), QStringLiteral("Copied"));
    QTest::mouseClick(cmdCopy, Qt::LeftButton);
    QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("echo one"));

    // Many lines stay capped at 240 px and scroll together.
    QStringList many;
    for (int i = 0; i < 60; ++i) many << QStringLiteral("line %1").arg(i);
    panel.appendToolOutput(call.id, many.join(QLatin1Char('\n')) + QLatin1Char('\n'));
    // finished call ignores late chunks
    QTest::qWait(80);
    QVERIFY(!card->toPlainText().contains(QStringLiteral("line 59")));
  }

  void shellCardNoOutputAndStopped()
  {
    ToolCall call = makeTool(QStringLiteral("bash"),
                             {{QStringLiteral("command"), QStringLiteral("true")}},
                             QStringLiteral("done"), QStringLiteral("[exit 0]"));
    call.id = QStringLiteral("call_none");
    ThinkingPart part;
    part.kind = ThinkingPart::Tool;
    part.toolId = call.id;

    ThinkingPanel panel;
    panel.resize(700, 300);
    panel.setRunning(false);
    panel.setSteps({part}, {call});
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QWidget *row = rowWithProperty(&panel, "toolCallId", call.id);
    QVERIFY(row);
    QTest::mouseClick(headOf(row), Qt::LeftButton, Qt::NoModifier, QPoint(20, 14));
    QTest::qWait(30);
    QTextEdit *card = nullptr;
    for (QTextEdit *edit : panel.findChildren<QTextEdit *>()) {
      if (edit->isVisible()) { card = edit; break; }
    }
    QVERIFY(card);
    QVERIFY(card->toPlainText().contains(QStringLiteral("(no output)")));
    QCOMPARE(row->property("toolTag").toString(), QString());

    ToolCall running = makeTool(QStringLiteral("bash"),
                                {{QStringLiteral("command"), QStringLiteral("sleep 5")}},
                                QStringLiteral("running"));
    running.id = QStringLiteral("call_stop");
    ThinkingPart stopPart;
    stopPart.kind = ThinkingPart::Tool;
    stopPart.toolId = running.id;
    panel.setSteps({stopPart}, {running});
    QWidget *stopped = rowWithProperty(&panel, "toolCallId", running.id);
    QVERIFY(stopped);
    QCOMPARE(stopped->property("toolTag").toString(), QStringLiteral("Stopped"));
    QVERIFY(!stopped->property("toolRunning").toBool());
  }

  void groupingDetailedAndCompact()
  {
    auto callsAndParts = []() {
      QVector<ToolCall> tools;
      QVector<ThinkingPart> parts;
      auto add = [&](ToolCall call) {
        tools.append(call);
        ThinkingPart p;
        p.kind = ThinkingPart::Tool;
        p.toolId = call.id;
        parts.append(p);
      };
      ThinkingPart thought;
      thought.kind = ThinkingPart::Reasoning;
      thought.text = QStringLiteral("**Plan**\nCheck the files.");
      parts.append(thought);
      ToolCall r1 = readCall(QStringLiteral("a.cpp"));
      r1.id = QStringLiteral("r1");
      ToolCall r2 = readCall(QStringLiteral("b.cpp"));
      r2.id = QStringLiteral("r2");
      add(r1);
      add(r2);
      ToolCall grep = makeTool(QStringLiteral("grep"), {{QStringLiteral("pattern"), QStringLiteral("TODO")}},
                               QStringLiteral("done"), QStringLiteral("a:1 TODO"));
      grep.id = QStringLiteral("g1");
      add(grep);
      ToolCall shell = makeTool(QStringLiteral("run_command"), {{QStringLiteral("command"), QStringLiteral("echo hi")}},
                                QStringLiteral("done"), QStringLiteral("hi\n[exit 0]"));
      shell.id = QStringLiteral("s1");
      add(shell);
      ToolCall edit = makeTool(QStringLiteral("edit_file"), {{QStringLiteral("path"), QStringLiteral("a.cpp")}});
      edit.id = QStringLiteral("e1");
      add(edit);
      return std::make_pair(parts, tools);
    };

    auto [parts, tools] = callsAndParts();
    ThinkingPanel panel;
    panel.resize(700, 500);
    panel.setRunning(false);
    panel.setSteps(parts, tools);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));

    QWidget *group = rowWithProperty(&panel, "rowKind", QStringLiteral("group"));
    QVERIFY(group);
    QCOMPARE(group->property("rowTitle").toString(), QStringLiteral("Explored"));
    QCOMPARE(group->property("groupSummary").toString(),
             QStringLiteral("2 reads · 1 search · 1 thought"));
    QWidget *shellRow = rowWithProperty(&panel, "toolCallId", QStringLiteral("s1"));
    QVERIFY(shellRow);
    QVERIFY(shellRow->isVisible());
    QWidget *readRow = rowWithProperty(&panel, "toolCallId", QStringLiteral("r1"));
    QVERIFY(readRow);
    QVERIFY(!readRow->isVisible()); // grouped, collapsed
    QWidget *editRow = rowWithProperty(&panel, "toolCallId", QStringLiteral("e1"));
    QVERIFY(editRow);
    QVERIFY(editRow->isVisible());

    // Click the group head to open, then user choice persists.
    QTest::mouseClick(group, Qt::LeftButton, Qt::NoModifier, QPoint(10, 14));
    QTest::qWait(50);
    QVERIFY(readRow->isVisible());
    QTest::mouseClick(group, Qt::LeftButton, Qt::NoModifier, QPoint(10, 14));
    QTest::qWait(50);
    QVERIFY(!readRow->isVisible());
    panel.setSteps(parts, tools);
    QTest::qWait(28);
    QVERIFY(!readRow->isVisible()); // user choice was kept

    // Compact groups everything and starts collapsed.
    setTimelineDetailMode(QStringLiteral("compact"));
    ThinkingPanel compactPanel;
    compactPanel.resize(700, 500);
    compactPanel.setRunning(false);
    compactPanel.setSteps(parts, tools);
    compactPanel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&compactPanel));
    QWidget *cgroup = rowWithProperty(&compactPanel, "rowKind", QStringLiteral("group"));
    QVERIFY(cgroup);
    QCOMPARE(cgroup->property("groupOpen").toBool(), false);
    QWidget *cshell = rowWithProperty(&compactPanel, "toolCallId", QStringLiteral("s1"));
    QVERIFY(cshell);
    QVERIFY(!cshell->isVisible());
    QTest::mouseClick(cgroup, Qt::LeftButton, Qt::NoModifier, QPoint(10, 14));
    QTest::qWait(50);
    QVERIFY(cshell->isVisible());
  }

  void liveToolOutputRoutesThroughThreadView()
  {
    ThreadView view;
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.beginAssistant(QStringLiteral("req-live"), QStringLiteral("msg-live"));

    ToolCall call = makeTool(QStringLiteral("run_command"),
                             {{QStringLiteral("command"), QStringLiteral("echo alpha")}},
                             QStringLiteral("running"));
    call.id = QStringLiteral("call_live");
    view.toolStarted(QStringLiteral("req-live"), call);
    QTest::qWait(30);
    QWidget *row = rowWithProperty(&view, "toolCallId", call.id);
    QVERIFY(row);
    QTest::mouseClick(headOf(row), Qt::LeftButton, Qt::NoModifier, QPoint(20, 14));
    QTest::qWait(30);
    view.toolOutput(QStringLiteral("req-live"), call.id, QStringLiteral("alpha\n"));
    QTRY_VERIFY_WITH_TIMEOUT([&] {
      for (QTextEdit *edit : view.findChildren<QTextEdit *>()) {
        if (edit->isVisible() && edit->toPlainText().contains(QStringLiteral("alpha"))) return true;
      }
      return false;
    }(), 1000);

    ToolCall done = call;
    done.status = QStringLiteral("done");
    done.output = QStringLiteral("alpha\nbeta\n[exit 0]");
    view.toolFinished(QStringLiteral("req-live"), done);
    QTest::qWait(80);
    bool sawBeta = false;
    for (QTextEdit *edit : view.findChildren<QTextEdit *>()) {
      if (edit->isVisible() && edit->toPlainText().contains(QStringLiteral("beta"))) sawBeta = true;
    }
    QVERIFY(sawBeta);
    // Late chunks after the call finished are ignored.
    view.toolOutput(QStringLiteral("req-live"), call.id, QStringLiteral("late-chunk\n"));
    QTest::qWait(80);
    for (QTextEdit *edit : view.findChildren<QTextEdit *>()) {
      QVERIFY(!edit->toPlainText().contains(QStringLiteral("late-chunk")));
    }
  }

  void threadFileCardCoversNonCodeEdits()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString pngPath = dir.filePath(QStringLiteral("chart.png"));
    QVERIFY(filetest::writeBytes(pngPath, filetest::makePngBytes(24, 24, Qt::red)));
    const QString htmlPath = dir.filePath(QStringLiteral("page.html"));
    QVERIFY(filetest::writeText(htmlPath, QStringLiteral("<h1>Hi</h1>")));
    const QString mdPath = dir.filePath(QStringLiteral("notes.md"));
    QVERIFY(filetest::writeText(mdPath, QStringLiteral("# Notes\n")));
    const QString csvPath = dir.filePath(QStringLiteral("data.csv"));
    QVERIFY(filetest::writeText(csvPath, QStringLiteral("a,b\n1,2\n")));
    const QString zipPath = dir.filePath(QStringLiteral("bundle.zip"));
    QVERIFY(filetest::writeBytes(
        zipPath, filetest::makeZipStored({{QStringLiteral("a.txt"), QByteArray("x")}})));
    const QString pdfPath = dir.filePath(QStringLiteral("doc.pdf"));
    QVERIFY(filetest::writeBytes(pdfPath, filetest::minimalPdf()));
    const QString xlsxPath = dir.filePath(QStringLiteral("sheet.xlsx"));
    QVERIFY(filetest::writeBytes(xlsxPath, filetest::makeXlsx()));
    const QString docxPath = dir.filePath(QStringLiteral("report.docx"));
    QVERIFY(filetest::writeBytes(docxPath, filetest::makeDocx()));

    struct Sample {
      QString path;
      QString tool;
      QString label;
    };
    const QVector<Sample> samples{
        {pngPath, QStringLiteral("write_file"), QStringLiteral("Image")},
        {htmlPath, QStringLiteral("write_file"), QStringLiteral("HTML page")},
        {mdPath, QStringLiteral("edit_file"), QStringLiteral("Markdown document")},
        {csvPath, QStringLiteral("write_file"), QStringLiteral("CSV spreadsheet")},
        {zipPath, QStringLiteral("write_file"), QStringLiteral("ZIP archive")},
        {pdfPath, QStringLiteral("write_file"), QStringLiteral("PDF document")},
        {xlsxPath, QStringLiteral("write_file"), QStringLiteral("Spreadsheet")},
        {docxPath, QStringLiteral("edit_file"), QStringLiteral("Office document")},
    };
    for (const Sample &sample : samples) {
      const CardSnapshot card = inspectFileCard(sample.path, sample.tool);
      QVERIFY2(card.visible, qPrintable(sample.path + QStringLiteral(": ") + card.code));
      QCOMPARE(card.name, QFileInfo(sample.path).fileName());
      QVERIFY2(card.meta.contains(sample.label), qPrintable(card.meta));
      QVERIFY2(card.thumbOk, qPrintable(sample.path + QStringLiteral(": missing thumbnail")));
    }

    // Plain source, JSON, binaries, reads, running and failed calls stay hidden.
    const QString txtPath = dir.filePath(QStringLiteral("notes.txt"));
    QVERIFY(filetest::writeText(txtPath, QStringLiteral("plain text\n")));
    const QString jsonPath = dir.filePath(QStringLiteral("data.json"));
    QVERIFY(filetest::writeText(jsonPath, QStringLiteral("{\"a\":1}\n")));
    const QString exePath = dir.filePath(QStringLiteral("tool.exe"));
    QVERIFY(filetest::writeBytes(exePath, QByteArray("MZ")));
    QVERIFY(!inspectFileCard(txtPath, QStringLiteral("write_file")).visible);
    QVERIFY(!inspectFileCard(jsonPath, QStringLiteral("write_file")).visible);
    QVERIFY(!inspectFileCard(exePath, QStringLiteral("write_file")).visible);
    QVERIFY(!inspectFileCard(pngPath, QStringLiteral("read_file")).visible);
    QVERIFY(!inspectFileCard(dir.filePath(QStringLiteral("missing.png")),
                             QStringLiteral("write_file"))
                 .visible);
    QVERIFY(!inspectFileCard(pngPath, QStringLiteral("write_file"), QStringLiteral("running"),
                             QString(), true)
                 .visible);
    QVERIFY(!inspectFileCard(pngPath, QStringLiteral("edit_file"), QStringLiteral("failed"),
                             QStringLiteral("Error: disk full"))
                 .visible);
  }

  void threadFileCardOpenEmitsTarget()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString pngPath = dir.filePath(QStringLiteral("chart.png"));
    QVERIFY(filetest::writeBytes(pngPath, filetest::makePngBytes(24, 24, Qt::red)));

    ThinkingPanel panel;
    panel.resize(720, 320);
    QString opened;
    panel.onOpenFile = [&opened](const QString &path) { opened = path; };
    ToolCall call = makeTool(QStringLiteral("write_file"), {{QStringLiteral("path"), pngPath}});
    call.id = QStringLiteral("call_card_open");
    ThinkingPart part;
    part.kind = ThinkingPart::Tool;
    part.toolId = call.id;
    panel.setRunning(false);
    panel.setSteps({part}, {call});
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QWidget *row = rowWithProperty(&panel, "toolCallId", call.id);
    QVERIFY(row);
    auto *open = row->findChild<QPushButton *>(QStringLiteral("fileCardOpen"));
    QVERIFY(open);
    QVERIFY(open->isVisible());
    QTest::mouseClick(open, Qt::LeftButton);
    QCOMPARE(opened, pngPath);
    QVERIFY(row->findChild<QPushButton *>(QStringLiteral("fileCardShowInFolder")) != nullptr);
  }

  void diffBodyKeepsScrollAcrossUpdatesAndWheel()
  {
    QStringList oldLines;
    QStringList newLines;
    for (int i = 0; i < 40; ++i) {
      oldLines << QStringLiteral("old line %1").arg(i);
      newLines << QStringLiteral("new line %1").arg(i);
    }
    ToolCall call = makeTool(QStringLiteral("edit_file"),
                             {{QStringLiteral("path"), QStringLiteral("src/main.cpp")},
                              {QStringLiteral("old_string"), oldLines.join(QLatin1Char('\n'))},
                              {QStringLiteral("new_string"), newLines.join(QLatin1Char('\n'))}},
                             QStringLiteral("done"), QStringLiteral("ok"));
    call.id = QStringLiteral("call_diff_scroll");
    ThinkingPart part;
    part.kind = ThinkingPart::Tool;
    part.toolId = call.id;

    ThinkingPanel panel;
    panel.resize(800, 400);
    panel.setRunning(false);
    panel.setSteps({part}, {call});
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QWidget *row = rowWithProperty(&panel, "toolCallId", call.id);
    QVERIFY(row);
    QTest::mouseClick(headOf(row), Qt::LeftButton, Qt::NoModifier, QPoint(20, 14));
    QTest::qWait(40);

    QWidget *diffBody = row->findChild<QWidget *>(QStringLiteral("diffBody"));
    QVERIFY(diffBody);
    QVERIFY(diffBody->isVisible());
    auto *bar = diffBody->findChild<QScrollBar *>(QStringLiteral("diffBodyScroll"));
    QVERIFY(bar);
    QVERIFY(bar->maximum() > 10);

    bar->setValue(5);
    QCOMPARE(bar->value(), 5);

    // An output-only update must not rebuild the diff or move its scroll.
    ToolCall outputOnly = call;
    outputOnly.output = QStringLiteral("changed output");
    panel.updateTool(outputOnly);
    QTest::qWait(30);
    QCOMPARE(bar->value(), 5);

    // Wheel scrolling moves the diff body itself.
    QWheelEvent wheel(QPointF(20, 20), diffBody->mapToGlobal(QPointF(20, 20)), QPoint(),
                      QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(diffBody, &wheel);
    QCOMPARE(bar->value(), 8);

    // Growing the diff keeps the reader's position instead of jumping to the
    // bottom (or back to the top).
    QStringList grownLines = newLines;
    grownLines << QStringLiteral("extra line");
    ToolCall grown = call;
    grown.input[QStringLiteral("new_string")] = grownLines.join(QLatin1Char('\n'));
    grown.output = QStringLiteral("grown");
    panel.updateTool(grown);
    QTest::qWait(30);
    QCOMPARE(bar->value(), 8);
  }

  void codeBodyKeepsScrollWhenOutputGrows()
  {
    QStringList lines;
    for (int i = 0; i < 60; ++i) lines << QStringLiteral("output line %1").arg(i);
    ToolCall call = readCall(QStringLiteral("src/main.cpp"));
    call.id = QStringLiteral("call_code_scroll");
    call.output = lines.join(QLatin1Char('\n'));
    ThinkingPart part;
    part.kind = ThinkingPart::Tool;
    part.toolId = call.id;

    ThinkingPanel panel;
    panel.resize(800, 400);
    panel.setRunning(false);
    panel.setSteps({part}, {call});
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QWidget *row = rowWithProperty(&panel, "toolCallId", call.id);
    QVERIFY(row);
    QTest::mouseClick(headOf(row), Qt::LeftButton, Qt::NoModifier, QPoint(20, 14));
    QTest::qWait(40);

    QPlainTextEdit *body = nullptr;
    for (QPlainTextEdit *edit : row->findChildren<QPlainTextEdit *>()) {
      if (edit->isVisible()) { body = edit; break; }
    }
    QVERIFY(body);
    QScrollBar *bar = body->verticalScrollBar();
    QVERIFY(bar);
    QVERIFY(bar->maximum() > 10);
    bar->setValue(5);

    ToolCall grown = call;
    grown.output += QStringLiteral("\nappended line\nanother line");
    panel.updateTool(grown);
    QTest::qWait(30);
    QVERIFY(body->toPlainText().contains(QStringLiteral("appended line")));
    QCOMPARE(bar->value(), 5);
  }

  void themeScreenshots()
  {
    const QStringList themes{QStringLiteral("charcoal-dark"), QStringLiteral("charcoal-light")};
    for (const QString &themeName : themes) {
      ThemeManager::instance().setTheme(themeName);
      ThreadView view;
      view.resize(900, 700);
      Session session;
      session.id = QStringLiteral("s1");
      Message user;
      user.id = QStringLiteral("u1");
      user.role = QStringLiteral("user");
      user.content = QStringLiteral("Run the tests and check the output.");
      session.messages.append(user);
      ToolCall shell;
      shell.id = QStringLiteral("s1");
      shell.name = QStringLiteral("run_command");
      shell.input = QJsonObject{{QStringLiteral("command"), QStringLiteral("for i in 1 2 3; do echo $i; done")}};
      shell.output = QStringLiteral("1\n2\n3\n[exit 0]");
      shell.status = QStringLiteral("done");
      ToolCall read = readCall(QStringLiteral("src/main.cpp"));
      read.id = QStringLiteral("r1");
      Message assistant;
      assistant.id = QStringLiteral("a1");
      assistant.role = QStringLiteral("assistant");
      assistant.content = QStringLiteral("The tests pass.");
      assistant.reasoning = QStringLiteral("## Plan\nRun the loop then verify.");
      assistant.parts = QJsonArray{
          QJsonObject{{QStringLiteral("type"), QStringLiteral("reasoning")},
                      {QStringLiteral("text"), assistant.reasoning}},
          QJsonObject{{QStringLiteral("type"), QStringLiteral("tool")}, {QStringLiteral("id"), shell.id}},
          QJsonObject{{QStringLiteral("type"), QStringLiteral("tool")}, {QStringLiteral("id"), read.id}},
          QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                      {QStringLiteral("text"), assistant.content}}};
      assistant.toolCalls = {shell, read};
      session.messages.append(assistant);
      view.setSession(session);
      view.show();
      QVERIFY(QTest::qWaitForWindowExposed(&view));
      QTest::qWait(120);
      const QPixmap shot = view.grab();
      QVERIFY(!shot.isNull());
      shot.save(QStringLiteral("/tmp/opencode/lazycoder-theme-%1.png").arg(themeName));
    }
    ThemeManager::instance().setTheme(QStringLiteral("charcoal-dark"));
  }

  void executeRowsAreNamedByWhatTheScriptDid()
  {
    const auto rowOf = [](const QString &id, const QString &code, const QString &output,
                         const QString &status = QStringLiteral("done")) -> QWidget * {
      ToolCall call = makeTool(QStringLiteral("execute"), {{QStringLiteral("code"), code}},
                               status, output);
      call.id = id;
      ThinkingPart part;
      part.kind = ThinkingPart::Tool;
      part.toolId = call.id;
      auto *panel = new ThinkingPanel;
      panel->resize(760, 460);
      panel->setRunning(false);
      panel->setSteps({part}, {call});
      panel->show();
      QWidget *row = QTest::qWaitForWindowExposed(panel)
          ? rowWithProperty(panel, "toolCallId", call.id) : nullptr;
      // The panel rides along so the test can release it at the end.
      if (row) row->setProperty("panel", QVariant::fromValue(panel));
      else panel->deleteLater();
      return row;
    };

    // One call: the row is that call. The terminal tile, the command in the
    // mono face with its escapes resolved, and shut until pressed.
    // (The scripts are plain literals: moc cannot read raw string literals.)
    QWidget *single = rowOf(
        QStringLiteral("x1"),
        QStringLiteral("const r = await tools.lazycoder.background_process({\n"
                       "  action: \"start\",\n"
                       "  command: \"echo 'started'; for i in 1 2 3; do echo \\\"tick $i $(date +%T)\\\"; "
                       "sleep 2; done\"\n"
                       "});\n"
                       "return r;\n"),
        QStringLiteral("{\"background\":\"Started background process bg_1\"}"));
    QVERIFY(single);
    QCOMPARE(single->property("toolTitle").toString(), QStringLiteral("Terminal"));
    QCOMPARE(single->property("toolTile").toString(), QStringLiteral("terminal"));
    QCOMPARE(single->property("toolSubtitle").toString(),
             QStringLiteral("echo 'started'; for i in 1 2 3; do echo \"tick $i $(date +%T)\"; "
                            "sleep 2; done"));
    QCOMPARE(single->property("toolLockedOpen").toBool(), false);
    QCOMPARE(single->property("toolFailed").toBool(), false);
    QCOMPARE(single->property("toolRepeats").toInt(), 1);
    QCOMPARE(single->findChildren<QWidget *>(QStringLiteral("executeCallLine")).size(), 0);

    // Several calls, as inside a Promise.all (no `await`): the row opens on
    // its calls, names itself after the command it ran, and lists the rest.
    QWidget *block = rowOf(
        QStringLiteral("x2"),
        QStringLiteral("const [bg, todo] = await Promise.all([\n"
                       "  tools.lazycoder.background_process({\n"
                       "    action: \"start\",\n"
                       "    command: \"echo 'background test started'; for i in 1 2 3; do echo \\\"tick $i "
                       "$(date +%T)\\\"; done\"\n"
                       "  }),\n"
                       "  tools.lazycoder.todo_write({\n"
                       "    todos: [\n"
                       "      { content: \"Start a background terminal process via internal tool\", "
                       "status: \"completed\" },\n"
                       "      { content: \"Check its output\", status: \"in_progress\" }\n"
                       "    ]\n"
                       "  })\n"
                       "]);\n"
                       "return { background: bg, todo: todo };\n"),
        QStringLiteral("{\"background\":\"Started\",\"todo\":\"Updated\"}"));
    QVERIFY(block);
    QCOMPARE(block->property("toolTitle").toString(), QStringLiteral("Terminal"));
    QCOMPARE(block->property("toolTile").toString(), QStringLiteral("terminal"));
    QCOMPARE(block->property("toolSubtitle").toString(), QString());
    QCOMPARE(block->property("toolLockedOpen").toBool(), true);
    const QList<QWidget *> lines = block->findChildren<QWidget *>(QStringLiteral("executeCallLine"));
    QCOMPARE(lines.size(), 2);
    QVERIFY(lines.at(0)->isVisible());
    QVERIFY(lines.at(1)->isVisible());
    // The script's output sits under its calls, shut until pressed.
    QWidget *outputRow = block->findChild<QWidget *>(QStringLiteral("executeOutputRow"));
    QWidget *body = block->findChild<QWidget *>(QStringLiteral("executeBody"));
    QVERIFY(outputRow);
    QVERIFY(body);
    QVERIFY(outputRow->isVisible());
    QPlainTextEdit *output = body->findChild<QPlainTextEdit *>();
    QVERIFY(output);
    QVERIFY(!output->isVisible());
    QTest::mouseClick(outputRow, Qt::LeftButton, Qt::NoModifier, QPoint(6, outputRow->height() / 2));
    QTRY_VERIFY_WITH_TIMEOUT(output->isVisible(), 400);
    QVERIFY(output->toPlainText().contains(QStringLiteral("Started")));
    QTest::mouseClick(outputRow, Qt::LeftButton, Qt::NoModifier, QPoint(6, outputRow->height() / 2));
    QTRY_VERIFY_WITH_TIMEOUT(!output->isVisible(), 400);

    // Code Mode's own catalog search is a search, whatever its results say.
    QWidget *search = rowOf(
        QStringLiteral("x3"),
        QStringLiteral("const results = await search({ query: \"acp terminal background\", limit: 20 });\n"
                       "return results;\n"),
        QStringLiteral("{\"items\":[{\"path\":\"tools.lazycoder.error_handler\"}]}"));
    QVERIFY(search);
    QCOMPARE(search->property("toolTitle").toString(), QStringLiteral("Search"));
    QCOMPARE(search->property("toolTile").toString(), QStringLiteral("search"));
    QCOMPARE(search->property("toolSubtitle").toString(), QStringLiteral("acp terminal background"));
    // The word "error" inside what a script returned is not a failure.
    QCOMPARE(search->property("toolFailed").toBool(), false);

    // A script that returned an error object failed.
    QWidget *failed = rowOf(
        QStringLiteral("x4"),
        QStringLiteral("const r = await tools.opencode.worktree_create({ name: \"agent-lane\" })\n"
                       "  .catch((e) => ({ error: String(e.message) }));\n"
                       "return r;\n"),
        QStringLiteral("{\"error\":\"Unable to create worktree agent-lane\"}"));
    QVERIFY(failed);
    QCOMPARE(failed->property("toolTitle").toString(), QStringLiteral("Script"));
    QCOMPARE(failed->property("toolTile").toString(), QStringLiteral("bolt"));
    QCOMPARE(failed->property("toolSubtitle").toString(), QStringLiteral("agent-lane"));
    QCOMPARE(failed->property("toolFailed").toBool(), true);
    QCOMPARE(failed->property("toolTag").toString(), QStringLiteral("Failed"));

    // A loop's calls collapse behind "+N more".
    QStringList loop;
    for (int i = 0; i < 14; ++i)
      loop << QStringLiteral("await tools.lazycoder.read_file({ path: \"src/file%1.cpp\" });").arg(i);
    QWidget *many = rowOf(QStringLiteral("x5"), loop.join(QLatin1Char('\n')),
                          QStringLiteral("[{\"path\":\"src/file0.cpp\"}]"));
    QVERIFY(many);
    QCOMPARE(many->property("toolTitle").toString(), QStringLiteral("Read"));
    QCOMPARE(many->property("toolTile").toString(), QStringLiteral("eye"));
    QList<QWidget *> shown = many->findChildren<QWidget *>(QStringLiteral("executeCallLine"));
    QCOMPARE(shown.size(), 10);
    QWidget *more = many->findChild<QWidget *>(QStringLiteral("executeMoreRow"));
    QVERIFY(more);
    QVERIFY(more->isVisible());
    QTest::mouseClick(more, Qt::LeftButton, Qt::NoModifier, QPoint(6, more->height() / 2));
    QTRY_COMPARE_WITH_TIMEOUT(many->findChildren<QWidget *>(QStringLiteral("executeCallLine")).size(), 14, 400);
    // The spent row is let go on the next turn of the event loop.
    QTRY_VERIFY_WITH_TIMEOUT(!many->findChild<QWidget *>(QStringLiteral("executeMoreRow")), 400);

    // The same call made several times over is one row, counted.
    const QString again = QStringLiteral("await tools.lazycoder.read_file({ path: \"a.cpp\" });");
    QWidget *repeated = rowOf(QStringLiteral("x6"),
                              QStringList{again, again, again}.join(QLatin1Char('\n')),
                              QStringLiteral("ok"));
    QVERIFY(repeated);
    QCOMPARE(repeated->property("toolTitle").toString(), QStringLiteral("Read"));
    QCOMPARE(repeated->property("toolSubtitle").toString(), QStringLiteral("a.cpp"));
    QCOMPARE(repeated->findChildren<QWidget *>(QStringLiteral("executeCallLine")).size(), 0);
    QCOMPARE(repeated->property("toolRepeats").toInt(), 3);

    for (QWidget *row : {single, block, search, failed, many, repeated}) {
      if (auto *panel = row->property("panel").value<QWidget *>()) panel->deleteLater();
    }
  }

  void activityRowsKeepTheOpencodePitch()
  {
    // opencode keeps 20pt between what a reader sees: with a 3pt inset top and
    // bottom of each 28pt activity row, that is 14pt between the rows.
    ThinkingPanel panel;
    panel.resize(700, 400);
    panel.setRunning(false);
    ThinkingPart reasoning;
    reasoning.kind = ThinkingPart::Reasoning;
    reasoning.text = QStringLiteral("## Heading\nSome thought.");
    ToolCall shell = makeTool(QStringLiteral("run_command"),
                              {{QStringLiteral("command"), QStringLiteral("echo hi")}},
                              QStringLiteral("done"), QStringLiteral("hi\n[exit 0]"));
    shell.id = QStringLiteral("pitch_shell");
    ToolCall read = readCall(QStringLiteral("src/a.cpp"));
    read.id = QStringLiteral("pitch_read");
    ThinkingPart shellPart;
    shellPart.kind = ThinkingPart::Tool;
    shellPart.toolId = shell.id;
    ThinkingPart readPart;
    readPart.kind = ThinkingPart::Tool;
    readPart.toolId = read.id;
    panel.setSteps({reasoning, shellPart, readPart}, {shell, read});
    // As in the transcript column, the panel takes exactly its rows' height;
    // given slack, a layout spreads it into the gaps.
    panel.resize(700, panel.sizeHint().height());
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QTest::qWait(30);

    QWidget *thought = rowWithProperty(&panel, "rowKind", QStringLiteral("thought"));
    QWidget *shellRow = rowWithProperty(&panel, "toolCallId", shell.id);
    QWidget *readRow = rowWithProperty(&panel, "toolCallId", read.id);
    QVERIFY(thought);
    QVERIFY(shellRow);
    QVERIFY(readRow);
    QCOMPARE(panel.sizeHint().height(), 28 + 11 + 28 + 14 + 28);
    // The first row keeps no room over itself. Each row after keeps 20pt less
    // what the row above and the row itself already inset their line or tile:
    // a thought's 16pt line sits 6pt inside its trigger, a tool's 22pt tile 3pt.
    QCOMPARE(thought->height(), 28);
    QCOMPARE(thought->layout()->contentsMargins().top(), 0);
    QCOMPARE(shellRow->layout()->contentsMargins().top(), 20 - 6 - 3);
    QCOMPARE(readRow->layout()->contentsMargins().top(), 20 - 3 - 3);
    // So, edge to edge, the reader sees 20pt: the thought's line to the
    // shell's tile, and the shell's tile to the read's.
    const int thoughtLineBottom = thought->geometry().bottom() + 1 - 6;
    const int shellTileTop = shellRow->geometry().top() + 11 + 3;
    QCOMPARE(shellTileTop - thoughtLineBottom, 20);
    const int shellTileBottom = shellRow->geometry().top() + 11 + 28 - 3;
    const int readTileTop = readRow->geometry().top() + 14 + 3;
    QCOMPARE(readTileTop - shellTileBottom, 20);
  }

  void liveRowGrowsInAndLightsAsItLands()
  {
    ThinkingPanel panel;
    panel.resize(700, 300);
    panel.setRunning(true);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));

    // A finished call, so nothing else moves its ink: a running title shimmers.
    ToolCall shell = makeTool(QStringLiteral("run_command"),
                              {{QStringLiteral("command"), QStringLiteral("echo hi")}},
                              QStringLiteral("done"), QStringLiteral("hi\n[exit 0]"));
    shell.id = QStringLiteral("landing_shell");
    ThinkingPart part;
    part.kind = ThinkingPart::Tool;
    part.toolId = shell.id;
    panel.setSteps({part}, {shell});
    QWidget *row = rowWithProperty(&panel, "toolCallId", shell.id);
    QVERIFY(row);
    QVERIFY(row->property("motionRowIn").toBool());
    // opencode's row growth: the row lands at no height and the layout only
    // sees it grow, until the 0.32 s spring releases it.
    QVERIFY(row->maximumHeight() < int(QWIDGETSIZE_MAX));
    QTRY_COMPARE_WITH_TIMEOUT(row->maximumHeight(), int(QWIDGETSIZE_MAX), 1500);
    QCOMPARE(row->height(), 28);
    QVERIFY(!row->graphicsEffect());

    // The landed row's words are lit, then settle to their muted ink. Only
    // the title "Shell" is sampled: the command after it is already bright.
    QWidget *head = row->property("rowHead").value<QWidget *>();
    QVERIFY(head);
    const auto brightest = [head] {
      const QImage image = head->grab(QRect(30, 6, 28, 16)).toImage();
      int best = 0;
      for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
          const QColor color = image.pixelColor(x, y);
          best = qMax(best, color.red() + color.green() + color.blue());
        }
      }
      return best;
    };
    const int lit = brightest();
    QTest::qWait(950);
    const int settled = brightest();
    QVERIFY2(lit > settled + 20, qPrintable(QStringLiteral("lit %1, settled %2").arg(lit).arg(settled)));
  }
};

QTEST_MAIN(TestThinkingPanel)
#include "test_thinkingpanel.moc"
