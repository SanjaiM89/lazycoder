#pragma once
#include <functional>
#include <QHash>
#include <QPoint>
#include <QSet>
#include <QVector>
#include <QWidget>
#include "TeamWidgets.h"
#include "RoleWidgets.h"

class QFrame;
class QGridLayout;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class TeamNetworkView;
class TeamChatWorkspace;
class QVBoxLayout;
class QHBoxLayout;
namespace lazycoder { class ModelCatalog; class Composer; class ThreadView; }
using lazycoder::ModelCatalog;
class TeamRunner;

class TeamPage : public QWidget {
public:
    explicit TeamPage(QWidget* parent = nullptr, ModelCatalog* catalog = nullptr,
                      std::function<void()> pickerOpened = nullptr, TeamRunner* runner = nullptr);

    std::function<void()> onPickerOpened;

    // External navigation (sidebar): show the chat workspace / board / a role's chat.
    void showWorkspace();
    void showBoard();
    void showRoleChat(const QString& roleId);

private:
    QWidget* buildSetup();
    QWidget* buildBoard();
    QWidget* buildRoleChat();
    void refresh();
    void refreshProjectsList();
    void rebuildRoles();
    void openEditor(const Role& role, bool isNew);
    void openRoleChat(const QString& roleId);
    void refreshChat();
    void wireRoleLoop(const QString& roleId);
    void appendSynthetic(const QString& line);
    void refreshComposerForRole(const Role& role);
    void showDetail(int index);
    void selectTicket(const QString& ticketId);
    void refreshActivityFeed();
    void refreshNetwork();
    QString stateText() const;

    TeamRunner* runner_ = nullptr;

    QStackedWidget* stack_ = nullptr;
    TeamChatWorkspace* chatWorkspace_ = nullptr;
    QVBoxLayout* columns_[4] = {};
    QLabel* columnTitles_[4] = {};
    QWidget* boardContent_ = nullptr;
    QWidget* emptyState_ = nullptr;
    QLabel* boardTitle_ = nullptr;
    QLabel* headerFolder_ = nullptr;
    QLabel* headerState_ = nullptr;
    QLabel* masterPrompt_ = nullptr;
    QLabel* progress_ = nullptr;
    QLabel* iterationLabel_ = nullptr;
    QLabel* spendLabel_ = nullptr;
    QLabel* reasonLabel_ = nullptr;
    QPushButton* resumeStopBtn_ = nullptr;
    QPushButton* raiseLimitBtn_ = nullptr;
    QLabel* pmChip_ = nullptr;
    QLabel* bannerText_ = nullptr;
    QLabel* detailTitle_ = nullptr;
    QLabel* detailMeta_ = nullptr;
    QLabel* detailActivity_ = nullptr;
    QLabel* detailGoal_ = nullptr;
    QLabel* detailCheck_ = nullptr;
    QLabel* detailFeedback_ = nullptr;
    QPlainTextEdit* detailDiff_ = nullptr;
    QPlainTextEdit* activityFeed_ = nullptr;
    QPlainTextEdit* checksFeed_ = nullptr;
    QPushButton* detailRetry_ = nullptr;
    QString selectedTicketId_;
    QFrame* banner_ = nullptr;
    QFrame* detail_ = nullptr;
    QPushButton* bannerMain_ = nullptr;
    QPushButton* bannerAlt_ = nullptr;
    QPushButton* pauseBtn_ = nullptr;
    QHBoxLayout* rolesStrip_ = nullptr;
    QLineEdit* boardPrompt_ = nullptr;
    QStackedWidget* boardViews_ = nullptr;
    TeamNetworkView* network_ = nullptr;
    QFrame* contextPanel_ = nullptr;
    QLabel* contextSummary_ = nullptr;
    QLabel* contextNotes_ = nullptr;
    QLabel* reportLabel_ = nullptr;

    QVector<Role> roles_;
    QGridLayout* roleGrid_ = nullptr;
    QLabel* setupError_ = nullptr;
    QLineEdit* workspaceName_ = nullptr;
    QLineEdit* workspaceFolder_ = nullptr;
    QVBoxLayout* projectsList_ = nullptr;
    RoleEditorPage* editor_ = nullptr;
    ModelCatalog* catalog_ = nullptr;
    int selected_ = -1;

    // Role chat page (same ThreadView + Composer as ordinary chats).
    QString chatRoleId_;
    QLabel* chatTitle_ = nullptr;
    QLabel* chatActivity_ = nullptr;
    lazycoder::ThreadView* thread_ = nullptr;
    lazycoder::Composer* composer_ = nullptr;
    QString renderedSig_;
    int renderedExtra_ = 0;
    int synthCounter_ = 0;
    QSet<QString> wiredRoles_;
};
