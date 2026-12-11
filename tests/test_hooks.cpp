#include "agent/hooks.h"

#include <QtTest>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

using namespace lazycoder;

namespace {

bool writeJson(const QString &path, const QJsonObject &object)
{
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly)) return false;
  file.write(QJsonDocument(object).toJson());
  return true;
}

QJsonObject hookGroup(const QString &matcher, const QString &command)
{
  return QJsonObject{
      {QStringLiteral("matcher"), matcher},
      {QStringLiteral("hooks"),
       QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("command")},
                              {QStringLiteral("command"), command}}}}};
}

QJsonObject payload()
{
  return QJsonObject{{QStringLiteral("session_id"), QStringLiteral("s1")},
                     {QStringLiteral("tool_name"), QStringLiteral("write_file")}};
}

} // namespace

class TestHooks : public QObject {
  Q_OBJECT
private slots:
  void loadsBothDialectFiles()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QJsonObject lazyHooks{
        {QStringLiteral("PreToolUse"),
         QJsonArray{hookGroup(QStringLiteral("write_file"), QStringLiteral("true"))}}};
    QVERIFY(writeJson(dir.path() + QStringLiteral("/.lazycoder/hooks.json"),
                      QJsonObject{{QStringLiteral("hooks"), lazyHooks}}));
    const QJsonObject claudeHooks{
        {QStringLiteral("SessionStart"), QJsonArray{hookGroup(QString(), QStringLiteral("true"))}}};
    QVERIFY(writeJson(dir.path() + QStringLiteral("/.claude/settings.json"),
                      QJsonObject{{QStringLiteral("hooks"), claudeHooks}}));
    const QVector<HookSpec> hooks = loadHooks(dir.path());
    QCOMPARE(hooks.size(), 2);
    QCOMPARE(hooks.at(0).event, QStringLiteral("PreToolUse"));
    QCOMPARE(hooks.at(0).matcher, QStringLiteral("write_file"));
    QCOMPARE(hooks.at(1).event, QStringLiteral("SessionStart"));
  }

  void exitTwoBlocksWithStderrReason()
  {
    const QVector<HookSpec> hooks{HookSpec{QStringLiteral("PreToolUse"), QString(),
                                           QStringLiteral("cat >/dev/null; echo 'no writes here' >&2; exit 2"),
                                           10}};
    const HookDecision decision =
        runHooks(hooks, QStringLiteral("PreToolUse"), QStringLiteral("write_file"), payload());
    QVERIFY(decision.block);
    QVERIFY(decision.reason.contains(QStringLiteral("no writes here")));
  }

  void jsonDecisionAndContext()
  {
    const QVector<HookSpec> hooks{HookSpec{
        QStringLiteral("PostToolUse"), QString(),
        QStringLiteral("cat >/dev/null; printf '%s' "
                       "'{\"hookSpecificOutput\":{\"additionalContext\":\"mind the gap\"}}'"),
        10}};
    const HookDecision decision =
        runHooks(hooks, QStringLiteral("PostToolUse"), QStringLiteral("edit_file"), payload());
    QVERIFY(!decision.block);
    QCOMPARE(decision.additionalContext, QStringLiteral("mind the gap"));
  }

  void denyFoldsOverAskAndMatcherGates()
  {
    const QVector<HookSpec> hooks{
        HookSpec{QStringLiteral("PreToolUse"), QStringLiteral("Nomatch.*"),
                 QStringLiteral("exit 2"), 10},
        HookSpec{QStringLiteral("PreToolUse"), QString(),
                 QStringLiteral("printf '{\"decision\":\"ask\"}'"), 10},
        HookSpec{QStringLiteral("PreToolUse"), QString(),
                 QStringLiteral("printf '{\"decision\":\"deny\",\"reason\":\"policy\"}'"), 10},
    };
    const HookDecision decision =
        runHooks(hooks, QStringLiteral("PreToolUse"), QStringLiteral("write_file"), payload());
    QVERIFY(decision.block);
    QVERIFY(!decision.ask);
    QCOMPARE(decision.reason, QStringLiteral("policy"));
  }

  void failuresAreNonBlocking()
  {
    const QVector<HookSpec> hooks{
        HookSpec{QStringLiteral("PreToolUse"), QString(),
                 QStringLiteral("echo boom >&2; exit 1"), 10},
        HookSpec{QStringLiteral("PreToolUse"), QString(),
                 QStringLiteral("sleep 5"), 1},
    };
    const HookDecision decision =
        runHooks(hooks, QStringLiteral("PreToolUse"), QStringLiteral("write_file"), payload());
    QVERIFY(!decision.block);
    QVERIFY(!decision.ask);
  }
};

QTEST_MAIN(TestHooks)
#include "test_hooks.moc"
