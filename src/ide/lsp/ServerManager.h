#pragma once
#include <QMap>
#include <QObject>
#include <QJsonObject>
#include <QSet>
#include <QStringList>
#include "ide/languages/LanguageRegistry.h"

// Per-language server manager: extension -> (binary, args, languageId).
// Starts servers on demand, routes didOpen/didChange/didSave from editors.
class LspServerManager : public QObject {
    Q_OBJECT
public:
    struct Server {
        QString binary;
        QStringList args;
        QString languageId;
    };
    explicit LspServerManager(QObject *parent = nullptr);

    void setServers(const QMap<QString, Server> &servers) { m_servers = servers; }
    void reloadFromRegistry();
    // Notify about an editor buffer; starts server if known extension.
    void trackDocument(const QString &filePath, const QString &text);
    void changeDocument(const QString &filePath, const QString &text);
    void saveDocument(const QString &filePath, const QString &text);
    void closeDocument(const QString &filePath);
    // Request id (0 when no server). Definition/hover results arrive via
    // definitionTarget/hoverResult (no id; callers must use them sequentially).
    int requestDefinition(const QString &filePath, int line, int column);
    int requestHover(const QString &filePath, int line, int column);
    // Synchronous definition/hover helpers.
    // 1-based line/column in; definition yields "file:line:col" (1-based),
    // hover yields markdown/text. Opens the file for the server first.
    // Bounded by timeoutMs; false + error when unsupported, missing, or slow.
    bool definitionSync(const QString &filePath, int line1, int column1, QString *out,
                        int timeoutMs, QString *error);
    bool hoverSync(const QString &filePath, int line1, int column1, QString *out, int timeoutMs,
                   QString *error);
    // Returns the request id (0 when no server). Result arrives via
    // completionResult; stale ids must be ignored by the caller.
    int requestCompletion(const QString &filePath, int line, int column);
    // Generic protocol API for navigation, signatures, actions, formatting,
    // symbols and semantic tokens. Method-specific params are preserved.
    int requestDocumentMethod(const QString &filePath, const QString &method,
                              const QJsonObject &params = {});
    int requestWorkspaceMethod(const QString &languageId, const QString &method,
                               const QJsonObject &params = {});
    // CompletionItem[] or CompletionList{items} (arrays pre-wrapped as {items}).
    static QList<QJsonObject> parseCompletionItems(const QJsonObject &result);

signals:
    void diagnostics(const QString &uri, const QList<class QJsonObject> &items);
    void definitionTarget(const QString &file, int line, int column);
    void hoverResult(const QString &text);
    void completionResult(int reqId, const QString &file, const QList<QJsonObject> &items);
    void languageMethodResult(int reqId, const QString &file, const QString &method,
                              const QJsonObject &result);
    void serverError(const QString &text);

private slots:
    void onLspResponse(int id, const class QJsonObject &result);

private:
    static QString uriFor(const QString &path);
    class LspClient *clientFor(const QString &lang);

    QMap<QString, Server> m_servers;
    QMap<QString, class LspClient *> m_clients;
    QMap<int, QString> m_pendingDef;
    QMap<int, bool> m_pendingHover;
    QMap<int, QString> m_pendingCompletion; // reqId -> file path
    struct PendingMethod { QString file; QString method; };
    QMap<int, PendingMethod> m_pendingMethods;
    QSet<QString> m_warnedExt;      // unknown-extension hints, once per session
    QSet<QString> m_missingServers; // binaries confirmed absent/failed, once per reload
};
