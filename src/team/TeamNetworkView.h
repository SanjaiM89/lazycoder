// Team Mode network map: an n8n-style node canvas that visualises the swarm
// as it actually runs — shared context hub, project manager, role agents and
// the ticket/subagent nodes each role spawns. Nodes drag, the canvas pans and
// zooms, and the inspector exposes each node's live state and actions.
#pragma once

#include <QHash>
#include <QPointF>
#include <QString>
#include <QVector>
#include <QWidget>

#include <functional>

class QFrame;
class QLabel;
class QPushButton;

struct TeamNetworkNote {
    QString role, kind, summary, taskId;
};

struct TeamNetworkRole {
    QString id, name, kind, model, state, activity, ticketId;
};

struct TeamNetworkTicket {
    QString id, title, roleId, owner, status;
};

struct TeamNetworkModel {
    QString projectName;
    QVector<TeamNetworkRole> roles;
    QVector<TeamNetworkTicket> tickets;
    QVector<TeamNetworkNote> notes;
    bool pmThinking = false;
};

class TeamNetworkView : public QWidget {
public:
    explicit TeamNetworkView(QWidget* parent = nullptr);
    void setModel(const TeamNetworkModel& model);
    void resetLayout();

    std::function<void(const QString& roleId)> onOpenRoleChat;
    std::function<void(const QString& roleId)> onEditRole;
    std::function<void(const QString& ticketId)> onRetryTicket;

private:
    class Canvas;
    Canvas* canvas_ = nullptr;
    QFrame* inspector_ = nullptr;
    QLabel* inspectorKicker_ = nullptr;
    QLabel* inspectorTitle_ = nullptr;
    QLabel* inspectorMeta_ = nullptr;
    QLabel* inspectorBody_ = nullptr;
    QLabel* inspectorNotesTitle_ = nullptr;
    QLabel* inspectorNotes_ = nullptr;
    QPushButton* openChatButton_ = nullptr;
    QPushButton* editRoleButton_ = nullptr;
    QPushButton* retryButton_ = nullptr;

    TeamNetworkModel model_;
    QString selectedId_;

    void updateInspector();
};
