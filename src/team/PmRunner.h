#pragma once
#include <QString>
#include <QVector>
#include <QHash>

#include "team/Actions.h"
#include "team/TeamRoles.h"
#include "team/Interfaces.h"

namespace lazycoder {
namespace team {

struct PmRunContext {
    QVector<Ticket>* tickets = nullptr;
    QVector<Role>* roles = nullptr;
    QHash<QString,QString>* notes = nullptr;
    QString* userQuestion = nullptr;
    bool* finished = nullptr;
    bool evaluatorSuccess = false;
};

// Runs one PM turn. Returns the final assistant reply. Performs up to 2 repair attempts.
inline QString runPmTurn(IAgentRunner* agent, const QString& userMessage, const PmRunContext& ctx, int* repairsOut = nullptr) {
    int repairs = 0;
    QString prompt = userMessage;
    QString reply = agent ? agent->run(prompt) : QString();
    QVector<PmAction> actions;
    QString err;
    while (true) {
        actions.clear();
        if (!parseActions(reply, &actions, &err)) {
            if (repairs >= 2) break;
            ++repairs;
            QString rerr = err;
            reply = agent ? agent->run(QStringLiteral("REPAIR: ") + rerr) : QString();
            continue;
        }
        bool allValid = true;
        for (const PmAction& a : actions) {
            QString verr;
            if (!validatePmAction(a, &verr)) { allValid = false; err = verr; break; }
        }
        if (!allValid) {
            if (repairs >= 2) break;
            ++repairs;
            reply = agent ? agent->run(QStringLiteral("REPAIR: ") + err) : QString();
            continue;
        }
        // execute
        for (const PmAction& a : actions) {
            executePmAction(a, ctx.tickets, ctx.roles, ctx.notes, ctx.userQuestion, ctx.finished, ctx.evaluatorSuccess, &err);
        }
        break;
    }
    if (repairsOut) *repairsOut = repairs;
    return reply;
}

} // namespace team
} // namespace lazycoder
