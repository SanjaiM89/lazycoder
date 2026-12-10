#include "agent/cliengine.h"

#include <QtTest>

using namespace lazycoder;

class TestCliEngine : public QObject {
  Q_OBJECT
private slots:
  void quotesSingleQuotes()
  {
    QCOMPARE(CliEngine::shellQuote(QStringLiteral("it's")), QStringLiteral("'it'\\''s'"));
    QCOMPARE(CliEngine::shellQuote(QString()), QStringLiteral("''"));
  }

  void substitutesPlaceholders()
  {
    const QString command = CliEngine::buildCommand(
        QStringLiteral("agent run {prompt} --dir {workspace} --model {model}"),
        QStringLiteral("fix it"), QStringLiteral("/tmp/proj"), QStringLiteral("m1"));
    QVERIFY(command.contains(QStringLiteral("'fix it'")));
    QVERIFY(command.contains(QStringLiteral("'/tmp/proj'")));
    QVERIFY(command.contains(QStringLiteral("'m1'")));
  }

  void promptCannotInjectShell()
  {
    const QString command = CliEngine::buildCommand(
        QStringLiteral("agent {prompt}"), QStringLiteral("x'; rm -rf / #"), QString(), QString());
    QCOMPARE(command, QStringLiteral("agent 'x'\\''; rm -rf / #'"));
  }
};

QTEST_MAIN(TestCliEngine)
#include "test_cliengine.moc"
