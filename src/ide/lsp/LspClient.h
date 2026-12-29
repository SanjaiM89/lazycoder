#pragma once
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QProcess>
#include <QString>

// Minimal LSP client (subset): initialize, textDocument/didOpen,
// textDocument/completion|definition|hover requests,
// forwards textDocument/publishDiagnostics. Tested against clangd.
class LspClient : public QObject {
    Q_OBJECT
public:
    explicit LspClient(QObject *parent = nullptr);
    ~LspClient() override;
    bool start(const QString &server, const QStringList &args = {});
    void stop();
    bool isRunning() const;
    void didOpen(const QString &uri, const QString &languageId, const QString &text);
    void didChange(const QString &uri, const QString &text);
    void didClose(const QString &uri);
    void didSave(const QString &uri, const QString &text = {});
    // Generic JSON-RPC method surface for navigation, references, symbols,
    // actions, formatting, semantic tokens, and future LSP extensions.
    int request(const QString &method, const QJsonObject &params);
    // Ad-hoc request, e.g. textDocument/definition. Response via responseReceived.
    int requestDocument(const QString &method, const QString &uri, int line, int character);

signals:
    void startFailed(const QString &error);
    void diagnosticsReceived(const QString &uri, const QList<class QJsonObject> &items);
    void responseReceived(int id, const class QJsonObject &result);
    void errorText(const QString &text);

private slots:
    void onReadyRead();

private:
    void send(const class QJsonObject &msg);
    QProcess *m_proc = nullptr;
    QString m_lastError;
    QByteArray m_buf;
    int m_nextId = 1;
};
