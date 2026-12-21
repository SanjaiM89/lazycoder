#pragma once
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QUuid>
#include <QVector>

#include "core/paths.h"
#include "core/settings.h"

enum class RoleKind { Lead = 0, Senior = 1, Junior = 2 };

struct Role {
    QString id, name, prompt, modelId, modelLabel, effort;
    RoleKind kind = RoleKind::Junior;
};

inline QString roleKindName(RoleKind k) {
    if (k == RoleKind::Lead) return QStringLiteral("Tech lead");
    if (k == RoleKind::Senior) return QStringLiteral("Senior");
    return QStringLiteral("Junior");
}

inline Role makeRole(const QString& name, RoleKind kind, const QString& prompt) {
    Role r;
    r.id = QUuid::createUuid().toString();
    r.name = name;
    r.kind = kind;
    r.prompt = prompt;
    return r;
}

namespace RoleStore {

// The live AppSettings owned by MainWindow (when available) so role edits
// participate in the normal settings save/load instead of a separate store.
inline lazycoder::AppSettings*& settingsSlot() {
    static lazycoder::AppSettings* settings = nullptr;
    return settings;
}

inline void setSettings(lazycoder::AppSettings* settings) { settingsSlot() = settings; }

inline QJsonArray toJson(const QVector<Role>& roles) {
    QJsonArray arr;
    for (const Role& r : roles) {
        QJsonObject o;
        o[QStringLiteral("id")] = r.id;
        o[QStringLiteral("name")] = r.name;
        o[QStringLiteral("kind")] = static_cast<int>(r.kind);
        o[QStringLiteral("prompt")] = r.prompt;
        o[QStringLiteral("modelId")] = r.modelId;
        o[QStringLiteral("modelLabel")] = r.modelLabel;
        o[QStringLiteral("effort")] = r.effort;
        arr.append(o);
    }
    return arr;
}

inline QVector<Role> fromJson(const QJsonArray& arr) {
    QVector<Role> roles;
    for (const auto& value : arr) {
        const QJsonObject o = value.toObject();
        Role r;
        r.id = o.value(QStringLiteral("id")).toString();
        r.name = o.value(QStringLiteral("name")).toString();
        r.kind = static_cast<RoleKind>(o.value(QStringLiteral("kind")).toInt(2));
        r.prompt = o.value(QStringLiteral("prompt")).toString();
        r.modelId = o.value(QStringLiteral("modelId")).toString();
        r.modelLabel = o.value(QStringLiteral("modelLabel")).toString();
        r.effort = o.value(QStringLiteral("effort")).toString();
        roles.append(r);
    }
    return roles;
}

inline QVector<Role> defaults() {
    const QString junior =
        QStringLiteral("You are a junior engineer. Do only the ticket you are given. "
                       "Edit only the listed files. Run the check command before you say you are done. "
                       "If something is unclear, ask the senior.");
    return {
        makeRole(QStringLiteral("Tech lead"), RoleKind::Lead,
                 QStringLiteral("You are the tech lead. Split the project into small tickets. Each ticket "
                                "has a goal, a file list, a check command and its dependencies. Do the final check.")),
        makeRole(QStringLiteral("Senior"), RoleKind::Senior,
                 QStringLiteral("You are a senior engineer. Review each diff against its ticket. Reject with "
                                "specific fixes. Take over a ticket after two failed attempts.")),
        makeRole(QStringLiteral("Junior A"), RoleKind::Junior, junior),
        makeRole(QStringLiteral("Junior B"), RoleKind::Junior, junior),
    };
}

inline void save(const QVector<Role>& roles) {
    if (lazycoder::AppSettings* settings = settingsSlot()) {
        settings->teamRoles = toJson(roles);
        settings->save(lazycoder::paths::settingsFile());
        return;
    }
    lazycoder::AppSettings settings = lazycoder::AppSettings::load(lazycoder::paths::settingsFile());
    settings.teamRoles = toJson(roles);
    settings.save(lazycoder::paths::settingsFile());
}

inline QVector<Role> load() {
    const lazycoder::AppSettings settings =
        settingsSlot() ? *settingsSlot() : lazycoder::AppSettings::load(lazycoder::paths::settingsFile());
    const QVector<Role> roles = fromJson(settings.teamRoles);
    return roles.isEmpty() ? defaults() : roles;
}

} // namespace RoleStore

// Empty string means the team is ready.
inline QString teamProblem(const QVector<Role>& roles) {
    int leads = 0, juniors = 0;
    for (const Role& r : roles) {
        if (r.kind == RoleKind::Lead) ++leads;
        if (r.kind == RoleKind::Junior) ++juniors;
        if (r.modelId.isEmpty()) return QStringLiteral("Select a model for ") + r.name + QStringLiteral(".");
    }
    if (leads != 1) return QStringLiteral("The team needs exactly one Tech lead.");
    if (juniors < 1) return QStringLiteral("Add at least one Junior.");
    return QString();
}