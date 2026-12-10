#include "agent/acpagent.h"
#include "agent/agentloop.h"

#include <QtTest>
#include <QTemporaryDir>

#include <stdexcept>

using namespace lazycoder;

class TestAcp : public QObject {
  Q_OBJECT
private slots:
  void hostingGateFollowsOpenCodeKey()
  {
    // OpenCode: hosted (our loop) only with a stored key and the toggle on;
    // without a key the CLI keeps its own loop (free usage stays with it).
    QVERIFY(hostCliEngine(QStringLiteral("opencode"), true, QStringLiteral("sk-test")));
    QVERIFY(!hostCliEngine(QStringLiteral("opencode"), true, QStringLiteral("")));
    QVERIFY(!hostCliEngine(QStringLiteral("opencode"), true, QStringLiteral("   ")));
    QVERIFY(!hostCliEngine(QStringLiteral("opencode"), false, QStringLiteral("sk-test")));
    // Antigravity has no key here: the toggle alone decides.
    QVERIFY(hostCliEngine(QStringLiteral("antigravity"), true, QStringLiteral("")));
    QVERIFY(!hostCliEngine(QStringLiteral("antigravity"), false, QStringLiteral("")));
    // Other engines are never ACP-hosted.
    QVERIFY(!hostCliEngine(QStringLiteral("claude"), true, QStringLiteral("sk-test")));
    QVERIFY(!hostCliEngine(QStringLiteral("local"), true, QStringLiteral("sk-test")));

    // Goal tools follow hosting (MCP bridge), except the local engine.
    QVERIFY(engineHasGoalTools(QStringLiteral("local"), false, QStringLiteral("")));
    QVERIFY(engineHasGoalTools(QStringLiteral("opencode"), true, QStringLiteral("sk-test")));
    QVERIFY(!engineHasGoalTools(QStringLiteral("opencode"), true, QStringLiteral("")));
    QVERIFY(engineHasGoalTools(QStringLiteral("antigravity"), true, QStringLiteral("")));
    QVERIFY(!engineHasGoalTools(QStringLiteral("claude"), true, QStringLiteral("sk-test")));
  }

  void hostedTurnRoundTrips()
  {
    const QString script = QFINDTESTDATA(QStringLiteral("fixtures/acp-mock-server.py"));
    QVERIFY(!script.isEmpty());
    QFile::setPermissions(script, QFile::permissions(script) | QFileDevice::ExeOwner
                                      | QFileDevice::ExeGroup | QFileDevice::ExeOther);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile seed(dir.path() + QStringLiteral("/hello.txt"));
    QVERIFY(seed.open(QIODevice::WriteOnly));
    seed.write("hello from file\n");
    seed.close();

    QStringList texts;
    QStringList reasoning;
    QHash<QString, QString> toolOutputs;
    QStringList toolNames;
    QList<int> retryAttempts;
    QString sessionId;
    bool permissionAsked = false;
    bool wroteOk = false;
    bool finished = false;
    QString failure;

    AcpAgent agent;
    agent.readTextFileHandler = [&dir](const QJsonObject &params) -> QJsonObject {
      if (params.value(QStringLiteral("path")).toString() != dir.path() + QStringLiteral("/hello.txt")) { throw std::runtime_error("read path mismatch"); }
      QFile file(dir.path() + QStringLiteral("/hello.txt"));
      if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("File not found");
      return QJsonObject{{QStringLiteral("content"), QString::fromUtf8(file.readAll())}};
    };
    agent.writeTextFileHandler = [&dir, &wroteOk](const QJsonObject &params) -> QJsonObject {
      if (params.value(QStringLiteral("content")).toString() != QStringLiteral("written by mock\n")) { throw std::runtime_error("write content mismatch"); }
      QFile out(dir.path() + QStringLiteral("/written.txt"));
      if (!out.open(QIODevice::WriteOnly)) throw std::runtime_error("cannot write");
      out.write(params.value(QStringLiteral("content")).toString().toUtf8());
      wroteOk = true;
      return QJsonObject();
    };
    agent.permissionHandler = [&permissionAsked](const QJsonObject &params) -> QJsonObject {
      permissionAsked = true;
      return QJsonObject{{QStringLiteral("outcome"),
                          choosePermissionOption(true, true, false,
                                                 params.value(QStringLiteral("toolCall")).toObject(),
                                                 params.value(QStringLiteral("options")).toArray())}};
    };

    connect(&agent, &AcpAgent::textDelta, &agent, [&texts](const QString &delta) { texts.append(delta); });
    connect(&agent, &AcpAgent::reasoningDelta, &agent,
            [&reasoning](const QString &delta) { reasoning.append(delta); });
    connect(&agent, &AcpAgent::sessionId, &agent, [&sessionId](const QString &id) { sessionId = id; });
    connect(&agent, &AcpAgent::toolStarted, &agent,
            [&toolNames](const QString &, const QString &name, const QJsonObject &) { toolNames.append(name); });
    connect(&agent, &AcpAgent::toolFinished, &agent,
            [&toolOutputs](const QString &id, const QString &output, bool, const QJsonObject &) {
              toolOutputs.insert(id, output);
            });
    connect(&agent, &AcpAgent::retrying, &agent, [&retryAttempts](int attempt, const QString &, qint64) {
      retryAttempts.append(attempt);
    });
    connect(&agent, &AcpAgent::finished, &agent, [&finished] { finished = true; });
    connect(&agent, &AcpAgent::failed, &agent, [&failure](const QString &message, bool) { failure = message; });
    connect(&agent, &AcpAgent::unavailable, &agent, [&failure](const QString &message) { failure = message; });

    AcpAgent::Config config;
    config.label = QStringLiteral("OpenCode");
    config.executable = script;
    config.model = QStringLiteral("mock/model");
    config.workspace = dir.path();
    config.prompt = QStringLiteral("do the thing");
    config.environment.insert(QStringLiteral("MOCK_ACP_WORKSPACE"), dir.path());
    agent.start(config);

    QTRY_VERIFY_WITH_TIMEOUT(finished || !failure.isEmpty(), 20000);
    QVERIFY2(failure.isEmpty(), qPrintable(failure));
    QVERIFY(finished);
    QCOMPARE(sessionId, QStringLiteral("sess-1"));
    QVERIFY(texts.join(QString()).contains(QStringLiteral("Hello world")));
    QVERIFY(reasoning.join(QString()).contains(QStringLiteral("thinking aloud")));
    QVERIFY(toolNames.contains(QStringLiteral("read")));
    QVERIFY(toolOutputs.value(QStringLiteral("call_1")).contains(QStringLiteral("hello from file")));
    QVERIFY(retryAttempts.contains(2));
    QVERIFY(permissionAsked);
    QVERIFY(wroteOk);
    QVERIFY(QFileInfo::exists(dir.path() + QStringLiteral("/written.txt")));
  }
};

QTEST_MAIN(TestAcp)
#include "test_acp.moc"
