// TeamRunner: pure plan/match/verdict helpers plus an end-to-end run against
// a fake `opencode` CLI (JSONL events): lead plans tickets, juniors work
// them, senior approves, and a chat instruction for another role's ticket
// is handed over instead of stalling the clicked role.
#include <QFile>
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
    QCOMPARE(engineFor(QStringLiteral("SubQ Savant 1.4")).engine, QStringLiteral("opencode"));
    QCOMPARE(engineFor(QStringLiteral("SubQ Savant 1.4")).model,
             QStringLiteral("opencode/subq-savant-1.4-free"));
    QCOMPARE(engineFor(QStringLiteral("gemini-3-pro")).engine, QStringLiteral("antigravity"));
    QCOMPARE(engineFor(QStringLiteral("claude-sonnet-4-5")).engine, QStringLiteral("claude"));
    QCOMPARE(engineFor(QStringLiteral("my-endpoint-model")).engine, QStringLiteral("langchain"));
    QCOMPARE(engineFor(QStringLiteral("my-endpoint-model")).model, QStringLiteral("my-endpoint-model"));
  }

  void parsesPlanAndMatchesTickets()
  {
    const QVector<Role> roles = sampleRoles();
    const QString reply =
        QStringLiteral("Here is the plan:\n"
                       "TICKET: Create user model | OWNER: Junior A | CHECK: pytest -q\n"
                       "TICKET: Add login endpoint | OWNER: Junior B\n"
                       "TICKET: Mystery task | OWNER: Nobody\n");
    const QVector<Ticket> tickets = parsePlanTickets(reply, roles);
    QCOMPARE(tickets.size(), 3);
    QCOMPARE(tickets.at(0).title, QStringLiteral("Create user model"));
    QCOMPARE(tickets.at(0).check, QStringLiteral("pytest -q"));
    QCOMPARE(tickets.at(0).roleId, roles.at(2).id); // Junior A
    QCOMPARE(tickets.at(1).roleId, roles.at(3).id); // Junior B
    QCOMPARE(tickets.at(2).roleId, roles.at(2).id); // unknown owner -> first junior

    // Run-on reply (no newlines between tickets, as small models produce):
    // still splits into one ticket per TICKET: marker.
    const QVector<Ticket> runOn = parsePlanTickets(
        QStringLiteral("TICKET: First thing | OWNER: Junior A | CHECK: none TICKET: Second thing | "
                       "OWNER: Junior B | CHECK: make test"),
        roles);
    QCOMPARE(runOn.size(), 2);
    QCOMPARE(runOn.at(0).title, QStringLiteral("First thing"));
    QCOMPARE(runOn.at(1).title, QStringLiteral("Second thing"));
    QCOMPARE(runOn.at(1).check, QStringLiteral("make test"));
    QCOMPARE(runOn.at(1).roleId, roles.at(3).id);

    QVERIFY(teamSeniorApproves(QStringLiteral("APPROVE — looks good")));
    QVERIFY(!teamSeniorApproves(QStringLiteral("REQUEST CHANGES: fix the session expiry")));
    QVERIFY(!teamSeniorApproves(QString()));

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
      file.write(R"EOF(#!/bin/sh
printf '%s\n' '{"type":"text","sessionID":"s1","part":{"type":"text","id":"p1","text":"TICKET: Create user model | OWNER: Junior A | CHECK: none\nTICKET: Add login endpoint | OWNER: Junior B | CHECK: none\nImplemented the ticket.\nAPPROVE"}}'
printf '%s\n' '{"type":"step_finish","sessionID":"s1","part":{"tokens":{"input":10,"output":5},"cost":0.01}}'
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
      file.write(R"EOF(#!/bin/sh
printf '%s
' '{"type":"text","sessionID":"s1","part":{"type":"text","id":"p1","text":"TICKET: First task | OWNER: Junior A | CHECK: none"}}'
printf '%s
' '{"type":"step_finish","sessionID":"s1","part":{"tokens":{"input":1,"output":1},"cost":0}}'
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
      file.write(R"EOF(#!/bin/sh
sleep 2
printf '%s\n' '{"type":"text","sessionID":"s1","part":{"type":"text","id":"p1","text":"TICKET: Only task | OWNER: Junior A | CHECK: none\nDone."}}'
printf '%s\n' '{"type":"step_finish","sessionID":"s1","part":{"tokens":{"input":1,"output":1},"cost":0}}'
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
      const QString script = QStringLiteral(
                                 "#!/bin/sh\n"
                                 "c=0; [ -f %1 ] && c=$(cat %1)\n"
                                 "c=$((c+1)); echo $c > %1\n"
                                 "if [ \"$c\" = \"1\" ]; then sleep 10; exit 0; fi\n"
                                 "printf '%%s\\n' '{\"type\":\"text\",\"sessionID\":\"s1\",\"part\":"
                                 "{\"type\":\"text\",\"id\":\"p1\",\"text\":\"TICKET: Only task | OWNER: "
                                 "Junior A | CHECK: none\\nDone.\\nAPPROVE\"}}'\n"
                                 "printf '%%s\\n' '{\"type\":\"step_finish\",\"sessionID\":\"s1\",\"part\":"
                                 "{\"tokens\":{\"input\":1,\"output\":1},\"cost\":0}}'\n")
                                 .arg(counter);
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
      file.write(R"EOF(#!/bin/sh
printf '%s\n' '{"type":"text","sessionID":"s1","part":{"type":"text","id":"p1","text":"TICKET: Only task | OWNER: Junior A | CHECK: none\nDone.\nAPPROVE"}}'
printf '%s\n' '{"type":"step_finish","sessionID":"s1","part":{"tokens":{"input":1,"output":1},"cost":0}}'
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
};

QTEST_MAIN(TeamRunnerTest)
#include "test_teamrunner.moc"
