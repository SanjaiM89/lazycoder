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

// One message/card in the shared team chat feed. Chat events keep user
// @mentions, bot replies, bot-to-bot messages, generated UI cards and system
// notices in one chronological stream shared by every teammate.
struct TeamChatEvent {
    QString id, kind; // user | bot | genui | system | bot-created
    QString senderRoleId, senderName, targetRoleId, replyToId;
    QString text;
    QString channel = QStringLiteral("general");
    qint64 timestamp = 0;
    QJsonObject data;
};

inline QJsonObject teamChatEventToJson(const TeamChatEvent& e) {
    QJsonObject o;
    o[QStringLiteral("id")] = e.id;
    o[QStringLiteral("kind")] = e.kind;
    o[QStringLiteral("senderRoleId")] = e.senderRoleId;
    o[QStringLiteral("senderName")] = e.senderName;
    o[QStringLiteral("targetRoleId")] = e.targetRoleId;
    o[QStringLiteral("replyToId")] = e.replyToId;
    o[QStringLiteral("text")] = e.text;
    o[QStringLiteral("channel")] = e.channel;
    o[QStringLiteral("timestamp")] = double(e.timestamp);
    o[QStringLiteral("data")] = e.data;
    return o;
}

inline TeamChatEvent teamChatEventFromJson(const QJsonObject& o) {
    TeamChatEvent e;
    e.id = o.value(QStringLiteral("id")).toString();
    e.kind = o.value(QStringLiteral("kind")).toString();
    e.senderRoleId = o.value(QStringLiteral("senderRoleId")).toString();
    e.senderName = o.value(QStringLiteral("senderName")).toString();
    e.targetRoleId = o.value(QStringLiteral("targetRoleId")).toString();
    e.replyToId = o.value(QStringLiteral("replyToId")).toString();
    e.text = o.value(QStringLiteral("text")).toString();
    e.channel = o.value(QStringLiteral("channel")).toString(QStringLiteral("general"));
    e.timestamp = qint64(o.value(QStringLiteral("timestamp")).toDouble());
    e.data = o.value(QStringLiteral("data")).toObject();
    return e;
}

// A team workspace: a named folder plus the prompt that started it, the
// per-role chat sessions in the shared conversation store, and the ticket
// board state. Persisted in team-projects.json next to settings.json.
struct TeamProject {
    QString id, name, folder, prompt;
    int stage = 0; // 0 planned, 1 running, 2 paused, 3 finished
    QHash<QString, QString> roleSessions; // roleId -> sessionId
    QVector<Ticket> tickets;
    QStringList activityLog; // hand-offs / state changes shown in the board feed
    // Autonomous execution state (Parts B/C).
    QString goal;
    QStringList acceptanceChecks;
    QStringList lockedChecks;
    bool checksApproved = false;
    int iteration = 0;
    int maxIterations = 20; // 0 = unlimited
    double costCapUsd = 0;  // 0 = unlimited
    int timeCapMinutes = 0; // 0 = unlimited
    int noImproveIterations = 0;
    QString stopReason;
    QString waitingReason;
    QDateTime startedAt;
    int maxConcurrency = 1;
    QStringList checkResults; // chronological acceptance-check outputs
    QStringList timeline;     // assignments/handoffs/reviews/iterations
    int lastCheckPassCount = -1;
    int lastCheckTotal = 0;
    QVector<TeamChatEvent> chatEvents;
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
    o[QStringLiteral("files")] = QJsonArray::fromStringList(t.files);
    o[QStringLiteral("dependencies")] = QJsonArray::fromStringList(t.dependencies);
    o[QStringLiteral("checkOutput")] = t.checkOutput;
    o[QStringLiteral("checkPassed")] = t.checkPassed;
    o[QStringLiteral("nudges")] = t.nudges;
    o[QStringLiteral("verdictJson")] = t.verdictJson;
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
    for (const QJsonValue& v : o.value(QStringLiteral("files")).toArray()) t.files.append(v.toString());
    for (const QJsonValue& v : o.value(QStringLiteral("dependencies")).toArray()) t.dependencies.append(v.toString());
    t.checkOutput = o.value(QStringLiteral("checkOutput")).toString();
    t.checkPassed = o.value(QStringLiteral("checkPassed")).toBool();
    t.nudges = o.value(QStringLiteral("nudges")).toInt();
    t.verdictJson = o.value(QStringLiteral("verdictJson")).toString();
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
    o[QStringLiteral("goal")] = p.goal;
    o[QStringLiteral("acceptanceChecks")] = QJsonArray::fromStringList(p.acceptanceChecks);
    o[QStringLiteral("lockedChecks")] = QJsonArray::fromStringList(p.lockedChecks);
    o[QStringLiteral("checksApproved")] = p.checksApproved;
    o[QStringLiteral("iteration")] = p.iteration;
    o[QStringLiteral("maxIterations")] = p.maxIterations;
    o[QStringLiteral("costCapUsd")] = p.costCapUsd;
    o[QStringLiteral("timeCapMinutes")] = p.timeCapMinutes;
    o[QStringLiteral("noImproveIterations")] = p.noImproveIterations;
    o[QStringLiteral("stopReason")] = p.stopReason;
    o[QStringLiteral("waitingReason")] = p.waitingReason;
    o[QStringLiteral("startedAt")] = p.startedAt.isValid() ? p.startedAt.toString(Qt::ISODateWithMs) : QString();
    o[QStringLiteral("maxConcurrency")] = p.maxConcurrency;
    o[QStringLiteral("checkResults")] = QJsonArray::fromStringList(p.checkResults);
    o[QStringLiteral("timeline")] = QJsonArray::fromStringList(p.timeline);
    o[QStringLiteral("lastCheckPassCount")] = p.lastCheckPassCount;
    o[QStringLiteral("lastCheckTotal")] = p.lastCheckTotal;
    QJsonArray events;
    for (const TeamChatEvent& e : p.chatEvents) events.append(teamChatEventToJson(e));
    o[QStringLiteral("chatEvents")] = events;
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
    p.goal = o.value(QStringLiteral("goal")).toString();
    for (const QJsonValue& v : o.value(QStringLiteral("acceptanceChecks")).toArray()) p.acceptanceChecks.append(v.toString());
    for (const QJsonValue& v : o.value(QStringLiteral("lockedChecks")).toArray()) p.lockedChecks.append(v.toString());
    p.checksApproved = o.value(QStringLiteral("checksApproved")).toBool();
    p.iteration = o.value(QStringLiteral("iteration")).toInt();
    p.maxIterations = o.contains(QStringLiteral("maxIterations")) ? o.value(QStringLiteral("maxIterations")).toInt() : 20;
    p.costCapUsd = o.value(QStringLiteral("costCapUsd")).toDouble();
    p.timeCapMinutes = o.value(QStringLiteral("timeCapMinutes")).toInt();
    p.noImproveIterations = o.value(QStringLiteral("noImproveIterations")).toInt();
    p.stopReason = o.value(QStringLiteral("stopReason")).toString();
    p.waitingReason = o.value(QStringLiteral("waitingReason")).toString();
    p.startedAt = QDateTime::fromString(o.value(QStringLiteral("startedAt")).toString(), Qt::ISODateWithMs);
    p.maxConcurrency = qBound(1, o.value(QStringLiteral("maxConcurrency")).toInt(1), 3);
    for (const QJsonValue& v : o.value(QStringLiteral("checkResults")).toArray()) p.checkResults.append(v.toString());
    for (const QJsonValue& v : o.value(QStringLiteral("timeline")).toArray()) p.timeline.append(v.toString());
    p.lastCheckPassCount = o.value(QStringLiteral("lastCheckPassCount")).toInt(-1);
    p.lastCheckTotal = o.value(QStringLiteral("lastCheckTotal")).toInt(0);
    for (const QJsonValue& v : o.value(QStringLiteral("chatEvents")).toArray())
        p.chatEvents.append(teamChatEventFromJson(v.toObject()));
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
