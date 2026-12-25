// Part 7: skills drafted from repeated workflows. Model boundary is faked
// (SkillModelFn / FakeSummaryServer); no network or real provider is used.
#include "agent/skilldraft.h"
#include "agent/skills.h"
#include "core/paths.h"
#include "ui/skilldialog.h"

#include "fake_summary_server.h"

#include <QtTest>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>

#include <stdexcept>

using namespace lazycoder;

namespace {

bool writeFile(const QString &path, const QString &content)
{
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly)) return false;
  file.write(content.toUtf8());
  return true;
}

QString readFile(const QString &path)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return {};
  return QString::fromUtf8(file.readAll());
}

QJsonObject oneField(const QString &key, const QString &value)
{
  QJsonObject object;
  object.insert(key, value);
  return object;
}

ToolCall doneCall(const QString &name, const QJsonObject &input = {})
{
  ToolCall call;
  call.id = name;
  call.name = name;
  call.input = input;
  call.output = QStringLiteral("ok");
  call.status = QStringLiteral("done");
  return call;
}

ToolCall failedCall(const QString &name, const QJsonObject &input = {})
{
  ToolCall call = doneCall(name, input);
  call.status = QStringLiteral("failed");
  call.output = QStringLiteral("boom");
  return call;
}

Message userMessage(const QString &text)
{
  Message m;
  m.role = QStringLiteral("user");
  m.content = text;
  m.createdAt = 1;
  return m;
}

Message assistantMessage(const QVector<ToolCall> &calls)
{
  Message m;
  m.role = QStringLiteral("assistant");
  m.content = QStringLiteral("Working on it.");
  m.createdAt = 2;
  m.toolCalls = calls;
  return m;
}

Session makeSession(const QString &id, const QString &root, const QString &prompt,
                    const QVector<ToolCall> &calls)
{
  Session s;
  s.id = id;
  s.title = prompt.left(24);
  s.workspace = root;
  s.createdAt = 1;
  s.updatedAt = 2;
  s.messages << userMessage(prompt) << assistantMessage(calls);
  return s;
}

Session multiStepSession(const QString &id, const QString &root)
{
  return makeSession(
      id, root, QStringLiteral("Update the widget and verify it"),
      {doneCall(QStringLiteral("read_file"),
                oneField(QStringLiteral("path"), QDir(root).filePath(QStringLiteral("src/widget.cpp")))),
       doneCall(QStringLiteral("edit_file"),
                oneField(QStringLiteral("path"), QDir(root).filePath(QStringLiteral("src/widget.cpp")))),
       doneCall(QStringLiteral("run_command"),
                oneField(QStringLiteral("command"), QStringLiteral("ctest --output-on-failure")))});
}

QString validSkillBody(const QString &name = QStringLiteral("safe-skill"),
                       const QString &description = QStringLiteral("Safely tests files"))
{
  QString body = QStringLiteral("---\nname: %1\ndescription: %2\n---\n\n# Safe\n\n"
                                "## Steps\n\n1. Run tests.\n\n## Checks\n\n- Tests pass.\n\n"
                                "## Parameters\n\n- `${workspace}`: Project root.\n");
  body.replace(QStringLiteral("%1"), name);
  body.replace(QStringLiteral("%2"), description);
  return body;
}

const QString kModelSkillBody = QStringLiteral(
    "```markdown\n"
    "---\n"
    "name: release-check\n"
    "description: Run release checks\n"
    "---\n\n"
    "# Release check\n\n"
    "## Steps\n\n"
    "1. Run tests.\n"
    "2. Build package.\n\n"
    "## Checks\n\n"
    "- Tests pass.\n\n"
    "## Parameters\n\n"
    "- `${workspace}`: Project root.\n"
    "```");

} // namespace

class TestSkillDraft : public QObject {
  Q_OBJECT

private slots:
  void cleanup() { qunsetenv("LAZYCODER_SKILL_DRAFT_TIMEOUT_MS"); }

  // ------------------------------------------------------------ workflows
  void normalizedCommandsCollapseToToolShape()
  {
    QCOMPARE(normalizedCommand(QStringLiteral("npm test && npm run lint")),
             QStringLiteral("npm test"));
    QCOMPARE(normalizedCommand(QStringLiteral("FOO=1 /usr/bin/python3 script.py")),
             QStringLiteral("python3 script.py"));
    QCOMPARE(normalizedCommand(QStringLiteral("/usr/bin/git status --short")),
             QStringLiteral("git status"));
    QCOMPARE(normalizedCommand(QStringLiteral("C:\\Tools\\python.exe run.py")),
             QStringLiteral("python.exe run.py"));
    QCOMPARE(normalizedCommand(QStringLiteral("   ")), QStringLiteral("command"));
  }

  void workflowsFromSessionExtractsCompletedStepsAndSanitizes()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    Session s = makeSession(
        QStringLiteral("s1"), ws.path(), QStringLiteral("Refactor feature"),
        {doneCall(QStringLiteral("read_file"),
                  oneField(QStringLiteral("path"), ws.filePath(QStringLiteral("src/a.cpp")))),
         doneCall(QStringLiteral("update_todo"), oneField(QStringLiteral("task"), QStringLiteral("x"))),
         doneCall(QStringLiteral("edit_file"),
                  oneField(QStringLiteral("path"), ws.filePath(QStringLiteral("src/a.cpp")))),
         failedCall(QStringLiteral("run_command"),
                    oneField(QStringLiteral("command"), QStringLiteral("rm -rf nope"))),
         doneCall(QStringLiteral("run_command"),
                  oneField(QStringLiteral("command"), QStringLiteral("cmake --build build"))),
         doneCall(QStringLiteral("grep"), oneField(QStringLiteral("pattern"), QStringLiteral("TODO")))});
    const QVector<Workflow> workflows = workflowsFromSession(s, ws.path());
    QCOMPARE(workflows.size(), 1);
    const Workflow &w = workflows.first();
    QCOMPARE(w.steps.size(), 4); // read, edit, run, grep; skipped todo + failed call
    QCOMPARE(w.steps.at(0).normalized, QStringLiteral("inspect"));
    QCOMPARE(w.steps.at(0).target, QStringLiteral("${workspace}/src/a.cpp"));
    QCOMPARE(w.steps.at(1).normalized, QStringLiteral("edit"));
    QCOMPARE(w.steps.at(2).normalized, QStringLiteral("run:cmake"));
    QVERIFY(w.steps.at(2).summary.contains(QStringLiteral("cmake --build build")));
    QCOMPARE(w.steps.at(3).normalized, QStringLiteral("search"));
    QVERIFY(!w.signature.contains(ws.path()));
    QCOMPARE(w.signature, QStringLiteral("inspect>edit>run:cmake>search"));
  }

  void workflowFromSessionPicksLongestAndStripsSkillInjection()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    Session s;
    s.id = QStringLiteral("two-turns");
    s.workspace = ws.path();
    Message first = userMessage(QStringLiteral("First turn"));
    Message second = userMessage(QStringLiteral("[Skill loaded: review\n---\nSecond turn fix"));
    s.messages << first
               << assistantMessage({doneCall(QStringLiteral("read_file"),
                                             oneField(QStringLiteral("path"), QStringLiteral("a"))) ,
                                    doneCall(QStringLiteral("edit_file"),
                                             oneField(QStringLiteral("path"), QStringLiteral("a")))})
               << second
               << assistantMessage({doneCall(QStringLiteral("read_file"),
                                             oneField(QStringLiteral("path"), QStringLiteral("b"))),
                                    doneCall(QStringLiteral("edit_file"),
                                             oneField(QStringLiteral("path"), QStringLiteral("b"))),
                                    doneCall(QStringLiteral("run_command"),
                                             oneField(QStringLiteral("command"), QStringLiteral("make test")))});
    const QVector<Workflow> workflows = workflowsFromSession(s, ws.path());
    QCOMPARE(workflows.size(), 2);
    const Workflow best = workflowFromSession(s, ws.path());
    QCOMPARE(best.steps.size(), 3);
    QCOMPARE(best.prompt, QStringLiteral("Second turn fix"));
    QCOMPARE(best.title, QStringLiteral("Second turn fix"));

    // A single-step turn is not a multi-step workflow.
    Session single = makeSession(QStringLiteral("one"), ws.path(), QStringLiteral("Only read"),
                                 {doneCall(QStringLiteral("read_file"),
                                           oneField(QStringLiteral("path"), QStringLiteral("a")))});
    QVERIFY(workflowsFromSession(single, ws.path()).isEmpty());
    QVERIFY(workflowFromSession(single, ws.path()).steps.isEmpty());
  }

  void workflowSimilarityUsesTokenLcs()
  {
    Workflow a;
    a.signature = QStringLiteral("inspect>edit>run:cmake");
    Workflow b;
    b.signature = QStringLiteral("inspect>edit>run:ctest");
    Workflow empty;
    QCOMPARE(workflowSimilarity(a, a), 1.0);
    QVERIFY(qAbs(workflowSimilarity(a, b) - (2.0 / 3.0)) < 1e-9);
    QCOMPARE(workflowSimilarity(a, empty), 0.0);
    QCOMPARE(workflowSimilarity(empty, empty), 0.0);
  }

  void detectRoutinesRequiresThreeSimilarSessions()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    auto sessionWith = [&ws](const QString &id, const QString &prompt, const QString &build,
                             const QString &test) {
      return makeSession(
          id, ws.path(), prompt,
          {doneCall(QStringLiteral("run_command"),
                    oneField(QStringLiteral("command"), QStringLiteral("cmake --build ") + build)),
           doneCall(QStringLiteral("run_command"),
                    oneField(QStringLiteral("command"), QStringLiteral("ctest ") + test))});
    };
    const Session s1 = sessionWith(QStringLiteral("a"), QStringLiteral("Build and test"),
                                   QStringLiteral("build"), QStringLiteral("--output-on-failure"));
    const Session s2 = sessionWith(QStringLiteral("b"), QStringLiteral("Run tests"),
                                   QStringLiteral("build-fast"), QStringLiteral("-R core"));
    const Session s3 = sessionWith(QStringLiteral("c"), QStringLiteral("Test again"),
                                   QStringLiteral("build"), QStringLiteral("-j4"));

    QVERIFY(detectRoutines({s1, s2}, ws.path(), 3, 0.7).isEmpty());

    const QVector<RoutineCandidate> found = detectRoutines({s1, s2, s3}, ws.path(), 3, 0.7);
    QCOMPARE(found.size(), 1);
    const RoutineCandidate &candidate = found.first();
    QCOMPARE(candidate.sessionIds.size(), 3);
    QCOMPARE(candidate.sessionIds, QStringList({QStringLiteral("a"), QStringLiteral("b"),
                                                QStringLiteral("c")}));
    QCOMPARE(candidate.stepCount, 2);
    QCOMPARE(candidate.tools, QStringList({QStringLiteral("run_command")}));
    QVERIFY(candidate.description.contains(QStringLiteral("3 sessions")));
    QCOMPARE(candidate.workflows.size(), 3);
    QCOMPARE(candidate.signature, QStringLiteral("run:cmake>run:ctest"));
    QVERIFY(!candidate.title.isEmpty());

    // A different workflow is a separate cluster below threshold.
    const Session other = sessionWith(QStringLiteral("d"), QStringLiteral("Node tests"),
                                      QStringLiteral("wrong"), QStringLiteral("wrong"));
    Q_UNUSED(other);
    Session npm = makeSession(
        QStringLiteral("d"), ws.path(), QStringLiteral("Node tests"),
        {doneCall(QStringLiteral("run_command"),
                  oneField(QStringLiteral("command"), QStringLiteral("npm test"))),
         doneCall(QStringLiteral("run_command"),
                  oneField(QStringLiteral("command"), QStringLiteral("npm run lint")))});
    const QVector<RoutineCandidate> mixed = detectRoutines({s1, s2, s3, npm}, ws.path(), 3, 0.7);
    QCOMPARE(mixed.size(), 1);
    QCOMPARE(mixed.first().sessionIds.size(), 3);

    // Two matching workflows in the same session count once as a session.
    Session twice = makeSession(
        QStringLiteral("multi"), ws.path(), QStringLiteral("Build twice"),
        {doneCall(QStringLiteral("run_command"),
                  oneField(QStringLiteral("command"), QStringLiteral("cmake --build x"))),
         doneCall(QStringLiteral("run_command"),
                  oneField(QStringLiteral("command"), QStringLiteral("ctest -x")))});
    twice.messages << userMessage(QStringLiteral("Again"))
                   << assistantMessage(
                          {doneCall(QStringLiteral("run_command"),
                                    oneField(QStringLiteral("command"), QStringLiteral("cmake --build y"))),
                           doneCall(QStringLiteral("run_command"),
                                    oneField(QStringLiteral("command"), QStringLiteral("ctest -y")))});
    const QVector<RoutineCandidate> single = detectRoutines({twice}, ws.path(), 1, 0.7);
    QCOMPARE(single.size(), 1);
    QCOMPARE(single.first().sessionIds.size(), 1);
    QCOMPARE(single.first().workflows.size(), 2);
  }

  void routineSimilarityThresholdIsRespected()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    auto base = [&ws](const QString &id) {
      return makeSession(
          id, ws.path(), QStringLiteral("Build and test"),
          {doneCall(QStringLiteral("run_command"),
                    oneField(QStringLiteral("command"), QStringLiteral("cmake --build b"))),
           doneCall(QStringLiteral("run_command"),
                    oneField(QStringLiteral("command"), QStringLiteral("ctest -x")))});
    };
    const Session s1 = base(QStringLiteral("a"));
    const Session s2 = base(QStringLiteral("b"));
    const Session s3 = base(QStringLiteral("c"));
    Session longer = base(QStringLiteral("d"));
    longer.messages.last().toolCalls.append(
        doneCall(QStringLiteral("edit_file"), oneField(QStringLiteral("path"), QStringLiteral("x"))));
    // LCS = 2 over max(2,3) = 0.667: below the default 0.7, above 0.6.
    QCOMPARE(detectRoutines({s1, s2, s3, longer}, ws.path(), 3, 0.7).size(), 1);
    QCOMPARE(detectRoutines({s1, s2, s3, longer}, ws.path(), 3, 0.7).first().sessionIds.size(), 3);
    const QVector<RoutineCandidate> relaxed =
        detectRoutines({s1, s2, s3, longer}, ws.path(), 3, 0.6);
    QCOMPARE(relaxed.size(), 1);
    QCOMPARE(relaxed.first().sessionIds.size(), 4);
  }

  void makeSkillRequestDetection()
  {
    QVERIFY(isMakeSkillRequest(QStringLiteral("make a skill from this chat")));
    QVERIFY(isMakeSkillRequest(QStringLiteral("Please create a reusable skill from this conversation")));
    QVERIFY(isMakeSkillRequest(QStringLiteral("save skill for this session")));
    QVERIFY(isMakeSkillRequest(QStringLiteral("Can you make a skill from this task?")));
    QVERIFY(!isMakeSkillRequest(QStringLiteral("what is a skill?")));
    QVERIFY(!isMakeSkillRequest(QStringLiteral("help me build the chat UI")));
    QVERIFY(!isMakeSkillRequest(QStringLiteral("make a summary from this chat")));
    QVERIFY(!isMakeSkillRequest(QString()));
  }

  // ------------------------------------------------------------- drafting
  void draftSkillFromWorkflowBuildsSkillCreatorFormat()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    Session s = makeSession(
        QStringLiteral("draft"), ws.path(), QStringLiteral("Run linters and fix issues"),
        {doneCall(QStringLiteral("read_file"),
                  oneField(QStringLiteral("path"), ws.filePath(QStringLiteral("src/a.cpp")))),
         doneCall(QStringLiteral("edit_file"),
                  oneField(QStringLiteral("path"), ws.filePath(QStringLiteral("src/a.cpp")))),
         doneCall(QStringLiteral("run_command"),
                  oneField(QStringLiteral("command"),
                           QStringLiteral("API_KEY=sk-proj-ABCDEFGHIJKLMNOPQRSTUVWX1234 npm test")))});
    const Workflow workflow = workflowFromSession(s, ws.path());
    QCOMPARE(workflow.steps.size(), 3);
    const SkillDraft draft = draftSkillFromWorkflow(workflow, ws.path());
    QCOMPARE(draft.name, skillSlug(workflow.title));
    QVERIFY(draft.name.startsWith(QStringLiteral("run-linters")));
    QVERIFY(draft.body.startsWith(QStringLiteral("---\nname: ")));
    QVERIFY(draft.body.contains(QStringLiteral("description:")));
    QVERIFY(draft.body.contains(QStringLiteral("## Steps")));
    QVERIFY(draft.body.contains(QStringLiteral("## Checks")));
    QVERIFY(draft.body.contains(QStringLiteral("## Parameters")));
    QVERIFY(draft.body.contains(QStringLiteral("1. ")));
    QVERIFY(!draft.body.contains(QStringLiteral("sk-proj-ABCDEFGHIJKLMNOPQRSTUVWX1234")));
    QVERIFY(!draft.body.contains(ws.path()));
    QVERIFY(draft.body.contains(QStringLiteral("${workspace}/src/a.cpp")));
    QVERIFY(draft.body.contains(QStringLiteral("${SECRET}")));
    QCOMPARE(draft.steps.size(), 3);
    QVERIFY(draft.checks.size() >= 3);
    QVERIFY(draft.checks.join(QLatin1Char('\n')).contains(QStringLiteral("git diff")));
    QVERIFY(draft.checks.join(QLatin1Char('\n')).contains(QStringLiteral("Verify the command output")));
    QVERIFY(draft.parameters.join(QLatin1Char('\n')).contains(QStringLiteral("`${workspace}`")));
    QVERIFY(draft.parameters.join(QLatin1Char('\n')).contains(QStringLiteral("`${SECRET}`")));
    QVERIFY(draft.sourceSignature == workflow.signature);
    const SkillLint lint = lintSkillBody(draft.body, ws.path());
    QVERIFY2(lint.ok(), qPrintable(lint.errors.join(QStringLiteral("; "))));
    QVERIFY(lint.warnings.isEmpty());

    const SkillDraft hinted =
        draftSkillFromWorkflow(workflow, ws.path(), {}, QStringLiteral("Deploy Check"));
    QCOMPARE(hinted.name, QStringLiteral("deploy-check"));
    QVERIFY(hinted.body.contains(QStringLiteral("name: deploy-check")));

    // Minimal/empty workflow still produces a valid, lint-clean draft.
    const SkillDraft empty = draftSkillFromWorkflow(Workflow(), {});
    QCOMPARE(empty.name, QStringLiteral("captured-workflow"));
    QVERIFY(lintSkillBody(empty.body).ok());
  }

  void skillSlugNormalizesNames()
  {
    QCOMPARE(skillSlug(QStringLiteral("  Hello, World!! ")), QStringLiteral("hello-world"));
    QCOMPARE(skillSlug(QStringLiteral("***")), QStringLiteral("skill"));
    QCOMPARE(skillSlug(QString(100, QLatin1Char('A'))).size(), 64);
    QCOMPARE(skillSlug(QStringLiteral("A--B")), QStringLiteral("a-b"));
  }

  void lintSkillBodyFlagsSecretsPathsAndBypass()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    const QString valid = validSkillBody();
    {
      const SkillLint lint = lintSkillBody(valid, ws.path());
      QVERIFY(lint.ok());
      QVERIFY(lint.errors.isEmpty());
      QVERIFY(lint.warnings.isEmpty());
    }
    QVERIFY(!lintSkillBody(QStringLiteral("# No frontmatter"), ws.path()).ok());
    QVERIFY(lintSkillBody(QStringLiteral("# No frontmatter"), ws.path())
                .errors.join(QLatin1Char(' '))
                .contains(QStringLiteral("frontmatter")));
    {
      const SkillLint badName = lintSkillBody(validSkillBody(QStringLiteral("Bad Name")), ws.path());
      QVERIFY(!badName.ok());
      QVERIFY(badName.errors.join(QLatin1Char(' ')).contains(QStringLiteral("lowercase")));
    }
    {
      const QString noDesc = QStringLiteral("---\nname: no-desc\n---\n## Steps\n1. X\n");
      const SkillLint lint = lintSkillBody(noDesc, ws.path());
      QVERIFY(!lint.ok());
      QVERIFY(lint.errors.join(QLatin1Char(' ')).contains(QStringLiteral("description")));
    }
    {
      const QString bare = QStringLiteral("---\nname: bare-skill\ndescription: Bare\n---\n# Bare\n");
      const SkillLint lint = lintSkillBody(bare, ws.path());
      QVERIFY(lint.ok());
      QCOMPARE(lint.warnings.size(), 3);
    }
    {
      const QString big = valid + QString(260 * 1024, QLatin1Char('x'));
      const SkillLint lint = lintSkillBody(big, ws.path());
      QVERIFY(!lint.ok());
      QVERIFY(lint.errors.join(QLatin1Char(' ')).contains(QStringLiteral("too large")));
    }
    QVERIFY(!lintSkillBody(QStringLiteral("  "), ws.path()).ok());

    const QStringList secrets{
        QStringLiteral("sk-ant-12345678901234567890"),
        QStringLiteral("sk-proj-123456789012345678901234"),
        QStringLiteral("ghp_123456789012345678901234"),
        QStringLiteral("xoxb-1234567890-abcdef"),
        QStringLiteral("AKIA1234567890ABCDEF"),
        QStringLiteral("AIza12345678901234567890123456789012345"),
        QStringLiteral("Bearer abcdefghijklmno"),
        QStringLiteral("api_key = abcdefgh12345"),
        QStringLiteral("password: hunter2hunter2"),
        QStringLiteral("-----BEGIN PRIVATE KEY-----\nabc\n-----END PRIVATE KEY-----")};
    for (const QString &secret : secrets) {
      const QString body = valid + QStringLiteral("\nUse `") + secret + QStringLiteral("`.\n");
      const SkillLint lint = lintSkillBody(body, ws.path());
      QVERIFY2(!lint.ok(), qPrintable(secret));
      QVERIFY2(lint.errors.join(QLatin1Char(' ')).contains(QStringLiteral("secret")),
               qPrintable(secret));
    }

    const QStringList paths{
        QStringLiteral("/home/alice/project/file.txt"),
        QStringLiteral("/tmp/work/scratch"),
        QStringLiteral("/Users/bob/Desktop/x"),
        QStringLiteral("C:\\Users\\alice\\file.txt"),
        QStringLiteral("/private/tmp/foo"),
        QStringLiteral("/var/folders/ab/cd")};
    for (const QString &path : paths) {
      const QString body = valid + QStringLiteral("\nUse `") + path + QStringLiteral("`.\n");
      const SkillLint lint = lintSkillBody(body, ws.path());
      QVERIFY2(!lint.ok(), qPrintable(path));
      QVERIFY2(lint.errors.join(QLatin1Char(' ')).contains(QStringLiteral("path")),
               qPrintable(path));
    }

    {
      const QString body = valid + QStringLiteral("\nRoot: ") + ws.path() + QLatin1Char('\n');
      const SkillLint lint = lintSkillBody(body, ws.path());
      QVERIFY(!lint.ok());
      QVERIFY(lint.errors.join(QLatin1Char(' ')).contains(QStringLiteral("project path")));
    }
    for (const QString &flag : {QStringLiteral("--dangerously-skip-permissions"),
                                QStringLiteral("bypassPermissions")}) {
      const QString body = valid + QStringLiteral("\nRun claude ") + flag + QLatin1Char('\n');
      const SkillLint lint = lintSkillBody(body, ws.path());
      QVERIFY2(!lint.ok(), qPrintable(flag));
      QVERIFY(lint.errors.join(QLatin1Char(' ')).contains(QStringLiteral("Permission bypass")));
    }
  }

  void sanitizeSkillBodyReplacesMachineSpecificValues()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    const QString raw =
        QStringLiteral("/home/alice/repo and ") + ws.path() + QStringLiteral("/x and /tmp/scratch ")
        + QStringLiteral("and sk-proj-123456789012345678901234 and api_key = abcdefgh12345 ")
        + QStringLiteral("and Bearer abcdefghijklmno and token: zyxwvuts987654");
    const QString clean = sanitizeSkillBody(raw, ws.path());
    QVERIFY(!clean.contains(QStringLiteral("/home/alice")));
    QVERIFY(!clean.contains(ws.path()));
    QVERIFY(!clean.contains(QStringLiteral("/tmp/scratch")));
    QVERIFY(!clean.contains(QStringLiteral("sk-proj-1234")));
    QVERIFY(!clean.contains(QStringLiteral("abcdefgh12345")));
    QVERIFY(!clean.contains(QStringLiteral("abcdefghijklmno")));
    QVERIFY(!clean.contains(QStringLiteral("zyxwvuts987654")));
    QVERIFY(clean.contains(QStringLiteral("${workspace}")));
    QVERIFY(clean.contains(QStringLiteral("${HOME}")));
    QVERIFY(clean.contains(QStringLiteral("${TMPDIR}")));
    QVERIFY(clean.contains(QStringLiteral("${SECRET}")));
    QVERIFY(clean.contains(QStringLiteral("Bearer ${SECRET}")));

    // Sanitizing an otherwise valid body with injected values makes it lint-clean.
    QString body = validSkillBody();
    body += QStringLiteral("\nMore: /home/alice/x sk-proj-123456789012345678901234\n");
    const QString fixed = sanitizeSkillBody(body, ws.path());
    const SkillLint lint = lintSkillBody(fixed, ws.path());
    QVERIFY2(lint.ok(), qPrintable(lint.errors.join(QStringLiteral("; "))));
  }

  void parseSkillDraftResponseFormats()
  {
    SkillDraft parsed;
    QString error;
    QVERIFY(parseSkillDraftResponse(kModelSkillBody, &parsed, &error));
    QVERIFY(parsed.fromModel);
    QCOMPARE(parsed.name, QStringLiteral("release-check"));
    QCOMPARE(parsed.description, QStringLiteral("Run release checks"));
    QCOMPARE(parsed.steps.size(), 2);
    QVERIFY(parsed.steps.join(QLatin1Char(' ')).contains(QStringLiteral("Run tests.")));
    QVERIFY(parsed.checks.join(QLatin1Char(' ')).contains(QStringLiteral("Tests pass.")));
    QVERIFY(parsed.parameters.join(QLatin1Char(' ')).contains(QStringLiteral("`${workspace}`")));

    const QString json = QStringLiteral(
        "{\"name\":\"json-skill\",\"description\":\"JSON described\",\"title\":\"JSON Skill\","
        "\"steps\":[\"Do one\"],\"checks\":[\"Verify one\"],"
        "\"parameters\":[\"`${workspace}`: root\"]}");
    SkillDraft fromJson;
    QVERIFY(parseSkillDraftResponse(json, &fromJson, &error));
    QVERIFY(fromJson.fromModel);
    QCOMPARE(fromJson.name, QStringLiteral("json-skill"));
    QVERIFY(fromJson.body.contains(QStringLiteral("## Steps")));
    QVERIFY(fromJson.body.contains(QStringLiteral("1. Do one")));
    QVERIFY(fromJson.body.contains(QStringLiteral("## Checks")));
    QVERIFY(fromJson.body.contains(QStringLiteral("name: json-skill")));

    const QString jsonWithBody = QStringLiteral(
        "{\"body\":\"---\\nname: body-skill\\ndescription: Body skill\\n---\\n\\n## Steps\\n\\n1. A\\n\"}");
    SkillDraft fromBody;
    QVERIFY(parseSkillDraftResponse(jsonWithBody, &fromBody, &error));
    QCOMPARE(fromBody.name, QStringLiteral("body-skill"));
    QVERIFY(fromBody.body.contains(QStringLiteral("1. A")));

    SkillDraft bad;
    QVERIFY(!parseSkillDraftResponse(QString(), &bad, &error));
    QVERIFY(!error.isEmpty());
    error.clear();
    QVERIFY(!parseSkillDraftResponse(QStringLiteral("just some prose"), &bad, &error));
    QVERIFY(error.contains(QStringLiteral("frontmatter")));
  }

  void modelDraftingAndFallbacks()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    const Workflow workflow = workflowFromSession(multiStepSession(QStringLiteral("m"), ws.path()),
                                                  ws.path());
    QVERIFY(workflow.steps.size() >= 2);

    QString capturedPrompt;
    SkillDraft modelDraft = draftSkillFromWorkflow(
        workflow, ws.path(),
        [&](const QString &prompt, QString *response, QString *) {
          capturedPrompt = prompt;
          *response = kModelSkillBody;
          return true;
        });
    QVERIFY(modelDraft.fromModel);
    QCOMPARE(modelDraft.name, QStringLiteral("release-check"));
    QCOMPARE(modelDraft.description, QStringLiteral("Run release checks"));
    QCOMPARE(modelDraft.steps.size(), 2);
    QVERIFY(modelDraft.modelError.isEmpty());
    QVERIFY(capturedPrompt.contains(QStringLiteral("Draft a reusable Agent Skill (SKILL.md)")));
    QVERIFY(capturedPrompt.contains(QStringLiteral("Workflow title:")));
    QVERIFY(capturedPrompt.contains(QStringLiteral("Steps:")));
    QVERIFY(capturedPrompt.contains(QStringLiteral("[tool: read_file]")));
    QVERIFY(capturedPrompt.contains(ws.path()));

    // Garbage model output falls back to the deterministic draft.
    SkillDraft garbage = draftSkillFromWorkflow(
        workflow, ws.path(),
        [](const QString &, QString *response, QString *) {
          *response = QStringLiteral("Here is a nice skill idea.");
          return true;
        });
    QVERIFY(!garbage.fromModel);
    QVERIFY(garbage.modelError.contains(QStringLiteral("frontmatter")));
    QVERIFY(garbage.body.contains(QStringLiteral("## Steps")));
    QVERIFY(lintSkillBody(garbage.body, ws.path()).ok());

    // A model draft carrying a secret is sanitized before it can be saved.
    SkillDraft redacted = draftSkillFromWorkflow(
        workflow, ws.path(),
        [](const QString &, QString *response, QString *) {
          *response = QStringLiteral(
              "---\nname: redacted-skill\ndescription: Redacts things\n---\n\n## Steps\n\n"
              "1. Use api_key = abcdefgh12345\n\n## Checks\n\n- None.\n\n## Parameters\n\n"
              "- `${workspace}`: root.\n");
          return true;
        });
    QVERIFY(!redacted.body.contains(QStringLiteral("abcdefgh12345")));
    QVERIFY(redacted.body.contains(QStringLiteral("${SECRET}")));
    QVERIFY(lintSkillBody(redacted.body, ws.path()).ok());

    // A model draft asking for a permission bypass is rejected for the safe draft.
    SkillDraft bypass = draftSkillFromWorkflow(
        workflow, ws.path(),
        [](const QString &, QString *response, QString *) {
          *response = QStringLiteral(
              "---\nname: bypass-skill\ndescription: Bypasses prompts\n---\n\n## Steps\n\n"
              "1. Run claude --dangerously-skip-permissions\n\n## Checks\n\n- None.\n\n"
              "## Parameters\n\n- `${workspace}`: root.\n");
          return true;
        });
    QVERIFY(!bypass.fromModel);
    QVERIFY(bypass.modelError.contains(QStringLiteral("safety")));
    QVERIFY(!bypass.body.contains(QStringLiteral("dangerously-skip-permissions")));
    QVERIFY(lintSkillBody(bypass.body, ws.path()).ok());

    // Model failure reports the error and still returns a usable draft.
    SkillDraft failed = draftSkillFromWorkflow(
        workflow, ws.path(),
        [](const QString &, QString *, QString *error) {
          *error = QStringLiteral("quota exceeded");
          return false;
        });
    QVERIFY(!failed.fromModel);
    QCOMPARE(failed.modelError, QStringLiteral("quota exceeded"));
    QVERIFY(lintSkillBody(failed.body, ws.path()).ok());

    // Throwing model callbacks do not escape.
    SkillDraft thrown = draftSkillFromWorkflow(
        workflow, ws.path(),
        [](const QString &, QString *, QString *) -> bool {
          throw std::runtime_error("boom");
        });
    QVERIFY(!thrown.fromModel);
    QVERIFY(thrown.modelError.contains(QStringLiteral("threw")));

    // Empty response is an error, not a crash.
    SkillDraft empty = draftSkillFromWorkflow(
        workflow, ws.path(),
        [](const QString &, QString *response, QString *) {
          response->clear();
          return true;
        });
    QVERIFY(!empty.fromModel);
    QVERIFY(!empty.modelError.isEmpty());

    // JSON shaper response is accepted too.
    SkillDraft jsonDraft = draftSkillFromWorkflow(
        workflow, ws.path(),
        [](const QString &, QString *response, QString *) {
          *response = QStringLiteral(
              "{\"name\":\"json-model-skill\",\"description\":\"From JSON\","
              "\"steps\":[\"Do a\"],\"checks\":[\"Verify a\"],"
              "\"parameters\":[\"`${workspace}`: root\"]}");
          return true;
        });
    QVERIFY(jsonDraft.fromModel);
    QCOMPARE(jsonDraft.name, QStringLiteral("json-model-skill"));
    QVERIFY(jsonDraft.body.contains(QStringLiteral("1. Do a")));
  }

  void routineDraftKeepsProvenanceAndFallsBack()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    const Workflow workflow = workflowFromSession(multiStepSession(QStringLiteral("r"), ws.path()),
                                                  ws.path());
    RoutineCandidate candidate;
    candidate.signature = workflow.signature;
    candidate.title = workflow.title;
    candidate.sessionIds = QStringList({QStringLiteral("a"), QStringLiteral("b"),
                                        QStringLiteral("c")});
    candidate.workflows = {workflow, workflow};
    candidate.stepCount = workflow.steps.size();
    candidate.tools = QStringList({QStringLiteral("read_file"), QStringLiteral("edit_file")});

    const SkillDraft deterministic = draftSkillFromRoutine(candidate, ws.path());
    QVERIFY(!deterministic.fromModel);
    QCOMPARE(deterministic.sessionIds, candidate.sessionIds);
    QCOMPARE(deterministic.sourceSignature, candidate.signature);
    QVERIFY(deterministic.description.contains(QStringLiteral("seen in 3 sessions")));
    QVERIFY(lintSkillBody(deterministic.body, ws.path()).ok());

    const SkillDraft modeled = draftSkillFromRoutine(
        candidate, ws.path(),
        [](const QString &, QString *response, QString *) {
          *response = kModelSkillBody;
          return true;
        });
    QVERIFY(modeled.fromModel);
    QCOMPARE(modeled.sessionIds, candidate.sessionIds);
    QCOMPARE(modeled.sourceSignature, candidate.signature);
    QVERIFY(modeled.description.contains(QStringLiteral("seen in 3 sessions")));
    QVERIFY(modeled.body.contains(QStringLiteral("seen in 3 sessions")));
    QVERIFY(lintSkillBody(modeled.body, ws.path()).ok());
  }

  // --------------------------------------------------------- async client
  void asyncDraftClientUsesFakeServerAndFallsBack()
  {
    QTemporaryDir userData;
    QTemporaryDir ws;
    QVERIFY(userData.isValid() && ws.isValid());
    qputenv("LAZYCODER_USER_DATA", userData.path().toUtf8());

    FakeSummaryServer server;
    QVERIFY(server.start());
    const Workflow workflow = workflowFromSession(multiStepSession(QStringLiteral("async"), ws.path()),
                                                  ws.path());
    SkillModelEndpoint endpoint;
    endpoint.baseUrl = server.baseUrl();
    endpoint.model = QStringLiteral("draft-model");
    endpoint.apiKey = QStringLiteral("fake-key");

    SkillDraftClient client;
    bool done = false;
    SkillDraft got;

    server.setHandler([&](const QByteArray &) {
      return FakeSummaryServer::summaryReply(kModelSkillBody);
    });
    client.request(endpoint, workflow, ws.path(), QStringLiteral("hint"),
                   [&](const SkillDraft &draft) {
                     done = true;
                     got = draft;
                   });
    QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
    QVERIFY(got.fromModel);
    QCOMPARE(got.name, QStringLiteral("release-check"));
    QCOMPARE(got.sourceSignature, workflow.signature);
    QVERIFY(server.models().contains(QStringLiteral("draft-model")));
    bool promptSeen = false;
    for (const QString &prompt : server.prompts()) {
      if (prompt.contains(QStringLiteral("Draft a reusable Agent Skill"))) promptSeen = true;
    }
    QVERIFY(promptSeen);

    // Invalid model output -> deterministic fallback with an error.
    done = false;
    got = SkillDraft();
    server.setHandler([&](const QByteArray &) {
      return FakeSummaryServer::summaryReply(QStringLiteral("not a skill"));
    });
    client.request(endpoint, workflow, ws.path(), QString(), [&](const SkillDraft &draft) {
      done = true;
      got = draft;
    });
    QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
    QVERIFY(!got.fromModel);
    QVERIFY(!got.modelError.isEmpty());
    QVERIFY(got.body.contains(QStringLiteral("## Steps")));

    // HTTP failure -> fallback, not an empty draft.
    done = false;
    got = SkillDraft();
    server.setHandler([&](const QByteArray &) {
      FakeSummaryServer::Reply reply;
      reply.status = 400;
      return reply;
    });
    client.request(endpoint, workflow, ws.path(), QString(), [&](const SkillDraft &draft) {
      done = true;
      got = draft;
    });
    QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
    QVERIFY(!got.fromModel);
    QVERIFY(!got.modelError.isEmpty());

    // Timeout -> fallback without hanging the UI.
    done = false;
    got = SkillDraft();
    qputenv("LAZYCODER_SKILL_DRAFT_TIMEOUT_MS", QByteArray::number(150));
    server.setHandler([&](const QByteArray &) {
      FakeSummaryServer::Reply reply;
      reply.silent = true;
      return reply;
    });
    client.request(endpoint, workflow, ws.path(), QString(), [&](const SkillDraft &draft) {
      done = true;
      got = draft;
    });
    QTRY_VERIFY_WITH_TIMEOUT(done, 3000);
    QVERIFY(!got.fromModel);
    QVERIFY(!got.modelError.isEmpty());
    qunsetenv("LAZYCODER_SKILL_DRAFT_TIMEOUT_MS");

    // No endpoint configured -> immediate deterministic fallback.
    SkillDraftClient offline;
    bool immediate = false;
    SkillDraft offlineDraft;
    offline.request(SkillModelEndpoint(), workflow, ws.path(), QString(),
                    [&](const SkillDraft &draft) {
                      immediate = true;
                      offlineDraft = draft;
                    });
    QVERIFY(immediate);
    QVERIFY(!offlineDraft.fromModel);
    QVERIFY(offlineDraft.modelError.contains(QStringLiteral("No model endpoint")));
    QVERIFY(lintSkillBody(offlineDraft.body, ws.path()).ok());
    qunsetenv("LAZYCODER_USER_DATA");
  }

  // ---------------------------------------------------- install / versions
  void installRequiresApprovalAndTracksVersions()
  {
    QTemporaryDir userData;
    QTemporaryDir ws;
    QVERIFY(userData.isValid() && ws.isValid());
    qputenv("LAZYCODER_USER_DATA", userData.path().toUtf8());

    const QString v1 = validSkillBody(QStringLiteral("release-skill"),
                                      QStringLiteral("First release workflow"));
    QString v2 = validSkillBody(QStringLiteral("release-skill"),
                                QStringLiteral("Second release workflow"));
    v2.replace(QStringLiteral("1. Run tests."),
               QStringLiteral("1. Run tests.\n2. Build package."));
    QString v3 = validSkillBody(QStringLiteral("release-skill"),
                                QStringLiteral("Third release workflow"));
    v3.replace(QStringLiteral("1. Run tests."),
               QStringLiteral("1. Run tests.\n2. Build package.\n3. Publish."));

    // Without explicit approval nothing is written.
    SkillInstallResult denied = installSkillDraft(v1, QStringLiteral("global"), ws.path(), {},
                                                 /*approved=*/false);
    QVERIFY(!denied.ok);
    QVERIFY(denied.error.contains(QStringLiteral("approval")));
    QVERIFY(!QFileInfo::exists(
        QDir(userData.path()).filePath(QStringLiteral("skills/release-skill/SKILL.md"))));

    SkillInstallResult g1 = installSkillDraft(v1, QStringLiteral("global"), ws.path(), {},
                                             /*approved=*/true, QStringLiteral("First"));
    QVERIFY2(g1.ok, qPrintable(g1.error));
    QCOMPARE(g1.name, QStringLiteral("release-skill"));
    QCOMPARE(g1.scope, QStringLiteral("global"));
    QCOMPARE(g1.version, 1);
    QVERIFY(QFileInfo::exists(g1.path));
    QCOMPARE(readFile(g1.path), v1);
    QVERIFY(!g1.opencodePath.isEmpty());
    QVERIFY(QFileInfo::exists(QDir(g1.opencodePath).filePath(
        QStringLiteral("release-skill/SKILL.md"))));
    {
      const QVector<SkillVersion> versions =
          skillVersions(QStringLiteral("release-skill"), QStringLiteral("global"), ws.path());
      QCOMPARE(versions.size(), 1);
      QVERIFY(versions.at(0).active);
      QCOMPARE(versions.at(0).body, v1);
      QCOMPARE(versions.at(0).note, QStringLiteral("First"));
    }

    // Project and global histories are separate even with the same name.
    SkillInstallResult p1 = installSkillDraft(v1, QStringLiteral("project"), ws.path(), {},
                                             true, QStringLiteral("Project"));
    QVERIFY2(p1.ok, qPrintable(p1.error));
    QVERIFY(p1.path.startsWith(ws.filePath(QStringLiteral(".lazycoder/skills"))));
    QCOMPARE(skillVersions(QStringLiteral("release-skill"), QStringLiteral("project"), ws.path())
                 .size(), 1);
    QCOMPARE(skillVersions(QStringLiteral("release-skill"), QStringLiteral("global"), ws.path())
                 .size(), 1);

    SkillInstallResult g2 = installSkillDraft(v2, QStringLiteral("global"), ws.path(), {}, true,
                                             QStringLiteral("Second"));
    QVERIFY2(g2.ok, qPrintable(g2.error));
    QCOMPARE(g2.version, 2);
    QCOMPARE(readFile(g2.path), v2);
    {
      const QVector<SkillVersion> versions =
          skillVersions(QStringLiteral("release-skill"), QStringLiteral("global"), ws.path());
      QCOMPARE(versions.size(), 2);
      QCOMPARE(versions.at(0).body, v1);
      QVERIFY(!versions.at(0).active);
      QCOMPARE(versions.at(1).body, v2);
      QVERIFY(versions.at(1).active);
      QCOMPARE(versions.at(1).note, QStringLiteral("Second"));
    }

    QString error;
    QVERIFY(undoSkillVersion(QStringLiteral("release-skill"), QStringLiteral("global"), ws.path(),
                             {}, &error));
    QCOMPARE(readFile(g1.path), v1);
    QCOMPARE(readFile(QDir(g1.opencodePath).filePath(QStringLiteral("release-skill/SKILL.md"))),
             v1);
    {
      const QVector<SkillVersion> versions =
          skillVersions(QStringLiteral("release-skill"), QStringLiteral("global"), ws.path());
      QCOMPARE(versions.size(), 2);
      QVERIFY(versions.at(0).active);
      QVERIFY(!versions.at(1).active);
    }
    // Project version was untouched by the global undo.
    QCOMPARE(readFile(p1.path), v1);
    QCOMPARE(skillVersions(QStringLiteral("release-skill"), QStringLiteral("project"), ws.path())
                 .at(0).active, true);

    error.clear();
    QVERIFY(!undoSkillVersion(QStringLiteral("release-skill"), QStringLiteral("global"),
                              ws.path(), {}, &error));
    QVERIFY(error.contains(QStringLiteral("No previous")));

    SkillInstallResult g3 = installSkillDraft(v3, QStringLiteral("global"), ws.path(), {}, true,
                                             QStringLiteral("Third"));
    QVERIFY2(g3.ok, qPrintable(g3.error));
    QCOMPARE(g3.version, 3);
    QCOMPARE(readFile(g3.path), v3);
    {
      const QVector<SkillVersion> versions =
          skillVersions(QStringLiteral("release-skill"), QStringLiteral("global"), ws.path());
      QCOMPARE(versions.size(), 3);
      QVERIFY(versions.at(2).active);
      QCOMPARE(versions.at(2).body, v3);
    }

    // A body carrying a secret or one-off path is rejected before writing.
    {
      QString leaky = validSkillBody(QStringLiteral("leaky-skill"));
      leaky += QStringLiteral("\napi_key = abcdefgh12345\n");
      const SkillInstallResult bad = installSkillDraft(leaky, QStringLiteral("global"),
                                                       ws.path(), {}, true);
      QVERIFY(!bad.ok);
      QVERIFY(bad.error.contains(QStringLiteral("secret")));
      QVERIFY(!QFileInfo::exists(QDir(userData.path()).filePath(
          QStringLiteral("skills/leaky-skill/SKILL.md"))));
    }
    {
      const SkillInstallResult badScope = installSkillDraft(v1, QStringLiteral("elsewhere"),
                                                           ws.path(), {}, true);
      QVERIFY(!badScope.ok);
      QVERIFY(badScope.error.contains(QStringLiteral("Unknown skill scope")));
    }
    {
      const SkillInstallResult noWs = installSkillDraft(v1, QStringLiteral("project"), {},
                                                       {}, true);
      QVERIFY(!noWs.ok);
      QVERIFY(noWs.error.contains(QStringLiteral("Open a project")));
    }

    // A disabled skill is installed but excluded from the OpenCode overlay.
    {
      const QString disabledBody = validSkillBody(QStringLiteral("disabled-skill"),
                                                   QStringLiteral("Disabled skill"));
      const SkillInstallResult disabled = installSkillDraft(
          disabledBody, QStringLiteral("project"), ws.path(),
          {QStringLiteral("disabled-skill")}, true);
      QVERIFY2(disabled.ok, qPrintable(disabled.error));
      QVERIFY(QFileInfo::exists(disabled.path));
      const QString overlay = QDir(userData.path()).filePath(QStringLiteral("opencode-skills"));
      QVERIFY(!QFileInfo::exists(QDir(overlay).filePath(QStringLiteral("disabled-skill"))));
    }

    // Pre-existing hand-written SKILL.md seeds version 1 in the history.
    {
      const QString folder = ws.filePath(QStringLiteral(".lazycoder/skills/seeded-skill"));
      const QString oldBody = validSkillBody(QStringLiteral("seeded-skill"),
                                             QStringLiteral("Existing hand-written skill"));
      QVERIFY(writeFile(folder + QStringLiteral("/SKILL.md"), oldBody));
      const QString newBody = validSkillBody(QStringLiteral("seeded-skill"),
                                             QStringLiteral("Updated by draft"));
      const SkillInstallResult seeded = installSkillDraft(
          newBody, QStringLiteral("project"), ws.path(), {}, true, QStringLiteral("Update"));
      QVERIFY2(seeded.ok, qPrintable(seeded.error));
      QCOMPARE(seeded.version, 2);
      const QVector<SkillVersion> versions =
          skillVersions(QStringLiteral("seeded-skill"), QStringLiteral("project"), ws.path());
      QCOMPARE(versions.size(), 2);
      QCOMPARE(versions.at(0).body, oldBody);
      QCOMPARE(versions.at(0).note, QStringLiteral("Existing version"));
      QVERIFY(!versions.at(0).active);
      QCOMPARE(versions.at(1).body, newBody);
      QVERIFY(versions.at(1).active);
    }
    qunsetenv("LAZYCODER_USER_DATA");
  }

  void retireAndRestoreSkillMarksOverlay()
  {
    QTemporaryDir userData;
    QTemporaryDir ws;
    QVERIFY(userData.isValid() && ws.isValid());
    qputenv("LAZYCODER_USER_DATA", userData.path().toUtf8());
    const QString v1 = validSkillBody(QStringLiteral("retire-demo"),
                                      QStringLiteral("Retirable skill"));
    const SkillInstallResult installed = installSkillDraft(v1, QStringLiteral("global"),
                                                           ws.path(), {}, true);
    QVERIFY2(installed.ok, qPrintable(installed.error));

    auto findSkill = [&ws](bool includeDisabled) -> Skill {
      for (const Skill &skill : discoverSkills(ws.path(), {}, includeDisabled)) {
        if (skill.name == QStringLiteral("retire-demo")) return skill;
      }
      return {};
    };
    QVERIFY(!findSkill(false).name.isEmpty());
    QVERIFY(!findSkill(false).retired);

    QString error;
    QVERIFY(retireSkill(QStringLiteral("retire-demo"), QStringLiteral("global"), ws.path(), true,
                        {}, &error));
    QVERIFY(QFileInfo::exists(QDir(installed.folder).filePath(QStringLiteral(".retired"))));
    QVERIFY(findSkill(false).name.isEmpty());
    const Skill retired = findSkill(true);
    QVERIFY(!retired.name.isEmpty());
    QVERIFY(retired.retired);
    QVERIFY(!retired.enabled);
    const QString overlay = QDir(userData.path()).filePath(QStringLiteral("opencode-skills"));
    QVERIFY(!QFileInfo::exists(QDir(overlay).filePath(QStringLiteral("retire-demo"))));

    // Restoring removes the marker and puts the link back.
    QVERIFY(retireSkill(QStringLiteral("retire-demo"), QStringLiteral("global"), ws.path(), false,
                        {}, &error));
    QVERIFY(!QFileInfo::exists(QDir(installed.folder).filePath(QStringLiteral(".retired"))));
    QVERIFY(!findSkill(false).retired);
    QVERIFY(findSkill(false).enabled);
    const QString synced = syncOpencodeSkillsDir(discoverSkills(ws.path()));
    QVERIFY(!synced.isEmpty());
    QVERIFY(QFileInfo::exists(QDir(synced).filePath(QStringLiteral("retire-demo/SKILL.md"))));

    // A new approved version restores a retired skill.
    QVERIFY(retireSkill(QStringLiteral("retire-demo"), QStringLiteral("global"), ws.path(), true));
    const QString v2 = validSkillBody(QStringLiteral("retire-demo"),
                                      QStringLiteral("Updated retired skill"));
    const SkillInstallResult reinstalled = installSkillDraft(v2, QStringLiteral("global"),
                                                             ws.path(), {}, true);
    QVERIFY2(reinstalled.ok, qPrintable(reinstalled.error));
    QVERIFY(!QFileInfo::exists(QDir(installed.folder).filePath(QStringLiteral(".retired"))));
    QVERIFY(!findSkill(false).retired);
    QCOMPARE(readFile(installed.path), v2);

    error.clear();
    QVERIFY(!retireSkill(QStringLiteral("missing-skill"), QStringLiteral("global"), ws.path(),
                         true, {}, &error));
    QVERIFY(error.contains(QStringLiteral("not found")));
    error.clear();
    QVERIFY(!retireSkill(QStringLiteral("retire-demo"), QStringLiteral("elsewhere"), ws.path(),
                         true, {}, &error));
    QVERIFY(error.contains(QStringLiteral("Unknown skill scope")));

    // Project skills retire/restore with the same marker mechanism.
    const SkillInstallResult project = installSkillDraft(v1, QStringLiteral("project"),
                                                         ws.path(), {}, true);
    QVERIFY2(project.ok, qPrintable(project.error));
    QVERIFY(retireSkill(QStringLiteral("retire-demo"), QStringLiteral("project"), ws.path(), true));
    QVERIFY(QFileInfo::exists(QDir(project.folder).filePath(QStringLiteral(".retired"))));
    QVERIFY(retireSkill(QStringLiteral("retire-demo"), QStringLiteral("project"), ws.path(), false));
    QVERIFY(!QFileInfo::exists(QDir(project.folder).filePath(QStringLiteral(".retired"))));
    qunsetenv("LAZYCODER_USER_DATA");
  }

  // -------------------------------------------------------- usage / offers
  void usageTracksFailuresAndOffers()
  {
    QTemporaryDir userData;
    QTemporaryDir ws1;
    QTemporaryDir ws2;
    QVERIFY(userData.isValid() && ws1.isValid() && ws2.isValid());
    qputenv("LAZYCODER_USER_DATA", userData.path().toUtf8());

    {
      const SkillUsage empty = skillUsage(QStringLiteral("lint-check"), ws1.path());
      QCOMPARE(empty.uses, 0);
      QCOMPARE(empty.failures, 0);
      QVERIFY(!skillNeedsAttention(empty));
      QVERIFY(skillAttentionOffer(empty).isEmpty());
    }
    recordSkillUse(QStringLiteral("lint-check"), ws1.path());
    recordSkillUse(QStringLiteral("lint-check"), ws1.path());
    recordSkillFailure(QStringLiteral("lint-check"), ws1.path());
    {
      const SkillUsage usage = skillUsage(QStringLiteral("lint-check"), ws1.path());
      QCOMPARE(usage.uses, 2);
      QCOMPARE(usage.failures, 1);
      QVERIFY(usage.lastUsedAt > 0);
      QVERIFY(usage.lastFailedAt > 0);
      QVERIFY(!skillNeedsAttention(usage));
    }
    {
      const SkillUsage other = skillUsage(QStringLiteral("lint-check"), ws2.path());
      QCOMPARE(other.uses, 0);
      QCOMPARE(other.failures, 0);
    }
    recordSkillUse(QStringLiteral("lint-check"), {});
    {
      const SkillUsage global = skillUsage(QStringLiteral("lint-check"), {});
      QCOMPARE(global.uses, 1);
      QCOMPARE(global.failures, 0);
      const SkillUsage fallback = skillUsage(QStringLiteral("lint-check"), ws2.path());
      QCOMPARE(fallback.uses, 1); // workspace without its own entry uses global
    }
    recordSkillFailure(QStringLiteral("lint-check"), ws1.path());
    recordSkillFailure(QStringLiteral("lint-check"), ws1.path());
    {
      const SkillUsage usage = skillUsage(QStringLiteral("lint-check"), ws1.path());
      QCOMPARE(usage.uses, 2);
      QCOMPARE(usage.failures, 3);
      QVERIFY(skillNeedsAttention(usage));
      const QString offer = skillAttentionOffer(usage);
      QVERIFY(offer.contains(QStringLiteral("lint-check")));
      QVERIFY(offer.contains(QStringLiteral("failed 3 of 3 uses")));
      QVERIFY(offer.contains(QStringLiteral("retire")));
    }

    SkillUsage u;
    u.uses = 1;
    u.failures = 1;
    QVERIFY(!skillNeedsAttention(u));
    u.failures = 2;
    QVERIFY(skillNeedsAttention(u));
    QVERIFY(skillAttentionOffer(u).contains(QStringLiteral("failed 2 of 2 uses")));
    SkillUsage v;
    v.uses = 4;
    v.failures = 2;
    QVERIFY(skillNeedsAttention(v));
    v.uses = 100; // repeated failures still warrant an update/retire offer
    QVERIFY(skillNeedsAttention(v));
    SkillUsage w;
    w.uses = 3;
    w.failures = 1;
    QVERIFY(!skillNeedsAttention(w));
    w.uses = 2;
    QVERIFY(!skillNeedsAttention(w));
    w.uses = 1;
    QVERIFY(!skillNeedsAttention(w));
    w.failures = 2;
    QVERIFY(skillNeedsAttention(w));

    QVERIFY(!routineHandled(QStringLiteral("sig-a")));
    markRoutineHandled(QStringLiteral("sig-a"));
    QVERIFY(routineHandled(QStringLiteral("sig-a")));
    QVERIFY(!routineHandled(QStringLiteral("sig-b")));
    markRoutineHandled(QStringLiteral("sig-a"));
    QVERIFY(routineHandled(QStringLiteral("sig-a")));
    markRoutineHandled(QString());
    QVERIFY(!routineHandled(QString()));
    QVERIFY(QFileInfo::exists(QDir(userData.path()).filePath(QStringLiteral("skill-usage.json"))));
    QVERIFY(QFileInfo::exists(QDir(userData.path()).filePath(QStringLiteral("skill-offers.json"))));
    qunsetenv("LAZYCODER_USER_DATA");
  }

  // ------------------------------------------------------------ dialog UI
  void dialogShowsDiffLintAndSavesOnlyOnClick()
  {
    QTemporaryDir userData;
    QTemporaryDir ws;
    QVERIFY(userData.isValid() && ws.isValid());
    qputenv("LAZYCODER_USER_DATA", userData.path().toUtf8());

    SkillDraft draft;
    draft.name = QStringLiteral("dialog-skill");
    draft.title = QStringLiteral("Dialog Skill");
    draft.description = QStringLiteral("Dialogs safe skills");
    draft.body = QStringLiteral(
        "---\nname: dialog-skill\ndescription: Dialogs safe skills\n---\n\n# Dialog Skill\n\n"
        "## Steps\n\n1. NEW_LINE run.\n\n## Checks\n\n- Pass.\n\n## Parameters\n\n"
        "- `${workspace}`: root.\n");
    const QString original = QStringLiteral(
        "---\nname: dialog-skill\ndescription: Older\n---\n\n# Older\nOLD_LINE\n");

    SkillDraftDialog dialog;
    dialog.setDraft(draft, original, ws.path(), {}, QStringLiteral("Save as skill"),
                    QStringLiteral("Drafted"));
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QCoreApplication::processEvents();

    auto *diff = dialog.findChild<QPlainTextEdit *>(QStringLiteral("skillDiffView"));
    auto *editor = dialog.findChild<QPlainTextEdit *>(QStringLiteral("skillDraftEditor"));
    auto *lint = dialog.findChild<QLabel *>(QStringLiteral("skillLintLabel"));
    auto *autoFix = dialog.findChild<QPushButton *>(QStringLiteral("skillAutoFixButton"));
    auto *cancel = dialog.findChild<QPushButton *>(QStringLiteral("skillCancelButton"));
    auto *saveProject = dialog.findChild<QPushButton *>(QStringLiteral("skillSaveProjectButton"));
    auto *saveGlobal = dialog.findChild<QPushButton *>(QStringLiteral("skillSaveGlobalButton"));
    QVERIFY(diff && editor && lint && autoFix && cancel && saveProject && saveGlobal);
    QCOMPARE(editor->toPlainText(), draft.body);
    QVERIFY2(diff->toPlainText().contains(QStringLiteral("@@ draft vs current")),
             qPrintable(diff->toPlainText()));
    QVERIFY(diff->toPlainText().contains(QStringLiteral("OLD_LINE")));
    QVERIFY(diff->toPlainText().contains(QStringLiteral("NEW_LINE")));
    QVERIFY(lint->text().contains(QStringLiteral("Ready to save.")));
    QVERIFY(saveGlobal->isEnabled());
    QVERIFY(saveProject->isEnabled());
    QVERIFY(dialog.installResult().path.isEmpty());
    // Opening the dialog with a draft must not install anything.
    QVERIFY(discoverSkills(ws.path(), {}, true).isEmpty());
    QVERIFY(discoverSkills(QString(), {}, true).isEmpty());

    // Invalid edits block saving and explain why.
    editor->setPlainText(QStringLiteral("no frontmatter here"));
    QCoreApplication::processEvents();
    QVERIFY(lint->text().contains(QStringLiteral("Fix before saving")));
    QVERIFY(!saveGlobal->isEnabled());
    QVERIFY(!saveProject->isEnabled());

    // Auto-fix strips secrets and one-off paths, re-enabling save.
    editor->setPlainText(QStringLiteral(
        "---\nname: dialog-skill\ndescription: Dialogs safe skills\n---\n"
        "secret: sk-proj-123456789012345678901234\npath: /home/alice/x\n\n"
        "## Steps\n\n1. X\n\n## Checks\n\n- Pass.\n\n## Parameters\n\n"
        "- `${workspace}`: root.\n"));
    QCoreApplication::processEvents();
    QVERIFY(!saveGlobal->isEnabled());
    QVERIFY(!saveProject->isEnabled());
    QVERIFY(lint->text().contains(QStringLiteral("secret")));
    QVERIFY(lint->text().contains(QStringLiteral("path")));
    autoFix->click();
    QCoreApplication::processEvents();
    QVERIFY(!dialog.currentBody().contains(QStringLiteral("sk-proj-1234")));
    QVERIFY(!dialog.currentBody().contains(QStringLiteral("/home/alice")));
    QVERIFY(dialog.currentBody().contains(QStringLiteral("${SECRET}")));
    QVERIFY(dialog.currentBody().contains(QStringLiteral("${HOME}")));
    QVERIFY(lint->text().startsWith(QStringLiteral("Ready to save")));
    QVERIFY(saveGlobal->isEnabled());
    QVERIFY(saveProject->isEnabled());

    // Only the explicit Save button writes and registers the skill.
    QSignalSpy installedSpy(&dialog, &SkillDraftDialog::installed);
    const QString bodyBeforeSave = dialog.currentBody();
    saveProject->click();
    QCoreApplication::processEvents();
    QCOMPARE(installedSpy.count(), 1);
    QCOMPARE(installedSpy.takeFirst().at(0).toString(), QStringLiteral("dialog-skill"));
    QCOMPARE(dialog.result(), int(QDialog::Accepted));
    QVERIFY(dialog.installResult().ok);
    QCOMPARE(dialog.installResult().scope, QStringLiteral("project"));
    const QString projectPath =
        ws.filePath(QStringLiteral(".lazycoder/skills/dialog-skill/SKILL.md"));
    QVERIFY(QFileInfo::exists(projectPath));
    QCOMPARE(readFile(projectPath), bodyBeforeSave);
    QVERIFY(!QFileInfo::exists(
        QDir(userData.path()).filePath(QStringLiteral("skills/dialog-skill"))));
    bool found = false;
    for (const Skill &skill : discoverSkills(ws.path())) {
      if (skill.name == QStringLiteral("dialog-skill")) found = true;
    }
    QVERIFY(found);

    // Without a project, project save is disabled; cancel writes nothing.
    SkillDraftDialog noProject;
    noProject.setDraft(draft, QString(), QString(), {}, QStringLiteral("Global only"), QString());
    noProject.show();
    QVERIFY(QTest::qWaitForWindowExposed(&noProject));
    QCoreApplication::processEvents();
    auto *npProject = noProject.findChild<QPushButton *>(QStringLiteral("skillSaveProjectButton"));
    auto *npGlobal = noProject.findChild<QPushButton *>(QStringLiteral("skillSaveGlobalButton"));
    auto *npCancel = noProject.findChild<QPushButton *>(QStringLiteral("skillCancelButton"));
    QVERIFY(npProject && npGlobal && npCancel);
    QVERIFY(!npProject->isEnabled());
    QVERIFY(npGlobal->isEnabled());
    npCancel->click();
    QCoreApplication::processEvents();
    QCOMPARE(noProject.result(), int(QDialog::Rejected));
    QVERIFY(!QFileInfo::exists(
        QDir(userData.path()).filePath(QStringLiteral("skills/dialog-skill"))));
    qunsetenv("LAZYCODER_USER_DATA");
  }
};

QTEST_MAIN(TestSkillDraft)
#include "test_skilldraft.moc"
