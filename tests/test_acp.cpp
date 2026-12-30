#include "agent/acpagent.h"
#include "agent/agentloop.h"
#include "agent/backgroundprocess.h"
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QScopeGuard>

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
    QVERIFY(hostCliEngine(QStringLiteral("opencode"), true, QStringLiteral(""))); // ACP with or without key
    QVERIFY(hostCliEngine(QStringLiteral("opencode"), true, QStringLiteral("   "))); // ACP with or without key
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
    QVERIFY(engineHasGoalTools(QStringLiteral("opencode"), true, QStringLiteral("")));
    QVERIFY(engineHasGoalTools(QStringLiteral("antigravity"), true, QStringLiteral("")));
    QVERIFY(!engineHasGoalTools(QStringLiteral("claude"), true, QStringLiteral("sk-test")));
  }

  void openCodeSpawnSanitizesEnvironment()
  {
    const QString fixture = QFINDTESTDATA(QStringLiteral("fixtures/acp-mock-server.py"));
    QVERIFY(!fixture.isEmpty());
    QFile::setPermissions(fixture, QFile::permissions(fixture) | QFileDevice::ExeOwner
                                        | QFileDevice::ExeGroup | QFileDevice::ExeOther);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile seed(dir.filePath(QStringLiteral("hello.txt")));
    QVERIFY(seed.open(QIODevice::WriteOnly));
    seed.write("hello from file\n");
    seed.close();
    const QString envFile = dir.filePath(QStringLiteral("env.txt"));
    const QString wrapper = dir.filePath(QStringLiteral("opencode-wrapper.sh"));
    QFile script(wrapper);
    QVERIFY(script.open(QIODevice::WriteOnly));
    script.write(QStringLiteral("#!/bin/sh\nenv > \"$MOCK_ACP_ENV_FILE\"\nexec python3 \"%1\" \"$@\"\n")
                     .arg(fixture)
                     .toUtf8());
    script.close();
    QVERIFY(QFile::setPermissions(wrapper, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                              | QFileDevice::ExeOwner));

    const QByteArray oldSession = qgetenv("OPENCODE_SESSION_ID");
    const QByteArray oldOpenCode = qgetenv("OPENCODE");
    const QByteArray oldTerminal = qgetenv("OPENCODE_TERMINAL");
    const QByteArray oldDataHome = qgetenv("XDG_DATA_HOME");
    qputenv("OPENCODE_SESSION_ID", "outer-session");
    qputenv("OPENCODE", "1");
    qputenv("OPENCODE_TERMINAL", "1");
    qputenv("XDG_DATA_HOME", "/tmp/read-only-outer");
    const auto restoreEnv = QScopeGuard([&] {
      const auto put = [](const char *name, const QByteArray &value) {
        if (value.isEmpty()) qunsetenv(name);
        else qputenv(name, value);
      };
      put("OPENCODE_SESSION_ID", oldSession);
      put("OPENCODE", oldOpenCode);
      put("OPENCODE_TERMINAL", oldTerminal);
      put("XDG_DATA_HOME", oldDataHome);
    });

    bool finished = false;
    QString failure;
    AcpAgent agent;
    agent.readTextFileHandler = [&dir](const QJsonObject &) -> QJsonObject {
      QFile file(dir.filePath(QStringLiteral("hello.txt")));
      if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("File not found");
      return QJsonObject{{QStringLiteral("content"), QString::fromUtf8(file.readAll())}};
    };
    agent.writeTextFileHandler = [&dir](const QJsonObject &params) -> QJsonObject {
      QFile out(dir.filePath(QStringLiteral("written.txt")));
      if (!out.open(QIODevice::WriteOnly)) throw std::runtime_error("cannot write");
      out.write(params.value(QStringLiteral("content")).toString().toUtf8());
      return QJsonObject();
    };
    agent.permissionHandler = [](const QJsonObject &params) -> QJsonObject {
      return QJsonObject{{QStringLiteral("outcome"),
                          choosePermissionOption(true, true, false,
                                                 params.value(QStringLiteral("toolCall")).toObject(),
                                                 params.value(QStringLiteral("options")).toArray())}};
    };
    connect(&agent, &AcpAgent::finished, &agent, [&finished] { finished = true; });
    connect(&agent, &AcpAgent::failed, &agent, [&failure](const QString &message, bool) { failure = message; });
    connect(&agent, &AcpAgent::unavailable, &agent, [&failure](const QString &message) { failure = message; });

    AcpAgent::Config config;
    config.label = QStringLiteral("OpenCode");
    config.openCode = true;
    config.executable = wrapper;
    config.model = QStringLiteral("opencode/iceman-free");
    config.workspace = dir.path();
    config.prompt = QStringLiteral("hi");
    config.environment.insert(QStringLiteral("MOCK_ACP_WORKSPACE"), dir.path());
    config.environment.insert(QStringLiteral("MOCK_ACP_ENV_FILE"), envFile);
    agent.start(config);

    QTRY_VERIFY_WITH_TIMEOUT(finished || !failure.isEmpty(), 20000);
    QVERIFY2(failure.isEmpty(), qPrintable(failure));
    QVERIFY(finished);

    QFile recorded(envFile);
    QVERIFY(recorded.open(QIODevice::ReadOnly));
    const QString text = QString::fromUtf8(recorded.readAll());
    QVERIFY2(!text.contains(QStringLiteral("OPENCODE_SESSION_ID=")), qPrintable(text));
    QVERIFY2(!text.contains(QStringLiteral("OPENCODE_TERMINAL=")), qPrintable(text));
    QVERIFY2(!text.contains(QStringLiteral("\nOPENCODE=1\n")), qPrintable(text));
    QVERIFY2(text.contains(QStringLiteral("XDG_DATA_HOME=") + QDir::homePath()
                           + QStringLiteral("/.local/share")), qPrintable(text));
    QVERIFY2(text.contains(QStringLiteral("XDG_STATE_HOME=") + QDir::homePath()
                           + QStringLiteral("/.local/state")), qPrintable(text));
    QVERIFY2(text.contains(QStringLiteral("MOCK_ACP_ENV_FILE=")), qPrintable(text));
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
    config.environment.insert(QStringLiteral("MOCK_ACP_MCP_TOOL"), QStringLiteral("1"));
    agent.start(config);

    QTRY_VERIFY_WITH_TIMEOUT(finished || !failure.isEmpty(), 20000);
    QVERIFY2(failure.isEmpty(), qPrintable(failure));
    QVERIFY(finished);
    QCOMPARE(sessionId, QStringLiteral("sess-1"));
    QVERIFY(texts.join(QString()).contains(QStringLiteral("Hello world")));
    QVERIFY(reasoning.join(QString()).contains(QStringLiteral("thinking aloud")));
    QVERIFY(toolNames.contains(QStringLiteral("read")));
    QVERIFY(toolOutputs.value(QStringLiteral("call_1")).contains(QStringLiteral("hello from file")));
    // OpenCode prefixes MCP tools with the bridge server name; the app strips
    // `lazycoder_` so preview_* rows, thumbnails and the browser marker work.
    QVERIFY(toolNames.contains(QStringLiteral("preview_screenshot")));
    QVERIFY(!toolNames.contains(QStringLiteral("lazycoder_preview_screenshot")));
    QVERIFY(toolOutputs.value(QStringLiteral("call_lazycoder"))
                .contains(QStringLiteral("/tmp/shot.png")));
    QVERIFY(retryAttempts.contains(2));
    QVERIFY(permissionAsked);
    QVERIFY(wroteOk);
    QVERIFY(QFileInfo::exists(dir.path() + QStringLiteral("/written.txt")));
  }

  void liveTerminalIsAdoptedAfterTurn()
  {
    const QString script = QFINDTESTDATA(QStringLiteral("fixtures/acp-mock-server.py"));
    QVERIFY(!script.isEmpty());

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile seed(dir.path() + QStringLiteral("/hello.txt"));
    QVERIFY(seed.open(QIODevice::WriteOnly));
    seed.write("hello from file\n");
    seed.close();

    bool finished = false;
    QString failure;
    AcpAgent agent;
    agent.readTextFileHandler = [&dir](const QJsonObject &params) -> QJsonObject {
      if (params.value(QStringLiteral("path")).toString() != dir.path() + QStringLiteral("/hello.txt")) {
        throw std::runtime_error("read path mismatch");
      }
      QFile file(dir.path() + QStringLiteral("/hello.txt"));
      if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("File not found");
      return QJsonObject{{QStringLiteral("content"), QString::fromUtf8(file.readAll())}};
    };
    agent.writeTextFileHandler = [&dir](const QJsonObject &params) -> QJsonObject {
      QFile out(dir.path() + QStringLiteral("/written.txt"));
      if (!out.open(QIODevice::WriteOnly)) throw std::runtime_error("cannot write");
      out.write(params.value(QStringLiteral("content")).toString().toUtf8());
      return QJsonObject();
    };
    agent.permissionHandler = [](const QJsonObject &params) -> QJsonObject {
      return QJsonObject{{QStringLiteral("outcome"),
                          choosePermissionOption(true, true, false,
                                                 params.value(QStringLiteral("toolCall")).toObject(),
                                                 params.value(QStringLiteral("options")).toArray())}};
    };
    connect(&agent, &AcpAgent::finished, &agent, [&finished] { finished = true; });
    connect(&agent, &AcpAgent::failed, &agent, [&failure](const QString &message, bool) {
      failure = message;
    });
    connect(&agent, &AcpAgent::unavailable, &agent, [&failure](const QString &message) {
      failure = message;
    });

    AcpAgent::Config config;
    config.label = QStringLiteral("OpenCode");
    config.executable = script;
    config.model = QStringLiteral("mock/model");
    config.workspace = dir.path();
    config.prompt = QStringLiteral("run a background server");
    config.environment.insert(QStringLiteral("MOCK_ACP_WORKSPACE"), dir.path());
    config.environment.insert(QStringLiteral("MOCK_ACP_BG_TERMINAL"), QStringLiteral("1"));
    agent.start(config);
    QTRY_VERIFY_WITH_TIMEOUT(finished || !failure.isEmpty(), 20000);
    QVERIFY2(failure.isEmpty(), qPrintable(failure));
    QVERIFY(finished);

    // The mock finished the prompt while its terminal is still running. It
    // must detach and keep running under the background manager (not die
    // with the AcpAgent), like ZCode's background bash task.
    const QVector<AcpAgent::DetachedTerminal> detached = agent.detachLiveTerminals();
    QCOMPARE(detached.size(), 1);
    QVERIFY(detached.first().command.contains(QStringLiteral("sleep 30")));
    QProcess *process = detached.first().process;
    QVERIFY(process);
    QCOMPARE(process->state(), QProcess::Running);

    BackgroundProcessManager manager;
    const QString id = manager.adopt(QStringLiteral("s1"), detached.first().command, process,
                                     detached.first().output);
    QVERIFY(!id.isEmpty());
    QVector<BackgroundProcessInfo> listed = manager.list(QStringLiteral("s1"));
    QCOMPARE(listed.size(), 1);
    QVERIFY(listed.first().adopted);
    QVERIFY(listed.first().running);
    QTRY_VERIFY_WITH_TIMEOUT(manager.list(QStringLiteral("s1")).first().tail.contains(QStringLiteral("bg-line")), 5000);

    QVERIFY(manager.stop(id));
    QTRY_VERIFY_WITH_TIMEOUT(manager.list(QStringLiteral("s1")).isEmpty(), 5000);
  }

  // End to end through AgentLoop: an ACP turn that leaves a terminal running
  // must adopt it in finalizeTurn, announce it to the UI, and stop it on
  // request without touching the turn bookkeeping.
  void agentLoopAdoptsTerminalAfterAcpTurn()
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

    qputenv("MOCK_ACP_WORKSPACE", dir.path().toUtf8());
    qputenv("MOCK_ACP_BG_TERMINAL", "1");

    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("opencode");
    settings.acpHost = true;
    settings.opencodeApiKey = QStringLiteral("sk-test");
    settings.opencodePath = script;
    settings.opencodeModel = QStringLiteral("mock/model");
    settings.sandbox = false;
    settings.permissionRead = true;
    settings.permissionWrite = true;
    settings.permissionCommands = true;
    AgentLoop loop(&store, &settings);
    loop.setModelProvider([] { return ModelConfig{}; });

    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
    Message user;
    user.role = QStringLiteral("user");
    user.content = QStringLiteral("run a background server");
    store.append(id, user);

    QStringList changedSessions;
    connect(&loop, &AgentLoop::backgroundProcessesChanged, &loop,
            [&changedSessions](const QString &sessionId) { changedSessions.append(sessionId); });

    AgentLoop::Request request;
    request.sessionId = id;
    request.requestId = QStringLiteral("req-acp-bg");
    request.content = user.content;
    QVERIFY(loop.start(request));

    QTRY_VERIFY_WITH_TIMEOUT(!loop.isRunning(id), 20000);
    QTRY_VERIFY_WITH_TIMEOUT(!loop.backgroundProcesses(id).isEmpty(), 20000);
    const QVector<BackgroundProcessInfo> adopted = loop.backgroundProcesses(id);
    QCOMPARE(adopted.size(), 1);
    QVERIFY(adopted.first().adopted);
    QVERIFY(adopted.first().running);
    QVERIFY(adopted.first().command.contains(QStringLiteral("sleep 30")));
    QVERIFY(changedSessions.contains(id));

    QVERIFY(loop.stopBackgroundProcess(adopted.first().id));
    QTRY_VERIFY_WITH_TIMEOUT(loop.backgroundProcesses(id).isEmpty(), 10000);

    qunsetenv("MOCK_ACP_BG_TERMINAL");
    qunsetenv("MOCK_ACP_WORKSPACE");
  }

  // Destroying the loop while an adopted terminal is still running must not
  // crash: the manager's destructor owns killing and reaping it (ASAN runs
  // this test, so a dangling process/lambda shows up as a use-after-free).
  void adoptedTerminalSurvivesLoopTeardown()
  {
    const QString script = QFINDTESTDATA(QStringLiteral("fixtures/acp-mock-server.py"));
    QVERIFY(!script.isEmpty());

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile seed(dir.path() + QStringLiteral("/hello.txt"));
    QVERIFY(seed.open(QIODevice::WriteOnly));
    seed.write("hello from file\n");
    seed.close();

    qputenv("MOCK_ACP_WORKSPACE", dir.path().toUtf8());
    qputenv("MOCK_ACP_BG_TERMINAL", "1");

    {
      ConversationStore store(dir.path());
      AppSettings settings;
      settings.agentEngine = QStringLiteral("opencode");
      settings.acpHost = true;
      settings.opencodeApiKey = QStringLiteral("sk-test");
      settings.opencodePath = script;
      settings.opencodeModel = QStringLiteral("mock/model");
      settings.sandbox = false;
      settings.permissionRead = true;
      settings.permissionWrite = true;
      settings.permissionCommands = true;
      AgentLoop loop(&store, &settings);
      loop.setModelProvider([] { return ModelConfig{}; });

      const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
      Message user;
      user.role = QStringLiteral("user");
      user.content = QStringLiteral("run a background server");
      store.append(id, user);
      AgentLoop::Request request;
      request.sessionId = id;
      request.requestId = QStringLiteral("req-acp-bg-teardown");
      request.content = user.content;
      QVERIFY(loop.start(request));
      QTRY_VERIFY_WITH_TIMEOUT(!loop.backgroundProcesses(id).isEmpty(), 20000);
      // Scope exit destroys the loop with the terminal still running.
      QTest::qWait(100);
    }

    qunsetenv("MOCK_ACP_BG_TERMINAL");
    qunsetenv("MOCK_ACP_WORKSPACE");
  }

  void permissionDiffAttachedToWriteCompletion()
  {
    const QString script = QFINDTESTDATA(QStringLiteral("fixtures/acp-mock-server.py"));
    QVERIFY(!script.isEmpty());
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile seed(dir.path() + QStringLiteral("/hello.txt"));
    QVERIFY(seed.open(QIODevice::WriteOnly));
    seed.write("hello from file\n");
    seed.close();

    QJsonObject writeExtra;
    bool finished = false;
    QString failure;
    AcpAgent agent;
    agent.readTextFileHandler = [&dir](const QJsonObject &params) -> QJsonObject {
      if (params.value(QStringLiteral("path")).toString() != dir.path() + QStringLiteral("/hello.txt")) {
        throw std::runtime_error("read path mismatch");
      }
      QFile file(dir.path() + QStringLiteral("/hello.txt"));
      if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("File not found");
      return QJsonObject{{QStringLiteral("content"), QString::fromUtf8(file.readAll())}};
    };
    agent.writeTextFileHandler = [&dir](const QJsonObject &params) -> QJsonObject {
      if (params.value(QStringLiteral("path")).toString().endsWith(QStringLiteral("/written.txt"))) {
        QFile out(dir.path() + QStringLiteral("/written.txt"));
        if (out.open(QIODevice::WriteOnly)) out.write(params.value(QStringLiteral("content")).toString().toUtf8());
      }
      return QJsonObject();
    };
    agent.permissionHandler = [](const QJsonObject &params) -> QJsonObject {
      return QJsonObject{{QStringLiteral("outcome"),
                          choosePermissionOption(true, true, false,
                                                 params.value(QStringLiteral("toolCall")).toObject(),
                                                 params.value(QStringLiteral("options")).toArray())}};
    };
    connect(&agent, &AcpAgent::toolFinished, &agent,
            [&writeExtra](const QString &id, const QString &, bool, const QJsonObject &extra) {
              if (id == QStringLiteral("call_write")) writeExtra = extra;
            });
    connect(&agent, &AcpAgent::finished, &agent, [&finished] { finished = true; });
    connect(&agent, &AcpAgent::failed, &agent, [&failure](const QString &message, bool) { failure = message; });
    connect(&agent, &AcpAgent::unavailable, &agent, [&failure](const QString &message) { failure = message; });

    AcpAgent::Config config;
    config.label = QStringLiteral("OpenCode");
    config.executable = script;
    config.model = QStringLiteral("mock/model");
    config.workspace = dir.path();
    config.prompt = QStringLiteral("write the file");
    config.environment.insert(QStringLiteral("MOCK_ACP_WORKSPACE"), dir.path());
    config.environment.insert(QStringLiteral("MOCK_ACP_PERMISSION_DIFF"), QStringLiteral("1"));
    agent.start(config);

    QTRY_VERIFY_WITH_TIMEOUT(finished || !failure.isEmpty(), 20000);
    QVERIFY2(failure.isEmpty(), qPrintable(failure));
    QVERIFY(finished);
    const QJsonObject diff = writeExtra.value(QStringLiteral("diff")).toObject();
    QVERIFY(!diff.isEmpty());
    QVERIFY(diff.value(QStringLiteral("path")).toString().endsWith(QStringLiteral("/written.txt")));
    QCOMPARE(diff.value(QStringLiteral("before")).toString(), QString());
    QCOMPARE(diff.value(QStringLiteral("after")).toString(), QStringLiteral("written by mock\n"));
    QVERIFY(diff.value(QStringLiteral("created")).toBool());
  }

  void compactionSignalFromSessionInfoUpdate()
  {
    const QString script = QFINDTESTDATA(QStringLiteral("fixtures/acp-mock-server.py"));
    QVERIFY(!script.isEmpty());
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    QJsonObject compaction;
    bool finished = false;
    QString failure;
    AcpAgent agent;
    connect(&agent, &AcpAgent::compactionUpdated, &agent,
            [&compaction](const QJsonObject &update) { compaction = update; });
    connect(&agent, &AcpAgent::finished, &agent, [&finished] { finished = true; });
    connect(&agent, &AcpAgent::failed, &agent, [&failure](const QString &message, bool) { failure = message; });
    connect(&agent, &AcpAgent::unavailable, &agent, [&failure](const QString &message) { failure = message; });

    AcpAgent::Config config;
    config.label = QStringLiteral("OpenCode");
    config.executable = script;
    config.model = QStringLiteral("mock/model");
    config.workspace = dir.path();
    config.prompt = QStringLiteral("/compact");
    config.sessionId = QStringLiteral("sess-1");
    config.requireExistingSession = true;
    config.environment.insert(QStringLiteral("MOCK_ACP_WORKSPACE"), dir.path());
    agent.start(config);

    QTRY_VERIFY_WITH_TIMEOUT(finished || !failure.isEmpty(), 20000);
    QVERIFY2(failure.isEmpty(), qPrintable(failure));
    QVERIFY(finished);
    QCOMPARE(compaction.value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
    QCOMPARE(compaction.value(QStringLiteral("summary")).toString(), QStringLiteral("condensed"));
  }

  void requireExistingSessionFailsOnLoadError()
  {
    const QString script = QFINDTESTDATA(QStringLiteral("fixtures/acp-mock-server.py"));
    QVERIFY(!script.isEmpty());
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    QString failure;
    AcpAgent agent;
    connect(&agent, &AcpAgent::unavailable, &agent, [&failure](const QString &message) { failure = message; });
    AcpAgent::Config config;
    config.label = QStringLiteral("OpenCode");
    config.executable = script;
    config.model = QStringLiteral("mock/model");
    config.workspace = dir.path();
    config.prompt = QStringLiteral("/compact");
    config.sessionId = QStringLiteral("missing-session");
    config.requireExistingSession = true;
    config.environment.insert(QStringLiteral("MOCK_ACP_WORKSPACE"), dir.path());
    config.environment.insert(QStringLiteral("MOCK_ACP_LOAD_FAIL"), QStringLiteral("1"));
    agent.start(config);

    QTRY_VERIFY_WITH_TIMEOUT(!failure.isEmpty(), 20000);
    QVERIFY(failure.contains(QStringLiteral("could not load its ACP session")));
    QVERIFY(failure.contains(QStringLiteral("session not found")));
  }

  void openCodeEnvironmentAsksForPermissions()
  {
    const QString script = QFINDTESTDATA(QStringLiteral("fixtures/acp-mock-server.py"));
    QVERIFY(!script.isEmpty());
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile seed(dir.path() + QStringLiteral("/hello.txt"));
    QVERIFY(seed.open(QIODevice::WriteOnly));
    seed.write("hello from file\n");
    seed.close();
    const QString record = dir.path() + QStringLiteral("/env-record.json");

    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("opencode");
    settings.acpHost = true;
    settings.opencodeApiKey = QStringLiteral("sk-test");
    settings.opencodePath = script;
    settings.opencodeModel = QStringLiteral("mock/model");
    settings.sandbox = false;
    settings.permissionRead = true;
    settings.permissionWrite = true;
    settings.permissionCommands = true;
    settings.namedSecrets.insert(QStringLiteral("MOCK_ACP_RECORD_ENV"),
                                QJsonValue(record));
    settings.namedSecrets.insert(
        QStringLiteral("OPENCODE_CONFIG_CONTENT"),
        QJsonValue(QStringLiteral("{\"permission\":{\"bash\":\"allow\"}}")));
    AgentLoop loop(&store, &settings);
    loop.setModelProvider([] { return ModelConfig{}; });

    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
    Message user;
    user.role = QStringLiteral("user");
    user.content = QStringLiteral("hello");
    store.append(id, user);
    AgentLoop::Request request;
    request.sessionId = id;
    request.requestId = QStringLiteral("req-acp-env");
    request.content = user.content;
    QVERIFY(loop.start(request));
    QTRY_VERIFY_WITH_TIMEOUT(!loop.isRunning(id), 20000);

    QFile file(record);
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(record));
    const QJsonObject config = QJsonDocument::fromJson(file.readAll()).object();
    const QJsonObject permission = config.value(QStringLiteral("permission")).toObject();
    QCOMPARE(permission.value(QStringLiteral("edit")).toString(), QStringLiteral("ask"));
    QCOMPARE(permission.value(QStringLiteral("shell")).toString(), QStringLiteral("ask"));
    QCOMPARE(permission.value(QStringLiteral("bash")).toString(), QStringLiteral("allow"));
    // Code Mode wraps every ACP MCP tool inside `execute`; denying it lists
    // the bridge tools directly so each preview call gets its own thread row.
    QCOMPARE(permission.value(QStringLiteral("execute")).toString(), QStringLiteral("deny"));
  }

  void acpCompactionThroughAgentLoop()
  {
    const QString script = QFINDTESTDATA(QStringLiteral("fixtures/acp-mock-server.py"));
    QVERIFY(!script.isEmpty());
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    ConversationStore store(dir.path());
    AppSettings settings;
    settings.agentEngine = QStringLiteral("opencode");
    settings.acpHost = true;
    settings.opencodePath = script;
    settings.opencodeModel = QStringLiteral("mock/model");
    settings.sandbox = false;
    AgentLoop loop(&store, &settings);

    const QString id = store.create(QStringLiteral("Task"), dir.path(), QStringLiteral("agent")).id;
    Session *session = store.find(id);
    QVERIFY(session);
    session->extra[QStringLiteral("opencodeAcpSessionId")] = QStringLiteral("sess-1");
    session->extra[QStringLiteral("opencodeSessionId")] = QStringLiteral("ses_keep");

    bool finished = false;
    bool summarized = false;
    int removed = -1;
    bool automatic = true;
    QString failure;
    connect(&loop, &AgentLoop::compactionFinished, &loop,
            [&](const QString &, bool autoFlag, int count, bool sum) {
              finished = true;
              automatic = autoFlag;
              removed = count;
              summarized = sum;
            });
    connect(&loop, &AgentLoop::compactionFailed, &loop,
            [&](const QString &, bool, const QString &error, int) { failure = error; });

    ModelConfig model;
    model.model = QStringLiteral("opencode/mock/model");
    loop.compactSession(id, model, false);
    QTRY_VERIFY_WITH_TIMEOUT(finished || !failure.isEmpty(), 20000);
    QVERIFY2(failure.isEmpty(), qPrintable(failure));
    QVERIFY(finished);
    QVERIFY(!automatic);
    QCOMPARE(removed, 0);
    QVERIFY(summarized);
    QCOMPARE(store.find(id)->extra.value(QStringLiteral("opencodeAcpSessionId")).toString(),
             QStringLiteral("sess-1"));
  }
};

QTEST_MAIN(TestAcp)
#include "test_acp.moc"
