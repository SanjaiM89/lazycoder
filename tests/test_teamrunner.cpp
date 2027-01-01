// TeamRunner: pure plan/match/verdict helpers plus an end-to-end run against
// a fake `opencode` CLI (JSONL events): lead plans tickets, juniors work
// them, senior approves, and a chat instruction for another role's ticket
// is handed over instead of stalling the clicked role.
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include "core/conversationstore.h"
#include "core/modelpresets.h"
#include "core/settings.h"
#include "team/TeamRunner.h"
#include "ui/modelcatalog.h"
#include "ui/modelpickerdata.h"

using namespace lazycoder;

namespace {

QVector<Role> sampleRoles()
{
  QVector<Role> roles = RoleStore::defaults();
  for (Role& role : roles) {
    role.modelId = QStringLiteral("opencode/fake-free");
    role.modelLabel = QStringLiteral("opencode/fake-free");
  }
  return roles;
}

} // namespace

class TeamRunnerTest : public QObject {
  Q_OBJECT
private slots:
  void resolvesRoleEngines()
  {
    ModelPickerData catalog;
    catalog.claudeModels = claudePresetModels();
    catalog.detectedModels.insert(QStringLiteral("antigravity"),
                                  {QStringLiteral("gemini-3-pro")});
    const auto engineFor = [&catalog](const QString& modelId) {
      Role role = makeRole(QStringLiteral("R"), RoleKind::Junior, QString());
      role.modelId = modelId;
      role.modelLabel = modelId;
      return resolveTeamRoleEngine(role, catalog);
    };
    QCOMPARE(engineFor(QStringLiteral("opencode/iceman-free")).engine, QStringLiteral("opencode"));
    QCOMPARE(engineFor(QStringLiteral("deepseek-v4.1-flash-1214-free")).engine, QStringLiteral("local"));
    QCOMPARE(engineFor(QStringLiteral("deepseek-v4.1-flash-1214-free")).model,
             QStringLiteral("deepseek-v4.1-flash-1214-free"));
    QCOMPARE(engineFor(QStringLiteral("gemini-3-pro")).engine, QStringLiteral("antigravity"));
    QCOMPARE(engineFor(QStringLiteral("claude-sonnet-4-5")).engine, QStringLiteral("claude"));
    QCOMPARE(engineFor(QStringLiteral("my-endpoint-model")).engine, QStringLiteral("local"));
    QCOMPARE(engineFor(QStringLiteral("my-endpoint-model")).model, QStringLiteral("my-endpoint-model"));
  }

  void parsesPlanAndMatchesTickets()
  {
    const QVector<Role> roles = sampleRoles();
    QString err;
    const QString reply = QStringLiteral(
        "Here is the plan:\n```json\n"
        "{\"tool\":\"plan_tickets\",\"tickets\":["
        "{\"id\":\"T1\",\"title\":\"Create user model\",\"goal\":\"Model users\",\"files\":[\"src/user.cpp\"],\"dependencies\":[],\"check\":\"pytest -q\",\"owner\":\"Junior A\"},"
        "{\"id\":\"T2\",\"title\":\"Add login endpoint\",\"goal\":\"Login\",\"files\":[\"src/login.cpp\"],\"dependencies\":[\"T1\"],\"check\":\"none\",\"owner\":\"Junior B\"},"
        "{\"id\":\"T3\",\"title\":\"Docs\",\"goal\":\"Docs\",\"files\":[],\"dependencies\":[],\"check\":\"none\",\"owner\":\"%1\"}]}\n```")
        .arg(roles.at(2).id);
    const QVector<Ticket> tickets = parsePlanTickets(reply, roles, &err);
    QVERIFY2(tickets.size() == 3, qPrintable(err));
    QCOMPARE(tickets.at(0).title, QStringLiteral("Create user model"));
    QCOMPARE(tickets.at(0).check, QStringLiteral("pytest -q"));
    QCOMPARE(tickets.at(0).roleId, roles.at(2).id); // Junior A
    QCOMPARE(tickets.at(0).files, QStringList{QStringLiteral("src/user.cpp")});
    QCOMPARE(tickets.at(1).dependencies, QStringList{QStringLiteral("T1")});
    QCOMPARE(tickets.at(1).roleId, roles.at(3).id); // Junior B

    // Missing fenced JSON / unknown owner / broken dependency produce errors.
    QVERIFY(parsePlanTickets(QStringLiteral("TICKET: plain | OWNER: Junior A"), roles, &err).isEmpty());
    QVERIFY(err.contains(QStringLiteral("JSON")));
    QVERIFY(parsePlanTickets(QStringLiteral("```json\n{\"tool\":\"plan_tickets\",\"tickets\":[{\"title\":\"X\",\"owner\":\"Nobody\"}]}\n```"), roles, &err).isEmpty());
    QVERIFY(err.contains(QStringLiteral("unknown owner")));
    QVERIFY(parsePlanTickets(QStringLiteral("```json\n{\"tool\":\"plan_tickets\",\"tickets\":[{\"id\":\"T1\",\"title\":\"X\",\"owner\":\"Junior A\",\"dependencies\":[\"T9\"]}]}\n```"), roles, &err).isEmpty());
    QVERIFY(err.contains(QStringLiteral("unknown ticket")));

    // Strict structured senior verdicts; any missing/malformed field is non-approval.
    QVERIFY(teamSeniorApproves(QStringLiteral("```json\n{\"tool\":\"submit_review\",\"verdict\":\"approve\",\"reasons\":\"looks good\",\"evidence\":[\"check true passed\"]}\n```")));
    QVERIFY(!teamSeniorApproves(QStringLiteral("APPROVE — looks good")));
    QVERIFY(!teamSeniorApproves(QStringLiteral("```json\n{\"verdict\":\"approve\"}\n```")));
    QVERIFY(!teamSeniorApproves(QStringLiteral("```json\n{\"tool\":\"submit_review\",\"verdict\":\"changes\",\"reasons\":\"fix expiry\",\"evidence\":[\"diff line 4\"]}\n```")));
    QVERIFY(!teamSeniorApproves(QStringLiteral("```json\n{\"tool\":\"submit_review\",\"verdict\":\"maybe\",\"reasons\":\"x\",\"evidence\":[\"y\"]}\n```")));

    const int login = teamTicketMatchScore(
        QStringLiteral("please change the login endpoint session expiry"), tickets.at(1));
    const int model = teamTicketMatchScore(
        QStringLiteral("please change the login endpoint session expiry"), tickets.at(0));
    QVERIFY(login > model);
    QVERIFY(login > 0);
  }

  void runsTeamEndToEndWithFakeOpencode()
  {
    QTemporaryDir dataDir;
    QTemporaryDir storeDir;
    QTemporaryDir workspace;
    QVERIFY(dataDir.isValid() && storeDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());

    const QString fake = dataDir.path() + QStringLiteral("/fake-opencode");
    {
      QFile file(fake);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write(R"EOF(#!/usr/bin/env python3
import sys, json
args = ' '.join(sys.argv[1:])
if 'Review ticket' in args:
    text = '```json\n{"tool":"submit_review","verdict":"approve","reasons":"check passes and evidence verified","evidence":["true check passed"]}\n```'
elif 'Ticket T' in args:
    text = '```json\n{"tool":"submit_result","status":"no_change_needed","summary":"Verified current state satisfies the ticket and check","files":[],"evidence":"check command true passes"}\n```'
else:
    text = '```json\n{"tool":"plan_tickets","tickets":[{"id":"T1","title":"Create user model","goal":"Create user model","files":["src/user.cpp"],"dependencies":[],"check":"true","owner":"Junior A"},{"id":"T2","title":"Add login endpoint","goal":"Add login endpoint","files":["src/login.cpp"],"dependencies":[],"check":"true","owner":"Junior B"}]}\n```'
print(json.dumps({"type":"text","sessionID":"s1","part":{"type":"text","id":"p1","text":text}}))
print(json.dumps({"type":"step_finish","sessionID":"s1","part":{"tokens":{"input":10,"output":5},"cost":0.01}}))
)EOF");
    }
    QVERIFY(QFile::setPermissions(fake, QFileDevice::ExeOwner | QFileDevice::ReadOwner));

    ConversationStore store(storeDir.path());
    store.load();
    AppSettings live;
    live.agentEngine = QStringLiteral("local");
    live.acpHost = false;
    live.sandbox = false;
    live.opencodePath = fake;
    live.permissionRead = true;
    live.permissionWrite = true;
    live.permissionCommands = true;

    ModelCatalog catalog;
    TeamRunner runner(&store, &live, &catalog, this);
    const QVector<Role> roles = sampleRoles();
    runner.syncRoles(roles);

    QString error;
    QVERIFY2(runner.createProject(QStringLiteral("Login WS"), workspace.path(),
                                  QStringLiteral("Build a login system"), &error),
             qPrintable(error));
    const QString leadId = roles.at(0).id;
    const QString seniorId = roles.at(1).id;
    const QString juniorAId = roles.at(2).id;
    const QString juniorBId = roles.at(3).id;
    Q_UNUSED(leadId);

    // Lead planning turn lands two tickets without any human reopening.
    QTRY_VERIFY_WITH_TIMEOUT(runner.tickets().size() == 2, 20000);
    QCOMPARE(runner.tickets().at(0).title, QStringLiteral("Create user model"));
    QCOMPARE(runner.tickets().at(1).roleId, juniorBId);

    runner.approveAndStart();
    const auto allDone = [&runner] {
      if (runner.tickets().size() != 2) return false;
      for (const Ticket& ticket : runner.tickets())
        if (ticket.status != TicketStatus::Done) return false;
      return true;
    };
    QTRY_VERIFY_WITH_TIMEOUT(allDone(), 30000);

    // Role sessions must not carry AgentLoop goals after executor turns:
    // a stored active goal lets the main loop's wakeup restore fire
    // duplicate turns on these sessions.
    for (const QString& sessionId : runner.project().roleSessions.values()) {
      const Session* session = store.find(sessionId);
      QVERIFY(session);
      QVERIFY(!session->hasGoal);
    }

    // A change request in the Senior chat about Junior B's ticket is handed
    // to Junior B (not lost in the Senior chat), and the board says so.
    const QString reply = runner.submitToRole(
        seniorId, QStringLiteral("please change the login endpoint session expiry"));
    QVERIFY(reply.contains(QStringLiteral("Junior B")));
    QVERIFY(runner.transcriptFor(juniorBId).contains(QStringLiteral("login endpoint session expiry")));
    QVERIFY(runner.tickets().at(1).activity.contains(QStringLiteral("handed to Junior B")));

    // Status questions are answered from board state in code.
    runner.submitToRole(juniorAId, QStringLiteral("what is the team doing?"));
    QVERIFY(runner.transcriptFor(juniorAId).contains(QStringLiteral("Team status")));

    // The workspace persisted under its given name for the sidebar/Projects.
    const QVector<TeamProject> saved = TeamProjectStore::load();
    QCOMPARE(saved.size(), 1);
    QCOMPARE(saved.first().name, QStringLiteral("Login WS"));
    QCOMPARE(saved.first().folder, workspace.path());
    QVERIFY(!saved.first().roleSessions.isEmpty());
  }

  void eachTeamProjectKeepsItsOwnPmSession()
  {
    QTemporaryDir dataDir;
    QTemporaryDir storeDir;
    QTemporaryDir workspace;
    QVERIFY(dataDir.isValid() && storeDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());

    const QString fake = dataDir.path() + QStringLiteral("/fake-opencode");
    {
      QFile file(fake);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write(R"EOF(#!/usr/bin/env python3
import sys, json
text = '```json\n{"tool":"plan_tickets","tickets":[{"id":"T1","title":"First task","goal":"First","files":[],"dependencies":[],"check":"none","owner":"Junior A"}]}\n```'
print(json.dumps({"type":"text","sessionID":"s1","part":{"type":"text","id":"p1","text":text}}))
print(json.dumps({"type":"step_finish","sessionID":"s1","part":{"tokens":{"input":1,"output":1},"cost":0}}))
)EOF");
    }
    QVERIFY(QFile::setPermissions(fake, QFileDevice::ExeOwner | QFileDevice::ReadOwner));

    ConversationStore store(storeDir.path());
    store.load();
    AppSettings live;
    live.agentEngine = QStringLiteral("local");
    live.acpHost = false;
    live.sandbox = false;
    live.opencodePath = fake;
    live.permissionRead = true;
    live.permissionWrite = true;
    live.permissionCommands = true;

    ModelCatalog catalog;
    TeamRunner runner(&store, &live, &catalog, this);
    QVector<Role> roles = sampleRoles();
    RoleStore::ensurePm(roles);
    for (Role &role : roles) {
      if (role.modelId.isEmpty()) {
        role.modelId = QStringLiteral("opencode/fake-free");
        role.modelLabel = QStringLiteral("opencode/fake-free");
      }
    }
    runner.syncRoles(roles);

    QString error;
    QVERIFY2(runner.createProject(QStringLiteral("Alpha Team"), workspace.path(),
                                  QStringLiteral("Build alpha"), &error),
             qPrintable(error));
    const QString alphaId = runner.project().id;
    const QString alphaPm = runner.project().roleSessions.value(QStringLiteral("pm"));
    QVERIFY(!alphaPm.isEmpty());
    QVERIFY(store.find(alphaPm));
    QCOMPARE(store.find(alphaPm)->extra.value(QStringLiteral("teamProjectId")).toString(), alphaId);

    QVERIFY2(runner.createProject(QStringLiteral("Beta Team"), workspace.path(),
                                  QStringLiteral("Build beta"), &error),
             qPrintable(error));
    const QString betaId = runner.project().id;
    const QString betaPm = runner.project().roleSessions.value(QStringLiteral("pm"));
    QVERIFY(!betaPm.isEmpty());
    QVERIFY(betaPm != alphaPm);
    QVERIFY(store.find(betaPm));
    QCOMPARE(store.find(betaPm)->extra.value(QStringLiteral("teamProjectId")).toString(), betaId);

    // Switching back and forth rebinds each team's own PM chat.
    QVERIFY(runner.openProject(alphaId));
    QCOMPARE(runner.roleSessionId(QStringLiteral("pm")), alphaPm);
    QVERIFY(runner.openProject(betaId));
    QCOMPARE(runner.roleSessionId(QStringLiteral("pm")), betaPm);

    const QVector<TeamProject> saved = TeamProjectStore::load();
    QCOMPARE(saved.size(), 2);
    QStringList pmSessions;
    for (const TeamProject &project : saved)
      pmSessions.append(project.roleSessions.value(QStringLiteral("pm")));
    QCOMPARE(QSet<QString>(pmSessions.begin(), pmSessions.end()).size(), 2);
  }

  void switchingTeamsMidRunIgnoresLateResult()
  {
    QTemporaryDir dataDir;
    QTemporaryDir storeDir;
    QTemporaryDir workspaceA;
    QTemporaryDir workspaceB;
    QVERIFY(dataDir.isValid() && storeDir.isValid() && workspaceA.isValid() && workspaceB.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());

    const QString fake = dataDir.path() + QStringLiteral("/fake-opencode-teams");
    {
      QFile file(fake);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write(R"EOF(#!/usr/bin/env python3
import sys, json, time
args = ' '.join(sys.argv[1:])
if 'Review ticket' in args:
    text = '```json\n{"tool":"submit_review","verdict":"approve","reasons":"check passed","evidence":["true check passed"]}\n```'
elif 'Alpha task' in args:
    time.sleep(2)
    text = '```json\n{"tool":"submit_result","status":"no_change_needed","summary":"Alpha work verified with passing check","files":[],"evidence":"check true passes"}\n```'
elif 'Beta task' in args:
    time.sleep(5)
    text = '```json\n{"tool":"submit_result","status":"no_change_needed","summary":"Beta work verified with passing check","files":[],"evidence":"check true passes"}\n```'
elif 'Build alpha' in args:
    text = '```json\n{"tool":"plan_tickets","tickets":[{"id":"T1","title":"Alpha task","goal":"Alpha work","files":[],"dependencies":[],"check":"true","owner":"Junior A"}]}\n```'
else:
    text = '```json\n{"tool":"plan_tickets","tickets":[{"id":"T1","title":"Beta task","goal":"Beta work","files":[],"dependencies":[],"check":"true","owner":"Junior A"}]}\n```'
print(json.dumps({"type":"text","sessionID":"s1","part":{"type":"text","id":"p1","text":text}}))
print(json.dumps({"type":"step_finish","sessionID":"s1","part":{"tokens":{"input":1,"output":1},"cost":0}}))
)EOF");
    }
    QVERIFY(QFile::setPermissions(fake, QFileDevice::ExeOwner | QFileDevice::ReadOwner));

    ConversationStore store(storeDir.path());
    store.load();
    AppSettings live;
    live.agentEngine = QStringLiteral("local");
    live.acpHost = false;
    live.sandbox = false;
    live.opencodePath = fake;
    live.permissionRead = true;
    live.permissionWrite = true;
    live.permissionCommands = true;

    ModelCatalog catalog;
    TeamRunner runner(&store, &live, &catalog, this);
    const QVector<Role> roles = sampleRoles();
    runner.syncRoles(roles);
    const QString juniorAId = roles.at(2).id;

    QString error;
    QVERIFY2(runner.createProject(QStringLiteral("Alpha WS"), workspaceA.path(),
                                  QStringLiteral("Build alpha"), &error),
             qPrintable(error));
    QTRY_VERIFY_WITH_TIMEOUT(runner.tickets().size() == 1 && !runner.planning(), 10000);
    QCOMPARE(runner.tickets().first().title, QStringLiteral("Alpha task"));
    const QString alphaId = runner.project().id;

    QVERIFY2(runner.createProject(QStringLiteral("Beta WS"), workspaceB.path(),
                                  QStringLiteral("Build beta"), &error),
             qPrintable(error));
    QTRY_VERIFY_WITH_TIMEOUT(runner.tickets().size() == 1 && !runner.planning(), 10000);
    QCOMPARE(runner.tickets().first().title, QStringLiteral("Beta task"));
    const QString betaId = runner.project().id;

    // Start team Alpha; its Junior A request sleeps for 2s.
    QVERIFY(runner.openProject(alphaId));
    QCOMPARE(runner.tickets().first().status, TicketStatus::Waiting);
    runner.approveAndStart();
    QTRY_VERIFY_WITH_TIMEOUT(runner.roleRunning(juniorAId), 5000);
    const QString alphaSession = runner.roleSessionId(juniorAId);
    QVERIFY(!alphaSession.isEmpty());

    // Switch to team Beta mid-run and start its own Junior A request (sleeps 5s).
    QVERIFY(runner.openProject(betaId));
    QCOMPARE(runner.project().id, betaId);
    QCOMPARE(runner.tickets().first().status, TicketStatus::Waiting);
    runner.approveAndStart();
    QTRY_VERIFY_WITH_TIMEOUT(runner.roleRunning(juniorAId), 5000);
    const QString betaSession = runner.roleSessionId(juniorAId);
    QVERIFY(!betaSession.isEmpty());
    QVERIFY(betaSession != alphaSession);

    AgentLoop* loop = runner.loopFor(juniorAId);
    QVERIFY(loop);
    QSignalSpy finished(loop, &AgentLoop::turnFinished);
    const auto alphaTurnFinished = [&finished, &alphaSession] {
      for (const QList<QVariant>& args : finished) {
        if (args.value(0).toString() == alphaSession) return true;
      }
      return false;
    };
    QTRY_VERIFY_WITH_TIMEOUT(alphaTurnFinished(), 6000);

    // The late Alpha result must not land in Beta: Beta's ticket is still
    // being worked on by its own request, and no Alpha text leaked.
    QCOMPARE(runner.project().id, betaId);
    QCOMPARE(runner.tickets().size(), 1);
    QCOMPARE(runner.tickets().first().title, QStringLiteral("Beta task"));
    QCOMPARE(runner.tickets().first().status, TicketStatus::Working);
    QVERIFY(runner.roleRunning(juniorAId));
    QVERIFY(!runner.transcriptFor(juniorAId).contains(QStringLiteral("Alpha work done")));

    // Beta's own result still completes normally.
    QTRY_COMPARE_WITH_TIMEOUT(runner.tickets().first().status, TicketStatus::Done, 15000);
  }

  void ownerFailureBecomesFailedAndRetryRequeues()
  {
    QTemporaryDir dataDir;
    QTemporaryDir storeDir;
    QTemporaryDir workspace;
    QVERIFY(dataDir.isValid() && storeDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());

    const QString fake = dataDir.path() + QStringLiteral("/fake-opencode-fail");
    {
      QFile file(fake);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write(R"EOF(#!/usr/bin/env python3
import sys, json
args = ' '.join(sys.argv[1:])
if 'Plan this project' in args:
    text = '```json\n{"tool":"plan_tickets","tickets":[{"id":"T1","title":"Fragile task","goal":"Fragile","files":[],"dependencies":[],"check":"true","owner":"Junior A"}]}\n```'
    print(json.dumps({"type":"text","sessionID":"s1","part":{"type":"text","id":"p1","text":text}}))
    print(json.dumps({"type":"step_finish","sessionID":"s1","part":{"tokens":{"input":1,"output":1},"cost":0}}))
else:
    print("simulated failure", file=sys.stderr)
    sys.exit(1)
)EOF");
    }
    QVERIFY(QFile::setPermissions(fake, QFileDevice::ExeOwner | QFileDevice::ReadOwner));

    ConversationStore store(storeDir.path());
    store.load();
    AppSettings live;
    live.agentEngine = QStringLiteral("local");
    live.acpHost = false;
    live.sandbox = false;
    live.opencodePath = fake;
    live.permissionRead = true;
    live.permissionWrite = true;
    live.permissionCommands = true;

    ModelCatalog catalog;
    TeamRunner runner(&store, &live, &catalog, this);
    const QVector<Role> roles = sampleRoles();
    runner.syncRoles(roles);
    const QString juniorAId = roles.at(2).id;

    QString error;
    QVERIFY2(runner.createProject(QStringLiteral("Fail WS"), workspace.path(),
                                  QStringLiteral("Break things"), &error),
             qPrintable(error));
    QTRY_VERIFY_WITH_TIMEOUT(runner.tickets().size() == 1 && !runner.planning(), 10000);
    runner.approveAndStart();

    const auto isFailed = [&runner] {
      return runner.tickets().size() == 1
          && runner.tickets().first().status == TicketStatus::Failed;
    };
    QTRY_VERIFY_WITH_TIMEOUT(isFailed(), 15000);
    QCOMPARE(runner.tickets().first().attempts, 3);
    QVERIFY(runner.tickets().first().blockedReason.startsWith(
        QStringLiteral("Failed after 3 attempts")));
    QVERIFY(runner.activityFeed().join(QLatin1Char('\n')).contains(QStringLiteral("failed")));
    QCOMPARE(runner.roleState(juniorAId), QStringLiteral("blocked"));

    // Retry while paused: Blocked/Failed -> Waiting with attempts reset and
    // a feed entry, without immediately spawning another turn.
    runner.setPaused(true);
    runner.retryTicket(QStringLiteral("T1"));
    QCOMPARE(runner.tickets().first().status, TicketStatus::Waiting);
    QCOMPARE(runner.tickets().first().attempts, 0);
    QVERIFY(runner.tickets().first().blockedReason.isEmpty());
    QVERIFY(runner.activityFeed().join(QLatin1Char('\n')).contains(
        QStringLiteral("Retry requested")));
    QVERIFY(!runner.roleRunning(juniorAId));
  }

  void planningStateUntilTicketsLand()
  {
    // Regression: the board banner said "Plan ready" with zero tickets
    // while the lead was still planning (stage is 0 from creation). The
    // runner must report planning() until the lead's turn lands tickets.
    QTemporaryDir dataDir;
    QTemporaryDir storeDir;
    QTemporaryDir workspace;
    QVERIFY(dataDir.isValid() && storeDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());

    const QString fake = dataDir.path() + QStringLiteral("/fake-opencode-slow");
    {
      QFile file(fake);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write(R"EOF(#!/usr/bin/env python3
import sys, json, time
time.sleep(0.15)
text = '```json\n{"tool":"plan_tickets","tickets":[{"id":"T1","title":"Only task","goal":"Only task","files":[],"dependencies":[],"check":"none","owner":"Junior A"}]}\n```'
print(json.dumps({"type":"text","sessionID":"s1","part":{"type":"text","id":"p1","text":text}}))
print(json.dumps({"type":"step_finish","sessionID":"s1","part":{"tokens":{"input":1,"output":1},"cost":0}}))
)EOF");
    }
    QVERIFY(QFile::setPermissions(fake, QFileDevice::ExeOwner | QFileDevice::ReadOwner));

    ConversationStore store(storeDir.path());
    store.load();
    AppSettings live;
    live.agentEngine = QStringLiteral("local");
    live.acpHost = false;
    live.sandbox = false;
    live.opencodePath = fake;
    live.permissionRead = true;
    live.permissionWrite = true;
    live.permissionCommands = true;

    ModelCatalog catalog;
    TeamRunner runner(&store, &live, &catalog, this);
    QVector<Role> roles = sampleRoles();
    RoleStore::ensurePm(roles);
    for (Role &role : roles) {
      if (role.modelId.isEmpty()) {
        role.modelId = QStringLiteral("opencode/fake-free");
        role.modelLabel = QStringLiteral("opencode/fake-free");
      }
    }
    runner.syncRoles(roles);

    QString error;
    QVERIFY2(runner.createProject(QStringLiteral("Slow WS"), workspace.path(),
                                  QStringLiteral("One thing"), &error),
             qPrintable(error));
    QVERIFY(runner.planning());
    QVERIFY(runner.tickets().isEmpty());

    QTRY_VERIFY_WITH_TIMEOUT(runner.tickets().size() == 1, 20000);
    QVERIFY(!runner.planning());
    QCOMPARE(runner.tickets().first().title, QStringLiteral("Only task"));
  }

  void interruptRetriesAutomatically()
  {
    // Interrupting a running turn must retry the same step on its own —
    // the team never stalls waiting for a manual resume.
    QTemporaryDir dataDir;
    QTemporaryDir storeDir;
    QTemporaryDir workspace;
    QVERIFY(dataDir.isValid() && storeDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());

    const QString counter = dataDir.path() + QStringLiteral("/counter");
    const QString fake = dataDir.path() + QStringLiteral("/fake-opencode-hang");
    {
      QFile file(fake);
      QVERIFY(file.open(QIODevice::WriteOnly));
      const QString script = QStringLiteral(R"PY(#!/usr/bin/env python3
import sys, json, time, os
path = %1
c = int(open(path).read()) if os.path.exists(path) else 0
c += 1
open(path, 'w').write(str(c))
if c == 1:
    time.sleep(10)
    sys.exit(0)
payload = {"tool": "plan_tickets", "tickets": [{"id": "T1", "title": "Only task", "goal": "Only task", "files": [], "dependencies": [], "check": "none", "owner": "Junior A"}]}
text = chr(96) * 3 + "json\n" + json.dumps(payload) + "\n" + chr(96) * 3
print(json.dumps({"type": "text", "sessionID": "s1", "part": {"type": "text", "id": "p1", "text": text}}))
print(json.dumps({"type": "step_finish", "sessionID": "s1", "part": {"tokens": {"input": 1, "output": 1}, "cost": 0}}))
)PY").arg(QStringLiteral("'") + counter + QStringLiteral("'"));
      file.write(script.toUtf8());
    }
    QVERIFY(QFile::setPermissions(fake, QFileDevice::ExeOwner | QFileDevice::ReadOwner));

    ConversationStore store(storeDir.path());
    store.load();
    AppSettings live;
    live.agentEngine = QStringLiteral("local");
    live.acpHost = false;
    live.sandbox = false;
    live.opencodePath = fake;
    live.permissionRead = true;
    live.permissionWrite = true;
    live.permissionCommands = true;

    ModelCatalog catalog;
    TeamRunner runner(&store, &live, &catalog, this);
    const QVector<Role> roles = sampleRoles();
    runner.syncRoles(roles);
    const QString leadId = roles.at(0).id;

    QString error;
    QVERIFY2(runner.createProject(QStringLiteral("Hang WS"), workspace.path(),
                                  QStringLiteral("One thing"), &error),
             qPrintable(error));
    QTRY_VERIFY_WITH_TIMEOUT(runner.roleRunning(leadId), 10000);
    runner.interruptRole(leadId);
    QVERIFY(!runner.paused());

    // The retry (second invocation, no sleep) lands the plan by itself.
    QTRY_VERIFY_WITH_TIMEOUT(runner.tickets().size() == 1, 20000);
    QVERIFY(!runner.planning());
  }

  void resumesRunningProjectAfterRestart()
  {
    // A project left Running (stage 1) resumes on its own when reopened /
    // at startup, instead of waiting for a manual approve.
    QTemporaryDir dataDir;
    QTemporaryDir storeDir;
    QTemporaryDir workspace;
    QVERIFY(dataDir.isValid() && storeDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());

    const QString fake = dataDir.path() + QStringLiteral("/fake-opencode");
    {
      QFile file(fake);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write(R"EOF(#!/usr/bin/env python3
import sys, json
args = ' '.join(sys.argv[1:])
if 'Review ticket' in args:
    text = '```json\n{"tool":"submit_review","verdict":"approve","reasons":"check passed","evidence":["true check passed"]}\n```'
elif 'Ticket T' in args:
    text = '```json\n{"tool":"submit_result","status":"no_change_needed","summary":"Verified ticket with passing check","files":[],"evidence":"check true passes"}\n```'
else:
    text = '```json\n{"tool":"plan_tickets","tickets":[{"id":"T1","title":"Only task","goal":"Only task","files":[],"dependencies":[],"check":"true","owner":"Junior A"}]}\n```'
print(json.dumps({"type":"text","sessionID":"s1","part":{"type":"text","id":"p1","text":text}}))
print(json.dumps({"type":"step_finish","sessionID":"s1","part":{"tokens":{"input":1,"output":1},"cost":0}}))
)EOF");
    }
    QVERIFY(QFile::setPermissions(fake, QFileDevice::ExeOwner | QFileDevice::ReadOwner));

    ConversationStore store(storeDir.path());
    store.load();
    AppSettings live;
    live.agentEngine = QStringLiteral("local");
    live.acpHost = false;
    live.sandbox = false;
    live.opencodePath = fake;
    live.permissionRead = true;
    live.permissionWrite = true;
    live.permissionCommands = true;

    ModelCatalog catalog;
    QString projectId;
    const QVector<Role> roles = sampleRoles(); // same ids across the "restart"
    {
      TeamRunner runner(&store, &live, &catalog, this);
      runner.syncRoles(roles);
      QString error;
      QVERIFY2(runner.createProject(QStringLiteral("Resume WS"), workspace.path(),
                                    QStringLiteral("One thing"), &error),
               qPrintable(error));
      QTRY_VERIFY_WITH_TIMEOUT(runner.tickets().size() == 1, 20000);
      projectId = runner.project().id;
      // Simulate "approved, then the app closed before execution finished":
      // persisted stage Running with the ticket still Waiting.
      QVector<TeamProject> projects = TeamProjectStore::load();
      QCOMPARE(projects.size(), 1);
      projects.first().stage = 1;
      QVERIFY(TeamProjectStore::save(projects));
    } // runner destroyed here, like an app restart

    TeamRunner restarted(&store, &live, &catalog, this);
    restarted.syncRoles(roles);
    restarted.resumeRunningProjects();
    QCOMPARE(restarted.project().id, projectId);
    // The resumed ticket is persisted as Working immediately, so another
    // restart mid-turn still sees truthful state.
    {
      const QVector<TeamProject> persisted = TeamProjectStore::load();
      QCOMPARE(persisted.size(), 1);
      QCOMPARE(persisted.first().tickets.first().status, TicketStatus::Working);
    }
    const auto done = [&restarted] {
      return restarted.tickets().size() == 1 &&
             restarted.tickets().first().status == TicketStatus::Done;
    };
    QTRY_VERIFY_WITH_TIMEOUT(done(), 30000);
  }

  void bridgeToolsDeliverStructuredPlan()
  {
    QTemporaryDir dataDir;
    QTemporaryDir storeDir;
    QTemporaryDir workspace;
    QVERIFY(dataDir.isValid() && storeDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());

    // The lead takes a few seconds and replies with plain prose only: the
    // plan must come from the plan_tickets bridge tool call made meanwhile.
    const QString fake = dataDir.path() + QStringLiteral("/fake-opencode-bridge");
    {
      QFile file(fake);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write(R"EOF(#!/usr/bin/env python3
import sys, json, time, os
args = ' '.join(sys.argv[1:])
if 'Plan this project' in args:
    # Signal readiness through a marker file used by the test? Not needed;
    # just wait long enough for the in-process tool call.
    time.sleep(4)
    text = 'Plan submitted through the tool.'
else:
    text = 'ok'
print(json.dumps({"type":"text","sessionID":"s1","part":{"type":"text","id":"p1","text":text}}))
print(json.dumps({"type":"step_finish","sessionID":"s1","part":{"tokens":{"input":1,"output":1},"cost":0}}))
)EOF");
    }
    QVERIFY(QFile::setPermissions(fake, QFileDevice::ExeOwner | QFileDevice::ReadOwner));

    ConversationStore store(storeDir.path());
    store.load();
    AppSettings live;
    live.agentEngine = QStringLiteral("local");
    live.acpHost = false;
    live.sandbox = false;
    live.opencodePath = fake;
    live.permissionRead = true;
    live.permissionWrite = true;
    live.permissionCommands = true;

    ModelCatalog catalog;
    TeamRunner runner(&store, &live, &catalog, this);
    const QVector<Role> roles = sampleRoles();
    runner.syncRoles(roles);
    const QString leadId = roles.at(0).id;

    QString error;
    QVERIFY2(runner.createProject(QStringLiteral("Bridge WS"), workspace.path(),
                                  QStringLiteral("Build via bridge"), &error),
             qPrintable(error));
    QTRY_VERIFY_WITH_TIMEOUT(runner.roleRunning(leadId), 5000);
    const QString sessionId = runner.roleSessionId(leadId);
    AgentLoop *loop = runner.loopFor(leadId);
    QVERIFY(loop && !sessionId.isEmpty());

    const auto callTool = [loop, &sessionId](const QString &name, const QJsonObject &args) {
      bool called = false;
      bool ok = false;
      QString message;
      loop->executeBridgeTool(sessionId, name, args,
                              [&called, &ok, &message](const QString &text, bool success) {
                                called = true;
                                ok = success;
                                message = text;
                              });
      Q_ASSERT(called);
      return qMakePair(ok, message);
    };

    // Wrong tool for the planning phase.
    const auto wrong = callTool(QStringLiteral("submit_result"),
                                QJsonObject{{QStringLiteral("summary"), QStringLiteral("hi")}});
    QVERIFY(!wrong.first);
    QVERIFY(wrong.second.contains(QStringLiteral("cannot be used in this Team phase")));

    // Invalid payload is rejected without being stored.
    const auto invalid = callTool(QStringLiteral("plan_tickets"),
                                  QJsonObject{{QStringLiteral("tickets"), QJsonArray()}});
    QVERIFY(!invalid.first);
    QVERIFY(invalid.second.contains(QStringLiteral("rejected")));

    // Valid payload is accepted and used even though the reply has no JSON.
    const auto accepted = callTool(
        QStringLiteral("plan_tickets"),
        QJsonObject{{QStringLiteral("tickets"),
                     QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("T1")},
                                            {QStringLiteral("title"), QStringLiteral("Bridge task")},
                                            {QStringLiteral("goal"), QStringLiteral("Do the task")},
                                            {QStringLiteral("files"), QJsonArray{}},
                                            {QStringLiteral("dependencies"), QJsonArray{}},
                                            {QStringLiteral("check"), QStringLiteral("none")},
                                            {QStringLiteral("owner"), QStringLiteral("Junior A")}}}}});
    QVERIFY2(accepted.first, qPrintable(accepted.second));

    QTRY_VERIFY_WITH_TIMEOUT(runner.tickets().size() == 1, 20000);
    QCOMPARE(runner.tickets().first().title, QStringLiteral("Bridge task"));
    QVERIFY(runner.tickets().first().owner.startsWith(QStringLiteral("Junior A")));
  }
};

QTEST_MAIN(TeamRunnerTest)
#include "test_teamrunner.moc"
