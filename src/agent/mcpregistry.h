// Signed MCP server registry: Ed25519 manifest verification, bundled offline
// snapshot, ETag-backed disk cache, lazy paging/full-catalog fetches, and
// one-click server configuration building from reviewed catalog entries.
#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVector>

#include <functional>

class QNetworkAccessManager;

namespace lazycoder {

struct McpRegistryEntry {
  QString id;
  QString name;
  QString vendor;
  QString category;
  QString description;
  QString type; // stdio | remote | template
  QString auth; // none | api-key | oauth | hosted-template
  QString availability; // ready | needs-setup | documented
  QString editor;
  QString icon;
  QString command;
  QStringList args;
  QJsonObject commandByPlatform;
  QString url;
  QString transport;
  QStringList prerequisites;
  QJsonArray fields;
  QJsonObject env;
  QStringList setup;
  QStringList platforms;
  QStringList keywords;
  QJsonArray links;
  QJsonArray alternatives;
  QString apiKeyUrl;
  QString safety;
  QString testConnection;
  QString sourceDocs;
  bool verified = false;
  QJsonObject raw;

  static McpRegistryEntry fromJson(const QJsonObject &obj);
  QJsonObject toJson() const { return raw; }

  bool supportsCurrentPlatform() const;
  void commandForCurrentPlatform(QString *commandOut, QStringList *argsOut) const;
  // Builds a settings.json server entry from catalog field values. Fills
  // `displayCommand` with the exact local command (+ args) to show once before
  // first launch. Secrets supplied through env are not included in the command.
  QJsonObject buildServerConfig(const QJsonObject &fieldValues, QString *error = nullptr,
                                QString *displayCommand = nullptr) const;
};

struct McpPrereqReport {
  QStringList missing; // prerequisite codes that are not satisfied
  QStringList guidance;
  bool ok() const { return missing.isEmpty(); }
};

// Checks executable/editor prerequisites for an entry. `editorRunning` is a
// test hook; when empty the OS process list is inspected.
McpPrereqReport checkMcpPrerequisites(
    const McpRegistryEntry &entry,
    const std::function<bool(const QString &editorName)> &editorRunning = {});

QString mcpPrereqGuidance(const QString &code);
bool isMcpEditorRunning(const QString &editor);
// Checks a captured process listing (used by tests for Windows tasklist CSV
// and macOS/Linux ps output).
bool mcpProcessListContainsEditor(const QString &editor, const QString &processList,
                                  bool windowsTasklistCsv);

class McpRegistryVerifier {
public:
  static QString expectedKeyId();
  static QByteArray compiledPublicKey();
  static QByteArray canonicalPayload(const QJsonObject &manifest);
  static QString sha256Hex(const QByteArray &bytes);
  // Verifies the Ed25519 signature, schemaVersion and keyId. `expectedKeyId`
  // may be empty to skip the keyId check (tests only).
  static bool verifyManifest(const QByteArray &manifestBytes, const QByteArray &publicKey,
                             const QString &expectedKeyId, QString *error = nullptr,
                             QJsonObject *manifestOut = nullptr);
  static bool verifyFile(const QByteArray &bytes, const QJsonObject &manifest,
                         const QString &path, QString *error = nullptr);
  static QJsonObject parseManifest(const QByteArray &manifestBytes);
};

class McpRegistryClient : public QObject {
  Q_OBJECT
public:
  static constexpr int kDefaultPageSize = 30;

  explicit McpRegistryClient(QObject *parent = nullptr);
  ~McpRegistryClient() override;

  void setBaseUrl(const QString &url) { baseUrl_ = url; }
  QString baseUrl() const { return baseUrl_; }
  void setCacheDir(const QString &dir) { cacheDir_ = dir; }
  QString cacheDir() const { return cacheDir_; }
  void setNetworkTimeoutMs(int ms) { timeoutMs_ = qMax(500, ms); }

  // Verifies and loads the compiled bundled snapshot (works offline).
  bool loadBundled(QString *error = nullptr);

  // Fetches manifest + page 1 from the registry. On any failure (network,
  // tampered manifest, tampered file) keeps/reverts to the verified bundled
  // snapshot and sets offlineCache() with lastError().
  void refresh();

  QVector<McpRegistryEntry> entries() const { return entries_; }
  McpRegistryEntry entry(const QString &id) const;
  int total() const { return total_; }
  int pages() const { return pages_; }
  int currentPage() const { return currentPage_; }
  bool loaded() const { return loaded_; }
  bool offlineCache() const { return offline_; }
  bool catalogLoaded() const { return catalogLoaded_; }
  QString lastError() const { return lastError_; }
  QString statusText() const { return status_; }
  QJsonObject manifest() const { return manifest_; }

  // Lazy paging: append page N after page 1; verifies against the manifest.
  void fetchPage(int page);
  // Fetches the full catalog (used by search/category filters over the whole
  // catalog). Emits catalogFetched(true/false).
  void fetchCatalog();
  QVector<McpRegistryEntry> filter(const QString &query, const QString &category) const;

signals:
  void changed();
  void loaded(bool fromNetwork);
  void failed(const QString &message);
  void statusChanged(const QString &status);
  void pageFetched(int page, bool ok, const QVector<McpRegistryEntry> &entries);
  void catalogFetched(bool ok, const QVector<McpRegistryEntry> &entries);

private:
  struct HttpResult {
    int status = 0;
    QByteArray body;
    QByteArray etag;
    QString error;
    bool networkError = false;
  };

  void ensureManifest(bool forceNetwork, std::function<void(bool)> callback);
  void fetchVerifiedFile(const QString &path, std::function<void(bool, const QByteArray &, const QString &)> callback);
  void httpGet(const QString &path, const QByteArray &ifNoneMatch,
               std::function<void(const HttpResult &)> callback);
  void fetchPageInternal(int page, std::function<void(bool, const QString &)> callback);
  void fetchCatalogInternal(std::function<void(bool, const QString &)> callback);
  void applyPage(const QJsonObject &page, int pageNumber);
  void applyCatalog(const QJsonObject &catalog);
  void failOrFallback(const QString &message);
  void setStatus(const QString &status);
  bool acceptableUrl(const QUrl &url) const;
  QString cachePath(const QString &relative) const;
  bool readCache(const QString &relative, QByteArray *bytes, QByteArray *etag) const;
  void writeCache(const QString &relative, const QByteArray &bytes, const QByteArray &etag) const;

  QString baseUrl_ = QStringLiteral("https://mcp.lazyconverter.space");
  QString cacheDir_;
  int timeoutMs_ = 15000;
  QNetworkAccessManager *network_ = nullptr;

  QJsonObject manifest_;
  QVector<McpRegistryEntry> entries_;
  QHash<QString, int> indexById_;
  QHash<int, QVector<McpRegistryEntry>> pagesByNumber_;
  int total_ = 0;
  int pages_ = 1;
  int currentPage_ = 0;
  bool loaded_ = false;
  bool offline_ = false;
  bool catalogLoaded_ = false;
  bool refreshing_ = false;
  QString lastError_;
  QString status_;
};

} // namespace lazycoder
