#include "core/theme.h"
#include "ui/homeview.h"
#include "ui/motion.h"
#include "ui/thinkingpanel.h"

#include <QAbstractButton>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPropertyAnimation>
#include <QTest>
#include <QTimer>
#include <QVBoxLayout>

using namespace lazycoder;

namespace {

ToolCall makeCall(const QString &id, const QString &name, const QString &status)
{
  ToolCall call;
  call.id = id;
  call.name = name;
  call.status = status;
  call.startedAt = QDateTime::currentMSecsSinceEpoch() - 3200;
  return call;
}

QWidget *rowWithProperty(QWidget &root, const char *name, const QString &value)
{
  for (QWidget *widget : root.findChildren<QWidget *>()) {
    if (widget->property(name).toString() == value) return widget;
  }
  return nullptr;
}

} // namespace

class Phase6Test : public QObject {
  Q_OBJECT
private slots:
  void motionHelpersRespectDisabledAndHidden()
  {
    const bool previous = uiAnimationsEnabled();
    QWidget host;
    host.resize(200, 120);
    auto *layout = new QVBoxLayout(&host);
    auto *body = new QWidget(&host);
    auto *bodyLayout = new QVBoxLayout(body);
    auto *label = new QLabel(QStringLiteral("body"), body);
    bodyLayout->addWidget(label);
    layout->addWidget(body);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));

    setUiAnimationsEnabled(false);
    motion::animateRowIn(body);
    QVERIFY(!body->graphicsEffect());
    QVERIFY(!body->property("motionRowIn").toBool());
    motion::animateBodyOpen(body);
    QVERIFY(body->isVisible());
    QCOMPARE(body->maximumHeight(), int(QWIDGETSIZE_MAX));
    setUiAnimationsEnabled(previous);

    // Hidden parent: no animation object / timers created.
    host.hide();
    QWidget hiddenBody(&host);
    hiddenBody.hide();
    motion::animateBodyOpen(&hiddenBody);
    QVERIFY(!hiddenBody.findChild<QPropertyAnimation *>());
    host.show();
    QCoreApplication::processEvents();

    // Open 200 ms OutCubic with fade, close 160 ms.
    motion::animateBodyOpen(body);
    QVERIFY(body->findChild<QPropertyAnimation *>(QStringLiteral("motionBodyAnim")));
    QVERIFY(body->graphicsEffect());
    QTRY_VERIFY_WITH_TIMEOUT(body->maximumHeight() == int(QWIDGETSIZE_MAX), 600);
    QTRY_VERIFY_WITH_TIMEOUT(!body->graphicsEffect(), 400);
    motion::animateBodyClose(body);
    QVERIFY(body->isVisible());
    QVERIFY(body->graphicsEffect());
    QTRY_VERIFY_WITH_TIMEOUT(!body->isVisible(), 600);
    QTRY_VERIFY_WITH_TIMEOUT(!body->findChild<QPropertyAnimation *>(), 400);
    QVERIFY(!body->graphicsEffect());

    // Reversing mid-flight continues from the current height/opacity instead
    // of snapping, and still settles cleanly.
    motion::animateBodyOpen(body);
    QTest::qWait(30);
    motion::animateBodyClose(body);
    QTest::qWait(20);
    motion::animateBodyOpen(body);
    QTRY_VERIFY_WITH_TIMEOUT(body->maximumHeight() == int(QWIDGETSIZE_MAX), 600);
    QTRY_VERIFY_WITH_TIMEOUT(!body->graphicsEffect(), 400);
    motion::animateBodyClose(body);
    QTRY_VERIFY_WITH_TIMEOUT(!body->isVisible(), 600);
    QTRY_VERIFY_WITH_TIMEOUT(!body->findChild<QPropertyAnimation *>(), 400);
    QVERIFY(!body->graphicsEffect());

    // Hover transition animates both in and out, and can snap when hidden.
    qreal value = 0.0;
    motion::HoverTransition hover([&value](qreal v) { value = v; });
    hover.setTarget(1.0, &host);
    QTRY_COMPARE_WITH_TIMEOUT(hover.value(), 1.0, 400);
    hover.setTarget(0.0, &host);
    QVERIFY(hover.value() > 0.0);
    QTRY_COMPARE_WITH_TIMEOUT(hover.value(), 0.0, 400);
    hover.snap(1.0);
    QCOMPARE(value, 1.0);
    hover.snap(0.0);
    QCOMPARE(value, 0.0);
    QCOMPARE(hover.value(), 0.0);

    // New row fade + 4 px rise only when visible; property marks it.
    QWidget row;
    row.setFixedSize(100, 20);
    row.show();
    QVERIFY(QTest::qWaitForWindowExposed(&row));
    motion::animateRowIn(&row);
    QVERIFY(row.property("motionRowIn").toBool());
    QVERIFY(row.graphicsEffect());
  }

  void editRowsRenderRealDiffBody()
  {
    ThinkingPanel panel;
    panel.resize(760, 520);
    panel.setRunning(false);
    ToolCall edit = makeCall(QStringLiteral("edit-1"), QStringLiteral("edit_file"),
                             QStringLiteral("completed"));
    edit.input = QJsonObject{{QStringLiteral("path"), QStringLiteral("src/a.cpp")},
                             {QStringLiteral("old_string"),
                              QStringLiteral("line one\nline two\nline three\nline four")},
                             {QStringLiteral("new_string"),
                              QStringLiteral("line one\nline TWO\nline three\nline four\nline five\nline six\nline seven\nline eight\nline nine\nline ten\nline eleven\nline twelve\nline thirteen")}};
    ThinkingPart part;
    part.kind = ThinkingPart::Tool;
    part.toolId = edit.id;
    panel.setSteps({part}, {edit});
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QCoreApplication::processEvents();

    QWidget *row = rowWithProperty(panel, "toolCallId", QStringLiteral("edit-1"));
    QVERIFY(row);
    QVERIFY(row->property("hasDiffBody").toBool());
    QWidget *diff = row->findChild<QWidget *>(QStringLiteral("diffBody"));
    QVERIFY(diff);
    QVERIFY(diff->isVisibleTo(&panel));
    QVERIFY(diff->property("diffRows").toInt() > 4);
    QVERIFY(diff->height() > 0);
    QVERIFY2(diff->height() <= 240,
             qPrintable(QStringLiteral("diff height %1 > 240").arg(diff->height())));
    // Raw --- / +++ / @@ text is not shown as a text document.
    for (QPlainTextEdit *plain : row->findChildren<QPlainTextEdit *>()) {
      const QString text = plain->toPlainText();
      QVERIFY2(!text.contains(QStringLiteral("--- ")), qPrintable(text.left(80)));
      QVERIFY2(!text.contains(QStringLiteral("+++ ")), qPrintable(text.left(80)));
      QVERIFY2(!text.contains(QStringLiteral("@@ ")), qPrintable(text.left(80)));
    }
  }

  void runningStoppedAndFailedToolRowsAreDistinct()
  {
    ThinkingPanel panel;
    panel.resize(760, 420);
    panel.setRunning(true);
    ToolCall running = makeCall(QStringLiteral("run-1"), QStringLiteral("read_file"),
                                QStringLiteral("running"));
    running.input = QJsonObject{{QStringLiteral("path"), QStringLiteral("src/main.cpp")}};
    ThinkingPart part;
    part.kind = ThinkingPart::Tool;
    part.toolId = running.id;
    panel.setSteps({part}, {running});
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QCoreApplication::processEvents();

    QWidget *row = rowWithProperty(panel, "toolCallId", QStringLiteral("run-1"));
    QVERIFY(row);
    QCOMPARE(row->property("toolRunning").toBool(), true);
    QCOMPARE(row->property("toolStopped").toBool(), false);
    QCOMPARE(row->property("toolFailed").toBool(), false);
    // opencode-style running row: no per-row elapsed timer; liveness comes
    // from the tile's corner spinner and the shimmering title.
    QVERIFY(!row->property("toolElapsedMs").isValid());

    // Stopped: running ended with the turn -> muted Stopped state, timer off.
    panel.setRunning(false);
    QCoreApplication::processEvents();
    QCOMPARE(row->property("toolRunning").toBool(), false);
    QCOMPARE(row->property("toolStopped").toBool(), true);
    QCOMPARE(row->property("toolFailed").toBool(), false);
    QCOMPARE(row->property("toolTag").toString(), QStringLiteral("Stopped"));
    for (QTimer *timer : row->findChildren<QTimer *>()) {
      QVERIFY(!timer->isActive());
    }

    // Failed: red failure tag, distinct from stopped.
    ToolCall failed = makeCall(QStringLiteral("fail-1"), QStringLiteral("shell"),
                               QStringLiteral("failed"));
    failed.output = QStringLiteral("boom\n[exit 2]");
    ThinkingPart failPart;
    failPart.kind = ThinkingPart::Tool;
    failPart.toolId = failed.id;
    ThinkingPanel failedPanel;
    failedPanel.resize(760, 420);
    failedPanel.setRunning(false);
    failedPanel.setSteps({failPart}, {failed});
    failedPanel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&failedPanel));
    QWidget *failedRow = rowWithProperty(failedPanel, "toolCallId", QStringLiteral("fail-1"));
    QVERIFY(failedRow);
    QCOMPARE(failedRow->property("toolFailed").toBool(), true);
    QCOMPARE(failedRow->property("toolStopped").toBool(), false);
    QVERIFY(failedRow->property("toolTag").toString().contains(QStringLiteral("Exit")));
  }

  void historyDoesNotAnimateLiveRowsDo()
  {
    // Loading finished history: no row-in animation on new rows.
    ThinkingPanel history;
    history.resize(700, 400);
    history.setRunning(false);
    ToolCall read = makeCall(QStringLiteral("h-1"), QStringLiteral("read_file"),
                             QStringLiteral("completed"));
    ThinkingPart part;
    part.kind = ThinkingPart::Tool;
    part.toolId = read.id;
    history.setSteps({part}, {read});
    history.show();
    QVERIFY(QTest::qWaitForWindowExposed(&history));
    QCoreApplication::processEvents();
    QWidget *historyRow = rowWithProperty(history, "toolCallId", QStringLiteral("h-1"));
    QVERIFY(historyRow);
    QVERIFY(!historyRow->property("motionRowIn").toBool());
    QVERIFY(!historyRow->graphicsEffect());

    // Live streaming: the newly appearing row gets the fade + rise animation.
    ThinkingPanel live;
    live.resize(700, 400);
    live.setRunning(true);
    live.show();
    QVERIFY(QTest::qWaitForWindowExposed(&live));
    ToolCall running = makeCall(QStringLiteral("l-1"), QStringLiteral("read_file"),
                                QStringLiteral("running"));
    ThinkingPart livePart;
    livePart.kind = ThinkingPart::Tool;
    livePart.toolId = running.id;
    live.setSteps({livePart}, {running});
    QCoreApplication::processEvents();
    QWidget *liveRow = rowWithProperty(live, "toolCallId", QStringLiteral("l-1"));
    QVERIFY(liveRow);
    QVERIFY(liveRow->property("motionRowIn").toBool());
    QTRY_VERIFY_WITH_TIMEOUT(liveRow->graphicsEffect() == nullptr, 500);
  }
};

QTEST_MAIN(Phase6Test)
#include "test_phase6.moc"
