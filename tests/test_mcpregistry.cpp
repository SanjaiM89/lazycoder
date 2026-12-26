#include "agent/mcpregistry.h"

#include <QtTest>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

extern "C" {
#include "agent/third_party/tweetnacl.h"
}

using namespace lazycoder;

namespace {

QByteArray signEd25519(const QByteArray &message, const unsigned char *secretKey)
{
  QByteArray signedMessage(64 + message.size(), '\0');
  unsigned long long signedLen = 0;
  crypto_sign(reinterpret_cast<unsigned char *>(signedMessage.data()), &signedLen,
              reinterpret_cast<const unsigned char *>(message.constData()),
              static_cast<unsigned long long>(message.size()), secretKey);
  return signedMessage.left(64);
}

QByteArray makeSignedManifest(const QJsonObject &files, const QString &keyId,
                              const unsigned char *secretKey)
{
  QJsonObject manifest{
      {QStringLiteral("schemaVersion"), 1},
      {QStringLiteral("generatedAt"), QStringLiteral("2026-12-26T00:00:00Z")},
      {QStringLiteral("keyId"), keyId},
      {QStringLiteral("files"), files},
  };
  const QByteArray payload = McpRegistryVerifier::canonicalPayload(manifest);
  manifest.insert(QStringLiteral("signature"),
                  QString::fromLatin1(signEd25519(payload, secretKey).toBase64()));
  return QJsonDocument(manifest).toJson(QJsonDocument::Indented);
}

// Minimal loopback static file server for public/v1/** with ETag/304 support
// and optional per-path tampering for verification tests.
class LocalRegistryServer : public QObject {
  Q_OBJECT
public:
  explicit LocalRegistryServer(const QString &publicDir, QObject *parent = nullptr)
      : QObject(parent), publicDir_(publicDir)
  {
    connect(&server_, &QTcpServer::newConnection, this, &LocalRegistryServer::accept);
    server_.listen(QHostAddress::LocalHost, 0);
  }
  quint16 port() const { return server_.serverPort(); }
  bool listening() const { return server_.isListening(); }
  void stop() { server_.close(); }
  QStringList requests() const { return requests_; }
  QHash<QString, QByteArray> tampered;

private:
  void accept()
  {
    while (QTcpSocket *socket = server_.nextPendingConnection()) {
      auto handleReady = [this, socket] {
        if (!buffers_.contains(socket)) return;
        buffers_[socket] += socket->readAll();
        if (!buffers_.value(socket).contains("\r\n\r\n")) return;
        const QByteArray request = buffers_.take(socket);
        buffers_.remove(socket);
        const QList<QByteArray> lines = request.split('\n');
        const QList<QByteArray> firstLine = lines.value(0).trimmed().split(' ');
        const QString path = firstLine.size() >= 2 ? QString::fromLatin1(firstLine.at(1)) : QString();
        QHash<QByteArray, QByteArray> headers;
        for (int i = 1; i < lines.size(); ++i) {
          const QByteArray line = lines.at(i).trimmed();
          const int colon = line.indexOf(':');
          if (colon > 0)
            headers.insert(line.left(colon).trimmed().toLower(), line.mid(colon + 1).trimmed());
        }
        requests_ << path;
        const QString relative = path.startsWith(QLatin1Char('/')) ? path.mid(1) : path;
        QByteArray body;
        if (tampered.contains(relative)) {
          body = tampered.value(relative);
        } else {
          QFile file(publicDir_ + QLatin1Char('/') + relative);
          if (file.open(QIODevice::ReadOnly)) body = file.readAll();
        }
        if (body.isEmpty()) {
          const QByteArray response =
              "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
          socket->write(response);
          socket->flush();
          socket->disconnectFromHost();
          socket->deleteLater();
          return;
        }
        const QByteArray etag = '"' + QCryptographicHash::hash(body, QCryptographicHash::Sha256)
                                            .toHex()
                                            .left(16) + '"';
        if (headers.value("if-none-match") == etag) {
          const QByteArray response = "HTTP/1.1 304 Not Modified\r\nETag: " + etag
              + "\r\nConnection: close\r\n\r\n";
          socket->write(response);
        } else {
          const QByteArray response = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nETag: "
              + etag + "\r\nContent-Length: " + QByteArray::number(body.size())
              + "\r\nConnection: close\r\n\r\n" + body;
          socket->write(response);
        }
        socket->flush();
        socket->disconnectFromHost();
        socket->deleteLater();
      };
      buffers_.insert(socket, QByteArray());
      connect(socket, &QTcpSocket::readyRead, this, handleReady);
      if (socket->bytesAvailable() > 0) handleReady();
    }
  }

  QTcpServer server_;
  QString publicDir_;
  QStringList requests_;
  QHash<QTcpSocket *, QByteArray> buffers_;
};

} // namespace

class TestMcpRegistry : public QObject {
  Q_OBJECT
private slots:
  void initTestCase()
  {
    QVERIFY2(McpRegistryVerifier::compiledPublicKey().size() == 32,
             "compiled registry public key must be 32 bytes");
    QCOMPARE(McpRegistryVerifier::expectedKeyId(),
             QStringLiteral("lazycoder-registry-2026-01"));
  }

  void verifiesSignedManifestAndRejectsTampering()
  {
    unsigned char publicKey[crypto_sign_PUBLICKEYBYTES];
    unsigned char secretKey[crypto_sign_SECRETKEYBYTES];
    crypto_sign_keypair(publicKey, secretKey);
    const QByteArray publicKeyBytes(reinterpret_cast<const char *>(publicKey),
                                    crypto_sign_PUBLICKEYBYTES);

    const QByteArray catalog = QByteArrayLiteral("{\"schemaVersion\":1,\"entries\":[]}\n");
    const QJsonObject files{
        {QStringLiteral("v1/catalog.json"), McpRegistryVerifier::sha256Hex(catalog)}};
    const QByteArray manifestBytes =
        makeSignedManifest(files, QStringLiteral("test-key-1"), secretKey);
    QJsonObject manifest;
    QString error;
    QVERIFY2(McpRegistryVerifier::verifyManifest(manifestBytes, publicKeyBytes,
                                                 QStringLiteral("test-key-1"), &error, &manifest),
             qPrintable(error));
    QVERIFY(error.isEmpty());

    // Wrong public key.
    QByteArray otherPublic = publicKeyBytes;
    otherPublic[0] = static_cast<char>(otherPublic.at(0) ^ 0x7f);
    QVERIFY(!McpRegistryVerifier::verifyManifest(manifestBytes, otherPublic,
                                                 QStringLiteral("test-key-1")));
    // Unexpected key id.
    QVERIFY(!McpRegistryVerifier::verifyManifest(manifestBytes, publicKeyBytes,
                                                 QStringLiteral("other-key-1")));
    // Tampered signature.
    QByteArray badSignature = manifestBytes;
    const int sigPos = badSignature.indexOf("\"signature\"");
    QVERIFY(sigPos >= 0);
    const int quote = badSignature.indexOf('"', sigPos + 11);
    QVERIFY(quote >= 0);
    const int valueStart = badSignature.indexOf('"', quote + 1);
    QVERIFY(valueStart >= 0);
    badSignature[valueStart + 1] = badSignature.at(valueStart + 1) == 'A' ? 'B' : 'A';
    QVERIFY(!McpRegistryVerifier::verifyManifest(badSignature, publicKeyBytes,
                                                 QStringLiteral("test-key-1")));
    // Tampered file hash.
    QJsonObject changedFiles = files;
    changedFiles.insert(QStringLiteral("v1/catalog.json"), QString(64, QLatin1Char('0')));
    const QByteArray changedManifest =
        makeSignedManifest(changedFiles, QStringLiteral("test-key-1"), secretKey);
    QVERIFY(McpRegistryVerifier::verifyManifest(changedManifest, publicKeyBytes,
                                                QStringLiteral("test-key-1")));
    QVERIFY(McpRegistryVerifier::verifyFile(catalog, manifest, QStringLiteral("v1/catalog.json")));
    QVERIFY(!McpRegistryVerifier::verifyFile(catalog + " ", manifest,
                                             QStringLiteral("v1/catalog.json")));
    QVERIFY(!McpRegistryVerifier::verifyFile(catalog, manifest, QStringLiteral("v1/missing.json")));
    // Unsafe manifest path is rejected even with a valid signature.
    QJsonObject unsafeFiles = files;
    unsafeFiles.insert(QStringLiteral("../escape.json"), McpRegistryVerifier::sha256Hex(catalog));
    const QByteArray unsafeManifest =
        makeSignedManifest(unsafeFiles, QStringLiteral("test-key-1"), secretKey);
    QVERIFY(!McpRegistryVerifier::verifyManifest(unsafeManifest, publicKeyBytes,
                                                 QStringLiteral("test-key-1")));
  }

  void bundledSnapshotVerifiesAndListsCatalog()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    McpRegistryClient client;
    client.setCacheDir(dir.filePath(QStringLiteral("cache")));
    QString error;
    QVERIFY2(client.loadBundled(&error), qPrintable(error));
    QVERIFY(client.loaded());
    QVERIFY(client.offlineCache());
    QVERIFY(client.catalogLoaded());
    QVERIFY2(client.entries().size() >= 34,
             qPrintable(QStringLiteral("only %1 entries").arg(client.entries().size())));
    QCOMPARE(client.total(), client.entries().size());

    for (const QString &id : {QStringLiteral("filesystem"), QStringLiteral("zapier"),
                              QStringLiteral("notion"), QStringLiteral("higgsfield"),
                              QStringLiteral("blender"), QStringLiteral("unity"),
                              QStringLiteral("unreal"), QStringLiteral("godot"),
                              QStringLiteral("roblox-studio")}) {
      const McpRegistryEntry e = client.entry(id);
      QVERIFY2(!e.id.isEmpty(), qPrintable(QStringLiteral("missing entry ") + id));
      QVERIFY(!e.setup.isEmpty());
      QVERIFY(e.sourceDocs.startsWith(QStringLiteral("https://")));
    }

    const McpRegistryEntry zapier = client.entry(QStringLiteral("zapier"));
    QCOMPARE(zapier.url, QStringLiteral("https://mcp.zapier.com/api/v1/connect"));
    QCOMPARE(zapier.auth, QStringLiteral("oauth"));

    const McpRegistryEntry gdrive = client.entry(QStringLiteral("gdrive"));
    QCOMPARE(gdrive.availability, QStringLiteral("needs-setup"));
    QVERIFY(gdrive.url.isEmpty());
    QString buildError;
    QVERIFY(gdrive.buildServerConfig({}, &buildError).isEmpty());
    QVERIFY(!buildError.isEmpty());

    const McpRegistryEntry higgs = client.entry(QStringLiteral("higgsfield"));
    QCOMPARE(higgs.url, QStringLiteral("https://mcp.higgsfield.ai/mcp"));
    QCOMPARE(higgs.editor, QStringLiteral("higgsfield"));
    QVERIFY(!higgs.testConnection.isEmpty());
    QVERIFY(!higgs.safety.isEmpty());

    // Search and category filters run over the whole bundled catalog.
    QVERIFY(client.filter(QStringLiteral("blender"), QStringLiteral("All")).size() >= 1);
    const QVector<McpRegistryEntry> gameEditors =
        client.filter(QString(), QStringLiteral("3D & game editors"));
    QVERIFY(gameEditors.size() >= 5);
    for (const McpRegistryEntry &e : gameEditors) {
      QVERIFY(!e.editor.isEmpty());
      QVERIFY(!e.testConnection.isEmpty());
      QVERIFY(!e.safety.isEmpty());
    }
    int editorEntries = 0;
    for (const McpRegistryEntry &e : client.entries()) {
      if (!e.editor.isEmpty()) {
        ++editorEntries;
        QVERIFY(!e.testConnection.isEmpty());
        QVERIFY(!e.safety.isEmpty());
      }
    }
    QVERIFY(editorEntries >= 6);
  }

  void buildsServerConfigsAndChecksPrerequisites()
  {
    QTemporaryDir dir;
    McpRegistryClient client;
    client.setCacheDir(dir.filePath(QStringLiteral("cache")));
    QVERIFY(client.loadBundled());

    const McpRegistryEntry filesystem = client.entry(QStringLiteral("filesystem"));
    QString error;
    QVERIFY(filesystem.buildServerConfig({}, &error).isEmpty());
    QVERIFY(error.contains(QStringLiteral("absolute"), Qt::CaseInsensitive));
    QString display;
    QJsonObject config = filesystem.buildServerConfig(
        QJsonObject{{QStringLiteral("DIR"), QStringLiteral("/tmp/my projects")}}, &error, &display);
    QVERIFY2(!config.isEmpty(), qPrintable(error));
    QCOMPARE(config.value(QStringLiteral("command")).toString(), QStringLiteral("npx"));
    const QJsonArray args = config.value(QStringLiteral("args")).toArray();
    QCOMPARE(args.last().toString(), QStringLiteral("/tmp/my projects"));
    QVERIFY(display.contains(QStringLiteral("/tmp/my projects")));
    QCOMPARE(config.value(QStringLiteral("registryId")).toString(), QStringLiteral("filesystem"));

    const McpRegistryEntry brave = client.entry(QStringLiteral("brave"));
    const QString secret = QStringLiteral("BSA-secret-value");
    config = brave.buildServerConfig(
        QJsonObject{{QStringLiteral("BRAVE_API_KEY"), secret}}, &error, &display);
    QVERIFY2(!config.isEmpty(), qPrintable(error));
    QCOMPARE(config.value(QStringLiteral("env")).toObject()
                 .value(QStringLiteral("BRAVE_API_KEY")).toString(), secret);
    QVERIFY(!display.contains(secret));

    const McpRegistryEntry higgs = client.entry(QStringLiteral("higgsfield"));
    config = higgs.buildServerConfig({}, &error, &display);
    QVERIFY2(!config.isEmpty(), qPrintable(error));
    QCOMPARE(config.value(QStringLiteral("url")).toString(),
             QStringLiteral("https://mcp.higgsfield.ai/mcp"));
    QCOMPARE(config.value(QStringLiteral("authType")).toString(), QStringLiteral("oauth"));

    const McpRegistryEntry unreal = client.entry(QStringLiteral("unreal"));
    QVERIFY(unreal.supportsCurrentPlatform());
    config = unreal.buildServerConfig({}, &error);
    QCOMPARE(config.value(QStringLiteral("url")).toString(),
             QStringLiteral("http://127.0.0.1:8000/mcp"));

    const McpRegistryEntry blender = client.entry(QStringLiteral("blender"));
    config = blender.buildServerConfig(
        QJsonObject{{QStringLiteral("BLENDER_MCP_DIR"), QStringLiteral("/opt/blender_mcp")}},
        &error);
    QVERIFY2(!config.isEmpty(), qPrintable(error));
    QCOMPARE(config.value(QStringLiteral("command")).toString(), QStringLiteral("uv"));
    QVERIFY(config.value(QStringLiteral("args")).toArray().toVariantList().contains(
        QStringLiteral("/opt/blender_mcp")));

    const McpRegistryEntry roblox = client.entry(QStringLiteral("roblox-studio"));
#if defined(Q_OS_LINUX)
    QVERIFY(!roblox.supportsCurrentPlatform());
    QVERIFY(!roblox.buildServerConfig({}, &error).isEmpty() == false);
    QVERIFY(error.contains(QStringLiteral("not supported"), Qt::CaseInsensitive));
#else
    QVERIFY(roblox.supportsCurrentPlatform());
#endif

    // Editor-open detection uses the injected hook and blocks Add when absent.
    McpRegistryEntry synthetic;
    synthetic.name = QStringLiteral("Synthetic Editor");
    synthetic.editor = QStringLiteral("blender");
    synthetic.type = QStringLiteral("stdio");
    synthetic.command = QStringLiteral("npx");
    synthetic.availability = QStringLiteral("ready");
    synthetic.prerequisites = QStringList{QStringLiteral("editor-open")};
    synthetic.platforms = QStringList{QStringLiteral("linux"), QStringLiteral("macos"),
                                      QStringLiteral("windows")};
    McpPrereqReport report = checkMcpPrerequisites(
        synthetic, [](const QString &) { return false; });
    QVERIFY(!report.ok());
    QCOMPARE(report.missing, QStringList{QStringLiteral("editor-open")});
    QVERIFY(!report.guidance.isEmpty());
    report = checkMcpPrerequisites(synthetic, [](const QString &) { return true; });
    QVERIFY(report.ok());
    QVERIFY(mcpPrereqGuidance(QStringLiteral("node")).contains(QStringLiteral("Node")));
  }

  void fetchesRegistryWithEtagCacheAndRejectsTampering()
  {
    const QString catalogProbe =
        QFINDTESTDATA(QStringLiteral("../registry/public/v1/catalog.json"));
    QVERIFY2(!catalogProbe.isEmpty(), "registry/public/v1/catalog.json not found");
    const QString publicDir =
        QFileInfo(catalogProbe).absolutePath() + QStringLiteral("/..");

    LocalRegistryServer server(publicDir);
    QVERIFY(server.listening());
    QTemporaryDir cacheDir;
    QVERIFY(cacheDir.isValid());

    McpRegistryClient client;
    client.setBaseUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.port()));
    client.setCacheDir(cacheDir.path());
    client.setNetworkTimeoutMs(3000);
    QSignalSpy loadedSpy(&client, static_cast<void (McpRegistryClient::*)(bool)>(&McpRegistryClient::loaded));
    QSignalSpy failedSpy(&client, &McpRegistryClient::failed);
    QSignalSpy pageSpy(&client, &McpRegistryClient::pageFetched);
    QSignalSpy catalogSpy(&client, &McpRegistryClient::catalogFetched);

    client.refresh();
    QTRY_VERIFY_WITH_TIMEOUT(loadedSpy.count() >= 1, 8000);
    QCOMPARE(loadedSpy.last().at(0).toBool(), true);
    QCOMPARE(failedSpy.count(), 0);
    QVERIFY(!client.offlineCache());
    QCOMPARE(client.total(), 34);
    QCOMPARE(client.pages(), 2);
    QCOMPARE(client.currentPage(), 1);
    QCOMPARE(client.entries().size(), 30);
    QVERIFY(client.entry(QStringLiteral("filesystem")).id == QStringLiteral("filesystem"));
    QVERIFY(server.requests().contains(QStringLiteral("/v1/manifest.json")));
    QVERIFY(server.requests().contains(QStringLiteral("/v1/index/1.json")));
    QVERIFY(QFileInfo::exists(cacheDir.filePath(QStringLiteral("v1/manifest.json"))));
    QVERIFY(QFileInfo::exists(cacheDir.filePath(QStringLiteral("v1/manifest.json.etag"))));
    QVERIFY(QFileInfo::exists(cacheDir.filePath(QStringLiteral("v1/index/1.json"))));

    // Second refresh sends If-None-Match and handles 304 from the disk cache.
    const int beforeRequests = server.requests().size();
    client.refresh();
    QTRY_VERIFY_WITH_TIMEOUT(loadedSpy.count() >= 2, 8000);
    QCOMPARE(loadedSpy.last().at(0).toBool(), true);
    QCOMPARE(client.entries().size(), 30);
    QVERIFY(server.requests().size() > beforeRequests);

    // Lazy page 2 appends the remaining entries.
    const int pagesBefore = pageSpy.count();
    client.fetchPage(2);
    QTRY_VERIFY_WITH_TIMEOUT(pageSpy.count() > pagesBefore, 8000);
    QCOMPARE(pageSpy.last().at(0).toInt(), 2);
    QCOMPARE(pageSpy.last().at(1).toBool(), true);
    QCOMPARE(client.entries().size(), 34);
    QCOMPARE(client.currentPage(), 2);
    QVERIFY(client.entry(QStringLiteral("roblox-studio")).id == QStringLiteral("roblox-studio"));

    // Full catalog fetch powers whole-catalog search/category filtering.
    const int catalogsBefore = catalogSpy.count();
    client.fetchCatalog();
    QTRY_VERIFY_WITH_TIMEOUT(catalogSpy.count() > catalogsBefore, 8000);
    QCOMPARE(catalogSpy.last().at(0).toBool(), true);
    QVERIFY(client.catalogLoaded());
    QCOMPARE(client.entries().size(), 34);
    QVERIFY(client.filter(QStringLiteral("godot"), QStringLiteral("All")).size() >= 1);

    // Tampered registry file: reject it, do not cache it, fall back offline.
    server.tampered.insert(QStringLiteral("v1/index/1.json"),
                           QByteArrayLiteral("{\"schemaVersion\":1,\"page\":1,\"entries\":[]}"));
    QTemporaryDir tamperCache;
    McpRegistryClient tamperedClient;
    tamperedClient.setBaseUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.port()));
    tamperedClient.setCacheDir(tamperCache.path());
    QSignalSpy tamperLoaded(&tamperedClient, static_cast<void (McpRegistryClient::*)(bool)>(&McpRegistryClient::loaded));
    QSignalSpy tamperFailed(&tamperedClient, &McpRegistryClient::failed);
    tamperedClient.refresh();
    QTRY_VERIFY_WITH_TIMEOUT(tamperLoaded.count() >= 1, 8000);
    QCOMPARE(tamperLoaded.last().at(0).toBool(), false);
    QVERIFY(tamperFailed.count() >= 1);
    QVERIFY(tamperedClient.lastError().contains(QStringLiteral("verification"))
            || tamperedClient.lastError().contains(QStringLiteral("hash")));
    QVERIFY(tamperedClient.offlineCache());
    QCOMPARE(tamperedClient.entries().size(), 34); // verified bundled snapshot
    QVERIFY(!QFileInfo::exists(tamperCache.filePath(QStringLiteral("v1/index/1.json"))));

    // Tampered manifest signature is rejected and falls back offline.
    server.tampered.clear();
    QByteArray manifestBytes;
    {
      QFile file(publicDir + QStringLiteral("/v1/manifest.json"));
      QVERIFY(file.open(QIODevice::ReadOnly));
      manifestBytes = file.readAll();
    }
    const int sigPos = manifestBytes.indexOf("\"signature\"");
    QVERIFY(sigPos >= 0);
    const int valueStart = manifestBytes.indexOf('"', manifestBytes.indexOf(':', sigPos) + 1);
    QVERIFY(valueStart >= 0);
    manifestBytes[valueStart + 2] = manifestBytes.at(valueStart + 2) == 'A' ? 'B' : 'A';
    server.tampered.insert(QStringLiteral("v1/manifest.json"), manifestBytes);
    QTemporaryDir manifestCache;
    McpRegistryClient badManifestClient;
    badManifestClient.setBaseUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.port()));
    badManifestClient.setCacheDir(manifestCache.path());
    QSignalSpy badLoaded(&badManifestClient, static_cast<void (McpRegistryClient::*)(bool)>(&McpRegistryClient::loaded));
    badManifestClient.refresh();
    QTRY_VERIFY_WITH_TIMEOUT(badLoaded.count() >= 1, 8000);
    QCOMPARE(badLoaded.last().at(0).toBool(), false);
    QVERIFY(badManifestClient.lastError().contains(QStringLiteral("signature")));
    QVERIFY(badManifestClient.offlineCache());
    QCOMPARE(badManifestClient.entries().size(), 34);

    // Unreachable registry falls back to the verified bundled catalog.
    server.stop();
    QTemporaryDir offlineCache;
    McpRegistryClient offlineClient;
    offlineClient.setBaseUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.port()));
    offlineClient.setCacheDir(offlineCache.path());
    offlineClient.setNetworkTimeoutMs(800);
    QSignalSpy offlineLoaded(&offlineClient, static_cast<void (McpRegistryClient::*)(bool)>(&McpRegistryClient::loaded));
    offlineClient.refresh();
    QTRY_VERIFY_WITH_TIMEOUT(offlineLoaded.count() >= 1, 8000);
    QCOMPARE(offlineLoaded.last().at(0).toBool(), false);
    QVERIFY(offlineClient.offlineCache());
    QVERIFY(offlineClient.loaded());
    QCOMPARE(offlineClient.entries().size(), 34);
    QVERIFY(offlineClient.catalogLoaded());
  }

  void parsesProcessListingsForEditors()
  {
    const QString windowsCsv = QStringLiteral(
        "\"explorer.exe\",\"100\",\"Console\",\"1\",\"10,000 K\"\r\n"
        "\"Unity.exe\",\"200\",\"Console\",\"1\",\"20,000 K\"\r\n"
        "\"Godot_v4.4-stable_win64.exe\",\"300\",\"Console\",\"1\",\"30,000 K\"\r\n"
        "\"RobloxStudioBeta.exe\",\"400\",\"Console\",\"1\",\"40,000 K\"\r\n");
    QVERIFY(mcpProcessListContainsEditor(QStringLiteral("unity"), windowsCsv, true));
    QVERIFY(mcpProcessListContainsEditor(QStringLiteral("godot"), windowsCsv, true));
    QVERIFY(mcpProcessListContainsEditor(QStringLiteral("roblox"), windowsCsv, true));
    QVERIFY(!mcpProcessListContainsEditor(QStringLiteral("blender"), windowsCsv, true));

    const QString macList = QStringLiteral(
        "/Applications/Blender.app/Contents/MacOS/Blender\n"
        "/Applications/Unity/Hub/Editor/6000.0.1f1/Unity.app/Contents/MacOS/Unity\n"
        "/Applications/Godot.app/Contents/MacOS/Godot\n"
        "/Applications/RobloxStudio.app/Contents/MacOS/RobloxStudio\n"
        "/Applications/UnrealEditor.app/Contents/MacOS/UnrealEditor\n");
    for (const QString &editor : {QStringLiteral("blender"), QStringLiteral("unity"),
                                  QStringLiteral("godot"), QStringLiteral("roblox"),
                                  QStringLiteral("unreal")}) {
      QVERIFY2(mcpProcessListContainsEditor(editor, macList, false), qPrintable(editor));
    }
    QVERIFY(!mcpProcessListContainsEditor(QStringLiteral("blender"),
                                          QStringLiteral("/usr/sbin/sshd\n"), false));
    QVERIFY(!mcpProcessListContainsEditor(QStringLiteral("higgsfield"), windowsCsv, true));
  }
};

QTEST_GUILESS_MAIN(TestMcpRegistry)
#include "test_mcpregistry.moc"
