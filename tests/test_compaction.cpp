#include "agent/agentloop.h"
#include "core/settings.h"
#include "ui/threadview.h"
#include "fake_summary_server.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace lazycoder;

namespace {

QJsonArray messagesJson(const Session &session)
{
  QJsonArray out;
  for (const Message &m : session.messages) out.append(m.toJson());
  return out;
}

void appendConversation(ConversationStore &store, const QString &id, int count,
                        const QString &prefix = QStringLiteral("msg"))
{
  for (int i = 0; i < count; ++i) {
    Message m;
    m.role = (i % 2 == 0) ? QStringLiteral("user") : QStringLiteral("assistant");
    m.content = QStringLiteral("%1 %2 unique content for compaction").arg(prefix).arg(i);
    store.append(id, m);
  }
}

struct Fixture {
  QTemporaryDir dataDir;
  QTemporaryDir storeDir;
  ConversationStore store{storeDir.path()};
  AppSettings settings;
  std::unique_ptr<AgentLoop> loop;
  QString sessionId;

  Fixture()
  {
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
    store.load();
    settings.agentEngine = QStringLiteral("local");
    loop = std::make_unique<AgentLoop>(&store, &settings);
    sessionId = store.create(QStringLiteral("Compaction"), storeDir.path(),
                             QStringLiteral("agent")).id;
  }
};

} // namespace

class CompactionTest : public QObject {
  Q_OBJECT
private slots:
  void init() { qputenv("LAZYCODER_COMPACTION_TIMEOUT_MS", "400"); }
  void cleanup() { qunsetenv("LAZYCODER_COMPACTION_TIMEOUT_MS"); }

  void failedCompactionsNeverModifyHistory()
  {
    struct Mode { const char *name; int status; QString content; int delay; bool silent; bool missing; };
    const QVector<Mode> modes{
        {"missing-model", 200, QString(), 0, false, true},
        {"http-500", 500, QString(), 0, false, false},
        {"timeout", 200, QString(), 2000, false, false},
        {"empty", 200, QStringLiteral("   "), 0, false, false},
        {"invalid", 200, QStringLiteral("{\"error\":\"bad\"}"), 0, false, false},
        {"overflow", 400, QString(), 0, false, false},
    };
    for (const Mode &mode : modes) {
      Fixture f;
      appendConversation(f.store, f.sessionId, 10, QString::fromLatin1(mode.name));
      const QJsonArray before = messagesJson(*f.store.find(f.sessionId));
      const int beforeCount = f.store.find(f.sessionId)->messages.size();

      FakeSummaryServer server;
      if (!mode.missing) {
        QVERIFY(server.start());
        const Mode m = mode;
        server.setHandler([m](const QByteArray &) {
          FakeSummaryServer::Reply r;
          r.status = m.status;
          r.content = m.content;
          r.delayMs = m.delay;
          r.silent = m.silent;
          if (m.status == 400)
            r.rawBody = QByteArrayLiteral("{\"error\":{\"message\":\"context length exceeded\",\"code\":\"context_length_exceeded\"}}");
          return r;
        });
      }
      ModelConfig model;
      if (!mode.missing) {
        model.baseUrl = server.baseUrl();
        model.apiKey = QStringLiteral("test-key");
        model.model = QStringLiteral("mock/vendor-model");
      }
      QSignalSpy failed(&*f.loop, &AgentLoop::compactionFailed);
      bool doneCalled = false;
      bool doneCompacted = true;
      int doneRemoved = -1;
      f.loop->compactSession(f.sessionId, model, true,
                             [&](bool compacted, int removed, bool) {
                               doneCalled = true;
                               doneCompacted = compacted;
                               doneRemoved = removed;
                             });
      QTRY_VERIFY_WITH_TIMEOUT(failed.count() + (doneCalled ? 1 : 0) > 0, 5000);
      if (!doneCalled) {
        QTRY_VERIFY_WITH_TIMEOUT(failed.count() > 0, 5000);
      }
      QVERIFY2(doneCalled, mode.name);
      QVERIFY2(!doneCompacted, mode.name);
      QCOMPARE(doneRemoved, 0);
      QVERIFY2(failed.count() >= 1, mode.name);
      const QString error = failed.last().at(2).toString();
      QVERIFY2(!error.trimmed().isEmpty(), mode.name);
      const Session *after = f.store.find(f.sessionId);
      QCOMPARE(after->messages.size(), beforeCount);
      QCOMPARE(messagesJson(*after), before);
      QVERIFY(!after->extra.contains(QStringLiteral("compactedArchive")));
      QVERIFY(!f.loop->isCompacting(f.sessionId));
    }
  }

  void automaticCompactionFailureStopsTurnWithError()
  {
    Fixture f;
    appendConversation(f.store, f.sessionId, 8, QStringLiteral("auto"));
    for (Message &m : f.store.find(f.sessionId)->messages) m.content += QString(6000, QLatin1Char('x'));
    FakeSummaryServer server;
    QVERIFY(server.start());
    server.setHandler([](const QByteArray &) {
      FakeSummaryServer::Reply r;
      r.status = 500;
      return r;
    });
    const QJsonArray before = messagesJson(*f.store.find(f.sessionId));
    QSignalSpy failed(&*f.loop, &AgentLoop::turnFailed);
    AgentLoop::Request request;
    request.sessionId = f.sessionId;
    request.requestId = QStringLiteral("req-auto");
    request.content = QStringLiteral("latest user request stays");
    request.model.baseUrl = server.baseUrl();
    request.model.apiKey = QStringLiteral("test-key");
    request.model.model = QStringLiteral("vendor/model-intact");
    request.model.contextLimit = 200; // force automatic compaction (threshold floor 8000 tokens)
    QVERIFY(f.loop->start(request));
    QTRY_VERIFY_WITH_TIMEOUT(failed.count() > 0, 15000);
    QCOMPARE(failed.first().at(1).toString(), QStringLiteral("req-auto"));
    const QString autoError = failed.first().at(2).toString();
    QVERIFY2(!autoError.trimmed().isEmpty() && autoError != QStringLiteral("Stopped")
                 && (autoError.contains(QStringLiteral("request"), Qt::CaseInsensitive)
                     || autoError.contains(QStringLiteral("failed"), Qt::CaseInsensitive)
                     || autoError.contains(QStringLiteral("vendor/model-intact"))),
             qPrintable(autoError));
    QVERIFY(!failed.first().at(3).toBool()); // not aborted; retry available
    const Session *after = f.store.find(f.sessionId);
    // No stored new user message and no removed/replaced older history.
    QCOMPARE(after->messages.size(), 8);
    QCOMPARE(messagesJson(*after), before);
    QVERIFY(!f.loop->isRunning(f.sessionId));
  }

  void chunkedSummaryCoversEveryMessageAndMerges()
  {
    Fixture f;
    for (int i = 0; i < 200; ++i) {
      Message m;
      m.role = (i % 2 == 0) ? QStringLiteral("user") : QStringLiteral("assistant");
      m.content = QStringLiteral("MARKER_%1 ").arg(i, 3, 10, QLatin1Char('0'))
          + QString(90, QLatin1Char('a' + (i % 20)));
      f.store.append(f.sessionId, m);
    }
    FakeSummaryServer server;
    QVERIFY(server.start());
    int chunkNumber = 0;
    server.setHandler([&chunkNumber](const QByteArray &body) {
      const QString content = QJsonDocument::fromJson(body).object()
                                  .value(QStringLiteral("messages")).toArray().first().toObject()
                                  .value(QStringLiteral("content")).toString();
      if (content.contains(QStringLiteral("merging chunk summaries")))
        return FakeSummaryServer::summaryReply(
            QStringLiteral("FINAL_MERGED_SUMMARY Goal decisions files state errors open questions next steps"));
      const int n = ++chunkNumber;
      return FakeSummaryServer::summaryReply(
          QStringLiteral("CHUNK_SUMMARY_%1 Goal decisions files state errors open questions next steps").arg(n));
    });
    ModelConfig model;
    model.baseUrl = server.baseUrl();
    model.apiKey = QStringLiteral("test-key");
    model.model = QStringLiteral("vendor/model-intact");
    model.contextLimit = 2000; // small budget forces chunking

    QSignalSpy finished(&*f.loop, &AgentLoop::compactionFinished);
    QSignalSpy failed(&*f.loop, &AgentLoop::compactionFailed);
    f.loop->compactSession(f.sessionId, model, false);
    QTRY_VERIFY_WITH_TIMEOUT(finished.count() + failed.count() > 0, 10000);
    QVERIFY2(failed.isEmpty(), qPrintable(failed.isEmpty() ? QString() : failed.first().at(2).toString()));
    QCOMPARE(finished.first().at(2).toInt(), 198); // last user/assistant pair retained

    const QStringList allPrompts = server.prompts();
    QVERIFY(allPrompts.size() >= 3);
    const Session *after = f.store.find(f.sessionId);
    const QJsonObject meta = after->messages.first().extra.value(QStringLiteral("compaction")).toObject();
    QCOMPARE(meta.value(QStringLiteral("summarized")).toBool(), true);
    const QString archiveFile = meta.value(QStringLiteral("archiveFile")).toString();
    QVERIFY(!archiveFile.isEmpty());
    QFile archive(archiveFile);
    QVERIFY(archive.open(QIODevice::ReadOnly));
    const QJsonArray archived = QJsonDocument::fromJson(archive.readAll()).object()
                                    .value(QStringLiteral("messages")).toArray();
    QCOMPARE(archived.size(), 198);
    QStringList chunkPrompts;
    QString mergePrompt;
    for (const QString &prompt : allPrompts) {
      if (prompt.contains(QStringLiteral("merging chunk summaries"))) mergePrompt = prompt;
      else chunkPrompts.append(prompt);
    }
    QVERIFY(!mergePrompt.isEmpty());
    // Every archived message marker appears in a chunk prompt.
    const QString joinedChunks = chunkPrompts.join(QLatin1Char('\n'));
    for (const QJsonValue &v : archived) {
      const QString content = v.toObject().value(QStringLiteral("content")).toString();
      const int at = content.indexOf(QStringLiteral("MARKER_"));
      const QString marker = content.mid(at, 10);
      QVERIFY2(joinedChunks.contains(marker), qPrintable(marker));
    }
    // Merge prompt contains every chunk summary.
    for (const QString &prompt : chunkPrompts) {
      Q_UNUSED(prompt);
    }
    for (int i = 1; i <= chunkNumber; ++i)
      QVERIFY2(mergePrompt.contains(QStringLiteral("CHUNK_SUMMARY_%1").arg(i)), qPrintable(QString::number(i)));
    QVERIFY(after->messages.first().content.contains(QStringLiteral("FINAL_MERGED_SUMMARY")));
    QCOMPARE(after->messages.first().extra.value(QStringLiteral("compaction")).toObject()
                 .value(QStringLiteral("summary")).toString(),
             QStringLiteral("FINAL_MERGED_SUMMARY Goal decisions files state errors open questions next steps"));
    QVERIFY(meta.value(QStringLiteral("tokensBefore")).toInt() > 0);
    QVERIFY(meta.value(QStringLiteral("tokensAfter")).toInt() >= 0);
  }

  void consecutiveCompactionsPreserveCompletePreviousSummary()
  {
    Fixture f;
    appendConversation(f.store, f.sessionId, 10, QStringLiteral("v1"));
    const QString previousSummary = QStringLiteral("SUMMARY_V1_TOKEN ")
        + QString(5000, QLatin1Char('s')) + QStringLiteral(" PREVIOUS_TAIL_TOKEN");
    FakeSummaryServer server;
    QVERIFY(server.start());
    int responseIndex = 0;
    server.setHandler([&](const QByteArray &) {
      responseIndex++;
      if (responseIndex == 1)
        return FakeSummaryServer::summaryReply(previousSummary);
      return FakeSummaryServer::summaryReply(
          QStringLiteral("SUMMARY_V2_UPDATED Goal decisions files state errors open questions next steps"));
    });
    ModelConfig model;
    model.baseUrl = server.baseUrl();
    model.apiKey = QStringLiteral("test-key");
    model.model = QStringLiteral("vendor/model-intact");
    model.contextLimit = 200000;
    QSignalSpy finished(&*f.loop, &AgentLoop::compactionFinished);
    f.loop->compactSession(f.sessionId, model, false);
    QTRY_VERIFY_WITH_TIMEOUT(finished.count() > 0, 8000);
    QCOMPARE(finished.first().at(2).toInt(), 8);
    QVERIFY(f.store.find(f.sessionId)->messages.first().content.contains(previousSummary));

    appendConversation(f.store, f.sessionId, 10, QStringLiteral("v2"));
    server.clearRequests();
    responseIndex = 10; // all requests in second compaction return V2
    finished.clear();
    f.loop->compactSession(f.sessionId, model, false);
    QTRY_VERIFY_WITH_TIMEOUT(finished.count() > 0, 8000);
    QVERIFY(!server.requests().isEmpty());
    bool sawCompletePrevious = false;
    for (const QString &prompt : server.prompts()) {
      if (prompt.contains(previousSummary)) sawCompletePrevious = true;
    }
    QVERIFY2(sawCompletePrevious, "second compaction must include the complete previous summary");
    const Session *after = f.store.find(f.sessionId);
    QVERIFY(after->messages.first().content.contains(QStringLiteral("SUMMARY_V2_UPDATED")));
    QVERIFY(!after->messages.first().content.contains(QStringLiteral("PREVIOUS_TAIL_TOKEN")));
    const QJsonObject archive = after->extra.value(QStringLiteral("compactedArchive")).toObject();
    QVERIFY(!archive.value(QStringLiteral("file")).toString().isEmpty());
    QVERIFY(after->extra.contains(QStringLiteral("compactionArchiveStack")));
    QCOMPARE(after->extra.value(QStringLiteral("compactionArchiveStack")).toArray().size(), 1);
  }

  void archivePreservesCompleteDataAndUndoRestores()
  {
    Fixture f;
    appendConversation(f.store, f.sessionId, 8, QStringLiteral("pre"));
    Message toolMessage;
    toolMessage.role = QStringLiteral("assistant");
    toolMessage.content = QStringLiteral("Reading files");
    ToolCall call;
    call.id = QStringLiteral("call-1");
    call.name = QStringLiteral("read_file");
    call.status = QStringLiteral("done");
    call.input = QJsonObject{{QStringLiteral("path"), QStringLiteral("/tmp/project/src/a.cpp")}};
    call.output = QStringLiteral("UNIQUE_TOOL_OUTPUT ") + QString(4 * 1024 * 1024 + 128, QLatin1Char('z'));
    toolMessage.toolCalls.append(call);
    f.store.append(f.sessionId, toolMessage);
    appendConversation(f.store, f.sessionId, 6, QStringLiteral("post"));
    const QJsonArray before = messagesJson(*f.store.find(f.sessionId));
    const int toolIndex = 8;

    FakeSummaryServer server;
    QVERIFY(server.start());
    server.setHandler([](const QByteArray &) {
      return FakeSummaryServer::summaryReply(
          QStringLiteral("Goal summary decisions files state errors open questions next steps"));
    });
    ModelConfig model;
    model.baseUrl = server.baseUrl();
    model.apiKey = QStringLiteral("test-key");
    model.model = QStringLiteral("vendor/model-intact");
    model.contextLimit = 200000; // 160k char chunks => ~26 requests for the 4 MB output
    QSignalSpy finished(&*f.loop, &AgentLoop::compactionFinished);
    f.loop->compactSession(f.sessionId, model, false);
    QTRY_VERIFY_WITH_TIMEOUT(finished.count() > 0, 20000);
    const Session *after = f.store.find(f.sessionId);
    const QJsonObject meta = after->messages.first().extra.value(QStringLiteral("compaction")).toObject();
    const QString archiveFile = meta.value(QStringLiteral("archiveFile")).toString();
    QFile archive(archiveFile);
    QVERIFY(archive.open(QIODevice::ReadOnly));
    const QByteArray archiveBytes = archive.readAll();
    QVERIFY(archiveBytes.size() > 4 * 1024 * 1024);
    const QJsonArray archived = QJsonDocument::fromJson(archiveBytes).object()
                                    .value(QStringLiteral("messages")).toArray();
    bool foundCall = false;
    for (const QJsonValue &v : archived) {
      const QJsonObject o = v.toObject();
      for (const QJsonValue &c : o.value(QStringLiteral("toolCalls")).toArray()) {
        const QJsonObject co = c.toObject();
        if (co.value(QStringLiteral("id")).toString() == QStringLiteral("call-1")) {
          foundCall = true;
          QCOMPARE(co.value(QStringLiteral("output")).toString(),
                   QStringLiteral("UNIQUE_TOOL_OUTPUT ") + QString(4 * 1024 * 1024 + 128, QLatin1Char('z')));
          QCOMPARE(co.value(QStringLiteral("input")).toObject().value(QStringLiteral("path")).toString(),
                   QStringLiteral("/tmp/project/src/a.cpp"));
        }
      }
    }
    QVERIFY(foundCall);
    Q_UNUSED(toolIndex);
    QVERIFY(after->messages.size() < before.size());
    const int restored = f.loop->restoreLastCompaction(f.sessionId);
    QVERIFY(restored > 0);
    QCOMPARE(messagesJson(*f.store.find(f.sessionId)), before);
  }

  void newExternalEngineSessionReceivesSummaryAndRetainedConversation()
  {
    Fixture f;
    const QString capture = f.dataDir.path() + QStringLiteral("/capture.txt");
    const QString fake = f.dataDir.path() + QStringLiteral("/fake-opencode.py");
    {
      QFile script(fake);
      QVERIFY(script.open(QIODevice::WriteOnly));
      script.write(QStringLiteral(
          "#!/usr/bin/env python3\n"
          "import sys, json\n"
          "open(%1, 'w').write('\\n'.join(sys.argv[1:]))\n"
          "print(json.dumps({'type':'text','sessionID':'s1','part':{'type':'text','id':'p1','text':'ok'}}))\n"
          "print(json.dumps({'type':'step_finish','sessionID':'s1','part':{'tokens':{'input':1,'output':1},'cost':0}}))\n")
                       .arg(QStringLiteral("'") + capture + QStringLiteral("'")).toUtf8());
      script.close();
      QVERIFY(QFile::setPermissions(fake, QFileDevice::ExeOwner | QFileDevice::ReadOwner));
    }
    f.settings.agentEngine = QStringLiteral("opencode");
    f.settings.acpHost = false;
    f.settings.opencodePath = fake;
    f.settings.opencodeModel = QStringLiteral("opencode/vendor-model");
    f.settings.sandbox = false;
    f.settings.permissionRead = true;
    f.settings.permissionWrite = true;
    f.settings.permissionCommands = true;

    Message note;
    note.role = QStringLiteral("user");
    note.content = QStringLiteral("[Conversation compacted - summary of earlier messages]\nUNIQUE_SUMMARY_TOKEN Goal: keep everything");
    note.extra[QStringLiteral("compaction")] = QJsonObject{{QStringLiteral("summary"),
                                                           QStringLiteral("UNIQUE_SUMMARY_TOKEN Goal: keep everything")}};
    f.store.append(f.sessionId, note);
    Message retainedUser;
    retainedUser.role = QStringLiteral("user");
    retainedUser.content = QStringLiteral("UNIQUE_RETAINED_USER");
    f.store.append(f.sessionId, retainedUser);
    Message retainedAssistant;
    retainedAssistant.role = QStringLiteral("assistant");
    retainedAssistant.content = QStringLiteral("UNIQUE_RETAINED_ASSISTANT");
    ToolCall call;
    call.id = QStringLiteral("c1");
    call.name = QStringLiteral("read_file");
    call.status = QStringLiteral("done");
    call.input = QJsonObject{{QStringLiteral("path"), QStringLiteral("UNIQUE_PATH.cpp")}};
    call.output = QStringLiteral("UNIQUE_TOOL_OUTPUT_VALUE");
    retainedAssistant.toolCalls.append(call);
    f.store.append(f.sessionId, retainedAssistant);

    QSignalSpy failed(&*f.loop, &AgentLoop::turnFailed);
    QSignalSpy finished(&*f.loop, &AgentLoop::turnFinished);
    AgentLoop::Request request;
    request.sessionId = f.sessionId;
    request.requestId = QStringLiteral("req-new-engine");
    request.content = QStringLiteral("UNIQUE_LATEST_USER_TOKEN");
    request.mode = QStringLiteral("agent");
    request.model.contextLimit = 200000;
    QVERIFY(f.loop->start(request));
    QTRY_VERIFY_WITH_TIMEOUT(failed.count() + finished.count() > 0, 8000);
    QVERIFY2(failed.isEmpty(), failed.isEmpty() ? "" : qPrintable(failed.first().at(2).toString()));
    QFile captureFile(capture);
    QVERIFY(captureFile.open(QIODevice::ReadOnly));
    const QString prompt = QString::fromUtf8(captureFile.readAll());
    QVERIFY2(prompt.contains(QStringLiteral("UNIQUE_SUMMARY_TOKEN")), qPrintable(prompt.left(200)));
    QVERIFY(prompt.contains(QStringLiteral("UNIQUE_RETAINED_USER")));
    QVERIFY(prompt.contains(QStringLiteral("UNIQUE_RETAINED_ASSISTANT")));
    QVERIFY(prompt.contains(QStringLiteral("UNIQUE_TOOL_OUTPUT_VALUE")));
    QVERIFY(prompt.contains(QStringLiteral("UNIQUE_LATEST_USER_TOKEN")));
    QCOMPARE(prompt.count(QStringLiteral("UNIQUE_LATEST_USER_TOKEN")), 1);
    const int summaryPos = prompt.indexOf(QStringLiteral("UNIQUE_SUMMARY_TOKEN"));
    const int retainedPos = prompt.indexOf(QStringLiteral("UNIQUE_RETAINED_USER"));
    const int toolPos = prompt.indexOf(QStringLiteral("UNIQUE_TOOL_OUTPUT_VALUE"));
    const int latestPos = prompt.indexOf(QStringLiteral("UNIQUE_LATEST_USER_TOKEN"));
    QVERIFY(summaryPos >= 0 && summaryPos < retainedPos && retainedPos < toolPos && toolPos < latestPos);
    // Vendor/model identifier must stay intact (never reduced to bareModel()).
    QVERIFY(prompt.contains(QStringLiteral("opencode/vendor-model")));
  }

  void compactionCardShowsTokensAndUndo()
  {
    Message note;
    note.id = QStringLiteral("note");
    note.role = QStringLiteral("user");
    note.content = QStringLiteral("[Conversation compacted - summary] Goal preserved");
    note.extra[QStringLiteral("compaction")] = QJsonObject{
        {QStringLiteral("automatic"), true},
        {QStringLiteral("removed"), 8},
        {QStringLiteral("summarized"), true},
        {QStringLiteral("tokensBefore"), 12000},
        {QStringLiteral("tokensAfter"), 3000},
        {QStringLiteral("summary"), QStringLiteral("Goal preserved")},
        {QStringLiteral("archiveFile"), QStringLiteral("/tmp/archive.json")}};
    Session session;
    session.id = QStringLiteral("s");
    session.title = QStringLiteral("T");
    session.messages = {note};
    ThreadView view;
    view.resize(800, 600);
    view.setSession(session);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    QLabel *meta = view.findChild<QLabel *>(QStringLiteral("compactionMeta"));
    QVERIFY(meta);
    QVERIFY(meta->text().contains(QStringLiteral("tokens")));
    QPushButton *undo = view.findChild<QPushButton *>(QStringLiteral("compactionUndoButton"));
    QVERIFY(undo);
    QSignalSpy spy(&view, &ThreadView::uncompactRequested);
    undo->click();
    QCOMPARE(spy.count(), 1);
  }
};

QTEST_MAIN(CompactionTest)
#include "test_compaction.moc"
