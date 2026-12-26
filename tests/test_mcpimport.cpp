#include "agent/mcpimport.h"

#include <QtTest>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

using namespace lazycoder;

namespace {

void appendU16(QByteArray &out, quint16 value)
{
  out.append(char(value & 0xff));
  out.append(char((value >> 8) & 0xff));
}

void appendU32(QByteArray &out, quint32 value)
{
  out.append(char(value & 0xff));
  out.append(char((value >> 8) & 0xff));
  out.append(char((value >> 16) & 0xff));
  out.append(char((value >> 24) & 0xff));
}

QByteArray makeZip(const QVector<QPair<QString, QByteArray>> &entries)
{
  QByteArray out;
  QVector<quint32> offsets;
  for (const auto &entry : entries) {
    offsets.append(quint32(out.size()));
    const QByteArray name = entry.first.toUtf8();
    appendU32(out, 0x04034b50);
    appendU16(out, 20);       // version needed
    appendU16(out, 0);        // flags
    appendU16(out, 0);        // stored
    appendU16(out, 0);        // time
    appendU16(out, 0);        // date
    appendU32(out, 0);        // crc (not checked by the bounded reader)
    appendU32(out, quint32(entry.second.size()));
    appendU32(out, quint32(entry.second.size()));
    appendU16(out, quint16(name.size()));
    appendU16(out, 0);
    out.append(name);
    out.append(entry.second);
  }
  const quint32 cdOffset = quint32(out.size());
  for (int i = 0; i < entries.size(); ++i) {
    const QByteArray name = entries.at(i).first.toUtf8();
    appendU32(out, 0x02014b50);
    appendU16(out, 20);       // version made by
    appendU16(out, 20);       // version needed
    appendU16(out, 0);        // flags
    appendU16(out, 0);        // stored
    appendU16(out, 0);        // time
    appendU16(out, 0);        // date
    appendU32(out, 0);        // crc
    appendU32(out, quint32(entries.at(i).second.size()));
    appendU32(out, quint32(entries.at(i).second.size()));
    appendU16(out, quint16(name.size()));
    appendU16(out, 0);        // extra
    appendU16(out, 0);        // comment
    appendU16(out, 0);        // disk
    appendU16(out, 0);        // internal attrs
    appendU32(out, 0);        // external attrs
    appendU32(out, offsets.at(i));
    out.append(name);
  }
  const quint32 cdSize = quint32(out.size()) - cdOffset;
  appendU32(out, 0x06054b50);
  appendU16(out, 0);
  appendU16(out, 0);
  appendU16(out, quint16(entries.size()));
  appendU16(out, quint16(entries.size()));
  appendU32(out, cdSize);
  appendU32(out, cdOffset);
  appendU16(out, 0);
  return out;
}

QString writeFile(const QString &path, const QByteArray &data)
{
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  if (file.open(QIODevice::WriteOnly)) file.write(data);
  file.close();
  return path;
}

QJsonObject manifestNode()
{
  const QJsonObject env{{QStringLiteral("BUNDLE_DIR"), QStringLiteral("${__dirname}")},
                        {QStringLiteral("KEY"), QStringLiteral("${user_config.api_key}")},
                        {QStringLiteral("BASE"), QStringLiteral("1")}};
  const QJsonObject linuxConfig{
      {QStringLiteral("args"),
       QJsonArray{QStringLiteral("${__dirname}/server/index.js"),
                  QStringLiteral("linux-arg")}},
      {QStringLiteral("env"), QJsonObject{{QStringLiteral("PLATFORM"), QStringLiteral("linux")}}}};
  const QJsonObject winConfig{
      {QStringLiteral("args"),
       QJsonArray{QStringLiteral("${__dirname}/server/index.js"),
                  QStringLiteral("win-arg")}}};
  const QJsonObject mcpConfig{
      {QStringLiteral("command"), QStringLiteral("node")},
      {QStringLiteral("args"),
       QJsonArray{QStringLiteral("${__dirname}/server/index.js"),
                  QStringLiteral("${user_config.paths}"), QStringLiteral("${HOME}")}},
      {QStringLiteral("env"), env},
      {QStringLiteral("platform_overrides"),
       QJsonObject{{QStringLiteral("linux"), linuxConfig},
                   {QStringLiteral("win32"), winConfig}}}};
  const QJsonObject server{
      {QStringLiteral("type"), QStringLiteral("node")},
      {QStringLiteral("entry_point"), QStringLiteral("server/index.js")},
      {QStringLiteral("mcp_config"), mcpConfig}};
  const QJsonObject userConfig{
      {QStringLiteral("api_key"),
       QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                   {QStringLiteral("default"), QStringLiteral("secret-default")},
                   {QStringLiteral("sensitive"), true}}},
      {QStringLiteral("paths"),
       QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
                   {QStringLiteral("default"),
                    QJsonArray{QStringLiteral("p1"), QStringLiteral("p2")}}}}};
  return QJsonObject{{QStringLiteral("manifest_version"), QStringLiteral("0.3")},
                     {QStringLiteral("name"), QStringLiteral("demo-bundle")},
                     {QStringLiteral("version"), QStringLiteral("1.0.0")},
                     {QStringLiteral("server"), server},
                     {QStringLiteral("user_config"), userConfig}};
}

} // namespace

class TestMcpImport : public QObject {
  Q_OBJECT
private slots:
  void claudeDesktopConfig()
  {
    const QByteArray wrapped = QByteArrayLiteral(
        "{\"mcpServers\": {"
        "\"filesystem\": {\"command\": \"npx\", \"args\": [\"-y\", \"server-fs\", \"/tmp\"],"
        "\"env\": {\"DEBUG\": \"1\"}},"
        "\"remote\": {\"url\": \"https://example.test/mcp\","
        "\"headers\": {\"Authorization\": \"Bearer t\"}},"
        "\"bad-number\": 5,"
        "\"bad-empty\": {},"
        "\"bad-url\": {\"url\": \"ftp://example.test/mcp\"},"
        "\"bad-args\": {\"command\": \"node\", \"args\": \"x\"},"
        "\"bad-env\": {\"command\": \"node\", \"env\": {\"K\": 1}}"
        "}}");
    McpImportResult result = parseClaudeDesktopConfig(wrapped);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.servers.size(), 2);
    QCOMPARE(result.warnings.size(), 5);
    const QJsonObject fs = result.servers.value(QStringLiteral("filesystem")).toObject();
    QCOMPARE(fs.value(QStringLiteral("command")).toString(), QStringLiteral("npx"));
    QCOMPARE(fs.value(QStringLiteral("args")).toArray().size(), 3);
    QCOMPARE(fs.value(QStringLiteral("env")).toObject().value(QStringLiteral("DEBUG")).toString(),
             QStringLiteral("1"));
    const QJsonObject remote = result.servers.value(QStringLiteral("remote")).toObject();
    QCOMPARE(remote.value(QStringLiteral("url")).toString(),
             QStringLiteral("https://example.test/mcp"));
    QCOMPARE(remote.value(QStringLiteral("headers")).toObject()
                 .value(QStringLiteral("Authorization")).toString(),
             QStringLiteral("Bearer t"));

    // A raw name -> server map is accepted too.
    const QByteArray raw = QByteArrayLiteral(
        "{\"alpha\": {\"command\": \"node\", \"transport\": \"stdio\"}}");
    result = parseClaudeDesktopConfig(raw);
    QVERIFY(result.ok);
    QCOMPARE(result.servers.size(), 1);
    QVERIFY(result.servers.contains(QStringLiteral("alpha")));

    QVERIFY(!parseClaudeDesktopConfig(QByteArrayLiteral("{bad")).ok);
    QVERIFY(!parseClaudeDesktopConfig(QByteArrayLiteral("[]")).ok);
    QVERIFY(!parseClaudeDesktopConfig(QByteArrayLiteral("{\"mcpServers\": []}")).ok);
    QVERIFY(!parseClaudeDesktopConfig(QByteArrayLiteral("{}")).ok);
    result = parseClaudeDesktopConfig(QByteArrayLiteral(
        "{\"mcpServers\": {\"only\": {\"url\": \"ftp://x\"}}}"));
    QVERIFY(!result.ok);
    QVERIFY(result.error.contains(QStringLiteral("only")));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = writeFile(dir.filePath(QStringLiteral("claude_desktop_config.json")),
                                   wrapped);
    McpImportResult fromFile = parseClaudeDesktopConfigFile(path);
    QVERIFY(fromFile.ok);
    QCOMPARE(fromFile.servers.size(), 2);
    QVERIFY(!parseClaudeDesktopConfigFile(dir.filePath(QStringLiteral("missing.json"))).ok);

    // Merge never replaces existing server names.
    QJsonObject existing{{QStringLiteral("filesystem"),
                          QJsonObject{{QStringLiteral("command"),
                                       QStringLiteral("original")}}}};
    QStringList skipped;
    const QJsonObject merged =
        mergeImportedServers(existing, fromFile.servers, &skipped);
    QCOMPARE(merged.value(QStringLiteral("filesystem")).toObject()
                 .value(QStringLiteral("command")).toString(),
             QStringLiteral("original"));
    QVERIFY(merged.contains(QStringLiteral("remote")));
    Q_UNUSED(skipped);
  }

  void mcpbBundleVariablesAndPlatformOverrides()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = dir.filePath(QStringLiteral("bundles"));
    const QByteArray manifest =
        QJsonDocument(manifestNode()).toJson(QJsonDocument::Compact);
    const QString bundlePath = writeFile(
        dir.filePath(QStringLiteral("demo.mcpb")),
        makeZip({{QStringLiteral("manifest.json"), manifest},
                 {QStringLiteral("server/index.js"), QByteArrayLiteral("console.log('hi');")}}));

    McpImportResult result = importMcpbBundle(bundlePath, root);
    QVERIFY2(result.ok, qPrintable(result.error));
    QVERIFY(result.warnings.isEmpty());
    QCOMPARE(result.installDir,
             QDir(root).filePath(QStringLiteral("demo-bundle")));
    QVERIFY(QFileInfo::exists(QDir(result.installDir).filePath(QStringLiteral("server/index.js"))));
    const QJsonObject entry =
        result.servers.value(QStringLiteral("demo-bundle")).toObject();
    QCOMPARE(entry.value(QStringLiteral("command")).toString(), QStringLiteral("node"));
    QCOMPARE(entry.value(QStringLiteral("cwd")).toString(),
             QDir::toNativeSeparators(result.installDir));
    const QJsonArray args = entry.value(QStringLiteral("args")).toArray();
    const QString entryPath = QDir::toNativeSeparators(
        QDir(result.installDir).filePath(QStringLiteral("server/index.js")));
    QVERIFY(args.size() >= 2);
    QCOMPARE(args.at(0).toString(), entryPath);
    const QJsonObject env = entry.value(QStringLiteral("env")).toObject();
    QCOMPARE(env.value(QStringLiteral("BUNDLE_DIR")).toString(),
             QDir::toNativeSeparators(result.installDir));
    QCOMPARE(env.value(QStringLiteral("KEY")).toString(),
             QStringLiteral("secret-default"));
    QCOMPARE(env.value(QStringLiteral("BASE")).toString(), QStringLiteral("1"));
#if defined(Q_OS_LINUX)
    QCOMPARE(env.value(QStringLiteral("PLATFORM")).toString(), QStringLiteral("linux"));
    QCOMPARE(args.size(), 2);
    QCOMPARE(args.at(1).toString(), QStringLiteral("linux-arg"));
#else
    QVERIFY(args.contains(QStringLiteral("p1")));
    QVERIFY(args.contains(QStringLiteral("p2")));
#endif
  }

  void mcpbRejectsUnsafeAndIncompleteBundles()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = dir.filePath(QStringLiteral("bundles"));

    // Missing manifest.
    McpImportResult result = importMcpbBundle(
        writeFile(dir.filePath(QStringLiteral("nomanifest.mcpb")),
                  makeZip({{QStringLiteral("readme.txt"), QByteArrayLiteral("x")}})),
        root);
    QVERIFY(!result.ok);
    QVERIFY(result.error.contains(QStringLiteral("manifest.json")));

    // Not a ZIP.
    result = importMcpbBundle(
        writeFile(dir.filePath(QStringLiteral("plain.mcpb")), QByteArrayLiteral("not a zip")),
        root);
    QVERIFY(!result.ok);
    QVERIFY(!result.error.isEmpty());

    // uv without mcp_config.
    const QByteArray uvManifest = QJsonDocument(QJsonObject{
        {QStringLiteral("name"), QStringLiteral("uv-bundle")},
        {QStringLiteral("server"), QJsonObject{{QStringLiteral("type"), QStringLiteral("uv")},
                                               {QStringLiteral("entry_point"),
                                                QStringLiteral("main.py")}}}})
                                     .toJson(QJsonDocument::Compact);
    result = importMcpbBundle(
        writeFile(dir.filePath(QStringLiteral("uv.mcpb")),
                  makeZip({{QStringLiteral("manifest.json"), uvManifest},
                           {QStringLiteral("main.py"), QByteArrayLiteral("pass")}})),
        root);
    QVERIFY(!result.ok);
    QVERIFY(result.error.contains(QStringLiteral("uv")));
    QVERIFY(!QFileInfo::exists(QDir(root).filePath(QStringLiteral("uv-bundle"))));

    // Missing required user_config value aborts before extraction.
    const QByteArray needsInput = QJsonDocument(QJsonObject{
        {QStringLiteral("name"), QStringLiteral("needs-input")},
        {QStringLiteral("server"),
         QJsonObject{{QStringLiteral("type"), QStringLiteral("node")},
                     {QStringLiteral("mcp_config"),
                      QJsonObject{{QStringLiteral("command"), QStringLiteral("node")},
                                  {QStringLiteral("args"),
                                   QJsonArray{QStringLiteral("${user_config.missing}")}}}}}}})
                                     .toJson(QJsonDocument::Compact);
    result = importMcpbBundle(
        writeFile(dir.filePath(QStringLiteral("needs.mcpb")),
                  makeZip({{QStringLiteral("manifest.json"), needsInput}})),
        root);
    QVERIFY(!result.ok);
    QVERIFY(result.error.contains(QStringLiteral("missing")));
    QVERIFY(!QFileInfo::exists(QDir(root).filePath(QStringLiteral("needs-input"))));

    // Path traversal and absolute paths are rejected and leave nothing behind.
    for (const QString &evilPath : {QStringLiteral("../escape.txt"),
                                    QStringLiteral("/abs.txt"),
                                    QStringLiteral("a/../../escape.txt")}) {
      const QByteArray manifest = QJsonDocument(QJsonObject{
          {QStringLiteral("name"), QStringLiteral("evil")},
          {QStringLiteral("server"),
           QJsonObject{{QStringLiteral("type"), QStringLiteral("node")},
                       {QStringLiteral("mcp_config"),
                        QJsonObject{{QStringLiteral("command"), QStringLiteral("node")}}}}}})
                                       .toJson(QJsonDocument::Compact);
      result = importMcpbBundle(
          writeFile(dir.filePath(QStringLiteral("evil.mcpb")),
                    makeZip({{QStringLiteral("manifest.json"), manifest},
                             {evilPath, QByteArrayLiteral("boom")}})),
          root);
      QVERIFY(!result.ok);
      QVERIFY2(result.error.contains(QStringLiteral("unsafe")),
               qPrintable(result.error));
      QVERIFY(!QFileInfo::exists(QDir(root).filePath(QStringLiteral("escape.txt"))));
      QVERIFY(!QFileInfo::exists(QDir(root).filePath(QStringLiteral("evil"))));
    }
  }

  void mcpbSynthesizesCommandsForNodeAndBinary()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = dir.filePath(QStringLiteral("bundles"));

    // Node server with entry_point and no mcp_config.
    const QByteArray nodeManifest = QJsonDocument(QJsonObject{
        {QStringLiteral("name"), QStringLiteral("node-entry")},
        {QStringLiteral("server"),
         QJsonObject{{QStringLiteral("type"), QStringLiteral("node")},
                     {QStringLiteral("entry_point"), QStringLiteral("server/index.js")}}}})
                                         .toJson(QJsonDocument::Compact);
    McpImportResult nodeResult = importMcpbBundle(
        writeFile(dir.filePath(QStringLiteral("node.mcpb")),
                  makeZip({{QStringLiteral("manifest.json"), nodeManifest},
                           {QStringLiteral("server/index.js"), QByteArrayLiteral("run")}})),
        root);
    QVERIFY2(nodeResult.ok, qPrintable(nodeResult.error));
    const QJsonObject nodeEntry =
        nodeResult.servers.value(QStringLiteral("node-entry")).toObject();
    QCOMPARE(nodeEntry.value(QStringLiteral("command")).toString(), QStringLiteral("node"));
    const QJsonArray nodeArgs = nodeEntry.value(QStringLiteral("args")).toArray();
    QCOMPARE(nodeArgs.size(), 1);
    QCOMPARE(nodeArgs.at(0).toString(),
             QDir::toNativeSeparators(QDir(nodeResult.installDir)
                                          .filePath(QStringLiteral("server/index.js"))));

    // Binary server: entry point rewritten to the extracted file and marked
    // executable on Unix.
    const QByteArray binaryManifest = QJsonDocument(QJsonObject{
        {QStringLiteral("name"), QStringLiteral("bin-bundle")},
        {QStringLiteral("server"),
         QJsonObject{{QStringLiteral("type"), QStringLiteral("binary")},
                     {QStringLiteral("entry_point"), QStringLiteral("bin/tool")}}}})
                                           .toJson(QJsonDocument::Compact);
    McpImportResult binResult = importMcpbBundle(
        writeFile(dir.filePath(QStringLiteral("bin.mcpb")),
                  makeZip({{QStringLiteral("manifest.json"), binaryManifest},
                           {QStringLiteral("bin/tool"), QByteArrayLiteral("#!/bin/sh\n")}})),
        root);
    QVERIFY2(binResult.ok, qPrintable(binResult.error));
    const QString expected = QDir(binResult.installDir).filePath(QStringLiteral("bin/tool"));
    const QJsonObject binEntry =
        binResult.servers.value(QStringLiteral("bin-bundle")).toObject();
    QCOMPARE(QFileInfo(binEntry.value(QStringLiteral("command")).toString()).absoluteFilePath(),
             QFileInfo(expected).absoluteFilePath());
#ifndef Q_OS_WIN
    QVERIFY(QFileInfo(expected).isExecutable());
#endif
    QCOMPARE(binEntry.value(QStringLiteral("cwd")).toString(),
             QDir::toNativeSeparators(binResult.installDir));

    // Imported servers merge without overwriting an existing name.
    QJsonObject existing;
    existing.insert(QStringLiteral("node-entry"),
                    QJsonObject{{QStringLiteral("command"), QStringLiteral("keep")}});
    QStringList skipped;
    const QJsonObject merged =
        mergeImportedServers(existing, nodeResult.servers, &skipped);
    QCOMPARE(merged.value(QStringLiteral("node-entry")).toObject()
                 .value(QStringLiteral("command")).toString(),
             QStringLiteral("keep"));
    QCOMPARE(skipped.size(), 1);
    QVERIFY(skipped.first().contains(QStringLiteral("node-entry")));
  }
};

QTEST_MAIN(TestMcpImport)
#include "test_mcpimport.moc"
