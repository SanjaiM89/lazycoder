#pragma once
#include "ide/ext/WasmBinary.h"

#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QObject>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;
class SnippetStore;

// One installable language/framework extension advertised in the marketplace
// catalog. Packages are Zed-style binary extensions hosted as GitHub release
// assets; the catalog itself is embedded in the app and can be overridden for
// tests or local development.
struct ExtensionCatalogEntry {
    QString id;
    QString name;
    QString version;
    QString description;
    QString publisher;
    QString repository;
    QString downloadUrl;
    QString homepage;
    QString source;
    QStringList authors;
    QStringList categories;
    QStringList tags;
    QStringList languages;
    QStringList pathSuffixes;
    QStringList fileNames;
    QStringList contentSuffixes;
    QStringList contentMarkers;
    QStringList features;
    QStringList provides;
    int priority = 10;
    qint64 size = 0;
    bool featured = false;
};

// One installed Zed-style extension: an `extension.toml` manifest beside an
// `extension.wasm` binary (core module or component-model binary). The old
// VS Code VSIX/package.json translation layer is intentionally gone: this host
// only understands Zed manifests and binary WebAssembly bundles.
struct ZedExtension {
    QString id;
    QString name;
    QString version;
    QString description;
    QString repository;
    QStringList authors;
    QStringList features;
    QString path;
    QString wasmPath;
    bool enabled = true;
    bool hasBinary = false;
    bool binaryValid = false;
    bool component = false;
    bool hasMetadata = false;
    QString error;

    QStringList provides;
    QStringList languagePaths;
    QStringList themePaths;
    QStringList snippetPaths;
    QStringList grammarNames;
    QStringList languageServerNames;
    QStringList debugAdapterNames;
    QStringList capabilityKinds;
    QJsonObject manifest;
    WasmInfo wasm;
};

class ZedExtensionHost : public QObject {
    Q_OBJECT
public:
    explicit ZedExtensionHost(QObject *parent = nullptr, const QString &settingsFile = {});
    ~ZedExtensionHost() override;

    static QString baseDir();
    static QString extensionsDir();
    static void setBaseDirOverride(const QString &dir);
    static QString catalogResourcePath();
    static bool suffixMatches(const QString &fileNameLower, const QString &suffix);

    QString extensionPath(const QString &id) const;
    const QVector<ZedExtension> &extensions() const { return m_extensions; }
    const ZedExtension *extension(const QString &id) const;
    bool isInstalled(const QString &id) const;
    QStringList discovered() const;
    QStringList errors() const { return m_errors; }
    bool isEnabled(const QString &id) const;
    void setEnabled(const QString &id, bool enabled);
    void scan();
    bool installFromDirectory(const QString &dir, QString *error = nullptr);
    bool installFromWasm(const QString &wasmPath, const QString &manifestPath, QString *error = nullptr);
    bool installFromArchive(const QString &archivePath, const QString &expectedId = {},
                            QString *error = nullptr);
    void installFromCatalog(const QString &id);
    bool uninstall(const QString &id);

    // Marketplace catalog and file-type suggestions.
    void setCatalogOverride(const QString &path);
    void reloadCatalog();
    const QVector<ExtensionCatalogEntry> &catalog() const { return m_catalog; }
    const ExtensionCatalogEntry *catalogEntry(const QString &id) const;
    const ExtensionCatalogEntry *suggestionForFile(const QString &filePath,
                                                   const QString &content = {}) const;

    // Applies enabled extensions' declarative contributions (languages,
    // snippets, themes, language-server commands) to the workbench registries.
    void applyContributions();
    QMap<QString, QPair<QString, QStringList>> languageServerCommands() const { return m_serverCommands; }
    void setSnippetStore(SnippetStore *store) { m_snippetStore = store; }

signals:
    void scanned(const QStringList &ids);
    void installed(const QString &id);
    void uninstalled(const QString &id);
    void installError(const QString &id, const QString &error);
    void installStarted(const QString &id);
    void installProgress(const QString &id, int percent, const QString &stage);
    void installFinished(const QString &id, bool success, const QString &error);
    void contributionsChanged();
    void catalogChanged();

private:
    QStringList disabledIds() const;
    void setDisabledIds(const QStringList &ids);
    QString makeSettingsFile() const;
    bool parseExtensionDir(const QString &dir, ZedExtension *out, QString *error) const;
    void loadCatalogFrom(const QString &path);
    bool extractArchive(const QString &archivePath, const QString &expectedId, QString *error,
                        const std::function<void(int, const QString &)> &progress,
                        QString *installedId = nullptr);
    void finishCatalogInstall(const QString &id, bool success, const QString &error);
    void failCatalogInstall(const QString &id, const QString &error);
    QNetworkAccessManager *networkManager();

    QString m_settingsFile;
    QVector<ZedExtension> m_extensions;
    QStringList m_errors;
    QMap<QString, QPair<QString, QStringList>> m_serverCommands;
    SnippetStore *m_snippetStore = nullptr;
    struct SnippetAdd { QString lang; QString prefix; QString body; };
    QVector<SnippetAdd> m_snippetAdds;
    QVector<ExtensionCatalogEntry> m_catalog;
    QString m_catalogOverride;
    QNetworkAccessManager *m_network = nullptr;
    QStringList m_installing;
};
