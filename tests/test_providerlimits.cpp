#include "platform/providerlimits.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtConcurrent>
#include <QtTest>

using namespace lazycoder;

class TestProviderLimits : public QObject {
  Q_OBJECT
private slots:
  void init()
  {
    qunsetenv("OPENAI_API_KEY");
    qunsetenv("ANTHROPIC_API_KEY");
    qunsetenv("ANTHROPIC_AUTH_TOKEN");
  }

  void parsesClaudeSubscriptionWindows()
  {
    const QByteArray json = R"({
      "five_hour": {"utilization": 33.0, "resets_at": "2026-04-11T07:00:00.528743+00:00"},
      "seven_day": {"utilization": 13.0, "resets_at": "2026-04-17T00:59:59.951713+00:00"},
      "seven_day_opus": null,
      "seven_day_sonnet": {"utilization": 1.0, "resets_at": "2026-04-16T03:00:00.951719+00:00"},
      "extra_usage": {"is_enabled": true, "monthly_limit": 100.0, "used_credits": 25.0, "utilization": 25.0}
    })";
    const ProviderLimitInfo info = parseClaudeUsageJson(json);
    QCOMPARE(info.billing, QStringLiteral("subscription"));
    QCOMPARE(info.windows.size(), 4);
    QCOMPARE(info.windows.at(0).label, QStringLiteral("5-hour limit"));
    QCOMPARE(info.windows.at(0).usedPercent, 33.0);
    QVERIFY(info.windows.at(0).resetAtMs > 0);
    QCOMPARE(info.windows.at(1).label, QStringLiteral("Weekly limit"));
    QCOMPARE(info.windows.at(1).usedPercent, 13.0);
    QCOMPARE(info.windows.at(2).label, QStringLiteral("Weekly \u00b7 Sonnet"));
    QCOMPARE(info.windows.at(3).label, QStringLiteral("Monthly credits"));
    QCOMPARE(info.windows.at(3).usedPercent, 25.0);
  }

  void parsesOpenCodeGoAndApiKeyModes()
  {
    const QByteArray json = R"({
      "usage": {
        "rolling": {"status": "ok", "percent": 30, "resetsAt": "2026-11-21T15:00:00.000Z"},
        "weekly": {"status": "rate-limited", "percent": 100, "resetsAt": "2026-11-23T00:00:00.000Z"},
        "monthly": {"status": "ok", "percent": 50, "resetsAt": "2026-12-01T00:00:00.000Z"}
      }
    })";
    const ProviderLimitInfo info = parseOpenCodeUsageJson(json, 200);
    QCOMPARE(info.billing, QStringLiteral("subscription"));
    QCOMPARE(info.plan, QStringLiteral("Go"));
    QCOMPARE(info.windows.size(), 3);
    QCOMPARE(info.windows.at(0).label, QStringLiteral("5-hour limit"));
    QCOMPARE(info.windows.at(0).usedPercent, 30.0);
    QVERIFY(info.windows.at(0).resetAtMs > 0);
    QCOMPARE(info.windows.at(1).status, QStringLiteral("rate-limited"));
    QCOMPARE(info.windows.at(1).usedPercent, 100.0);
    QCOMPARE(info.windows.at(2).label, QStringLiteral("Monthly limit"));

    const ProviderLimitInfo payg = parseOpenCodeUsageJson(QByteArray(), 403);
    QCOMPARE(payg.billing, QStringLiteral("api-key"));
    QVERIFY(payg.note.contains(QStringLiteral("pay-as-you-go")));
    const ProviderLimitInfo invalid = parseOpenCodeUsageJson(QByteArray(), 401);
    QCOMPARE(invalid.billing, QStringLiteral("api-key"));
  }

  void parsesAntigravityGroupsAndTextFallback()
  {
    const QByteArray json = R"({
      "status": "SUCCESS",
      "response": "Gemini Models\tWeekly Limit Remaining\t100%\t2027-01-01T08:43:19Z\nGemini Models\tFive Hour Limit Remaining\t100%\t2026-12-29T20:00:58Z\n",
      "command": {"name": "usage", "data": {"groups": [{"name": "Gemini Models", "buckets": [
        {"id": "gemini-weekly", "name": "Weekly Limit Remaining", "window": "weekly", "remaining_fraction": 0.25, "reset_time": "2027-01-01T08:43:19Z"},
        {"id": "gemini-5h", "name": "Five Hour Limit Remaining", "window": "5h", "remaining_fraction": 1.0, "reset_time": "2026-12-29T20:01:25Z"}
      ]}]}}
    })";
    const ProviderLimitInfo info = parseAntigravityUsageJson(json);
    QCOMPARE(info.billing, QStringLiteral("subscription"));
    QCOMPARE(info.plan, QStringLiteral("Gemini Models"));
    QCOMPARE(info.windows.size(), 2);
    QCOMPARE(info.windows.at(0).label, QStringLiteral("Weekly limit"));
    QCOMPARE(info.windows.at(0).usedPercent, 75.0);
    QVERIFY(info.windows.at(0).resetAtMs > 0);
    QCOMPARE(info.windows.at(1).label, QStringLiteral("5-hour limit"));
    QCOMPARE(info.windows.at(1).usedPercent, 0.0);

    const QByteArray textOnly = R"({"status":"SUCCESS","response":"Gemini Models\tWeekly Limit Remaining\t40%\t2027-01-01T08:43:19Z\nGemini Models\tFive Hour Limit Remaining\t0%\t2026-12-29T20:00:58Z\n"})";
    const ProviderLimitInfo fallback = parseAntigravityUsageJson(textOnly);
    QCOMPARE(fallback.windows.size(), 2);
    QCOMPARE(fallback.windows.at(0).usedPercent, 60.0);
    QCOMPARE(fallback.windows.at(1).status, QStringLiteral("rate-limited"));
  }

  void parsesCodexWindowsAndCredits()
  {
    const QByteArray json = R"({
      "plan_type": "plus",
      "rate_limit": {
        "allowed": true,
        "limit_reached": false,
        "primary_window": {"used_percent": 9, "limit_window_seconds": 18000, "reset_at": 1784530149},
        "secondary_window": {"used_percent": 42, "limit_window_seconds": 604800, "reset_after_seconds": 3600}
      },
      "additional_rate_limits": [
        {"id": "codex-spark", "title": "Codex Spark",
         "primary_window": {"used_percent": 10, "limit_window_seconds": 18000, "reset_at": 1784530149}}
      ],
      "credits": {"has_credits": true, "unlimited": false}
    })";
    const ProviderLimitInfo info = parseCodexUsageJson(json);
    QCOMPARE(info.billing, QStringLiteral("subscription"));
    QCOMPARE(info.plan, QStringLiteral("Plus"));
    QCOMPARE(info.windows.size(), 3);
    QCOMPARE(info.windows.at(0).label, QStringLiteral("5-hour limit"));
    QCOMPARE(info.windows.at(0).usedPercent, 9.0);
    QVERIFY(info.windows.at(0).resetAtMs > 0);
    QCOMPARE(info.windows.at(1).label, QStringLiteral("Weekly limit"));
    QCOMPARE(info.windows.at(1).usedPercent, 42.0);
    QVERIFY(info.windows.at(1).resetAtMs > 0);
    QCOMPARE(info.windows.at(2).label, QStringLiteral("Codex Spark \u00b7 5-hour limit"));
  }

  void openCodeCollectorQueriesGoUsageEndpoint()
  {
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));
    QByteArray request;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&server, &request] {
      while (QTcpSocket *socket = server.nextPendingConnection()) {
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, &request] {
          request += socket->readAll();
          if (!request.contains("\r\n\r\n")) return;
          const QByteArray body = R"({"usage":{
            "rolling":{"status":"ok","percent":12,"resetsAt":"2026-12-29T23:00:00.000Z"},
            "weekly":{"status":"ok","percent":34,"resetsAt":"2027-01-05T00:00:00.000Z"},
            "monthly":{"status":"ok","percent":56,"resetsAt":"2027-01-01T00:00:00.000Z"}}})";
          socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                        + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
          socket->disconnectFromHost();
        });
      }
    });
    const QString url = QStringLiteral("http://127.0.0.1:%1/usage").arg(server.serverPort());
    qputenv("LAZYCODER_OPENCODE_USAGE_URL", url.toUtf8());
    QFuture<ProviderLimitInfo> future =
        QtConcurrent::run([] { return collectOpenCodeLimits(QStringLiteral("go-test-key")); });
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), 5000);
    const ProviderLimitInfo info = future.result();
    QCOMPARE(info.billing, QStringLiteral("subscription"));
    QCOMPARE(info.plan, QStringLiteral("Go"));
    QCOMPARE(info.windows.size(), 3);
    QCOMPARE(info.windows.at(0).usedPercent, 12.0);
    QCOMPARE(info.windows.at(2).label, QStringLiteral("Monthly limit"));
    const QByteArray lowerRequest = request.toLower();
    QVERIFY(lowerRequest.contains("authorization:"));
    QVERIFY(lowerRequest.contains("bearer go-test-key"));
    qunsetenv("LAZYCODER_OPENCODE_USAGE_URL");
  }

  void antigravityCollectorRunsCliAndParsesQuota()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString script = dir.filePath(QStringLiteral("fake-agy"));
    QFile file(script);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(R"(#!/bin/sh
cat <<'EOF'
{"status":"SUCCESS","response":"Gemini Models\tWeekly Limit Remaining\t80%\t2027-01-01T08:43:19Z\n","command":{"name":"usage","data":{"groups":[{"name":"Gemini Models","buckets":[{"id":"gemini-weekly","name":"Weekly Limit Remaining","window":"weekly","remaining_fraction":0.8,"reset_time":"2027-01-01T08:43:19Z"},{"id":"gemini-5h","name":"Five Hour Limit Remaining","window":"5h","remaining_fraction":0.5,"reset_time":"2026-12-29T20:00:58Z"}]}]}}}
EOF
)");
    file.close();
    QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    qputenv("LAZYCODER_AGY_BIN", script.toUtf8());
    const ProviderLimitInfo info = collectAntigravityLimits(QString());
    qunsetenv("LAZYCODER_AGY_BIN");
    QCOMPARE(info.billing, QStringLiteral("subscription"));
    QCOMPARE(info.plan, QStringLiteral("Gemini Models"));
    QCOMPARE(info.windows.size(), 2);
    QCOMPARE(info.windows.at(0).usedPercent, 20.0);
    QCOMPARE(info.windows.at(1).label, QStringLiteral("5-hour limit"));
    QCOMPARE(info.windows.at(1).usedPercent, 50.0);
  }

  void codexCollectorFallsBackToSessionSnapshot()
  {
    QTemporaryDir codexHome;
    QVERIFY(codexHome.isValid());
    qputenv("LAZYCODER_CODEX_HOME", codexHome.path().toUtf8());
    const QString sessions = codexHome.path() + QStringLiteral("/sessions/2026/12/29");
    QVERIFY(QDir().mkpath(sessions));
    QFile file(sessions + QStringLiteral("/rollout-snapshot.jsonl"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QJsonObject payload{
        {QStringLiteral("type"), QStringLiteral("token_count")},
        {QStringLiteral("rate_limits"),
         QJsonObject{{QStringLiteral("primary"),
                      QJsonObject{{QStringLiteral("used_percent"), 93.0},
                                  {QStringLiteral("window_minutes"), 10080},
                                  {QStringLiteral("resets_at"), 1792383934}}},
                     {QStringLiteral("secondary"),
                      QJsonObject{{QStringLiteral("used_percent"), 12.0},
                                  {QStringLiteral("window_minutes"), 300},
                                  {QStringLiteral("resets_at"), 1792383934}}}}}};
    const QJsonObject line{{QStringLiteral("type"), QStringLiteral("event_msg")},
                           {QStringLiteral("payload"), payload}};
    file.write(QJsonDocument(line).toJson(QJsonDocument::Compact) + "\n");
    file.close();

    const ProviderLimitInfo info = collectCodexLimits();
    QCOMPARE(info.billing, QStringLiteral("subscription"));
    QCOMPARE(info.windows.size(), 2);
    QCOMPARE(info.windows.at(0).label, QStringLiteral("Weekly limit"));
    QCOMPARE(info.windows.at(0).usedPercent, 93.0);
    QCOMPARE(info.windows.at(1).label, QStringLiteral("5-hour limit"));
    QCOMPARE(info.windows.at(1).usedPercent, 12.0);
    QVERIFY(info.note.contains(QStringLiteral("snapshot")));

    const ProviderLimitInfo claudeKey = collectClaudeLimits(QStringLiteral("sk-ant-test"));
    QCOMPARE(claudeKey.billing, QStringLiteral("api-key"));
    const ProviderLimitInfo openCodeFree = collectOpenCodeLimits(QString());
    QCOMPARE(openCodeFree.billing, QStringLiteral("free"));
  }
};

QTEST_MAIN(TestProviderLimits)
#include "test_providerlimits.moc"
