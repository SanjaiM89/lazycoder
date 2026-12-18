#include "agent/swarm.h"
#include "agent/tools.h"
#include "core/conversationstore.h"
#include "core/settings.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

using namespace lazycoder;

namespace {

void writeRole(const QString &workspace, const QString &file, const QString &text)
{
  const QString directory = QDir(workspace).filePath(QStringLiteral(".lazycoder/agents"));
  QDir().mkpath(directory);
  QFile role(QDir(directory).filePath(file));
  QVERIFY(role.open(QIODevice::WriteOnly | QIODevice::Text));
  role.write(text.toUtf8());
  role.close();
}

QString roleMarkdown(const QString &name, const QString &tools, bool canWrite = false,
                     const QString &body = QStringLiteral("Do the delegated work."))
{
  return QStringLiteral("---\nname: %1\ndescription: test role %1\ntools: [%2]\n"
                        "can_write: %3\nmax_turns: 5\nmax_tokens: 5000\n---\n%4\n")
      .arg(name, tools, canWrite ? QStringLiteral("true") : QStringLiteral("false"), body);
}

struct FakeRunner {
  SwarmManager *manager = nullptr;
  QVector<SwarmTurnSpec> started;
  QStringList cancelled;
  int active = 0;
  int maxActive = 0;
  int delayMs = 80;
  bool autoFinish = true;
  std::function<QString(const SwarmTurnSpec &)> summary = [](const SwarmTurnSpec &spec) {
    return QStringLiteral("result for ") + spec.taskPrompt;
  };
  std::function<void(const SwarmTurnSpec &)> onStart;

  SwarmRunner runner()
  {
    SwarmRunner out;
    out.start = [this](const SwarmTurnSpec &spec) {
      started.append(spec);
      ++active;
      maxActive = qMax(maxActive, active);
      if (onStart) onStart(spec);
      if (autoFinish) {
        QTimer::singleShot(delayMs, manager, [this, spec] {
          --active;
          manager->noteFinished(spec.agentId, AgentState::Completed, {}, summary(spec));
        });
      }
      return true;
    };
    out.cancel = [this](const QString &requestId) { cancelled.append(requestId); };
    return out;
  }
};

bool runGit(const QString &directory, const QStringList &arguments, QString *output = nullptr)
{
  QProcess process;
  process.setWorkingDirectory(directory);
  process.start(QStringLiteral("git"), arguments);
  if (!process.waitForStarted(5000) || !process.waitForFinished(30000)) return false;
  const QString text = QString::fromUtf8(process.readAllStandardOutput())
      + QString::fromUtf8(process.readAllStandardError());
  if (output) *output = text;
  return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
}

SpawnContext contextFor(ConversationStore &store, const QString &parentId)
{
  const Session *parent = store.find(parentId);
  SpawnContext context;
  context.parentSessionId = parentId;
  if (parent) {
    context.workspace = parent->workspace;
    context.mode = parent->mode;
  }
  context.parentDepth = 0;
  context.callerCanSpawn = true;
  return context;
}

} // namespace

class TestSwarm : public QObject {
  Q_OBJECT
private slots:
  void roleMarkdownParsesFrontMatter()
  {
    const AgentRole role = parseAgentRoleMarkdown(
        QStringLiteral("---\nname: reviewer\ndescription: Reviews diffs\n"
                       "tools: [read_file, search_files]\nmodel: strong\nmax_turns: 7\n"
                       "max_tokens: 12000\ncan_write: false\ncan_spawn: true\n---\n"
                       "Review carefully.\n"),
        QStringLiteral("fallback"));
    QCOMPARE(role.name, QStringLiteral("reviewer"));
    QCOMPARE(role.description, QStringLiteral("Reviews diffs"));
    QCOMPARE(role.allowedTools, (QStringList{QStringLiteral("read_file"), QStringLiteral("search_files")}));
    QCOMPARE(role.model, QStringLiteral("strong"));
    QCOMPARE(role.maxTurns, 7);
    QCOMPARE(role.maxTokens, 12000);
    QVERIFY(!role.canWrite);
    QVERIFY(role.canSpawn);
    QCOMPARE(role.systemPrompt, QStringLiteral("Review carefully."));
  }

  void projectRoleOverridesHarnessRole()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString harness = QDir(dir.path()).filePath(QStringLiteral(".harness/agents"));
    QDir().mkpath(harness);
    QFile low(QDir(harness).filePath(QStringLiteral("custom.md")));
    QVERIFY(low.open(QIODevice::WriteOnly));
    low.write("---\nname: custom\ndescription: harness version\n---\nlow\n");
    low.close();
    writeRole(dir.path(), QStringLiteral("custom.md"),
              QStringLiteral("---\nname: custom\ndescription: project version\n---\nhigh\n"));
    const RoleRegistry roles = RoleRegistry::load(dir.path());
    QCOMPARE(roles.role(QStringLiteral("custom")).description, QStringLiteral("project version"));
  }

  void spawnsRunConcurrentlyAndReturnInOrder()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.swarmEnabled = true;
    settings.swarmMaxConcurrent = 4;
    settings.swarmTokenBudget = 1000000;
    writeRole(dir.path(), QStringLiteral("probe.md"), roleMarkdown(QStringLiteral("probe"), QStringLiteral("read_file")));
    Session &parent = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent"));
    const QString parentId = parent.id;
    SwarmManager manager(&store, &settings);
    FakeRunner fake;
    fake.manager = &manager;
    fake.delayMs = 120;

    QStringList ids;
    QStringList labels;
    for (int i = 0; i < 3; ++i) {
      SpawnRequest request;
      request.role = QStringLiteral("probe");
      request.label = QStringLiteral("worker %1").arg(i);
      request.taskPrompt = QStringLiteral("inspect area %1").arg(i);
      labels.append(request.label);
      const SpawnReply reply = manager.spawn(request, contextFor(store, parentId), fake.runner());
      QVERIFY2(reply.ok(), qPrintable(reply.error));
      ids.append(reply.agentId);
    }
    const QVector<AgentResult> results = manager.waitAll(ids, 5000);
    QCOMPARE(fake.maxActive, 3); // all three overlapped
    QCOMPARE(results.size(), 3);
    for (int i = 0; i < results.size(); ++i) {
      QCOMPARE(results[i].finalState, AgentState::Completed);
      QCOMPARE(results[i].label, labels[i]); // request order preserved
      QVERIFY(results[i].summary.contains(QStringLiteral("area %1").arg(i)));
    }
  }

  void maxConcurrentQueuesTheRest()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.swarmEnabled = true;
    settings.swarmMaxConcurrent = 2;
    settings.swarmTokenBudget = 1000000;
    writeRole(dir.path(), QStringLiteral("probe.md"), roleMarkdown(QStringLiteral("probe"), QStringLiteral("read_file")));
    Session &parent = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent"));
    const QString parentId = parent.id;
    SwarmManager manager(&store, &settings);
    FakeRunner fake;
    fake.manager = &manager;
    fake.delayMs = 60;

    QStringList ids;
    for (int i = 0; i < 5; ++i) {
      SpawnRequest request;
      request.role = QStringLiteral("probe");
      request.label = QStringLiteral("worker %1").arg(i);
      request.taskPrompt = QStringLiteral("task %1").arg(i);
      const SpawnReply reply = manager.spawn(request, contextFor(store, parentId), fake.runner());
      QVERIFY2(reply.ok(), qPrintable(reply.error));
      ids.append(reply.agentId);
    }
    const QVector<AgentResult> results = manager.waitAll(ids, 5000);
    QCOMPARE(fake.started.size(), 5);
    QVERIFY(fake.maxActive <= 2);
    QCOMPARE(fake.maxActive, 2);
    for (const AgentResult &result : results) QCOMPARE(result.finalState, AgentState::Completed);
  }

  void depthLimitRejectsSpawn()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.swarmEnabled = true;
    settings.swarmMaxDepth = 1;
    writeRole(dir.path(), QStringLiteral("probe.md"), roleMarkdown(QStringLiteral("probe"), QStringLiteral("read_file")));
    Session &parent = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent"));
    const QString parentId = parent.id;
    SwarmManager manager(&store, &settings);
    FakeRunner fake;
    fake.manager = &manager;
    fake.autoFinish = false;

    SpawnContext context = contextFor(store, parentId);
    context.parentDepth = 1;
    SpawnRequest request;
    request.role = QStringLiteral("probe");
    request.taskPrompt = QStringLiteral("nested work");
    const SpawnReply reply = manager.spawn(request, context, fake.runner());
    QVERIFY(!reply.ok());
    QVERIFY(reply.error.contains(QStringLiteral("depth")));
    QCOMPARE(fake.started.size(), 0);
  }

  void tokenBudgetCancelsRunningWorkers()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.swarmEnabled = true;
    settings.swarmMaxConcurrent = 4;
    settings.swarmTokenBudget = 1000;
    writeRole(dir.path(), QStringLiteral("probe.md"), roleMarkdown(QStringLiteral("probe"), QStringLiteral("read_file")));
    Session &parent = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent"));
    const QString parentId = parent.id;
    SwarmManager manager(&store, &settings);
    FakeRunner fake;
    fake.manager = &manager;
    fake.autoFinish = false;
    QSignalSpy warnings(&manager, &SwarmManager::budgetWarning);

    QStringList ids;
    for (int i = 0; i < 3; ++i) {
      SpawnRequest request;
      request.role = QStringLiteral("probe");
      request.taskPrompt = QStringLiteral("budget task %1").arg(i);
      const SpawnReply reply = manager.spawn(request, contextFor(store, parentId), fake.runner());
      QVERIFY2(reply.ok(), qPrintable(reply.error));
      ids.append(reply.agentId);
    }
    QTRY_COMPARE_WITH_TIMEOUT(fake.started.size(), 3, 2000);
    manager.noteUsage(ids.first(),
                      QJsonObject{{QStringLiteral("input_tokens"), 1200},
                                  {QStringLiteral("output_tokens"), 10}});
    QCOMPARE(warnings.size(), 1);
    for (const QString &id : ids) {
      QCOMPARE(manager.result(id).finalState, AgentState::Cancelled);
      QVERIFY(manager.result(id).partial);
    }
    QCOMPARE(fake.cancelled.size(), 3);
  }

  void cancelAllStopsEveryWorker()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.swarmEnabled = true;
    settings.swarmMaxConcurrent = 4;
    writeRole(dir.path(), QStringLiteral("probe.md"), roleMarkdown(QStringLiteral("probe"), QStringLiteral("read_file")));
    Session &parent = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent"));
    const QString parentId = parent.id;
    SwarmManager manager(&store, &settings);
    FakeRunner fake;
    fake.manager = &manager;
    fake.autoFinish = false;

    QStringList ids;
    for (int i = 0; i < 3; ++i) {
      SpawnRequest request;
      request.role = QStringLiteral("probe");
      request.taskPrompt = QStringLiteral("cancel task %1").arg(i);
      const SpawnReply reply = manager.spawn(request, contextFor(store, parentId), fake.runner());
      QVERIFY(reply.ok());
      ids.append(reply.agentId);
    }
    QTRY_COMPARE_WITH_TIMEOUT(fake.started.size(), 3, 2000);
    manager.cancelAll();
    QCOMPARE(fake.cancelled.size(), 3);
    for (const QString &id : ids) QCOMPARE(manager.result(id).finalState, AgentState::Cancelled);
    QTest::qWait(80);
    QCOMPARE(fake.started.size(), 3); // nothing new started
  }

  void readOnlyRoleCannotUseWriteTools()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.swarmEnabled = true;
    writeRole(dir.path(), QStringLiteral("readonly.md"),
              roleMarkdown(QStringLiteral("readonly"), QStringLiteral("read_file, write_file"), false));
    Session &parent = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent"));
    const QString parentId = parent.id;
    SwarmManager manager(&store, &settings);
    FakeRunner fake;
    fake.manager = &manager;
    fake.autoFinish = false;

    SpawnRequest request;
    request.role = QStringLiteral("readonly");
    request.taskPrompt = QStringLiteral("look but do not touch");
    const SpawnReply reply = manager.spawn(request, contextFor(store, parentId), fake.runner());
    QVERIFY2(reply.ok(), qPrintable(reply.error));
    QTRY_COMPARE_WITH_TIMEOUT(fake.started.size(), 1, 2000);
    const Session *child = store.find(fake.started.first().sessionId);
    QVERIFY(child);
    const SwarmWorkerPolicy policy = SwarmWorkerPolicy::forSession(*child);
    QVERIFY(policy.worker);
    QVERIFY(policy.allowsTool(QStringLiteral("read_file")));
    QVERIFY(!policy.allowsTool(QStringLiteral("write_file")));
    QVERIFY(!policy.allowsTool(QStringLiteral("run_command")));
    QVERIFY(!policy.allowsTool(QStringLiteral("spawn_agent")));
    manager.cancelAll();
  }

  void identicalSpawnIsRefusedOnThirdAttempt()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.swarmEnabled = true;
    writeRole(dir.path(), QStringLiteral("probe.md"), roleMarkdown(QStringLiteral("probe"), QStringLiteral("read_file")));
    Session &parent = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent"));
    const QString parentId = parent.id;
    SwarmManager manager(&store, &settings);
    FakeRunner fake;
    fake.manager = &manager;
    fake.autoFinish = false;

    SpawnRequest request;
    request.role = QStringLiteral("probe");
    request.taskPrompt = QStringLiteral("same exact work");
    QVERIFY(manager.spawn(request, contextFor(store, parentId), fake.runner()).ok());
    QVERIFY(manager.spawn(request, contextFor(store, parentId), fake.runner()).ok());
    const SpawnReply third = manager.spawn(request, contextFor(store, parentId), fake.runner());
    QVERIFY(!third.ok());
    QVERIFY(third.error.contains(QStringLiteral("identical")));
    manager.cancelAll();
  }

  void disabledFeatureRejectsSpawn()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.swarmEnabled = false;
    writeRole(dir.path(), QStringLiteral("probe.md"), roleMarkdown(QStringLiteral("probe"), QStringLiteral("read_file")));
    Session &parent = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent"));
    const QString parentId = parent.id;
    SwarmManager manager(&store, &settings);
    FakeRunner fake;
    fake.manager = &manager;

    SpawnRequest request;
    request.role = QStringLiteral("probe");
    request.taskPrompt = QStringLiteral("work");
    const SpawnReply reply = manager.spawn(request, contextFor(store, parentId), fake.runner());
    QVERIFY(!reply.ok());
    QVERIFY(reply.error.contains(QStringLiteral("disabled")));
    QTest::qWait(50);
    QCOMPARE(fake.started.size(), 0);
  }

  void resultIsTruncatedAndTranscriptPersisted()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.swarmEnabled = true;
    writeRole(dir.path(), QStringLiteral("probe.md"), roleMarkdown(QStringLiteral("probe"), QStringLiteral("read_file")));
    Session &parent = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent"));
    const QString parentId = parent.id;
    SwarmManager manager(&store, &settings);
    FakeRunner fake;
    fake.manager = &manager;
    fake.summary = [](const SwarmTurnSpec &) { return QString(10000, QLatin1Char('x')); };

    SpawnRequest request;
    request.role = QStringLiteral("probe");
    request.taskPrompt = QStringLiteral("long result");
    const SpawnReply reply = manager.spawn(request, contextFor(store, parentId), fake.runner());
    QVERIFY2(reply.ok(), qPrintable(reply.error));
    const QVector<AgentResult> results = manager.waitAll({reply.agentId}, 5000);
    QCOMPARE(results.size(), 1);
    QVERIFY(results.first().summary.size() <= 4000);
    QVERIFY(results.first().summary.contains(QStringLiteral("[truncated")));
    QVERIFY(QFile::exists(results.first().transcriptPath));
    QFile transcript(results.first().transcriptPath);
    QVERIFY(transcript.open(QIODevice::ReadOnly | QIODevice::Text));
    const QByteArray contents = transcript.readAll();
    QVERIFY(contents.contains("\"type\":\"agent\""));
    QVERIFY(contents.contains(reply.agentId.toUtf8()));
  }

  void pathSandboxRejectsTraversalAndSymlink()
  {
    QTemporaryDir root;
    QTemporaryDir outside;
    QVERIFY(root.isValid());
    QVERIFY(outside.isValid());
    QFile secret(QDir(outside.path()).filePath(QStringLiteral("secret.txt")));
    QVERIFY(secret.open(QIODevice::WriteOnly));
    secret.write("outside\n");
    secret.close();
    QFile inside(QDir(root.path()).filePath(QStringLiteral("inside.txt")));
    QVERIFY(inside.open(QIODevice::WriteOnly));
    inside.write("inside\n");
    inside.close();
    const QString link = QDir(root.path()).filePath(QStringLiteral("escape"));
    if (!QFile::link(outside.path(), link)) QSKIP("symlinks are not supported here");
    QVERIFY(ToolRegistry::resolveInside(root.path(), QStringLiteral("inside.txt"))
                .startsWith(QFileInfo(root.path()).canonicalFilePath()));
    QVERIFY(ToolRegistry::resolveInside(root.path(), QStringLiteral("../outside.txt")).isEmpty());
    QVERIFY(ToolRegistry::resolveInside(root.path(), QStringLiteral("escape/secret.txt")).isEmpty());
  }

  void sharedWorkspacePathLocksAreExclusive()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.swarmEnabled = true;
    settings.swarmMaxConcurrent = 4;
    writeRole(dir.path(), QStringLiteral("writer.md"),
              roleMarkdown(QStringLiteral("writer"), QStringLiteral("read_file, write_file"), true));
    Session &parent = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent"));
    const QString parentId = parent.id;
    SwarmManager manager(&store, &settings);
    FakeRunner fake;
    fake.manager = &manager;
    fake.autoFinish = false;

    SpawnRequest request;
    request.role = QStringLiteral("writer");
    request.taskPrompt = QStringLiteral("edit a.txt");
    request.writePaths = {QStringLiteral("a.txt")};
    const SpawnReply first = manager.spawn(request, contextFor(store, parentId), fake.runner());
    QVERIFY2(first.ok(), qPrintable(first.error));

    request.taskPrompt = QStringLiteral("also edit a.txt");
    const SpawnReply second = manager.spawn(request, contextFor(store, parentId), fake.runner());
    QVERIFY(!second.ok());
    QVERIFY(second.error.contains(QStringLiteral("owned")));

    manager.cancel(first.agentId);
    request.taskPrompt = QStringLiteral("edit a.txt after release");
    const SpawnReply third = manager.spawn(request, contextFor(store, parentId), fake.runner());
    QVERIFY2(third.ok(), qPrintable(third.error));
    manager.cancelAll();
  }

  void declaredWriteSetIsEnforced()
  {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ToolContext context;
    context.workspaceRoot = root.path();
    context.allowWrite = true;
    context.allowedWritePaths = {QDir(QFileInfo(root.path()).canonicalFilePath())
                                     .filePath(QStringLiteral("allowed.txt"))};
    ToolRegistry registry(context);
    const ToolResult allowed = registry.execute(
        QStringLiteral("write_file"),
        QJsonObject{{QStringLiteral("path"), QStringLiteral("allowed.txt")},
                    {QStringLiteral("content"), QStringLiteral("ok")}});
    QVERIFY2(allowed.ok, qPrintable(allowed.output));
    const ToolResult denied = registry.execute(
        QStringLiteral("write_file"),
        QJsonObject{{QStringLiteral("path"), QStringLiteral("other.txt")},
                    {QStringLiteral("content"), QStringLiteral("no")}});
    QVERIFY(!denied.ok);
    QVERIFY(denied.output.contains(QStringLiteral("declared write set")));
    QVERIFY(!QFile::exists(QDir(root.path()).filePath(QStringLiteral("other.txt"))));
  }

  void gitWorktreeIsolatesAndMergeReportsConflict()
  {
    QTemporaryDir repo;
    QTemporaryDir data;
    QVERIFY(repo.isValid());
    QVERIFY(data.isValid());
    QString output;
    QVERIFY(runGit(repo.path(), {QStringLiteral("init"), QStringLiteral("-q")}, &output));
    QVERIFY(runGit(repo.path(), {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@example.com")}, &output));
    QVERIFY(runGit(repo.path(), {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Test")}, &output));
    QFile shared(QDir(repo.path()).filePath(QStringLiteral("shared.txt")));
    QVERIFY(shared.open(QIODevice::WriteOnly));
    shared.write("base\n");
    shared.close();
    QVERIFY(runGit(repo.path(), {QStringLiteral("add"), QStringLiteral(".")}, &output));
    QVERIFY(runGit(repo.path(), {QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("base")}, &output));

    ConversationStore store(data.path());
    AppSettings settings;
    settings.swarmEnabled = true;
    settings.swarmMaxConcurrent = 4;
    settings.swarmTokenBudget = 1000000;
    writeRole(repo.path(), QStringLiteral("writer.md"),
              roleMarkdown(QStringLiteral("writer"), QStringLiteral("read_file, write_file, run_command"), true));
    Session &parent = store.create(QStringLiteral("Parent"), repo.path(), QStringLiteral("agent"));
    const QString parentId = parent.id;
    SwarmManager manager(&store, &settings);
    FakeRunner fake;
    fake.manager = &manager;
    fake.onStart = [](const SwarmTurnSpec &spec) {
      QFile file(QDir(spec.workspace).filePath(QStringLiteral("shared.txt")));
      if (!file.open(QIODevice::Append)) return;
      file.write(spec.taskPrompt.toUtf8());
    };

    QStringList ids;
    for (const QString &text : {QStringLiteral("one\n"), QStringLiteral("two\n")}) {
      SpawnRequest request;
      request.role = QStringLiteral("writer");
      request.taskPrompt = text;
      request.label = text.trimmed();
      request.workspace = WorkspaceMode::GitWorktree;
      const SpawnReply reply = manager.spawn(request, contextFor(store, parentId), fake.runner());
      QVERIFY2(reply.ok(), qPrintable(reply.error));
      ids.append(reply.agentId);
    }
    const QVector<AgentResult> results = manager.waitAll(ids, 10000);
    QCOMPARE(results.size(), 2);
    QVERIFY(results[0].workspace != results[1].workspace);
    QVERIFY(!results[0].workspace.isEmpty());
    QVERIFY(!results[0].diffStat.isEmpty());
    QVERIFY(results[0].artifacts.contains(QStringLiteral("shared.txt")));
    QFile parentFile(QDir(repo.path()).filePath(QStringLiteral("shared.txt")));
    QVERIFY(parentFile.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromUtf8(parentFile.readAll()), QStringLiteral("base\n"));
    parentFile.close();

    const MergeResult first = manager.mergeResult(ids[0], true);
    QVERIFY2(first.ok, qPrintable(first.message));
    const MergeResult second = manager.mergeResult(ids[1], true);
    QVERIFY(second.conflict);
    QVERIFY(second.conflictedPaths.contains(QStringLiteral("shared.txt")));
    QVERIFY(manager.discardResult(ids[0]));
    QVERIFY(manager.discardResult(ids[1]));
    QVERIFY(!QFileInfo::exists(results[0].workspace));
  }

  void sharedBoardClaimsAreAtomicAndMailboxReadsOnce()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    SwarmManager manager(&store, &settings);
    Session &parent = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent"));
    const QString parentId = parent.id;
    const QString swarmId = SwarmManager::swarmIdFor(&store, parentId);

    const QString added =
        manager.boardAction(swarmId, QStringLiteral("w-a"), QStringLiteral("add"),
                            QJsonObject{{QStringLiteral("title"), QStringLiteral("Inspect parser")}});
    QVERIFY(added.contains(QStringLiteral("Inspect parser")));
    QFile boardFile(QDir(dir.path()).filePath(
        QStringLiteral(".lazycoder/swarm/%1/board.json").arg(swarmId)));
    QVERIFY(boardFile.open(QIODevice::ReadOnly));
    const QJsonObject board = QJsonDocument::fromJson(boardFile.readAll()).object();
    const QString taskId = board.value(QStringLiteral("tasks")).toArray().first()
                               .toObject().value(QStringLiteral("id")).toString();
    QVERIFY(!taskId.isEmpty());

    QVERIFY(manager.boardAction(swarmId, QStringLiteral("w-a"), QStringLiteral("claim"),
                                QJsonObject{{QStringLiteral("task_id"), taskId}})
                .contains(QStringLiteral("Claimed")));
    QVERIFY(manager.boardAction(swarmId, QStringLiteral("w-b"), QStringLiteral("claim"),
                                QJsonObject{{QStringLiteral("task_id"), taskId}})
                .contains(QStringLiteral("already")));
    QVERIFY(manager.boardAction(swarmId, QStringLiteral("w-b"), QStringLiteral("update"),
                                QJsonObject{{QStringLiteral("task_id"), taskId},
                                            {QStringLiteral("status"), QStringLiteral("done")}})
                .contains(QStringLiteral("owned by")));
    QVERIFY(manager.boardAction(swarmId, QStringLiteral("w-a"), QStringLiteral("update"),
                                QJsonObject{{QStringLiteral("task_id"), taskId},
                                            {QStringLiteral("status"), QStringLiteral("done")},
                                            {QStringLiteral("note"), QStringLiteral("verified")}})
                .contains(QStringLiteral("done")));

    QVERIFY(!manager.recordPeerMessage(swarmId, QStringLiteral("w-a"), QStringLiteral("w-b"),
                                       QStringLiteral("please review the parser"))
                .isEmpty());
    const QString inbox = manager.boardAction(swarmId, QStringLiteral("w-b"),
                                              QStringLiteral("inbox"), {});
    QVERIFY(inbox.contains(QStringLiteral("please review the parser")));
    QVERIFY(manager.boardAction(swarmId, QStringLiteral("w-b"), QStringLiteral("inbox"), {})
                .contains(QStringLiteral("no unread")));
  }

  void swarmRestoresCompletedAndMarksInterruptedAfterReload()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.swarmEnabled = true;
    writeRole(dir.path(), QStringLiteral("probe.md"), roleMarkdown(QStringLiteral("probe"), QStringLiteral("read_file")));
    Session &parent = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent"));
    const QString parentId = parent.id;
    const QString swarmId = SwarmManager::swarmIdFor(&store, parentId);
    QString agentId;
    {
      SwarmManager manager(&store, &settings);
      FakeRunner fake;
      fake.manager = &manager;
      SpawnRequest request;
      request.role = QStringLiteral("probe");
      request.taskPrompt = QStringLiteral("persist me");
      const SpawnReply reply = manager.spawn(request, contextFor(store, parentId), fake.runner());
      QVERIFY2(reply.ok(), qPrintable(reply.error));
      agentId = reply.agentId;
      manager.waitAll({agentId}, 5000);
    }

    SwarmManager reloaded(&store, &settings);
    reloaded.restoreSwarm(dir.path(), swarmId);
    SwarmSnapshot snapshot = reloaded.snapshot(swarmId);
    QVERIFY(snapshot.total >= 1);
    bool sawCompleted = false;
    for (const AgentSnapshot &agent : snapshot.agents) {
      if (agent.id == agentId) sawCompleted = agent.state == AgentState::Completed;
    }
    QVERIFY(sawCompleted);
    reloaded.restoreSwarm(dir.path(), swarmId); // idempotent
    QCOMPARE(reloaded.snapshot(swarmId).total, snapshot.total);

    // A record left running by a crash is surfaced as interrupted.
    const QString path = QDir(dir.path()).filePath(
        QStringLiteral(".lazycoder/swarm/%1/swarm.json").arg(swarmId));
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    file.close();
    QJsonArray agents = root.value(QStringLiteral("agents")).toArray();
    QJsonObject first = agents.first().toObject();
    first[QStringLiteral("state")] = QStringLiteral("running");
    agents.replace(0, first);
    root[QStringLiteral("agents")] = agents;
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(QJsonDocument(root).toJson());
    file.close();

    SwarmManager afterCrash(&store, &settings);
    afterCrash.restoreSwarm(dir.path(), swarmId);
    const AgentResult restored = afterCrash.result(agentId);
    QCOMPARE(restored.finalState, AgentState::Cancelled);
    QVERIFY(restored.partial);
    QVERIFY(restored.error.contains(QStringLiteral("Interrupted")));
  }

  void resultSchemaRetriesOnceThenSucceeds()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.swarmEnabled = true;
    writeRole(dir.path(), QStringLiteral("probe.md"), roleMarkdown(QStringLiteral("probe"), QStringLiteral("read_file")));
    Session &parent = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent"));
    const QString parentId = parent.id;
    SwarmManager manager(&store, &settings);
    int starts = 0;
    SwarmRunner runner;
    runner.start = [&](const SwarmTurnSpec &spec) {
      const int attempt = ++starts;
      QTimer::singleShot(5, &manager, [&manager, id = spec.agentId, attempt] {
        manager.noteFinished(id, AgentState::Completed, {},
                             attempt == 1 ? QStringLiteral("not json")
                                          : QStringLiteral("{\"answer\":\"ok\"}"));
      });
      return true;
    };
    runner.cancel = [](const QString &) {};
    SpawnRequest request;
    request.role = QStringLiteral("probe");
    request.taskPrompt = QStringLiteral("return an answer");
    request.resultSchema =
        QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                    {QStringLiteral("required"), QJsonArray{QStringLiteral("answer")}},
                    {QStringLiteral("properties"),
                     QJsonObject{{QStringLiteral("answer"),
                                  QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}}}}};
    const SpawnReply reply = manager.spawn(request, contextFor(store, parentId), runner);
    QVERIFY2(reply.ok(), qPrintable(reply.error));
    const AgentResult result = manager.waitAll({reply.agentId}, 5000).first();
    QCOMPARE(starts, 2);
    QCOMPARE(result.finalState, AgentState::Completed);
    QVERIFY(result.summary.contains(QStringLiteral("\"ok\"")));
  }

  void resultSchemaFailureAfterRetryIsReported()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.swarmEnabled = true;
    writeRole(dir.path(), QStringLiteral("probe.md"), roleMarkdown(QStringLiteral("probe"), QStringLiteral("read_file")));
    Session &parent = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent"));
    const QString parentId = parent.id;
    SwarmManager manager(&store, &settings);
    int starts = 0;
    SwarmRunner runner;
    runner.start = [&](const SwarmTurnSpec &spec) {
      ++starts;
      QTimer::singleShot(5, &manager, [&manager, id = spec.agentId] {
        manager.noteFinished(id, AgentState::Completed, {}, QStringLiteral("still not json"));
      });
      return true;
    };
    runner.cancel = [](const QString &) {};
    SpawnRequest request;
    request.role = QStringLiteral("probe");
    request.taskPrompt = QStringLiteral("return an answer");
    request.resultSchema = QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}};
    const SpawnReply reply = manager.spawn(request, contextFor(store, parentId), runner);
    QVERIFY2(reply.ok(), qPrintable(reply.error));
    const AgentResult result = manager.waitAll({reply.agentId}, 5000).first();
    QCOMPARE(starts, 2);
    QCOMPARE(result.finalState, AgentState::Failed);
    QVERIFY(result.error.contains(QStringLiteral("result_schema")));
  }

  void tokenUsageKeepsProviderCost()
  {
    const TokenUsage usage = tokenUsageFromJson(
        QJsonObject{{QStringLiteral("input_tokens"), 100},
                    {QStringLiteral("output_tokens"), 20},
                    {QStringLiteral("cost_usd"), 0.0125}});
    QCOMPARE(usage.total(), qint64(120));
    QCOMPARE(usage.costUsd, 0.0125);
  }

  void sharedRateLimitCooldownDecays()
  {
    QTemporaryDir dir;
    ConversationStore store(dir.path());
    AppSettings settings;
    SwarmManager manager(&store, &settings);
    QCOMPARE(manager.rateLimitDelayMs(), 0);
    manager.noteRateLimited(80);
    QVERIFY(manager.rateLimitDelayMs() > 0);
    QTest::qWait(120);
    QCOMPARE(manager.rateLimitDelayMs(), 0);
  }

  void workerTimeoutCancelsTurn()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConversationStore store(dir.path());
    AppSettings settings;
    settings.swarmEnabled = true;
    settings.swarmWorkerTimeoutSec = 1;
    writeRole(dir.path(), QStringLiteral("probe.md"), roleMarkdown(QStringLiteral("probe"), QStringLiteral("read_file")));
    Session &parent = store.create(QStringLiteral("Parent"), dir.path(), QStringLiteral("agent"));
    const QString parentId = parent.id;
    SwarmManager manager(&store, &settings);
    FakeRunner fake;
    fake.manager = &manager;
    fake.autoFinish = false;

    SpawnRequest request;
    request.role = QStringLiteral("probe");
    request.taskPrompt = QStringLiteral("slow work");
    const SpawnReply reply = manager.spawn(request, contextFor(store, parentId), fake.runner());
    QVERIFY(reply.ok());
    QTRY_COMPARE_WITH_TIMEOUT(manager.result(reply.agentId).finalState, AgentState::TimedOut, 4000);
    QCOMPARE(fake.cancelled.size(), 1);
  }
};

QTEST_MAIN(TestSwarm)
#include "test_swarm.moc"
