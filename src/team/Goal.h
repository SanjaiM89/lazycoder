#pragma once
#include <QJsonObject>
#include <QString>
#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>

namespace lazycoder {
namespace team {

struct GoalSpec {
    QString text;
    QString metricName = QStringLiteral("accuracy");
    double target = 0.99;
    int maxIterations = 10;
    int maxHours = 24;
};

inline QJsonObject goalToJson(const GoalSpec& g) {
    QJsonObject o;
    o[QStringLiteral("text")] = g.text;
    o[QStringLiteral("metricName")] = g.metricName;
    o[QStringLiteral("target")] = g.target;
    o[QStringLiteral("maxIterations")] = g.maxIterations;
    o[QStringLiteral("maxHours")] = g.maxHours;
    return o;
}
inline GoalSpec goalFromJson(const QJsonObject& o) {
    GoalSpec g;
    g.text = o.value(QStringLiteral("text")).toString();
    g.metricName = o.value(QStringLiteral("metricName")).toString(g.metricName);
    g.target = o.value(QStringLiteral("target")).toDouble(g.target);
    g.maxIterations = o.value(QStringLiteral("maxIterations")).toInt(g.maxIterations);
    g.maxHours = o.value(QStringLiteral("maxHours")).toInt(g.maxHours);
    return g;
}
inline bool saveGoal(const QString& path, const GoalSpec& g) {
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    const QByteArray b = QJsonDocument(goalToJson(g)).toJson();
    return f.write(b) == b.size() && f.commit();
}
inline bool loadGoal(const QString& path, GoalSpec* g) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return false;
    *g = goalFromJson(QJsonDocument::fromJson(f.readAll()).object());
    return true;
}


inline bool goalReached(bool allWindowsValid, double best, double target) {
    return allWindowsValid && best >= target;
}
} // namespace team
} // namespace lazycoder
