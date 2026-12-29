#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QString>
#include <QVector>
#include <QRegularExpression>
#include "team/TeamWidgets.h"
#include "team/TeamRoles.h"

namespace lazycoder {
namespace team {

struct PmAction {
    QString type;
    QJsonObject payload;
};

inline QStringList jsonStringList(const QJsonValue& value) {
    QStringList out;
    if (value.isArray()) {
        for (const QJsonValue& v : value.toArray()) if (!v.toString().trimmed().isEmpty()) out.append(v.toString().trimmed());
    } else if (value.isString()) {
        for (const QString& part : value.toString().split(QLatin1Char(','), Qt::SkipEmptyParts))
            if (!part.trimmed().isEmpty()) out.append(part.trimmed());
    }
    return out;
}

inline QString stripJsonComments(const QString& in) {
    QString out;
    bool inStr = false;
    bool esc = false;
    for (int i = 0; i < in.size(); ++i) {
        QChar c = in.at(i);
        if (inStr) {
            out.append(c);
            if (esc) esc = false;
            else if (c == QLatin1Char('\\')) esc = true;
            else if (c == QLatin1Char('"')) inStr = false;
            continue;
        }
        if (c == QLatin1Char('"')) { inStr = true; out.append(c); continue; }
        if (c == QLatin1Char('/') && i + 1 < in.size() && in.at(i + 1) == QLatin1Char('/')) {
            while (i < in.size() && in.at(i) != QLatin1Char('\n')) ++i;
            continue;
        }
        out.append(c);
    }
    return out;
}

inline QString stripTrailingCommas(const QString& in) {
    QString out = in;
    // Remove commas before } or ]
    for (int i = 0; i < out.size();) {
        if (out.at(i) == QLatin1Char(',')) {
            int j = i + 1;
            while (j < out.size() && out.at(j).isSpace()) ++j;
            if (j < out.size() && (out.at(j) == QLatin1Char('}') || out.at(j) == QLatin1Char(']'))) {
                out.remove(i, 1);
                continue;
            }
        }
        ++i;
    }
    return out;
}

// Extract first balanced {...} after "ACTIONS:" (case-insensitive).
// Returns empty string on failure.
inline QString extractActionsBlock(const QString& reply) {
    int idx = reply.toLower().indexOf(QStringLiteral("actions:"));
    if (idx < 0) idx = 0;
    int start = reply.indexOf(QLatin1Char('{'), idx);
    if (start < 0) return QString();
    int depth = 0;
    bool inStr = false;
    bool esc = false;
    for (int i = start; i < reply.size(); ++i) {
        QChar c = reply.at(i);
        if (inStr) {
            if (esc) esc = false;
            else if (c == QLatin1Char('\\')) esc = true;
            else if (c == QLatin1Char('"')) inStr = false;
            continue;
        }
        if (c == QLatin1Char('"')) { inStr = true; continue; }
        if (c == QLatin1Char('{')) ++depth;
        else if (c == QLatin1Char('}')) {
            --depth;
            if (depth == 0) return reply.mid(start, i - start + 1);
        }
    }
    return QString();
}

inline bool parseActions(const QString& reply, QVector<PmAction>* out, QString* error) {
    if (out) out->clear();
    QString block = extractActionsBlock(reply);
    if (block.isEmpty()) { if (error) *error = QStringLiteral("no ACTIONS block"); return false; }
    block = stripJsonComments(block);
    block = stripTrailingCommas(block);
    // strip fences not needed; JSON parser handles
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(block.toUtf8(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error) *error = pe.errorString();
        return false;
    }
    const QJsonArray arr = doc.object().value(QStringLiteral("actions")).toArray();
    for (const QJsonValue& v : arr) {
        if (!v.isObject()) continue;
        PmAction a;
        a.type = v.toObject().value(QStringLiteral("type")).toString();
        a.payload = v.toObject();
        if (out) out->append(a);
    }
    return true;
}

inline bool validatePmAction(const PmAction& a, QString* error = nullptr) {
    const QJsonObject p = a.payload;
    auto fail = [&](const QString& msg){ if (error) *error = msg; return false; };
    if (a.type == QStringLiteral("set_goal")) {
        if (!p.value(QStringLiteral("goal")).isObject()) return fail(QStringLiteral("missing goal"));
    } else if (a.type == QStringLiteral("create_role")) {
        const QJsonObject r = p.value(QStringLiteral("role")).toObject();
        if (r.isEmpty()) return fail(QStringLiteral("missing role"));
        if (!r.contains(QStringLiteral("id")) || !r.contains(QStringLiteral("name")) || !r.contains(QStringLiteral("kind")) || !r.contains(QStringLiteral("systemPrompt")))
            return fail(QStringLiteral("role fields"));
    } else if (a.type == QStringLiteral("update_role_prompt")) {
        if (!p.contains(QStringLiteral("roleId")) || !p.contains(QStringLiteral("systemPrompt"))) return fail(QStringLiteral("fields"));
    } else if (a.type == QStringLiteral("retire_role")) {
        if (!p.contains(QStringLiteral("roleId"))) return fail(QStringLiteral("roleId"));
    } else if (a.type == QStringLiteral("create_task")) {
        const QJsonObject t = p.value(QStringLiteral("task")).toObject();
        if (t.isEmpty()) return fail(QStringLiteral("missing task"));
        if (!t.contains(QStringLiteral("title")) || !t.contains(QStringLiteral("assignee")) || !t.contains(QStringLiteral("reviewer")))
            return fail(QStringLiteral("task fields"));
    } else if (a.type == QStringLiteral("reassign_task")) {
        if (!p.contains(QStringLiteral("taskId")) || !p.contains(QStringLiteral("assignee")) || !p.contains(QStringLiteral("reviewer")))
            return fail(QStringLiteral("fields"));
    } else if (a.type == QStringLiteral("force_approve")) {
        if (!p.contains(QStringLiteral("taskId")) || !p.contains(QStringLiteral("reason"))) return fail(QStringLiteral("fields"));
    } else if (a.type == QStringLiteral("lock_evaluator")) {
        if (!p.value(QStringLiteral("paths")).isArray()) return fail(QStringLiteral("paths"));
    } else if (a.type == QStringLiteral("pin_note")) {
        const QString key = p.value(QStringLiteral("key")).toString();
        if (key != QStringLiteral("goal") && key != QStringLiteral("best") && key != QStringLiteral("failed")) return fail(QStringLiteral("key"));
        if (!p.contains(QStringLiteral("text"))) return fail(QStringLiteral("text"));
    } else if (a.type == QStringLiteral("ask_user")) {
        if (!p.contains(QStringLiteral("question"))) return fail(QStringLiteral("question"));
    } else if (a.type == QStringLiteral("finish")) {
        if (!p.contains(QStringLiteral("summary"))) return fail(QStringLiteral("summary"));
    } else {
        return fail(QStringLiteral("unknown type"));
    }
    return true;
}

inline bool executePmAction(const PmAction& a, QVector<Ticket>* tickets, QVector<Role>* roles, QHash<QString,QString>* notes,
                            QString* userQuestion, bool* finished, bool evaluatorSuccess, QString* error) {
    auto fail = [&](const QString& msg){ if (error) *error = msg; return false; };
    if (a.type == QStringLiteral("create_task")) {
        const QJsonObject t = a.payload.value(QStringLiteral("task")).toObject();
        Ticket ticket;
        ticket.id = QStringLiteral("T%1").arg(tickets ? tickets->size() + 1 : 1);
        ticket.title = t.value(QStringLiteral("title")).toString();
        ticket.roleId = t.value(QStringLiteral("assignee")).toString();
        ticket.reviewerRoleId = t.value(QStringLiteral("reviewer")).toString();
        ticket.goal = t.value(QStringLiteral("description")).toString(t.value(QStringLiteral("goal")).toString(ticket.title));
        if (t.contains(QStringLiteral("check"))) ticket.check = t.value(QStringLiteral("check")).toString();
        if (t.contains(QStringLiteral("files"))) ticket.files = jsonStringList(t.value(QStringLiteral("files")));
        if (t.contains(QStringLiteral("dependencies"))) ticket.dependencies = jsonStringList(t.value(QStringLiteral("dependencies")));
        ticket.status = TicketStatus::Waiting;
        ticket.activity = QStringLiteral("Waiting to start");
        ticket.owner = ticket.roleId;
        if (ticket.roleId == ticket.reviewerRoleId) return fail(QStringLiteral("reviewer must differ"));
        if (tickets) tickets->append(ticket);
        return true;
    }

    if (a.type == QStringLiteral("create_role")) {
        const QJsonObject ro = a.payload.value(QStringLiteral("role")).toObject();
        const QString id = ro.value(QStringLiteral("id")).toString();
        // id format
        static const QRegularExpression re(QStringLiteral("^[a-z0-9-]+$"));
        if (!re.match(id).hasMatch()) return fail(QStringLiteral("invalid id"));
        const QString name = ro.value(QStringLiteral("name")).toString();
        for (const Role& r : *roles) {
            if (r.id == id) return fail(QStringLiteral("duplicate id"));
            if (r.name.compare(name, Qt::CaseInsensitive) == 0) return fail(QStringLiteral("duplicate name"));
        }
        int activeCount = 0;
        for (const Role& r : *roles)
            if (r.active && r.parentId.trimmed().isEmpty()) ++activeCount;
        if (activeCount >= 6) return fail(QStringLiteral("role limit"));
        const QString prompt = ro.value(QStringLiteral("systemPrompt")).toString();
        if (prompt.size() > 1200) return fail(QStringLiteral("prompt too long"));
        Role nr;
        nr.id = id;
        nr.name = name;
        const QString kind = ro.value(QStringLiteral("kind")).toString();
        if (kind == QStringLiteral("reviewer")) nr.kind = RoleKind::Senior;
        else if (kind == QStringLiteral("manager")) nr.kind = RoleKind::Manager;
        else if (kind == QStringLiteral("lead")) nr.kind = RoleKind::Lead;
        else nr.kind = RoleKind::Junior;
        nr.prompt = prompt;
        nr.modelId = ro.value(QStringLiteral("model")).toString();
        if (nr.modelId == QStringLiteral("inherit")) nr.modelId.clear();
        nr.createdBy = ro.value(QStringLiteral("createdBy")).toString(QStringLiteral("pm"));
        nr.active = true;
        if (roles) roles->append(nr);
        return true;
    }
    if (a.type == QStringLiteral("update_role_prompt")) {
        const QString id = a.payload.value(QStringLiteral("roleId")).toString();
        const QString prompt = a.payload.value(QStringLiteral("systemPrompt")).toString();
        if (prompt.size() > 1200) return fail(QStringLiteral("prompt too long"));
        if (!roles) return fail(QStringLiteral("no roles"));
        for (Role& r : *roles) {
            if (r.id == id) { r.prompt = prompt; return true; }
        }
        return fail(QStringLiteral("role not found"));
    }
    if (a.type == QStringLiteral("retire_role")) {
        const QString id = a.payload.value(QStringLiteral("roleId")).toString();
        if (!roles) return fail(QStringLiteral("no roles"));
        // keep at least one active reviewer
        int activeReviewers = 0;
        for (const Role& r : *roles) if (r.active && r.kind == RoleKind::Senior) ++activeReviewers;
        Role* target = nullptr;
        for (Role& r : *roles) if (r.id == id) target = &r;
        if (!target) return fail(QStringLiteral("role not found"));
        if (target->kind == RoleKind::Senior && target->active && activeReviewers <= 1) return fail(QStringLiteral("last reviewer"));
        target->active = false;
        return true;
    }
    if (a.type == QStringLiteral("reassign_task")) {
        const QString id = a.payload.value(QStringLiteral("taskId")).toString();
        if (!tickets) return fail(QStringLiteral("no tickets"));
        for (Ticket& t : *tickets) {
            if (t.id == id) {
                t.roleId = a.payload.value(QStringLiteral("assignee")).toString();
                t.reviewerRoleId = a.payload.value(QStringLiteral("reviewer")).toString();
                if (t.roleId == t.reviewerRoleId) return fail(QStringLiteral("reviewer must differ"));
                return true;
            }
        }
        return fail(QStringLiteral("task not found"));
    }
    if (a.type == QStringLiteral("force_approve")) {
        const QString id = a.payload.value(QStringLiteral("taskId")).toString();
        if (!tickets) return fail(QStringLiteral("no tickets"));
        for (Ticket& t : *tickets) {
            if (t.id == id) { t.status = TicketStatus::Done; return true; }
        }
        return fail(QStringLiteral("task not found"));
    }
    if (a.type == QStringLiteral("ask_user")) {
        if (userQuestion) *userQuestion = a.payload.value(QStringLiteral("question")).toString();
        return true;
    }
    if (a.type == QStringLiteral("pin_note")) {
        if (notes) notes->insert(a.payload.value(QStringLiteral("key")).toString(),
                                 a.payload.value(QStringLiteral("text")).toString());
        return true;
    }
    if (a.type == QStringLiteral("finish")) {
        if (!evaluatorSuccess) return fail(QStringLiteral("Only the evaluator can end the loop."));
        if (finished) *finished = true;
        return true;
    }
    // other types are accepted as no-op for now
    return true;
}
} // namespace team
} // namespace lazycoder
