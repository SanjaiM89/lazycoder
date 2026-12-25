#include "agent/mcpclient.h"

#include <QtTest>

using namespace lazycoder;

// Drives the MCP client against tests/fixtures/mcp-mock-server.sh: the whole
// initialize -> tools/list -> tools/call exchange runs over a real process.
class TestMcp : public QObject {
  Q_OBJECT
private slots:
  void listsAndCallsTools()
  {
    const QString script = QFINDTESTDATA("fixtures/mcp-mock-server.sh");
    QVERIFY2(!script.isEmpty(), "mock MCP server not found");

    McpServerConfig config;
    config.name = QStringLiteral("mock");
    config.command = script;
    McpClient client(config);

    QVector<McpTool> tools;
    bool gotTools = false;
    connect(&client, &McpClient::toolsListed, this,
            [&](const QString &, const QVector<McpTool> &list) {
              tools = list;
              gotTools = true;
            });
    QString output;
    bool gotResult = false;
    bool resultOk = false;
    connect(&client, &McpClient::toolResult, this,
            [&](const QString &, const QString &, const QString &text, bool ok, int,
                const QByteArray &, const QString &) {
              output = text;
              resultOk = ok;
              gotResult = true;
            });
    connect(&client, &McpClient::failed, this,
            [&](const QString &, const QString &message) { qWarning("mcp failed: %s", qPrintable(message)); });

    client.start();
    QTRY_VERIFY_WITH_TIMEOUT(gotTools, 8000);
    QCOMPARE(tools.size(), 1);
    QCOMPARE(tools.first().name, QStringLiteral("echo"));
    QCOMPARE(tools.first().qualifiedName(), QStringLiteral("mock__echo"));

    client.callTool(QStringLiteral("echo"), QJsonObject{{QStringLiteral("text"), QStringLiteral("hi")}});
    QTRY_VERIFY_WITH_TIMEOUT(gotResult, 8000);
    QVERIFY(resultOk);
    QCOMPARE(output, QStringLiteral("pong"));
    client.stop();
  }
};

QTEST_MAIN(TestMcp)
#include "test_mcp.moc"
