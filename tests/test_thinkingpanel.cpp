#include "ui/thinkingpanel.h"
#include "ui/threadview.h"

#include <QtTest>
#include <QLabel>
#include <QPlainTextEdit>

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

// Visible widgets (excluding ancestor/descendant pairs) whose global rects
// intersect by more than a few pixels - the live-panel overlap regression.
int countOverlappingWidgets(const QWidget &root)
{
  const QList<QWidget *> widgets = root.findChildren<QWidget *>();
  int overlaps = 0;
  for (int i = 0; i < widgets.size(); ++i) {
    const QWidget *a = widgets[i];
    if (!a->isVisible() || a->width() <= 0 || a->height() <= 0) continue;
    // Width handles are intentional overlays on the scroll area (the
    // DeepSeek Harness drag affordance), not layout-managed rows.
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

} // namespace

class TestThinkingPanel : public QObject {
  Q_OBJECT
private slots:
  void workLabelsCarryTarget()
  {
    QCOMPARE(toolWorkLabel(readCall(QStringLiteral("src/lexer.cpp"), QStringLiteral("running"))),
             QStringLiteral("Reading src/lexer.cpp"));
    QCOMPARE(toolWorkLabel(readCall(QStringLiteral("src/lexer.cpp"))),
             QStringLiteral("Read src/lexer.cpp"));
    QCOMPARE(toolWorkLabel(makeTool(QStringLiteral("read_file"), {}, QStringLiteral("failed"))),
             QStringLiteral("Failed to read file"));
    QCOMPARE(toolWorkLabel(makeTool(QStringLiteral("edit_file"),
                                     {{QStringLiteral("path"), QStringLiteral("src/main.cpp")}})),
             QStringLiteral("Edited src/main.cpp"));
    QCOMPARE(toolWorkLabel(makeTool(QStringLiteral("grep"),
                                     {{QStringLiteral("pattern"), QStringLiteral("TODO")}})),
             QStringLiteral("Searched for TODO"));
    QCOMPARE(toolWorkLabel(makeTool(QStringLiteral("web_search"),
                                     {{QStringLiteral("query"), QStringLiteral("qt6 widgets")}})),
             QStringLiteral("Searched the web for qt6 widgets"));
  }

  void commandLabelsNameTheProgram()
  {
    const ToolCall running = makeTool(
        QStringLiteral("run_command"), {{QStringLiteral("command"), QStringLiteral("npm test --silent")}},
        QStringLiteral("running"));
    QCOMPARE(toolWorkLabel(running), QStringLiteral("Running npm"));

    const ToolCall done = makeTool(
        QStringLiteral("run_command"), {{QStringLiteral("command"), QStringLiteral("./scripts/build.sh -j8")}});
    QCOMPARE(toolWorkLabel(done), QStringLiteral("Ran build.sh"));

    const ToolCall noCommand = makeTool(QStringLiteral("run_command"), {});
    QCOMPARE(toolWorkLabel(noCommand), QStringLiteral("Ran command"));
  }

  void groupSummaryMatchesT3Sentences()
  {
    bool failed = false;
    QCOMPARE(toolGroupSummary({readCall(QStringLiteral("a.cpp"))}, &failed), QStringLiteral("Read 1 file"));
    QVERIFY(!failed);
    QCOMPARE(toolGroupSummary({readCall(QStringLiteral("a.cpp")), readCall(QStringLiteral("b.cpp"))}),
             QStringLiteral("Read 2 files"));
    // The same file twice still counts once; the entry without a path counts itself.
    QCOMPARE(toolGroupSummary({readCall(QStringLiteral("a.cpp")), readCall(QStringLiteral("a.cpp")),
                               makeTool(QStringLiteral("read_file"), {})}),
             QStringLiteral("Read 2 files"));

    const ToolCall command = makeTool(QStringLiteral("run_command"),
                                      {{QStringLiteral("command"), QStringLiteral("make test")}});
    QCOMPARE(toolGroupSummary({readCall(QStringLiteral("a.cpp")), command}),
             QStringLiteral("Read 1 file and ran 1 command"));

    const ToolCall edit = makeTool(QStringLiteral("edit_file"), {{QStringLiteral("path"), QStringLiteral("a.cpp")}});
    // Edit outranks read/search for the two kept clauses; the rest collapses.
    QCOMPARE(toolGroupSummary({readCall(QStringLiteral("a.cpp")), command, edit,
                               makeTool(QStringLiteral("grep"), {{QStringLiteral("pattern"), QStringLiteral("x")}})}),
             QStringLiteral("Ran 1 command, changed 1 file, and performed 2 other actions"));

    const ToolCall running = readCall(QStringLiteral("a.cpp"), QStringLiteral("running"));
    QCOMPARE(toolGroupSummary({running}), QStringLiteral("Reading 1 file"));

    QCOMPARE(toolGroupSummary({makeTool(QStringLiteral("run_command"), {}, QStringLiteral("failed"),
                                         QStringLiteral("Error: boom"))},
                              &failed),
             QStringLiteral("Ran 1 command"));
    QVERIFY(failed);
  }

  void groupSummaryIcons()
  {
    QCOMPARE(toolGroupSummaryIcon({readCall(QStringLiteral("a.cpp"))}), QStringLiteral("eye"));
    const ToolCall command = makeTool(QStringLiteral("run_command"), {});
    QCOMPARE(toolGroupSummaryIcon({command}), QStringLiteral("terminal"));
    QCOMPARE(toolGroupSummaryIcon({readCall(QStringLiteral("a.cpp")), command}), QStringLiteral("hammer"));
    QCOMPARE(toolGroupSummaryIcon({}), QStringLiteral("wrench"));
  }

  void finishedIconsFollowT3()
  {
    QCOMPARE(toolKindIcon(QStringLiteral("read_file")), QStringLiteral("eye"));
    QCOMPARE(toolKindIcon(QStringLiteral("write_file")), QStringLiteral("edit"));
    QCOMPARE(toolKindIcon(QStringLiteral("run_command")), QStringLiteral("terminal"));
    QCOMPARE(toolKindIcon(QStringLiteral("task")), QStringLiteral("bot"));
    QCOMPARE(toolKindIcon(QStringLiteral("something_custom")), QStringLiteral("wrench"));
    QCOMPARE(toolCardLabel(QStringLiteral("read_file")), QStringLiteral("Reading file"));
    QCOMPARE(toolCardLabel({}), QStringLiteral("Tool"));
  }

  void thoughtPreviewFlattensMarkdown()
  {
    QCOMPARE(thoughtPreviewLine(QStringLiteral("**Plan**\nThen body text follows here.")),
             QStringLiteral("Plan"));
    QCOMPARE(thoughtPreviewLine(QStringLiteral("First sentence here. Second follows.")),
             QStringLiteral("First sentence here."));
    QCOMPARE(thoughtPreviewLine(QStringLiteral("See [the docs](https://example.test) and **bold** steps")),
             QStringLiteral("See the docs and bold steps"));
    QCOMPARE(thoughtPreviewLine(QStringLiteral("- item one\n- item two")), QStringLiteral("item one item two"));
    QCOMPARE(thoughtPreviewLine({}), QString());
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
    reasoning.text = QStringLiteral("Need to check the lexer first.");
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
    QTest::qWait(250); // let the step fade-in finish before grabbing

    const QPixmap shot = panel.grab();
    QVERIFY(!shot.isNull());
    shot.save(QStringLiteral("/tmp/opencode/thinkingpanel-fixture.png"));
  }

  void streamingStepsDoNotOverlap()
  {
    // Regression: step widgets must never stack on top of each other while
    // a turn streams (the old slide-in animation set layout-managed
    // geometry directly and left steps at stale positions).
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

    const QPixmap shot = view.grab();
    QVERIFY(!shot.isNull());
    shot.save(QStringLiteral("/tmp/opencode/thread-live-fixture.png"));
  }

  // Regression: QPlainTextEdit::document()->size().height() is a line
  // count, not pixels - bodies were sized to ~line-count pixels and a
  // 54-line `ls` showed only ~6 lines in a nested scroll box. Command
  // bodies must expand to their full content height in both the live
  // panel and the finished thread rows.
  // T3 subagent opening: clicking a task row (live or finished) opens the
  // child session instead of expanding the result text.
  void streamingReasoningStaysVisible()
  {
    // Regression: each streaming reconcile re-ran ReasoningStep::applyExpanded,
    // which restarted fadeIn on the already-open body. The thought stayed near
    // opacity 0 and never became readable while the model was thinking.
    ThreadView view;
    view.resize(1000, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.beginAssistant(QStringLiteral("r1"), QStringLiteral("m1"));
    for (int i = 0; i < 10; ++i) {
      view.appendReasoning(QStringLiteral("r1"),
                           QStringLiteral("Analyzing the streaming thought %1. ").arg(i));
      QTest::qWait(50);
    }
    QTest::qWait(300);
    QTextEdit *reasoningEdit = nullptr;
    for (QTextEdit *edit : view.findChildren<QTextEdit *>()) {
      if (edit->isVisible() && edit->toPlainText().contains(QStringLiteral("streaming thought"))) {
        reasoningEdit = edit;
        break;
      }
    }
    QVERIFY(reasoningEdit);
    QWidget *body = reasoningEdit->parentWidget();
    QVERIFY(body);
    QVERIFY2(body->graphicsEffect() == nullptr, "live reasoning body is still stuck in a fade-in");
  }

  void subagentRowOpensChild()
  {
    ToolCall task = makeTool(QStringLiteral("task"),
                             {{QStringLiteral("prompt"), QStringLiteral("look into it")},
                              {QStringLiteral("description"), QStringLiteral("Investigate")}},
                             QStringLiteral("done"), QStringLiteral("findings"));
    task.id = QStringLiteral("call_task");
    task.extra[QStringLiteral("subagentSessionId")] = QStringLiteral("child-1");

    // Finished thread row.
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
    QWidget *card = nullptr;
    for (QWidget *widget : view.findChildren<QWidget *>()) {
      if (widget->property("toolCallId").toString() == task.id) card = widget;
    }
    QVERIFY(card);
    // Click the head row child directly (real clicks propagate label->head).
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

    // Live panel row.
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
    QTest::qWait(100);
    QWidget *step = nullptr;
    for (QWidget *widget : panel.findChildren<QWidget *>()) {
      if (widget->property("toolCallId").toString() == task.id) step = widget;
    }
    QVERIFY(step);
    QWidget *liveHead = step;
    for (QObject *child : step->children()) {
      if (auto *childWidget = qobject_cast<QWidget *>(child)) {
        if (childWidget->height() >= 20 && childWidget->height() <= 32 && childWidget->width() > 0) {
          liveHead = childWidget;
          break;
        }
      }
    }
    QTest::mouseClick(liveHead, Qt::LeftButton, Qt::NoModifier,
                      QPoint(liveHead->width() / 2, liveHead->height() / 2));
    QCOMPARE(opened, QStringLiteral("child-1"));
  }

  void commandBodyExpandsToFullHeight()
  {
    QStringList lines;
    for (int i = 0; i < 54; ++i) lines.append(QStringLiteral("entry%1").arg(i));
    ToolCall call = makeTool(QStringLiteral("bash"),
                             {{QStringLiteral("command"), QStringLiteral("ls src")}},
                             QStringLiteral("done"), lines.join(QLatin1Char('\n')));
    call.id = QStringLiteral("call_ls");

    auto bodyOf = [](const QWidget *root) {
      for (QPlainTextEdit *edit : root->findChildren<QPlainTextEdit *>()) {
        if (edit->toPlainText().contains(QStringLiteral("entry53"))) return edit;
      }
      return static_cast<QPlainTextEdit *>(nullptr);
    };
    auto expandRow = [](QWidget *root, const QString &id) {
      for (QWidget *widget : root->findChildren<QWidget *>()) {
        if (widget->property("toolCallId").toString() == id) {
          // Click the head row child (28px tall) directly - clicking the
          // step at a guessed offset can land on a non-head child.
          QWidget *target = widget;
          for (QObject *child : widget->children()) {
            if (auto *childWidget = qobject_cast<QWidget *>(child)) {
              if (childWidget->height() >= 20 && childWidget->height() <= 32
                  && childWidget->width() > 0) {
                target = childWidget;
                break;
              }
            }
          }
          QTest::mouseClick(target, Qt::LeftButton, Qt::NoModifier,
                            QPoint(target->width() / 2, target->height() / 2));
          return true;
        }
      }
      return false;
    };

    ThinkingPanel panel;
    panel.resize(900, 700);
    panel.setRunning(true);
    ThinkingPart tool;
    tool.kind = ThinkingPart::Tool;
    tool.toolId = call.id;
    panel.setSteps({tool}, {call});
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QTest::qWait(100);
    QVERIFY(expandRow(&panel, call.id));
    QTest::qWait(500); // expand animation
    QPlainTextEdit *liveBody = bodyOf(&panel);
    QVERIFY(liveBody);
    QVERIFY(liveBody->maximumHeight() > 400);
    QVERIFY(liveBody->height() > 400);
    // Terminal panel: the command itself shows as a prompt line.
    bool livePrompt = false;
    for (const QLabel *label : panel.findChildren<QLabel *>()) {
      if (label->text() == QStringLiteral("$ ls src")) livePrompt = true;
    }
    QVERIFY(livePrompt);

    ThreadView view;
    view.resize(900, 900);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    ToolCall running = call;
    running.status = QStringLiteral("running");
    view.beginAssistant(QStringLiteral("r1"), QStringLiteral("m1"));
    view.toolStarted(QStringLiteral("r1"), running);
    view.toolFinished(QStringLiteral("r1"), call);
    view.finishAssistant(QStringLiteral("r1"));
    QTest::qWait(200);
    QVERIFY(expandRow(&view, call.id));
    QTest::qWait(200);
    QPlainTextEdit *finalBody = bodyOf(&view);
    QVERIFY(finalBody);
    QVERIFY(finalBody->height() > 400);
    bool finalPrompt = false;
    for (const QLabel *label : view.findChildren<QLabel *>()) {
      if (label->text() == QStringLiteral("$ ls src")) finalPrompt = true;
    }
    QVERIFY(finalPrompt);

    panel.grab().save(QStringLiteral("/tmp/opencode/terminal-live.png"));
    view.grab().save(QStringLiteral("/tmp/opencode/terminal-final.png"));
  }
};

QTEST_MAIN(TestThinkingPanel)
#include "test_thinkingpanel.moc"
