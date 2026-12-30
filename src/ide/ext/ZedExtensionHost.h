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

class SnippetStore;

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
    bool hasAiChat = false;
    QJsonObject aiChat;
    QJsonObject manifest;
    WasmInfo wasm;
};

class ZedExtensionHost : public QObject {
    Q_OBJECT
public:
    explicit ZedExtensionHost(QObject *parent = nullptr, const QString &settingsFile = {});

    static QString baseDir();
    static QString extensionsDir();
    static void setBaseDirOverride(const QString &dir);

    QString extensionPath(const QString &id) const;
    const QVector<ZedExtension> &extensions() const { return m_extensions; }
    QStringList discovered() const;
    QStringList errors() const { return m_errors; }
    bool isEnabled(const QString &id) const;
    void setEnabled(const QString &id, bool enabled);
    void scan();
    bool installFromDirectory(const QString &dir, QString *error = nullptr);
    bool installFromWasm(const QString &wasmPath, const QString &manifestPath, QString *error = nullptr);
    bool installBundled(const QString &id, QString *error = nullptr);
    bool uninstall(const QString &id);
    bool hasEnabledAiChat(QJsonObject *config = nullptr) const;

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
    void contributionsChanged();

private:
    QStringList disabledIds() const;
    void setDisabledIds(const QStringList &ids);
    QString makeSettingsFile() const;
    void seedBundledExtensions();
    bool parseExtensionDir(const QString &dir, ZedExtension *out, QString *error) const;

    QString m_settingsFile;
    QVector<ZedExtension> m_extensions;
    QStringList m_errors;
    QMap<QString, QPair<QString, QStringList>> m_serverCommands;
    SnippetStore *m_snippetStore = nullptr;
    struct SnippetAdd { QString lang; QString prefix; QString body; };
    QVector<SnippetAdd> m_snippetAdds;
};
