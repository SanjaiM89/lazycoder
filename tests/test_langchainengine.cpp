#include "agent/langchainengine.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace lazycoder;

class TestLangChainEngine : public QObject {
  Q_OBJECT
private:
  QTemporaryDir dir_;

  QString writeWrapper(const QByteArray &body)
  {
    const QString path = dir_.filePath(QStringLiteral("wrapper.py"));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return {};
    file.write(body);
    file.close();
    return path;
  }

  static LangChainEngine::Config config()
  {
    LangChainEngine::Config config;
    config.workspace = QDir::tempPath();
    config.sessionId = QStringLiteral("test-session");
    config.provider = QStringLiteral("openai-compatible");
    config.model = QStringLiteral("mock-model");
    config.apiKey = QStringLiteral("test-key");
    return config;
  }

private slots:
  void initTestCase() { QVERIFY(dir_.isValid()); }

  void streamsTextAndRoundTripsToolCalls()
  {
    const QString wrapper = writeWrapper(R"EOF(
import sys, json
for line in sys.stdin:
    msg = json.loads(line)
    method = msg.get("method")
    mid = msg.get("id")
    if method == "initialize":
        print(json.dumps({"jsonrpc": "2.0", "id": mid, "result": {"status": "ok"}}), flush=True)
    elif method == "run":
        for delta in ("Hel", "lo"):
            print(json.dumps({"jsonrpc": "2.0", "method": "notification",
                              "params": {"type": "textDelta", "data": {"delta": delta}}}), flush=True)
        print(json.dumps({"jsonrpc": "2.0", "method": "notification",
                          "params": {"type": "reasoningDelta", "data": {"delta": "think"}}}), flush=True)
        print(json.dumps({"jsonrpc": "2.0", "method": "notification",
                          "params": {"type": "toolCallRequest",
                                     "data": {"id": "t1", "name": "read_file", "input": {"path": "a.txt"}}}}), flush=True)
        for inner in sys.stdin:
            reply = json.loads(inner)
            if reply.get("params", {}).get("type") == "toolCallResult":
                output = reply["params"]["data"]["output"]
                print(json.dumps({"jsonrpc": "2.0", "method": "notification",
                                  "params": {"type": "textDelta", "data": {"delta": "[" + output + "]"}}}), flush=True)
                break
        print(json.dumps({"jsonrpc": "2.0", "id": mid,
                          "result": {"final_response": "Hello[tool-ok]", "session_id": "s"}}), flush=True)
    elif method == "close":
        print(json.dumps({"jsonrpc": "2.0", "id": mid, "result": {"status": "ok"}}), flush=True)
        break
)EOF");
    QVERIFY(!wrapper.isEmpty());
    qputenv("LAZYCODER_LANGCHAIN_WRAPPER", wrapper.toUtf8());

    LangChainEngine engine;
    QSignalSpy textSpy(&engine, &LangChainEngine::textDelta);
    QSignalSpy reasoningSpy(&engine, &LangChainEngine::reasoningDelta);
    QSignalSpy toolSpy(&engine, &LangChainEngine::toolRequested);
    QSignalSpy finishedSpy(&engine, &LangChainEngine::finished);
    QSignalSpy failedSpy(&engine, &LangChainEngine::failed);

    engine.start(config(), QStringLiteral("hello"));
    QTRY_COMPARE_WITH_TIMEOUT(toolSpy.count(), 1, 10000);
    QCOMPARE(toolSpy.first().at(1).toString(), QStringLiteral("read_file"));

    engine.sendToolResult(QStringLiteral("t1"), QStringLiteral("tool-ok"), false);
    QTRY_COMPARE_WITH_TIMEOUT(finishedSpy.count(), 1, 10000);
    QCOMPARE(failedSpy.count(), 0);
    QCOMPARE(finishedSpy.first().first().toString(), QStringLiteral("Hello[tool-ok]"));
    QCOMPARE(textSpy.count(), 3); // "Hel", "lo", "[tool-ok]"
    QCOMPARE(reasoningSpy.count(), 1);
  }

  void wrapperCrashFailsTheTurn()
  {
    const QString wrapper = writeWrapper("import sys\nsys.exit(3)\n");
    QVERIFY(!wrapper.isEmpty());
    qputenv("LAZYCODER_LANGCHAIN_WRAPPER", wrapper.toUtf8());

    LangChainEngine engine;
    QSignalSpy finishedSpy(&engine, &LangChainEngine::finished);
    QSignalSpy failedSpy(&engine, &LangChainEngine::failed);
    engine.start(config(), QStringLiteral("hello"));
    QTRY_COMPARE_WITH_TIMEOUT(failedSpy.count(), 1, 10000);
    QCOMPARE(finishedSpy.count(), 0);
    QVERIFY(failedSpy.first().first().toString().contains(QStringLiteral("exited unexpectedly")));
  }

  void missingWrapperFails()
  {
    qputenv("LAZYCODER_LANGCHAIN_WRAPPER",
            dir_.filePath(QStringLiteral("does-not-exist.py")).toUtf8());
    LangChainEngine engine;
    QSignalSpy failedSpy(&engine, &LangChainEngine::failed);
    engine.start(config(), QStringLiteral("hello"));
    QCOMPARE(failedSpy.count(), 1);
    QVERIFY(failedSpy.first().first().toString().contains(QStringLiteral("not found")));
  }
};

QTEST_MAIN(TestLangChainEngine)
#include "test_langchainengine.moc"
