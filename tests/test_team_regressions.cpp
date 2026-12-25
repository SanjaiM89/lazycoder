#include "core/conversationstore.h"
#include "core/settings.h"
#include "team/TeamProjects.h"
#include "team/TeamRoles.h"
#include "team/TeamRunner.h"
#include "ui/modelcatalog.h"
#include "fake_summary_server.h"

#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace lazycoder;

namespace {

QVector<Role> teamRoles(bool withPm)
{
  auto mk = [](const QString &id, const QString &name, RoleKind kind) {
    Role r; r.id = id; r.name = name; r.kind = kind; r.active = true;
    r.prompt = QStringLiteral("Role prompt for ") + name;
    r.modelId = QStringLiteral("opencode/fake-free"); r.modelLabel = QStringLiteral("opencode/fake-free");
    return r;
  };
  QVector<Role> roles{mk(QStringLiteral("lead"), QStringLiteral("Tech lead"), RoleKind::Lead),
                      mk(QStringLiteral("senior"), QStringLiteral("Senior"), RoleKind::Senior),
                      mk(QStringLiteral("junior-a"), QStringLiteral("Junior A"), RoleKind::Junior),
                      mk(QStringLiteral("junior-b"), QStringLiteral("Junior B"), RoleKind::Junior)};
  if (withPm) roles.prepend(mk(QStringLiteral("pm"), QStringLiteral("Project Manager"), RoleKind::Manager));
  return roles;
}

QString writeFake(const QTemporaryDir &dir, const QString &name, const QByteArray &pythonBody)
{
  const QString path = dir.path() + QLatin1Char('/') + name;
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly)) return {};
  f.write("#!/usr/bin/env python3\n");
  f.write(pythonBody);
  f.close();
  QFile::setPermissions(path, QFileDevice::ExeOwner | QFileDevice::ReadOwner);
  return path;
}

struct Harness {
  QTemporaryDir dataDir;
  QTemporaryDir storeDir;
  QTemporaryDir workspace;
  ConversationStore store{storeDir.path()};
  AppSettings live;
  ModelCatalog catalog;
  std::unique_ptr<TeamRunner> runner;
  QString fake;
  QVector<Role> roles;

  bool init(const QByteArray &script, bool withPm = false)
  {
    if (!dataDir.isValid() || !storeDir.isValid() || !workspace.isValid()) return false;
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
    fake = writeFake(dataDir, QStringLiteral("fake"), script);
    if (fake.isEmpty()) return false;
    store.load();
    live.agentEngine = QStringLiteral("local");
    live.acpHost = false;
    live.sandbox = false;
    live.opencodePath = fake;
    live.permissionRead = true;
    live.permissionWrite = true;
    live.permissionCommands = true;
    roles = teamRoles(withPm);
    runner = std::make_unique<TeamRunner>(&store, &live, &catalog);
    runner->syncRoles(roles);
    return true;
  }
};

QByteArray standardScript()
{
  return QByteArray(R"PY(
import sys, json, time
args = ' '.join(sys.argv[1:])
if 'Review ticket' in args:
    text = '```json\n{"tool":"submit_review","verdict":"approve","reasons":"check passes and evidence verified","evidence":["true check passed"]}\n```'
elif 'Ticket T' in args:
    if 'SLEEP_OWNER' in args:
        time.sleep(4)
    text = '```json\n{"tool":"submit_result","status":"no_change_needed","summary":"Verified current state satisfies the ticket and check","files":[],"evidence":"check true passes"}\n```'
elif 'Iteration' in args or 'Replan' in args:
    actions = {"actions": [{"type": "create_task", "task": {"title": "Extra fix ticket", "description": "Fix acceptance check", "assignee": "junior-a", "reviewer": "senior", "check": "true"}}]}
    text = 'ACTIONS: ' + json.dumps(actions)
elif 'hello PM' in args:
    text = 'hello back, no actions here'
else:
    text = '```json\n{"tool":"plan_tickets","tickets":[{"id":"T1","title":"Core ticket","goal":"Core work","files":[],"dependencies":[],"check":"true","owner":"Junior A"}]}\n```'
print(json.dumps({"type": "text", "sessionID": "s1", "part": {"type": "text", "id": "p1", "text": text}}))
print(json.dumps({"type": "step_finish", "sessionID": "s1", "part": {"tokens": {"input": 1, "output": 1}, "cost": 0.01}}))
)PY");
}

void waitTickets(TeamRunner &runner, int count, int timeoutMs = 15000)
{
  QTRY_VERIFY_WITH_TIMEOUT(runner.tickets().size() == count, timeoutMs);
}

} // namespace

class TeamRegressionsTest : public QObject {
  Q_OBJECT
private slots:
  void fiveMinuteReviewIsNotLost()
  {
    Harness h;
    QVERIFY(h.init(standardScript()));
    QString err;
    QVERIFY(h.runner->createProject(QStringLiteral("Review WS"), h.workspace.path(), QStringLiteral("Build"), &err));
    waitTickets(*h.runner, 1);
    h.runner->approveAndStart();
    QTRY_VERIFY_WITH_TIMEOUT(h.runner->tickets().first().status == TicketStatus::Review, 15000);
    const QString seniorId = h.roles.at(1).id;
    QTRY_VERIFY_WITH_TIMEOUT(h.runner->roleRunning(seniorId), 10000);
    Ticket &ticket = const_cast<Ticket &>(h.runner->tickets().first());
    ticket.reviewStartedAt = QDateTime::currentDateTime().addSecs(-300);
    ticket.lastOutputAt = QDateTime::currentDateTime().addSecs(-300);
    QSignalSpy notified(h.runner.get(), &TeamRunner::notifyUser);
    h.runner->runWatchdogOnce();
    h.runner->runWatchdogOnce();
    QCoreApplication::processEvents();
    QCOMPARE(ticket.status, TicketStatus::Review);
    QVERIFY(h.runner->roleRunning(seniorId));
    bool lostReviewNotice = false;
    for (const auto &args : notified) {
      if (args.at(0).toString().contains(QStringLiteral("reviewer"), Qt::CaseInsensitive)
          || args.at(0).toString().contains(QStringLiteral("No reviewer"), Qt::CaseInsensitive))
        lostReviewNotice = true;
    }
    QVERIFY(!lostReviewNotice);
    h.runner->setPaused(true);
  }

  void pmChatDuringTicketDoesNotChangeTicketState()
  {
    Harness h;
    QByteArray script(R"PY(
import sys, json, time
args = ' '.join(sys.argv[1:])
if 'hello PM' in args:
    text = 'hello back, no actions here'
elif 'Plan this project' in args:
    text = '```json\n{"tool":"plan_tickets","tickets":[{"id":"T1","title":"Core ticket","goal":"Core work","files":[],"dependencies":[],"check":"true","owner":"Junior A"}]}\n```'
elif 'Ticket T' in args:
    time.sleep(8)
    text = '```json\n{"tool":"submit_result","status":"no_change_needed","summary":"Verified current state satisfies the ticket and check","files":[],"evidence":"check true passes"}\n```'
else:
    text = 'ok'
print(json.dumps({"type": "text", "sessionID": "s1", "part": {"type": "text", "id": "p1", "text": text}}))
print(json.dumps({"type": "step_finish", "sessionID": "s1", "part": {"tokens": {"input": 1, "output": 1}, "cost": 0}}))
)PY");
    QVERIFY(h.init(script, true));
    QString err;
    QVERIFY(h.runner->createProject(QStringLiteral("PM WS"), h.workspace.path(), QStringLiteral("Build"), &err));
    waitTickets(*h.runner, 1);
    h.runner->approveAndStart();
    const QString juniorId = QStringLiteral("junior-a");
    QTRY_VERIFY_WITH_TIMEOUT(h.runner->roleRunning(juniorId), 10000);
    const Ticket before = h.runner->tickets().first();
    QCOMPARE(before.status, TicketStatus::Working);
    h.runner->submitPmMessage(QStringLiteral("hello PM"));
    const QString pmId = QStringLiteral("pm");
    QTRY_VERIFY_WITH_TIMEOUT(!h.runner->roleRunning(pmId), 10000);
    QCoreApplication::processEvents();
    const Ticket after = h.runner->tickets().first();
    QCOMPARE(after.status, before.status);
    QCOMPARE(after.attempts, before.attempts);
    QCOMPARE(after.activity, before.activity);
    QCOMPARE(after.id, before.id);
    QVERIFY(h.runner->transcriptFor(pmId).contains(QStringLiteral("hello back")));
    QVERIFY(h.runner->transcriptFor(pmId).contains(QStringLiteral("rejected")));
    h.runner->setPaused(true);
  }

  void doneOnlyReplyGetsNudgesAndFails()
  {
    Harness h;
    QByteArray script(R"PY(
import sys, json
args = ' '.join(sys.argv[1:])
if 'Plan this project' in args:
    text = '```json\n{"tool":"plan_tickets","tickets":[{"id":"T1","title":"No evidence task","goal":"Work","files":[],"dependencies":[],"check":"true","owner":"Junior A"}]}\n```'
else:
    text = 'done'
print(json.dumps({"type": "text", "sessionID": "s1", "part": {"type": "text", "id": "p1", "text": text}}))
print(json.dumps({"type": "step_finish", "sessionID": "s1", "part": {"tokens": {"input": 1, "output": 1}, "cost": 0.01}}))
)PY");
    QVERIFY(h.init(script));
    QString err;
    QVERIFY(h.runner->createProject(QStringLiteral("Done WS"), h.workspace.path(), QStringLiteral("Work"), &err));
    waitTickets(*h.runner, 1);
    h.runner->approveAndStart();
    QTRY_VERIFY_WITH_TIMEOUT(h.runner->tickets().first().status == TicketStatus::Failed, 30000);
    const Ticket &t = h.runner->tickets().first();
    QCOMPARE(t.attempts, 3);
    QVERIFY(t.blockedReason.contains(QStringLiteral("No valid submit_result after 3 nudges")));
    QVERIFY(h.runner->activityFeed().join(QLatin1Char('\n')).contains(QStringLiteral("nudge")));
    QVERIFY(t.status != TicketStatus::Done);
  }

  void failingCheckNeverReportsSuccessAndCreatesIteration()
  {
    Harness h;
    QVERIFY(h.init(standardScript()));
    const QString accept = h.workspace.path() + QStringLiteral("/accept.sh");
    {
      QFile f(accept);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("#!/bin/sh\necho ACCEPT_FAIL_OUTPUT\nexit 1\n");
      f.close();
      QFile::setPermissions(accept, QFileDevice::ExeOwner | QFileDevice::ReadOwner);
    }
    QString err;
    QVERIFY(h.runner->createProject(QStringLiteral("Check WS"), h.workspace.path(), QStringLiteral("Build"), &err));
    waitTickets(*h.runner, 1);
    h.runner->setAcceptanceChecks({accept}, true);
    h.runner->approveAndStart();
    QTRY_VERIFY_WITH_TIMEOUT(!h.runner->stopReason().isEmpty(), 20000);
    QCOMPARE(h.runner->stage(), 1); // never finished/success
    QCOMPARE(h.runner->iteration(), 1);
    QVERIFY2(h.runner->stopReason().contains(QStringLiteral("Acceptance checks failed")),
             qPrintable(h.runner->stopReason()));
    const Ticket &t = h.runner->tickets().first();
    QCOMPARE(t.status, TicketStatus::Done);
    bool sawFailOutput = false;
    for (const QString &line : h.runner->project().checkResults) {
      if (line.contains(QStringLiteral("FAIL")) && line.contains(QStringLiteral("ACCEPT_FAIL_OUTPUT")))
        sawFailOutput = true;
    }
    QVERIFY(sawFailOutput);
    QVERIFY(h.runner->project().stopReason.contains(QStringLiteral("Acceptance checks failed")));
  }

  void restartMidRunResumesWithoutDuplicatesOrLoss()
  {
    QTemporaryDir dataDir, storeDir, workspace;
    QVERIFY(dataDir.isValid() && storeDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
    const QString fake = writeFake(dataDir, QStringLiteral("fake"), standardScript());
    QVERIFY(!fake.isEmpty());
    AppSettings live;
    live.agentEngine = QStringLiteral("local");
    live.acpHost = false;
    live.sandbox = false;
    live.opencodePath = fake;
    live.permissionRead = live.permissionWrite = live.permissionCommands = true;
    const QVector<Role> roles = teamRoles(false);

    TeamProject project;
    project.id = QStringLiteral("resume-mid");
    project.name = QStringLiteral("Resume");
    project.folder = workspace.path();
    project.prompt = QStringLiteral("Resume work");
    project.stage = 1;
    project.startedAt = QDateTime::currentDateTime().addSecs(-30);
    Ticket done;
    done.id = QStringLiteral("T1"); done.title = QStringLiteral("Already done");
    done.goal = done.title; done.check = QStringLiteral("true"); done.checkPassed = true;
    done.owner = QStringLiteral("junior-a"); done.roleId = QStringLiteral("junior-a");
    done.status = TicketStatus::Done; done.attempts = 1;
    done.createdAt = done.updatedAt = QDateTime::currentDateTime().addSecs(-60);
    Ticket waiting;
    waiting.id = QStringLiteral("T2"); waiting.title = QStringLiteral("Core ticket");
    waiting.goal = waiting.title; waiting.check = QStringLiteral("true");
    waiting.owner = QStringLiteral("junior-a"); waiting.roleId = QStringLiteral("junior-a");
    waiting.status = TicketStatus::Waiting;
    waiting.createdAt = waiting.updatedAt = QDateTime::currentDateTime().addSecs(-50);
    project.tickets = {done, waiting};
    QVERIFY(TeamProjectStore::save({project}));

    ConversationStore store(storeDir.path());
    store.load();
    ModelCatalog catalog;
    TeamRunner runner(&store, &live, &catalog, this);
    runner.syncRoles(roles);
    QVERIFY(runner.openProject(project.id));
    QTRY_VERIFY_WITH_TIMEOUT(runner.tickets().at(1).status == TicketStatus::Done, 20000);
    QCOMPARE(runner.tickets().size(), 2);
    QCOMPARE(runner.tickets().at(0).status, TicketStatus::Done);
    QCOMPARE(runner.tickets().at(0).attempts, 1);
    QVERIFY(runner.tickets().at(1).attempts >= 1);
    // No duplicate ticket ids were created by recovery.
    QSet<QString> ids;
    for (const Ticket &t : runner.tickets()) ids.insert(t.id);
    QCOMPARE(ids.size(), 2);
  }

  void noImprovementLimitStopsAfterThreeIterationsWithoutProgress()
  {
    Harness h;
    QVERIFY(h.init(standardScript(), true));
    const QString accept = h.workspace.path() + QStringLiteral("/accept.sh");
    {
      QFile f(accept);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("#!/bin/sh\necho STILL_FAILING\nexit 1\n");
      f.close();
      QFile::setPermissions(accept, QFileDevice::ExeOwner | QFileDevice::ReadOwner);
    }
    QString err;
    QVERIFY(h.runner->createProject(QStringLiteral("NoImp WS"), h.workspace.path(), QStringLiteral("Build"), &err));
    waitTickets(*h.runner, 1);
    h.runner->setAcceptanceChecks({accept}, true);
    h.runner->setLimits(20, 0.0, 0);
    h.runner->approveAndStart();
    QTRY_VERIFY_WITH_TIMEOUT(h.runner->stopReason().contains(QStringLiteral("No improvement")), 40000);
    QCOMPARE(h.runner->stage(), 1);
    QCOMPARE(h.runner->project().noImproveIterations, 3);
    QVERIFY(h.runner->iteration() >= 4);
  }

  void costAndTimeCapsStopAndCanResume()
  {
    Harness h;
    QVERIFY(h.init(standardScript()));
    QString err;
    QVERIFY(h.runner->createProject(QStringLiteral("Cost WS"), h.workspace.path(), QStringLiteral("Build"), &err));
    waitTickets(*h.runner, 1);
    h.runner->setLimits(20, 0.00001, 0);
    h.runner->approveAndStart();
    QTRY_VERIFY_WITH_TIMEOUT(h.runner->stopReason().contains(QStringLiteral("Cost cap")), 15000);
    QVERIFY2(h.runner->stopReason().contains(QStringLiteral("Cost cap")), qPrintable(h.runner->stopReason()));
    h.runner->setPaused(true);

    // Time cap: persisted project with old startedAt stops before scheduling.
    QTemporaryDir dataDir, storeDir, workspace;
    QVERIFY(dataDir.isValid() && storeDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
    const QVector<Role> roles = teamRoles(false);
    TeamProject project;
    project.id = QStringLiteral("time-cap");
    project.name = QStringLiteral("Time WS");
    project.folder = workspace.path();
    project.prompt = QStringLiteral("Time");
    project.stage = 1;
    project.timeCapMinutes = 1;
    project.startedAt = QDateTime::currentDateTime().addSecs(-3600);
    Ticket t;
    t.id = QStringLiteral("T1"); t.title = QStringLiteral("Task"); t.goal = t.title;
    t.check = QStringLiteral("true"); t.owner = QStringLiteral("junior-a");
    t.roleId = QStringLiteral("junior-a"); t.status = TicketStatus::Waiting;
    project.tickets = {t};
    QVERIFY(TeamProjectStore::save({project}));
    ConversationStore store(storeDir.path());
    store.load();
    ModelCatalog catalog;
    AppSettings live;
    live.agentEngine = QStringLiteral("local");
    live.acpHost = false;
    live.opencodePath = writeFake(dataDir, QStringLiteral("fake2"), standardScript());
    live.permissionCommands = true;
    TeamRunner runner(&store, &live, &catalog, this);
    runner.syncRoles(roles);
    QVERIFY(runner.openProject(project.id));
    QVERIFY(runner.stopReason().contains(QStringLiteral("Time cap")));
    QCOMPARE(runner.project().tickets.first().status, TicketStatus::Waiting);
  }
};

QTEST_MAIN(TeamRegressionsTest)
#include "test_team_regressions.moc"
