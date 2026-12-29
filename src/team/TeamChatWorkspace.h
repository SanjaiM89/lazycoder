#pragma once

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>
#include <functional>

class QFrame;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QVBoxLayout;
class TeamRunner;
class TeamAvatar;
class TeamNavButton;
class TeamComposerEdit;

// Slack/Messenger-style Team Mode shell: channels + role DMs on the left,
// a live message stream in the middle, and workspace context on the right.
// The existing board / setup / role-chat pages stay available behind it.
class TeamChatWorkspace : public QWidget {
public:
    explicit TeamChatWorkspace(TeamRunner* runner, QWidget* parent = nullptr);

    std::function<void(const QString&)> onOpenRole;
    std::function<void()> onOpenBoard;
    std::function<void()> onOpenSetup;
    std::function<void(const QString&)> onOpenTicket;
    std::function<void()> onNewRole;

    void setRunner(TeamRunner* runner);
    void refresh();
    void showChannel(const QString& channelId);
    QString currentChannel() const { return channelId_; }
    void setActiveRole(const QString& roleId);

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void buildUi();
    void applyStyle();
    void updateSidebar();
    void updateHeader();
    void updateBanner();
    void updateContextPane();
    void updateContextVisibility();
    void updateComposerForChannel();
    void updateReplyBar();
    void sendComposer();
    void openWorkspaceMenu();
    void openCreateBotDialog();
    void insertMention(const QString& name);
    void rebuildFeed();
    void selectChannel(const QString& channelId);
    void runBannerAction(const QString& action);

    TeamRunner* runner_ = nullptr;
    QString channelId_ = QStringLiteral("general");
    QString activeRoleId_;
    QString searchText_;
    QString bannerAction_;
    QString bannerAltAction_;
    QString replyRoleId_;
    QString replyEventId_;
    QString replySender_;
    bool detailsVisible_ = true;
    bool detailsUserToggled_ = false;
    bool scrollToBottomNext_ = true;
    int contextNoteCount_ = 0;
    bool refreshing_ = false;

    QFrame* shell_ = nullptr;
    QFrame* sidebar_ = nullptr;
    QFrame* center_ = nullptr;
    QFrame* header_ = nullptr;
    QFrame* contextPane_ = nullptr;
    QFrame* statusBanner_ = nullptr;
    QWidget* bannerHolder_ = nullptr;
    QFrame* composerCard_ = nullptr;
    TeamAvatar* workspaceAvatar_ = nullptr;
    QLabel* workspaceName_ = nullptr;
    QLabel* workspaceSub_ = nullptr;
    QPushButton* workspaceSwitch_ = nullptr;
    QLineEdit* search_ = nullptr;
    QVBoxLayout* roleListLayout_ = nullptr;
    QHash<QString, TeamNavButton*> channelButtons_;
    QHash<QString, TeamNavButton*> roleButtons_;
    QStringList roleOrder_;
    TeamNavButton* sidebarBoardButton_ = nullptr;
    TeamNavButton* sidebarNewButton_ = nullptr;
    TeamNavButton* sidebarSettingsButton_ = nullptr;

    QLabel* headerGlyph_ = nullptr;
    QLabel* headerTitle_ = nullptr;
    QLabel* headerTopic_ = nullptr;
    QLabel* statePill_ = nullptr;
    QLabel* progressLabel_ = nullptr;
    QPushButton* pauseButton_ = nullptr;
    QPushButton* boardButton_ = nullptr;
    QPushButton* detailsButton_ = nullptr;
    QLabel* bannerText_ = nullptr;
    QPushButton* bannerMain_ = nullptr;
    QPushButton* bannerAlt_ = nullptr;
    QFrame* replyBar_ = nullptr;
    QLabel* replyLabel_ = nullptr;
    QPushButton* replyCancel_ = nullptr;

    QScrollArea* feedScroll_ = nullptr;
    QWidget* feedContainer_ = nullptr;
    QVBoxLayout* feedLayout_ = nullptr;

    TeamComposerEdit* composerInput_ = nullptr;
    QPushButton* sendButton_ = nullptr;
    QPushButton* mentionButton_ = nullptr;
    QPushButton* createBotButton_ = nullptr;
    QLabel* composerTarget_ = nullptr;

    QScrollArea* contextScroll_ = nullptr;
    QLabel* contextName_ = nullptr;
    QLabel* contextFolder_ = nullptr;
    QLabel* contextGoal_ = nullptr;
    QProgressBar* progressBar_ = nullptr;
    QLabel* contextProgress_ = nullptr;
    QLabel* statDone_ = nullptr;
    QLabel* statSpend_ = nullptr;
    QLabel* statIteration_ = nullptr;
    QLabel* statTokens_ = nullptr;
    QVBoxLayout* contextTicketsLayout_ = nullptr;
    QLabel* contextNotes_ = nullptr;
    QLabel* contextTeam_ = nullptr;
    QLabel* contextProjects_ = nullptr;
    QPushButton* contextBoardButton_ = nullptr;
    QPushButton* contextSettingsButton_ = nullptr;
};
