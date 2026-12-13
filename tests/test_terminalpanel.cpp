#include "ui/terminalpanel.h"

#include <QtTest>
#include <QPlainTextEdit>
#include <QTemporaryDir>

using namespace lazycoder;

class TestTerminalPanel : public QObject {
  Q_OBJECT
private slots:
  void interactiveSessionEchoes()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    TerminalPanel panel;
    panel.setWorkingDirectory(dir.path());
    panel.resize(700, 276);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));

    panel.ensureStarted();

    auto *output = panel.findChild<QPlainTextEdit *>();
    QVERIFY(output != nullptr);

    // Clean "$ " prompt from the shell (no banner glued onto it).
    QTRY_VERIFY_WITH_TIMEOUT(output->toPlainText().startsWith(QStringLiteral("$ ")), 8000);

    panel.runCommand(QStringLiteral("echo hello-terminal-42"));
    QTRY_VERIFY_WITH_TIMEOUT(output->toPlainText().contains(QStringLiteral("hello-terminal-42")), 8000);

    // The shell is persistent: state carries across commands.
    panel.runCommand(QStringLiteral("cd /tmp && pwd"));
    QTRY_VERIFY_WITH_TIMEOUT(output->toPlainText().contains(QStringLiteral("/tmp")), 8000);

    panel.closeSession();
  }

  void missingWorkspaceToasts()
  {
    TerminalPanel panel;
    QSignalSpy toasts(&panel, &TerminalPanel::toastRequested);
    panel.ensureStarted();
    QTRY_VERIFY(toasts.count() >= 1);
    QCOMPARE(toasts.first().at(0).toString(),
             QStringLiteral("Open a workspace before starting a terminal"));
  }
};

QTEST_MAIN(TestTerminalPanel)
#include "test_terminalpanel.moc"
