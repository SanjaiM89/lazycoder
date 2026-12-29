#include "core/settings.h"
#include "service/serviceclient.h"
#include "service/servicecore.h"
#include "ui/settingsdialog.h"

#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QTextBrowser>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <algorithm>
#include <functional>

using namespace lazycoder;

namespace {

QByteArray textSse(const QString &text)
{
  const QJsonObject chunk{{QStringLiteral("choices"),
                           QJsonArray{QJsonObject{{QStringLiteral("delta"),
                                                   QJsonObject{{QStringLiteral("content"), text}}}}}}};
  return "data: " + QJsonDocument(chunk).toJson(QJsonDocument::Compact) + "\n\n"
      + "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
      + "data: [DONE]\n\n";
}

QByteArray toolCallSse(const QString &id, const QString &name, const QJsonObject &args)
{
  const QByteArray arguments = QJsonDocument(args).toJson(QJsonDocument::Compact);
  QJsonArray calls{QJsonObject{
      {QStringLiteral("index"), 0},
      {QStringLiteral("id"), id},
      {QStringLiteral("type"), QStringLiteral("function")},
      {QStringLiteral("function"), QJsonObject{{QStringLiteral("name"), name},
                                               {QStringLiteral("arguments"), QString::fromUtf8(arguments)}}}}};
  const QJsonObject chunk{{QStringLiteral("choices"),
                           QJsonArray{QJsonObject{{QStringLiteral("delta"),
                                                   QJsonObject{{QStringLiteral("tool_calls"), calls}}}}}}};
  return "data: " + QJsonDocument(chunk).toJson(QJsonDocument::Compact) + "\n\n"
      + "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"tool_calls\"}]}\n\n"
      + "data: [DONE]\n\n";
}

bool waitUntil(const std::function<bool()> &predicate, int timeoutMs = 6000)
{
  QElapsedTimer clock;
  clock.start();
  while (clock.elapsed() < timeoutMs) {
    if (predicate()) return true;
    QTest::qWait(30);
  }
  return predicate();
}

class SettingsBotHttpServer : public QObject {
public:
  struct Reply {
    int status = 200;
    QByteArray body = "{}";
    QByteArray contentType = "application/json";
  };

  explicit SettingsBotHttpServer(QObject *parent = nullptr) : QObject(parent)
  {
    connect(&server_, &QTcpServer::newConnection, this, [this] {
      while (QTcpSocket *socket = server_.nextPendingConnection()) {
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
          buffers_.remove(socket);
          answered_.remove(socket);
          socket->deleteLater();
        });
      }
    });
  }
  bool listen() { return server_.listen(QHostAddress::LocalHost); }
  QString baseUrl() const { return QStringLiteral("http://127.0.0.1:%1").arg(server_.serverPort()); }

  std::function<Reply(const QByteArray &method, const QByteArray &target,
                      const QByteArray &body)> handler;
  QVector<QPair<QByteArray, QByteArray>> requests;
  QVector<QByteArray> postedBodies;

private:
  void read(QTcpSocket *socket)
  {
    if (answered_.contains(socket)) {
      socket->readAll();
      return;
    }
    QByteArray &buffer = buffers_[socket];
    buffer += socket->readAll();
    const int headerEnd = buffer.indexOf("\r\n\r\n");
    if (headerEnd < 0) return;
    const QByteArray head = buffer.left(headerEnd);
    const QList<QByteArray> lines = head.split('\n');
    if (lines.isEmpty()) return;
    const QList<QByteArray> requestLine = lines.first().trimmed().split(' ');
    if (requestLine.size() < 2) return;
    int contentLength = 0;
    for (int i = 1; i < lines.size(); ++i) {
      const QByteArray line = lines.at(i).trimmed();
      const int colon = line.indexOf(':');
      if (colon <= 0) continue;
      if (line.left(colon).trimmed().toLower() == "content-length")
        contentLength = line.mid(colon + 1).trimmed().toInt();
    }
    const int bodyStart = headerEnd + 4;
    if (buffer.size() - bodyStart < contentLength) return;
    const QByteArray body = buffer.mid(bodyStart, contentLength);
    answered_.insert(socket);
    requests.append({requestLine.at(0), requestLine.at(1)});
    if (requestLine.at(0) == "POST") postedBodies.append(body);
    Reply reply;
    if (handler) reply = handler(requestLine.at(0), requestLine.at(1), body);
    const QByteArray statusText = reply.status == 200 ? "OK" : "Error";
    socket->write("HTTP/1.1 " + QByteArray::number(reply.status) + " " + statusText
                  + "\r\nContent-Type: " + reply.contentType + "\r\nContent-Length: "
                  + QByteArray::number(reply.body.size()) + "\r\nConnection: close\r\n\r\n"
                  + reply.body);
    socket->flush();
    socket->disconnectFromHost();
  }

  QTcpServer server_;
  QHash<QTcpSocket *, QByteArray> buffers_;
  QSet<QTcpSocket *> answered_;
};

QLabel *findLabelStartsWith(QWidget &dialog, const QString &prefix, const QString &text = QString())
{
  for (QLabel *label : dialog.findChildren<QLabel *>()) {
    if (label->objectName().startsWith(prefix)
        && (text.isEmpty() || label->text() == text || label->text().contains(text)))
      return label;
  }
  return nullptr;
}

} // namespace

class TestIntegrationsSettings : public QObject {
  Q_OBJECT
private slots:
  void integrationsLauncherWizardAndMultiBotManagement()
  {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    QVERIFY(QDir().mkpath(QStringLiteral("/tmp/opencode")));
    qputenv("LAZYCODER_USER_DATA", tmp.path().toUtf8());
    SettingsBotHttpServer server;
    QString activePairingCode;
    QSet<QString> handledPairingCodes;
    server.handler = [&](const QByteArray &method, const QByteArray &target,
                         const QByteArray &body) -> SettingsBotHttpServer::Reply {
      if (target.startsWith("/auth.test")) {
        if (body.isEmpty() && !QString::fromUtf8(target).contains(QStringLiteral("bad")))
          return {200, R"({"ok":true,"user":"lazybot"})"};
        return {200, R"({"ok":false,"error":"invalid_auth"})"};
      }
      if (target.startsWith("/chat.postMessage")) return {200, R"({"ok":true,"ts":"1.0"})"};
      if (target.startsWith("/conversations.history")) return {200, R"({"ok":true,"messages":[]})"};
      if (target.startsWith("/users/@me")) return {200, R"({"id":"bot-1","username":"lazy"})"};
      if (target == "/channels/D1") return {200, R"({"id":"D1","type":0})"};
      if (target.startsWith("/channels/D1/messages")) {
        if (method == "GET") return {200, R"([])"};
        return {200, R"({"id":"2000"})"};
      }
      if (target.startsWith("/oauth/token"))
        return {200, R"({"access_token":"arattai-token","expires_in":3600})"};
      if (target.startsWith("/channels/CT_1/messages")) return {200, R"({"id":"m1"})"};
      if (target.contains("/getMe"))
        return {200, R"({"ok":true,"result":{"id":1,"username":"lazy_ui_bot"}})"};
      if (target.contains("/getUpdates")) {
        if (!activePairingCode.isEmpty() && !handledPairingCodes.contains(activePairingCode)) {
          handledPairingCodes.insert(activePairingCode);
          const int chatId = 555 + handledPairingCodes.size();
          const QString update = QStringLiteral(
              "{\"ok\":true,\"result\":[{\"update_id\":1,\"message\":{\"chat\":{\"id\":%1},"
              "\"text\":\"/pair %2\",\"from\":{\"username\":\"tester\"}}}]}")
              .arg(chatId).arg(activePairingCode);
          return {200, update.toUtf8()};
        }
        return {200, R"({"ok":true,"result":[]})"};
      }
      if (target.contains("/sendMessage")) return {200, R"({"ok":true,"result":{"message_id":1}})"};
      return {404, R"({"error":"not_found"})"};
    };
    QVERIFY(server.listen());
    qputenv("LAZYCODER_SLACK_API_URL", server.baseUrl().toUtf8());
    qputenv("LAZYCODER_SLACK_POLL_MS", "50");
    qputenv("LAZYCODER_DISCORD_API_URL", server.baseUrl().toUtf8());
    qputenv("LAZYCODER_DISCORD_POLL_MS", "50");
    qputenv("LAZYCODER_ARATTAI_API_URL", server.baseUrl().toUtf8());
    qputenv("LAZYCODER_ARATTAI_TOKEN_URL",
            (server.baseUrl() + QStringLiteral("/oauth/token")).toUtf8());
    qputenv("LAZYCODER_TELEGRAM_API_URL", server.baseUrl().toUtf8());
    qputenv("LAZYCODER_TELEGRAM_POLL_MS", "40");

    service::ServiceCore core(tmp.path() + QStringLiteral("/settings-bots.sqlite"));
    QString error;
    QVERIFY2(core.start(&error), qPrintable(error));
    service::ServiceClient client;
    client.connectAsync();
    QTRY_VERIFY_WITH_TIMEOUT(client.isConnected(), 3000);

    AppSettings settings;
    SettingsDialog dialog(&settings, QString(), nullptr, tmp.path(), &client);
    dialog.resize(1220, 980);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("integrations"));
    auto *nav = dialog.findChild<QListWidget *>(QStringLiteral("settingsNav"));
    QVERIFY(nav);
    QCOMPARE(nav->currentRow(), 12);
    dialog.setTab(QStringLiteral("bots"));
    QCOMPARE(nav->currentRow(), 12);
    dialog.setTab(QStringLiteral("integrations"));

    auto *serviceStatus = dialog.findChild<QLabel *>(QStringLiteral("integrationsServiceStatus"));
    QVERIFY(serviceStatus);
    QTRY_VERIFY_WITH_TIMEOUT(serviceStatus->text().contains(QStringLiteral("Background service connected")), 3000);

    // App launcher lists every app with a logo card.
    for (const QString &platform : {QStringLiteral("Telegram"), QStringLiteral("Slack"),
                                    QStringLiteral("Discord"), QStringLiteral("Arattai")}) {
      auto *card = dialog.findChild<QPushButton *>(QStringLiteral("integrationAppCard") + platform);
      QVERIFY2(card, qPrintable(platform));
      QVERIFY(card->isVisible());
      QVERIFY(card->accessibleName().contains(platform));
      QCOMPARE(card->property("platform").toString(), platform.toLower());
      QVERIFY(card->property("statusText").toString().contains(QStringLiteral("Not connected")));
    }
    for (const QString &platform : {QStringLiteral("telegram"), QStringLiteral("slack"),
                                    QStringLiteral("discord"), QStringLiteral("arattai")}) {
      QVERIFY2(QFile::exists(QStringLiteral(":/resources/integrations/%1.svg").arg(platform)),
               qPrintable(platform));
    }
    auto *launcher = dialog.findChild<QWidget *>(QStringLiteral("integrationsLauncherPage"));
    QVERIFY(launcher && launcher->isVisible());
    QTest::qWait(350);
    QVERIFY(dialog.grab().save(QStringLiteral("/tmp/opencode/integrations-launcher.png")));

    // Telegram wizard: validation, animated step transition, pairing, success tick and starter.
    auto *telegramCard = dialog.findChild<QPushButton *>(QStringLiteral("integrationAppCardTelegram"));
    QVERIFY(telegramCard);
    telegramCard->click();
    auto *appPage = dialog.findChild<QWidget *>(QStringLiteral("integrationsAppPage"));
    QVERIFY(appPage && appPage->isVisible());
    auto *appTitle = dialog.findChild<QLabel *>(QStringLiteral("integrationAppTitle"));
    QVERIFY(appTitle && appTitle->text().contains(QStringLiteral("Telegram")));
    auto *emptyLabel = dialog.findChild<QLabel *>(QStringLiteral("integrationBotsEmpty"));
    QVERIFY(emptyLabel);
    auto *addBot = dialog.findChild<QPushButton *>(QStringLiteral("integrationAddBot"));
    QVERIFY(addBot);
    addBot->click();
    auto *wizardPage = dialog.findChild<QWidget *>(QStringLiteral("integrationsWizardPage"));
    QVERIFY(wizardPage && wizardPage->isVisible());
    auto *steps = dialog.findChild<QStackedWidget *>(QStringLiteral("integrationWizardSteps"));
    QVERIFY(steps);
    QCOMPARE(steps->currentIndex(), 0);
    auto *next = dialog.findChild<QPushButton *>(QStringLiteral("integrationWizardNext"));
    QVERIFY(next);
    QVERIFY(next->text().contains(QStringLiteral("Next")));
    auto *wizardError = dialog.findChild<QLabel *>(QStringLiteral("integrationWizardError"));
    QVERIFY(wizardError);
    next->click();
    QVERIFY(wizardError->isVisible());
    QVERIFY(wizardError->text().contains(QStringLiteral("Telegram bot token")));
    QCOMPARE(steps->currentIndex(), 0);

    dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardName"))->setText(QStringLiteral("Support"));
    dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardToken"))->setText(QStringLiteral("123:abc"));
    dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardStarter"))->setText(QStringLiteral("Hello from UI"));
    QTest::qWait(350);
    QVERIFY(dialog.grab().save(QStringLiteral("/tmp/opencode/integrations-wizard-details.png")));
    next->click();
    QCOMPARE(steps->currentIndex(), 1);
    auto *summary = dialog.findChild<QLabel *>(QStringLiteral("integrationWizardSummary"));
    QVERIFY(summary);
    QVERIFY(summary->text().contains(QStringLiteral("Support")));
    QVERIFY(summary->text().contains(QStringLiteral("Hello from UI")));
    QVERIFY(next->text().contains(QStringLiteral("Verify")));
    QTest::qWait(350);
    QVERIFY(dialog.grab().save(QStringLiteral("/tmp/opencode/integrations-wizard-verify.png")));

    next->click();
    auto *pairingBox = dialog.findChild<QWidget *>(QStringLiteral("integrationWizardPairingBox"));
    auto *pairingCodeLabel = dialog.findChild<QLabel *>(QStringLiteral("integrationWizardPairingCode"));
    QVERIFY(pairingBox && pairingCodeLabel);
    QVERIFY(waitUntil([&] { return pairingBox->isVisible() && pairingCodeLabel->text().size() == 6; }, 6000));
    QVERIFY(pairingCodeLabel->text().toInt() > 0);
    activePairingCode = pairingCodeLabel->text();
    auto *successTitle = dialog.findChild<QLabel *>(QStringLiteral("integrationSuccessTitle"));
    QVERIFY(successTitle);
    QVERIFY(waitUntil([&] { return steps->currentIndex() == 2
                               && successTitle->text() == QStringLiteral("Successfully connected"); }, 8000));
    auto *successTick = dialog.findChild<QWidget *>(QStringLiteral("integrationSuccessTick"));
    QVERIFY(successTick);
    QVERIFY(waitUntil([&] { return successTick->property("progress").toReal() > 0.85; }, 2000));
    auto *starterLabel = dialog.findChild<QLabel *>(QStringLiteral("integrationSuccessStarter"));
    QVERIFY(starterLabel && starterLabel->text().contains(QStringLiteral("Hello from UI")));
    QVERIFY(std::any_of(server.postedBodies.begin(), server.postedBodies.end(), [](const QByteArray &body) {
      return body.contains("Hello from UI") && body.contains("chat_id");
    }));
    QVERIFY(dialog.grab().save(QStringLiteral("/tmp/opencode/integrations-wizard-success.png")));

    auto *done = dialog.findChild<QPushButton *>(QStringLiteral("integrationSuccessDone"));
    QVERIFY(done);
    done->click();
    QVERIFY(waitUntil([&] { return appPage->isVisible(); }, 2000));
    QVERIFY(waitUntil([&] { return findLabelStartsWith(dialog, QStringLiteral("integrationBotName_"),
                                                       QStringLiteral("Support")) != nullptr; }, 3000));
    QLabel *tgName = findLabelStartsWith(dialog, QStringLiteral("integrationBotName_"), QStringLiteral("Support"));
    QVERIFY(tgName);
    const QString tgId = tgName->objectName().mid(QString::fromLatin1("integrationBotName_").size());
    auto *tgStatus = dialog.findChild<QLabel *>(QStringLiteral("integrationBotStatus_") + tgId);
    QVERIFY(tgStatus && tgStatus->text() == QStringLiteral("Connected"));
    QVERIFY(telegramCard->property("statusText").toString().contains(QStringLiteral("1 bot")));

    // Back to launcher, then add two Slack bots to the same app.
    dialog.findChild<QPushButton *>(QStringLiteral("integrationBackToApps"))->click();
    QVERIFY(waitUntil([&] { return launcher->isVisible(); }, 2000));
    auto *slackCard = dialog.findChild<QPushButton *>(QStringLiteral("integrationAppCardSlack"));
    QVERIFY(slackCard);
    slackCard->click();
    QVERIFY(waitUntil([&] { return appPage->isVisible(); }, 2000));
    QVERIFY(appTitle->text().contains(QStringLiteral("Slack")));

    const auto addSlackBot = [&](const QString &name, const QString &token, const QString &channels,
                                 const QString &starter) {
      auto *add = dialog.findChild<QPushButton *>(QStringLiteral("integrationAddBot"));
      if (!add) return false;
      add->click();
      if (steps->currentIndex() != 0) return false;
      dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardName"))->setText(name);
      dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardToken"))->setText(token);
      dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardChannels"))->setText(channels);
      dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardStarter"))->setText(starter);
      auto *n = dialog.findChild<QPushButton *>(QStringLiteral("integrationWizardNext"));
      if (!n) return false;
      n->click();
      if (steps->currentIndex() != 1) return false;
      n->click();
      return waitUntil([&] { return steps->currentIndex() == 2
                                 && successTitle->text() == QStringLiteral("Successfully connected"); }, 6000);
    };
    QVERIFY(addSlackBot(QStringLiteral("Slack One"), QStringLiteral("xoxb-one"),
                        QStringLiteral("C1, C2"), QStringLiteral("Hello Slack UI")));
    done->click();
    QVERIFY(waitUntil([&] { return appPage->isVisible()
                               && findLabelStartsWith(dialog, QStringLiteral("integrationBotName_"),
                                                      QStringLiteral("Slack One")) != nullptr; }, 3000));
    QVERIFY(addSlackBot(QStringLiteral("Slack Two"), QStringLiteral("xoxb-two"),
                        QStringLiteral("C2"), QStringLiteral("Hello Slack Two")));
    done->click();
    QVERIFY(waitUntil([&] {
      return findLabelStartsWith(dialog, QStringLiteral("integrationBotName_"), QStringLiteral("Slack One")) != nullptr
          && findLabelStartsWith(dialog, QStringLiteral("integrationBotName_"), QStringLiteral("Slack Two")) != nullptr;
    }, 3000));
    QLabel *slackOneName = findLabelStartsWith(dialog, QStringLiteral("integrationBotName_"), QStringLiteral("Slack One"));
    QLabel *slackTwoName = findLabelStartsWith(dialog, QStringLiteral("integrationBotName_"), QStringLiteral("Slack Two"));
    const QString slackOneId = slackOneName->objectName().mid(QString::fromLatin1("integrationBotName_").size());
    const QString slackTwoId = slackTwoName->objectName().mid(QString::fromLatin1("integrationBotName_").size());
    QVERIFY(slackOneId != slackTwoId);
    QVERIFY(slackCard->property("statusText").toString().contains(QStringLiteral("2 bots")));
    QVERIFY(slackCard->property("statusText").toString().contains(QStringLiteral("2 connected")));
    QTest::qWait(350);
    QVERIFY(dialog.grab().save(QStringLiteral("/tmp/opencode/integrations-app-bots.png")));

    // Pause and resume the second bot.
    auto *toggleTwo = dialog.findChild<QPushButton *>(QStringLiteral("integrationBotToggle_") + slackTwoId);
    QVERIFY(toggleTwo);
    toggleTwo->click();
    QVERIFY(waitUntil([&] {
      auto *status = dialog.findChild<QLabel *>(QStringLiteral("integrationBotStatus_") + slackTwoId);
      return status && status->text() == QStringLiteral("Paused");
    }, 3000));
    auto *toggleTwoAgain = dialog.findChild<QPushButton *>(QStringLiteral("integrationBotToggle_") + slackTwoId);
    QVERIFY(toggleTwoAgain);
    toggleTwoAgain->click();
    QVERIFY(waitUntil([&] {
      auto *status = dialog.findChild<QLabel *>(QStringLiteral("integrationBotStatus_") + slackTwoId);
      return status && status->text() == QStringLiteral("Connected");
    }, 3000));

    // Test message and toast feedback.
    QSignalSpy toastSpy(&dialog, &SettingsDialog::toastRequested);
    auto *testOne = dialog.findChild<QPushButton *>(QStringLiteral("integrationBotTest_") + slackOneId);
    QVERIFY(testOne);
    testOne->click();
    QVERIFY(waitUntil([&] {
      return toastSpy.count() > 0 && toastSpy.last().at(0).toString().contains(QStringLiteral("Test message queued"));
    }, 3000));
    QVERIFY(waitUntil([&] {
      return std::any_of(server.postedBodies.begin(), server.postedBodies.end(), [](const QByteArray &body) {
        return body.contains("LazyCoder is connected to Slack.");
      });
    }, 3000));

    // Edit the first bot and re-verify with a new starter message.
    auto *editOne = dialog.findChild<QPushButton *>(QStringLiteral("integrationBotEdit_") + slackOneId);
    QVERIFY(editOne);
    editOne->click();
    QVERIFY(waitUntil([&] { return wizardPage->isVisible(); }, 2000));
    auto *nameEdit = dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardName"));
    auto *tokenEdit = dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardToken"));
    auto *channelsEdit = dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardChannels"));
    QVERIFY(nameEdit && nameEdit->text() == QStringLiteral("Slack One"));
    QVERIFY(tokenEdit && tokenEdit->placeholderText().contains(QStringLiteral("Leave blank")));
    QVERIFY(channelsEdit && channelsEdit->text().contains(QStringLiteral("C1")));
    dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardStarter"))->setText(QStringLiteral("Updated starter"));
    next->click();
    QCOMPARE(steps->currentIndex(), 1);
    next->click();
    QVERIFY(waitUntil([&] { return steps->currentIndex() == 2
                               && starterLabel->text().contains(QStringLiteral("Updated starter")); }, 6000));
    QVERIFY(std::any_of(server.postedBodies.begin(), server.postedBodies.end(), [](const QByteArray &body) {
      return body.contains("Updated starter");
    }));
    done->click();
    QVERIFY(waitUntil([&] {
      auto *meta = dialog.findChild<QLabel *>(QStringLiteral("integrationBotMeta_") + slackOneId);
      return appPage->isVisible() && meta && meta->text().contains(QStringLiteral("Updated starter"));
    }, 3000));

    // Delete the second bot while the first remains connected.
    auto *deleteTwo = dialog.findChild<QPushButton *>(QStringLiteral("integrationBotDelete_") + slackTwoId);
    QVERIFY(deleteTwo);
    deleteTwo->click();
    QVERIFY(waitUntil([&] {
      return findLabelStartsWith(dialog, QStringLiteral("integrationBotName_"), QStringLiteral("Slack Two")) == nullptr;
    }, 3000));
    QVERIFY(findLabelStartsWith(dialog, QStringLiteral("integrationBotName_"), QStringLiteral("Slack One")) != nullptr);
    QVERIFY(waitUntil([&] { return slackCard->property("statusText").toString().contains(QStringLiteral("1 bot")); }, 2000));

    dialog.findChild<QPushButton *>(QStringLiteral("integrationBackToApps"))->click();
    QVERIFY(waitUntil([&] { return launcher->isVisible(); }, 2000));
    QVERIFY(waitUntil([&] { return telegramCard->property("statusText").toString().contains(QStringLiteral("1 bot"))
                               && slackCard->property("statusText").toString().contains(QStringLiteral("1 bot")); }, 2000));
    QTest::qWait(350);
    QVERIFY(dialog.grab().save(QStringLiteral("/tmp/opencode/integrations-launcher-connected.png")));

    dialog.hide();
    client.disconnectFromService();
    core.stop();
    for (const char *name : {"LAZYCODER_SLACK_API_URL", "LAZYCODER_SLACK_POLL_MS",
                             "LAZYCODER_DISCORD_API_URL", "LAZYCODER_DISCORD_POLL_MS",
                             "LAZYCODER_ARATTAI_API_URL", "LAZYCODER_ARATTAI_TOKEN_URL",
                             "LAZYCODER_TELEGRAM_API_URL", "LAZYCODER_TELEGRAM_POLL_MS"})
      qunsetenv(name);
  }

  void wizardReportsVerificationFailureAndAllowsRetry()
  {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    qputenv("LAZYCODER_USER_DATA", tmp.path().toUtf8());
    SettingsBotHttpServer server;
    server.handler = [](const QByteArray &, const QByteArray &target,
                        const QByteArray &) -> SettingsBotHttpServer::Reply {
      if (target.startsWith("/auth.test"))
        return {200, R"({"ok":false,"error":"invalid_auth"})"};
      if (target.startsWith("/chat.postMessage")) return {200, R"({"ok":true,"ts":"1.0"})"};
      if (target.startsWith("/conversations.history")) return {200, R"({"ok":true,"messages":[]})"};
      return {404, R"({"error":"not_found"})"};
    };
    QVERIFY(server.listen());
    qputenv("LAZYCODER_SLACK_API_URL", server.baseUrl().toUtf8());
    qputenv("LAZYCODER_SLACK_POLL_MS", "60");
    service::ServiceCore core(tmp.path() + QStringLiteral("/retry.sqlite"));
    QString error;
    QVERIFY2(core.start(&error), qPrintable(error));
    service::ServiceClient client;
    client.connectAsync();
    QTRY_VERIFY_WITH_TIMEOUT(client.isConnected(), 3000);
    AppSettings settings;
    SettingsDialog dialog(&settings, QString(), nullptr, tmp.path(), &client);
    dialog.resize(1100, 860);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("integrations"));
    dialog.findChild<QPushButton *>(QStringLiteral("integrationAppCardSlack"))->click();
    QVERIFY(waitUntil([&] {
      auto *page = dialog.findChild<QWidget *>(QStringLiteral("integrationsAppPage"));
      return page && page->isVisible();
    }, 2000));
    dialog.findChild<QPushButton *>(QStringLiteral("integrationAddBot"))->click();
    auto *steps = dialog.findChild<QStackedWidget *>(QStringLiteral("integrationWizardSteps"));
    auto *next = dialog.findChild<QPushButton *>(QStringLiteral("integrationWizardNext"));
    QVERIFY(steps && next);
    dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardToken"))->setText(QStringLiteral("xoxb-bad"));
    dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardChannels"))->setText(QStringLiteral("C1"));
    next->click();
    QCOMPARE(steps->currentIndex(), 1);
    next->click();
    auto *verifyError = dialog.findChild<QLabel *>(QStringLiteral("integrationWizardVerifyError"));
    QVERIFY(verifyError);
    QVERIFY(waitUntil([&] { return verifyError->isVisible()
                                 && verifyError->text().contains(QStringLiteral("invalid_auth")); }, 6000));
    QVERIFY(next->isEnabled());
    QVERIFY(next->text().contains(QStringLiteral("Try again")));
    QCOMPARE(steps->currentIndex(), 1);
    const QJsonObject listed = client.requestSync(QStringLiteral("integration_bots_list"), {});
    QCOMPARE(listed.value(QStringLiteral("result")).toObject()
                 .value(QStringLiteral("bots")).toArray().size(), 0);
    dialog.hide();
    client.disconnectFromService();
    core.stop();
    qunsetenv("LAZYCODER_SLACK_API_URL");
    qunsetenv("LAZYCODER_SLACK_POLL_MS");
  }

  void assistantChatsWithAnyModelAndConnectsBotWithTools()
  {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    qputenv("LAZYCODER_USER_DATA", tmp.path().toUtf8());
    SettingsBotHttpServer server;
    int chatRequests = 0;
    QVector<QByteArray> chatBodies;
    server.handler = [&](const QByteArray &method, const QByteArray &target,
                         const QByteArray &body) -> SettingsBotHttpServer::Reply {
      if (target.startsWith("/v1/chat/completions")) {
        chatBodies.append(body);
        ++chatRequests;
        if (chatRequests == 1) {
          return {200, toolCallSse(QStringLiteral("call-list"), QStringLiteral("list_integrations"),
                                   QJsonObject{}), "text/event-stream"};
        }
        if (chatRequests == 2) {
          QJsonObject args{{QStringLiteral("platform"), QStringLiteral("slack")},
                           {QStringLiteral("name"), QStringLiteral("AI Bot")},
                           {QStringLiteral("token"), QStringLiteral("xoxb-ai")},
                           {QStringLiteral("channels"), QStringLiteral("C1")},
                           {QStringLiteral("starter_message"), QStringLiteral("Hello from AI")}};
          return {200, toolCallSse(QStringLiteral("call-connect"),
                                   QStringLiteral("verify_and_connect_bot"), args),
                  "text/event-stream"};
        }
        return {200, textSse(QStringLiteral("Connected AI Bot to Slack successfully.")),
                "text/event-stream"};
      }
      if (target.startsWith("/auth.test"))
        return {200, R"({"ok":true,"user":"lazybot"})"};
      if (target.startsWith("/chat.postMessage")) return {200, R"({"ok":true,"ts":"1.0"})"};
      if (target.startsWith("/conversations.history")) return {200, R"({"ok":true,"messages":[]})"};
      return {404, R"({"error":"not_found"})"};
    };
    QVERIFY(server.listen());
    qputenv("LAZYCODER_SLACK_API_URL", server.baseUrl().toUtf8());
    qputenv("LAZYCODER_SLACK_POLL_MS", "80");
    service::ServiceCore core(tmp.path() + QStringLiteral("/assistant.sqlite"));
    QString error;
    QVERIFY2(core.start(&error), qPrintable(error));
    service::ServiceClient client;
    client.connectAsync();
    QTRY_VERIFY_WITH_TIMEOUT(client.isConnected(), 3000);

    AppSettings settings;
    settings.baseUrl = server.baseUrl() + QStringLiteral("/v1");
    settings.model = QStringLiteral("assistant-test-model");
    settings.opencodeModel = QStringLiteral("opencode/test-model");
    SettingsDialog dialog(&settings, QStringLiteral("test-key"), nullptr, tmp.path(), &client);
    dialog.resize(1220, 980);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("integrations"));
    auto *entry = dialog.findChild<QPushButton *>(QStringLiteral("integrationAssistantEntry"));
    QVERIFY(entry);
    entry->click();
    auto *assistantPage = dialog.findChild<QWidget *>(QStringLiteral("integrationsAssistantPage"));
    QVERIFY(assistantPage && assistantPage->isVisible());
    auto *modelCombo = dialog.findChild<QComboBox *>(QStringLiteral("integrationAssistantModel"));
    QVERIFY(modelCombo && modelCombo->count() >= 1);
    int endpointIndex = -1;
    int opencodeIndex = -1;
    for (int i = 0; i < modelCombo->count(); ++i) {
      const QString provider = modelCombo->itemData(i, Qt::UserRole).toString();
      if (provider == QStringLiteral("endpoint")
          && modelCombo->itemData(i, Qt::UserRole + 1).toString() == QStringLiteral("assistant-test-model"))
        endpointIndex = i;
      if (provider == QStringLiteral("opencode")) opencodeIndex = i;
    }
    QVERIFY(endpointIndex >= 0);
    modelCombo->setCurrentIndex(endpointIndex);
    auto *input = dialog.findChild<QLineEdit *>(QStringLiteral("integrationAssistantInput"));
    auto *send = dialog.findChild<QPushButton *>(QStringLiteral("integrationAssistantSend"));
    auto *transcript = dialog.findChild<QTextBrowser *>(QStringLiteral("integrationAssistantTranscript"));
    QVERIFY(input && send && transcript);
    input->setText(QStringLiteral("Connect a Slack bot named AI Bot to C1 using token xoxb-ai"));
    send->click();
    QVERIFY(waitUntil([&] {
      return transcript->toPlainText().contains(QStringLiteral("Connected AI Bot to Slack successfully."));
    }, 8000));
    QVERIFY(chatRequests >= 3);
    QVERIFY(chatBodies.first().contains("list_integrations"));
    QVERIFY(std::any_of(server.postedBodies.begin(), server.postedBodies.end(), [](const QByteArray &body) {
      return body.contains("Hello from AI");
    }));
    const QJsonObject listed = client.requestSync(QStringLiteral("integration_bots_list"), {});
    const QJsonArray bots = listed.value(QStringLiteral("result")).toObject()
                                .value(QStringLiteral("bots")).toArray();
    QCOMPARE(bots.size(), 1);
    QCOMPARE(bots.first().toObject().value(QStringLiteral("name")).toString(), QStringLiteral("AI Bot"));
    QVERIFY(bots.first().toObject().value(QStringLiteral("connected")).toBool());
    QVERIFY(transcript->toPlainText().contains(QStringLiteral("verify_and_connect_bot")));
    QVERIFY(dialog.grab().save(QStringLiteral("/tmp/opencode/integrations-assistant.png")));

    // Opening in the main chat hands off the request with full context.
    QSignalSpy chatSpy(&dialog, &SettingsDialog::openIntegrationChatRequested);
    input->setText(QStringLiteral("Debug my Telegram pairing"));
    dialog.findChild<QPushButton *>(QStringLiteral("integrationAssistantOpenChat"))->click();
    QCOMPARE(chatSpy.count(), 1);
    QVERIFY(chatSpy.at(0).at(0).toString().contains(QStringLiteral("Debug my Telegram pairing")));
    QVERIFY(chatSpy.at(0).at(0).toString().contains(QStringLiteral("AI Bot")));
    QCOMPARE(chatSpy.at(0).at(1).toString(), QStringLiteral("endpoint"));

    // CLI-engine models route through the main chat so the full engine is available.
    if (opencodeIndex >= 0) {
      modelCombo->setCurrentIndex(opencodeIndex);
      input->setText(QStringLiteral("Check all bots"));
      send->click();
      QCOMPARE(chatSpy.count(), 2);
      QCOMPARE(chatSpy.at(1).at(1).toString(), QStringLiteral("opencode"));
      QCOMPARE(chatSpy.at(1).at(2).toString(), QStringLiteral("opencode/test-model"));
      QVERIFY(transcript->toPlainText().contains(QStringLiteral("Opening this in the main chat")));
    }
    dialog.hide();
    client.disconnectFromService();
    core.stop();
    qunsetenv("LAZYCODER_SLACK_API_URL");
    qunsetenv("LAZYCODER_SLACK_POLL_MS");
  }

  void wizardConnectsDiscordAndArattaiBots()
  {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    qputenv("LAZYCODER_USER_DATA", tmp.path().toUtf8());
    SettingsBotHttpServer server;
    server.handler = [&](const QByteArray &method, const QByteArray &target,
                         const QByteArray &) -> SettingsBotHttpServer::Reply {
      if (target.startsWith("/users/@me")) return {200, R"({"id":"bot-1","username":"lazy"})"};
      if (target == "/channels/D1") return {200, R"({"id":"D1","type":0})"};
      if (target.startsWith("/channels/D1/messages")) {
        if (method == "GET") return {200, R"([])"};
        return {200, R"({"id":"2000"})"};
      }
      if (target.startsWith("/oauth/token"))
        return {200, R"({"access_token":"arattai-token","expires_in":3600})"};
      if (target.startsWith("/channels/CT_1/messages")) return {200, R"({"id":"m1"})"};
      return {404, R"({"error":"not_found"})"};
    };
    QVERIFY(server.listen());
    qputenv("LAZYCODER_DISCORD_API_URL", server.baseUrl().toUtf8());
    qputenv("LAZYCODER_DISCORD_POLL_MS", "60");
    qputenv("LAZYCODER_ARATTAI_API_URL", server.baseUrl().toUtf8());
    qputenv("LAZYCODER_ARATTAI_TOKEN_URL",
            (server.baseUrl() + QStringLiteral("/oauth/token")).toUtf8());
    service::ServiceCore core(tmp.path() + QStringLiteral("/discord-arattai.sqlite"));
    QString error;
    QVERIFY2(core.start(&error), qPrintable(error));
    service::ServiceClient client;
    client.connectAsync();
    QTRY_VERIFY_WITH_TIMEOUT(client.isConnected(), 3000);
    AppSettings settings;
    SettingsDialog dialog(&settings, QString(), nullptr, tmp.path(), &client);
    dialog.resize(1120, 880);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("integrations"));
    auto *steps = dialog.findChild<QStackedWidget *>(QStringLiteral("integrationWizardSteps"));
    auto *next = dialog.findChild<QPushButton *>(QStringLiteral("integrationWizardNext"));
    auto *successTitle = dialog.findChild<QLabel *>(QStringLiteral("integrationSuccessTitle"));
    auto *done = dialog.findChild<QPushButton *>(QStringLiteral("integrationSuccessDone"));
    auto *appPage = dialog.findChild<QWidget *>(QStringLiteral("integrationsAppPage"));
    auto *tokenEdit = dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardToken"));
    auto *channelsEdit = dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardChannels"));
    auto *clientIdEdit = dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardClientId"));
    auto *clientSecretEdit = dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardClientSecret"));
    auto *nameEdit = dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardName"));
    auto *starterEdit = dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardStarter"));
    QVERIFY(steps && next && successTitle && done && appPage && tokenEdit && channelsEdit
            && clientIdEdit && clientSecretEdit && nameEdit && starterEdit);

    // Discord
    dialog.findChild<QPushButton *>(QStringLiteral("integrationAppCardDiscord"))->click();
    QVERIFY(waitUntil([&] { return appPage->isVisible(); }, 2000));
    dialog.findChild<QPushButton *>(QStringLiteral("integrationAddBot"))->click();
    QVERIFY(waitUntil([&] { return steps->currentIndex() == 0; }, 1000));
    QVERIFY(tokenEdit->isVisible());
    QVERIFY(channelsEdit->isVisible());
    QVERIFY(!clientIdEdit->isVisible());
    QVERIFY(!clientSecretEdit->isVisible());
    nameEdit->setText(QStringLiteral("Discord UI Bot"));
    tokenEdit->setText(QStringLiteral("discord-one"));
    channelsEdit->setText(QStringLiteral("D1"));
    starterEdit->setText(QStringLiteral("Hello Discord UI"));
    next->click();
    QCOMPARE(steps->currentIndex(), 1);
    next->click();
    QVERIFY(waitUntil([&] { return steps->currentIndex() == 2
                               && successTitle->text() == QStringLiteral("Successfully connected"); }, 6000));
    QVERIFY(dialog.findChild<QLabel *>(QStringLiteral("integrationSuccessStarter"))->text()
                .contains(QStringLiteral("Hello Discord UI")));
    done->click();
    QVERIFY(waitUntil([&] {
      return appPage->isVisible()
          && findLabelStartsWith(dialog, QStringLiteral("integrationBotName_"), QStringLiteral("Discord UI Bot"));
    }, 3000));
    QVERIFY(std::any_of(server.postedBodies.begin(), server.postedBodies.end(), [](const QByteArray &body) {
      return body.contains("Hello Discord UI");
    }));

    // Arattai
    dialog.findChild<QPushButton *>(QStringLiteral("integrationBackToApps"))->click();
    QVERIFY(waitUntil([&] {
      return dialog.findChild<QWidget *>(QStringLiteral("integrationsLauncherPage"))->isVisible();
    }, 2000));
    dialog.findChild<QPushButton *>(QStringLiteral("integrationAppCardArattai"))->click();
    QVERIFY(waitUntil([&] { return appPage->isVisible(); }, 2000));
    dialog.findChild<QPushButton *>(QStringLiteral("integrationAddBot"))->click();
    QVERIFY(waitUntil([&] { return steps->currentIndex() == 0; }, 1000));
    QVERIFY(clientIdEdit->isVisible());
    QVERIFY(clientSecretEdit->isVisible());
    QVERIFY(tokenEdit->isVisible());
    QVERIFY(channelsEdit->isVisible());
    nameEdit->setText(QStringLiteral("Arattai UI Bot"));
    clientIdEdit->setText(QStringLiteral("cid"));
    clientSecretEdit->setText(QStringLiteral("sec"));
    channelsEdit->setText(QStringLiteral("CT_1"));
    starterEdit->setText(QStringLiteral("Hello Arattai UI"));
    next->click();
    QCOMPARE(steps->currentIndex(), 1);
    next->click();
    QVERIFY(waitUntil([&] { return steps->currentIndex() == 2
                               && successTitle->text() == QStringLiteral("Successfully connected"); }, 6000));
    QVERIFY(dialog.findChild<QLabel *>(QStringLiteral("integrationSuccessStarter"))->text()
                .contains(QStringLiteral("Hello Arattai UI")));
    done->click();
    QVERIFY(waitUntil([&] {
      return appPage->isVisible()
          && findLabelStartsWith(dialog, QStringLiteral("integrationBotName_"), QStringLiteral("Arattai UI Bot"));
    }, 3000));
    QVERIFY(std::any_of(server.postedBodies.begin(), server.postedBodies.end(), [](const QByteArray &body) {
      return body.contains("Hello Arattai UI");
    }));
    dialog.hide();
    client.disconnectFromService();
    core.stop();
    qunsetenv("LAZYCODER_DISCORD_API_URL");
    qunsetenv("LAZYCODER_DISCORD_POLL_MS");
    qunsetenv("LAZYCODER_ARATTAI_API_URL");
    qunsetenv("LAZYCODER_ARATTAI_TOKEN_URL");
  }

  void integrationsTabHandlesOfflineService()
  {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    qputenv("LAZYCODER_USER_DATA", tmp.path().toUtf8());
    AppSettings settings;
    SettingsDialog dialog(&settings, QString(), nullptr, tmp.path(), nullptr);
    dialog.resize(1000, 760);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("integrations"));
    auto *serviceStatus = dialog.findChild<QLabel *>(QStringLiteral("integrationsServiceStatus"));
    QVERIFY(serviceStatus);
    QVERIFY(serviceStatus->text().contains(QStringLiteral("Background service offline")));
    auto *slackCard = dialog.findChild<QPushButton *>(QStringLiteral("integrationAppCardSlack"));
    QVERIFY(slackCard && slackCard->isVisible());
    slackCard->click();
    auto *add = dialog.findChild<QPushButton *>(QStringLiteral("integrationAddBot"));
    QVERIFY(add);
    add->click();
    dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardToken"))->setText(QStringLiteral("xoxb-test"));
    dialog.findChild<QLineEdit *>(QStringLiteral("integrationWizardChannels"))->setText(QStringLiteral("C1"));
    auto *next = dialog.findChild<QPushButton *>(QStringLiteral("integrationWizardNext"));
    QVERIFY(next);
    next->click();
    next->click();
    auto *verifyError = dialog.findChild<QLabel *>(QStringLiteral("integrationWizardVerifyError"));
    QVERIFY(verifyError);
    QVERIFY(verifyError->isVisible());
    QVERIFY(verifyError->text().contains(QStringLiteral("background service is offline")));
    dialog.hide();
  }
};

QTEST_MAIN(TestIntegrationsSettings)
#include "test_integrationssettings.moc"
