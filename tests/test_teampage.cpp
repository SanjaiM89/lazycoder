#include <QtTest>

#include <algorithm>

#include <QDateTime>
#include <QGraphicsOpacityEffect>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTimer>

#include "core/conversationstore.h"
#include "core/paths.h"
#include "core/settings.h"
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

Ticket ticket(const QString& id, const QString& title, TicketStatus status,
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

    bool init(bool slowFake, qint64 sleepMs = 20000)
    {
        if (!dataDir.isValid() || !storeDir.isValid() || !workspace.isValid()) return false;
        qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
        fake = dataDir.path() + QStringLiteral("/fake-opencode");
        {
            QFile file(fake);
            if (!file.open(QIODevice::WriteOnly)) return false;
            file.write(QStringLiteral("#!/bin/sh\nsleep %1\n").arg(sleepMs / 1000).toUtf8());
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

template <typename T>
T* childByObjectName(QWidget& root, const QString& name)
{
    return root.findChild<T*>(name);
}

TicketCard* cardForId(TeamPage& page, const QString& id)
{
    for (TicketCard* card : page.findChildren<TicketCard*>()) {
        if (card->ticketId() == id) return card;
    }
    return nullptr;
}

} // namespace

class TeamPageTest : public QObject {
    Q_OBJECT
private slots:
    void headerRoleStripColumnsDrawerAndPause()
    {
        Env env;
        QVERIFY(env.init(true));

        ConversationStore store(env.storeDir.path());
        store.load();

        TeamProject project;
        project.id = QStringLiteral("phase5-project");
        project.name = QStringLiteral("Phase 5 Team");
        project.folder = env.workspace.path();
        project.prompt = QStringLiteral("Ship the team board");
        project.stage = 1;
        for (int i = 1; i <= 4; ++i)
            project.tickets.append(ticket(QStringLiteral("T%1").arg(i),
                                          QStringLiteral("Done ticket %1").arg(i),
                                          TicketStatus::Done, QStringLiteral("junior-a"), 300 - i));
        Ticket working = ticket(QStringLiteral("T5"), QStringLiteral("Working ticket"),
                                TicketStatus::Working, QStringLiteral("junior-a"), 180);
        working.attempts = 1;
        working.activity = QStringLiteral("Working…");
        project.tickets.append(working);
        Ticket review = ticket(QStringLiteral("T6"), QStringLiteral("Review ticket"),
                               TicketStatus::Review, QStringLiteral("junior-b"), 120);
        review.reviewerRoleId = QStringLiteral("senior");
        review.waitingOn = QStringLiteral("senior");
        review.activity = QStringLiteral("Senior is reviewing");
        project.tickets.append(review);
        Ticket blocked = ticket(QStringLiteral("T7"), QStringLiteral("Blocked ticket"),
                                TicketStatus::Blocked, QStringLiteral("junior-b"), 90);
        blocked.attempts = 2;
        blocked.blockedReason = QStringLiteral("Check failed: npm test");
        blocked.activity = blocked.blockedReason;
        project.tickets.append(blocked);
        Ticket failed = ticket(QStringLiteral("T8"), QStringLiteral("Failed ticket"),
                               TicketStatus::Failed, QStringLiteral("junior-b"), 60);
        failed.attempts = 2;
        failed.blockedReason = QStringLiteral("Model crashed");
        failed.activity = failed.blockedReason;
        project.tickets.append(failed);
        QVERIFY(TeamProjectStore::save({project}));

        lazycoder::ModelCatalog catalog;
        TeamRunner runner(&store, &env.live, &catalog, this);
        QVERIFY(runner.openProject(project.id));
        QCOMPARE(runner.project().id, project.id);

        // Seed role usage for Junior A so the role strip shows tokens + cost.
        const QString sessionId = runner.roleSessionId(QStringLiteral("junior-a"));
        QVERIFY(!sessionId.isEmpty());
        Message used;
        used.id = QStringLiteral("usage-1");
        used.role = QStringLiteral("assistant");
        used.content = QStringLiteral("Worked on tickets");
        used.createdAt = QDateTime::currentMSecsSinceEpoch();
        used.usage = QJsonObject{{QStringLiteral("inputTokens"), 1000.0},
                                 {QStringLiteral("outputTokens"), 300.0},
                                 {QStringLiteral("totalTokens"), 1300.0},
                                 {QStringLiteral("costUsd"), 0.0123}};
        used.extra[QStringLiteral("model")] = QStringLiteral("opencode/fake-free");
        store.append(sessionId, used);

        TeamPage page(nullptr, &catalog, [] {}, &runner);
        page.resize(1460, 940);
        page.show();
        page.showBoard();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        QCoreApplication::processEvents();

        // Header: team name, folder, goal, progress, state, Pause/Resume.
        QCOMPARE(childByObjectName<QLabel>(page, QStringLiteral("teamName"))->text(),
                 QStringLiteral("Phase 5 Team"));
        QCOMPARE(childByObjectName<QLabel>(page, QStringLiteral("teamFolder"))->text(),
                 env.workspace.path());
        QVERIFY(childByObjectName<QLabel>(page, QStringLiteral("teamGoal"))->text().contains(
            QStringLiteral("Goal: Ship the team board")));
        QCOMPARE(childByObjectName<QLabel>(page, QStringLiteral("teamProgress"))->text(),
                 QStringLiteral("4 of 8 done"));
        QCOMPARE(childByObjectName<QLabel>(page, QStringLiteral("teamState"))->text(),
                 QStringLiteral("Running"));
        auto* pauseBtn = childByObjectName<QPushButton>(page, QStringLiteral("teamPauseButton"));
        QVERIFY(pauseBtn);
        QCOMPARE(pauseBtn->text(), QStringLiteral("Pause"));

        // Role strip: PM, Tech lead, Senior, Juniors in order, with state,
        // ticket, tokens and cost; clicking opens that role's chat.
        QVector<QPushButton*> chips;
        for (QPushButton* chip : page.findChildren<QPushButton *>(QStringLiteral("roleChip")))
            chips.append(chip);
        QCOMPARE(chips.size(), 5);
        std::sort(chips.begin(), chips.end(), [&page](QPushButton* a, QPushButton* b) {
            return a->mapTo(&page, QPoint(0, 0)).x() < b->mapTo(&page, QPoint(0, 0)).x();
        });
        QCOMPARE(chips.at(0)->property("roleId").toString(), QStringLiteral("pm"));
        QCOMPARE(chips.at(1)->property("roleId").toString(), QStringLiteral("lead"));
        QCOMPARE(chips.at(2)->property("roleId").toString(), QStringLiteral("senior"));
        QCOMPARE(chips.at(3)->property("roleId").toString(), QStringLiteral("junior-a"));
        QCOMPARE(chips.at(4)->property("roleId").toString(), QStringLiteral("junior-b"));
        QCOMPARE(chips.at(0)->property("roleState").toString(), QStringLiteral("idle"));
        QCOMPARE(chips.at(2)->property("roleState").toString(), QStringLiteral("reviewing"));
        QCOMPARE(chips.at(3)->property("roleState").toString(), QStringLiteral("working"));
        QCOMPARE(chips.at(4)->property("roleState").toString(), QStringLiteral("blocked"));
        QVERIFY(chips.at(3)->text().contains(QStringLiteral("opencode/fake-free")));
        QVERIFY(chips.at(3)->text().contains(QStringLiteral("Ticket T5")));
        QVERIFY(chips.at(3)->text().contains(QStringLiteral("1.3k tok")));
        QVERIFY(chips.at(3)->text().contains(QStringLiteral("$0.0123")));
        QVERIFY(chips.at(0)->text().contains(QStringLiteral("—"))); // no usage/cost yet

        // Columns Waiting / Working / Review / Done with counts.
        QVERIFY(childByObjectName<QLabel>(page, QStringLiteral("columnWaiting"))
                    ->text().startsWith(QStringLiteral("Waiting  0")));
        QVERIFY(childByObjectName<QLabel>(page, QStringLiteral("columnWorking"))
                    ->text().startsWith(QStringLiteral("Working  3")));
        QVERIFY(childByObjectName<QLabel>(page, QStringLiteral("columnReview"))
                    ->text().startsWith(QStringLiteral("Review  1")));
        QVERIFY(childByObjectName<QLabel>(page, QStringLiteral("columnDone"))
                    ->text().startsWith(QStringLiteral("Done  4")));

        // Cards by ticket id: statuses, attempts, pulse, retry button.
        QCOMPARE(page.findChildren<TicketCard*>().size(), 8);
        TicketCard* workingCard = cardForId(page, QStringLiteral("T5"));
        TicketCard* blockedCard = cardForId(page, QStringLiteral("T7"));
        TicketCard* failedCard = cardForId(page, QStringLiteral("T8"));
        QVERIFY(workingCard && blockedCard && failedCard);
        QCOMPARE(workingCard->property("ticketStatus").toString(), QStringLiteral("working"));
        QCOMPARE(blockedCard->property("ticketStatus").toString(), QStringLiteral("blocked"));
        QCOMPARE(failedCard->property("ticketStatus").toString(), QStringLiteral("failed"));
        QCOMPARE(blockedCard->property("ticketAttempts").toInt(), 2);
        QCOMPARE(blockedCard->property("ticketBlockedReason").toString(),
                 QStringLiteral("Check failed: npm test"));
        QVERIFY(blockedCard->findChild<QPushButton *>(QStringLiteral("retryCardButton"))
                    ->isVisibleTo(&page));
        QVERIFY(!cardForId(page, QStringLiteral("T1"))->findChild<QPushButton *>(
                    QStringLiteral("retryCardButton"))->isVisibleTo(&page));
        bool pulseTimer = false;
        for (QTimer* timer : workingCard->findChildren<QTimer*>()) {
            if (timer->isActive() && timer->interval() == 50) pulseTimer = true;
        }
        QVERIFY2(pulseTimer, "working cards must have the violet pulse timer running");

        // Ticket drawer: goal, check, activity, diff, review feedback, Retry.
        QTest::mouseClick(blockedCard, Qt::LeftButton, Qt::NoModifier,
                          blockedCard->rect().center());
        QCoreApplication::processEvents();
        auto* detailTitle = childByObjectName<QLabel>(page, QStringLiteral("detailTitle"));
        auto* detailGoal = childByObjectName<QLabel>(page, QStringLiteral("detailGoal"));
        auto* detailCheck = childByObjectName<QLabel>(page, QStringLiteral("detailCheck"));
        auto* detailActivity = childByObjectName<QLabel>(page, QStringLiteral("detailActivity"));
        auto* detailFeedback = childByObjectName<QLabel>(page, QStringLiteral("detailFeedback"));
        auto* detailDiff = childByObjectName<QPlainTextEdit>(page, QStringLiteral("diff"));
        auto* detailRetry = childByObjectName<QPushButton>(page, QStringLiteral("retryDetailButton"));
        QVERIFY(detailTitle->isVisible() && detailTitle->text().contains(QStringLiteral("T7")));
        QVERIFY(detailGoal->text().contains(QStringLiteral("Goal for T7")));
        QVERIFY(detailCheck->text().contains(QStringLiteral("npm test -- T7")));
        QVERIFY(detailActivity->text().contains(QStringLiteral("Check failed: npm test")));
        QVERIFY(detailFeedback->text().contains(QStringLiteral("Feedback for T7")));
        QVERIFY(detailDiff->toPlainText().contains(QStringLiteral("+ added T7")));
        QVERIFY(detailRetry->isVisibleTo(&page));

        // Activity feed shows hand-offs/state changes.
        auto* feed = childByObjectName<QPlainTextEdit>(page, QStringLiteral("activityFeed"));
        QVERIFY(feed);
        QVERIFY(feed->toPlainText().contains(QStringLiteral("Resumed")));

        // Clicking a role chip opens that role's chat.
        QTest::mouseClick(chips.at(3), Qt::LeftButton);
        QCoreApplication::processEvents();
        auto* chatTitle = childByObjectName<QLabel>(page, QStringLiteral("roleChatTitle"));
        QVERIFY(chatTitle && chatTitle->isVisibleTo(&page));
        QCOMPARE(chatTitle->text(), QStringLiteral("Junior A"));

        // Back to board; Pause / Resume updates state and label.
        page.showBoard();
        QCoreApplication::processEvents();
        pauseBtn = childByObjectName<QPushButton>(page, QStringLiteral("teamPauseButton"));
        auto* state = childByObjectName<QLabel>(page, QStringLiteral("teamState"));
        pauseBtn->click();
        QCoreApplication::processEvents();
        QVERIFY(runner.paused());
        QCOMPARE(state->text(), QStringLiteral("Paused"));
        QCOMPARE(pauseBtn->text(), QStringLiteral("Resume"));
        pauseBtn->click();
        QCoreApplication::processEvents();
        QVERIFY(!runner.paused());
        QCOMPARE(state->text(), QStringLiteral("Running"));
        QCOMPARE(pauseBtn->text(), QStringLiteral("Pause"));
        runner.setPaused(true);
    }

    void blockedRetryMovesCardBetweenColumnsWithAnimation()
    {
        Env env;
        QVERIFY(env.init(false));

        ConversationStore store(env.storeDir.path());
        store.load();
        TeamProject project;
        project.id = QStringLiteral("retry-project");
        project.name = QStringLiteral("Retry Team");
        project.folder = env.workspace.path();
        project.prompt = QStringLiteral("Retry work");
        project.stage = 2; // paused: no engine turns start during the test
        project.tickets.append(ticket(QStringLiteral("T1"), QStringLiteral("Ready ticket"),
                                      TicketStatus::Waiting, QStringLiteral("junior-a"), 300));
        Ticket blocked = ticket(QStringLiteral("T2"), QStringLiteral("Needs retry"),
                                TicketStatus::Blocked, QStringLiteral("junior-b"), 120);
        blocked.attempts = 2;
        blocked.blockedReason = QStringLiteral("Check failed: npm test");
        blocked.activity = blocked.blockedReason;
        project.tickets.append(blocked);
        project.tickets.append(ticket(QStringLiteral("T3"), QStringLiteral("Finished"),
                                      TicketStatus::Done, QStringLiteral("junior-a"), 30));
        QVERIFY(TeamProjectStore::save({project}));

        lazycoder::ModelCatalog catalog;
        TeamRunner runner(&store, &env.live, &catalog, this);
        QVERIFY(runner.openProject(project.id));
        QVERIFY(runner.paused());

        TeamPage page(nullptr, &catalog, [] {}, &runner);
        page.resize(1460, 900);
        page.show();
        page.showBoard();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        QCoreApplication::processEvents();

        QCOMPARE(childByObjectName<QLabel>(page, QStringLiteral("teamState"))->text(),
                 QStringLiteral("Paused"));
        auto* pauseBtn = childByObjectName<QPushButton>(page, QStringLiteral("teamPauseButton"));
        QCOMPARE(pauseBtn->text(), QStringLiteral("Resume"));

        TicketCard* card = cardForId(page, QStringLiteral("T2"));
        QVERIFY(card);
        // Open the drawer and use its Retry action.
        QTest::mouseClick(card, Qt::LeftButton, Qt::NoModifier, card->rect().center());
        QCoreApplication::processEvents();
        auto* detailRetry = childByObjectName<QPushButton>(page, QStringLiteral("retryDetailButton"));
        QVERIFY(detailRetry && detailRetry->isVisibleTo(&page));
        const QPoint oldCenter = card->mapToGlobal(card->rect().center());
        detailRetry->click();
        QCoreApplication::processEvents();

        QCOMPARE(runner.tickets().at(1).status, TicketStatus::Waiting);
        TicketCard* moved = cardForId(page, QStringLiteral("T2"));
        QCOMPARE(moved, card); // card widget reused, not recreated
        QCOMPARE(moved->property("ticketStatus").toString(), QStringLiteral("waiting"));
        QVERIFY(!moved->findChild<QPushButton *>(QStringLiteral("retryCardButton"))
                     ->isVisibleTo(&page));
        auto* feed = childByObjectName<QPlainTextEdit>(page, QStringLiteral("activityFeed"));
        QVERIFY(feed->toPlainText().contains(QStringLiteral("Retry requested")));

        QTest::qWait(280);
        QCoreApplication::processEvents();
        QVERIFY(moved->property("cardAnimated").toBool());
        auto* effect = qobject_cast<QGraphicsOpacityEffect *>(moved->graphicsEffect());
        QVERIFY(effect);
        QVERIFY(effect->opacity() > 0.9);
        const QPoint newCenter = moved->mapToGlobal(moved->rect().center());
        QVERIFY((newCenter - oldCenter).manhattanLength() > 4); // slid to Waiting column
    }

    void emptyStateExplainsAndOffersNewProject()
    {
        Env env;
        QVERIFY(env.init(false));
        ConversationStore store(env.storeDir.path());
        store.load();
        lazycoder::ModelCatalog catalog;
        TeamRunner runner(&store, &env.live, &catalog, this);
        QVERIFY(!runner.hasProject());

        TeamPage page(nullptr, &catalog, [] {}, &runner);
        page.resize(1200, 800);
        page.show();
        page.showBoard();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        QCoreApplication::processEvents();

        auto* empty = childByObjectName<QWidget>(page, QStringLiteral("teamEmptyState"));
        auto* label = childByObjectName<QLabel>(page, QStringLiteral("emptyStateLabel"));
        auto* newBtn = childByObjectName<QPushButton>(page, QStringLiteral("emptyNewProjectButton"));
        QVERIFY(empty && empty->isVisibleTo(&page));
        QVERIFY(label && label->isVisibleTo(&page));
        QVERIFY(label->text().contains(QStringLiteral("No team project")));
        QVERIFY(newBtn && newBtn->isVisibleTo(&page));
        QCOMPARE(newBtn->text(), QStringLiteral("New project"));

        newBtn->click();
        QCoreApplication::processEvents();
        QLineEdit* workspaceName = nullptr;
        for (QLineEdit* edit : page.findChildren<QLineEdit*>()) {
            if (edit->placeholderText().contains(QStringLiteral("Workspace name")))
                workspaceName = edit;
        }
        QVERIFY(workspaceName && workspaceName->isVisibleTo(&page));
    }
};

QTEST_MAIN(TeamPageTest)
#include "test_teampage.moc"
