#include <QtTest>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTemporaryDir>

#include "core/conversationstore.h"
#include "core/paths.h"
#include "core/settings.h"
#include "team/TeamChatWorkspace.h"
#include "team/TeamPage.h"
#include "team/TeamProjects.h"
#include "team/TeamRoles.h"
#include "team/TeamRunner.h"
#include "team/TeamWidgets.h"
#include "ui/modelcatalog.h"

using lazycoder::AppSettings;
using lazycoder::ConversationStore;
using lazycoder::Message;

namespace {

QVector<Role> testRoles()
{
    auto role = [](const QString& id, const QString& name, RoleKind kind) {
        Role r;
        r.id = id;
        r.name = name;
        r.kind = kind;
        r.prompt = QStringLiteral("Role prompt for ") + name;
        r.modelId = QStringLiteral("opencode/fake-free");
        r.modelLabel = QStringLiteral("opencode/fake-free");
        return r;
    };
    return {
        role(QStringLiteral("pm"), QStringLiteral("Project Manager"), RoleKind::Manager),
        role(QStringLiteral("lead"), QStringLiteral("Tech lead"), RoleKind::Lead),
        role(QStringLiteral("senior"), QStringLiteral("Senior"), RoleKind::Senior),
        role(QStringLiteral("junior-a"), QStringLiteral("Junior A"), RoleKind::Junior),
        role(QStringLiteral("junior-b"), QStringLiteral("Junior B"), RoleKind::Junior),
    };
}

Ticket makeTicket(const QString& id, const QString& title, TicketStatus status,
                  const QString& roleId, qint64 ageSeconds = 60)
{
    Ticket t;
    t.id = id;
    t.title = title;
    t.goal = QStringLiteral("Goal for ") + id;
    t.check = QStringLiteral("npm test -- %1").arg(id);
    t.status = status;
    t.roleId = roleId;
    t.owner = roleId;
    t.activity = QStringLiteral("Activity for ") + id;
    t.diff = QStringLiteral("+ added %1").arg(id);
    t.feedback = QStringLiteral("Feedback for ") + id;
    t.createdAt = QDateTime::currentDateTime().addSecs(-ageSeconds - 120);
    t.updatedAt = QDateTime::currentDateTime().addSecs(-ageSeconds);
    return t;
}

struct Env {
    QTemporaryDir dataDir;
    QTemporaryDir storeDir;
    QTemporaryDir workspace;
    QString fake;
    AppSettings live;
    bool ok = false;

    bool init()
    {
        if (!dataDir.isValid() || !storeDir.isValid() || !workspace.isValid()) return false;
        qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
        fake = dataDir.path() + QStringLiteral("/fake-opencode");
        {
            QFile file(fake);
            if (!file.open(QIODevice::WriteOnly)) return false;
            file.write(QStringLiteral("#!/bin/sh\nsleep 20\n").toUtf8());
            file.close();
            if (!QFile::setPermissions(fake, QFileDevice::ExeOwner | QFileDevice::ReadOwner))
                return false;
        }
        live = AppSettings();
        live.agentEngine = QStringLiteral("local");
        live.acpHost = false;
        live.sandbox = false;
        live.opencodePath = fake;
        live.opencodeModel = QStringLiteral("opencode/fake-free");
        live.model = QStringLiteral("opencode/fake-free");
        live.permissionRead = true;
        live.permissionWrite = true;
        live.permissionCommands = true;
        live.teamRoles = RoleStore::toJson(testRoles());
        if (!live.save(lazycoder::paths::settingsFile())) return false;
        ok = true;
        return true;
    }
};

void settle(int ms = 40)
{
    QCoreApplication::processEvents();
    QTest::qWait(ms);
    QCoreApplication::processEvents();
}

QStringList visibleLabelTexts(QWidget& root)
{
    QStringList out;
    for (QLabel* label : root.findChildren<QLabel*>()) {
        if (label->isVisible() && !label->text().trimmed().isEmpty())
            out << label->text();
    }
    return out;
}

bool anyVisibleLabelContains(QWidget& root, const QString& needle)
{
    for (const QString& text : visibleLabelTexts(root)) {
        if (text.contains(needle)) return true;
    }
    return false;
}

bool anyFeedLabelContains(QWidget& page, const QString& needle)
{
    QWidget* feed = page.findChild<QWidget*>(QStringLiteral("chatFeedContainer"));
    if (!feed) return false;
    for (QLabel* label : feed->findChildren<QLabel*>()) {
        if (label->isVisible() && label->text().contains(needle)) return true;
    }
    return false;
}

void writeNotes(const QString& workspace)
{
    const QString dir = workspace + QStringLiteral("/.lazycoder/team");
    QVERIFY(QDir().mkpath(dir));
    QFile file(dir + QStringLiteral("/notes.jsonl"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QJsonObject note1{
        {QStringLiteral("id"), QStringLiteral("n1")},
        {QStringLiteral("role"), QStringLiteral("junior-a")},
        {QStringLiteral("taskId"), QStringLiteral("T5")},
        {QStringLiteral("iteration"), 1},
        {QStringLiteral("kind"), QStringLiteral("decision")},
        {QStringLiteral("summary"), QStringLiteral("Use snake_case for API payloads in the board service")},
        {QStringLiteral("evidence"), QStringLiteral("src/board.cpp:42")},
        {QStringLiteral("next"), QStringLiteral("Update the T6 serializer")},
    };
    const QJsonObject note2{
        {QStringLiteral("id"), QStringLiteral("n2")},
        {QStringLiteral("role"), QStringLiteral("senior")},
        {QStringLiteral("taskId"), QStringLiteral("T6")},
        {QStringLiteral("iteration"), 1},
        {QStringLiteral("kind"), QStringLiteral("gotcha")},
        {QStringLiteral("summary"), QStringLiteral("Review tests require package.json in the workspace root")},
        {QStringLiteral("evidence"), QStringLiteral("npm ERR! ENOENT")},
        {QStringLiteral("next"), QStringLiteral("Keep checks self-contained")},
    };
    file.write(QJsonDocument(note1).toJson(QJsonDocument::Compact));
    file.write("\n");
    file.write(QJsonDocument(note2).toJson(QJsonDocument::Compact));
    file.write("\n");
}

} // namespace

class TeamChatTest : public QObject {
    Q_OBJECT
private slots:
    void chatWorkspaceChannelsDmsComposerAndBoard()
    {
        Env env;
        QVERIFY(env.init());

        ConversationStore store(env.storeDir.path());
        store.load();

        TeamProject project;
        project.id = QStringLiteral("chat-project");
        project.name = QStringLiteral("Algo Trade Team");
        project.folder = env.workspace.path();
        project.prompt = QStringLiteral("Ship the team board with a polished chat experience");
        project.goal = project.prompt;
        project.stage = 1;
        project.startedAt = QDateTime::currentDateTime();
        project.iteration = 2;
        project.maxIterations = 20;
        project.acceptanceChecks = QStringList{QStringLiteral("npm test passes"), QStringLiteral("No TypeScript errors")};
        for (int i = 1; i <= 4; ++i)
            project.tickets.append(makeTicket(QStringLiteral("T%1").arg(i),
                                              QStringLiteral("Done ticket %1").arg(i),
                                              TicketStatus::Done, QStringLiteral("junior-a"), 300 - i));
        Ticket working = makeTicket(QStringLiteral("T5"), QStringLiteral("Working ticket"),
                                    TicketStatus::Working, QStringLiteral("junior-a"), 180);
        working.attempts = 1;
        working.activity = QStringLiteral("Wiring the chat feed");
        working.files = QStringList{QStringLiteral("src/chat.cpp"), QStringLiteral("src/chat.h")};
        working.checkPassed = true;
        project.tickets.append(working);
        Ticket review = makeTicket(QStringLiteral("T6"), QStringLiteral("Review ticket"),
                                   TicketStatus::Review, QStringLiteral("junior-b"), 120);
        review.reviewerRoleId = QStringLiteral("senior");
        review.waitingOn = QStringLiteral("senior");
        review.activity = QStringLiteral("Senior is reviewing");
        project.tickets.append(review);
        Ticket blocked = makeTicket(QStringLiteral("T7"), QStringLiteral("Blocked ticket"),
                                    TicketStatus::Blocked, QStringLiteral("junior-b"), 90);
        blocked.attempts = 2;
        blocked.blockedReason = QStringLiteral("Check failed: npm test -- T7");
        blocked.activity = blocked.blockedReason;
        project.tickets.append(blocked);
        Ticket failed = makeTicket(QStringLiteral("T8"), QStringLiteral("Failed ticket"),
                                   TicketStatus::Failed, QStringLiteral("junior-b"), 60);
        failed.attempts = 2;
        failed.blockedReason = QStringLiteral("Model crashed");
        failed.activity = failed.blockedReason;
        project.tickets.append(failed);
        project.activityLog = QStringList{
            QStringLiteral("21:00:00  Team started"),
            QStringLiteral("21:01:00  Junior A: Working on T5 — wiring the chat feed"),
            QStringLiteral("21:02:00  Senior → Junior B: Reviewing T6"),
            QStringLiteral("21:03:00  Team paused"),
        };
        QVERIFY(TeamProjectStore::save({project}));
        writeNotes(env.workspace.path());

        lazycoder::ModelCatalog catalog;
        TeamRunner runner(&store, &env.live, &catalog, this);
        QVERIFY(runner.openProject(project.id));
        QCOMPARE(runner.project().id, project.id);

        const QString pmSessionId = runner.roleSessionId(QStringLiteral("pm"));
        QVERIFY(!pmSessionId.isEmpty());
        const Role* pm = runner.roleById(QStringLiteral("pm"));
        QVERIFY(pm);
        Message userMsg;
        userMsg.id = QStringLiteral("pm-user-1");
        userMsg.role = QStringLiteral("user");
        userMsg.content = pm->prompt + QStringLiteral("\n\n---\nGive me a status update");
        userMsg.createdAt = QDateTime::currentMSecsSinceEpoch() - 5000;
        store.append(pmSessionId, userMsg);
        Message assistantMsg;
        assistantMsg.id = QStringLiteral("pm-assistant-1");
        assistantMsg.role = QStringLiteral("assistant");
        assistantMsg.content = QStringLiteral("All good — T5 is in progress and T6 is in review.");
        assistantMsg.createdAt = QDateTime::currentMSecsSinceEpoch() - 4000;
        store.append(pmSessionId, assistantMsg);

        TeamPage page(nullptr, &catalog, [] {}, &runner);
        page.resize(1460, 940);
        page.show();
        page.showWorkspace();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        settle();

        auto* workspace = page.findChild<QWidget*>(QStringLiteral("teamChatWorkspace"));
        QVERIFY(workspace);
        QVERIFY(workspace->isVisible());
        auto* headerTitle = page.findChild<QLabel*>(QStringLiteral("chatHeaderTitle"));
        QVERIFY(headerTitle);
        QCOMPARE(headerTitle->text(), QStringLiteral("general"));
        auto* statePill = page.findChild<QLabel*>(QStringLiteral("chatStatePill"));
        QVERIFY(statePill);
        QVERIFY(statePill->text().contains(QStringLiteral("Running")));
        auto* progress = page.findChild<QLabel*>(QStringLiteral("chatProgressLabel"));
        QVERIFY(progress);
        QCOMPARE(progress->text(), QStringLiteral("4 of 8 done"));

        // Sidebar channels and role DMs (separate from the old board's roleChip).
        auto* generalButton = page.findChild<QPushButton*>(QStringLiteral("chatChannelGeneral"));
        auto* ticketsButton = page.findChild<QPushButton*>(QStringLiteral("chatChannelTickets"));
        auto* activityButton = page.findChild<QPushButton*>(QStringLiteral("chatChannelActivity"));
        auto* contextButton = page.findChild<QPushButton*>(QStringLiteral("chatChannelContext"));
        QVERIFY(generalButton && ticketsButton && activityButton && contextButton);
        QVector<QPushButton*> roleItems;
        for (QPushButton* item : page.findChildren<QPushButton*>(QStringLiteral("chatRoleItem")))
            if (item->isVisible()) roleItems.append(item);
        QCOMPARE(roleItems.size(), 5);
        QCOMPARE(roleItems.at(0)->property("roleId").toString(), QStringLiteral("pm"));
        QCOMPARE(roleItems.at(1)->property("roleId").toString(), QStringLiteral("lead"));
        QCOMPARE(roleItems.at(2)->property("roleId").toString(), QStringLiteral("senior"));
        QCOMPARE(roleItems.at(3)->property("roleId").toString(), QStringLiteral("junior-a"));
        QCOMPARE(roleItems.at(4)->property("roleId").toString(), QStringLiteral("junior-b"));
        QCOMPARE(roleItems.at(2)->property("roleState").toString(), QStringLiteral("reviewing"));
        QCOMPARE(roleItems.at(3)->property("roleState").toString(), QStringLiteral("working"));
        QCOMPARE(roleItems.at(4)->property("roleState").toString(), QStringLiteral("blocked"));

        // General channel: project prompt, PM user message (prompt stripped),
        // PM bot reply and welcome/streaming handling.
        QVERIFY(anyVisibleLabelContains(page, QStringLiteral("Ship the team board with a polished chat experience")));
        QVERIFY(anyVisibleLabelContains(page, QStringLiteral("Give me a status update")));
        QVERIFY(anyVisibleLabelContains(page, QStringLiteral("All good — T5 is in progress and T6 is in review.")));
        QVERIFY(!anyVisibleLabelContains(page, QStringLiteral("Role prompt for Project Manager")));
        page.grab().save(QStringLiteral("/tmp/opencode/team-chat-general.png"));

        // Context pane is visible at desktop width and shows progress/stats/notes.
        auto* contextPane = page.findChild<QWidget*>(QStringLiteral("chatContextPane"));
        QVERIFY(contextPane);
        QVERIFY(contextPane->isVisible());
        auto* statDone = page.findChild<QLabel*>(QStringLiteral("chatStatDone"));
        QVERIFY(statDone);
        QCOMPARE(statDone->text(), QStringLiteral("4 / 8"));
        auto* contextNotes = page.findChild<QLabel*>(QStringLiteral("chatContextNotes"));
        QVERIFY(contextNotes);
        QVERIFY(contextNotes->text().contains(QStringLiteral("Use snake_case")));

        // #tickets renders ticket cards with status, retry and open actions.
        ticketsButton->click();
        settle();
        QCOMPARE(headerTitle->text(), QStringLiteral("tickets"));
        QVector<QWidget*> ticketCards;
        for (QWidget* card : page.findChildren<QWidget*>(QStringLiteral("chatTicketCard")))
            if (card->isVisible()) ticketCards.append(card);
        QCOMPARE(ticketCards.size(), 8);
        QWidget* blockedCard = nullptr;
        for (QWidget* card : ticketCards) {
            if (card->property("ticketId").toString() == QStringLiteral("T7")) blockedCard = card;
        }
        QVERIFY(blockedCard);
        auto* retry = blockedCard->findChild<QPushButton*>(QStringLiteral("chatTicketRetry"));
        QVERIFY(retry);
        QVERIFY(retry->isVisible());
        auto* open = blockedCard->findChild<QPushButton*>(QStringLiteral("chatTicketOpen"));
        QVERIFY(open);
        page.grab().save(QStringLiteral("/tmp/opencode/team-chat-tickets.png"));

        // Open on board jumps to the existing board with that ticket selected.
        open->click();
        settle();
        auto* detailTitle = page.findChild<QLabel*>(QStringLiteral("detailTitle"));
        QVERIFY(detailTitle);
        QVERIFY(detailTitle->isVisible());
        QVERIFY(detailTitle->text().contains(QStringLiteral("Blocked ticket")));
        page.showWorkspace();
        settle();
        QVERIFY(workspace->isVisible());
        // Workspace remembers the last channel.
        QCOMPARE(headerTitle->text(), QStringLiteral("tickets"));

        // #activity shows attributed hand-offs.
        activityButton->click();
        settle();
        QCOMPARE(headerTitle->text(), QStringLiteral("activity"));
        QVERIFY(anyVisibleLabelContains(page, QStringLiteral("Working on T5")));
        QVERIFY(anyVisibleLabelContains(page, QStringLiteral("Reviewing T6")));
        QVERIFY(anyVisibleLabelContains(page, QStringLiteral("Team paused")));

        // #shared-context shows pinned checks and shared notes.
        contextButton->click();
        settle();
        QCOMPARE(headerTitle->text(), QStringLiteral("shared-context"));
        QVERIFY(anyVisibleLabelContains(page, QStringLiteral("npm test passes")));
        QVERIFY(anyVisibleLabelContains(page, QStringLiteral("Use snake_case for API payloads")));
        QVERIFY(anyVisibleLabelContains(page, QStringLiteral("Review tests require package.json")));
        page.grab().save(QStringLiteral("/tmp/opencode/team-chat-context.png"));

        // Search filters messages; empty search offers a clear action.
        auto* search = page.findChild<QLineEdit*>(QStringLiteral("chatSearch"));
        QVERIFY(search);
        search->setText(QStringLiteral("snake_case"));
        settle();
        QVERIFY(anyFeedLabelContains(page, QStringLiteral("Use snake_case for API payloads")));
        QVERIFY(!anyFeedLabelContains(page, QStringLiteral("Review tests require package.json")));
        search->setText(QStringLiteral("zzz-no-match"));
        settle();
        QVERIFY(anyFeedLabelContains(page, QStringLiteral("No messages found")));
        auto* clearSearch = page.findChild<QPushButton*>(QStringLiteral("chatClearSearch"));
        QVERIFY(clearSearch);
        clearSearch->click();
        settle();
        QCOMPARE(search->text(), QString());
        search->setText(QStringLiteral("snake_case"));
        settle();
        search->clear();
        settle();

        // Role DM opens the existing role chat; back returns to the workspace.
        auto* juniorA = page.findChild<QPushButton*>(QStringLiteral("chatRoleItem"));
        QVERIFY(juniorA);
        for (QPushButton* item : page.findChildren<QPushButton*>(QStringLiteral("chatRoleItem"))) {
            if (item->property("roleId").toString() == QStringLiteral("junior-a") && item->isVisible())
                juniorA = item;
        }
        juniorA->click();
        settle();
        auto* roleTitle = page.findChild<QLabel*>(QStringLiteral("roleChatTitle"));
        QVERIFY(roleTitle);
        QVERIFY(roleTitle->isVisible());
        QCOMPARE(roleTitle->text(), QStringLiteral("Junior A"));
        auto* back = page.findChild<QPushButton*>(QStringLiteral("roleChatBack"));
        QVERIFY(back);
        back->click();
        settle();
        QVERIFY(workspace->isVisible());
        QCOMPARE(headerTitle->text(), QStringLiteral("shared-context"));

        // Header board button opens the old board; pause/resume stays live.
        auto* boardButton = page.findChild<QPushButton*>(QStringLiteral("chatBoardButton"));
        QVERIFY(boardButton);
        boardButton->click();
        settle();
        auto* teamName = page.findChild<QLabel*>(QStringLiteral("teamName"));
        QVERIFY(teamName);
        QVERIFY(teamName->isVisible());
        QCOMPARE(teamName->text(), QStringLiteral("Algo Trade Team"));
        page.showWorkspace();
        settle();
        auto* pauseButton = page.findChild<QPushButton*>(QStringLiteral("chatPauseButton"));
        QVERIFY(pauseButton);
        pauseButton->click();
        settle();
        QVERIFY(runner.paused());
        QVERIFY(statePill->text().contains(QStringLiteral("Paused")));
        QCOMPARE(pauseButton->text(), QStringLiteral("Resume"));
        pauseButton->click();
        settle();
        QVERIFY(!runner.paused());
        QVERIFY(statePill->text().contains(QStringLiteral("Running")));

        // Composer sends to PM and clears the input.
        auto* input = page.findChild<QPlainTextEdit*>(QStringLiteral("chatComposerInput"));
        QVERIFY(input);
        auto* send = page.findChild<QPushButton*>(QStringLiteral("chatSendButton"));
        QVERIFY(send);
        input->setPlainText(QStringLiteral("Please add a regression test for T5"));
        settle(10);
        QVERIFY(send->isEnabled());
        send->click();
        settle();
        QVERIFY(input->toPlainText().isEmpty());
        QVERIFY(!send->isEnabled());

        // Retry from a ticket card moves it back to Waiting while paused.
        runner.setPaused(true);
        settle();
        ticketsButton->click();
        settle();
        QWidget* retryCard = nullptr;
        for (QWidget* card : page.findChildren<QWidget*>(QStringLiteral("chatTicketCard"))) {
            if (card->isVisible() && card->property("ticketId").toString() == QStringLiteral("T7"))
                retryCard = card;
        }
        QVERIFY(retryCard);
        auto* retryButton = retryCard->findChild<QPushButton*>(QStringLiteral("chatTicketRetry"));
        QVERIFY(retryButton);
        retryButton->click();
        settle(80);
        for (const Ticket& t : runner.tickets()) {
            if (t.id == QStringLiteral("T7"))
                QCOMPARE(t.status, TicketStatus::Waiting);
        }
        runner.setPaused(true);
    }

    void chatWorkspaceEmptyFallsBackToSetup()
    {
        Env env;
        QVERIFY(env.init());
        ConversationStore store(env.storeDir.path());
        store.load();
        lazycoder::ModelCatalog catalog;
        TeamRunner runner(&store, &env.live, &catalog, this);
        TeamPage page(nullptr, &catalog, [] {}, &runner);
        page.resize(1200, 800);
        page.show();
        page.showWorkspace();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        settle();
        auto* workspace = page.findChild<QWidget*>(QStringLiteral("teamChatWorkspace"));
        QVERIFY(workspace);
        QVERIFY(!workspace->isVisible());
        auto* nameEdit = page.findChild<QLineEdit*>(QStringLiteral("workspaceName"));
        QVERIFY(nameEdit);
        QVERIFY(nameEdit->isVisible());
    }
};

QTEST_MAIN(TeamChatTest)
#include "test_teamchat.moc"
