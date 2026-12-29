// Declarative generative UI protocol for Team Mode chat. AI replies and
// render_ui tool calls carry a small JSON spec; the chat workspace renders it
// as native cards (board, project-status, stats, table, list, timeline, chart)
// inside the conversation instead of opening a separate board page.
#pragma once

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QPair>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QVector>

#include "TeamProjects.h"
#include "TeamWidgets.h"

struct GenUiAction {
    QString label, action, target, tone;
};

struct GenUiItem {
    QString title, subtitle, value, status, badge, detail, icon;
    QVector<QPair<QString, QString>> fields;
    QVector<GenUiAction> actions;
    QJsonObject raw;
};

struct GenUiSpec {
    bool valid = false;
    QString type = QStringLiteral("card");
    QString title, subtitle, body, icon, tone;
    QVector<GenUiItem> items;
    QStringList columns;
    QVector<QStringList> rows;
    QVector<GenUiAction> actions;
    QJsonObject raw;
};

inline QString genUiFirstString(const QJsonObject& obj, std::initializer_list<const char*> keys)
{
    for (const char* key : keys) {
        const QString value = obj.value(QString::fromLatin1(key)).toString().trimmed();
        if (!value.isEmpty()) return value;
    }
    return QString();
}

inline GenUiAction genUiParseAction(const QJsonValue& value)
{
    GenUiAction a;
    if (value.isString()) {
        a.label = value.toString().trimmed();
        return a;
    }
    const QJsonObject o = value.toObject();
    a.label = genUiFirstString(o, {"label", "text", "title"});
    a.action = genUiFirstString(o, {"action", "type", "command"});
    a.target = genUiFirstString(o, {"target", "id", "value"});
    a.tone = genUiFirstString(o, {"tone", "style", "kind"});
    return a;
}

inline GenUiItem genUiParseItem(const QJsonValue& value)
{
    GenUiItem item;
    if (value.isString()) {
        item.title = value.toString().trimmed();
        return item;
    }
    const QJsonObject o = value.toObject();
    item.raw = o;
    item.title = genUiFirstString(o, {"title", "name", "label", "heading"});
    item.subtitle = genUiFirstString(o, {"subtitle", "description", "summary", "caption"});
    item.value = genUiFirstString(o, {"value", "metric", "number", "text"});
    item.status = genUiFirstString(o, {"status", "state"});
    item.badge = genUiFirstString(o, {"badge", "id", "tag", "kicker"});
    item.detail = genUiFirstString(o, {"detail", "body", "content", "message"});
    item.icon = genUiFirstString(o, {"icon", "glyph"});
    const QJsonValue fieldsValue = o.value(QStringLiteral("fields"));
    if (fieldsValue.isObject()) {
        const QJsonObject fields = fieldsValue.toObject();
        for (auto it = fields.constBegin(); it != fields.constEnd(); ++it) {
            QString text;
            if (it.value().isString()) text = it.value().toString();
            else if (it.value().isDouble()) text = QString::number(it.value().toDouble());
            else if (it.value().isBool()) text = it.value().toBool() ? QStringLiteral("yes") : QStringLiteral("no");
            if (!text.trimmed().isEmpty()) item.fields.append({it.key(), text.trimmed()});
        }
    } else if (fieldsValue.isArray()) {
        for (const QJsonValue& f : fieldsValue.toArray()) {
            const QJsonObject fo = f.toObject();
            const QString label = genUiFirstString(fo, {"label", "name", "key"});
            const QString text = genUiFirstString(fo, {"value", "text"});
            if (!label.isEmpty() || !text.isEmpty()) item.fields.append({label, text});
        }
    }
    for (const QJsonValue& a : o.value(QStringLiteral("actions")).toArray())
        item.actions.append(genUiParseAction(a));
    return item;
}

inline GenUiSpec parseGenUiSpec(QJsonObject root)
{
    GenUiSpec spec;
    if (root.isEmpty()) return spec;
    if (root.value(QStringLiteral("ui")).isObject()) {
        const QJsonObject nested = root.value(QStringLiteral("ui")).toObject();
        if (!nested.isEmpty()) root = nested;
    } else if (root.value(QStringLiteral("spec")).isObject()) {
        const QJsonObject nested = root.value(QStringLiteral("spec")).toObject();
        if (!nested.isEmpty()) root = nested;
    }
    spec.raw = root;
    spec.type = genUiFirstString(root, {"type", "kind", "component", "layout"}).toLower();
    if (spec.type == QStringLiteral("kanban") || spec.type == QStringLiteral("tickets")
        || spec.type == QStringLiteral("board-view"))
        spec.type = QStringLiteral("board");
    else if (spec.type == QStringLiteral("projects") || spec.type == QStringLiteral("project-status"))
        spec.type = QStringLiteral("project-status");
    else if (spec.type == QStringLiteral("metrics") || spec.type == QStringLiteral("kpi"))
        spec.type = QStringLiteral("stats");
    else if (spec.type == QStringLiteral("bars") || spec.type == QStringLiteral("graph"))
        spec.type = QStringLiteral("chart");
    else if (spec.type == QStringLiteral("status"))
        spec.type = QStringLiteral("card");
    if (spec.type.isEmpty()) {
        if (!root.value(QStringLiteral("rows")).toArray().isEmpty()) spec.type = QStringLiteral("table");
        else if (root.value(QStringLiteral("items")).toArray().isEmpty()) spec.type = QStringLiteral("card");
        else spec.type = QStringLiteral("list");
    }
    spec.title = genUiFirstString(root, {"title", "heading", "name"});
    spec.subtitle = genUiFirstString(root, {"subtitle", "description", "summary"});
    spec.body = genUiFirstString(root, {"body", "content", "text", "message"});
    spec.icon = genUiFirstString(root, {"icon", "glyph"});
    spec.tone = genUiFirstString(root, {"tone", "accent"});

    for (const QJsonValue& c : root.value(QStringLiteral("columns")).toArray()) {
        if (c.isString()) spec.columns.append(c.toString().trimmed());
        else {
            const QJsonObject co = c.toObject();
            spec.columns.append(genUiFirstString(co, {"title", "name", "label", "key"}));
        }
    }
    for (const QJsonValue& r : root.value(QStringLiteral("rows")).toArray()) {
        QStringList cells;
        if (r.isArray()) {
            for (const QJsonValue& cell : r.toArray()) {
                if (cell.isString()) cells.append(cell.toString());
                else if (cell.isDouble()) cells.append(QString::number(cell.toDouble()));
                else cells.append(cell.toVariant().toString());
            }
        } else if (r.isObject()) {
            const QJsonObject ro = r.toObject();
            if (ro.value(QStringLiteral("cells")).isArray()) {
                for (const QJsonValue& cell : ro.value(QStringLiteral("cells")).toArray())
                    cells.append(cell.toString());
            } else if (!spec.columns.isEmpty()) {
                for (const QString& col : spec.columns) cells.append(ro.value(col).toVariant().toString());
            } else {
                for (auto it = ro.constBegin(); it != ro.constEnd(); ++it)
                    cells.append(it.value().toVariant().toString());
            }
        }
        if (!cells.isEmpty()) spec.rows.append(cells);
    }

    QJsonValue itemsValue = root.value(QStringLiteral("items"));
    if (!itemsValue.isArray()) itemsValue = root.value(QStringLiteral("cards"));
    if (!itemsValue.isArray()) itemsValue = root.value(QStringLiteral("entries"));
    if (!itemsValue.isArray()) itemsValue = root.value(QStringLiteral("tickets"));
    if (!itemsValue.isArray()) itemsValue = root.value(QStringLiteral("projects"));
    if (itemsValue.isArray()) {
        for (const QJsonValue& v : itemsValue.toArray()) spec.items.append(genUiParseItem(v));
    }
    for (const QJsonValue& a : root.value(QStringLiteral("actions")).toArray())
        spec.actions.append(genUiParseAction(a));

    static const QStringList known{
        QStringLiteral("card"), QStringLiteral("board"), QStringLiteral("project-status"),
        QStringLiteral("stats"), QStringLiteral("table"), QStringLiteral("list"),
        QStringLiteral("timeline"), QStringLiteral("progress"), QStringLiteral("chart")};
    spec.valid = known.contains(spec.type)
        && (!spec.title.isEmpty() || !spec.subtitle.isEmpty() || !spec.body.isEmpty()
            || !spec.items.isEmpty() || !spec.rows.isEmpty() || !spec.actions.isEmpty());
    return spec;
}

inline bool genUiLooksLikeSpec(const QJsonObject& obj)
{
    if (obj.value(QStringLiteral("tool")).toString() == QStringLiteral("render_ui")) return true;
    if (obj.contains(QStringLiteral("ui")) && obj.value(QStringLiteral("ui")).isObject()) return true;
    if (obj.contains(QStringLiteral("spec")) && obj.value(QStringLiteral("spec")).isObject()) return true;
    static const QStringList types{
        QStringLiteral("card"), QStringLiteral("board"), QStringLiteral("kanban"),
        QStringLiteral("tickets"), QStringLiteral("project-status"), QStringLiteral("projects"),
        QStringLiteral("stats"), QStringLiteral("metrics"), QStringLiteral("table"),
        QStringLiteral("list"), QStringLiteral("timeline"), QStringLiteral("progress"),
        QStringLiteral("chart"), QStringLiteral("bars"), QStringLiteral("status")};
    const QString type = obj.value(QStringLiteral("type")).toString().trimmed().toLower();
    return !type.isEmpty() && types.contains(type);
}

inline QJsonObject genUiActionToJson(const GenUiAction& action)
{
    QJsonObject a;
    if (!action.label.isEmpty()) a[QStringLiteral("label")] = action.label;
    if (!action.action.isEmpty()) a[QStringLiteral("action")] = action.action;
    if (!action.target.isEmpty()) a[QStringLiteral("target")] = action.target;
    if (!action.tone.isEmpty()) a[QStringLiteral("tone")] = action.tone;
    return a;
}

inline QJsonObject genUiItemToJson(const GenUiItem& item)
{
    QJsonObject o = item.raw;
    if (!item.title.isEmpty()) o[QStringLiteral("title")] = item.title;
    if (!item.subtitle.isEmpty()) o[QStringLiteral("subtitle")] = item.subtitle;
    if (!item.value.isEmpty()) o[QStringLiteral("value")] = item.value;
    if (!item.status.isEmpty()) o[QStringLiteral("status")] = item.status;
    if (!item.badge.isEmpty()) o[QStringLiteral("badge")] = item.badge;
    if (!item.detail.isEmpty()) o[QStringLiteral("detail")] = item.detail;
    if (!item.icon.isEmpty()) o[QStringLiteral("icon")] = item.icon;
    if (!item.fields.isEmpty()) {
        QJsonObject fields;
        for (const auto& field : item.fields) fields[field.first] = field.second;
        o[QStringLiteral("fields")] = fields;
    }
    if (!item.actions.isEmpty()) {
        QJsonArray actions;
        for (const GenUiAction& action : item.actions) actions.append(genUiActionToJson(action));
        o[QStringLiteral("actions")] = actions;
    }
    return o;
}

inline QJsonObject genUiSpecToJson(const GenUiSpec& spec)
{
    QJsonObject o = spec.raw;
    o[QStringLiteral("tool")] = QStringLiteral("render_ui");
    if (!o.contains(QStringLiteral("type"))) o[QStringLiteral("type")] = spec.type;
    if (!spec.title.isEmpty()) o[QStringLiteral("title")] = spec.title;
    if (!spec.subtitle.isEmpty() && !o.contains(QStringLiteral("subtitle")))
        o[QStringLiteral("subtitle")] = spec.subtitle;
    if (!spec.body.isEmpty() && !o.contains(QStringLiteral("body")))
        o[QStringLiteral("body")] = spec.body;
    if (!spec.icon.isEmpty() && !o.contains(QStringLiteral("icon")))
        o[QStringLiteral("icon")] = spec.icon;
    if (!spec.tone.isEmpty() && !o.contains(QStringLiteral("tone")))
        o[QStringLiteral("tone")] = spec.tone;
    if (!spec.columns.isEmpty() && !o.contains(QStringLiteral("columns")))
        o[QStringLiteral("columns")] = QJsonArray::fromStringList(spec.columns);
    if (!spec.rows.isEmpty() && !o.contains(QStringLiteral("rows"))) {
        QJsonArray rows;
        for (const QStringList& row : spec.rows) rows.append(QJsonArray::fromStringList(row));
        o[QStringLiteral("rows")] = rows;
    }
    if (!spec.items.isEmpty() && !o.contains(QStringLiteral("items"))) {
        QJsonArray items;
        for (const GenUiItem& item : spec.items) items.append(genUiItemToJson(item));
        o[QStringLiteral("items")] = items;
    }
    if (!spec.actions.isEmpty() && !o.contains(QStringLiteral("actions"))) {
        QJsonArray actions;
        for (const GenUiAction& action : spec.actions) actions.append(genUiActionToJson(action));
        o[QStringLiteral("actions")] = actions;
    }
    return o;
}

// Extracts render_ui fenced blocks from an assistant reply and returns the
// reply text with those blocks removed (so raw JSON isn't shown to the user).
inline QVector<GenUiSpec> parseGenUiFromText(const QString& text, QString* cleanedText = nullptr)
{
    QVector<GenUiSpec> out;
    QString cleaned = text;
    static const QRegularExpression fence(
        QStringLiteral("```(?:[A-Za-z0-9_-]+)?\\s*\\n([\\s\\S]*?)```"));
    QVector<QRegularExpressionMatch> matches;
    for (const QRegularExpressionMatch& match : fence.globalMatch(text)) matches.append(match);
    for (int i = matches.size() - 1; i >= 0; --i) {
        const QRegularExpressionMatch& match = matches.at(i);
        const QJsonDocument doc = QJsonDocument::fromJson(match.captured(1).trimmed().toUtf8());
        if (!doc.isObject()) continue;
        const QJsonObject obj = doc.object();
        if (!genUiLooksLikeSpec(obj)) continue;
        if (obj.value(QStringLiteral("tool")).toString() == QStringLiteral("render_ui")) {
            // Only accept render_ui blocks here; other tool blocks stay untouched.
        }
        GenUiSpec spec = parseGenUiSpec(obj);
        if (!spec.valid) continue;
        out.prepend(spec);
        cleaned.remove(match.capturedStart(), match.capturedLength());
    }
    if (cleanedText) *cleanedText = cleaned.trimmed();
    return out;
}

inline GenUiSpec genUiBoardSpec(const QVector<Ticket>& tickets, const QString& title = QString())
{
    GenUiSpec spec;
    spec.valid = true;
    spec.type = QStringLiteral("board");
    spec.title = title.isEmpty() ? QStringLiteral("Project board") : title;
    int done = 0;
    for (const Ticket& t : tickets)
        if (t.status == TicketStatus::Done) ++done;
    spec.subtitle = QStringLiteral("%1 of %2 tickets done · generated from live project state")
                        .arg(done).arg(tickets.size());
    spec.columns = QStringList{QStringLiteral("Working"), QStringLiteral("Review"),
                               QStringLiteral("Blocked"), QStringLiteral("Waiting"),
                               QStringLiteral("Done")};
    for (const Ticket& t : tickets) {
        GenUiItem item;
        item.title = t.title;
        item.subtitle = t.activity.isEmpty() ? t.owner : t.activity;
        item.badge = t.id;
        item.status = t.status == TicketStatus::Done ? QStringLiteral("Done")
                       : t.status == TicketStatus::Working ? QStringLiteral("Working")
                       : t.status == TicketStatus::Review ? QStringLiteral("Review")
                       : t.status == TicketStatus::Blocked || t.status == TicketStatus::Failed
                           ? QStringLiteral("Blocked")
                           : QStringLiteral("Waiting");
        item.detail = t.goal;
        if (!t.owner.trimmed().isEmpty()) item.fields.append({QStringLiteral("Owner"), t.owner});
        if (!t.check.trimmed().isEmpty())
            item.fields.append({QStringLiteral("Check"), t.checkPassed ? QStringLiteral("✓ ") + t.check
                                                                        : t.check});
        if (t.attempts > 0) item.fields.append({QStringLiteral("Attempts"), QString::number(t.attempts)});
        if (t.status == TicketStatus::Blocked || t.status == TicketStatus::Failed) {
            GenUiAction retry;
            retry.label = QStringLiteral("Retry");
            retry.action = QStringLiteral("retry_ticket");
            retry.target = t.id;
            retry.tone = QStringLiteral("primary");
            item.actions.append(retry);
        }
        if (!t.roleId.isEmpty()) {
            GenUiAction open;
            open.label = QStringLiteral("Open bot");
            open.action = QStringLiteral("open_role");
            open.target = t.roleId;
            item.actions.append(open);
        }
        spec.items.append(item);
    }
    spec.raw = QJsonObject{{QStringLiteral("tool"), QStringLiteral("render_ui")},
                           {QStringLiteral("type"), QStringLiteral("board")},
                           {QStringLiteral("title"), spec.title},
                           {QStringLiteral("subtitle"), spec.subtitle}};
    return spec;
}

inline QString genUiProjectStateText(const TeamProject& p)
{
    if (p.stage == 3) return QStringLiteral("Finished");
    if (p.stage == 2) return QStringLiteral("Paused");
    if (p.stage == 1) return p.stopReason.isEmpty() ? QStringLiteral("Running") : QStringLiteral("Needs attention");
    return QStringLiteral("Planned");
}

inline GenUiSpec genUiProjectStatusSpec(const TeamProject& p, bool current)
{
    GenUiSpec spec;
    spec.valid = true;
    spec.type = QStringLiteral("project-status");
    spec.title = p.name;
    spec.subtitle = p.folder;
    spec.body = p.goal.isEmpty() ? p.prompt : p.goal;
    spec.tone = p.stage == 3 ? QStringLiteral("success")
              : p.stage == 2 ? QStringLiteral("warning")
              : p.stage == 1 ? (p.stopReason.isEmpty() ? QStringLiteral("info")
                                                       : QStringLiteral("danger"))
              : QStringLiteral("neutral");
    int done = 0, working = 0, review = 0, blocked = 0;
    for (const Ticket& t : p.tickets) {
        if (t.status == TicketStatus::Done) ++done;
        else if (t.status == TicketStatus::Working) ++working;
        else if (t.status == TicketStatus::Review) ++review;
        else if (t.status == TicketStatus::Blocked || t.status == TicketStatus::Failed) ++blocked;
    }
    GenUiItem summary;
    summary.title = p.name;
    summary.subtitle = current ? QStringLiteral("Current workspace") : genUiProjectStateText(p);
    summary.status = genUiProjectStateText(p);
    summary.badge = QStringLiteral("%1 / %2 done").arg(done).arg(p.tickets.size());
    summary.detail = p.stopReason.isEmpty() ? p.waitingReason : p.stopReason;
    summary.fields.append({QStringLiteral("Progress"), QStringLiteral("%1 of %2 tickets done").arg(done).arg(p.tickets.size())});
    if (working) summary.fields.append({QStringLiteral("Working"), QString::number(working)});
    if (review) summary.fields.append({QStringLiteral("In review"), QString::number(review)});
    if (blocked) summary.fields.append({QStringLiteral("Blocked"), QString::number(blocked)});
    if (p.iteration > 0) summary.fields.append({QStringLiteral("Iteration"), QString::number(p.iteration)});
    if (!current) {
        GenUiAction open;
        open.label = QStringLiteral("Open project");
        open.action = QStringLiteral("switch_project");
        open.target = p.id;
        open.tone = QStringLiteral("primary");
        summary.actions.append(open);
    } else {
        GenUiAction board;
        board.label = QStringLiteral("Show board in chat");
        board.action = QStringLiteral("show_tickets");
        board.target = p.id;
        summary.actions.append(board);
    }
    spec.items.append(summary);
    return spec;
}

inline GenUiSpec genUiProjectsSpec(const QVector<TeamProject>& projects, const QString& currentId)
{
    GenUiSpec spec;
    spec.valid = true;
    spec.type = QStringLiteral("project-status");
    spec.title = QStringLiteral("Projects");
    spec.subtitle = QStringLiteral("%1 workspace%2 · live status for every project")
                        .arg(projects.size())
                        .arg(projects.size() == 1 ? QString() : QStringLiteral("s"));
    for (const TeamProject& p : projects) {
        const GenUiSpec one = genUiProjectStatusSpec(p, p.id == currentId);
        if (!one.items.isEmpty()) spec.items.append(one.items.first());
    }
    spec.actions = QVector<GenUiAction>{
        GenUiAction{QStringLiteral("New workspace"), QStringLiteral("new_workspace"), QString(), QStringLiteral("primary")}};
    return spec;
}
