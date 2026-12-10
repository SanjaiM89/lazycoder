#include "agent/mcpbridge.h"

#include <QtTest>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QProcessEnvironment>

using namespace lazycoder;

class TestMcpBridge : public QObject {
  Q_OBJECT
private slots:
  void clientRoundTripsToolCalls()
  {
    QString seenSession;
    QString seenName;
    McpBridge bridge([&seenSession, &seenName](const QString &sessionId, const QString &name,
                                                const QJsonObject &args,
                                                const std::function<void(const QString &, bool)> &done) {
      seenSession = sessionId;
      seenName = name;
      done(QStringLiteral("echo:") + args.value(QStringLiteral("text")).toString(), true);
    });
    QVERIFY(bridge.listening());
    const QString token = bridge.tokenFor(QStringLiteral("session-1"));
    QCOMPARE(bridge.tokenFor(QStringLiteral("session-1")), token); // reused

    const QString binary = QCoreApplication::applicationDirPath() + QStringLiteral("/lazycoder");
    QVERIFY2(QFileInfo::exists(binary), qPrintable(binary));

    QProcess client;
    client.setProgram(binary);
    client.setArguments({QStringLiteral("--mcp-bridge")});
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("LAZYCODER_MCP_PORT"), QString::number(bridge.port()));
    env.insert(QStringLiteral("LAZYCODER_MCP_TOKEN"), token);
    client.setProcessEnvironment(env);
    client.start();
    QVERIFY(client.waitForStarted(5000));

    const auto send = [&client](const QJsonObject &message) {
      client.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
    };
    // Pump the event loop while waiting: the bridge server lives in this
    // process, so blocking waits would deadlock against it.
    const auto readLine = [&client]() -> QJsonObject {
      QElapsedTimer timer;
      timer.start();
      while (!client.canReadLine() && timer.elapsed() < 10000) {
        QCoreApplication::processEvents();
        QTest::qWait(10);
      }
      if (!client.canReadLine()) return QJsonObject();
      return QJsonDocument::fromJson(client.readLine()).object();
    };

    send(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                     {QStringLiteral("id"), 1},
                     {QStringLiteral("method"), QStringLiteral("initialize")},
                     {QStringLiteral("params"),
                      QJsonObject{{QStringLiteral("protocolVersion"), QStringLiteral("2024-11-05")}}}});
    const QJsonObject init = readLine();
    QCOMPARE(init.value(QStringLiteral("id")).toDouble(), 1.0);
    QCOMPARE(init.value(QStringLiteral("result")).toObject()
                 .value(QStringLiteral("serverInfo")).toObject().value(QStringLiteral("name")).toString(),
             QStringLiteral("lazycoder-tools"));

    send(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                     {QStringLiteral("id"), 2},
                     {QStringLiteral("method"), QStringLiteral("tools/list")}});
    const QJsonObject listed = readLine();
    const QJsonArray tools = listed.value(QStringLiteral("result")).toObject().value(QStringLiteral("tools")).toArray();
    bool sawReadFile = false;
    for (const QJsonValue &value : tools) {
      if (value.toObject().value(QStringLiteral("name")).toString() == QStringLiteral("read_file")) {
        sawReadFile = true;
      }
    }
    QVERIFY(sawReadFile);

    send(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                     {QStringLiteral("id"), 3},
                     {QStringLiteral("method"), QStringLiteral("tools/call")},
                     {QStringLiteral("params"),
                      QJsonObject{{QStringLiteral("name"), QStringLiteral("echo_tool")},
                                  {QStringLiteral("arguments"),
                                   QJsonObject{{QStringLiteral("text"), QStringLiteral("hi")}}}}}});
    const QJsonObject called = readLine();
    const QJsonObject result = called.value(QStringLiteral("result")).toObject();
    QCOMPARE(result.value(QStringLiteral("isError")).toBool(true), false);
    const QJsonArray content = result.value(QStringLiteral("content")).toArray();
    QCOMPARE(content.size(), 1);
    QCOMPARE(content.first().toObject().value(QStringLiteral("text")).toString(),
             QStringLiteral("echo:hi"));
    QCOMPARE(seenSession, QStringLiteral("session-1"));
    QCOMPARE(seenName, QStringLiteral("echo_tool"));

    client.closeWriteChannel();
    QVERIFY(client.waitForFinished(5000));
  }
};

QTEST_MAIN(TestMcpBridge)
#include "test_mcpbridge.moc"
