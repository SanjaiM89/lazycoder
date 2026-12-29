#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTemporaryDir>

#include "core/conversationstore.h"
#include "core/paths.h"
#include "core/settings.h"
#include "team/GenerativeUi.h"
#include "team/TeamChatWorkspace.h"
#include "team/TeamPage.h"
#include "team/TeamProjects.h"
#include "team/TeamRoles.h"
#include "team/TeamRunner.h"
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
                  const QString& roleId)
{
    Ticket t;
    t.id = id;
    t.title = title;
    t.goal = QStringLiteral("Goal for ") + id;
    t.check = QStringLiteral("true");
    t.status = status;
    t.roleId = roleId;
    t.owner = roleId;
    t.activity = QStringLiteral("Activity for ") + id;
    t.createdAt = QDateTime::currentDateTime().addSecs(-120);
    t.updatedAt = QDateTime::currentDateTime().addSecs(-30);
    return t;
}

QString writeScript(const QString& dir, const QString& body)
{
    const QString path = dir + QStringLiteral("/fake-opencode");
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return QString();
    file.write(body.toUtf8());
    file.close();
    if (!QFile::setPermissions(path, QFileDevice::ExeOwner | QFileDevice::ReadOwner))
        return QString();
    return path;
}

QString grokFakeScript()
{
    return QStringLiteral(
        "#!/usr/bin/env python3\n"
        "import sys, json, os\n"
        "args = ' '.join(sys.argv[1:])\n"
        "log = os.environ.get('LAZYCODER_TEST_ARGS_LOG')\n"
        "if log:\n"
        "    with open(log, 'a') as f:\n"
        "        f.write(args + '\\n---\\n')\n"
        "head = args.split('SHARED TEAM CONTEXT')[0]\n"
        "low = head.lower()\n"
        "text = 'Acknowledged by the bot.'\n"
        "if 'pm-subbot-marker' in low:\n"
        "    text = 'ACTIONS: {\"actions\":[{\"type\":\"create_role\",\"role\":{\"id\":\"pm-helper\",\"name\":\"PmHelper\",\"kind\":\"worker\",\"systemPrompt\":\"Help the PM coordinate the team\"}}]}'\n"
        "elif 'spawn-helper-marker' in low:\n"
        "    text = '```json\\n{\"tool\":\"create_bot\",\"name\":\"InlineHelper\",\"kind\":\"junior\",\"prompt\":\"Help with inline tasks\"}\\n```'\n"
        "elif 'render-card-marker' in low:\n"
        "    text = '```ui\\n{\"type\":\"stats\",\"title\":\"Health\",\"items\":[{\"title\":\"Done\",\"value\":\"4/8\"},{\"title\":\"Blocked\",\"value\":\"1\"}]}\\n```\\nHere is the generated card.'\n"
        "elif 'Review ticket' in head:\n"
        "    text = '```json\\n{\"tool\":\"submit_review\",\"verdict\":\"approve\",\"reasons\":\"verified by check and evidence\",\"evidence\":[\"check passed\"]}\\n```'\n"
        "elif 'Ticket T' in head:\n"
        "    text = '```json\\n{\"tool\":\"submit_result\",\"status\":\"no_change_needed\",\"summary\":\"Verified the ticket already satisfies the goal\",\"files\":[],\"evidence\":\"check command true passes\"}\\n```'\n"
        "print(json.dumps({\"type\":\"text\",\"sessionID\":\"s1\",\"part\":{\"type\":\"text\",\"id\":\"p1\",\"text\":text}}))\n"
        "print(json.dumps({\"type\":\"step_finish\",\"sessionID\":\"s1\",\"part\":{\"tokens\":{\"input\":10,\"output\":5},\"cost\":0.01}}))\n"
        ""
    );
}

QString retryFakeScript()
{
    return QStringLiteral(
        "#!/usr/bin/env python3\n"
        "import sys, json, os\n"
        "args = ' '.join(sys.argv[1:])\n"
        "head = args.split('SHARED TEAM CONTEXT')[0]\n"
        "state = os.environ.get('LAZYCODER_TEST_STATE', '')\n"
        "count = 0\n"
        "if state and os.path.exists(state):\n"
        "    try:\n"
        "        count = int(open(state).read().strip() or '0')\n"
        "    except Exception:\n"
        "        count = 0\n"
        "if 'Review ticket' in head:\n"
        "    text = '```json\\n{\"tool\":\"submit_review\",\"verdict\":\"approve\",\"reasons\":\"verified by check and evidence\",\"evidence\":[\"check passed\"]}\\n```'\n"
        "elif 'Ticket T1' in head:\n"
        "    count += 1\n"
        "    if state:\n"
        "        open(state, 'w').write(str(count))\n"
        "    if count <= 4:\n"
        "        sys.stderr.write('simulated model failure ' + str(count) + '\\n')\n"
        "        sys.exit(1)\n"
        "    text = '```json\\n{\"tool\":\"submit_result\",\"status\":\"no_change_needed\",\"summary\":\"Verified the ticket satisfies its goal\",\"files\":[],\"evidence\":\"check true passes\"}\\n```'\n"
        "else:\n"
        "    text = '```json\\n{\"tool\":\"submit_result\",\"status\":\"no_change_needed\",\"summary\":\"Verified the ticket satisfies its goal\",\"files\":[],\"evidence\":\"check true passes\"}\\n```'\n"
        "print(json.dumps({\"type\":\"text\",\"sessionID\":\"s1\",\"part\":{\"type\":\"text\",\"id\":\"p1\",\"text\":text}}))\n"
        "print(json.dumps({\"type\":\"step_finish\",\"sessionID\":\"s1\",\"part\":{\"tokens\":{\"input\":10,\"output\":5},\"cost\":0.01}}))\n"
        ""
    );
}

QString interruptFakeScript()
{
    return QStringLiteral(
        "#!/usr/bin/env python3\n"
        "import sys, json, os, time\n"
        "args = ' '.join(sys.argv[1:])\n"
        "head = args.split('SHARED TEAM CONTEXT')[0]\n"
        "state = os.environ.get('LAZYCODER_TEST_STATE', '')\n"
        "if 'Review ticket' in head:\n"
        "    text = '```json\\n{\"tool\":\"submit_review\",\"verdict\":\"approve\",\"reasons\":\"verified by check and evidence\",\"evidence\":[\"check passed\"]}\\n```'\n"
        "elif 'Ticket T1' in head:\n"
        "    count = 0\n"
        "    if state and os.path.exists(state):\n"
        "        try:\n"
        "            count = int(open(state).read().strip() or '0')\n"
        "        except Exception:\n"
        "            count = 0\n"
        "    count += 1\n"
        "    if state:\n"
        "        open(state, 'w').write(str(count))\n"
        "    if count == 1:\n"
        "        time.sleep(6)\n"
        "    text = '```json\\n{\"tool\":\"submit_result\",\"status\":\"no_change_needed\",\"summary\":\"Verified the ticket satisfies its goal\",\"files\":[],\"evidence\":\"check true passes\"}\\n```'\n"
        "else:\n"
        "    text = '```json\\n{\"tool\":\"submit_result\",\"status\":\"no_change_needed\",\"summary\":\"Verified the ticket satisfies its goal\",\"files\":[],\"evidence\":\"check true passes\"}\\n```'\n"
        "print(json.dumps({\"type\":\"text\",\"sessionID\":\"s1\",\"part\":{\"type\":\"text\",\"id\":\"p1\",\"text\":text}}))\n"
        "print(json.dumps({\"type\":\"step_finish\",\"sessionID\":\"s1\",\"part\":{\"tokens\":{\"input\":10,\"output\":5},\"cost\":0.01}}))\n"
        ""
    );
}

struct Env {
    QTemporaryDir dataDir;
    QTemporaryDir storeDir;
    QTemporaryDir workspace;
    AppSettings live;
    bool ok = false;

    bool init(const QString& script)
    {
        if (!dataDir.isValid() || !storeDir.isValid() || !workspace.isValid()) return false;
        qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
        const QString fake = writeScript(dataDir.path(), script);
        if (fake.isEmpty()) return false;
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
        RoleStore::setSettings(&live);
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

QString readFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return QString();
    return QString::fromUtf8(file.readAll());
}

bool anyVisibleLabelContains(QWidget& root, const QString& needle)
{
    for (QLabel* label : root.findChildren<QLabel*>()) {
        if (label->isVisible() && label->text().contains(needle)) return true;
    }
    return false;
}

QWidget* findMessageRow(QWidget& root, const QString& messageId)
{
    for (QWidget* row : root.findChildren<QWidget*>(QStringLiteral("chatMessage"))) {
        if (row->property("messageId").toString() == messageId) return row;
    }
    return nullptr;
}

const TeamChatEvent* findEvent(const QVector<TeamChatEvent>& events, const QString& kind,
                               const QString& textContains = QString())
{
    for (int i = events.size() - 1; i >= 0; --i) {
        const TeamChatEvent& e = events.at(i);
        if (e.kind != kind) continue;
        if (!textContains.isEmpty() && !e.text.contains(textContains)) continue;
        return &events.at(i);
    }
    return nullptr;
}

int countEvents(const QVector<TeamChatEvent>& events, const QString& kind,
                const QString& textContains = QString())
{
    int count = 0;
    for (const TeamChatEvent& e : events) {
        if (e.kind != kind) continue;
        if (!textContains.isEmpty() && !e.text.contains(textContains)) continue;
        ++count;
    }
    return count;
}

} // namespace

class TeamGrokTest : public QObject {
    Q_OBJECT
private slots:
    void cleanup()
    {
        RoleStore::setSettings(nullptr);
    }

    void parsesGenerativeUiSpecs()
    {
        QJsonObject t1;
        t1[QStringLiteral("id")] = QStringLiteral("T1");
        t1[QStringLiteral("title")] = QStringLiteral("Build login");
        t1[QStringLiteral("status")] = QStringLiteral("Working");
        t1[QStringLiteral("fields")] = QJsonObject{{QStringLiteral("Owner"), QStringLiteral("Junior A")}};
        QJsonObject retry;
        retry[QStringLiteral("label")] = QStringLiteral("Retry");
        retry[QStringLiteral("action")] = QStringLiteral("retry_ticket");
        retry[QStringLiteral("target")] = QStringLiteral("T1");
        t1[QStringLiteral("actions")] = QJsonArray{retry};
        QJsonObject boardJson;
        boardJson[QStringLiteral("type")] = QStringLiteral("kanban");
        boardJson[QStringLiteral("title")] = QStringLiteral("Sprint board");
        boardJson[QStringLiteral("items")] = QJsonArray{t1};
        const GenUiSpec board = parseGenUiSpec(boardJson);
        QVERIFY(board.valid);
        QCOMPARE(board.type, QStringLiteral("board"));
        QCOMPARE(board.title, QStringLiteral("Sprint board"));
        QCOMPARE(board.items.size(), 1);
        QCOMPARE(board.items.first().badge, QStringLiteral("T1"));
        QCOMPARE(board.items.first().fields.size(), 1);
        QCOMPARE(board.items.first().fields.first().first, QStringLiteral("Owner"));
        QCOMPARE(board.items.first().actions.size(), 1);
        QCOMPARE(board.items.first().actions.first().action, QStringLiteral("retry_ticket"));

        const GenUiSpec projectStatus = parseGenUiSpec(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("projects")},
            {QStringLiteral("title"), QStringLiteral("Projects")},
            {QStringLiteral("items"), QJsonArray{QJsonObject{{QStringLiteral("title"), QStringLiteral("Alpha")}, {QStringLiteral("status"), QStringLiteral("Running")}}}}});
        QVERIFY(projectStatus.valid);
        QCOMPARE(projectStatus.type, QStringLiteral("project-status"));

        const GenUiSpec stats = parseGenUiSpec(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("metrics")},
            {QStringLiteral("title"), QStringLiteral("Usage")},
            {QStringLiteral("items"), QJsonArray{QJsonObject{{QStringLiteral("title"), QStringLiteral("Done")}, {QStringLiteral("value"), QStringLiteral("4")}}}}});
        QVERIFY(stats.valid);
        QCOMPARE(stats.type, QStringLiteral("stats"));

        const GenUiSpec table = parseGenUiSpec(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("table")},
            {QStringLiteral("title"), QStringLiteral("Bots")},
            {QStringLiteral("columns"), QJsonArray{QStringLiteral("Name"), QStringLiteral("State")}},
            {QStringLiteral("rows"), QJsonArray{QJsonArray{QStringLiteral("Tester"), QStringLiteral("Idle")}}}});
        QVERIFY(table.valid);
        QCOMPARE(table.rows.size(), 1);
        QCOMPARE(table.rows.first().first(), QStringLiteral("Tester"));

        QVERIFY(!parseGenUiSpec(QJsonObject{{QStringLiteral("type"), QStringLiteral("unknown")}, {QStringLiteral("title"), QStringLiteral("X")}}).valid);
        QVERIFY(!parseGenUiSpec(QJsonObject()).valid);

        QString cleaned;
        const QVector<GenUiSpec> inlineSpecs = parseGenUiFromText(
            QStringLiteral("Here is the board:\n```ui\n{\"type\":\"board\",\"title\":\"Sprint\",\"items\":[{\"title\":\"T1\"}]}\n```\nDone."),
            &cleaned);
        QCOMPARE(inlineSpecs.size(), 1);
        QCOMPARE(inlineSpecs.first().type, QStringLiteral("board"));
        QCOMPARE(inlineSpecs.first().title, QStringLiteral("Sprint"));
        QVERIFY(cleaned.contains(QStringLiteral("Here is the board:")));
        QVERIFY(cleaned.contains(QStringLiteral("Done.")));
        QVERIFY(!cleaned.contains(QStringLiteral("```")));

        QString untouched;
        const QVector<GenUiSpec> none = parseGenUiFromText(
            QStringLiteral("Plain reply\n```json\n{\"tool\":\"submit_result\",\"status\":\"done\"}\n```"),
            &untouched);
        QVERIFY(none.isEmpty());
        QVERIFY(untouched.contains(QStringLiteral("submit_result")));

        Ticket t = makeTicket(QStringLiteral("T7"), QStringLiteral("Blocked ticket"),
                              TicketStatus::Blocked, QStringLiteral("junior-b"));
        t.blockedReason = QStringLiteral("Check failed");
        t.attempts = 2;
        const GenUiSpec boardSpec = genUiBoardSpec({t}, QStringLiteral("Live board"));
        const GenUiSpec roundTrip = parseGenUiSpec(genUiSpecToJson(boardSpec));
        QVERIFY(roundTrip.valid);
        QCOMPARE(roundTrip.type, QStringLiteral("board"));
        QCOMPARE(roundTrip.items.size(), 1);
        QCOMPARE(roundTrip.items.first().badge, QStringLiteral("T7"));
        bool hasRetry = false;
        for (const GenUiAction& action : roundTrip.items.first().actions)
            if (action.action == QStringLiteral("retry_ticket")) hasRetry = true;
        QVERIFY(hasRetry);

        TeamProject p1;
        p1.id = QStringLiteral("p1");
        p1.name = QStringLiteral("Alpha");
        p1.folder = QStringLiteral("/tmp/alpha");
        p1.stage = 1;
        p1.tickets.append(makeTicket(QStringLiteral("T1"), QStringLiteral("Done"), TicketStatus::Done, QStringLiteral("junior-a")));
        TeamProject p2;
        p2.id = QStringLiteral("p2");
        p2.name = QStringLiteral("Beta");
        p2.folder = QStringLiteral("/tmp/beta");
        p2.stage = 2;
        const GenUiSpec projectsSpec = genUiProjectsSpec({p1, p2}, p1.id);
        const GenUiSpec projectsRoundTrip = parseGenUiSpec(genUiSpecToJson(projectsSpec));
        QVERIFY(projectsRoundTrip.valid);
        QCOMPARE(projectsRoundTrip.items.size(), 2);
        QCOMPARE(projectsRoundTrip.items.at(0).title, QStringLiteral("Alpha"));
        QCOMPARE(projectsRoundTrip.items.at(1).title, QStringLiteral("Beta"));
        QCOMPARE(projectsRoundTrip.items.at(1).actions.first().action, QStringLiteral("switch_project"));
        QCOMPARE(projectsRoundTrip.items.at(1).actions.first().target, QStringLiteral("p2"));
    }

    void mentionsRepliesBotsAndCompactContext()
    {
        Env env;
        QVERIFY(env.init(grokFakeScript()));
        const QString logPath = env.dataDir.path() + QStringLiteral("/args.log");
        qputenv("LAZYCODER_TEST_ARGS_LOG", logPath.toUtf8());

        ConversationStore store(env.storeDir.path());
        store.load();

        TeamProject project;
        project.id = QStringLiteral("grok-project");
        project.name = QStringLiteral("Grok Team");
        project.folder = env.workspace.path();
        project.prompt = QStringLiteral("Build a grok-style bot chat");
        project.goal = project.prompt;
        project.stage = 1;
        project.startedAt = QDateTime::currentDateTime().addSecs(-300);
        project.tickets.append(makeTicket(QStringLiteral("T1"), QStringLiteral("Done ticket"),
                                          TicketStatus::Done, QStringLiteral("junior-a")));
        Ticket waiting = makeTicket(QStringLiteral("T2"), QStringLiteral("Waiting ticket"),
                                    TicketStatus::Waiting, QStringLiteral("junior-a"));
        waiting.dependencies = QStringList{QStringLiteral("T9")};
        project.tickets.append(waiting);
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        TeamChatEvent oldest;
        oldest.id = QStringLiteral("evt-oldest");
        oldest.kind = QStringLiteral("system");
        oldest.senderName = QStringLiteral("LazyCoder Team");
        oldest.text = QStringLiteral("OLDEST_HISTORY_MARKER should never be resent in compact context");
        oldest.timestamp = now - 100000;
        project.chatEvents.append(oldest);
        for (int i = 0; i < 29; ++i) {
            TeamChatEvent e;
            e.id = QStringLiteral("evt-filler-%1").arg(i);
            e.kind = QStringLiteral("system");
            e.senderName = QStringLiteral("LazyCoder Team");
            e.text = QStringLiteral("Filler event %1").arg(i);
            e.timestamp = now - 90000 + i * 1000;
            project.chatEvents.append(e);
        }
        QVERIFY(TeamProjectStore::save({project}));

        lazycoder::ModelCatalog catalog;
        TeamRunner runner(&store, &env.live, &catalog, this);
        const QVector<Role> roles = testRoles();
        runner.syncRoles(roles);
        runner.setAutonomousRetry(true);
        QVERIFY(runner.openProject(project.id));

        QCOMPARE(runner.mentionedRoleIds(QStringLiteral("@Junior A and @junior-b please check")),
                 (QStringList{QStringLiteral("junior-a"), QStringLiteral("junior-b")}));
        QVERIFY(runner.mentionedRoleIds(QStringLiteral("@all status")).size() >= 5);

        const QString botId = runner.createBot(QStringLiteral("Tester"), RoleKind::Junior,
                                               QStringLiteral("Test everything carefully"),
                                               QString(), QStringLiteral("junior-a"), QStringLiteral("junior-a"));
        QVERIFY(!botId.isEmpty());
        const Role* botRole = runner.roleById(botId);
        QVERIFY(botRole);
        QCOMPARE(botRole->parentId, QStringLiteral("junior-a"));
        QCOMPARE(botRole->createdBy, QStringLiteral("junior-a"));
        QCOMPARE(botRole->modelId, QStringLiteral("opencode/fake-free"));
        QVERIFY(botRole->isSubBot());
        QVERIFY(runner.createBot(QStringLiteral("Tester"), RoleKind::Junior,
                                 QStringLiteral("Duplicate"), QString(), QStringLiteral("user")).isEmpty());
        const TeamChatEvent* createdEvent = findEvent(runner.chatEvents(), QStringLiteral("bot-created"));
        QVERIFY(createdEvent);
        QCOMPARE(createdEvent->senderRoleId, QStringLiteral("junior-a"));
        QCOMPARE(createdEvent->targetRoleId, botId);
        bool persistedBot = false;
        for (const Role& r : RoleStore::fromJson(env.live.teamRoles)) {
            if (r.id == botId) {
                persistedBot = true;
                QCOMPARE(r.parentId, QStringLiteral("junior-a"));
            }
        }
        QVERIFY(persistedBot);

        // @mention routes directly to the tagged bot and strips the mention.
        const QString mentionResult = runner.submitTeamMessage(QStringLiteral("@Tester please verify T2"));
        QVERIFY(mentionResult.contains(QStringLiteral("Tester")));
        const TeamChatEvent* mentionEvent = findEvent(runner.chatEvents(), QStringLiteral("user"),
                                                      QStringLiteral("please verify T2"));
        QVERIFY(mentionEvent);
        QCOMPARE(mentionEvent->targetRoleId, botId);
        const QString mentionEventId = mentionEvent->id;
        QTRY_VERIFY_WITH_TIMEOUT(([&] {
            for (const TeamChatEvent& e : runner.chatEvents()) {
                if (e.kind == QStringLiteral("bot") && e.senderRoleId == botId && e.replyToId == mentionEventId)
                    return true;
            }
            return false;
        })(), 12000);
        const QString log = readFile(logPath);
        QVERIFY(log.contains(QStringLiteral("SHARED TEAM CONTEXT (compact delta")));
        QVERIFY(log.contains(QStringLiteral("Recent team chat:")));
        QVERIFY(log.contains(QStringLiteral("TEAM RUNTIME:")));
        QVERIFY(log.contains(QStringLiteral("please verify T2")));
        QVERIFY(!log.contains(QStringLiteral("OLDEST_HISTORY_MARKER")));
        QVERIFY(log.size() < 12000);

        // Reply to a specific bot message threads the reply to that event.
        const TeamChatEvent* botReply = findEvent(runner.chatEvents(), QStringLiteral("bot"),
                                                  QStringLiteral("Acknowledged by the bot."));
        QVERIFY(botReply);
        const QString botReplyId = botReply->id;
        const QString replyResult = runner.submitTeamMessage(QStringLiteral("follow up on that"),
                                                             botId, botReplyId);
        QVERIFY(replyResult.contains(QStringLiteral("Tester")));
        const TeamChatEvent* replyEvent = findEvent(runner.chatEvents(), QStringLiteral("user"),
                                                    QStringLiteral("follow up on that"));
        QVERIFY(replyEvent);
        QCOMPARE(replyEvent->replyToId, botReplyId);
        QCOMPARE(replyEvent->data.value(QStringLiteral("replyToName")).toString(), QStringLiteral("Tester"));
        QTRY_VERIFY_WITH_TIMEOUT(([&] {
            for (const TeamChatEvent& e : runner.chatEvents()) {
                if (e.kind == QStringLiteral("bot") && e.senderRoleId == botId && e.replyToId == replyEvent->id)
                    return true;
            }
            return false;
        })(), 12000);

        // Plain messages still route to the PM.
        const int eventsBeforePlain = runner.chatEvents().size();
        QCOMPARE(runner.submitTeamMessage(QStringLiteral("plain hello to pm")),
                 QStringLiteral("Sent to Project Manager."));
        for (int i = eventsBeforePlain; i < runner.chatEvents().size(); ++i) {
            QVERIFY(runner.chatEvents().at(i).text != QStringLiteral("plain hello to pm"));
        }
        QTRY_VERIFY_WITH_TIMEOUT(!runner.roleRunning(QStringLiteral("pm")), 12000);

        // Direct render_ui and inline UI blocks both become genui chat events.
        const QString directUi = runner.renderUi(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("card")},
            {QStringLiteral("title"), QStringLiteral("Direct Card")},
            {QStringLiteral("body"), QStringLiteral("Rendered by the app")}}, QStringLiteral("pm"));
        QVERIFY(!directUi.isEmpty());
        const TeamChatEvent* directUiEvent = findEvent(runner.chatEvents(), QStringLiteral("genui"));
        QVERIFY(directUiEvent);
        QCOMPARE(parseGenUiSpec(directUiEvent->data).title, QStringLiteral("Direct Card"));

        runner.submitTeamMessage(QStringLiteral("@Tester render-card-marker"));
        QTRY_VERIFY_WITH_TIMEOUT(([&] {
            for (const TeamChatEvent& e : runner.chatEvents()) {
                if (e.kind != QStringLiteral("genui") || e.senderRoleId != botId) continue;
                const GenUiSpec spec = parseGenUiSpec(e.data);
                if (spec.valid && spec.title == QStringLiteral("Health") && spec.items.size() == 2)
                    return true;
            }
            return false;
        })(), 12000);
        int healthCards = 0;
        for (const TeamChatEvent& e : runner.chatEvents()) {
            if (e.kind != QStringLiteral("genui") || e.senderRoleId != botId) continue;
            if (parseGenUiSpec(e.data).title == QStringLiteral("Health")) ++healthCards;
        }
        QCOMPARE(healthCards, 1);
        QTRY_VERIFY_WITH_TIMEOUT(!runner.roleRunning(botId), 12000);

        // A role can create its own sub-bot through an inline directive.
        runner.submitTeamMessage(QStringLiteral("@Tester spawn-helper-marker"));
        QTRY_VERIFY_WITH_TIMEOUT(([&] {
            for (const Role& r : runner.roles()) {
                if (r.name == QStringLiteral("InlineHelper") && r.parentId == botId
                    && r.createdBy == botId)
                    return true;
            }
            return false;
        })(), 12000);
        QString inlineHelperId;
        for (const Role& r : runner.roles()) {
            if (r.name == QStringLiteral("InlineHelper")) inlineHelperId = r.id;
        }
        QVERIFY(!inlineHelperId.isEmpty());
        bool helperEvent = false;
        for (const TeamChatEvent& e : runner.chatEvents()) {
            if (e.kind == QStringLiteral("bot-created") && e.senderRoleId == botId
                && e.targetRoleId == inlineHelperId)
                helperEvent = true;
        }
        QVERIFY(helperEvent);
        QTRY_VERIFY_WITH_TIMEOUT(!runner.roleRunning(botId), 12000);

        // The PM can create sub-bots from its chat actions.
        runner.submitPmMessage(QStringLiteral("pm-subbot-marker"));
        QTRY_VERIFY_WITH_TIMEOUT(([&] {
            for (const Role& r : runner.roles()) {
                if (r.name == QStringLiteral("PmHelper") && r.parentId == QStringLiteral("pm")
                    && r.createdBy == QStringLiteral("pm"))
                    return true;
            }
            return false;
        })(), 12000);
        QString pmHelperId;
        for (const Role& r : runner.roles()) {
            if (r.name == QStringLiteral("PmHelper")) pmHelperId = r.id;
        }
        QVERIFY(!pmHelperId.isEmpty());
        bool pmCreatedEvent = false;
        for (const TeamChatEvent& e : runner.chatEvents()) {
            if (e.kind == QStringLiteral("bot-created") && e.senderRoleId == QStringLiteral("pm")
                && e.targetRoleId == pmHelperId)
                pmCreatedEvent = true;
        }
        QVERIFY(pmCreatedEvent);
        bool persistedPmHelper = false;
        for (const Role& r : RoleStore::fromJson(env.live.teamRoles)) {
            if (r.name == QStringLiteral("PmHelper") && r.parentId == QStringLiteral("pm"))
                persistedPmHelper = true;
        }
        QVERIFY(persistedPmHelper);
        QTRY_VERIFY_WITH_TIMEOUT(!runner.roleRunning(QStringLiteral("pm")), 12000);

        // Bot-to-bot communication lands in chat and auto-starts an idle target.
        QVERIFY(runner.sendBotMessage(QStringLiteral("pm"), botId,
                                      QStringLiteral("Check T2 now")));
        const TeamChatEvent* botMessage = findEvent(runner.chatEvents(), QStringLiteral("bot"),
                                                    QStringLiteral("Check T2 now"));
        QVERIFY(botMessage);
        QCOMPARE(botMessage->senderRoleId, QStringLiteral("pm"));
        QCOMPARE(botMessage->targetRoleId, botId);
        const QString botMessageId = botMessage->id;
        QTRY_VERIFY_WITH_TIMEOUT(([&] {
            for (const TeamChatEvent& e : runner.chatEvents()) {
                if (e.kind == QStringLiteral("bot") && e.senderRoleId == botId
                    && e.replyToId == botMessageId)
                    return true;
            }
            return false;
        })(), 12000);
        QVERIFY(runner.transcriptFor(botId).contains(QStringLiteral("Check T2 now")));
    }

    void autonomousRetriesFailedCallsBeyondThreeAttempts()
    {
        Env env;
        QVERIFY(env.init(retryFakeScript()));
        const QString statePath = env.dataDir.path() + QStringLiteral("/owner-count.txt");
        qputenv("LAZYCODER_TEST_STATE", statePath.toUtf8());

        ConversationStore store(env.storeDir.path());
        store.load();
        TeamProject project;
        project.id = QStringLiteral("retry-project");
        project.name = QStringLiteral("Retry Team");
        project.folder = env.workspace.path();
        project.prompt = QStringLiteral("Keep going until done");
        project.goal = project.prompt;
        project.stage = 1;
        project.tickets.append(makeTicket(QStringLiteral("T1"), QStringLiteral("Retryable ticket"),
                                          TicketStatus::Waiting, QStringLiteral("junior-a")));
        QVERIFY(TeamProjectStore::save({project}));

        lazycoder::ModelCatalog catalog;
        TeamRunner runner(&store, &env.live, &catalog, this);
        runner.syncRoles(testRoles());
        runner.setAutonomousRetry(true);
        QVERIFY(runner.openProject(project.id));

        QTRY_VERIFY_WITH_TIMEOUT(runner.stage() == 3, 30000);
        QCOMPARE(runner.tickets().size(), 1);
        QCOMPARE(runner.tickets().first().status, TicketStatus::Done);
        QVERIFY(runner.tickets().first().attempts >= 5);
        QVERIFY(countEvents(runner.chatEvents(), QStringLiteral("system"),
                            QStringLiteral("auto-retrying")) >= 4);
        QVERIFY(readFile(statePath).trimmed().toInt() >= 5);
    }

    void autonomousResumesInterruptedTurn()
    {
        Env env;
        QVERIFY(env.init(interruptFakeScript()));
        const QString statePath = env.dataDir.path() + QStringLiteral("/owner-count.txt");
        qputenv("LAZYCODER_TEST_STATE", statePath.toUtf8());

        ConversationStore store(env.storeDir.path());
        store.load();
        TeamProject project;
        project.id = QStringLiteral("interrupt-project");
        project.name = QStringLiteral("Interrupt Team");
        project.folder = env.workspace.path();
        project.prompt = QStringLiteral("Resume after interruption");
        project.goal = project.prompt;
        project.stage = 1;
        project.tickets.append(makeTicket(QStringLiteral("T1"), QStringLiteral("Interrupted ticket"),
                                          TicketStatus::Waiting, QStringLiteral("junior-a")));
        QVERIFY(TeamProjectStore::save({project}));

        lazycoder::ModelCatalog catalog;
        TeamRunner runner(&store, &env.live, &catalog, this);
        runner.syncRoles(testRoles());
        runner.setAutonomousRetry(true);
        QVERIFY(runner.openProject(project.id));

        QTRY_VERIFY_WITH_TIMEOUT(readFile(statePath).trimmed().toInt() >= 1, 8000);
        runner.interruptRole(QStringLiteral("junior-a"));
        QTRY_VERIFY_WITH_TIMEOUT(runner.stage() == 3, 30000);
        QCOMPARE(runner.tickets().first().status, TicketStatus::Done);
        QVERIFY(runner.tickets().first().attempts >= 2);
        QVERIFY(readFile(statePath).trimmed().toInt() >= 2);
        QVERIFY(countEvents(runner.chatEvents(), QStringLiteral("system"),
                            QStringLiteral("interrupted")) >= 1);
    }

    void autonomousResumesBlockedTicketOnOpen()
    {
        Env env;
        QVERIFY(env.init(retryFakeScript()));
        const QString statePath = env.dataDir.path() + QStringLiteral("/owner-count.txt");
        qputenv("LAZYCODER_TEST_STATE", statePath.toUtf8());

        ConversationStore store(env.storeDir.path());
        store.load();
        TeamProject project;
        project.id = QStringLiteral("blocked-project");
        project.name = QStringLiteral("Blocked Team");
        project.folder = env.workspace.path();
        project.prompt = QStringLiteral("Resume blocked work");
        project.goal = project.prompt;
        project.stage = 1;
        project.stopReason = QStringLiteral("Failed after 3 attempts: simulated");
        Ticket blocked = makeTicket(QStringLiteral("T1"), QStringLiteral("Blocked ticket"),
                                    TicketStatus::Blocked, QStringLiteral("junior-a"));
        blocked.attempts = 3;
        blocked.blockedReason = QStringLiteral("Failed after 3 attempts: simulated");
        project.tickets.append(blocked);
        QVERIFY(TeamProjectStore::save({project}));

        lazycoder::ModelCatalog catalog;
        TeamRunner runner(&store, &env.live, &catalog, this);
        runner.syncRoles(testRoles());
        runner.setAutonomousRetry(true);
        QVERIFY(runner.openProject(project.id));
        QVERIFY(runner.tickets().first().status != TicketStatus::Blocked);
        QVERIFY(runner.tickets().first().status != TicketStatus::Failed);
        QVERIFY(runner.stopReason().isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(runner.stage() == 3, 30000);
        QCOMPARE(runner.tickets().first().status, TicketStatus::Done);
    }

    void chatWorkspaceGrokUi()
    {
        Env env;
        QVERIFY(env.init(grokFakeScript()));
        ConversationStore store(env.storeDir.path());
        store.load();

        TeamProject project;
        project.id = QStringLiteral("grok-ui");
        project.name = QStringLiteral("Grok Team");
        project.folder = env.workspace.path();
        project.prompt = QStringLiteral("Ship the grok chat");
        project.goal = project.prompt;
        project.stage = 0;
        project.startedAt = QDateTime::currentDateTime().addSecs(-300);
        project.tickets.append(makeTicket(QStringLiteral("T1"), QStringLiteral("Build chat"),
                                          TicketStatus::Working, QStringLiteral("junior-a")));
        project.tickets.append(makeTicket(QStringLiteral("T2"), QStringLiteral("Blocked ticket"),
                                          TicketStatus::Blocked, QStringLiteral("junior-b")));
        project.tickets.append(makeTicket(QStringLiteral("T3"), QStringLiteral("Done ticket"),
                                          TicketStatus::Done, QStringLiteral("junior-a")));
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        TeamChatEvent botEvent;
        botEvent.id = QStringLiteral("evt-bot-1");
        botEvent.kind = QStringLiteral("bot");
        botEvent.senderRoleId = QStringLiteral("junior-a");
        botEvent.senderName = QStringLiteral("Junior A");
        botEvent.targetRoleId = QStringLiteral("pm");
        botEvent.text = QStringLiteral("Bot report: T1 is underway");
        botEvent.timestamp = now - 3000;
        project.chatEvents.append(botEvent);
        TeamChatEvent userEvent;
        userEvent.id = QStringLiteral("evt-user-1");
        userEvent.kind = QStringLiteral("user");
        userEvent.senderName = QStringLiteral("You");
        userEvent.targetRoleId = QStringLiteral("junior-a");
        userEvent.text = QStringLiteral("@Junior A old message");
        userEvent.timestamp = now - 4000;
        project.chatEvents.append(userEvent);
        TeamChatEvent systemEvent;
        systemEvent.id = QStringLiteral("evt-sys-1");
        systemEvent.kind = QStringLiteral("system");
        systemEvent.senderRoleId = QStringLiteral("pm");
        systemEvent.senderName = QStringLiteral("Project Manager");
        systemEvent.text = QStringLiteral("Auto-resumed after failure");
        systemEvent.timestamp = now - 2000;
        project.chatEvents.append(systemEvent);

        TeamProject second;
        second.id = QStringLiteral("grok-ui-2");
        second.name = QStringLiteral("Second Team");
        second.folder = env.workspace.path();
        second.prompt = QStringLiteral("Other project");
        second.stage = 0;
        second.tickets.append(makeTicket(QStringLiteral("T1"), QStringLiteral("Other ticket"),
                                         TicketStatus::Done, QStringLiteral("junior-b")));
        QVERIFY(TeamProjectStore::save({project, second}));

        lazycoder::ModelCatalog catalog;
        TeamRunner runner(&store, &env.live, &catalog, this);
        runner.syncRoles(testRoles());
        QVERIFY(runner.openProject(project.id));
        const QString subBotId = runner.createBot(QStringLiteral("Tester"), RoleKind::Junior,
                                                  QStringLiteral("Test things"), QString(),
                                                  QStringLiteral("junior-a"), QStringLiteral("junior-a"));
        QVERIFY(!subBotId.isEmpty());
        QVERIFY(!runner.renderUi(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("stats")},
            {QStringLiteral("title"), QStringLiteral("Team pulse")},
            {QStringLiteral("items"), QJsonArray{
                QJsonObject{{QStringLiteral("title"), QStringLiteral("Done")}, {QStringLiteral("value"), QStringLiteral("1")}},
                QJsonObject{{QStringLiteral("title"), QStringLiteral("Blocked")}, {QStringLiteral("value"), QStringLiteral("1")}}}}},
            QStringLiteral("pm")).isEmpty());

        TeamPage page(nullptr, &catalog, [] {}, &runner);
        page.resize(1460, 940);
        page.show();
        page.showWorkspace();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        settle();

        auto* workspace = page.findChild<QWidget*>(QStringLiteral("teamChatWorkspace"));
        QVERIFY(workspace && workspace->isVisible());
        auto* headerTitle = page.findChild<QLabel*>(QStringLiteral("chatHeaderTitle"));
        QVERIFY(headerTitle);

        // Board-first controls are hidden while their objectNames stay intact.
        auto* headerBoard = page.findChild<QPushButton*>(QStringLiteral("chatBoardButton"));
        auto* sidebarBoard = page.findChild<QPushButton*>(QStringLiteral("chatSidebarBoardButton"));
        auto* contextBoard = page.findChild<QPushButton*>(QStringLiteral("chatContextBoardButton"));
        QVERIFY(headerBoard && sidebarBoard && contextBoard);
        QVERIFY(!headerBoard->isVisible());
        QVERIFY(!sidebarBoard->isVisible());
        QVERIFY(!contextBoard->isVisible());
        auto* projectsButton = page.findChild<QPushButton*>(QStringLiteral("chatChannelProjects"));
        QVERIFY(projectsButton && projectsButton->isVisible());
        for (QPushButton* button : page.findChildren<QPushButton*>()) {
            if (!button->isVisible()) continue;
            QVERIFY2(!button->text().contains(QStringLiteral("Board")),
                     qPrintable(QStringLiteral("Visible board control: ") + button->text()));
        }

        // Sidebar lists bots and sub-bots.
        QPushButton* subBotItem = nullptr;
        int visibleRoles = 0;
        for (QPushButton* item : page.findChildren<QPushButton*>(QStringLiteral("chatRoleItem"))) {
            if (!item->isVisible()) continue;
            ++visibleRoles;
            if (item->property("roleId").toString() == subBotId) subBotItem = item;
        }
        QCOMPARE(visibleRoles, 6);
        QVERIFY(subBotItem);
        QCOMPARE(subBotItem->property("roleParentId").toString(), QStringLiteral("junior-a"));

        // General shows chat events, bot-created/system updates and genui cards.
        QVERIFY(anyVisibleLabelContains(page, QStringLiteral("Bot report: T1 is underway")));
        QVERIFY(anyVisibleLabelContains(page, QStringLiteral("@Junior A old message")));
        QVERIFY(anyVisibleLabelContains(page, QStringLiteral("Auto-resumed after failure")));
        QVERIFY(anyVisibleLabelContains(page, QStringLiteral("created Junior bot Tester")));
        QWidget* pulseCard = nullptr;
        for (QWidget* card : page.findChildren<QWidget*>(QStringLiteral("chatGenUiCard"))) {
            if (card->isVisible() && card->property("genUiTitle").toString() == QStringLiteral("Team pulse"))
                pulseCard = card;
        }
        QVERIFY(pulseCard);
        QCOMPARE(pulseCard->property("genUiType").toString(), QStringLiteral("stats"));
        QVERIFY(anyVisibleLabelContains(*pulseCard, QStringLiteral("Done")));
        page.grab().save(QStringLiteral("/tmp/opencode/team-chat-grok-general.png"));

        // Reply to a bot message: reply bar, quoted reply event, routed turn.
        QWidget* botRow = findMessageRow(page, QStringLiteral("event-evt-bot-1"));
        QVERIFY(botRow);
        auto* replyButton = botRow->findChild<QPushButton*>(QStringLiteral("chatReplyButton"));
        QVERIFY(replyButton && replyButton->isVisible());
        replyButton->click();
        settle();
        auto* replyBar = page.findChild<QWidget*>(QStringLiteral("chatReplyBar"));
        auto* replyLabel = page.findChild<QLabel*>(QStringLiteral("chatReplyLabel"));
        QVERIFY(replyBar && replyBar->isVisible());
        QVERIFY(replyLabel && replyLabel->text().contains(QStringLiteral("Junior A")));
        auto* input = page.findChild<QPlainTextEdit*>(QStringLiteral("chatComposerInput"));
        auto* send = page.findChild<QPushButton*>(QStringLiteral("chatSendButton"));
        QVERIFY(input && send);
        input->setPlainText(QStringLiteral("follow up from UI"));
        settle(10);
        send->click();
        settle();
        QVERIFY(input->toPlainText().isEmpty());
        QVERIFY(!replyBar->isVisible());
        const TeamChatEvent* replyEvent = findEvent(runner.chatEvents(), QStringLiteral("user"),
                                                    QStringLiteral("follow up from UI"));
        QVERIFY(replyEvent);
        QCOMPARE(replyEvent->replyToId, QStringLiteral("evt-bot-1"));
        QCOMPARE(replyEvent->data.value(QStringLiteral("replyToName")).toString(), QStringLiteral("Junior A"));
        QCOMPARE(replyEvent->targetRoleId, QStringLiteral("junior-a"));
        QTRY_VERIFY_WITH_TIMEOUT(!runner.roleRunning(QStringLiteral("junior-a")), 12000);

        // @mention picker inserts a tag; sending a mention routes directly.
        auto* mentionButton = page.findChild<QPushButton*>(QStringLiteral("chatMentionButton"));
        QVERIFY(mentionButton && mentionButton->isVisible());
        mentionButton->click();
        settle();
        auto* mentionMenu = page.findChild<QMenu*>(QStringLiteral("chatMentionMenu"));
        QVERIFY(mentionMenu);
        QAction* mentionAction = nullptr;
        for (QAction* action : mentionMenu->actions()) {
            if (action->objectName() == QStringLiteral("chatMentionAction_junior-b"))
                mentionAction = action;
        }
        QVERIFY(mentionAction);
        mentionAction->trigger();
        mentionMenu->close();
        settle();
        QVERIFY(input->toPlainText().contains(QStringLiteral("@Junior B ")));
        input->setPlainText(QStringLiteral("@Junior B check T2"));
        settle(10);
        send->click();
        settle();
        const TeamChatEvent* mentionEvent = findEvent(runner.chatEvents(), QStringLiteral("user"),
                                                      QStringLiteral("check T2"));
        QVERIFY(mentionEvent);
        QCOMPARE(mentionEvent->targetRoleId, QStringLiteral("junior-b"));
        QTRY_VERIFY_WITH_TIMEOUT(!runner.roleRunning(QStringLiteral("junior-b")), 12000);

        // Create-bot dialog creates a sub-bot from the UI.
        auto* createBotButton = page.findChild<QPushButton*>(QStringLiteral("chatCreateBotButton"));
        QVERIFY(createBotButton && createBotButton->isVisible());
        bool dialogHandled = false;
        QTimer::singleShot(50, &page, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            auto* nameEdit = dialog->findChild<QLineEdit*>(QStringLiteral("chatBotNameEdit"));
            auto* parentCombo = dialog->findChild<QComboBox*>(QStringLiteral("chatBotParentCombo"));
            auto* promptEdit = dialog->findChild<QPlainTextEdit*>(QStringLiteral("chatBotPromptEdit"));
            auto* confirm = dialog->findChild<QPushButton*>(QStringLiteral("chatBotCreateConfirm"));
            if (!nameEdit || !parentCombo || !confirm) return;
            nameEdit->setText(QStringLiteral("UiHelper"));
            const int parentIndex = parentCombo->findData(QStringLiteral("junior-a"));
            if (parentIndex >= 0) parentCombo->setCurrentIndex(parentIndex);
            if (promptEdit) promptEdit->setPlainText(QStringLiteral("Help with UI work"));
            dialogHandled = true;
            confirm->click();
        });
        createBotButton->click();
        settle();
        QVERIFY(dialogHandled);
        QString uiBotId;
        for (const Role& r : runner.roles()) {
            if (r.name == QStringLiteral("UiHelper")) {
                uiBotId = r.id;
                QCOMPARE(r.parentId, QStringLiteral("junior-a"));
                QCOMPARE(r.createdBy, QStringLiteral("junior-a"));
            }
        }
        QVERIFY(!uiBotId.isEmpty());
        QPushButton* uiBotItem = nullptr;
        for (QPushButton* item : page.findChildren<QPushButton*>(QStringLiteral("chatRoleItem"))) {
            if (item->isVisible() && item->property("roleId").toString() == uiBotId) uiBotItem = item;
        }
        QVERIFY(uiBotItem);
        QCOMPARE(uiBotItem->property("roleParentId").toString(), QStringLiteral("junior-a"));

        // #tickets renders the live board as generative UI plus ticket cards.
        auto* ticketsButton = page.findChild<QPushButton*>(QStringLiteral("chatChannelTickets"));
        QVERIFY(ticketsButton);
        ticketsButton->click();
        settle();
        QCOMPARE(headerTitle->text(), QStringLiteral("tickets"));
        QWidget* boardCard = nullptr;
        for (QWidget* card : page.findChildren<QWidget*>(QStringLiteral("chatGenUiCard"))) {
            if (card->isVisible() && card->property("genUiType").toString() == QStringLiteral("board"))
                boardCard = card;
        }
        QVERIFY(boardCard);
        QVERIFY(boardCard->property("genUiTitle").toString().contains(QStringLiteral("live board")));
        int visibleTicketCards = 0;
        for (QWidget* card : page.findChildren<QWidget*>(QStringLiteral("chatTicketCard"))) {
            if (card->isVisible()) ++visibleTicketCards;
        }
        QCOMPARE(visibleTicketCards, 3);
        auto* ticketOpen = page.findChild<QPushButton*>(QStringLiteral("chatTicketOpen"));
        QVERIFY(ticketOpen && !ticketOpen->isVisible());
        QPushButton* retryAction = nullptr;
        for (QPushButton* button : boardCard->findChildren<QPushButton*>(QStringLiteral("chatGenUiAction"))) {
            if (button->property("genUiAction").toString() == QStringLiteral("retry_ticket")
                && button->property("genUiTarget").toString() == QStringLiteral("T2"))
                retryAction = button;
        }
        QVERIFY(retryAction && retryAction->isVisible());
        retryAction->click();
        settle();
        for (const Ticket& t : runner.tickets()) {
            if (t.id == QStringLiteral("T2")) QCOMPARE(t.status, TicketStatus::Waiting);
        }
        page.grab().save(QStringLiteral("/tmp/opencode/team-chat-grok-tickets.png"));

        // #projects tracks every workspace with generative UI and switches projects.
        projectsButton->click();
        settle();
        QCOMPARE(headerTitle->text(), QStringLiteral("projects"));
        QWidget* projectsCard = nullptr;
        for (QWidget* card : page.findChildren<QWidget*>(QStringLiteral("chatGenUiCard"))) {
            if (card->isVisible() && card->property("genUiTitle").toString() == QStringLiteral("Projects"))
                projectsCard = card;
        }
        QVERIFY(projectsCard);
        QVERIFY(anyVisibleLabelContains(*projectsCard, QStringLiteral("Grok Team")));
        QVERIFY(anyVisibleLabelContains(*projectsCard, QStringLiteral("Second Team")));
        page.grab().save(QStringLiteral("/tmp/opencode/team-chat-grok-projects.png"));
        QPushButton* switchAction = nullptr;
        for (QPushButton* button : projectsCard->findChildren<QPushButton*>(QStringLiteral("chatGenUiAction"))) {
            if (button->property("genUiAction").toString() == QStringLiteral("switch_project")
                && button->property("genUiTarget").toString() == QStringLiteral("grok-ui-2"))
                switchAction = button;
        }
        QVERIFY(switchAction && switchAction->isVisible());
        switchAction->click();
        settle();
        QCOMPARE(runner.project().id, QStringLiteral("grok-ui-2"));
        auto* workspaceName = page.findChild<QLabel*>(QStringLiteral("chatWorkspaceName"));
        QVERIFY(workspaceName);
        QCOMPARE(workspaceName->text(), QStringLiteral("Second Team"));
        runner.setPaused(true);
    }
};

QTEST_MAIN(TeamGrokTest)
#include "test_team_grok.moc"
