#pragma once
#include <QDir>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QString>
#include <QVector>

#include "TeamRoles.h"
#include "TeamWidgets.h"
#include "core/paths.h"

// A team workspace: a named folder plus the prompt that started it, the
// per-role chat sessions in the shared conversation store, and the ticket
// board state. Persisted in team-projects.json next to settings.json.
struct TeamProject {
    QString id, name, folder, prompt;
    int stage = 0; // 0 planned, 1 running, 2 paused, 3 finished
    QHash<QString, QString> roleSessions; // roleId -> sessionId
    QVector<Ticket> tickets;
    QStringList activityLog; // hand-offs / state changes shown in the board feed
};

inline QJsonObject teamTicketToJson(const Ticket& t) {
    QJsonObject o;
    o[QStringLiteral("id")] = t.id;
    o[QStringLiteral("title")] = t.title;
    o[QStringLiteral("owner")] = t.owner;
    o[QStringLiteral("roleId")] = t.roleId;
    o[QStringLiteral("reviewerRoleId")] = t.reviewerRoleId;
    o[QStringLiteral("goal")] = t.goal;
    o[QStringLiteral("check")] = t.check;
    o[QStringLiteral("activity")] = t.activity;
    o[QStringLiteral("diff")] = t.diff;
    o[QStringLiteral("feedback")] = t.feedback;
    o[QStringLiteral("summary")] = t.summary;
    o[QStringLiteral("attempts")] = t.attempts;
    o[QStringLiteral("waitingOn")] = t.waitingOn;
    o[QStringLiteral("blockedReason")] = t.blockedReason;
    o[QStringLiteral("createdAt")] = t.createdAt.isValid() ? t.createdAt.toString(Qt::ISODateWithMs) : QString();
    o[QStringLiteral("updatedAt")] = t.updatedAt.isValid() ? t.updatedAt.toString(Qt::ISODateWithMs) : QString();
    o[QStringLiteral("lastOutputAt")] = t.lastOutputAt.isValid() ? t.lastOutputAt.toString(Qt::ISODateWithMs) : QString();
    o[QStringLiteral("status")] = static_cast<int>(t.status);
    return o;
}

inline Ticket teamTicketFromJson(const QJsonObject& o) {
    Ticket t;
    t.id = o.value(QStringLiteral("id")).toString();
    t.title = o.value(QStringLiteral("title")).toString();
    t.owner = o.value(QStringLiteral("owner")).toString();
    t.roleId = o.value(QStringLiteral("roleId")).toString();
    t.reviewerRoleId = o.value(QStringLiteral("reviewerRoleId")).toString();
    t.goal = o.value(QStringLiteral("goal")).toString();
    t.check = o.value(QStringLiteral("check")).toString();
    t.activity = o.value(QStringLiteral("activity")).toString();
    t.diff = o.value(QStringLiteral("diff")).toString();
    t.feedback = o.value(QStringLiteral("feedback")).toString();
    t.summary = o.value(QStringLiteral("summary")).toString();
    t.attempts = o.value(QStringLiteral("attempts")).toInt();
    t.waitingOn = o.value(QStringLiteral("waitingOn")).toString();
    t.blockedReason = o.value(QStringLiteral("blockedReason")).toString();
    t.createdAt = QDateTime::fromString(o.value(QStringLiteral("createdAt")).toString(), Qt::ISODateWithMs);
    t.updatedAt = QDateTime::fromString(o.value(QStringLiteral("updatedAt")).toString(), Qt::ISODateWithMs);
    t.lastOutputAt = QDateTime::fromString(o.value(QStringLiteral("lastOutputAt")).toString(), Qt::ISODateWithMs);
    t.status = static_cast<TicketStatus>(o.value(QStringLiteral("status")).toInt());
    return t;
}

inline QJsonObject teamProjectToJson(const TeamProject& p) {
    QJsonObject o;
    o[QStringLiteral("id")] = p.id;
    o[QStringLiteral("name")] = p.name;
    o[QStringLiteral("folder")] = p.folder;
    o[QStringLiteral("prompt")] = p.prompt;
    o[QStringLiteral("stage")] = p.stage;
    QJsonObject sessions;
    for (auto it = p.roleSessions.constBegin(); it != p.roleSessions.constEnd(); ++it)
        sessions[it.key()] = it.value();
    o[QStringLiteral("roleSessions")] = sessions;
    QJsonArray tickets;
    for (const Ticket& t : p.tickets) tickets.append(teamTicketToJson(t));
    o[QStringLiteral("tickets")] = tickets;
    QJsonArray activity;
    for (const QString& line : p.activityLog) activity.append(line);
    o[QStringLiteral("activityLog")] = activity;
    return o;
}

inline TeamProject teamProjectFromJson(const QJsonObject& o) {
    TeamProject p;
    p.id = o.value(QStringLiteral("id")).toString();
    p.name = o.value(QStringLiteral("name")).toString();
    p.folder = o.value(QStringLiteral("folder")).toString();
    p.prompt = o.value(QStringLiteral("prompt")).toString();
    p.stage = o.value(QStringLiteral("stage")).toInt();
    const QJsonObject sessions = o.value(QStringLiteral("roleSessions")).toObject();
    for (auto it = sessions.constBegin(); it != sessions.constEnd(); ++it)
        p.roleSessions.insert(it.key(), it.value().toString());
    for (const QJsonValue& v : o.value(QStringLiteral("tickets")).toArray()) {
        Ticket t = teamTicketFromJson(v.toObject());
        if (t.waitingOn == t.roleId) t.waitingOn.clear();
        p.tickets.append(t);
    }
    for (const QJsonValue& v : o.value(QStringLiteral("activityLog")).toArray())
        p.activityLog.append(v.toString());
    return p;
}

namespace TeamProjectStore {

inline QString filePath() { return lazycoder::paths::userDataDir() + QStringLiteral("/team-projects.json"); }

inline QVector<TeamProject> load() {
    QVector<TeamProject> projects;
    QFile file(filePath());
    if (!file.open(QIODevice::ReadOnly)) return projects;
    const QJsonArray arr =
        QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("projects")).toArray();
    for (const QJsonValue& v : arr) projects.append(teamProjectFromJson(v.toObject()));
    return projects;
}

inline bool save(const QVector<TeamProject>& projects) {
    QDir().mkpath(lazycoder::paths::userDataDir());
    QJsonArray arr;
    for (const TeamProject& p : projects) arr.append(teamProjectToJson(p));
    QSaveFile out(filePath());
    if (!out.open(QIODevice::WriteOnly)) return false;
    const QByteArray bytes =
        QJsonDocument(QJsonObject{{QStringLiteral("projects"), arr}}).toJson(QJsonDocument::Indented);
    return out.write(bytes) == bytes.size() && out.commit();
}

} // namespace TeamProjectStore
