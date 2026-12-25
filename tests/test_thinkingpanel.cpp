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
};

QTEST_MAIN(TestThinkingPanel)
#include "test_thinkingpanel.moc"
