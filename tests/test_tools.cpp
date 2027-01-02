#include "agent/tools.h"

#include "agent/backgroundprocess.h"
#include "core/backgroundstore.h"
#include "core/paths.h"

#include <QtTest>
#include <QTemporaryDir>
#include <QtConcurrent>
#include <QBuffer>
#include <QColor>
#include <QDir>
#include <QHostAddress>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>

#include <memory>

using namespace lazycoder;

class TestTools : public QObject {
  Q_OBJECT
private:
  QTemporaryDir dir;
  ToolContext context;

  ToolResult call(const QString &name, const QJsonObject &args)
  {
    return ToolRegistry(context).execute(name, args);
  }

  QString write(const QString &path, const QString &content)
  {
    QDir().mkpath(QFileInfo(dir.path() + QLatin1Char('/') + path).absolutePath());
    QFile file(dir.path() + QLatin1Char('/') + path);
    if (!file.open(QIODevice::WriteOnly)) return {};
    file.write(content.toUtf8());
    return file.fileName();
  }

private slots:
  void init()
  {
    context = ToolContext{};
    context.workspaceRoot = dir.path();
    context.allowRead = true;
    context.allowWrite = true;
    context.allowCommands = true;
  }

  void resolveInsideConfinesToRoot()
  {
    const QString root = QStringLiteral("/a/b");
    QCOMPARE(ToolRegistry::resolveInside(root, QStringLiteral("c.txt")), QStringLiteral("/a/b/c.txt"));
    QCOMPARE(ToolRegistry::resolveInside(root, QStringLiteral("sub/../c.txt")), QStringLiteral("/a/b/c.txt"));
    QCOMPARE(ToolRegistry::resolveInside(root, QStringLiteral("/a/b/c.txt")), QStringLiteral("/a/b/c.txt"));
    QVERIFY(ToolRegistry::resolveInside(root, QStringLiteral("../x")).isEmpty());
    QVERIFY(ToolRegistry::resolveInside(root, QStringLiteral("/a/bc/x")).isEmpty());
    QVERIFY(ToolRegistry::resolveInside(root, QStringLiteral("/etc/passwd")).isEmpty());
  }

  void readsFilesWithLineNumbers()
  {
    write(QStringLiteral("a.txt"), QStringLiteral("alpha\nbeta\ngamma"));
    const ToolResult result = call(QStringLiteral("read_file"),
                                   {{QStringLiteral("path"), QStringLiteral("a.txt")},
                                    {QStringLiteral("offset"), 2}});
    QVERIFY(result.ok);
    QVERIFY(result.output.contains(QStringLiteral("2\tbeta")));
    QVERIFY(result.output.contains(QStringLiteral("3\tgamma")));
    QVERIFY(!result.output.contains(QStringLiteral("1\talpha")));
  }

  void refusesPathsOutsideTheProject()
  {
    const ToolResult result = call(QStringLiteral("read_file"),
                                   {{QStringLiteral("path"), QStringLiteral("../../etc/passwd")}});
    QVERIFY(!result.ok);
    QVERIFY(result.output.contains(QStringLiteral("outside")));
  }

  void writesAndEditsWithChangeRecords()
  {
    const ToolResult created = call(QStringLiteral("write_file"),
                                    {{QStringLiteral("path"), QStringLiteral("sub/new.txt")},
                                     {QStringLiteral("content"), QStringLiteral("one two one")}});
    QVERIFY(created.ok);
    QCOMPARE(created.data.value(QStringLiteral("change")).toObject().value(QStringLiteral("path")).toString(),
             QStringLiteral("sub/new.txt"));
    QFile file(dir.path() + QStringLiteral("/sub/new.txt"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromUtf8(file.readAll()), QStringLiteral("one two one"));
    file.close();

    // Ambiguous without replace_all.
    ToolResult edited = call(QStringLiteral("edit_file"),
                             {{QStringLiteral("path"), QStringLiteral("sub/new.txt")},
                              {QStringLiteral("old_string"), QStringLiteral("one")},
                              {QStringLiteral("new_string"), QStringLiteral("1")}});
    QVERIFY(!edited.ok);
    QVERIFY(edited.output.contains(QStringLiteral("2 times")));

    edited = call(QStringLiteral("edit_file"),
                  {{QStringLiteral("path"), QStringLiteral("sub/new.txt")},
                   {QStringLiteral("old_string"), QStringLiteral("one")},
                   {QStringLiteral("new_string"), QStringLiteral("1")},
                   {QStringLiteral("replace_all"), true}});
    QVERIFY(edited.ok);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromUtf8(file.readAll()), QStringLiteral("1 two 1"));
  }

  void readBeforeEditGuard()
  {
    context.observations = std::make_shared<FsObservations>();
    context.readBeforeEdit = true;
    write(QStringLiteral("guard.txt"), QStringLiteral("alpha beta"));

    // Edit of an existing, never-read file is refused with the remedy.
    ToolResult edited = call(QStringLiteral("edit_file"),
                             {{QStringLiteral("path"), QStringLiteral("guard.txt")},
                              {QStringLiteral("old_string"), QStringLiteral("alpha")},
                              {QStringLiteral("new_string"), QStringLiteral("ALPHA")}});
    QVERIFY(!edited.ok);
    QVERIFY(edited.output.contains(QStringLiteral("has not been read")));

    // After a successful read the same edit passes.
    QVERIFY(call(QStringLiteral("read_file"),
                 {{QStringLiteral("path"), QStringLiteral("guard.txt")}}).ok);
    edited = call(QStringLiteral("edit_file"),
                  {{QStringLiteral("path"), QStringLiteral("guard.txt")},
                   {QStringLiteral("old_string"), QStringLiteral("alpha")},
                   {QStringLiteral("new_string"), QStringLiteral("ALPHA")}});
    QVERIFY(edited.ok);

    // External change since the read => stale refusal before any bytes move.
    write(QStringLiteral("guard.txt"), QStringLiteral("externally changed beta"));
    edited = call(QStringLiteral("edit_file"),
                  {{QStringLiteral("path"), QStringLiteral("guard.txt")},
                   {QStringLiteral("old_string"), QStringLiteral("externally")},
                   {QStringLiteral("new_string"), QStringLiteral("X")}});
    QVERIFY(!edited.ok);
    QVERIFY(edited.output.contains(QStringLiteral("changed since it was read")));
    QFile untouched(dir.path() + QStringLiteral("/guard.txt"));
    QVERIFY(untouched.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromUtf8(untouched.readAll()), QStringLiteral("externally changed beta"));
    untouched.close();

    // Create of an absent file is allowed unobserved...
    ToolResult created = call(QStringLiteral("write_file"),
                              {{QStringLiteral("path"), QStringLiteral("fresh.txt")},
                               {QStringLiteral("content"), QStringLiteral("new")}});
    QVERIFY(created.ok);

    // ...but a read-miss records absence: if the file appears afterwards,
    // the guarded write is stale.
    QVERIFY(!call(QStringLiteral("read_file"),
                  {{QStringLiteral("path"), QStringLiteral("later.txt")}}).ok);
    write(QStringLiteral("later.txt"), QStringLiteral("surprise"));
    created = call(QStringLiteral("write_file"),
                   {{QStringLiteral("path"), QStringLiteral("later.txt")},
                    {QStringLiteral("content"), QStringLiteral("overwrite")}});
    QVERIFY(!created.ok);
    QVERIFY(created.output.contains(QStringLiteral("changed since it was read")));

    // Guard off: edit without read passes again.
    context.readBeforeEdit = false;
    edited = call(QStringLiteral("edit_file"),
                  {{QStringLiteral("path"), QStringLiteral("guard.txt")},
                   {QStringLiteral("old_string"), QStringLiteral("externally")},
                   {QStringLiteral("new_string"), QStringLiteral("Y")}});
    QVERIFY(edited.ok);
  }

  void fuzzyEditReplacers()
  {
    // Guard off in this test (no observation store): pure matching behavior.
    write(QStringLiteral("fuzzy.txt"),
          QStringLiteral("if (x) {\n    doThing(  );\n        indented();\n}\n"));
    // Whitespace drift inside a line: exact fails, whitespace-normalized hits.
    ToolResult edited = call(QStringLiteral("edit_file"),
                             {{QStringLiteral("path"), QStringLiteral("fuzzy.txt")},
                              {QStringLiteral("old_string"), QStringLiteral("doThing( );")},
                              {QStringLiteral("new_string"), QStringLiteral("doOther();")}});
    QVERIFY2(edited.ok, qPrintable(edited.output));
    // Indentation drift: needle dedented relative to the file block.
    edited = call(QStringLiteral("edit_file"),
                  {{QStringLiteral("path"), QStringLiteral("fuzzy.txt")},
                   {QStringLiteral("old_string"), QStringLiteral("indented();")},
                   {QStringLiteral("new_string"), QStringLiteral("indented2();\nmore();")}});
    QVERIFY2(edited.ok, qPrintable(edited.output));
    QFile file(dir.path() + QStringLiteral("/fuzzy.txt"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QString content = QString::fromUtf8(file.readAll());
    file.close();
    QVERIFY(content.contains(QStringLiteral("doOther();")));
    // Replacement lines after the first inherit the deeper indentation.
    QVERIFY(content.contains(QStringLiteral("        indented2();\n        more();")));
  }

  void postEditFormatAndDiagnostics()
  {
    context.formatCommands = {{QStringLiteral("txt"), QStringLiteral("sed -i s/foo/bar/ $FILE")}};
    ToolResult created = call(QStringLiteral("write_file"),
                              {{QStringLiteral("path"), QStringLiteral("fmt.txt")},
                               {QStringLiteral("content"), QStringLiteral("foo")}});
    QVERIFY2(created.ok, qPrintable(created.output));
    // Formatter ran post-write; the recorded change reflects disk content.
    QCOMPARE(created.data.value(QStringLiteral("change")).toObject().value(QStringLiteral("after")).toString(),
             QStringLiteral("bar"));
    QFile file(dir.path() + QStringLiteral("/fmt.txt"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromUtf8(file.readAll()), QStringLiteral("bar"));
    file.close();

    context.diagnoseCommands = {QStringLiteral("echo 'fmt.txt:1: bad thing'; echo 'other.txt:2: irrelevant'")};
    const ToolResult edited = call(QStringLiteral("edit_file"),
                                   {{QStringLiteral("path"), QStringLiteral("fmt.txt")},
                                    {QStringLiteral("old_string"), QStringLiteral("bar")},
                                    {QStringLiteral("new_string"), QStringLiteral("baz")}} );
    // Guard is inactive here (no observation store), edit passes.
    QVERIFY2(edited.ok, qPrintable(edited.output));
    QVERIFY(edited.output.contains(QStringLiteral("[diagnostics for fmt.txt]")));
    QVERIFY(edited.output.contains(QStringLiteral("bad thing")));
    QVERIFY(!edited.output.contains(QStringLiteral("irrelevant")));
  }

  void parallelReadObservationsAreThreadSafe()
  {
    // Parallel read-only dispatch records fs observations from worker
    // threads concurrently against one shared store: must not race/crash
    // and must record every file.
    auto observations = std::make_shared<FsObservations>();
    context.observations = observations;
    context.readBeforeEdit = true;
    QVector<QFuture<ToolResult>> futures;
    for (int i = 0; i < 8; ++i) {
      const QString name = QStringLiteral("par%1.txt").arg(i);
      write(name, QStringLiteral("content %1").arg(i));
      const ToolContext ctx = context;
      futures.append(QtConcurrent::run([ctx, name] {
        return ToolRegistry(ctx).execute(QStringLiteral("read_file"),
                                         {{QStringLiteral("path"), name}});
      }));
    }
    for (QFuture<ToolResult> &future : futures) {
      QVERIFY2(future.result().ok, qPrintable(future.result().output));
    }
    QCOMPARE(observations->entries.size(), 8);
  }

  void memoryToolsLifecycle()
  {
    context.memoryPath = dir.path() + QStringLiteral("/.lazycoder/memory.json");
    // Disabled by default: inert.
    QVERIFY(!call(QStringLiteral("memory_save"),
                  {{QStringLiteral("action"), QStringLiteral("remember")},
                   {QStringLiteral("key"), QStringLiteral("k")},
                   {QStringLiteral("text"), QStringLiteral("v")}})
                 .ok);
    context.memoryEnabled = true;
    QVERIFY(ToolRegistry::known(QStringLiteral("memory_recall")));
    QCOMPARE(permissionKindForToolCall(QStringLiteral("memory_save"), {}), QStringLiteral("write"));
    QVERIFY(permissionKindForToolCall(QStringLiteral("memory_recall"), {}).isEmpty());

    QVERIFY2(call(QStringLiteral("memory_save"),
                  {{QStringLiteral("action"), QStringLiteral("remember")},
                   {QStringLiteral("key"), QStringLiteral("test-command")},
                   {QStringLiteral("text"), QStringLiteral("Run tests with ctest --test-dir build")},
                   {QStringLiteral("topic"), QStringLiteral("build")}})
                 .ok,
             "save failed");
    const QString memoryDb = QDir(context.workspaceRoot)
                                 .filePath(QStringLiteral(".lazycoder/memory.sqlite"));
    QVERIFY(QFileInfo::exists(memoryDb));

    // Secret-looking text is rejected and not persisted.
    QVERIFY(!call(QStringLiteral("memory_save"),
                  {{QStringLiteral("action"), QStringLiteral("remember")},
                   {QStringLiteral("key"), QStringLiteral("creds")},
                   {QStringLiteral("text"), QStringLiteral("api_key: abc123secret")}})
                 .ok);

    const ToolResult found = call(QStringLiteral("memory_recall"),
                                  {{QStringLiteral("query"), QStringLiteral("ctest")}});
    QVERIFY(found.ok);
    QVERIFY(found.output.contains(QStringLiteral("test-command")));
    QVERIFY(!found.output.contains(QStringLiteral("abc123secret")));
    QVERIFY(call(QStringLiteral("memory_recall"), {}).ok);

    // correct requires an existing key; remember upserts.
    QVERIFY(!call(QStringLiteral("memory_save"),
                  {{QStringLiteral("action"), QStringLiteral("correct")},
                   {QStringLiteral("key"), QStringLiteral("missing")},
                   {QStringLiteral("text"), QStringLiteral("v")}})
                 .ok);
    QVERIFY(call(QStringLiteral("memory_save"),
                 {{QStringLiteral("action"), QStringLiteral("correct")},
                  {QStringLiteral("key"), QStringLiteral("test-command")},
                  {QStringLiteral("text"), QStringLiteral("Use ninja -C build")}})
                .ok);
    QVERIFY(call(QStringLiteral("memory_recall"), {{QStringLiteral("query"), QStringLiteral("ninja")}}).output
                .contains(QStringLiteral("ninja")));

    QVERIFY(call(QStringLiteral("memory_save"),
                 {{QStringLiteral("action"), QStringLiteral("forget")},
                  {QStringLiteral("key"), QStringLiteral("test-command")}})
                .ok);
    QVERIFY(!call(QStringLiteral("memory_save"),
                  {{QStringLiteral("action"), QStringLiteral("forget")},
                   {QStringLiteral("key"), QStringLiteral("test-command")}})
                 .ok);

    // Dedicated memory_forget and memory_save type/correct history.
    QVERIFY(call(QStringLiteral("memory_save"),
                 {{QStringLiteral("action"), QStringLiteral("remember")},
                  {QStringLiteral("key"), QStringLiteral("style")},
                  {QStringLiteral("text"), QStringLiteral("Prefer tabs over spaces")},
                  {QStringLiteral("type"), QStringLiteral("preference")}})
                .ok);
    QVERIFY(ToolRegistry::known(QStringLiteral("memory_forget")));
    QCOMPARE(permissionKindForToolCall(QStringLiteral("memory_forget"), {}), QStringLiteral("write"));
    const ToolResult forgotten = call(QStringLiteral("memory_forget"),
                                      {{QStringLiteral("key"), QStringLiteral("style")}});
    QVERIFY2(forgotten.ok, qPrintable(forgotten.output));
    QVERIFY(!call(QStringLiteral("memory_forget"),
                  {{QStringLiteral("key"), QStringLiteral("style")}})
                 .ok);
  }

  void commandRulesEvaluate()
  {
    QVERIFY(isReadOnlyCommand(QStringLiteral("git status")));
    QVERIFY(isReadOnlyCommand(QStringLiteral("git log --oneline -5")));
    QVERIFY(isReadOnlyCommand(QStringLiteral("ls -la src")));
    QVERIFY(!isReadOnlyCommand(QStringLiteral("git status; rm -rf .")));
    QVERIFY(!isReadOnlyCommand(QStringLiteral("git diff $(whoami)")));
    QVERIFY(!isReadOnlyCommand(QStringLiteral("git branch -d feature")));
    QVERIFY(!isReadOnlyCommand(QStringLiteral("npm test")));

    // Built-in allow when no user rules.
    QCOMPARE(evaluateCommandRules(QStringLiteral("git status -sb"), {}), QStringLiteral("allow"));
    QVERIFY(evaluateCommandRules(QStringLiteral("npm test"), {}).isEmpty());

    // Last match wins; user deny overrides the built-in allow.
    const QJsonArray rules{
        QJsonObject{{QStringLiteral("pattern"), QStringLiteral("npm *")},
                    {QStringLiteral("action"), QStringLiteral("allow")}},
        QJsonObject{{QStringLiteral("pattern"), QStringLiteral("git *")},
                    {QStringLiteral("action"), QStringLiteral("deny")}},
        QJsonObject{{QStringLiteral("pattern"), QStringLiteral("git status*")},
                    {QStringLiteral("action"), QStringLiteral("allow")}}};
    QCOMPARE(evaluateCommandRules(QStringLiteral("npm run build"), rules), QStringLiteral("allow"));
    QCOMPARE(evaluateCommandRules(QStringLiteral("git push"), rules), QStringLiteral("deny"));
    QCOMPARE(evaluateCommandRules(QStringLiteral("git status"), rules), QStringLiteral("allow"));
    QCOMPARE(evaluateCommandRules(QStringLiteral("git diff"), rules), QStringLiteral("deny"));
  }

  void permissionsGateTools()
  {
    context.allowWrite = false;
    const ToolResult result = call(QStringLiteral("write_file"),
                                   {{QStringLiteral("path"), QStringLiteral("x.txt")},
                                    {QStringLiteral("content"), QStringLiteral("x")}});
    QVERIFY(!result.ok);
    QVERIFY(result.output.contains(QStringLiteral("Permissions")));

    context.allowCommands = false;
    QVERIFY(!call(QStringLiteral("run_command"), {{QStringLiteral("command"), QStringLiteral("true")}}).ok);
  }

  void listsGlobsAndSearches()
  {
    write(QStringLiteral("src/a.cpp"), QStringLiteral("int main() { return 0; }\n// needle here\n"));
    write(QStringLiteral("src/b.txt"), QStringLiteral("needle in text\n"));
    write(QStringLiteral("docs/c.md"), QStringLiteral("nothing\n"));

    const ToolResult listing = call(QStringLiteral("list_directory"), {});
    QVERIFY(listing.ok);
    QVERIFY(listing.output.contains(QStringLiteral("[dir] src")));

    const ToolResult glob = call(QStringLiteral("glob_files"),
                                 {{QStringLiteral("pattern"), QStringLiteral("src/**/*.cpp")}});
    QVERIFY(glob.ok);
    QVERIFY(glob.output.contains(QStringLiteral("src/a.cpp")));
    QVERIFY(!glob.output.contains(QStringLiteral("src/b.txt")));

    const ToolResult search = call(QStringLiteral("search_files"),
                                   {{QStringLiteral("pattern"), QStringLiteral("needle")}});
    QVERIFY(search.ok);
    QVERIFY(search.output.contains(QStringLiteral("src/a.cpp:2:")));
    QVERIFY(search.output.contains(QStringLiteral("src/b.txt:1:")));
    QVERIFY(!search.output.contains(QStringLiteral("docs/c.md")));

    const ToolResult filtered = call(QStringLiteral("search_files"),
                                     {{QStringLiteral("pattern"), QStringLiteral("needle")},
                                      {QStringLiteral("include"), QStringLiteral("*.txt")}});
    QVERIFY(filtered.ok);
    QVERIFY(!filtered.output.contains(QStringLiteral("a.cpp")));
  }

  void runsCommandsInTheWorkspace()
  {
    const ToolResult result = call(QStringLiteral("run_command"),
                                   {{QStringLiteral("command"), QStringLiteral("pwd && echo hello")}});
    QVERIFY(result.ok);
    QVERIFY(result.output.contains(QDir::cleanPath(dir.path())));
    QVERIFY(result.output.contains(QStringLiteral("hello")));
    QVERIFY(result.output.contains(QStringLiteral("[exit 0]")));
  }

  void liveOutputStreamsChunks()
  {
    QStringList chunks;
    QElapsedTimer elapsed;
    elapsed.start();
    qint64 firstAt = -1;
    context.onOutput = [&](const QString &chunk) {
      if (firstAt < 0) firstAt = elapsed.elapsed();
      chunks.append(chunk);
    };
    const ToolResult result = call(
        QStringLiteral("run_command"),
        {{QStringLiteral("command"), QStringLiteral("for i in 1 2 3; do echo $i; sleep 0.3; done")}});
    QVERIFY(result.ok);
    QVERIFY(result.output.contains(QStringLiteral("3")));
    QVERIFY(!chunks.isEmpty());
    QVERIFY(firstAt >= 0);
    QVERIFY2(firstAt < 600, qPrintable(QString::number(firstAt)));
    QVERIFY(chunks.join(QString()).contains(QStringLiteral("1")));
  }

  void liveOutputStreamsSplitUtf8()
  {
    QString streamed;
    context.onOutput = [&](const QString &chunk) { streamed += chunk; };
    const ToolResult result = call(
        QStringLiteral("run_command"),
        {{QStringLiteral("command"), QStringLiteral("printf '\\303'; sleep 0.2; printf '\\251\\n'")}});
    QVERIFY(result.ok);
    QVERIFY2(result.output.contains(QStringLiteral("é")), qPrintable(result.output));
    QVERIFY2(streamed.contains(QStringLiteral("é")), qPrintable(streamed));
    QVERIFY(!streamed.contains(QChar::ReplacementCharacter));
  }

  void cancellationStopsTools()
  {
    auto flag = std::make_shared<std::atomic_bool>(true);
    context.cancelled = flag;
    const ToolResult result = call(QStringLiteral("run_command"), {{QStringLiteral("command"), QStringLiteral("sleep 5")}});
    QVERIFY(!result.ok);
    QCOMPARE(result.output, QStringLiteral("Cancelled"));
  }

  void schemasAreWellFormed()
  {
    const QVector<ToolSchema> schemas = ToolRegistry::schemas();
    QVERIFY(schemas.size() >= 10);
    for (const ToolSchema &schema : schemas) {
      QVERIFY(ToolRegistry::known(schema.name));
      QVERIFY(!schema.description.isEmpty());
      QCOMPARE(schema.parameters.value(QStringLiteral("type")).toString(), QStringLiteral("object"));
    }
  }

  void schemaPayloadIsCompactAndReadFileAdvertisesRanges()
  {
    QHash<QString, ToolSchema> schemas;
    QJsonArray definitions;
    for (const ToolSchema &schema : ToolRegistry::schemas()) {
      schemas.insert(schema.name, schema);
      definitions.append(QJsonObject{
          {QStringLiteral("type"), QStringLiteral("function")},
          {QStringLiteral("function"),
           QJsonObject{{QStringLiteral("name"), schema.name},
                       {QStringLiteral("description"), schema.description},
                       {QStringLiteral("parameters"), schema.parameters}}}});
    }
    const ToolSchema read = schemas.value(QStringLiteral("read_file"));
    const QJsonObject properties = read.parameters.value(QStringLiteral("properties")).toObject();
    QVERIFY(properties.contains(QStringLiteral("offset")));
    QVERIFY(properties.contains(QStringLiteral("limit")));
    const int payloadBytes =
        QJsonDocument(definitions).toJson(QJsonDocument::Compact).size();
    QVERIFY2(payloadBytes < 20000,
             qPrintable(QStringLiteral("tool schema payload %1 bytes").arg(payloadBytes)));

    write(QStringLiteral("lines.txt"), QStringLiteral("one\ntwo\nthree\nfour"));
    const ToolResult range = call(QStringLiteral("read_file"),
                                  {{QStringLiteral("path"), QStringLiteral("lines.txt")},
                                   {QStringLiteral("offset"), 2},
                                   {QStringLiteral("limit"), 2}});
    QVERIFY(range.ok);
    QVERIFY(range.output.contains(QStringLiteral("2\ttwo")));
    QVERIFY(range.output.contains(QStringLiteral("3\tthree")));
    QVERIFY(!range.output.contains(QStringLiteral("4\tfour")));
    QVERIFY(range.output.contains(QStringLiteral("offset=4")));
  }

  void goalToolsReportData()
  {
    const ToolResult set = call(QStringLiteral("set_goal"), {{QStringLiteral("objective"), QStringLiteral("Do the thing")}});
    QVERIFY(set.ok);
    QCOMPARE(set.data.value(QStringLiteral("goalCreate")).toObject().value(QStringLiteral("objective")).toString(),
             QStringLiteral("Do the thing"));
    context.goal.hasGoal = true;
    context.goal.phase = QStringLiteral("active");
    context.goal.objective = QStringLiteral("Do the thing");
    context.goal.roundsStarted = 1;
    context.goal.maxRounds = 8;
    const ToolResult update = call(QStringLiteral("update_goal"),
                                   {{QStringLiteral("phase"), QStringLiteral("complete")},
                                    {QStringLiteral("summary"), QStringLiteral("done")}});
    QVERIFY(update.ok);
    QCOMPARE(update.data.value(QStringLiteral("goalUpdate")).toObject().value(QStringLiteral("action")).toString(),
             QStringLiteral("complete"));
  }

  void goalRevisionFencingRejectsStale()
  {
    context.goal.hasGoal = true;
    context.goal.id = QStringLiteral("g1");
    context.goal.revision = 3;
    context.goal.phase = QStringLiteral("active");
    context.goal.objective = QStringLiteral("Do the thing");
    context.goal.roundsStarted = 1;
    context.goal.maxRounds = 8;

    const ToolResult stale = call(QStringLiteral("update_goal"),
                                  {{QStringLiteral("action"), QStringLiteral("complete")},
                                   {QStringLiteral("revision"), 2.0}});
    QVERIFY(!stale.ok);
    QVERIFY(stale.output.contains(QStringLiteral("stale revision")));

    const ToolResult fresh = call(QStringLiteral("update_goal"),
                                  {{QStringLiteral("action"), QStringLiteral("complete")},
                                   {QStringLiteral("revision"), 3.0}});
    QVERIFY(fresh.ok);
    QCOMPARE(fresh.data.value(QStringLiteral("goalUpdate")).toObject().value(QStringLiteral("action")).toString(),
             QStringLiteral("complete"));

    // get_goal exposes the fence so the model can quote it back.
    const ToolResult read = call(QStringLiteral("get_goal"), {});
    QVERIFY(read.output.contains(QStringLiteral("\"revision\":3")));
    QVERIFY(read.output.contains(QStringLiteral("\"armed\":false")));
  }

  void goalAuthorityAndBlockedThreshold()
  {
    context.goal.hasGoal = true;
    context.goal.id = QStringLiteral("g1");
    context.goal.revision = 1;
    context.goal.phase = QStringLiteral("active");
    context.goal.objective = QStringLiteral("Do the thing");
    context.goal.roundsStarted = 1;
    context.goal.maxRounds = 8;
    context.goalBlockedAfterRounds = 3;

    // Blocked before the consecutive-rounds threshold: rejected.
    const ToolResult early = call(QStringLiteral("update_goal"),
                                  {{QStringLiteral("action"), QStringLiteral("blocked")},
                                   {QStringLiteral("reason"), QStringLiteral("no network")}});
    QVERIFY(!early.ok);
    QVERIFY(early.output.contains(QStringLiteral("blocked may only be reported after")));

    // Control-plane actions need a direct human turn.
    context.isDirectHuman = false;
    QVERIFY(!call(QStringLiteral("update_goal"), {{QStringLiteral("action"), QStringLiteral("pause")}}).ok);
    QVERIFY(!call(QStringLiteral("create_goal"),
                  {{QStringLiteral("objective"), QStringLiteral("Nested goal")}}).ok);
    // Completion inside a continuation round stays allowed.
    QVERIFY(call(QStringLiteral("update_goal"), {{QStringLiteral("action"), QStringLiteral("complete")}}).ok);

    // The model may not resume a goal the human paused.
    context.isDirectHuman = true;
    context.goal.phase = QStringLiteral("paused");
    QVERIFY(!call(QStringLiteral("update_goal"), {{QStringLiteral("action"), QStringLiteral("resume")}}).ok);

    // Blocked accepted once the threshold is met.
    context.goal.phase = QStringLiteral("active");
    context.goal.roundsStarted = 3;
    QVERIFY(call(QStringLiteral("update_goal"),
                 {{QStringLiteral("action"), QStringLiteral("blocked")},
                  {QStringLiteral("reason"), QStringLiteral("network-down: api unreachable")}}).ok);
  }

  void wakeupToolsReportPatches()
  {
    const ToolResult scheduled = call(QStringLiteral("schedule_wakeup"),
                                      {{QStringLiteral("delay_seconds"), 60.0},
                                       {QStringLiteral("reason"), QStringLiteral("deploy")}});
    QVERIFY(scheduled.ok);
    const QJsonObject wakeup = scheduled.data.value(QStringLiteral("wakeup")).toObject();
    QVERIFY(!wakeup.value(QStringLiteral("id")).toString().isEmpty());
    QVERIFY(wakeup.value(QStringLiteral("dueAt")).toDouble() > 0);
    QCOMPARE(wakeup.value(QStringLiteral("reason")).toString(), QStringLiteral("deploy"));

    QVERIFY(!call(QStringLiteral("schedule_wakeup"), {{QStringLiteral("delay_seconds"), 0.0}}).ok);

    const ToolResult cancelled = call(QStringLiteral("cancel_wakeup"),
                                      {{QStringLiteral("id"), wakeup.value(QStringLiteral("id")).toString()}});
    QVERIFY(cancelled.ok);
    QCOMPARE(cancelled.data.value(QStringLiteral("wakeupCancel")).toObject().value(QStringLiteral("id")).toString(),
             wakeup.value(QStringLiteral("id")).toString());
    QVERIFY(ToolRegistry::known(QStringLiteral("schedule_wakeup")));
    QVERIFY(ToolRegistry::known(QStringLiteral("cancel_wakeup")));
  }

  void backgroundProcessLifecycle()
  {
    BackgroundProcessManager manager;
    context.bgProcesses = &manager;
    context.sessionId = QStringLiteral("s-bg");

    QVERIFY(ToolRegistry::known(QStringLiteral("background_process")));
    // Only the start action is command-gated; read-only actions are not.
    QCOMPARE(permissionKindForToolCall(QStringLiteral("background_process"),
                                       {{QStringLiteral("action"), QStringLiteral("start")}}),
             QStringLiteral("command"));
    QVERIFY(permissionKindForToolCall(QStringLiteral("background_process"),
                                      {{QStringLiteral("action"), QStringLiteral("logs")}})
                .isEmpty());

    // Start denied without command permission.
    context.allowCommands = false;
    QVERIFY(!call(QStringLiteral("background_process"),
                  {{QStringLiteral("action"), QStringLiteral("start")},
                   {QStringLiteral("command"), QStringLiteral("echo hi")}})
                 .ok);
    context.allowCommands = true;

    const ToolResult started = call(QStringLiteral("background_process"),
                                    {{QStringLiteral("action"), QStringLiteral("start")},
                                     {QStringLiteral("command"), QStringLiteral("printf 'hello-bg\\n'; sleep 0.2")}});
    QVERIFY2(started.ok, qPrintable(started.output));
    const QString id = started.data.value(QStringLiteral("backgroundProcessId")).toString();
    QVERIFY(!id.isEmpty());

    // Status of another session must not see it.
    BackgroundProcessInfo foreign;
    QVERIFY(!manager.info(QStringLiteral("other"), id, &foreign));

    // Poll (event loop) until the process exits and output is retained.
    BackgroundProcessInfo info;
    for (int i = 0; i < 100 && (!manager.info(QStringLiteral("s-bg"), id, &info) || info.running); ++i) {
      QTest::qWait(50);
    }
    QVERIFY(manager.info(QStringLiteral("s-bg"), id, &info));
    QVERIFY(!info.running);
    QVERIFY(info.hasExitCode);
    QCOMPARE(info.exitCode, 0);
    QVERIFY(info.tail.contains(QStringLiteral("hello-bg")));

    const ToolResult logs = call(QStringLiteral("background_process"),
                                 {{QStringLiteral("action"), QStringLiteral("logs")},
                                  {QStringLiteral("id"), id}});
    QVERIFY(logs.ok);
    QVERIFY(logs.output.contains(QStringLiteral("hello-bg")));

    // Listing shows it; stop removes the finished entry.
    QVERIFY(call(QStringLiteral("background_process"), {{QStringLiteral("action"), QStringLiteral("list")}}).ok);
    QVERIFY(call(QStringLiteral("background_process"),
                 {{QStringLiteral("action"), QStringLiteral("stop")}, {QStringLiteral("id"), id}})
                .ok);
    QVERIFY(!call(QStringLiteral("background_process"),
                  {{QStringLiteral("action"), QStringLiteral("status")}, {QStringLiteral("id"), id}})
                 .ok);

    // A long-running process: monitor reports running, stop terminates it.
    const ToolResult sleeper = call(QStringLiteral("background_process"),
                                    {{QStringLiteral("action"), QStringLiteral("start")},
                                     {QStringLiteral("command"), QStringLiteral("sleep 30")}});
    QVERIFY2(sleeper.ok, qPrintable(sleeper.output));
    const QString sleepId = sleeper.data.value(QStringLiteral("backgroundProcessId")).toString();
    const ToolResult mon = call(QStringLiteral("background_process"),
                                {{QStringLiteral("action"), QStringLiteral("monitor")},
                                 {QStringLiteral("id"), sleepId}});
    QVERIFY(mon.ok);
    QVERIFY(mon.output.contains(QStringLiteral("running=yes")));
    QVERIFY(call(QStringLiteral("background_process"),
                 {{QStringLiteral("action"), QStringLiteral("stop")}, {QStringLiteral("id"), sleepId}})
                .ok);
    for (int i = 0; i < 100; ++i) {
      BackgroundProcessInfo s;
      if (!manager.info(QStringLiteral("s-bg"), sleepId, &s) || !s.running) break;
      QTest::qWait(50);
    }
    BackgroundProcessInfo after;
    QVERIFY(manager.info(QStringLiteral("s-bg"), sleepId, &after));
    QVERIFY(!after.running);
  }

  void largeCommandOutputSpillsToFile()
  {
    const QString spillDir = dir.path() + QStringLiteral("/.lazycoder/tool-outputs");
    const int before = QDir(spillDir).entryList(QStringList{QStringLiteral("tool_*.txt")}).size();

    const ToolResult big = call(QStringLiteral("run_command"),
                                {{QStringLiteral("command"), QStringLiteral("seq 1 3000")}});
    QVERIFY(big.ok);
    QVERIFY(big.output.contains(QStringLiteral(".lazycoder/tool-outputs/tool_")));
    // Head+tail preview: first and last lines present, middle omitted.
    QVERIFY(big.output.startsWith(QStringLiteral("1\n2\n")));
    QVERIFY(big.output.contains(QStringLiteral("\n3000\n")));
    QVERIFY(!big.output.contains(QStringLiteral("\n1500\n")));
    QVERIFY(big.output.contains(QStringLiteral("lines omitted")));

    const QStringList files = QDir(spillDir).entryList(QStringList{QStringLiteral("tool_*.txt")});
    QCOMPARE(files.size(), before + 1);
    QFile spilled(QDir(spillDir).filePath(files.last()));
    QVERIFY(spilled.open(QIODevice::ReadOnly));
    const QString full = QString::fromUtf8(spilled.readAll());
    QVERIFY(full.contains(QStringLiteral("3000")));

    const ToolResult small = call(QStringLiteral("run_command"),
                                  {{QStringLiteral("command"), QStringLiteral("echo hi")}});
    QVERIFY(small.ok);
    QVERIFY(small.output.contains(QStringLiteral("hi")));
    QVERIFY(!small.output.contains(QStringLiteral("tool-outputs")));
  }

  void userQuestionsParseAndFormat()
  {
    const QJsonObject input{
        {QStringLiteral("questions"),
         QJsonArray{QJsonObject{{QStringLiteral("question"), QStringLiteral("Ship it?")},
                                {QStringLiteral("header"), QStringLiteral("Release train")},
                                {QStringLiteral("multiSelect"), true},
                                {QStringLiteral("options"),
                                 QJsonArray{QJsonObject{{QStringLiteral("label"), QStringLiteral("Today")},
                                                        {QStringLiteral("description"), QStringLiteral("This afternoon")},
                                                        {QStringLiteral("preview"), QStringLiteral("**bold** plan")}},
                                            QStringLiteral("Friday")}}}}}};
    const QVector<UserQuestion> questions = parseUserQuestions(input);
    QCOMPARE(questions.size(), 1);
    QCOMPARE(questions.first().header, QStringLiteral("Release train"));
    QVERIFY(questions.first().multiSelect);
    QCOMPARE(questions.first().options.size(), 2);
    QCOMPARE(questions.first().options.at(1).label, QStringLiteral("Friday"));

    // Single-question shorthand + default header.
    const QVector<UserQuestion> single = parseUserQuestions(
        QJsonObject{{QStringLiteral("question"), QStringLiteral("Which color?")},
                    {QStringLiteral("options"), QJsonArray{QStringLiteral("Red"), QStringLiteral("Blue")}}});
    QCOMPARE(single.size(), 1);
    QCOMPARE(single.first().header, QStringLiteral("Question 1"));
    QVERIFY(!single.first().multiSelect);

    const QString formatted = formatUserQuestions(
        input, QStringLiteral(R"({"answers":{"Ship it?":"Today, Friday"}})"));
    QVERIFY(formatted.contains(QStringLiteral("[Release train] Ship it?")));
    QVERIFY(formatted.contains(QStringLiteral("Answer: Today, Friday")));

    // Registry safety net + schema.
    QVERIFY(!call(QStringLiteral("question"), input).ok);
    QVERIFY(ToolRegistry::known(QStringLiteral("question")));
    QCOMPARE(ToolRegistry::questionSchema().name, QStringLiteral("question"));
  }

  void todoWriteValidatesWholeList()
  {
    const ToolResult ok = call(QStringLiteral("todo_write"),
                               {{QStringLiteral("todos"),
                                 QJsonArray{QJsonObject{{QStringLiteral("content"), QStringLiteral("Write code")},
                                                        {QStringLiteral("status"), QStringLiteral("in_progress")}},
                                            QJsonObject{{QStringLiteral("content"), QStringLiteral("Write tests")},
                                                        {QStringLiteral("status"), QStringLiteral("pending")}}}}});
    QVERIFY(ok.ok);
    QCOMPARE(ok.output, QStringLiteral("Updated todo list: 1 pending, 1 in progress, 0 completed."));
    QCOMPARE(ok.data.value(QStringLiteral("todos")).toArray().size(), 2);

    // DSH single-active discipline + validation errors surface as tool errors.
    QVERIFY(!call(QStringLiteral("todo_write"),
                  {{QStringLiteral("todos"),
                    QJsonArray{QJsonObject{{QStringLiteral("content"), QStringLiteral("A")},
                                           {QStringLiteral("status"), QStringLiteral("in_progress")}},
                               QJsonObject{{QStringLiteral("content"), QStringLiteral("B")},
                                           {QStringLiteral("status"), QStringLiteral("in_progress")}}}}})
                 .ok);
    QVERIFY(!call(QStringLiteral("todo_write"),
                  {{QStringLiteral("todos"),
                    QJsonArray{QJsonObject{{QStringLiteral("content"), QStringLiteral("  ")},
                                           {QStringLiteral("status"), QStringLiteral("pending")}}}}})
                 .ok);
    QVERIFY(!call(QStringLiteral("todo_write"),
                  {{QStringLiteral("todos"),
                    QJsonArray{QJsonObject{{QStringLiteral("content"), QStringLiteral("A")},
                                           {QStringLiteral("status"), QStringLiteral("pending")}},
                               QJsonObject{{QStringLiteral("content"), QStringLiteral("A")},
                                           {QStringLiteral("status"), QStringLiteral("completed")}}}}})
                 .ok);
    QVERIFY(!call(QStringLiteral("todo_write"),
                  {{QStringLiteral("todos"),
                    QJsonArray{QJsonObject{{QStringLiteral("content"), QStringLiteral("A")},
                                           {QStringLiteral("status"), QStringLiteral("doing")}}}}})
                 .ok);
    QVERIFY(ToolRegistry::known(QStringLiteral("todo_write")));
  }

  void permissionKindsMapTools()
  {
    QCOMPARE(permissionKindForTool(QStringLiteral("write_file")), QStringLiteral("write"));
    QCOMPARE(permissionKindForTool(QStringLiteral("edit_file")), QStringLiteral("write"));
    QCOMPARE(permissionKindForTool(QStringLiteral("run_command")), QStringLiteral("command"));
    QCOMPARE(permissionKindForTool(QStringLiteral("docker_action")), QStringLiteral("command"));
    QCOMPARE(permissionKindForTool(QStringLiteral("preview_act")), QStringLiteral("command"));
    QCOMPARE(permissionKindForTool(QStringLiteral("preview_evaluate")), QStringLiteral("command"));
    QCOMPARE(permissionKindForTool(QStringLiteral("read_file")), QStringLiteral("read"));
    QCOMPARE(permissionKindForTool(QStringLiteral("list_files")), QStringLiteral("read"));
    QCOMPARE(permissionKindForTool(QStringLiteral("search_files")), QStringLiteral("read"));
    QCOMPARE(permissionKindForTool(QStringLiteral("glob_files")), QStringLiteral("read"));
    QCOMPARE(permissionKindForTool(QStringLiteral("docker_list")), QStringLiteral("read"));
    QCOMPARE(permissionKindForTool(QStringLiteral("docker_logs")), QStringLiteral("read"));
    QCOMPARE(permissionKindForTool(QStringLiteral("preview_act")), QStringLiteral("command"));
    QCOMPARE(permissionKindForTool(QStringLiteral("preview_scroll")), QStringLiteral("command"));
    QCOMPARE(permissionKindForTool(QStringLiteral("preview_key")), QStringLiteral("command"));
    QCOMPARE(permissionKindForTool(QStringLiteral("preview_select")), QStringLiteral("command"));
    QCOMPARE(permissionKindForTool(QStringLiteral("preview_viewport")), QStringLiteral("command"));
    QCOMPARE(permissionKindForTool(QStringLiteral("preview_open")), QStringLiteral("read"));
    QCOMPARE(permissionKindForTool(QStringLiteral("preview_snapshot")), QStringLiteral("read"));
    QCOMPARE(permissionKindForTool(QStringLiteral("preview_screenshot")), QStringLiteral("read"));
    QCOMPARE(permissionKindForTool(QStringLiteral("preview_console")), QStringLiteral("read"));
    QCOMPARE(permissionKindForTool(QStringLiteral("preview_network")), QStringLiteral("read"));
    QCOMPARE(permissionKindForTool(QStringLiteral("preview_wait")), QStringLiteral("read"));
    // Control-plane / meta tools need no gate.
    QVERIFY(permissionKindForTool(QStringLiteral("create_goal")).isEmpty());
    QVERIFY(permissionKindForTool(QStringLiteral("goal_complete")).isEmpty());
    QVERIFY(permissionKindForTool(QStringLiteral("todo_write")).isEmpty());
    QVERIFY(permissionKindForTool(QStringLiteral("task")).isEmpty());
    QVERIFY(permissionKindForTool(QStringLiteral("question")).isEmpty());
    QVERIFY(permissionKindForTool(QStringLiteral("schedule_wakeup")).isEmpty());
    QVERIFY(permissionKindForTool(QStringLiteral("nonsense_tool")).isEmpty());
  }

  void browserToolSchemasAndKnownNames()
  {
    const QHash<QString, QStringList> required{
        {QStringLiteral("preview_screenshot"), {}},
        {QStringLiteral("preview_console"), {}},
        {QStringLiteral("preview_network"), {}},
        {QStringLiteral("preview_wait"), {}},
        {QStringLiteral("preview_scroll"), {}},
        {QStringLiteral("preview_key"), {QStringLiteral("key")}},
        {QStringLiteral("preview_select"), {}},
        {QStringLiteral("preview_viewport"), {}}};
    QHash<QString, ToolSchema> schemas;
    for (const ToolSchema &schema : ToolRegistry::schemas()) schemas.insert(schema.name, schema);
    for (auto it = required.constBegin(); it != required.constEnd(); ++it) {
      QVERIFY2(ToolRegistry::known(it.key()), qPrintable(it.key()));
      QVERIFY2(schemas.contains(it.key()), qPrintable(it.key()));
      const ToolSchema &schema = schemas.value(it.key());
      QVERIFY(!schema.description.isEmpty());
      for (const QString &requiredName : it.value()) {
        QVERIFY2(schema.parameters.value(QStringLiteral("required")).toArray()
                     .contains(QJsonValue(requiredName)),
                 qPrintable(it.key() + QStringLiteral(" missing ") + requiredName));
      }
    }
    QVERIFY(schemas.value(QStringLiteral("preview_snapshot")).description
                .contains(QStringLiteral("accessibility")));
    QVERIFY(schemas.value(QStringLiteral("preview_snapshot")).description
                .contains(QStringLiteral("untrusted")));
  }

  void planAndSkillStubs()
  {
    QVERIFY(ToolRegistry::known(QStringLiteral("exit_plan")));
    QVERIFY(ToolRegistry::known(QStringLiteral("skill")));
    QVERIFY(permissionKindForTool(QStringLiteral("exit_plan")).isEmpty());
    QVERIFY(permissionKindForTool(QStringLiteral("skill")).isEmpty());

    // Registry safety nets: the loop intercepts both before the registry.
    const ToolResult plan = call(QStringLiteral("exit_plan"),
                                 {{QStringLiteral("plan"), QStringLiteral("# Plan\n1. step")}});
    QVERIFY(!plan.ok);
    QVERIFY(plan.output.contains(QStringLiteral("unavailable")));
    const ToolResult skill = call(QStringLiteral("skill"), {{QStringLiteral("name"), QStringLiteral("x")}});
    QVERIFY(!skill.ok);
    QVERIFY(skill.output.contains(QStringLiteral("unavailable")));

    // skill is offered generally; exit_plan only appended in Plan mode.
    bool hasSkill = false;
    bool hasExitPlan = false;
    for (const ToolSchema &schema : ToolRegistry::schemas()) {
      hasSkill = hasSkill || schema.name == QStringLiteral("skill");
      hasExitPlan = hasExitPlan || schema.name == QStringLiteral("exit_plan");
    }
    QVERIFY(hasSkill);
    QVERIFY(!hasExitPlan);
    QCOMPARE(ToolRegistry::exitPlanSchema().name, QStringLiteral("exit_plan"));
  }

  void taskDelegationStubAndSchema()
  {
    const ToolResult stub = call(QStringLiteral("task"),
                                 {{QStringLiteral("description"), QStringLiteral("research x")},
                                  {QStringLiteral("prompt"), QStringLiteral("look around")}});
    QVERIFY(!stub.ok);
    QVERIFY(stub.output.contains(QStringLiteral("unavailable in this runtime")));
    QVERIFY(ToolRegistry::known(QStringLiteral("task")));
    QCOMPARE(ToolRegistry::taskSchema().name, QStringLiteral("task"));
  }

  void backgroundGenerationPermissionIsOneShot()
  {
    QVERIFY(ToolRegistry::known(QStringLiteral("generate_background")));
    QCOMPARE(permissionKindForToolCall(QStringLiteral("generate_background"),
                                       {{QStringLiteral("prompt"), QStringLiteral("a lake")}}),
             QStringLiteral("background image generation"));
    QVERIFY(permissionKindForTool(QStringLiteral("generate_background")).isEmpty());
    QVERIFY(permissionKindAlwaysRequiresApproval(backgroundGenerationPermissionKind()));
    QVERIFY(permissionKindAlwaysRequiresApproval(QStringLiteral("background image generation")));
    QVERIFY(!permissionKindAlwaysRequiresApproval(QStringLiteral("write")));
    QVERIFY(!permissionKindAlwaysRequiresApproval(QStringLiteral("command")));
    QVERIFY(!permissionKindAlwaysRequiresApproval(QString()));

    bool hasSchema = false;
    for (const ToolSchema &schema : ToolRegistry::schemas()) {
      if (schema.name != QStringLiteral("generate_background")) continue;
      hasSchema = true;
      QCOMPARE(schema.parameters.value(QStringLiteral("type")).toString(),
               QStringLiteral("object"));
      QVERIFY(schema.parameters.value(QStringLiteral("required")).toArray().contains(
          QStringLiteral("prompt")));
    }
    QVERIFY(hasSchema);
  }

  void generateBackgroundRejectsMissingConfigAndReference()
  {
    context.backgroundImageModel = QStringLiteral("gpt-image-1");
    context.backgroundImageBaseUrl = QStringLiteral("http://127.0.0.1:1/v1");

    ToolResult result = call(QStringLiteral("generate_background"),
                             {{QStringLiteral("prompt"), QString()}});
    QVERIFY(!result.ok);
    QVERIFY(result.output.contains(QStringLiteral("prompt")));

    context.backgroundImageModel.clear();
    result = call(QStringLiteral("generate_background"),
                  {{QStringLiteral("prompt"), QStringLiteral("a lake")}});
    QVERIFY(!result.ok);
    QVERIFY(result.output.contains(QStringLiteral("not configured")));

    context.backgroundImageModel = QStringLiteral("gpt-image-1");
    context.backgroundImageBaseUrl.clear();
    result = call(QStringLiteral("generate_background"),
                  {{QStringLiteral("prompt"), QStringLiteral("a lake")}});
    QVERIFY(!result.ok);
    QVERIFY(result.output.contains(QStringLiteral("not configured")));

    context.backgroundImageBaseUrl = QStringLiteral("http://127.0.0.1:1/v1");
    context.activeBackgroundPath.clear();
    result = call(QStringLiteral("generate_background"),
                  {{QStringLiteral("prompt"), QStringLiteral("a lake")},
                   {QStringLiteral("use_reference"), true}});
    QVERIFY(!result.ok);
    QVERIFY(result.output.contains(QStringLiteral("reference")));
  }

  void generateBackgroundStagesDraftWithoutReplacingSaved()
  {
    QImage image(96, 54, QImage::Format_RGB32);
    image.fill(QColor(35, 120, 190));
    QByteArray pngBytes;
    QBuffer pngBuffer(&pngBytes);
    QVERIFY(pngBuffer.open(QIODevice::WriteOnly));
    QVERIFY(image.save(&pngBuffer, "PNG"));
    pngBuffer.close();

    QTcpServer imageServer;
    QVERIFY(imageServer.listen(QHostAddress::LocalHost, 0));
    QByteArray capturedHeaders;
    QByteArray capturedBody;
    QObject::connect(&imageServer, &QTcpServer::newConnection, &imageServer,
                     [&imageServer, &capturedHeaders, &capturedBody, &pngBytes] {
      while (QTcpSocket *socket = imageServer.nextPendingConnection()) {
        auto buffer = std::make_shared<QByteArray>();
        auto done = std::make_shared<bool>(false);
        QObject::connect(socket, &QTcpSocket::readyRead, socket,
                         [socket, buffer, done, &capturedHeaders, &capturedBody, &pngBytes] {
          if (*done) return;
          buffer->append(socket->readAll());
          const int headerEnd = int(buffer->indexOf("\r\n\r\n"));
          if (headerEnd < 0) return;
          const QByteArray headers = buffer->left(headerEnd);
          int contentLength = 0;
          for (const QByteArray &line : headers.split('\n')) {
            if (line.toLower().startsWith("content-length:"))
              contentLength = line.mid(15).trimmed().toInt();
          }
          if (buffer->size() < headerEnd + 4 + contentLength) return;
          *done = true;
          capturedHeaders = headers;
          capturedBody = buffer->mid(headerEnd + 4, contentLength);
          const QJsonObject body{
              {QStringLiteral("data"),
               QJsonArray{QJsonObject{{QStringLiteral("b64_json"),
                                       QString::fromLatin1(pngBytes.toBase64())}}}}};
          const QByteArray json = QJsonDocument(body).toJson(QJsonDocument::Compact);
          const QByteArray reply = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                   "Content-Length: "
              + QByteArray::number(json.size()) + "\r\nConnection: close\r\n\r\n" + json;
          socket->write(reply);
          socket->disconnectFromHost();
        });
      }
    });

    context.backgroundImageBaseUrl =
        QStringLiteral("http://127.0.0.1:%1/v1").arg(imageServer.serverPort());
    context.backgroundImageModel = QStringLiteral("gpt-image-1");
    context.backgroundImageApiKey = QStringLiteral("sk-test");
    ToolResult result = call(QStringLiteral("generate_background"),
                             {{QStringLiteral("prompt"), QStringLiteral("a blue lake")}});
    QVERIFY2(result.ok, qPrintable(result.output));
    const QJsonObject draft = result.data.value(QStringLiteral("backgroundDraft")).toObject();
    const QString stagedName = draft.value(QStringLiteral("stagedName")).toString();
    QVERIFY(BackgroundStore::validStagedName(stagedName));
    QVERIFY(QFileInfo(BackgroundStore::instance().resolve(stagedName)).isFile());
    QCOMPARE(draft.value(QStringLiteral("prompt")).toString(), QStringLiteral("a blue lake"));
    QVERIFY(!draft.value(QStringLiteral("usedReference")).toBool());
    // The saved background is untouched: only a staged draft exists.
    QVERIFY(BackgroundStore::instance().persistedManagedName().isEmpty());

    QVERIFY(capturedHeaders.toLower().contains("authorization: bearer sk-test"));
    const QJsonObject body = QJsonDocument::fromJson(capturedBody).object();
    QCOMPARE(body.value(QStringLiteral("model")).toString(), QStringLiteral("gpt-image-1"));
    QCOMPARE(body.value(QStringLiteral("prompt")).toString(), QStringLiteral("a blue lake"));
    QVERIFY(!body.contains(QStringLiteral("response_format")));

    BackgroundStore::instance().discardStaged(stagedName);
    QVERIFY(BackgroundStore::instance().resolve(stagedName).isEmpty());
    QDir(paths::backgroundsDir()).removeRecursively();
  }

  void generateBackgroundUsesReferenceOnlyWhenRequested()
  {
    QTemporaryDir sourceDir;
    QVERIFY(sourceDir.isValid());
    QImage image(64, 36, QImage::Format_RGB32);
    image.fill(QColor(70, 90, 130));
    const QString referencePath = sourceDir.filePath(QStringLiteral("current.png"));
    QVERIFY(image.save(referencePath, "PNG"));

    const QByteArray pngBytes = [&] {
      QByteArray bytes;
      QBuffer buffer(&bytes);
      buffer.open(QIODevice::WriteOnly);
      image.save(&buffer, "PNG");
      return bytes;
    }();

    QTcpServer imageServer;
    QVERIFY(imageServer.listen(QHostAddress::LocalHost, 0));
    QByteArray capturedHeaders;
    QByteArray capturedBody;
    QObject::connect(&imageServer, &QTcpServer::newConnection, &imageServer,
                     [&imageServer, &capturedHeaders, &capturedBody, &pngBytes] {
      while (QTcpSocket *socket = imageServer.nextPendingConnection()) {
        auto buffer = std::make_shared<QByteArray>();
        auto done = std::make_shared<bool>(false);
        QObject::connect(socket, &QTcpSocket::readyRead, socket,
                         [socket, buffer, done, &capturedHeaders, &capturedBody, &pngBytes] {
          if (*done) return;
          buffer->append(socket->readAll());
          const int headerEnd = int(buffer->indexOf("\r\n\r\n"));
          if (headerEnd < 0) return;
          const QByteArray headers = buffer->left(headerEnd);
          int contentLength = 0;
          for (const QByteArray &line : headers.split('\n')) {
            if (line.toLower().startsWith("content-length:"))
              contentLength = line.mid(15).trimmed().toInt();
          }
          if (buffer->size() < headerEnd + 4 + contentLength) return;
          *done = true;
          capturedHeaders = headers;
          capturedBody = buffer->mid(headerEnd + 4, contentLength);
          const QJsonObject body{
              {QStringLiteral("data"),
               QJsonArray{QJsonObject{{QStringLiteral("b64_json"),
                                       QString::fromLatin1(pngBytes.toBase64())}}}}};
          const QByteArray json = QJsonDocument(body).toJson(QJsonDocument::Compact);
          const QByteArray reply = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                   "Content-Length: "
              + QByteArray::number(json.size()) + "\r\nConnection: close\r\n\r\n" + json;
          socket->write(reply);
          socket->disconnectFromHost();
        });
      }
    });

    context.backgroundImageBaseUrl =
        QStringLiteral("http://127.0.0.1:%1/v1").arg(imageServer.serverPort());
    context.backgroundImageModel = QStringLiteral("gpt-image-1");
    context.activeBackgroundPath = referencePath;
    ToolResult result = call(QStringLiteral("generate_background"),
                             {{QStringLiteral("prompt"), QStringLiteral("make it dusk")},
                              {QStringLiteral("use_reference"), true}});
    QVERIFY2(result.ok, qPrintable(result.output));
    const QJsonObject draft = result.data.value(QStringLiteral("backgroundDraft")).toObject();
    QVERIFY(draft.value(QStringLiteral("usedReference")).toBool());
    const QString stagedName = draft.value(QStringLiteral("stagedName")).toString();
    QVERIFY(BackgroundStore::validStagedName(stagedName));
    QVERIFY(capturedHeaders.toLower().contains("multipart/form-data"));
    QVERIFY(capturedHeaders.toLower().contains("/v1/images/edits"));
    QVERIFY(capturedBody.contains("name=\"image\"; filename=\"current.png\""));
    QVERIFY(capturedBody.contains("make it dusk"));

    BackgroundStore::instance().discardStaged(stagedName);
    QDir(paths::backgroundsDir()).removeRecursively();
  }
};

QTEST_MAIN(TestTools)
#include "test_tools.moc"
