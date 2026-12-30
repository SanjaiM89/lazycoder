#include "ide/lsp/LspClient.h"
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include "ide/core/ChildEnv.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

LspClient::LspClient(QObject *parent) : QObject(parent) {
    m_proc = new QProcess(this);
    m_proc->setProcessEnvironment(ChildEnv::sanitized());
    connect(m_proc, &QProcess::readyReadStandardOutput, this, &LspClient::onReadyRead);
    connect(m_proc, &QProcess::readyReadStandardError, this, [this] {
        emit errorText(QString::fromUtf8(m_proc->readAllStandardError()));
    });
}

LspClient::~LspClient() { stop(); }

bool LspClient::start(const QString &server, const QStringList &args) {
    if (isRunning()) return true;
    m_buf.clear();
    // Resolve the program first. QProcess::start() with a bare name fails when
    // the server is not installed, which used to look like a silent no-op: no
    // completion, no diagnostics and no message saying the server was missing.
    // The same nvm lookup the desktop app uses is applied, because several language
    // servers (typescript-language-server, vtsls) are npm-installed.
    QString program = QStandardPaths::findExecutable(server);
    if (program.isEmpty()) {
        const QString nvmBin = QDir::homePath()
            + QStringLiteral("/.nvm/versions/node");
        QDir root(nvmBin);
        if (root.exists()) {
            const QStringList versions =
                root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::Reversed);
            for (const QString &version : versions) {
                const QString candidate = nvmBin + QLatin1Char('/') + version
                    + QStringLiteral("/bin/") + server;
                if (QFileInfo(candidate).isExecutable()) {
                    program = candidate;
                    break;
                }
            }
        }
    }
    if (program.isEmpty()) {
        m_lastError = QStringLiteral("The language server \"%1\" is not installed, so "
                                    "completions and diagnostics are unavailable.").arg(server);
        Q_EMIT startFailed(m_lastError);
        return false;
    }
    m_proc->start(program, args);
    if (!m_proc->waitForStarted(5000)) {
        m_lastError = QStringLiteral("The language server \"%1\" could not start: %2")
                          .arg(server, m_proc->errorString());
        Q_EMIT startFailed(m_lastError);
        return false;
    }
    QJsonObject caps;
    QJsonObject params;
    QJsonObject initMsg;
    initMsg[QStringLiteral("jsonrpc")] = QStringLiteral("2.0");
    initMsg[QStringLiteral("id")] = m_nextId++;
    initMsg[QStringLiteral("method")] = QStringLiteral("initialize");
    initMsg[QStringLiteral("params")] = params;
    send(initMsg);
    QJsonObject initedMsg;
    initedMsg[QStringLiteral("jsonrpc")] = QStringLiteral("2.0");
    initedMsg[QStringLiteral("method")] = QStringLiteral("initialized");
    initedMsg[QStringLiteral("params")] = caps;
    send(initedMsg);
    return true;
}

void LspClient::stop() {
    if (m_proc && isRunning()) {
        m_proc->terminate();
        if (!m_proc->waitForFinished(1500)) m_proc->kill();
    }
}

bool LspClient::isRunning() const {
    return m_proc && m_proc->state() != QProcess::NotRunning;
}

void LspClient::didOpen(const QString &uri, const QString &languageId, const QString &text) {
    QJsonObject doc;
    doc[QStringLiteral("uri")] = uri;
    doc[QStringLiteral("languageId")] = languageId;
    doc[QStringLiteral("version")] = 1;
    doc[QStringLiteral("text")] = text;
    QJsonObject params;
    params[QStringLiteral("textDocument")] = doc;
    QJsonObject msg;
    msg[QStringLiteral("jsonrpc")] = QStringLiteral("2.0");
    msg[QStringLiteral("method")] = QStringLiteral("textDocument/didOpen");
    msg[QStringLiteral("params")] = params;
    send(msg);
}

void LspClient::didChange(const QString &uri, const QString &text) {
    QJsonObject change;
    change[QStringLiteral("text")] = text;
    QJsonObject doc;
    doc[QStringLiteral("uri")] = uri;
    doc[QStringLiteral("version")] = 2;
    QJsonObject params;
    params[QStringLiteral("textDocument")] = doc;
    params[QStringLiteral("contentChanges")] = QJsonArray{change};
    QJsonObject msg;
    msg[QStringLiteral("jsonrpc")] = QStringLiteral("2.0");
    msg[QStringLiteral("method")] = QStringLiteral("textDocument/didChange");
    msg[QStringLiteral("params")] = params;
    send(msg);
}

void LspClient::didClose(const QString &uri) {
    QJsonObject doc;
    doc[QStringLiteral("uri")] = uri;
    QJsonObject params;
    params[QStringLiteral("textDocument")] = doc;
    QJsonObject msg;
    msg[QStringLiteral("jsonrpc")] = QStringLiteral("2.0");
    msg[QStringLiteral("method")] = QStringLiteral("textDocument/didClose");
    msg[QStringLiteral("params")] = params;
    send(msg);
}

void LspClient::didSave(const QString &uri, const QString &text) {
    QJsonObject doc;
    doc[QStringLiteral("uri")] = uri;
    QJsonObject params;
    params[QStringLiteral("textDocument")] = doc;
    if (!text.isEmpty()) params[QStringLiteral("text")] = text;
    QJsonObject msg;
    msg[QStringLiteral("jsonrpc")] = QStringLiteral("2.0");
    msg[QStringLiteral("method")] = QStringLiteral("textDocument/didSave");
    msg[QStringLiteral("params")] = params;
    send(msg);
}

void LspClient::send(const QJsonObject &msg) {
    const QByteArray body = QJsonDocument(msg).toJson(QJsonDocument::Compact);
    m_proc->write(QByteArray("Content-Length: ") + QByteArray::number(body.size()) + "\r\n\r\n" + body);
}

int LspClient::requestDocument(const QString &method, const QString &uri, int line, int character) {
    QJsonObject pos;
    pos[QStringLiteral("line")] = line;
    pos[QStringLiteral("character")] = character;
    QJsonObject doc;
    doc[QStringLiteral("uri")] = uri;
    QJsonObject params;
    params[QStringLiteral("textDocument")] = doc;
    params[QStringLiteral("position")] = pos;
    return request(method, params);
}

int LspClient::request(const QString &method, const QJsonObject &params) {
    const int id = m_nextId++;
    QJsonObject msg;
    msg[QStringLiteral("jsonrpc")] = QStringLiteral("2.0");
    msg[QStringLiteral("id")] = id;
    msg[QStringLiteral("method")] = method;
    msg[QStringLiteral("params")] = params;
    send(msg);
    return id;
}

void LspClient::onReadyRead() {
    m_buf += m_proc->readAllStandardOutput();
    // Minimal LSP header framing: Content-Length: N\r\n\r\n<body>
    while (true) {
        const int h = m_buf.indexOf("\r\n\r\n");
        if (h < 0) return;
        const QByteArray header = m_buf.left(h);
        int len = -1;
        for (const QByteArray &ln : header.split('\n')) {
            if (ln.trimmed().toLower().startsWith("content-length:")) {
                len = ln.mid(15).trimmed().toInt();
            }
        }
        if (len < 0 || m_buf.size() < h + 4 + len) return;
        const QByteArray body = m_buf.mid(h + 4, len);
        m_buf.remove(0, h + 4 + len);
        const QJsonObject o = QJsonDocument::fromJson(body).object();
        if (!o.contains(QStringLiteral("method")) && o.contains(QStringLiteral("id"))) {
            const QJsonValue res = o.value(QStringLiteral("result"));
            const QJsonObject wrapped =
                res.isObject() ? res.toObject() : QJsonObject{{QStringLiteral("items"), res.toArray()}};
            emit responseReceived(o.value(QStringLiteral("id")).toInt(), wrapped);
            continue;
        }
        if (o.value(QStringLiteral("method")).toString() == QStringLiteral("textDocument/publishDiagnostics")) {
            const QJsonObject p = o.value(QStringLiteral("params")).toObject();
            QList<QJsonObject> items;
            for (const auto &v : p.value(QStringLiteral("diagnostics")).toArray())
                items.append(v.toObject());
            emit diagnosticsReceived(p.value(QStringLiteral("uri")).toString(), items);
        }
    }
}
