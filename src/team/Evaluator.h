#pragma once
#include <QJsonObject>
#include <QProcess>
#include <QEventLoop>
#include <QTimer>
#include <QString>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>

namespace lazycoder {
namespace team {

struct EvalResult {
    bool valid = false;
    double metric = 0.0;
    int nSamples = 0;
    QString window;
    QJsonObject checks;
    QString error;
};

inline EvalResult runEvaluator(const QString& command, int timeoutMs = 30000) {
    EvalResult r;
    QProcess proc;
    QEventLoop loop;
    QObject::connect(&proc, &QProcess::finished, &loop, &QEventLoop::quit);
    QTimer timer; timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    proc.start(QStringLiteral("/bin/sh"), QStringList{QStringLiteral("-c"), command});
    timer.start(timeoutMs);
    loop.exec();
    if (timer.isActive()) timer.stop();
    else { proc.kill(); proc.waitForFinished(); r.error = QStringLiteral("timeout"); return r; }
    const QByteArray out = proc.readAllStandardOutput().trimmed();
    const QJsonDocument doc = QJsonDocument::fromJson(out);
    if (!doc.isObject()) { r.error = QStringLiteral("not json"); return r; }
    const QJsonObject o = doc.object();
    if (!o.contains(QStringLiteral("metric"))) { r.error = QStringLiteral("no metric"); return r; }
    r.metric = o.value(QStringLiteral("metric")).toDouble();
    r.nSamples = o.value(QStringLiteral("nSamples")).toInt();
    r.window = o.value(QStringLiteral("window")).toString();
    r.checks = o.value(QStringLiteral("checks")).toObject();
    if (r.nSamples <= 0) { r.error = QStringLiteral("bad nSamples"); return r; }
    r.valid = true;
    return r;
}


inline QString sha256File(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return QString();
    QCryptographicHash h(QCryptographicHash::Sha256);
    h.addData(&f);
    return QString::fromLatin1(h.result().toHex());
}
inline bool verifyEvaluatorLock(const QString& path, const QString& expectedHash) {
    return sha256File(path) == expectedHash && !expectedHash.isEmpty();
}
} // namespace team
} // namespace lazycoder
