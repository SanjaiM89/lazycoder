#include "service/serviceclient.h"
#include "service/servicecore.h"
#include "service/servicestore.h"
#include "service/telegram.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>

using namespace lazycoder::service;


namespace {

QByteArray textSse(const QString &text)
{
  const QJsonObject chunk{{QStringLiteral("choices"),
                           QJsonArray{QJsonObject{{QStringLiteral("delta"),
                                                   QJsonObject{{QStringLiteral("content"), text}}}}}}};
  return "data: " + QJsonDocument(chunk).toJson(QJsonDocument::Compact) + "\n\n"
      + "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
      + "data: [DONE]\n\n";
}

QByteArray toolCallSse(const QString &id, const QString &name, const QJsonObject &args)
{
  const QByteArray arguments = QJsonDocument(args).toJson(QJsonDocument::Compact);
  QJsonArray calls{QJsonObject{
      {QStringLiteral("index"), 0},
      {QStringLiteral("id"), id},
      {QStringLiteral("type"), QStringLiteral("function")},
      {QStringLiteral("function"), QJsonObject{{QStringLiteral("name"), name},
                                               {QStringLiteral("arguments"), QString::fromUtf8(arguments)}}}}};
  const QJsonObject chunk{{QStringLiteral("choices"),
                           QJsonArray{QJsonObject{{QStringLiteral("delta"),
                                                   QJsonObject{{QStringLiteral("tool_calls"), calls}}}}}}};
  return "data: " + QJsonDocument(chunk).toJson(QJsonDocument::Compact) + "\n\n"
      + "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"tool_calls\"}]}\n\n"
      + "data: [DONE]\n\n";
}

// Scripted OpenAI-compatible endpoint: request N gets replies[N] (or the last one).
class ScriptedServer : public QObject {
public:
  explicit ScriptedServer(QVector<QByteArray> replies, QObject *parent = nullptr)
      : QObject(parent), replies_(std::move(replies))
  {
    connect(&server_, &QTcpServer::newConnection, this, [this] {
      while (QTcpSocket *socket = server_.nextPendingConnection()) {
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
      }
    });
  }
  bool listen() { return server_.listen(QHostAddress::LocalHost); }
  QString baseUrl() const
  {
    return QStringLiteral("http://127.0.0.1:%1/v1").arg(server_.serverPort());
  }
  int requests() const { return count_; }

private:
  void read(QTcpSocket *socket)
  {
    if (answered_.contains(socket)) { socket->readAll(); return; }
    QByteArray &buffer = buffers_[socket];
    buffer += socket->readAll();
    const int headerEnd = buffer.indexOf("\r\n\r\n");
    if (headerEnd < 0) return;
    const QByteArray lower = buffer.toLower();
    const int lengthAt = lower.indexOf("content-length:");
    if (lengthAt < 0) return;
    const int lengthEnd = buffer.indexOf("\r\n", lengthAt);
    const int bodyLength = buffer.mid(lengthAt + 15, lengthEnd - lengthAt - 15).trimmed().toInt();
    if (buffer.size() - (headerEnd + 4) < bodyLength) return;
    answered_.insert(socket);
    const QByteArray sse = replies_.value(qMin(count_, replies_.size() - 1));
    ++count_;
    socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n" + sse);
    socket->flush();
    socket->disconnectFromHost();
  }
  QTcpServer server_;
  QVector<QByteArray> replies_;
  QHash<QTcpSocket *, QByteArray> buffers_;
  QSet<QTcpSocket *> answered_;
  int count_ = 0;
};

QJsonObject waitForTask(ServiceCore &core, const QString &id, int timeoutMs = 8000)
{
  QElapsedTimer clock;
  clock.start();
  while (clock.elapsed() < timeoutMs) {
    const QJsonObject task = core.store()->task(id);
    const QString status = task.value(QStringLiteral("status")).toString();
    if (status == QStringLiteral("done") || status == QStringLiteral("failed") ||
        status == QStringLiteral("cancelled"))
      return task;
    QTest::qWait(40);
  }
  return core.store()->task(id);
}

} // namespace

class TestService : public QObject {
  Q_OBJECT
private:
  QTemporaryDir dataDir_;

  QString dbPath() const { return dataDir_.path() + QStringLiteral("/service/test.sqlite"); }

private slots:
  void initTestCase()
  {
    QVERIFY(dataDir_.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir_.path().toUtf8());
    qputenv("LAZYCODER_APPROVAL_TTL_MS", "150");
  }

  void storeTasksAndRecovery()
  {
    QTemporaryDir tmp;
    ServiceStore store(tmp.path() + QStringLiteral("/s.sqlite"));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));
    const QJsonObject created = store.createTask(
        QJsonObject{{QStringLiteral("title"), QStringLiteral("Fix tests")},
                    {QStringLiteral("prompt"), QStringLiteral("Fix the failing tests")},
                    {QStringLiteral("project"), tmp.path()}});
    QVERIFY(!created.value(QStringLiteral("id")).toString().isEmpty());
    QCOMPARE(created.value(QStringLiteral("status")).toString(), QStringLiteral("queued"));
    const QString id = created.value(QStringLiteral("id")).toString();
    QCOMPARE(store.task(id).value(QStringLiteral("title")).toString(), QStringLiteral("Fix tests"));
    QVERIFY(store.updateTask(id, QJsonObject{{QStringLiteral("status"), QStringLiteral("running")}}));
    QCOMPARE(store.recoverInterrupted(), 1);
    QCOMPARE(store.task(id).value(QStringLiteral("status")).toString(), QStringLiteral("paused"));
    QVERIFY(!store.tasks(QStringLiteral("inbox")).isEmpty());
  }

  void approvalsFirstAnswerWinsAndExpire()
  {
    QTemporaryDir tmp;
    ServiceStore store(tmp.path() + QStringLiteral("/a.sqlite"));
    QVERIFY(store.open());
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QJsonObject first = store.addApproval(
        QJsonObject{{QStringLiteral("id"), QStringLiteral("ap-1")},
                    {QStringLiteral("kind"), QStringLiteral("command")},
                    {QStringLiteral("description"), QStringLiteral("npm install")},
                    {QStringLiteral("created_at"), double(now)},
                    {QStringLiteral("expires_at"), double(now + 60000)}});
    QCOMPARE(first.value(QStringLiteral("status")).toString(), QStringLiteral("pending"));
    QVERIFY(store.decideApproval(QStringLiteral("ap-1"), QStringLiteral("approved"),
                                 QStringLiteral("desktop"), now));
    // Second answer loses.
    QVERIFY(!store.decideApproval(QStringLiteral("ap-1"), QStringLiteral("denied"),
                                  QStringLiteral("telegram"), now + 1));
    QCOMPARE(store.approval(QStringLiteral("ap-1")).value(QStringLiteral("status")).toString(),
             QStringLiteral("approved"));

    store.addApproval(QJsonObject{{QStringLiteral("id"), QStringLiteral("ap-2")},
                                  {QStringLiteral("kind"), QStringLiteral("write")},
                                  {QStringLiteral("created_at"), double(now)},
                                  {QStringLiteral("expires_at"), double(now - 1)}});
    QCOMPARE(store.expireApprovals(now), 1);
    const QJsonObject expired = store.approval(QStringLiteral("ap-2"));
    QCOMPARE(expired.value(QStringLiteral("status")).toString(), QStringLiteral("denied"));
    QCOMPARE(expired.value(QStringLiteral("decided_by")).toString(), QStringLiteral("expired"));
  }

  void scheduleExpressions()
  {
    const QDateTime base(QDate(2026, 12, 28), QTime(10, 30));
    const qint64 now = base.toMSecsSinceEpoch();
    QCOMPARE(computeNextRun(QStringLiteral("manual"), now), 0);
    QCOMPARE(computeNextRun(QStringLiteral("every 5 minutes"), now), now + 5 * 60 * 1000);
    const qint64 hourly = computeNextRun(QStringLiteral("hourly"), now);
    QCOMPARE(QDateTime::fromMSecsSinceEpoch(hourly).time(), QTime(11, 0));
    const qint64 daily = computeNextRun(QStringLiteral("daily"), now);
    QCOMPARE(QDateTime::fromMSecsSinceEpoch(daily).time(), QTime(2, 0));
    QCOMPARE(QDateTime::fromMSecsSinceEpoch(daily).date(), base.date().addDays(1));
    const qint64 weekly = computeNextRun(QStringLiteral("weekly"), now);
    QCOMPARE(QDateTime::fromMSecsSinceEpoch(weekly).date().dayOfWeek(), 1);
  }

  void missedScheduleRunsOnceAfterRestart()
  {
    QTemporaryDir tmp;
    qputenv("LAZYCODER_USER_DATA", tmp.path().toUtf8());
    ServiceCore core(tmp.path() + QStringLiteral("/core.sqlite"));
    QString error;
    QVERIFY2(core.start(&error), qPrintable(error));
    const QJsonObject result = core.handleOp(
        QStringLiteral("schedule_save"),
        QJsonObject{{QStringLiteral("name"), QStringLiteral("Nightly tests")},
                    {QStringLiteral("prompt"), QStringLiteral("Run the test suite")},
                    {QStringLiteral("project"), tmp.path()},
                    {QStringLiteral("schedule"), QStringLiteral("every 5 minutes")},
                    {QStringLiteral("enabled"), 1}});
    QVERIFY(result.value(QStringLiteral("ok")).toBool());
    const QString id = result.value(QStringLiteral("schedule")).toObject()
                           .value(QStringLiteral("id")).toString();
    // Pretend the service was closed for a day: three periods were missed.
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    core.store()->updateSchedule(id, QJsonObject{{QStringLiteral("next_run"), double(now - 3 * 86400000LL)}});
    const int before = core.store()->tasks(QStringLiteral("all")).size();
    core.tickSchedules(now);
    const int afterFirst = core.store()->tasks(QStringLiteral("all")).size();
    QCOMPARE(afterFirst, before + 1); // missed runs happen at most once
    core.tickSchedules(now);
    QCOMPARE(core.store()->tasks(QStringLiteral("all")).size(), before + 1);
    core.stopAll();
    core.stop();
  }

  void factsAgentsAndSkillSuggestions()
  {
    QTemporaryDir tmp;
    qputenv("LAZYCODER_USER_DATA", tmp.path().toUtf8());
    ServiceCore core(tmp.path() + QStringLiteral("/c.sqlite"));
    QVERIFY(core.start());
    QJsonObject fact = core.handleOp(QStringLiteral("fact_save"),
                                     QJsonObject{{QStringLiteral("project"), tmp.path()},
                                                 {QStringLiteral("text"), QStringLiteral("Tests run with ctest")},
                                                 {QStringLiteral("source"), QStringLiteral("agent")}});
    QVERIFY(fact.value(QStringLiteral("ok")).toBool());
    const QString factId = fact.value(QStringLiteral("fact")).toObject()
                               .value(QStringLiteral("id")).toString();
    const QJsonObject listed = core.handleOp(QStringLiteral("fact_list"),
                                             QJsonObject{{QStringLiteral("project"), tmp.path()}});
    QCOMPARE(listed.value(QStringLiteral("facts")).toArray().size(), 1);
    QVERIFY(core.handleOp(QStringLiteral("fact_delete"), QJsonObject{{QStringLiteral("id"), factId}})
                .value(QStringLiteral("ok")).toBool());

    const QJsonObject agent = core.handleOp(
        QStringLiteral("agent_save"),
        QJsonObject{{QStringLiteral("name"), QStringLiteral("Reviewer")},
                    {QStringLiteral("instructions"), QStringLiteral("Review carefully")},
                    {QStringLiteral("tools"), QStringLiteral("read")}});
    QVERIFY(agent.value(QStringLiteral("ok")).toBool());
    const QJsonObject agents = core.handleOp(QStringLiteral("agent_list"), {});
    QCOMPARE(agents.value(QStringLiteral("agents")).toArray().size(), 1);

    core.handleOp(QStringLiteral("project_check_set"),
                  QJsonObject{{QStringLiteral("root"), tmp.path()},
                              {QStringLiteral("command"), QStringLiteral("ctest")}});
    QCOMPARE(core.handleOp(QStringLiteral("project_check_get"),
                           QJsonObject{{QStringLiteral("root"), tmp.path()}})
                 .value(QStringLiteral("check_command")).toString(),
             QStringLiteral("ctest"));

    const QJsonObject suggestion = core.store()->addSkillSuggestion(
        QJsonObject{{QStringLiteral("task_id"), QStringLiteral("task-1")},
                    {QStringLiteral("title"), QStringLiteral("Run tests and fix")},
                    {QStringLiteral("body"), QStringLiteral("1. Run ctest\n2. Fix failures")}});
    const QString suggestionId = suggestion.value(QStringLiteral("id")).toString();
    const QJsonObject accepted = core.handleOp(
        QStringLiteral("skill_suggestion_decide"),
        QJsonObject{{QStringLiteral("id"), suggestionId}, {QStringLiteral("accept"), true}});
    QVERIFY(accepted.value(QStringLiteral("ok")).toBool());
    QVERIFY(QFile::exists(accepted.value(QStringLiteral("path")).toString()));
    core.stop();
  }

  void telegramPairingCommandsAndApproval()
  {
    QTemporaryDir tmp;
    qputenv("LAZYCODER_USER_DATA", tmp.path().toUtf8());
    ServiceStore store(tmp.path() + QStringLiteral("/tg.sqlite"));
    QVERIFY(store.open());
    TelegramConnector connector(&store);
    connector.setToken(QStringLiteral("123:TEST")); // saved in the temp profile's secret storage
    QVERIFY(connector.configured());

    int runs = 0;
    QString lastPrompt;
    connector.onRunTask = [&](const QString &prompt, const QString &, const QString &) {
      ++runs;
      lastPrompt = prompt;
      return QJsonObject{{QStringLiteral("ok"), true},
                         {QStringLiteral("task"), QJsonObject{{QStringLiteral("id"), QStringLiteral("task-abcd1234")}}}};
    };
    connector.onStatusText = [] { return QStringLiteral("No tasks yet."); };
    connector.onProjectsText = [] { return QStringLiteral("/tmp/project"); };
    connector.onStopAll = [] { return QStringLiteral("Stopped all tasks."); };
    QString approvedId;
    bool approved = false;
    connector.onApproval = [&](const QString &id, bool value, const QString &) {
      approvedId = id;
      approved = value;
      return true;
    };

    const QString code = connector.generatePairingCode();
    QCOMPARE(code.size(), 6);
    QVERIFY(!connector.chatAllowed(QStringLiteral("555")));
    QVERIFY(connector.pairWithCode(QStringLiteral("000000"), QStringLiteral("555"), QStringLiteral("@x")) == false);
    QVERIFY(connector.pairWithCode(code, QStringLiteral("555"), QStringLiteral("@x")));
    QVERIFY(connector.chatAllowed(QStringLiteral("555")));
    QVERIFY(connector.status().value(QStringLiteral("chats")).toArray().size() == 1);

    QVERIFY(connector.handleMessage(QStringLiteral("555"), QStringLiteral("/help")).contains(QStringLiteral("/run")));
    const QString started = connector.handleMessage(QStringLiteral("555"), QStringLiteral("/run fix the login test"));
    QVERIFY(started.contains(QStringLiteral("Task #")));
    QCOMPARE(runs, 1);
    QCOMPARE(lastPrompt, QStringLiteral("fix the login test"));
    QCOMPARE(connector.handleMessage(QStringLiteral("555"), QStringLiteral("/status")), QStringLiteral("No tasks yet."));
    QCOMPARE(connector.handleMessage(QStringLiteral("555"), QStringLiteral("/projects")), QStringLiteral("/tmp/project"));
    QCOMPARE(connector.handleMessage(QStringLiteral("555"), QStringLiteral("/stop")), QStringLiteral("Stopped all tasks."));
    connector.handleMessage(QStringLiteral("555"), QStringLiteral("/approve ap-9"));
    QCOMPARE(approvedId, QStringLiteral("ap-9"));
    QVERIFY(approved);

    // Unpaired update is ignored; pairing with an expired code fails.
    connector.processUpdate(QJsonObject{
        {QStringLiteral("message"), QJsonObject{{QStringLiteral("chat"), QJsonObject{{QStringLiteral("id"), 777}}},
                                                {QStringLiteral("text"), QStringLiteral("hello")}}}});
    QCOMPARE(runs, 1);
    store.setMeta(QStringLiteral("telegram_pair_code"), QStringLiteral("111111"));
    store.setMeta(QStringLiteral("telegram_pair_expires"), QStringLiteral("1"));
    QVERIFY(!connector.pairWithCode(QStringLiteral("111111"), QStringLiteral("888"), QStringLiteral("@y")));
    QVERIFY(connector.removeChat(QStringLiteral("555")));
  }


  void backgroundTaskPausesForApprovalAndPassesCheck()
  {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString workspace = tmp.path() + QStringLiteral("/project");
    QDir().mkpath(workspace);
    qputenv("LAZYCODER_USER_DATA", (tmp.path() + QStringLiteral("/profile")).toUtf8());
    ScriptedServer server({toolCallSse(QStringLiteral("call_write_1"), QStringLiteral("write_file"),
                                       QJsonObject{{QStringLiteral("path"), QStringLiteral("hello.txt")},
                                                   {QStringLiteral("content"), QStringLiteral("ok\n")}}),
                           textSse(QStringLiteral("Created hello.txt"))});
    QVERIFY(server.listen());
    const QJsonObject settings{
        {QStringLiteral("agentEngine"), QStringLiteral("local")},
        {QStringLiteral("baseUrl"), server.baseUrl()},
        {QStringLiteral("model"), QStringLiteral("test-model")},
        {QStringLiteral("permissionRead"), true},
        {QStringLiteral("permissionWrite"), false},
        {QStringLiteral("permissionCommands"), false},
        {QStringLiteral("lastWorkspace"), workspace}};
    QDir().mkpath(qEnvironmentVariable("LAZYCODER_USER_DATA"));
    QFile settingsFile(QString::fromUtf8(qgetenv("LAZYCODER_USER_DATA")) + QStringLiteral("/settings.json"));
    QVERIFY(settingsFile.open(QIODevice::WriteOnly));
    settingsFile.write(QJsonDocument(settings).toJson());
    settingsFile.close();

    ServiceCore core(tmp.path() + QStringLiteral("/e2e.sqlite"));
    QString error;
    QVERIFY2(core.start(&error), qPrintable(error));
    QJsonObject result = core.runTask(QJsonObject{
        {QStringLiteral("prompt"), QStringLiteral("Create hello.txt")},
        {QStringLiteral("project"), workspace},
        {QStringLiteral("check_command"), QStringLiteral("test -f hello.txt && grep -q ok hello.txt")}});
    QVERIFY(result.value(QStringLiteral("ok")).toBool());
    const QString taskId = result.value(QStringLiteral("task")).toObject()
                               .value(QStringLiteral("id")).toString();

    // The write tool is gated: the task pauses and a pending approval appears.
    QElapsedTimer clock;
    clock.start();
    while (core.store()->approvals(QStringLiteral("pending")).isEmpty() && clock.elapsed() < 6000)
      QTest::qWait(40);
    const QVector<QJsonObject> pending = core.store()->approvals(QStringLiteral("pending"));
    QCOMPARE(pending.size(), 1);
    QCOMPARE(core.store()->task(taskId).value(QStringLiteral("status")).toString(),
             QStringLiteral("waiting_approval"));
    const QString approvalId = pending.first().value(QStringLiteral("id")).toString();

    // First answer wins; a second client answer is rejected.
    QVERIFY(core.answerApproval(approvalId, true, QStringLiteral("terminal")));
    QVERIFY(!core.answerApproval(approvalId, false, QStringLiteral("desktop")));

    const QJsonObject finished = waitForTask(core, taskId, 10000);
    QCOMPARE(finished.value(QStringLiteral("status")).toString(), QStringLiteral("done"));
    QCOMPARE(finished.value(QStringLiteral("verified")).toInt(), 1);
    QCOMPARE(finished.value(QStringLiteral("attempts")).toInt(), 0);
    QVERIFY(QFile::exists(workspace + QStringLiteral("/hello.txt")));
    core.stop();
  }

  void failingCheckEndsFailedAfterThreeRepairAttempts()
  {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString workspace = tmp.path() + QStringLiteral("/project");
    QDir().mkpath(workspace);
    qputenv("LAZYCODER_USER_DATA", (tmp.path() + QStringLiteral("/profile")).toUtf8());
    // The model always replies with plain text; the check always fails.
    ScriptedServer server({textSse(QStringLiteral("I tried my best")), textSse(QStringLiteral("Still done")),
                           textSse(QStringLiteral("Final answer")), textSse(QStringLiteral("Extra"))});
    QVERIFY(server.listen());
    const QJsonObject settings{
        {QStringLiteral("agentEngine"), QStringLiteral("local")},
        {QStringLiteral("baseUrl"), server.baseUrl()},
        {QStringLiteral("model"), QStringLiteral("test-model")},
        {QStringLiteral("lastWorkspace"), workspace}};
    QDir().mkpath(qEnvironmentVariable("LAZYCODER_USER_DATA"));
    QFile settingsFile(QString::fromUtf8(qgetenv("LAZYCODER_USER_DATA")) + QStringLiteral("/settings.json"));
    QVERIFY(settingsFile.open(QIODevice::WriteOnly));
    settingsFile.write(QJsonDocument(settings).toJson());
    settingsFile.close();

    ServiceCore core(tmp.path() + QStringLiteral("/fail.sqlite"));
    QVERIFY(core.start());
    const QJsonObject result = core.runTask(QJsonObject{
        {QStringLiteral("prompt"), QStringLiteral("Fix the failing test")},
        {QStringLiteral("project"), workspace},
        {QStringLiteral("check_command"), QStringLiteral("exit 1")}});
    const QString taskId = result.value(QStringLiteral("task")).toObject()
                               .value(QStringLiteral("id")).toString();
    const QJsonObject finished = waitForTask(core, taskId, 15000);
    QCOMPARE(finished.value(QStringLiteral("status")).toString(), QStringLiteral("failed"));
    QCOMPARE(finished.value(QStringLiteral("attempts")).toInt(), 3);
    QVERIFY(finished.value(QStringLiteral("error")).toString().contains(QStringLiteral("repair")));
    QCOMPARE(server.requests(), 4); // initial turn + 3 repair turns
    core.stop();
  }

  void taskWithoutCheckCommandIsUnverified()
  {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString workspace = tmp.path() + QStringLiteral("/project");
    QDir().mkpath(workspace);
    qputenv("LAZYCODER_USER_DATA", (tmp.path() + QStringLiteral("/profile")).toUtf8());
    ScriptedServer server({textSse(QStringLiteral("All done"))});
    QVERIFY(server.listen());
    QDir().mkpath(qEnvironmentVariable("LAZYCODER_USER_DATA"));
    QFile settingsFile(QString::fromUtf8(qgetenv("LAZYCODER_USER_DATA")) + QStringLiteral("/settings.json"));
    QVERIFY(settingsFile.open(QIODevice::WriteOnly));
    settingsFile.write(QJsonDocument(QJsonObject{
        {QStringLiteral("agentEngine"), QStringLiteral("local")},
        {QStringLiteral("baseUrl"), server.baseUrl()},
        {QStringLiteral("model"), QStringLiteral("test-model")},
        {QStringLiteral("lastWorkspace"), workspace}}).toJson());
    settingsFile.close();
    ServiceCore core(tmp.path() + QStringLiteral("/unverified.sqlite"));
    QVERIFY(core.start());
    const QJsonObject result = core.runTask(QJsonObject{
        {QStringLiteral("prompt"), QStringLiteral("Say hi")}, {QStringLiteral("project"), workspace}});
    const QString taskId = result.value(QStringLiteral("task")).toObject()
                               .value(QStringLiteral("id")).toString();
    const QJsonObject finished = waitForTask(core, taskId, 8000);
    QCOMPARE(finished.value(QStringLiteral("status")).toString(), QStringLiteral("done"));
    QCOMPARE(finished.value(QStringLiteral("verified")).toInt(), 0);
    QCOMPARE(finished.value(QStringLiteral("result")).toString(), QStringLiteral("All done"));
    core.stop();
  }

  void ipcStatusAndEvents()
  {
    QTemporaryDir tmp;
    qputenv("LAZYCODER_USER_DATA", tmp.path().toUtf8());
    ServiceCore core(tmp.path() + QStringLiteral("/ipc.sqlite"));
    QVERIFY(core.start());
    ServiceClient client;
    QSignalSpy connectedSpy(&client, &ServiceClient::connectedChanged);
    QSignalSpy eventSpy(&client, &ServiceClient::eventReceived);
    client.connectAsync();
    QTRY_VERIFY_WITH_TIMEOUT(client.isConnected(), 3000);
    bool ok = false;
    const QJsonObject status = client.requestSync(QStringLiteral("status"), {}, 3000, &ok);
    QVERIFY(ok);
    QVERIFY(status.value(QStringLiteral("result")).toObject().contains(QStringLiteral("version")));

    const QJsonObject saved = client.requestSync(
        QStringLiteral("schedule_save"),
        QJsonObject{{QStringLiteral("name"), QStringLiteral("Manual")},
                    {QStringLiteral("prompt"), QStringLiteral("hello")},
                    {QStringLiteral("schedule"), QStringLiteral("manual")}},
        3000, &ok);
    QVERIFY(ok);
    QTRY_VERIFY_WITH_TIMEOUT(eventSpy.count() >= 1, 2000);
    Q_UNUSED(saved);
    client.disconnectFromService();
    core.stop();
  }
};

QTEST_GUILESS_MAIN(TestService)
#include "test_service.moc"
