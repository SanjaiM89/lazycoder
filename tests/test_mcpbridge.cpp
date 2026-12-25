#include "agent/mcpbridge.h"

#include <QtTest>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSet>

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
                                                const McpBridge::DoneFn &done) {
      seenSession = sessionId;
      seenName = name;
      if (args.value(QStringLiteral("image")).toBool()) {
        done(QStringLiteral("captured"), true, QByteArray::fromHex("89504e470d0a1a0a"),
             QStringLiteral("image/png"));
        return;
      }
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
    QSet<QString> toolNames;
    QHash<QString, QJsonObject> teamTools;
    for (const QJsonValue &value : tools) {
      const QJsonObject tool = value.toObject();
      const QString name = tool.value(QStringLiteral("name")).toString();
      toolNames.insert(name);
      if (name == QStringLiteral("read_file")) sawReadFile = true;
      if (name == QStringLiteral("plan_tickets") || name == QStringLiteral("submit_result")
          || name == QStringLiteral("submit_review")) {
        teamTools.insert(name, tool.value(QStringLiteral("inputSchema")).toObject());
      }
    }
    QVERIFY(sawReadFile);
    for (const char *previewTool : {"preview_open", "preview_list", "preview_navigate",
                                    "preview_snapshot", "preview_act", "preview_evaluate",
                                    "preview_close", "preview_screenshot", "preview_console",
                                    "preview_network", "preview_wait", "preview_scroll",
                                    "preview_key", "preview_select", "preview_viewport"}) {
      QVERIFY2(toolNames.contains(QString::fromLatin1(previewTool)), previewTool);
    }
    QCOMPARE(teamTools.size(), 3);
    QVERIFY(teamTools.value(QStringLiteral("plan_tickets")).value(QStringLiteral("properties")).toObject()
                .contains(QStringLiteral("tickets")));
    QVERIFY(teamTools.value(QStringLiteral("submit_result")).value(QStringLiteral("properties")).toObject()
                .contains(QStringLiteral("summary")));
    QVERIFY(teamTools.value(QStringLiteral("submit_review")).value(QStringLiteral("properties")).toObject()
                .contains(QStringLiteral("verdict")));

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

    send(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                     {QStringLiteral("id"), 4},
                     {QStringLiteral("method"), QStringLiteral("tools/call")},
                     {QStringLiteral("params"),
                      QJsonObject{{QStringLiteral("name"), QStringLiteral("preview_screenshot")},
                                  {QStringLiteral("arguments"),
                                   QJsonObject{{QStringLiteral("image"), true}}}}}});
    const QJsonObject imageCalled = readLine();
    const QJsonObject imageResult = imageCalled.value(QStringLiteral("result")).toObject();
    QCOMPARE(imageResult.value(QStringLiteral("isError")).toBool(true), false);
    const QJsonArray imageContent = imageResult.value(QStringLiteral("content")).toArray();
    QCOMPARE(imageContent.size(), 2);
    QCOMPARE(imageContent.at(0).toObject().value(QStringLiteral("type")).toString(),
             QStringLiteral("text"));
    QCOMPARE(imageContent.at(0).toObject().value(QStringLiteral("text")).toString(),
             QStringLiteral("captured"));
    const QJsonObject imageBlock = imageContent.at(1).toObject();
    QCOMPARE(imageBlock.value(QStringLiteral("type")).toString(), QStringLiteral("image"));
    QCOMPARE(imageBlock.value(QStringLiteral("mimeType")).toString(), QStringLiteral("image/png"));
    QCOMPARE(QByteArray::fromBase64(imageBlock.value(QStringLiteral("data")).toString().toLatin1()),
             QByteArray::fromHex("89504e470d0a1a0a"));

    client.closeWriteChannel();
    QVERIFY(client.waitForFinished(5000));
  }
};

QTEST_MAIN(TestMcpBridge)
#include "test_mcpbridge.moc"
