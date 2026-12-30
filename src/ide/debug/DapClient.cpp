#include "ide/debug/DapClient.h"
#include "ide/core/ChildEnv.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

DapClient::DapClient(QObject *parent) : QObject(parent) {
    m_proc = new QProcess(this);
    m_proc->setProcessEnvironment(ChildEnv::sanitized());
}

DapClient::~DapClient() { stop(); }

bool DapClient::start(const QString &adapter, const QStringList &args) {
    if (isRunning()) return true;
    m_buf.clear();
    connect(m_proc, &QProcess::readyReadStandardOutput, this, &DapClient::onReadyRead);
    m_proc->start(adapter, args);
    if (!m_proc->waitForStarted(5000)) return false;
    QJsonObject argsObj;
    argsObj[QStringLiteral("adapterID")] = QStringLiteral("lazycoder");
    QJsonObject initObj;
    initObj[QStringLiteral("command")] = QStringLiteral("initialize");
    initObj[QStringLiteral("arguments")] = argsObj;
    send(initObj);
    return true;
}

void DapClient::stop() {
    if (m_proc && isRunning()) {
        m_proc->terminate();
        if (!m_proc->waitForFinished(1500)) m_proc->kill();
    }
    emit terminated();
}

bool DapClient::isRunning() const {
    return m_proc && m_proc->state() != QProcess::NotRunning;
}

void DapClient::launch(const QJsonObject &config) {
    QJsonObject o;
    o[QStringLiteral("command")] = QStringLiteral("launch");
    o[QStringLiteral("arguments")] = config;
    send(o);
}

void DapClient::setBreakpoints(const QString &path, const QList<int> &lines) {
    QJsonArray arr;
    for (int l : lines) {
        QJsonObject bp;
        bp[QStringLiteral("line")] = l;
        arr.append(bp);
    }
    QJsonObject src;
    src[QStringLiteral("path")] = path;
    QJsonObject bpArgs;
    bpArgs[QStringLiteral("source")] = src;
    bpArgs[QStringLiteral("breakpoints")] = arr;
    QJsonObject o;
    o[QStringLiteral("command")] = QStringLiteral("setBreakpoints");
    o[QStringLiteral("arguments")] = bpArgs;
    send(o);
}

void DapClient::send(const QJsonObject &msg) {
    QJsonObject o = msg;
    o[QStringLiteral("seq")] = m_seq++;
    o[QStringLiteral("type")] = QStringLiteral("request");
    const QByteArray body = QJsonDocument(o).toJson(QJsonDocument::Compact);
    m_proc->write(QByteArray("Content-Length: ") + QByteArray::number(body.size()) + "\r\n\r\n" + body);
}

void DapClient::onReadyRead() {
    m_buf += m_proc->readAllStandardOutput();
    while (true) {
        const int h = m_buf.indexOf("\r\n\r\n");
        if (h < 0) return;
        int len = -1;
        for (const QByteArray &ln : m_buf.left(h).split('\n')) {
            if (ln.trimmed().toLower().startsWith("content-length:"))
                len = ln.mid(15).trimmed().toInt();
        }
        if (len < 0 || m_buf.size() < h + 4 + len) return;
        const QJsonObject o = QJsonDocument::fromJson(m_buf.mid(h + 4, len)).object();
        m_buf.remove(0, h + 4 + len);
        const QString type = o.value(QStringLiteral("type")).toString();
        const QString evt = o.value(QStringLiteral("event")).toString();
        if (type == QStringLiteral("event") && evt == QStringLiteral("stopped"))
            emit stopped(o.value(QStringLiteral("body")).toObject().value(QStringLiteral("reason")).toString());
        else if (type == QStringLiteral("event") && evt == QStringLiteral("output"))
            emit output(o.value(QStringLiteral("body")).toObject().value(QStringLiteral("output")).toString());
        else if (type == QStringLiteral("event") && evt == QStringLiteral("terminated"))
            emit terminated();
    }
}
