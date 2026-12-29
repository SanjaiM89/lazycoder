#include "service/botconnectors.h"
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
#include <algorithm>
#include <QUrl>
#include <QUrlQuery>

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

struct RecordedHttpRequest {
  QByteArray method;
  QByteArray target;
  QByteArray authorization;
  QByteArray body;
};

// Tiny scripted HTTP stub for Slack/Discord/Arattai connectors. All requests
// are handled on the test's event loop; responses are JSON.
class MockBotHttpServer : public QObject {
public:
  struct Reply {
    int status = 200;
    QByteArray body = "{}";
  };

  explicit MockBotHttpServer(QObject *parent = nullptr) : QObject(parent)
  {
    connect(&server_, &QTcpServer::newConnection, this, [this] {
      while (QTcpSocket *socket = server_.nextPendingConnection()) {
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
          buffers_.remove(socket);
          answered_.remove(socket);
          socket->deleteLater();
        });
      }
    });
  }

  bool listen() { return server_.listen(QHostAddress::LocalHost); }
  QString baseUrl() const { return QStringLiteral("http://127.0.0.1:%1").arg(server_.serverPort()); }

  std::function<Reply(const QByteArray &method, const QByteArray &target,
                      const QByteArray &authorization, const QByteArray &body)> handler;
  QVector<RecordedHttpRequest> requests;

private:
  void read(QTcpSocket *socket)
  {
    if (answered_.contains(socket)) {
      socket->readAll();
      return;
    }
    QByteArray &buffer = buffers_[socket];
    buffer += socket->readAll();
    const int headerEnd = buffer.indexOf("\r\n\r\n");
    if (headerEnd < 0) return;
    const QByteArray head = buffer.left(headerEnd);
    const QList<QByteArray> lines = head.split('\n');
    if (lines.isEmpty()) return;
    const QList<QByteArray> requestLine = lines.first().trimmed().split(' ');
    if (requestLine.size() < 2) return;
    int contentLength = 0;
    QByteArray authorization;
    for (int i = 1; i < lines.size(); ++i) {
      const QByteArray line = lines.at(i).trimmed();
      const int colon = line.indexOf(':');
      if (colon <= 0) continue;
      const QByteArray name = line.left(colon).trimmed().toLower();
      const QByteArray value = line.mid(colon + 1).trimmed();
      if (name == "content-length") contentLength = value.toInt();
      else if (name == "authorization") authorization = value;
    }
    const int bodyStart = headerEnd + 4;
    if (buffer.size() - bodyStart < contentLength) return;
    const QByteArray body = buffer.mid(bodyStart, contentLength);
    answered_.insert(socket);
    RecordedHttpRequest recorded{requestLine.at(0), requestLine.at(1), authorization, body};
    requests.append(recorded);
    Reply reply;
    if (handler) reply = handler(recorded.method, recorded.target, recorded.authorization, recorded.body);
    const QByteArray statusText = reply.status == 200 ? "OK" : "Error";
    const QByteArray response = "HTTP/1.1 " + QByteArray::number(reply.status) + " " + statusText
        + "\r\nContent-Type: application/json\r\nContent-Length: "
        + QByteArray::number(reply.body.size()) + "\r\nConnection: close\r\n\r\n" + reply.body;
    socket->write(response);
    socket->flush();
    socket->disconnectFromHost();
  }

  QTcpServer server_;
  QHash<QTcpSocket *, QByteArray> buffers_;
  QSet<QTcpSocket *> answered_;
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


  void slackBotPollsRepliesAndRunsCommands()
  {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    qputenv("LAZYCODER_USER_DATA", tmp.path().toUtf8());
    MockBotHttpServer server;
    int historyCalls = 0;
    QVector<QJsonObject> posted;
    server.handler = [&](const QByteArray &method, const QByteArray &target,
                         const QByteArray &, const QByteArray &body) -> MockBotHttpServer::Reply {
      if (method == "GET" && target.startsWith("/conversations.history")) {
        ++historyCalls;
        if (historyCalls == 1)
          return {200, R"({"ok":true,"messages":[{"ts":"100.0","text":"old"}]})"};
        return {200, R"({"ok":true,"messages":[{"ts":"101.0","text":"<@U1> /run fix the build"},{"ts":"100.0","text":"old"}]})"};
      }
      if (method == "POST" && target.startsWith("/chat.postMessage")) {
        posted.append(QJsonDocument::fromJson(body).object());
        return {200, R"({"ok":true,"ts":"101.1"})"};
      }
      return {404, R"({"ok":false,"error":"not_found"})"};
    };
    QVERIFY(server.listen());
    qputenv("LAZYCODER_SLACK_API_URL", server.baseUrl().toUtf8());
    qputenv("LAZYCODER_SLACK_POLL_MS", "50");

    ServiceStore store(tmp.path() + QStringLiteral("/slack.sqlite"));
    QVERIFY(store.open());
    SlackConnector connector(&store);
    QVERIFY(!connector.configured());
    connector.setToken(QStringLiteral("xoxb-test"));
    connector.setChannels({QStringLiteral("C1")});
    QVERIFY(connector.configured());
    QCOMPARE(connector.channels(), QStringList{QStringLiteral("C1")});
    QVERIFY(connector.status().value(QStringLiteral("configured")).toBool());

    int runs = 0;
    QString lastPrompt, lastProject, lastOrigin;
    connector.hooks.onRunTask = [&](const QString &prompt, const QString &project, const QString &origin) {
      ++runs;
      lastPrompt = prompt;
      lastProject = project;
      lastOrigin = origin;
      return QJsonObject{{QStringLiteral("ok"), true},
                         {QStringLiteral("task"), QJsonObject{{QStringLiteral("id"), QStringLiteral("task-abcd")}}}};
    };
    connector.hooks.onStatusText = [] { return QStringLiteral("No tasks yet."); };
    connector.hooks.onProjectsText = [] { return QStringLiteral("/tmp/slack-project"); };
    connector.hooks.onStopAll = [] { return QStringLiteral("Stopped 1 task."); };
    QString approvedId;
    bool approved = false;
    connector.hooks.onApproval = [&](const QString &id, bool value, const QString &) {
      approvedId = id;
      approved = value;
      return true;
    };

    store.setMeta(QStringLiteral("last_project"), QStringLiteral("/tmp/default"));
    connector.start();
    QVERIFY(connector.status().value(QStringLiteral("running")).toBool());
    QTRY_VERIFY_WITH_TIMEOUT(!posted.isEmpty(), 4000);
    QCOMPARE(runs, 1);
    QCOMPARE(lastPrompt, QStringLiteral("fix the build"));
    QCOMPARE(lastOrigin, QStringLiteral("slack"));
    QCOMPARE(lastProject, QStringLiteral("/tmp/default"));
    QVERIFY(posted.first().value(QStringLiteral("text")).toString().contains(QStringLiteral("abcd")));
    QCOMPARE(posted.first().value(QStringLiteral("channel")).toString(), QStringLiteral("C1"));
    QCOMPARE(store.meta(QStringLiteral("slack_last_C1")), QStringLiteral("101.0"));
    bool sawBearer = false;
    for (const RecordedHttpRequest &req : server.requests) {
      if (req.authorization == "Bearer xoxb-test") sawBearer = true;
    }
    QVERIFY(sawBearer);

    // Already-processed history must not trigger duplicate runs.
    QTest::qWait(180);
    QCOMPARE(runs, 1);

    QCOMPARE(connector.handleMessage(QStringLiteral("C1"), QStringLiteral("/status")),
             QStringLiteral("No tasks yet."));
    QCOMPARE(connector.handleMessage(QStringLiteral("C1"), QStringLiteral("/projects")),
             QStringLiteral("/tmp/slack-project"));
    QCOMPARE(connector.handleMessage(QStringLiteral("C1"), QStringLiteral("/stop")),
             QStringLiteral("Stopped 1 task."));
    QCOMPARE(connector.handleMessage(QStringLiteral("C1"), QStringLiteral("/approve ap-7")),
             QStringLiteral("Approved."));
    QCOMPARE(approvedId, QStringLiteral("ap-7"));
    QVERIFY(approved);
    QCOMPARE(connector.handleMessage(QStringLiteral("C1"), QStringLiteral("/deny ap-8")),
             QStringLiteral("Denied."));
    QCOMPARE(approvedId, QStringLiteral("ap-8"));
    QVERIFY(!approved);
    QVERIFY(connector.handleMessage(QStringLiteral("C1"), QStringLiteral("/help"))
                .contains(QStringLiteral("/run")));
    QVERIFY(connector.handleMessage(QStringLiteral("C1"), QStringLiteral("/nope"))
                .contains(QStringLiteral("Unknown command")));
    QVERIFY(connector.handleMessage(QStringLiteral("C1"), QStringLiteral("plain prompt"))
                .contains(QStringLiteral("Task #")));
    QCOMPARE(runs, 2);
    QCOMPARE(lastPrompt, QStringLiteral("plain prompt"));

    QString error;
    QVERIFY(connector.sendTestMessage(&error));
    QTRY_VERIFY_WITH_TIMEOUT(posted.size() >= 2, 3000);
    QCOMPARE(posted.last().value(QStringLiteral("text")).toString(),
             QStringLiteral("LazyCoder is connected to Slack."));
    QTRY_VERIFY_WITH_TIMEOUT(connector.status().value(QStringLiteral("last_send_ok")).toBool(), 3000);
    connector.stop();
    connector.clearConfig();
    QVERIFY(!connector.configured());
    QVERIFY(connector.channels().isEmpty());
    qunsetenv("LAZYCODER_SLACK_API_URL");
    qunsetenv("LAZYCODER_SLACK_POLL_MS");
  }

  void discordBotPollsRepliesAndRunsCommands()
  {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    qputenv("LAZYCODER_USER_DATA", tmp.path().toUtf8());
    MockBotHttpServer server;
    QVector<QJsonObject> posted;
    server.handler = [&](const QByteArray &method, const QByteArray &target,
                         const QByteArray &, const QByteArray &body) -> MockBotHttpServer::Reply {
      if (method == "GET" && target.startsWith("/channels/D1/messages")) {
        if (target.contains("after=1000"))
          return {200, R"([{"id":"1001","content":"<@123> /run ship discord","author":{"bot":false}},{"id":"1002","content":"bot echo","author":{"bot":true}}])"};
        return {200, R"([{"id":"1000","content":"old","author":{"bot":false}},{"id":"999","content":"older","author":{"bot":false}}])"};
      }
      if (method == "POST" && target.startsWith("/channels/D1/messages")) {
        posted.append(QJsonDocument::fromJson(body).object());
        return {200, R"({"id":"1003"})"};
      }
      return {404, R"({"message":"not found"})"};
    };
    QVERIFY(server.listen());
    qputenv("LAZYCODER_DISCORD_API_URL", server.baseUrl().toUtf8());
    qputenv("LAZYCODER_DISCORD_POLL_MS", "50");

    ServiceStore store(tmp.path() + QStringLiteral("/discord.sqlite"));
    QVERIFY(store.open());
    DiscordConnector connector(&store);
    connector.setToken(QStringLiteral("discord-secret"));
    connector.setChannels({QStringLiteral("D1")});
    QVERIFY(connector.configured());

    int runs = 0;
    QString lastPrompt, lastOrigin;
    connector.hooks.onRunTask = [&](const QString &prompt, const QString &, const QString &origin) {
      ++runs;
      lastPrompt = prompt;
      lastOrigin = origin;
      return QJsonObject{{QStringLiteral("ok"), true},
                         {QStringLiteral("task"), QJsonObject{{QStringLiteral("id"), QStringLiteral("task-1234")}}}};
    };
    connector.hooks.onStatusText = [] { return QStringLiteral("Discord status"); };
    connector.start();
    QTRY_VERIFY_WITH_TIMEOUT(!posted.isEmpty(), 4000);
    QCOMPARE(runs, 1);
    QCOMPARE(lastPrompt, QStringLiteral("ship discord"));
    QCOMPARE(lastOrigin, QStringLiteral("discord"));
    QCOMPARE(posted.first().value(QStringLiteral("content")).toString(),
             QStringLiteral("Task #1234 started."));
    QCOMPARE(store.meta(QStringLiteral("discord_last_D1")), QStringLiteral("1002"));
    bool sawBotAuth = false;
    for (const RecordedHttpRequest &req : server.requests) {
      if (req.authorization == "Bot discord-secret") sawBotAuth = true;
    }
    QVERIFY(sawBotAuth);
    QTest::qWait(180);
    QCOMPARE(runs, 1);
    QCOMPARE(connector.handleMessage(QStringLiteral("D1"), QStringLiteral("/status")),
             QStringLiteral("Discord status"));
    QVERIFY(connector.handleMessage(QStringLiteral("D1"), QStringLiteral("/run another"))
                .contains(QStringLiteral("Task #")));
    QCOMPARE(runs, 2);

    QString error;
    QVERIFY(connector.sendTestMessage(&error));
    QTRY_VERIFY_WITH_TIMEOUT(posted.size() >= 2, 3000);
    QCOMPARE(posted.last().value(QStringLiteral("content")).toString(),
             QStringLiteral("LazyCoder is connected to Discord."));
    QTRY_VERIFY_WITH_TIMEOUT(connector.status().value(QStringLiteral("last_send_ok")).toBool(), 3000);
    connector.stop();
    connector.clearConfig();
    QVERIFY(!connector.configured());
    qunsetenv("LAZYCODER_DISCORD_API_URL");
    qunsetenv("LAZYCODER_DISCORD_POLL_MS");
  }

  void arattaiBotRefreshesTokenAndBroadcasts()
  {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    qputenv("LAZYCODER_USER_DATA", tmp.path().toUtf8());
    MockBotHttpServer server;
    int tokenRequests = 0;
    QVector<QPair<QString, QString>> posted;
    server.handler = [&](const QByteArray &method, const QByteArray &target,
                         const QByteArray &auth, const QByteArray &body) -> MockBotHttpServer::Reply {
      if (method == "POST" && target.startsWith("/oauth/token")) {
        ++tokenRequests;
        if (!target.contains("client_id=client-id") || !target.contains("grant_type=client_credentials"))
          return {400, R"({"error":"bad_request"})"};
        return {200, R"({"access_token":"arattai-token","expires_in":3600})"};
      }
      if (method == "POST" && target.startsWith("/channels/")) {
        const QByteArray encoded = target.mid(10);
        const int slash = encoded.indexOf('/');
        const QString channel = QUrl::fromPercentEncoding(encoded.left(slash));
        const QJsonObject obj = QJsonDocument::fromJson(body).object();
        posted.append({channel, obj.value(QStringLiteral("text")).toString()});
        if (auth != "Bearer arattai-token" && auth != "Bearer direct-token")
          return {401, R"({"error":"unauthorized"})"};
        return {200, R"({"id":"msg-1"})"};
      }
      return {404, R"({"error":"not_found"})"};
    };
    QVERIFY(server.listen());
    qputenv("LAZYCODER_ARATTAI_API_URL", server.baseUrl().toUtf8());
    qputenv("LAZYCODER_ARATTAI_TOKEN_URL", (server.baseUrl() + QStringLiteral("/oauth/token")).toUtf8());

    ServiceStore store(tmp.path() + QStringLiteral("/arattai.sqlite"));
    QVERIFY(store.open());
    ArattaiConnector connector(&store);
    QVERIFY(!connector.configured());
    connector.setClientCredentials(QStringLiteral("client-id"), QStringLiteral("client-secret"));
    connector.setChannels({QStringLiteral("CT_1"), QStringLiteral("design")});
    QVERIFY(connector.configured());
    QVERIFY(connector.status().value(QStringLiteral("has_client_credentials")).toBool());
    QCOMPARE(connector.status().value(QStringLiteral("mode")).toString(), QStringLiteral("broadcast"));
    connector.start();
    QVERIFY(connector.status().value(QStringLiteral("running")).toBool());

    QString error;
    QVERIFY(connector.sendTestMessage(&error));
    QTRY_VERIFY_WITH_TIMEOUT(posted.size() >= 2, 4000);
    QCOMPARE(tokenRequests, 1);
    QCOMPARE(posted.at(0).first, QStringLiteral("CT_1"));
    QCOMPARE(posted.at(1).first, QStringLiteral("design"));
    QCOMPARE(posted.at(0).second, QStringLiteral("LazyCoder is connected to Arattai."));
    QTRY_VERIFY_WITH_TIMEOUT(connector.status().value(QStringLiteral("last_send_ok")).toBool(), 3000);
    QVERIFY(connector.status().value(QStringLiteral("last_error")).toString().isEmpty());

    // A directly supplied access token skips the OAuth exchange.
    connector.clearConfig();
    QVERIFY(!connector.configured());
    connector.setAccessToken(QStringLiteral("direct-token"));
    connector.setChannels({QStringLiteral("CT_2")});
    QVERIFY(connector.configured());
    connector.sendMessage(QStringLiteral("CT_2"), QStringLiteral("direct broadcast"));
    QTRY_VERIFY_WITH_TIMEOUT(posted.size() >= 3, 3000);
    QCOMPARE(tokenRequests, 1);
    QCOMPARE(posted.last().first, QStringLiteral("CT_2"));
    QCOMPARE(posted.last().second, QStringLiteral("direct broadcast"));

    // Failed token exchange records an error and clears the queue.
    connector.clearConfig();
    connector.setClientCredentials(QStringLiteral("bad"), QStringLiteral("creds"));
    connector.setChannels({QStringLiteral("CT_3")});
    connector.sendMessage(QStringLiteral("CT_3"), QStringLiteral("will fail"));
    QTRY_VERIFY_WITH_TIMEOUT(!connector.status().value(QStringLiteral("last_error")).toString().isEmpty(), 3000);
    QVERIFY(!connector.status().value(QStringLiteral("last_send_ok")).toBool());
    QCOMPARE(posted.size(), 3);
    connector.stop();
    qunsetenv("LAZYCODER_ARATTAI_API_URL");
    qunsetenv("LAZYCODER_ARATTAI_TOKEN_URL");
  }

  void integrationOpsManageBots()
  {
    QCOMPARE(parseChannelIds(QStringLiteral("C1, C2; C3 C1")),
             QStringList({QStringLiteral("C1"), QStringLiteral("C2"), QStringLiteral("C3")}));
    QCOMPARE(parseChannelIds(QJsonArray{QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("A")}),
             QStringList({QStringLiteral("A"), QStringLiteral("B")}));

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    qputenv("LAZYCODER_USER_DATA", tmp.path().toUtf8());
    MockBotHttpServer server;
    QVector<QJsonObject> posted;
    server.handler = [&](const QByteArray &method, const QByteArray &target,
                         const QByteArray &, const QByteArray &body) -> MockBotHttpServer::Reply {
      if (target.startsWith("/conversations.history")) return {200, R"({"ok":true,"messages":[]})"};
      if (target.startsWith("/chat.postMessage")) {
        posted.append(QJsonDocument::fromJson(body).object());
        return {200, R"({"ok":true,"ts":"1.0"})"};
      }
      if (target.startsWith("/channels/D1/messages")) {
        if (method == "GET") return {200, R"([])"};
        posted.append(QJsonDocument::fromJson(body).object());
        return {200, R"({"id":"2000"})"};
      }
      if (target.startsWith("/oauth/token")) return {200, R"({"access_token":"tok","expires_in":3600})"};
      if (target.startsWith("/channels/CT_1/messages")) {
        posted.append(QJsonDocument::fromJson(body).object());
        return {200, R"({"id":"msg-1"})"};
      }
      return {404, R"({"error":"not_found"})"};
    };
    QVERIFY(server.listen());
    qputenv("LAZYCODER_SLACK_API_URL", server.baseUrl().toUtf8());
    qputenv("LAZYCODER_SLACK_POLL_MS", "50");
    qputenv("LAZYCODER_DISCORD_API_URL", server.baseUrl().toUtf8());
    qputenv("LAZYCODER_DISCORD_POLL_MS", "50");
    qputenv("LAZYCODER_ARATTAI_API_URL", server.baseUrl().toUtf8());
    qputenv("LAZYCODER_ARATTAI_TOKEN_URL", (server.baseUrl() + QStringLiteral("/oauth/token")).toUtf8());

    ServiceCore core(tmp.path() + QStringLiteral("/integrations.sqlite"));
    QString startError;
    QVERIFY2(core.start(&startError), qPrintable(startError));

    const QJsonObject status = core.handleOp(QStringLiteral("integrations_status"), {});
    QVERIFY(status.value(QStringLiteral("ok")).toBool());
    const QJsonObject integrations = status.value(QStringLiteral("integrations")).toObject();
    for (const QString &platform : {QStringLiteral("telegram"), QStringLiteral("slack"),
                                    QStringLiteral("discord"), QStringLiteral("arattai")}) {
      QVERIFY2(integrations.contains(platform), qPrintable(platform));
      QVERIFY(!integrations.value(platform).toObject().value(QStringLiteral("configured")).toBool());
    }

    QVERIFY(!core.handleOp(QStringLiteral("integration_save"),
                           QJsonObject{{QStringLiteral("platform"), QStringLiteral("nope")}})
                 .value(QStringLiteral("ok")).toBool());
    QVERIFY(!core.handleOp(QStringLiteral("integration_test"),
                           QJsonObject{{QStringLiteral("platform"), QStringLiteral("slack")}})
                 .value(QStringLiteral("ok")).toBool());

    QJsonObject saved = core.handleOp(
        QStringLiteral("integration_save"),
        QJsonObject{{QStringLiteral("platform"), QStringLiteral("slack")},
                    {QStringLiteral("token"), QStringLiteral("xoxb-core")},
                    {QStringLiteral("channels"), QStringLiteral("C1, C2")}});
    QVERIFY(saved.value(QStringLiteral("ok")).toBool());
    QJsonObject slack = saved.value(QStringLiteral("integrations")).toObject()
                            .value(QStringLiteral("slack")).toObject();
    QVERIFY(slack.value(QStringLiteral("configured")).toBool());
    QVERIFY(slack.value(QStringLiteral("running")).toBool());
    QCOMPARE(slack.value(QStringLiteral("channels")).toArray().size(), 2);
    QVERIFY(core.handleOp(QStringLiteral("integration_test"),
                          QJsonObject{{QStringLiteral("platform"), QStringLiteral("slack")}})
                .value(QStringLiteral("ok")).toBool());
    QTRY_VERIFY_WITH_TIMEOUT(!posted.isEmpty(), 4000);

    // Saving without a token preserves the stored token, updates channels.
    saved = core.handleOp(
        QStringLiteral("integration_save"),
        QJsonObject{{QStringLiteral("platform"), QStringLiteral("slack")},
                    {QStringLiteral("channels"), QStringLiteral("C3")}});
    QVERIFY(saved.value(QStringLiteral("ok")).toBool());
    slack = saved.value(QStringLiteral("integrations")).toObject()
                .value(QStringLiteral("slack")).toObject();
    QVERIFY(slack.value(QStringLiteral("configured")).toBool());
    QVERIFY(slack.value(QStringLiteral("has_token")).toBool());
    QCOMPARE(slack.value(QStringLiteral("channels")).toArray().size(), 1);
    QCOMPARE(slack.value(QStringLiteral("channels")).toArray().at(0).toString(), QStringLiteral("C3"));
    saved = core.handleOp(QStringLiteral("integration_disconnect"),
                          QJsonObject{{QStringLiteral("platform"), QStringLiteral("slack")}});
    QVERIFY(saved.value(QStringLiteral("ok")).toBool());
    slack = saved.value(QStringLiteral("integrations")).toObject()
                .value(QStringLiteral("slack")).toObject();
    QVERIFY(!slack.value(QStringLiteral("configured")).toBool());
    QVERIFY(!slack.value(QStringLiteral("has_token")).toBool());
    QVERIFY(slack.value(QStringLiteral("channels")).toArray().isEmpty());

    saved = core.handleOp(
        QStringLiteral("integration_save"),
        QJsonObject{{QStringLiteral("platform"), QStringLiteral("discord")},
                    {QStringLiteral("token"), QStringLiteral("discord-core")},
                    {QStringLiteral("channels"), QStringLiteral("D1")}});
    QVERIFY(saved.value(QStringLiteral("ok")).toBool());
    QJsonObject discord = saved.value(QStringLiteral("integrations")).toObject()
                              .value(QStringLiteral("discord")).toObject();
    QVERIFY(discord.value(QStringLiteral("configured")).toBool());
    QVERIFY(core.handleOp(QStringLiteral("integration_test"),
                          QJsonObject{{QStringLiteral("platform"), QStringLiteral("discord")}})
                .value(QStringLiteral("ok")).toBool());
    QTRY_VERIFY_WITH_TIMEOUT(std::any_of(posted.begin(), posted.end(), [](const QJsonObject &item) {
      return item.value(QStringLiteral("content")).toString()
          == QStringLiteral("LazyCoder is connected to Discord.");
    }), 4000);
    saved = core.handleOp(QStringLiteral("integration_disconnect"),
                          QJsonObject{{QStringLiteral("platform"), QStringLiteral("discord")}});
    QVERIFY(saved.value(QStringLiteral("ok")).toBool());
    QVERIFY(!saved.value(QStringLiteral("integrations")).toObject()
                 .value(QStringLiteral("discord")).toObject()
                 .value(QStringLiteral("configured")).toBool());

    saved = core.handleOp(
        QStringLiteral("integration_save"),
        QJsonObject{{QStringLiteral("platform"), QStringLiteral("arattai")},
                    {QStringLiteral("client_id"), QStringLiteral("cid")},
                    {QStringLiteral("client_secret"), QStringLiteral("sec")},
                    {QStringLiteral("channels"), QStringLiteral("CT_1")}});
    QVERIFY(saved.value(QStringLiteral("ok")).toBool());
    QJsonObject arattai = saved.value(QStringLiteral("integrations")).toObject()
                              .value(QStringLiteral("arattai")).toObject();
    QVERIFY(arattai.value(QStringLiteral("configured")).toBool());
    QVERIFY(arattai.value(QStringLiteral("has_client_credentials")).toBool());
    QVERIFY(core.handleOp(QStringLiteral("integration_test"),
                          QJsonObject{{QStringLiteral("platform"), QStringLiteral("arattai")}})
                .value(QStringLiteral("ok")).toBool());
    QTRY_VERIFY_WITH_TIMEOUT(std::any_of(posted.begin(), posted.end(), [](const QJsonObject &item) {
      return item.value(QStringLiteral("text")).toString()
          == QStringLiteral("LazyCoder is connected to Arattai.");
    }), 4000);
    QTRY_VERIFY_WITH_TIMEOUT(core.handleOp(QStringLiteral("integrations_status"), {})
                                 .value(QStringLiteral("integrations")).toObject()
                                 .value(QStringLiteral("arattai")).toObject()
                                 .value(QStringLiteral("last_send_ok")).toBool(),
                             3000);
    saved = core.handleOp(QStringLiteral("integration_disconnect"),
                          QJsonObject{{QStringLiteral("platform"), QStringLiteral("arattai")}});
    QVERIFY(saved.value(QStringLiteral("ok")).toBool());
    arattai = saved.value(QStringLiteral("integrations")).toObject()
                  .value(QStringLiteral("arattai")).toObject();
    QVERIFY(!arattai.value(QStringLiteral("configured")).toBool());
    QVERIFY(!arattai.value(QStringLiteral("has_client_credentials")).toBool());
    core.stop();

    qunsetenv("LAZYCODER_SLACK_API_URL");
    qunsetenv("LAZYCODER_SLACK_POLL_MS");
    qunsetenv("LAZYCODER_DISCORD_API_URL");
    qunsetenv("LAZYCODER_DISCORD_POLL_MS");
    qunsetenv("LAZYCODER_ARATTAI_API_URL");
    qunsetenv("LAZYCODER_ARATTAI_TOKEN_URL");
  }

  void multiBotVerificationConnectsMultipleBots()
  {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    qputenv("LAZYCODER_USER_DATA", tmp.path().toUtf8());
    MockBotHttpServer server;
    QString pairingCode;
    bool telegramUpdateSent = false;
    QVector<QJsonObject> slackPosts;
    QVector<QJsonObject> discordPosts;
    QVector<QJsonObject> arattaiPosts;
    QVector<QJsonObject> telegramPosts;
    server.handler = [&](const QByteArray &method, const QByteArray &target,
                         const QByteArray &auth, const QByteArray &body) -> MockBotHttpServer::Reply {
      if (target.startsWith("/auth.test")) {
        if (auth == "Bearer xoxb-one" || auth == "Bearer xoxb-two")
          return {200, "{\"ok\":true,\"user\":\"lazybot\"}"};
        return {200, "{\"ok\":false,\"error\":\"invalid_auth\"}"};
      }
      if (target.startsWith("/chat.postMessage")) {
        slackPosts.append(QJsonDocument::fromJson(body).object());
        return {200, "{\"ok\":true,\"ts\":\"1.0\"}"};
      }
      if (target.startsWith("/conversations.history")) return {200, "{\"ok\":true,\"messages\":[]}"};
      if (target.startsWith("/users/@me")) {
        if (auth == "Bot discord-one") return {200, "{\"id\":\"bot-1\",\"username\":\"lazy\"}"};
        return {401, "{\"message\":\"401: Unauthorized\"}"};
      }
      if (target == "/channels/D1") return {200, "{\"id\":\"D1\",\"type\":0}"};
      if (target.startsWith("/channels/D1/messages")) {
        if (method == "GET") return {200, "[]"};
        discordPosts.append(QJsonDocument::fromJson(body).object());
        return {200, "{\"id\":\"2000\"}"};
      }
      if (target.startsWith("/oauth/token"))
        return {200, "{\"access_token\":\"arattai-token\",\"expires_in\":3600}"};
      if (target.startsWith("/channels/CT_1/messages")) {
        arattaiPosts.append(QJsonDocument::fromJson(body).object());
        return {200, "{\"id\":\"m1\"}"};
      }
      if (target.startsWith("/bot123:abc/getMe"))
        return {200, QByteArray("{\"ok\":true,\"result\":{\"id\":1,\"username\":\"lazy_test_bot\"}}")};
      if (target.startsWith("/bot123:abc/getUpdates")) {
        if (!pairingCode.isEmpty() && !telegramUpdateSent) {
          telegramUpdateSent = true;
          const QString update = QStringLiteral(
              "{\"ok\":true,\"result\":[{\"update_id\":1,\"message\":{\"chat\":{\"id\":555},\"text\":\"/pair %1\",\"from\":{\"username\":\"tester\"}}}]}")
              .arg(pairingCode);
          return {200, update.toUtf8()};
        }
        return {200, "{\"ok\":true,\"result\":[]}"};
      }
      if (target.startsWith("/bot123:abc/sendMessage")) {
        telegramPosts.append(QJsonDocument::fromJson(body).object());
        return {200, "{\"ok\":true,\"result\":{\"message_id\":1}}"};
      }
      return {404, "{\"error\":\"not_found\"}"};
    };
    QVERIFY(server.listen());
    qputenv("LAZYCODER_SLACK_API_URL", server.baseUrl().toUtf8());
    qputenv("LAZYCODER_SLACK_POLL_MS", "60");
    qputenv("LAZYCODER_DISCORD_API_URL", server.baseUrl().toUtf8());
    qputenv("LAZYCODER_DISCORD_POLL_MS", "60");
    qputenv("LAZYCODER_ARATTAI_API_URL", server.baseUrl().toUtf8());
    qputenv("LAZYCODER_ARATTAI_TOKEN_URL", (server.baseUrl() + QStringLiteral("/oauth/token")).toUtf8());
    qputenv("LAZYCODER_TELEGRAM_API_URL", server.baseUrl().toUtf8());
    qputenv("LAZYCODER_TELEGRAM_POLL_MS", "40");

    const QString dbPath = tmp.path() + QStringLiteral("/multi-bots.sqlite");
    ServiceCore core(dbPath);
    QString startError;
    QVERIFY2(core.start(&startError), qPrintable(startError));

    const auto waitVerify = [&](const QString &jobId, bool stopOnPairing = false) {
      QElapsedTimer clock;
      clock.start();
      QJsonObject job;
      while (clock.elapsed() < 8000) {
        const QJsonObject reply = core.handleOp(QStringLiteral("integration_bot_verify_status"),
                                                QJsonObject{{QStringLiteral("verification_id"), jobId}});
        job = reply.value(QStringLiteral("job")).toObject();
        const QString state = job.value(QStringLiteral("state")).toString();
        if (state == QStringLiteral("success") || state == QStringLiteral("failed")) break;
        if (stopOnPairing && state == QStringLiteral("pairing")) break;
        QTest::qWait(40);
      }
      return job;
    };

    QCOMPARE(core.handleOp(QStringLiteral("integration_bots_list"), {})
                 .value(QStringLiteral("bots")).toArray().size(), 0);
    QVERIFY(!core.handleOp(QStringLiteral("integration_bot_verify_start"),
                           QJsonObject{{QStringLiteral("platform"), QStringLiteral("slack")},
                                       {QStringLiteral("channels"), QStringLiteral("C1")}})
                 .value(QStringLiteral("ok")).toBool());

    // Slack bot 1
    QJsonObject start = core.handleOp(
        QStringLiteral("integration_bot_verify_start"),
        QJsonObject{{QStringLiteral("platform"), QStringLiteral("slack")},
                    {QStringLiteral("name"), QStringLiteral("Support")},
                    {QStringLiteral("token"), QStringLiteral("xoxb-one")},
                    {QStringLiteral("channels"), QStringLiteral("C1, C2")},
                    {QStringLiteral("starter_message"), QStringLiteral("Hello Slack")}});
    QVERIFY(start.value(QStringLiteral("ok")).toBool());
    const QString slackOneJob = start.value(QStringLiteral("verification_id")).toString();
    QJsonObject job = waitVerify(slackOneJob);
    QCOMPARE(job.value(QStringLiteral("state")).toString(), QStringLiteral("success"));
    QCOMPARE(job.value(QStringLiteral("step")).toString(), QStringLiteral("Successfully connected"));
    QCOMPARE(job.value(QStringLiteral("starter_message")).toString(), QStringLiteral("Hello Slack"));
    const QString slackOneId = job.value(QStringLiteral("bot_id")).toString();
    QVERIFY(!slackOneId.isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(std::any_of(slackPosts.begin(), slackPosts.end(), [](const QJsonObject &o) {
      return o.value(QStringLiteral("channel")).toString() == QStringLiteral("C1")
          && o.value(QStringLiteral("text")).toString() == QStringLiteral("Hello Slack");
    }), 3000);
    QVERIFY(std::any_of(slackPosts.begin(), slackPosts.end(), [](const QJsonObject &o) {
      return o.value(QStringLiteral("channel")).toString() == QStringLiteral("C2")
          && o.value(QStringLiteral("text")).toString() == QStringLiteral("Hello Slack");
    }));

    // Slack bot 2 on the same app
    start = core.handleOp(
        QStringLiteral("integration_bot_verify_start"),
        QJsonObject{{QStringLiteral("platform"), QStringLiteral("slack")},
                    {QStringLiteral("name"), QStringLiteral("Alerts")},
                    {QStringLiteral("token"), QStringLiteral("xoxb-two")},
                    {QStringLiteral("channels"), QStringLiteral("C2")},
                    {QStringLiteral("starter_message"), QStringLiteral("Hello Alerts")}});
    QVERIFY(start.value(QStringLiteral("ok")).toBool());
    job = waitVerify(start.value(QStringLiteral("verification_id")).toString());
    QCOMPARE(job.value(QStringLiteral("state")).toString(), QStringLiteral("success"));
    const QString slackTwoId = job.value(QStringLiteral("bot_id")).toString();
    QVERIFY(!slackTwoId.isEmpty());
    QVERIFY(slackTwoId != slackOneId);

    // Invalid token reports a failure without adding a bot.
    start = core.handleOp(
        QStringLiteral("integration_bot_verify_start"),
        QJsonObject{{QStringLiteral("platform"), QStringLiteral("slack")},
                    {QStringLiteral("name"), QStringLiteral("Bad")},
                    {QStringLiteral("token"), QStringLiteral("xoxb-bad")},
                    {QStringLiteral("channels"), QStringLiteral("C1")}});
    QVERIFY(start.value(QStringLiteral("ok")).toBool());
    job = waitVerify(start.value(QStringLiteral("verification_id")).toString());
    QCOMPARE(job.value(QStringLiteral("state")).toString(), QStringLiteral("failed"));
    QVERIFY(job.value(QStringLiteral("error")).toString().contains(QStringLiteral("invalid_auth")));

    // Discord
    start = core.handleOp(
        QStringLiteral("integration_bot_verify_start"),
        QJsonObject{{QStringLiteral("platform"), QStringLiteral("discord")},
                    {QStringLiteral("name"), QStringLiteral("Discord Bot")},
                    {QStringLiteral("token"), QStringLiteral("discord-one")},
                    {QStringLiteral("channels"), QStringLiteral("D1")},
                    {QStringLiteral("starter_message"), QStringLiteral("Hello Discord")}});
    QVERIFY(start.value(QStringLiteral("ok")).toBool());
    job = waitVerify(start.value(QStringLiteral("verification_id")).toString());
    QCOMPARE(job.value(QStringLiteral("state")).toString(), QStringLiteral("success"));
    const QString discordId = job.value(QStringLiteral("bot_id")).toString();
    QVERIFY(std::any_of(discordPosts.begin(), discordPosts.end(), [](const QJsonObject &o) {
      return o.value(QStringLiteral("content")).toString() == QStringLiteral("Hello Discord");
    }));

    // Arattai with client credentials
    start = core.handleOp(
        QStringLiteral("integration_bot_verify_start"),
        QJsonObject{{QStringLiteral("platform"), QStringLiteral("arattai")},
                    {QStringLiteral("name"), QStringLiteral("Arattai Bot")},
                    {QStringLiteral("client_id"), QStringLiteral("cid")},
                    {QStringLiteral("client_secret"), QStringLiteral("sec")},
                    {QStringLiteral("channels"), QStringLiteral("CT_1")},
                    {QStringLiteral("starter_message"), QStringLiteral("Hello Arattai")}});
    QVERIFY(start.value(QStringLiteral("ok")).toBool());
    job = waitVerify(start.value(QStringLiteral("verification_id")).toString());
    QCOMPARE(job.value(QStringLiteral("state")).toString(), QStringLiteral("success"));
    const QString arattaiId = job.value(QStringLiteral("bot_id")).toString();
    QVERIFY(std::any_of(arattaiPosts.begin(), arattaiPosts.end(), [](const QJsonObject &o) {
      return o.value(QStringLiteral("text")).toString() == QStringLiteral("Hello Arattai");
    }));

    // Telegram pairing flow
    start = core.handleOp(
        QStringLiteral("integration_bot_verify_start"),
        QJsonObject{{QStringLiteral("platform"), QStringLiteral("telegram")},
                    {QStringLiteral("name"), QStringLiteral("Telegram Bot")},
                    {QStringLiteral("token"), QStringLiteral("123:abc")},
                    {QStringLiteral("starter_message"), QStringLiteral("Hello Telegram")}});
    QVERIFY(start.value(QStringLiteral("ok")).toBool());
    const QString telegramJob = start.value(QStringLiteral("verification_id")).toString();
    job = waitVerify(telegramJob, true);
    QCOMPARE(job.value(QStringLiteral("state")).toString(), QStringLiteral("pairing"));
    pairingCode = job.value(QStringLiteral("pairing_code")).toString();
    QCOMPARE(pairingCode.size(), 6);
    QVERIFY(job.value(QStringLiteral("step")).toString().contains(pairingCode));
    job = waitVerify(telegramJob);
    QCOMPARE(job.value(QStringLiteral("state")).toString(), QStringLiteral("success"));
    const QString telegramId = job.value(QStringLiteral("bot_id")).toString();
    QVERIFY(std::any_of(telegramPosts.begin(), telegramPosts.end(), [](const QJsonObject &o) {
      return o.value(QStringLiteral("chat_id")).toString() == QStringLiteral("555")
          && o.value(QStringLiteral("text")).toString() == QStringLiteral("Hello Telegram");
    }));

    QJsonArray bots = core.handleOp(QStringLiteral("integration_bots_list"), {})
                          .value(QStringLiteral("bots")).toArray();
    QCOMPARE(bots.size(), 5);
    int slackCount = 0;
    for (const QJsonValue &value : bots) {
      const QJsonObject bot = value.toObject();
      if (bot.value(QStringLiteral("platform")).toString() == QStringLiteral("slack")) ++slackCount;
      QVERIFY(bot.value(QStringLiteral("connected")).toBool());
    }
    QCOMPARE(slackCount, 2);

    // Toggle, test and delete one bot without disturbing the other.
    QJsonObject toggled = core.handleOp(QStringLiteral("integration_bot_toggle"),
                                        QJsonObject{{QStringLiteral("id"), slackOneId},
                                                    {QStringLiteral("enabled"), false}});
    QVERIFY(toggled.value(QStringLiteral("ok")).toBool());
    QVERIFY(!toggled.value(QStringLiteral("bot")).toObject().value(QStringLiteral("enabled")).toBool());
    QVERIFY(!toggled.value(QStringLiteral("bot")).toObject().value(QStringLiteral("connected")).toBool());
    QVERIFY(core.handleOp(QStringLiteral("integration_bot_toggle"),
                          QJsonObject{{QStringLiteral("id"), slackOneId},
                                      {QStringLiteral("enabled"), true}})
                .value(QStringLiteral("ok")).toBool());
    QVERIFY(core.handleOp(QStringLiteral("integration_bot_test"),
                          QJsonObject{{QStringLiteral("id"), slackOneId}})
                .value(QStringLiteral("ok")).toBool());
    QTRY_VERIFY_WITH_TIMEOUT(std::any_of(slackPosts.begin(), slackPosts.end(), [](const QJsonObject &o) {
      return o.value(QStringLiteral("text")).toString() == QStringLiteral("LazyCoder is connected to Slack.");
    }), 3000);
    QVERIFY(core.handleOp(QStringLiteral("integration_bot_delete"),
                          QJsonObject{{QStringLiteral("id"), slackOneId}})
                .value(QStringLiteral("ok")).toBool());
    bots = core.handleOp(QStringLiteral("integration_bots_list"), {})
               .value(QStringLiteral("bots")).toArray();
    QCOMPARE(bots.size(), 4);
    for (const QJsonValue &value : bots) {
      const QJsonObject bot = value.toObject();
      QVERIFY(bot.value(QStringLiteral("id")).toString() != slackOneId);
      if (bot.value(QStringLiteral("id")).toString() == slackTwoId) {
        QVERIFY(bot.value(QStringLiteral("connected")).toBool());
        QVERIFY(bot.value(QStringLiteral("has_token")).toBool());
      }
    }
    QVERIFY(!discordId.isEmpty());
    QVERIFY(!arattaiId.isEmpty());
    QVERIFY(!telegramId.isEmpty());
    core.stop();

    // Managed bots survive a daemon restart.
    ServiceCore reloaded(dbPath);
    QVERIFY2(reloaded.start(&startError), qPrintable(startError));
    bots = reloaded.handleOp(QStringLiteral("integration_bots_list"), {})
               .value(QStringLiteral("bots")).toArray();
    QCOMPARE(bots.size(), 4);
    for (const QJsonValue &value : bots) {
      const QJsonObject bot = value.toObject();
      QVERIFY(bot.value(QStringLiteral("connected")).toBool());
      QVERIFY(bot.value(QStringLiteral("running")).toBool() || bot.value(QStringLiteral("platform")).toString() == QStringLiteral("telegram"));
    }
    reloaded.stop();

    qunsetenv("LAZYCODER_SLACK_API_URL");
    qunsetenv("LAZYCODER_SLACK_POLL_MS");
    qunsetenv("LAZYCODER_DISCORD_API_URL");
    qunsetenv("LAZYCODER_DISCORD_POLL_MS");
    qunsetenv("LAZYCODER_ARATTAI_API_URL");
    qunsetenv("LAZYCODER_ARATTAI_TOKEN_URL");
    qunsetenv("LAZYCODER_TELEGRAM_API_URL");
    qunsetenv("LAZYCODER_TELEGRAM_POLL_MS");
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
