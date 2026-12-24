#include "agent/externalagent.h"

#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace lazycoder;

class TestExternalAgent : public QObject {
  Q_OBJECT
private slots:
  void mapsEngineIds()
  {
    QCOMPARE(ExternalAgent::kindFromEngine(QStringLiteral("claude")), ExternalAgent::Claude);
    QCOMPARE(ExternalAgent::kindFromEngine(QStringLiteral("opencode")), ExternalAgent::OpenCode);
    QCOMPARE(ExternalAgent::kindFromEngine(QStringLiteral("antigravity")), ExternalAgent::Antigravity);
    QCOMPARE(ExternalAgent::engineId(ExternalAgent::Claude), QStringLiteral("claude"));
    QCOMPARE(ExternalAgent::label(ExternalAgent::Antigravity), QStringLiteral("Antigravity"));
  }

  void buildsClaudeArguments()
  {
    ExternalAgent::Config config;
    config.kind = ExternalAgent::Claude;
    config.model = QStringLiteral("claude-sonnet-4-5");
    config.sessionId = QStringLiteral("sess-1");
    config.prompt = QStringLiteral("List the files");
    config.disallowedTools << QStringLiteral("Bash");
    const QStringList args = ExternalAgent::argumentsFor(config);
    QVERIFY(args.contains(QStringLiteral("--output-format")));
    QVERIFY(args.contains(QStringLiteral("stream-json")));
    QVERIFY(args.contains(QStringLiteral("--resume")));
    QVERIFY(args.contains(QStringLiteral("sess-1")));
    QVERIFY(args.contains(QStringLiteral("--disallowedTools")));
    QCOMPARE(args.last(), QStringLiteral("List the files"));
  }

  void buildsOpenCodeAndAntigravityArguments()
  {
    ExternalAgent::Config config;
    config.kind = ExternalAgent::OpenCode;
    config.model = QStringLiteral("opencode/big-pickle");
    config.prompt = QStringLiteral("hi");
    config.autoApprove = true;
    QStringList args = ExternalAgent::argumentsFor(config);
    QCOMPARE(args.mid(0, 4), (QStringList{QStringLiteral("run"), QStringLiteral("--thinking"),
                                         QStringLiteral("--format"), QStringLiteral("json")}));
    QVERIFY(args.contains(QStringLiteral("--auto")));
    QCOMPARE(args.last(), QStringLiteral("hi"));

    // Materialized image attachments travel as OpenCode --file args,
    // before the prompt positional.
    config.attachFiles << QStringLiteral("/ws/.lazycoder/attachments/a.png")
                       << QStringLiteral("/ws/.lazycoder/attachments/b.png");
    args = ExternalAgent::argumentsFor(config);
    const int fileIndex = args.indexOf(QStringLiteral("--file"));
    QVERIFY(fileIndex >= 0);
    QCOMPARE(args.value(fileIndex + 1), QStringLiteral("/ws/.lazycoder/attachments/a.png"));
    QCOMPARE(args.value(fileIndex + 3), QStringLiteral("/ws/.lazycoder/attachments/b.png"));
    QCOMPARE(args.last(), QStringLiteral("hi"));
    config.attachFiles.clear();

    config.kind = ExternalAgent::Antigravity;
    config.autoApprove = false;
    args = ExternalAgent::argumentsFor(config);
    QCOMPARE(args.value(0), QStringLiteral("--print"));
    QCOMPARE(args.value(1), QStringLiteral("hi"));
    QVERIFY(!args.contains(QStringLiteral("--dangerously-skip-permissions")));
  }

  void effortArgumentsPassThrough()
  {
    ExternalAgent::Config config;
    config.kind = ExternalAgent::Claude;
    config.prompt = QStringLiteral("hi");
    config.effort = QStringLiteral("high");
    QStringList args = ExternalAgent::argumentsFor(config);
    const int effortIndex = args.indexOf(QStringLiteral("--effort"));
    QVERIFY(effortIndex >= 0);
    QCOMPARE(args.value(effortIndex + 1), QStringLiteral("high"));

    // Provider-catalog values Claude doesn't accept clamp onto its set;
    // "auto" (provider default) sends nothing.
    config.effort = QStringLiteral("xhigh");
    args = ExternalAgent::argumentsFor(config);
    QCOMPARE(args.value(args.indexOf(QStringLiteral("--effort")) + 1), QStringLiteral("max"));
    config.effort = QStringLiteral("auto");
    args = ExternalAgent::argumentsFor(config);
    QVERIFY(!args.contains(QStringLiteral("--effort")));

    config.kind = ExternalAgent::Antigravity;
    config.effort = QStringLiteral("minimal");
    args = ExternalAgent::argumentsFor(config);
    QCOMPARE(args.value(args.indexOf(QStringLiteral("--effort")) + 1), QStringLiteral("low"));
    config.effort = QStringLiteral("xhigh");
    args = ExternalAgent::argumentsFor(config);
    QCOMPARE(args.value(args.indexOf(QStringLiteral("--effort")) + 1), QStringLiteral("xhigh"));
  }
  void readsOpenCodeJsonlFromAProcess()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString script = dir.path() + QStringLiteral("/fake-opencode.sh");
    QFile file(script);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("#!/bin/sh\ncat <<'EOF'\n"
               "{\"type\":\"text\",\"sessionID\":\"s1\",\"part\":{\"type\":\"text\",\"id\":\"p1\",\"text\":\"Hello\"}}\n"
               "{\"type\":\"tool_use\",\"sessionID\":\"s1\",\"part\":{\"type\":\"tool\",\"callID\":\"t1\",\"tool\":\"read\",\"state\":{\"status\":\"completed\",\"input\":{\"path\":\"a.txt\"},\"output\":\"body\"}}}\n"
               "{\"type\":\"step_finish\",\"sessionID\":\"s1\",\"part\":{\"tokens\":{\"input\":10,\"output\":5},\"cost\":0.01}}\n"
               "EOF\n");
    file.close();
    QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);

    ExternalAgent agent;
    QSignalSpy text(&agent, &ExternalAgent::textDelta);
    QSignalSpy tools(&agent, &ExternalAgent::toolStarted);
    QSignalSpy ends(&agent, &ExternalAgent::toolFinished);
    QSignalSpy usage(&agent, &ExternalAgent::usage);
    QSignalSpy finished(&agent, &ExternalAgent::finished);
    QSignalSpy failed(&agent, &ExternalAgent::failed);

    ExternalAgent::Config config;
    config.kind = ExternalAgent::OpenCode;
    config.executable = script;
    config.model = QStringLiteral("test/model");
    config.prompt = QStringLiteral("hi");
    config.workspace = dir.path();
    agent.start(config, {});

    QTRY_VERIFY_WITH_TIMEOUT(finished.count() + failed.count() > 0, 5000);
    QVERIFY2(failed.isEmpty(), "the fake engine must not report an error");
    QVERIFY(!text.isEmpty());
    QVERIFY(!tools.isEmpty());
    QVERIFY(!ends.isEmpty());
    QVERIFY(!usage.isEmpty());
    QCOMPARE(tools.first().at(1).toString(), QStringLiteral("read"));
  }

  void opencodeZeroCostIsReportedAndAbsentCostIsUnknown()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString script = dir.path() + QStringLiteral("/fake-opencode-cost.sh");
    QFile file(script);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("#!/bin/sh\ncat <<'EOF'\n"
               "{\"type\":\"text\",\"sessionID\":\"s1\",\"part\":{\"type\":\"text\",\"id\":\"p1\",\"text\":\"okay\"}}\n"
               "{\"type\":\"step_finish\",\"sessionID\":\"s1\",\"part\":{\"tokens\":{\"input\":4904,\"output\":4,\"reasoning\":14,\"cache\":{\"read\":1792,\"write\":0}},\"cost\":0}}\n"
               "EOF\n");
    file.close();
    QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);

    ExternalAgent agent;
    QSignalSpy usage(&agent, &ExternalAgent::usage);
    QSignalSpy finished(&agent, &ExternalAgent::finished);
    QSignalSpy failed(&agent, &ExternalAgent::failed);
    ExternalAgent::Config config;
    config.kind = ExternalAgent::OpenCode;
    config.executable = script;
    config.model = QStringLiteral("opencode/iceman-free");
    config.prompt = QStringLiteral("hi");
    config.workspace = dir.path();
    agent.start(config, {});
    QTRY_VERIFY_WITH_TIMEOUT(finished.count() + failed.count() > 0, 5000);
    QVERIFY2(failed.isEmpty(), "the fake engine must not report an error");
    QVERIFY(!usage.isEmpty());
    const QJsonObject used = usage.last().at(0).toJsonObject();
    QVERIFY(used.contains(QStringLiteral("costUsd")));
    QCOMPARE(used.value(QStringLiteral("costUsd")).toDouble(), 0.0);
    QCOMPARE(qint64(used.value(QStringLiteral("inputTokens")).toDouble()), 4904);
    QCOMPARE(qint64(used.value(QStringLiteral("outputTokens")).toDouble()), 4);

    // Step_finish without a cost field is unknown, not free.
    const QString script2 = dir.path() + QStringLiteral("/fake-opencode-nocost.sh");
    QFile file2(script2);
    QVERIFY(file2.open(QIODevice::WriteOnly));
    file2.write("#!/bin/sh\ncat <<'EOF'\n"
                "{\"type\":\"step_finish\",\"sessionID\":\"s1\",\"part\":{\"tokens\":{\"input\":10,\"output\":5}}}\n"
                "EOF\n");
    file2.close();
    QFile::setPermissions(script2, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    ExternalAgent agent2;
    QSignalSpy usage2(&agent2, &ExternalAgent::usage);
    QSignalSpy finished2(&agent2, &ExternalAgent::finished);
    QSignalSpy failed2(&agent2, &ExternalAgent::failed);
    config.executable = script2;
    agent2.start(config, {});
    QTRY_VERIFY_WITH_TIMEOUT(finished2.count() + failed2.count() > 0, 5000);
    QVERIFY2(failed2.isEmpty(), "the fake engine must not report an error");
    QVERIFY(!usage2.isEmpty());
    QVERIFY(!usage2.last().at(0).toJsonObject().contains(QStringLiteral("costUsd")));
  }

  void engineStdinIsAtEOF()
  {
    // Regression: real opencode drains stdin to EOF before its first event,
    // and a QProcess stdin pipe is held open forever by default - CLI turns
    // hung silently. The fake engine mimics that: it must see EOF at once
    // (prompt arrives via argv, stdin is /dev/null) or this times out.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString script = dir.path() + QStringLiteral("/fake-opencode-stdin.sh");
    QFile file(script);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("#!/bin/sh\n"
               "cat >/dev/null\n"
               "cat <<'EOF'\n"
               "{\"type\":\"text\",\"sessionID\":\"s1\",\"part\":{\"type\":\"text\",\"id\":\"p1\",\"text\":\"Hello\"}}\n"
               "EOF\n");
    file.close();
    QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);

    ExternalAgent agent;
    QSignalSpy text(&agent, &ExternalAgent::textDelta);
    QSignalSpy finished(&agent, &ExternalAgent::finished);
    QSignalSpy failed(&agent, &ExternalAgent::failed);

    ExternalAgent::Config config;
    config.kind = ExternalAgent::OpenCode;
    config.executable = script;
    config.prompt = QStringLiteral("hi");
    config.workspace = dir.path();
    agent.start(config, {});

    QTRY_VERIFY_WITH_TIMEOUT(finished.count() + failed.count() > 0, 5000);
    QVERIFY2(failed.isEmpty(), "the fake engine must not report an error");
    QVERIFY(!text.isEmpty());
  }

  void readsClaudeStreamJsonFromAProcess()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString script = dir.path() + QStringLiteral("/fake-claude.sh");
    QFile file(script);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("#!/bin/sh\ncat <<'EOF'\n"
               "{\"type\":\"system\",\"subtype\":\"init\",\"session_id\":\"abc\",\"model\":\"m\"}\n"
               "{\"type\":\"stream_event\",\"event\":{\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\",\"text\":\"Hi\"}}}\n"
               "{\"type\":\"result\",\"subtype\":\"success\",\"session_id\":\"abc\",\"result\":\"Hi\",\"total_cost_usd\":0.02,\"usage\":{\"input_tokens\":8,\"output_tokens\":2}}\n"
               "EOF\n");
    file.close();
    QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);

    ExternalAgent agent;
    QSignalSpy text(&agent, &ExternalAgent::textDelta);
    QSignalSpy sessions(&agent, &ExternalAgent::sessionId);
    QSignalSpy usage(&agent, &ExternalAgent::usage);
    QSignalSpy finished(&agent, &ExternalAgent::finished);
    QSignalSpy failed(&agent, &ExternalAgent::failed);

    ExternalAgent::Config config;
    config.kind = ExternalAgent::Claude;
    config.executable = script;
    config.prompt = QStringLiteral("hi");
    config.workspace = dir.path();
    agent.start(config, {});

    QTRY_VERIFY_WITH_TIMEOUT(finished.count() + failed.count() > 0, 5000);
    QVERIFY2(failed.isEmpty(), "the fake engine must not report an error");
    QCOMPARE(sessions.first().at(0).toString(), QStringLiteral("abc"));
    QCOMPARE(text.first().at(0).toString(), QStringLiteral("Hi"));
    QVERIFY(!usage.isEmpty());
  }
};

QTEST_MAIN(TestExternalAgent)
#include "test_externalagent.moc"
