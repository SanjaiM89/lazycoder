#include "ui/thinkingpanel.h"

#include <QtTest>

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
};

QTEST_MAIN(TestThinkingPanel)
#include "test_thinkingpanel.moc"
