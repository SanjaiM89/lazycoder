#include "ide/lsp/ServerManager.h"
#include "ide/lsp/LspClient.h"
#include "ide/languages/LanguageRegistry.h"
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <functional>

LspServerManager::LspServerManager(QObject *parent) : QObject(parent) {
    reloadFromRegistry();
}

void LspServerManager::reloadFromRegistry() {
    m_servers.clear();
    m_missingServers.clear();
    for (const LanguageDefinition &definition : LanguageRegistry::instance().languages()) {
        if (definition.lspLanguageId.isEmpty() || definition.languageServer.program.isEmpty()) continue;
        m_servers.insert(definition.lspLanguageId,
                         {definition.languageServer.program, definition.languageServer.arguments,
                          definition.lspLanguageId});
    }
}

QString LspServerManager::uriFor(const QString &path) {
    return QUrl::fromLocalFile(path).toString();
}

LspClient *LspServerManager::clientFor(const QString &lang) {
    if (m_clients.contains(lang)) return m_clients[lang];
    auto it = std::find_if(m_servers.begin(), m_servers.end(),
                            [&lang](const Server &s) { return s.languageId == lang; });
    if (it == m_servers.end()) return nullptr;
    if (m_missingServers.contains(it->binary)) return nullptr;
    if (QStandardPaths::findExecutable(it->binary).isEmpty()) {
        m_missingServers.insert(it->binary);
        emit serverError(QStringLiteral("%1 is not installed — using built-in analyzer for "
                                        "Problems diagnostics.")
                             .arg(it->binary));
        return nullptr;
    }
    auto *c = new LspClient(this);
    if (!c->start(it->binary, it->args)) {
        c->deleteLater();
        m_missingServers.insert(it->binary);
        emit serverError(QStringLiteral("%1 could not be started — using built-in analyzer for "
                                        "Problems diagnostics.")
                             .arg(it->binary));
        return nullptr;
    }
    connect(c, &LspClient::diagnosticsReceived, this, &LspServerManager::diagnostics);
    connect(c, &LspClient::responseReceived, this, &LspServerManager::onLspResponse);
    connect(c, &LspClient::errorText, this, &LspServerManager::serverError);
    m_clients.insert(lang, c);
    return c;
}

static QString langForFile(const QString &path, const QByteArray &initialBytes = {}) {
    const LanguageDefinition *definition = LanguageRegistry::instance().detect(path, initialBytes);
    return definition ? definition->lspLanguageId : QString();
}

void LspServerManager::trackDocument(const QString &filePath, const QString &text) {
    const QString ext = QFileInfo(filePath).suffix().toLower();
    const QString lang = langForFile(filePath, text.toUtf8().left(512));
    if (lang.isEmpty()) {
        if (!ext.isEmpty() && !m_warnedExt.contains(ext)) {
            m_warnedExt.insert(ext);
            emit serverError(QStringLiteral("no language server for '*.%1' — install one (e.g. clangd, pylsp, typescript-language-server) for diagnostics + completion").arg(ext));
        }
        return;
    }
    if (LspClient *c = clientFor(lang)) c->didOpen(uriFor(filePath), lang, text);
}

void LspServerManager::changeDocument(const QString &filePath, const QString &text) {
    const QString lang = langForFile(filePath);
    if (lang.isEmpty() || !m_clients.contains(lang)) return;
    m_clients[lang]->didChange(uriFor(filePath), text);
}

void LspServerManager::saveDocument(const QString &filePath, const QString &text) {
    const QString lang = langForFile(filePath);
    if (lang.isEmpty() || !m_clients.contains(lang)) return;
    m_clients[lang]->didSave(uriFor(filePath), text);
}

void LspServerManager::closeDocument(const QString &filePath) {
    const QString lang = langForFile(filePath);
    if (lang.isEmpty() || !m_clients.contains(lang)) return;
    m_clients[lang]->didClose(uriFor(filePath));
}

int LspServerManager::requestDefinition(const QString &filePath, int line, int column) {
    const QString lang = langForFile(filePath);
    if (lang.isEmpty()) return 0;
    LspClient *c = clientFor(lang);
    if (!c) return 0;
    const int id = c->requestDocument(QStringLiteral("textDocument/definition"), uriFor(filePath), line, column);
    m_pendingDef.insert(id, lang);
    return id;
}

int LspServerManager::requestHover(const QString &filePath, int line, int column) {
    const QString lang = langForFile(filePath);
    if (lang.isEmpty()) return 0;
    LspClient *c = clientFor(lang);
    if (!c) return 0;
    const int id =
        c->requestDocument(QStringLiteral("textDocument/hover"), uriFor(filePath), line, column);
    m_pendingHover.insert(id, true);
    return id;
}

// Event-driven wait that also ends when the pending entry is consumed
// without a signal (e.g. null hover results emit nothing).
static bool waitForLspSettled(const std::function<bool()> &settled, int timeoutMs) {
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QTimer poll;
    poll.setInterval(50);
    QObject::connect(&poll, &QTimer::timeout, &loop, [&loop, &settled] {
        if (settled()) loop.quit();
    });
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    poll.start();
    timer.start(qMax(500, timeoutMs));
    loop.exec();
    return settled();
}

static bool readSourceFile(const QString &path, QString *text, QString *error) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("cannot open ") + path;
        return false;
    }
    if (text) *text = QString::fromUtf8(f.readAll());
    return true;
}

bool LspServerManager::definitionSync(const QString &filePath, int line1, int column1, QString *out,
                                      int timeoutMs, QString *error) {
    QString text;
    if (!readSourceFile(filePath, &text, error)) return false;
    const QString ext = QFileInfo(filePath).suffix().toLower();
    const QString lang = langForFile(filePath, text.toUtf8().left(512));
    if (lang.isEmpty()) {
        if (error)
            *error = QStringLiteral("no language server for '*.%1' — install one (e.g. clangd, pylsp)").arg(ext);
        return false;
    }
    trackDocument(filePath, text); // starts the server on demand
    if (!m_clients.contains(lang)) {
        if (error) {
            const QString bin = m_servers.value(lang).binary;
            *error = bin.isEmpty() ? QStringLiteral("cannot start language server")
                                   : QStringLiteral("cannot start ") + bin;
        }
        return false;
    }
    QString target;
    QMetaObject::Connection c =
        connect(this, &LspServerManager::definitionTarget, this,
                [&](const QString &file, int line, int col) {
                    target = file + QStringLiteral(":") + QString::number(line)
                        + QStringLiteral(":") + QString::number(col);
                });
    const int id = requestDefinition(filePath, qMax(0, line1 - 1), qMax(0, column1 - 1));
    const bool settled =
        waitForLspSettled([this, id] { return !m_pendingDef.contains(id); }, timeoutMs);
    disconnect(c);
    if (!settled) {
        if (error) *error = QStringLiteral("definition timed out");
        return false;
    }
    if (target.isEmpty()) {
        if (error) *error = QStringLiteral("no definition found");
        return false;
    }
    if (out) *out = target;
    return true;
}

bool LspServerManager::hoverSync(const QString &filePath, int line1, int column1, QString *out,
                                 int timeoutMs, QString *error) {
    QString text;
    if (!readSourceFile(filePath, &text, error)) return false;
    const QString ext = QFileInfo(filePath).suffix().toLower();
    const QString lang = langForFile(filePath, text.toUtf8().left(512));
    if (lang.isEmpty()) {
        if (error)
            *error = QStringLiteral("no language server for '*.%1' — install one (e.g. clangd, pylsp)").arg(ext);
        return false;
    }
    trackDocument(filePath, text); // starts the server on demand
    if (!m_clients.contains(lang)) {
        if (error) {
            const QString bin = m_servers.value(lang).binary;
            *error = bin.isEmpty() ? QStringLiteral("cannot start language server")
                                   : QStringLiteral("cannot start ") + bin;
        }
        return false;
    }
    QString hover;
    QMetaObject::Connection c = connect(this, &LspServerManager::hoverResult, this,
                                        [&](const QString &t) { hover = t; });
    const int id = requestHover(filePath, qMax(0, line1 - 1), qMax(0, column1 - 1));
    const bool settled =
        waitForLspSettled([this, id] { return !m_pendingHover.contains(id); }, timeoutMs);
    disconnect(c);
    if (!settled) {
        if (error) *error = QStringLiteral("hover timed out");
        return false;
    }
    if (hover.isEmpty()) {
        if (error) *error = QStringLiteral("no hover available");
        return false;
    }
    if (out) *out = hover;
    return true;
}

int LspServerManager::requestCompletion(const QString &filePath, int line, int column) {
    const QString lang = langForFile(filePath);
    if (lang.isEmpty()) return 0;
    LspClient *c = clientFor(lang);
    if (!c) return 0;
    const int id = c->requestDocument(QStringLiteral("textDocument/completion"), uriFor(filePath), line, column);
    m_pendingCompletion.insert(id, filePath);
    return id;
}

int LspServerManager::requestDocumentMethod(const QString &filePath, const QString &method,
                                            const QJsonObject &params) {
    const QString lang = langForFile(filePath);
    if (lang.isEmpty()) return 0;
    LspClient *client = clientFor(lang);
    if (!client) return 0;
    QJsonObject methodParams = params;
    if (!methodParams.contains(QStringLiteral("textDocument")))
        methodParams.insert(QStringLiteral("textDocument"),
                            QJsonObject{{QStringLiteral("uri"), uriFor(filePath)}});
    const int id = client->request(method, methodParams);
    m_pendingMethods.insert(id, {filePath, method});
    return id;
}

int LspServerManager::requestWorkspaceMethod(const QString &languageId, const QString &method,
                                            const QJsonObject &params) {
    LspClient *client = clientFor(languageId);
    if (!client) return 0;
    const int id = client->request(method, params);
    m_pendingMethods.insert(id, {{}, method});
    return id;
}

QList<QJsonObject> LspServerManager::parseCompletionItems(const QJsonObject &result) {
    QList<QJsonObject> out;
    for (const auto &v : result.value(QStringLiteral("items")).toArray()) {
        if (v.isObject()) out.append(v.toObject());
    }
    return out;
}

void LspServerManager::onLspResponse(int id, const QJsonObject &result) {
    if (m_pendingMethods.contains(id)) {
        const PendingMethod pending = m_pendingMethods.take(id);
        emit languageMethodResult(id, pending.file, pending.method, result);
        return;
    }
    if (m_pendingCompletion.contains(id)) {
        const QString file = m_pendingCompletion.take(id);
        emit completionResult(id, file, parseCompletionItems(result));
        return;
    }
    if (m_pendingHover.contains(id)) {
        m_pendingHover.remove(id);
        // Hover result: {contents: str | {value} | [...] }.
        const QJsonValue c = result.value(QStringLiteral("contents"));
        QString text;
        if (c.isString())
            text = c.toString();
        else if (c.isObject())
            text = c.toObject().value(QStringLiteral("value")).toString();
        else if (c.isArray()) {
            for (const auto &v : c.toArray()) {
                if (v.isString())
                    text += v.toString() + QStringLiteral("\n");
                else
                    text += v.toObject().value(QStringLiteral("value")).toString() + QStringLiteral("\n");
            }
        }
        if (!text.isEmpty()) emit hoverResult(text.left(2000));
        return;
    }
    if (!m_pendingDef.contains(id)) return;
    m_pendingDef.remove(id);
    // Result: Location | Location[] (arrays arrive wrapped as {items:[...]}).
    QJsonObject target;
    const QJsonArray arr = result.value(QStringLiteral("items")).toArray();
    if (!arr.isEmpty())
        target = arr.first().toObject();
    else if (result.contains(QStringLiteral("uri")))
        target = result;
    if (target.isEmpty()) return;
    QString file = target.value(QStringLiteral("uri")).toString();
    if (file.startsWith(QStringLiteral("file://"))) file = QUrl(file).toLocalFile();
    const QJsonObject start =
        target.value(QStringLiteral("range")).toObject().value(QStringLiteral("start")).toObject();
    emit definitionTarget(file, start.value(QStringLiteral("line")).toInt() + 1,
                           start.value(QStringLiteral("character")).toInt() + 1);
}
