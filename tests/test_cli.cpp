// LazyCoder CLI (lazycoder-cli) front-end logic: option parsing, terminal
// key decoding, transcript model, model catalog parsers, LazyCoder sign-in
// helpers, and CliApp wiring (model routing, slash dispatch, @mentions).
// The TUI renderer has no display here; its pure helpers are covered via
// transcript/wrap and the PTY smoke in CI (see CLI.md).
#include "authcli.h"
#include "catalog.h"
#include "cliapp.h"
#include "clioptions.h"
#include "core/paths.h"
#include "pickeritems.h"
#include "termkeys.h"
#include "transcript.h"

#include <QtTest>

#include <QDateTime>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>

using namespace lazycoder;

namespace {

QStringList kindsOf(const QVector<KeyEvent> &events)
{
  QStringList kinds;
  for (const KeyEvent &event : events) kinds.append(QString::number(int(event.kind)));
  return kinds;
}

} // namespace

class TestCli : public QObject {
  Q_OBJECT
private:
  QTemporaryDir userData_;

private slots:
  void initTestCase()
  {
    // Keep every CliApp test off the real profile.
    QVERIFY(userData_.isValid());
    qputenv("LAZYCODER_USER_DATA", userData_.path().toUtf8());
  }

  // ---------------------------------------------------------- option parsing
  void parsesDefaults()
  {
    const CliOptions options = parseCliOptions({});
    QVERIFY(options.valid());
    QVERIFY(options.workspace.isEmpty());
    QVERIFY(!options.printMode);
    QVERIFY(!options.continueLast);
    QVERIFY(!options.hasResume);
  }

  void parsesFlags()
  {
    const CliOptions options = parseCliOptions(
        {QStringLiteral("-w"), QStringLiteral("/tmp/proj"), QStringLiteral("--engine=claude"),
         QStringLiteral("--model"), QStringLiteral("claude-opus-4-5"), QStringLiteral("--effort"),
         QStringLiteral("high"), QStringLiteral("--base-url=https://example.test/v1")});
    QVERIFY(options.valid());
    QCOMPARE(options.workspace, QStringLiteral("/tmp/proj"));
    QCOMPARE(options.engine, QStringLiteral("claude"));
    QCOMPARE(options.model, QStringLiteral("claude-opus-4-5"));
    QCOMPARE(options.effort, QStringLiteral("high"));
    QCOMPARE(options.baseUrl, QStringLiteral("https://example.test/v1"));
  }

  void parsesPrintAndPositional()
  {
    const CliOptions print = parseCliOptions({QStringLiteral("-p"), QStringLiteral("hello world")});
    QVERIFY(print.valid());
    QVERIFY(print.printMode);
    QCOMPARE(print.prompt, QStringLiteral("hello world"));

    const CliOptions positional = parseCliOptions({QStringLiteral("fix"), QStringLiteral("the"), QStringLiteral("bug")});
    QVERIFY(positional.valid());
    QVERIFY(!positional.printMode);
    QCOMPARE(positional.prompt, QStringLiteral("fix the bug"));
  }

  void parsesResumeVariants()
  {
    const CliOptions bare = parseCliOptions({QStringLiteral("--resume")});
    QVERIFY(bare.valid());
    QVERIFY(bare.hasResume);
    QVERIFY(bare.resumeId.isEmpty());

    const CliOptions withId = parseCliOptions({QStringLiteral("--resume=abc123")});
    QVERIFY(withId.hasResume);
    QCOMPARE(withId.resumeId, QStringLiteral("abc123"));

    const CliOptions cont = parseCliOptions({QStringLiteral("-c")});
    QVERIFY(cont.continueLast);
  }

  void rejectsBadValues()
  {
    QVERIFY(!parseCliOptions({QStringLiteral("--engine=bogus")}).valid());
    QVERIFY(!parseCliOptions({QStringLiteral("--effort=turbo")}).valid());
    QVERIFY(!parseCliOptions({QStringLiteral("--nope")}).valid());
    QVERIFY(!parseCliOptions({QStringLiteral("-p")}).valid());
    QVERIFY(!parseCliOptions({QStringLiteral("--workspace")}).valid());
  }

  // ------------------------------------------------------------- key decoder
  void decodesPlainTextAndEnter()
  {
    KeyDecoder decoder;
    const QVector<KeyEvent> events = decoder.feed("hi\r");
    QCOMPARE(events.size(), 3);
    QCOMPARE(events.at(0).kind, KeyEvent::Kind::Char);
    QCOMPARE(events.at(0).text, QStringLiteral("h"));
    QCOMPARE(events.at(1).text, QStringLiteral("i"));
    QCOMPARE(events.at(2).kind, KeyEvent::Kind::Enter);
  }

  void decodesCrlfAsOneEnter()
  {
    KeyDecoder decoder;
    const QVector<KeyEvent> events = decoder.feed("\r\n");
    QCOMPARE(events.size(), 1);
    QCOMPARE(events.at(0).kind, KeyEvent::Kind::Enter);
  }

  void decodesCtrlKeys()
  {
    KeyDecoder decoder;
    const QVector<KeyEvent> events = decoder.feed(QByteArray("\x03\x12\x0a", 3));
    QCOMPARE(events.size(), 3);
    QCOMPARE(events.at(0).ctrl, 'c');
    QCOMPARE(events.at(1).ctrl, 'r');
    // Lone LF is Ctrl+J (front-ends map it to newline or submit by sendKey).
    QCOMPARE(events.at(2).kind, KeyEvent::Kind::Ctrl);
    QCOMPARE(events.at(2).ctrl, 'j');
  }

  void decodesArrowsSplitAcrossChunks()
  {
    KeyDecoder decoder;
    QVERIFY(decoder.feed("\x1b").isEmpty()); // held: could be a sequence
    QVERIFY(decoder.feed("[").isEmpty());
    const QVector<KeyEvent> events = decoder.feed("A");
    QCOMPARE(events.size(), 1);
    QCOMPARE(events.at(0).kind, KeyEvent::Kind::Up);
  }

  void loneEscapeFlushes()
  {
    KeyDecoder decoder;
    QVERIFY(decoder.feed("\x1b").isEmpty());
    const QVector<KeyEvent> events = decoder.flushPending();
    QCOMPARE(events.size(), 1);
    QCOMPARE(events.at(0).kind, KeyEvent::Kind::Escape);
  }

  void decodesBackTabAndFunctionKeys()
  {
    KeyDecoder decoder;
    const QVector<KeyEvent> events = decoder.feed("\x1b[Z\x1b[5~\x1b[3~");
    QCOMPARE(events.size(), 3);
    QCOMPARE(events.at(0).kind, KeyEvent::Kind::BackTab);
    QCOMPARE(events.at(1).kind, KeyEvent::Kind::PageUp);
    QCOMPARE(events.at(2).kind, KeyEvent::Kind::Delete);
  }

  void decodesKittyShiftEnter()
  {
    KeyDecoder decoder;
    const QVector<KeyEvent> events = decoder.feed("\x1b[13;2u\x1b[13;5u");
    QCOMPARE(events.size(), 2);
    QCOMPARE(events.at(0).kind, KeyEvent::Kind::Enter);
    QVERIFY(events.at(0).shift);
    QVERIFY(!events.at(0).control);
    QVERIFY(events.at(1).control);
  }

  void decodesModifyOtherKeysShiftEnter()
  {
    // xterm modifyOtherKeys (level 1, enabled by the TUI): Shift+Enter is
    // CSI 27;2;13~ and Ctrl+Enter CSI 27;5;13~, instead of a bare CR that
    // would submit the draft.
    KeyDecoder decoder;
    const QVector<KeyEvent> events = decoder.feed("\x1b[27;2;13~\x1b[27;5;13~");
    QCOMPARE(events.size(), 2);
    QCOMPARE(events.at(0).kind, KeyEvent::Kind::Enter);
    QVERIFY(events.at(0).shift);
    QVERIFY(!events.at(0).control);
    QCOMPARE(events.at(1).kind, KeyEvent::Kind::Enter);
    QVERIFY(events.at(1).control);

    // ESC CR = Alt+Enter (another Shift+Enter encoding some terminals use).
    const QVector<KeyEvent> altEnter = decoder.feed("\x1b\r");
    QCOMPARE(altEnter.size(), 1);
    QCOMPARE(altEnter.at(0).kind, KeyEvent::Kind::Enter);
    QVERIFY(altEnter.at(0).alt);
  }

  void decodesBracketedPaste()
  {
    KeyDecoder decoder;
    const QVector<KeyEvent> events =
        decoder.feed("\x1b[200~line one\nline two\x1b[201~x");
    QCOMPARE(events.size(), 2);
    QCOMPARE(events.at(0).kind, KeyEvent::Kind::Paste);
    QCOMPARE(events.at(0).text, QStringLiteral("line one\nline two"));
    QCOMPARE(events.at(1).text, QStringLiteral("x"));
  }

  void decodesSplitUtf8()
  {
    KeyDecoder decoder;
    const QByteArray e_acute = QStringLiteral("é").toUtf8(); // 2 bytes
    QCOMPARE(e_acute.size(), 2);
    QVERIFY(decoder.feed(e_acute.left(1)).isEmpty());
    const QVector<KeyEvent> events = decoder.feed(e_acute.mid(1));
    QCOMPARE(events.size(), 1);
    QCOMPARE(events.at(0).text, QStringLiteral("é"));
  }

  void decodesMouseWheelAndAltChar()
  {
    KeyDecoder decoder;
    const QVector<KeyEvent> events =
        decoder.feed(QByteArray("\x1b[<65;10;5M\x1b[<64;10;5m\x1b") + "b");
    QCOMPARE(events.size(), 3);
    QCOMPARE(events.at(0).kind, KeyEvent::Kind::MouseWheelDown);
    QCOMPARE(events.at(1).kind, KeyEvent::Kind::MouseWheelUp);
    QCOMPARE(events.at(2).kind, KeyEvent::Kind::Char);
    QVERIFY(events.at(2).alt);
    QCOMPARE(events.at(2).text, QStringLiteral("b"));
  }

  void measuresTextWidths()
  {
    QCOMPARE(cliTextWidth(QStringLiteral("abc")), 3);
    QCOMPARE(cliTextWidth(QStringLiteral("中文")), 4); // wide CJK
    QCOMPARE(cliTextWidth(QStringLiteral("e")) , 1);
  }

  // ---------------------------------------------------------------- wrapText
  void wrapsWords()
  {
    const QStringList lines = wrapText(QStringLiteral("one two three four"), 9);
    QCOMPARE(lines, QStringList({QStringLiteral("one two"), QStringLiteral("three"), QStringLiteral("four")}));
  }

  void wrapsParagraphsAndLongWords()
  {
    const QStringList lines = wrapText(QStringLiteral("abcdefghij\n\nshort"), 4);
    QCOMPARE(lines, QStringList({QStringLiteral("abcd"), QStringLiteral("efgh"), QStringLiteral("ij"),
                                 QString(), QStringLiteral("shor"), QStringLiteral("t")}));
  }

  // -------------------------------------------------------------- transcript
  void transcriptSeedsFromParts()
  {
    Session session;
    Message user;
    user.id = QStringLiteral("m1");
    user.role = QStringLiteral("user");
    user.content = QStringLiteral("hello");
    Message assistant;
    assistant.id = QStringLiteral("m2");
    assistant.role = QStringLiteral("assistant");
    assistant.content = QStringLiteral("answer");
    assistant.reasoning = QStringLiteral("thinking");
    ToolCall call;
    call.id = QStringLiteral("t1");
    call.name = QStringLiteral("read_file");
    call.status = QStringLiteral("done");
    call.output = QStringLiteral("file body");
    assistant.toolCalls = {call};
    assistant.parts = QJsonArray{
        QJsonObject{{QStringLiteral("type"), QStringLiteral("reasoning")},
                    {QStringLiteral("text"), QStringLiteral("thinking")}},
        QJsonObject{{QStringLiteral("type"), QStringLiteral("tool")},
                    {QStringLiteral("id"), QStringLiteral("t1")}},
        QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                    {QStringLiteral("text"), QStringLiteral("answer")}},
    };
    session.messages = {user, assistant};

    Transcript transcript;
    transcript.seed(session);
    const QVector<TranscriptBlock> &blocks = transcript.blocks();
    QCOMPARE(blocks.size(), 4);
    QCOMPARE(int(blocks.at(0).kind), int(TranscriptBlock::Kind::User));
    QCOMPARE(int(blocks.at(1).kind), int(TranscriptBlock::Kind::Reasoning));
    QCOMPARE(int(blocks.at(2).kind), int(TranscriptBlock::Kind::Tool));
    QCOMPARE(blocks.at(2).tool.output, QStringLiteral("file body"));
    QCOMPARE(int(blocks.at(3).kind), int(TranscriptBlock::Kind::AssistantText));
  }

  void transcriptStreamsAndMerges()
  {
    Transcript transcript;
    transcript.appendUser(QStringLiteral("m1"), QStringLiteral("q"));
    transcript.appendAssistantText(QStringLiteral("m2"), QStringLiteral("Hel"));
    transcript.appendAssistantText(QStringLiteral("m2"), QStringLiteral("lo"));
    transcript.appendReasoning(QStringLiteral("m2"), QStringLiteral("hmm"));
    transcript.appendAssistantText(QStringLiteral("m2"), QStringLiteral("!"));
    ToolCall call;
    call.id = QStringLiteral("t9");
    call.name = QStringLiteral("read_file");
    call.status = QStringLiteral("running");
    transcript.upsertTool(QStringLiteral("m2"), call);
    call.status = QStringLiteral("done");
    call.output = QStringLiteral("body");
    transcript.upsertTool(QStringLiteral("m2"), call);
    transcript.finishMessage(QStringLiteral("m2"));

    const QVector<TranscriptBlock> &blocks = transcript.blocks();
    QCOMPARE(blocks.size(), 5); // user, text(merged), reasoning, text, tool
    QCOMPARE(blocks.at(1).text, QStringLiteral("Hello"));
    QCOMPARE(blocks.at(2).kind, TranscriptBlock::Kind::Reasoning);
    QCOMPARE(blocks.at(3).text, QStringLiteral("!"));
    QCOMPARE(blocks.at(4).tool.status, QStringLiteral("done"));
    QVERIFY(!blocks.at(4).streaming);
  }

  // ----------------------------------------------------------------- catalog
  void parsesEndpointModels()
  {
    const QJsonObject body{
        {QStringLiteral("data"),
         QJsonArray{
             QJsonObject{{QStringLiteral("id"), QStringLiteral("gpt-x")},
                         {QStringLiteral("limit"), QJsonObject{{QStringLiteral("context"), 128000}}},
                         {QStringLiteral("reasoning_options"),
                          QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("effort")},
                                                 {QStringLiteral("values"),
                                                  QJsonArray{QStringLiteral("low"), QStringLiteral("high"),
                                                             QStringLiteral("auto")}}}}}},
             QJsonObject{{QStringLiteral("id"), QStringLiteral("plain")},
                         {QStringLiteral("variants"),
                          QJsonObject{{QStringLiteral("minimal"), QJsonObject{}}, {QStringLiteral("max"), QJsonObject{}}}}},
             QJsonObject{{QStringLiteral("id"), QString()}},
         }}};
    QStringList models;
    QHash<QString, QStringList> efforts;
    QHash<QString, int> limits;
    parseEndpointModelsCli(body, &models, &efforts, &limits);
    QCOMPARE(models, QStringList({QStringLiteral("gpt-x"), QStringLiteral("plain")}));
    QCOMPARE(efforts.value(QStringLiteral("gpt-x")), QStringList({QStringLiteral("low"), QStringLiteral("high")}));
    // QJsonObject key order is hash-based; compare variant efforts as a set.
    QStringList plainEfforts = efforts.value(QStringLiteral("plain"));
    plainEfforts.sort();
    QCOMPARE(plainEfforts, QStringList({QStringLiteral("max"), QStringLiteral("minimal")}));
    QCOMPARE(limits.value(QStringLiteral("gpt-x")), 128000);
  }

  void parsesProviderEffortCatalog()
  {
    const QJsonObject catalog{
        {QStringLiteral("openai"),
         QJsonObject{{QStringLiteral("models"),
                      QJsonObject{{QStringLiteral("gpt-5"),
                                   QJsonObject{{QStringLiteral("reasoning_options"),
                                                QJsonArray{QJsonObject{
                                                    {QStringLiteral("type"), QStringLiteral("effort")},
                                                    {QStringLiteral("values"),
                                                     QJsonArray{QStringLiteral("medium"),
                                                                QStringLiteral("high")}}}}}}}}}}},
        {QStringLiteral("opencode"),
         QJsonObject{{QStringLiteral("models"),
                      QJsonObject{{QStringLiteral("gpt-5"),
                                   QJsonObject{{QStringLiteral("reasoning_options"),
                                                QJsonArray{QJsonObject{
                                                    {QStringLiteral("type"), QStringLiteral("effort")},
                                                    {QStringLiteral("values"), QJsonArray{QStringLiteral("max")}}}}}}}}}}}};
    const QHash<QString, QStringList> efforts = parseProviderEffortCatalogCli(catalog);
    // Priority: opencode's list wins for the qualified key; bare id is
    // first-wins across the priority-ordered provider walk.
    QCOMPARE(efforts.value(QStringLiteral("opencode/gpt-5")), QStringList({QStringLiteral("max")}));
    QVERIFY(efforts.contains(QStringLiteral("gpt-5")));
  }

  void parsesDetectedModels()
  {
    const QStringList opencode = parseDetectedModelsCli(
        QStringLiteral("opencode"), QStringLiteral("opencode/a-free\nopencode/b\n\n"));
    QCOMPARE(opencode, QStringList({QStringLiteral("opencode/a-free"), QStringLiteral("opencode/b")}));

    const QStringList antigravity = parseDetectedModelsCli(
        QStringLiteral("antigravity"),
        QStringLiteral("Fetching models...\ngemini-3-pro\t{Gemini}\nflash-lite\t{x}\nno-tab-line\n"));
    QCOMPARE(antigravity, QStringList({QStringLiteral("gemini-3-pro"), QStringLiteral("flash-lite")}));
  }

  void houseModelMapping()
  {
    QCOMPARE(houseDisplayForModel(QStringLiteral("deepseek-v4.1-flash-1214-free")),
             QStringLiteral("deepseek-v4.1-flash-1214-free"));
    QCOMPARE(houseDisplayForModel(QStringLiteral("gpt-4o")), QString());
    QCOMPARE(houseUpstreamForDisplay(QStringLiteral("deepseek-v4.1-flash-1214-free")),
             QStringLiteral("deepseek-v4.1-flash-1214-free"));
    QVERIFY(houseGroupLabel().contains(QStringLiteral("FlyRouter")));
    QVERIFY(houseGroupLabel().contains(QStringLiteral("Unlimited")));
    QVERIFY(isHouseModel(QStringLiteral("local"), QStringLiteral("deepseek-v4.1-flash-1214-free")));
    QVERIFY(!isHouseModel(QStringLiteral("claude"), QStringLiteral("deepseek-v4.1-flash-1214-free")));
    QCOMPARE(claudePresetModels().size(), 3);
  }

  void effortsResolveForHouseAndEndpoint()
  {
    QHash<QString, QStringList> provider{{QStringLiteral("deepseek-v4.1-flash-1214-free"),
                                          QStringList{QStringLiteral("low"), QStringLiteral("max")}}};
    QHash<QString, QStringList> endpoint{{QStringLiteral("ep-model"), QStringList{QStringLiteral("high")}}};
    QCOMPARE(cliEffortsFor(QStringLiteral("website"), QStringLiteral("deepseek-v4.1-flash-1214-free"), provider, endpoint),
             QStringList({QStringLiteral("low"), QStringLiteral("max")}));
    QCOMPARE(cliEffortsFor(QStringLiteral("local"), QStringLiteral("ep-model"), provider, endpoint),
             QStringList({QStringLiteral("high")}));
    QVERIFY(cliEffortsFor(QStringLiteral("claude"), QStringLiteral("unknown"), provider, endpoint).isEmpty());
  }

  // --------------------------------------------------------------------- auth
  void parsesLoopbackCallbacks()
  {
    QString token;
    QVERIFY(parseLoopbackAuthCallbackCli(
        QUrl(QStringLiteral("http://127.0.0.1:9999/auth/callback?token=abc&state=s1")),
        QStringLiteral("s1"), &token));
    QCOMPARE(token, QStringLiteral("abc"));
    QVERIFY(!parseLoopbackAuthCallbackCli(
        QUrl(QStringLiteral("http://127.0.0.1:9999/auth/callback?token=abc&state=wrong")),
        QStringLiteral("s1"), &token));
    QVERIFY(!parseLoopbackAuthCallbackCli(
        QUrl(QStringLiteral("http://127.0.0.1:9999/auth/callback?code=xyz")), QStringLiteral("s1"), &token));
    QVERIFY(parseLoopbackAuthCallbackCli(
        QUrl(QStringLiteral("http://127.0.0.1:9999/auth/callback?code=xyz")), QString(), &token));
    QCOMPARE(token, QStringLiteral("xyz"));
    QVERIFY(!parseLoopbackAuthCallbackCli(QUrl(QStringLiteral("http://127.0.0.1/x?other=1")),
                                           QString(), &token));
  }

  void decodesJwtIdentity()
  {
    const auto b64url = [](const QByteArray &bytes) {
      return QString::fromLatin1(bytes.toBase64(QByteArray::Base64UrlEncoding)).remove(QLatin1Char('='));
    };
    const QString payload = b64url(QJsonDocument(QJsonObject{
                                       {QStringLiteral("name"), QStringLiteral("Sanjai M")},
                                       {QStringLiteral("email"), QStringLiteral("s@example.com")},
                                       {QStringLiteral("picture"), QStringLiteral("https://x.test/p.png")}})
                                       .toJson(QJsonDocument::Compact));
    const QString token = b64url(QByteArrayLiteral("{\"alg\":\"none\"}")) + QLatin1Char('.') + payload
        + QLatin1Char('.') + b64url(QByteArrayLiteral("sig"));
    QString name, email, photo;
    QVERIFY(decodeWebsiteTokenIdentityCli(token, &name, &email, &photo));
    QCOMPARE(name, QStringLiteral("Sanjai M"));
    QCOMPARE(email, QStringLiteral("s@example.com"));
    QCOMPARE(photo, QStringLiteral("https://x.test/p.png"));
    QVERIFY(!decodeWebsiteTokenIdentityCli(QStringLiteral("not-a-jwt"), &name, &email, &photo));
  }

  // ------------------------------------------------------------------- CliApp
  void cliAppDefaultsToHouseModel()
  {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    CliOptions options;
    options.workspace = workspace.path();
    CliApp app(options);
    QString error;
    QVERIFY2(app.init(&error), qPrintable(error));
    // Fresh profile: defaults to FlyRouter (native local loop) with free unlimited model.
    QCOMPARE(app.settings().agentEngine, QStringLiteral("local"));
    QCOMPARE(app.settings().model, QStringLiteral("deepseek-v4.1-flash-1214-free"));
    QCOMPARE(app.settings().maxTokens, 0);
    QVERIFY(!app.effectiveModelDisplay().isEmpty());
    QCOMPARE(app.settings().baseUrl, QStringLiteral("https://api.flyrouter.ai/v1"));
  }

  void permissionsIncludeFullAccess()
  {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    CliOptions options;
    options.workspace = workspace.path();
    CliApp app(options);
    QString error;
    QVERIFY2(app.init(&error), qPrintable(error));
    app.setPermissions(true, true, true);
    const QVector<CliPickerGroup> groups = cliPermissionGroups(app);
    QVERIFY(!groups.isEmpty());
    QStringList values;
    bool fullOn = false;
    for (const CliPickerItem &item : groups.first().items) {
      values.append(item.value);
      if (item.value == QStringLiteral("full")) fullOn = item.current;
    }
    QCOMPARE(values, (QStringList{QStringLiteral("read"), QStringLiteral("write"),
                                 QStringLiteral("commands"), QStringLiteral("full")}));
    QVERIFY(fullOn); // all three on -> Full access row reads on
    app.setPermissions(true, false, false);
    // Keep the returned vector alive: iterating a member of a temporary is
    // dangling in C++20.
    const QVector<CliPickerGroup> groupsAfter = cliPermissionGroups(app);
    bool fullOff = true;
    for (const CliPickerItem &item : groupsAfter.first().items) {
      if (item.value == QStringLiteral("full")) fullOff = !item.current;
    }
    QVERIFY(fullOff);
  }

  void btwSplitLifecycle()
  {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    CliOptions options;
    options.workspace = workspace.path();
    CliApp app(options);
    QString error;
    QVERIFY2(app.init(&error), qPrintable(error));
    // /btw hangs off an active task: create and open one first.
    Session &parent = app.store()->create(QStringLiteral("Task"), workspace.path(),
                                         QStringLiteral("agent"), QStringLiteral("m"));
    QVERIFY(app.openSession(parent.id));
    QVERIFY(!app.btwOpen());
    app.openBtw();
    QVERIFY(app.btwOpen());
    QVERIFY(app.sideSession() != nullptr);
    // The side session is hidden from the session list and linked to the
    // parent, with a context snapshot the agent loop injects.
    for (const Session *candidate : app.workspaceSessions()) {
      QVERIFY(candidate->id != app.sideSessionId());
    }
    QVERIFY(!app.sideSession()->extra.value(QStringLiteral("btwContext")).isNull());
    app.closeBtw();
    QVERIFY(!app.btwOpen());
  }

  void interruptedTaskIsHintedNotAutoOpened()
  {
    QTemporaryDir workspace;
    QTemporaryDir other;
    QVERIFY(workspace.isValid() && other.isValid());
    // A task interrupted in ANOTHER project must not leak into this launch.
    {
      CliOptions options;
      options.workspace = other.path();
      CliApp app(options);
      QString error;
      QVERIFY2(app.init(&error), qPrintable(error));
      Session &session = app.store()->create(QStringLiteral("Other project task"), other.path(),
                                             QStringLiteral("agent"), QStringLiteral("m"));
      session.extra[QStringLiteral("resumePending")] = QJsonObject{
          {QStringLiteral("at"), double(QDateTime::currentMSecsSinceEpoch())}};
      app.store()->save();
    }
    CliOptions options;
    options.workspace = workspace.path();
    CliApp app(options);
    QString error;
    QVERIFY2(app.init(&error), qPrintable(error));
    app.recoverInterruptedTask();
    QVERIFY(app.activeSessionId().isEmpty()); // launch is always a new chat
    QVERIFY(app.transcript().blocks().isEmpty()); // and no hint from another project

    // The same workspace's interrupted task is hinted, still without
    // opening it or spending tokens on an automatic continue.
    Session &local = app.store()->create(QStringLiteral("Local interrupted task"), workspace.path(),
                                         QStringLiteral("agent"), QStringLiteral("m"));
    local.extra[QStringLiteral("resumePending")] =
        QJsonObject{{QStringLiteral("at"), double(QDateTime::currentMSecsSinceEpoch())}};
    app.store()->save();
    app.recoverInterruptedTask();
    QVERIFY(app.activeSessionId().isEmpty());
    bool hinted = false;
    for (const TranscriptBlock &block : app.transcript().blocks()) {
      if (block.kind == TranscriptBlock::Kind::System
          && block.text.contains(QStringLiteral("Interrupted task available"))) {
        hinted = true;
      }
    }
    QVERIFY(hinted);
  }

  void sessionPickerMarksInterruptedSessions()
  {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    CliOptions options;
    options.workspace = workspace.path();
    CliApp app(options);
    QString error;
    QVERIFY2(app.init(&error), qPrintable(error));
    Session &session = app.store()->create(QStringLiteral("Half-done task"), workspace.path(),
                                           QStringLiteral("agent"), QStringLiteral("m"));
    session.extra[QStringLiteral("resumePending")] = QJsonObject{};
    QString note;
    for (const CliPickerGroup &group : cliSessionGroups(app)) {
      for (const CliPickerItem &item : group.items) {
        if (item.value == session.id) note = item.note;
      }
    }
    QVERIFY(note.contains(QStringLiteral("interrupted")));
  }

  void cliAppEndpointKeySelection()
  {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    CliOptions options;
    options.workspace = workspace.path();
    CliApp app(options);
    QString error;
    QVERIFY(app.init(&error));
    // Default FlyRouter endpoint uses FLYROUTER_API_KEY env var when no key is set.
    qunsetenv("FLYROUTER_API_KEY");
    qunsetenv("LAZYCODER_FLYROUTER_API_KEY");
    QCOMPARE(app.endpointApiKey(), QString());
    QVERIFY(!app.endpointReady());
    qputenv("FLYROUTER_API_KEY", QByteArrayLiteral("fr-test-123"));
    QCOMPARE(app.endpointApiKey(), QStringLiteral("fr-test-123"));
    QVERIFY(app.endpointReady());
    qunsetenv("FLYROUTER_API_KEY");
    QVERIFY(!app.endpointReady());
  }

  void cliAppSelectsModels()
  {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    CliOptions options;
    options.workspace = workspace.path();
    CliApp app(options);
    QString error;
    QVERIFY(app.init(&error));

    app.selectProviderModel(QStringLiteral("website"), QStringLiteral("deepseek-v4.1-flash-1214-free"));
    QCOMPARE(app.settings().agentEngine, QStringLiteral("local"));
    QCOMPARE(app.settings().baseUrl, QStringLiteral("https://api.flyrouter.ai/v1"));
    QCOMPARE(app.settings().model, QStringLiteral("deepseek-v4.1-flash-1214-free"));
    QVERIFY(app.settings().modelChosen);

    app.selectProviderModel(QStringLiteral("claude"), QStringLiteral("claude-opus-4-5"));
    QCOMPARE(app.settings().agentEngine, QStringLiteral("claude"));
    QCOMPARE(app.settings().claudeModel, QStringLiteral("claude-opus-4-5"));

    app.selectProviderModel(QStringLiteral("local"), QStringLiteral("my-model"));
    QCOMPARE(app.settings().agentEngine, QStringLiteral("local"));
    QCOMPARE(app.settings().model, QStringLiteral("my-model"));
    QCOMPARE(app.settings().model, QStringLiteral("my-model"));
    QVERIFY(app.settings().recentModels.contains(QStringLiteral("my-model")));

    app.selectEffort(QStringLiteral("xhigh"));
    QCOMPARE(app.settings().reasoningEffort, QStringLiteral("xhigh"));

    // Persisted to the shared profile file the GUI reads.
    const AppSettings reloaded = AppSettings::load(paths::settingsFile());
    QCOMPARE(reloaded.model, QStringLiteral("my-model"));
    QCOMPARE(reloaded.reasoningEffort, QStringLiteral("xhigh"));
  }

  void cliAppSlashDispatch()
  {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    CliOptions options;
    options.workspace = workspace.path();
    CliApp app(options);
    QString error;
    QVERIFY(app.init(&error));

    QVERIFY(app.dispatchSlash(QStringLiteral("/exit"), QString()).exitRequested);
    QCOMPARE(int(app.dispatchSlash(QStringLiteral("/model"), QString()).picker),
             int(SlashOutcome::Picker::Model));
    QCOMPARE(int(app.dispatchSlash(QStringLiteral("/effort"), QString()).picker),
             int(SlashOutcome::Picker::Effort));
    QVERIFY(app.dispatchSlash(QStringLiteral("/help"), QString()).showHelp);

    QSignalSpy toasts(&app, &CliApp::toast);
    (void)app.dispatchSlash(QStringLiteral("/effort"), QStringLiteral("bogus"));
    QCOMPARE(toasts.size(), 1);
    QVERIFY(toasts.takeFirst().at(0).toString().contains(QStringLiteral("auto minimal")));

    QSignalSpy toasts2(&app, &CliApp::toast);
    (void)app.dispatchSlash(QStringLiteral("/frobnicate"), QString());
    QCOMPARE(toasts2.size(), 1);
    QVERIFY(toasts2.takeFirst().at(0).toString().contains(QStringLiteral("Unknown command")));

    // /model with an explicit house display name routes to the FlyRouter free model.
    (void)app.dispatchSlash(QStringLiteral("/model"), QStringLiteral("deepseek-v4.1-flash-1214-free"));
    QCOMPARE(app.settings().agentEngine, QStringLiteral("local"));
    QCOMPARE(app.settings().model, QStringLiteral("deepseek-v4.1-flash-1214-free"));

    // Goal lifecycle on a real session.
    Session &session = app.store()->create(QStringLiteral("t"), workspace.path(), QStringLiteral("agent"));
    QVERIFY(app.openSession(session.id));
    const SlashOutcome goal = app.dispatchSlash(QStringLiteral("/goal"), QStringLiteral("ship the cli"));
    QVERIFY(goal.payloadText.contains(QStringLiteral("Goal set")));
    QVERIFY(app.activeSession()->hasGoal);
    const SlashOutcome goalStatus = app.dispatchSlash(QStringLiteral("/goal"), QStringLiteral("status"));
    QVERIFY(goalStatus.payloadText.contains(QStringLiteral("ship the cli")));
    (void)app.dispatchSlash(QStringLiteral("/goal"), QStringLiteral("clear"));
    QVERIFY(!app.activeSession()->hasGoal);
  }

  void cliAppUsageLimitRecovery()
  {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    CliOptions options;
    options.workspace = workspace.path();
    CliApp app(options);
    QString error;
    QVERIFY(app.init(&error));
    Session &session = app.store()->create(QStringLiteral("limit"), workspace.path(),
                                           QStringLiteral("agent"));
    QVERIFY(app.openSession(session.id));

    // A usage-limit failure records the reset window and explains the
    // recovery commands in the transcript.
    QMetaObject::invokeMethod(app.agentLoop(), "turnFailed", Q_ARG(QString, session.id),
                              Q_ARG(QString, QStringLiteral("req-limit")),
                              Q_ARG(QString, QStringLiteral("Usage limit reached. Retry after 11:52 AM.")),
                              Q_ARG(bool, false));
    bool sawHint = false;
    for (const TranscriptBlock &block : app.transcript().blocks()) {
      if (block.kind == TranscriptBlock::Kind::System
          && block.text.contains(QStringLiteral("Usage limit reached"))) {
        sawHint = true;
      }
    }
    QVERIFY(sawHint);
    QVERIFY(CliApp::slashCommands().contains(QStringLiteral("/resume-at-reset")));
    QVERIFY(CliApp::slashCommands().contains(QStringLiteral("/snooze-until-reset")));

    QSignalSpy toasts(&app, &CliApp::toast);
    (void)app.dispatchSlash(QStringLiteral("/snooze-until-reset"), QString());
    QVERIFY(toasts.takeFirst().at(0).toString().contains(QStringLiteral("Snoozed")));
    (void)app.dispatchSlash(QStringLiteral("/resume-at-reset"), QString());
    QVERIFY(toasts.takeFirst().at(0).toString().contains(QStringLiteral("resume"), Qt::CaseInsensitive));
  }

  void splitsTrailingSlashCommand()
  {
    // The multi-line TUI draft ending in /exit: preceding lines are the
    // message body, /exit is dispatched instead of sent to the model.
    const TrailingSlashCommand exit = CliApp::splitTrailingSlashCommand(
        QStringLiteral("**bold** and `code` here\nline one **bold**\nline two `code`\n"
                       "# Heading line\n/exit"));
    QVERIFY(exit.found);
    QCOMPARE(exit.body, QStringLiteral("**bold** and `code` here\nline one **bold**\n"
                                       "line two `code`\n# Heading line"));
    QCOMPARE(exit.command, QStringLiteral("/exit"));
    QCOMPARE(exit.argument, QString());

    // Case-insensitive token canonicalizes; argument keeps the rest of the line.
    const TrailingSlashCommand model = CliApp::splitTrailingSlashCommand(
        QStringLiteral("draft\n  /MODEL deepseek-v4.1-flash-1214-free  "));
    QVERIFY(model.found);
    QCOMPARE(model.body, QStringLiteral("draft"));
    QCOMPARE(model.command, QStringLiteral("/model"));
    QCOMPARE(model.argument, QStringLiteral("deepseek-v4.1-flash-1214-free"));

    const TrailingSlashCommand skill = CliApp::splitTrailingSlashCommand(
        QStringLiteral("draft\n/skill:notes do the thing"));
    QVERIFY(skill.found);
    QCOMPARE(skill.command, QStringLiteral("/skill:notes"));
    QCOMPARE(skill.argument, QStringLiteral("do the thing"));

    // Not a trailing command: single line (leading-slash path owns it),
    // plain last line, unknown slash token, and inside an unclosed fence.
    QVERIFY(!CliApp::splitTrailingSlashCommand(QStringLiteral("/exit")).found);
    QVERIFY(!CliApp::splitTrailingSlashCommand(QStringLiteral("one\ntwo")).found);
    QVERIFY(!CliApp::splitTrailingSlashCommand(QStringLiteral("one\n/usr/bin/tool")).found);
    QVERIFY(!CliApp::splitTrailingSlashCommand(QStringLiteral("one\n```\n/exit")).found);
    QVERIFY(!CliApp::splitTrailingSlashCommand(QString()).found);
  }

  void cliAppExpandsMentions()
  {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    QFile file(workspace.filePath(QStringLiteral("note.txt")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("attached body\n");
    file.close();

    CliOptions options;
    options.workspace = workspace.path();
    CliApp app(options);
    QString error;
    QVERIFY(app.init(&error));

    const MentionExpansion expansion =
        app.expandMentions(QStringLiteral("please see @note.txt today"));
    QVERIFY(expansion.content.contains(QStringLiteral("[Attached file: note.txt]")));
    QVERIFY(expansion.content.contains(QStringLiteral("attached body")));
    QCOMPARE(expansion.attachments.size(), 1);
    QCOMPARE(expansion.attachments.at(0).toObject().value(QStringLiteral("mime")).toString(),
             QStringLiteral("text/plain"));

    const MentionExpansion missing = app.expandMentions(QStringLiteral("see @nope.txt"));
    QVERIFY(missing.content.contains(QStringLiteral("not found")));
    QVERIFY(missing.attachments.isEmpty());
  }

  void cliAppDoctorAndSettingsText()
  {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    CliOptions options;
    options.workspace = workspace.path();
    CliApp app(options);
    QString error;
    QVERIFY(app.init(&error));
    const QString doctor = app.doctorText();
    QVERIFY(doctor.contains(QStringLiteral("LazyCode CLI diagnostics")));
    QVERIFY(doctor.contains(QStringLiteral("endpoint:")));
    QVERIFY(doctor.contains(QStringLiteral("engine:")));
    QVERIFY(app.settingsText().contains(QStringLiteral("Effective settings")));
    QVERIFY(app.statusText().contains(QStringLiteral("deepseek-v4.1-flash-1214-free")));
    QVERIFY(app.toolsText().contains(QStringLiteral("read_file")));
  }
};

QTEST_MAIN(TestCli) // NOLINT
#include "test_cli.moc"
