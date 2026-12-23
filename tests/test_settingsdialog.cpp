#include "ui/settingsdialog.h"

#include "core/paths.h"

#include "ui/authwindow.h"
#include "ui/widgets.h"

#include <QtTest>
#include <QTemporaryDir>
#include <QUrl>
#include <QAbstractButton>
#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSlider>

using namespace lazycoder;

class TestSettingsDialog : public QObject {
  Q_OBJECT
private slots:
  void legacyLocalUserNameIsCleared()
  {
    // The synthetic "Local user" placeholder is not an identity: sanitize
    // clears it (and never invents a replacement).
    AppSettings settings;
    settings.profileName = QStringLiteral("Local user");
    settings.sanitize();
    QVERIFY(settings.profileName.isEmpty());

    AppSettings named;
    named.profileName = QStringLiteral("Ada");
    named.sanitize();
    QCOMPARE(named.profileName, QStringLiteral("Ada"));
  }

  void uiScaleStaysInRange()
  {
    // Whole-UI zoom (QT_SCALE_FACTOR at startup): 0 = automatic, else 80..200.
    AppSettings settings;
    settings.uiScale = 120;
    settings.sanitize();
    QCOMPARE(settings.uiScale, 120);

    settings.uiScale = 0;
    settings.sanitize();
    QCOMPARE(settings.uiScale, 0); // automatic survives the clamp

    settings.uiScale = -5;
    settings.sanitize();
    QCOMPARE(settings.uiScale, 0);

    settings.uiScale = 500;
    settings.sanitize();
    QCOMPARE(settings.uiScale, 200);

    settings.uiScale = 10;
    settings.sanitize();
    QCOMPARE(settings.uiScale, 80);
  }

  void langchainEngineSurvivesSanitize()
  {
    AppSettings settings;
    settings.agentEngine = QStringLiteral("langchain");
    settings.langchainProvider = QStringLiteral("openai-compatible");
    settings.langchainModel = QStringLiteral("gpt-4o-mini");
    settings.langchainTemperature = 5.0;
    settings.langchainMaxTokens = 1;
    settings.sanitize();
    QCOMPARE(settings.agentEngine, QStringLiteral("langchain"));
    QCOMPARE(settings.langchainTemperature, 2.0);
    QCOMPARE(settings.langchainMaxTokens, 128);

    settings.agentEngine = QStringLiteral("not-an-engine");
    settings.sanitize();
    QCOMPARE(settings.agentEngine, QStringLiteral("local"));
  }

  void automaticUiScaleFitsTheScreen()
  {
    // Logical pixels already include the system scale: the extra zoom only
    // fits the interface to the screen size.
    QCOMPARE(metrics::automaticUiScale(0, 0), 100);        // unknown screen
    QCOMPARE(metrics::automaticUiScale(1280, 720), 100);   // small laptop
    QCOMPARE(metrics::automaticUiScale(1858, 1016), 120);
    QCOMPARE(metrics::automaticUiScale(1920, 1080), 120);
    QCOMPARE(metrics::automaticUiScale(3840, 2160), 150);  // 4K: capped
  }

  void screenCacheRoundTrips()
  {
    // The automatic scale is resolved before QApplication exists, from the
    // last seen screen stored in the settings file.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString file = dir.filePath(QStringLiteral("settings.json"));
    AppSettings settings;
    settings.uiScale = 0;
    settings.screenLogicalWidth = 1858;
    settings.screenLogicalHeight = 1016;
    QVERIFY(settings.save(file));
    const AppSettings loaded = AppSettings::load(file);
    QCOMPARE(loaded.uiScale, 0);
    QCOMPARE(loaded.screenLogicalWidth, 1858);
    QCOMPARE(loaded.screenLogicalHeight, 1016);
  }

  void favouriteModelsPersist()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString file = dir.filePath(QStringLiteral("settings.json"));
    AppSettings settings;
    settings.favoriteModels = {QStringLiteral("claude/claude-sonnet-4-5"),
                               QStringLiteral("opencode/muse-ember-1.1-free"),
                               QStringLiteral("claude/claude-sonnet-4-5"),
                               QStringLiteral("  ")};
    settings.sanitize();
    QCOMPARE(settings.favoriteModels,
             (QStringList{QStringLiteral("claude/claude-sonnet-4-5"),
                          QStringLiteral("opencode/muse-ember-1.1-free")}));
    QVERIFY(settings.save(file));
    const AppSettings loaded = AppSettings::load(file);
    QCOMPARE(loaded.favoriteModels, settings.favoriteModels);
  }

  void defaultHouseModelOnlyForNeverChosen()
  {
    // Never picked anything: default to the LangChain engine.
    AppSettings fresh;
    fresh.applyDefaultHouseModel();
    QCOMPARE(fresh.agentEngine, QStringLiteral("langchain"));
    QCOMPARE(fresh.langchainProvider, QStringLiteral("openai-compatible"));
    QVERIFY(fresh.modelChosen);

    // Legacy settings with a previous selection are preserved as-is.
    AppSettings legacy;
    legacy.agentEngine = QStringLiteral("claude");
    legacy.claudeModel = QStringLiteral("claude-sonnet-4-5");
    legacy.applyDefaultHouseModel();
    QCOMPARE(legacy.agentEngine, QStringLiteral("claude"));
    QCOMPARE(legacy.claudeModel, QStringLiteral("claude-sonnet-4-5"));
    QVERIFY(legacy.modelChosen);

    AppSettings endpoint;
    endpoint.model = QStringLiteral("my-endpoint-model");
    endpoint.applyDefaultHouseModel();
    QCOMPARE(endpoint.agentEngine, QStringLiteral("langchain"));
    QCOMPARE(endpoint.langchainModel, QStringLiteral("my-endpoint-model"));
    QCOMPARE(endpoint.model, QStringLiteral("my-endpoint-model"));

    // An explicit house-model choice (SubQ) is never overridden.
    AppSettings chosen;
    chosen.modelChosen = true;
    chosen.agentEngine = QStringLiteral("opencode");
    chosen.opencodeModel = QStringLiteral("opencode/subq-savant-1.4-free");
    chosen.applyDefaultHouseModel();
    QCOMPARE(chosen.opencodeModel, QStringLiteral("opencode/subq-savant-1.4-free"));
  }

  void reasoningEffortLevelsPersist()
  {
    // Provider-reported levels beyond low/medium/high (minimal, xhigh,
    // max) must survive sanitize — previously they silently reset to
    // auto on save/load, so a picked "Max" never stuck (picker chip
    // showed Auto again on the next open).
    for (const char *level : {"auto", "minimal", "low", "medium", "high", "xhigh", "max"}) {
      AppSettings settings;
      settings.reasoningEffort = QString::fromLatin1(level);
      settings.sanitize();
      QCOMPARE(settings.reasoningEffort, QString::fromLatin1(level));
    }
    AppSettings bogus;
    bogus.reasoningEffort = QStringLiteral("turbo");
    bogus.sanitize();
    QCOMPARE(bogus.reasoningEffort, QStringLiteral("auto"));
    AppSettings mixed;
    mixed.reasoningEffort = QStringLiteral(" Max ");
    mixed.sanitize();
    QCOMPARE(mixed.reasoningEffort, QStringLiteral("max"));
  }

  void favouriteModelsPersistAndNormalise()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString file = dir.filePath(QStringLiteral("settings.json"));
    AppSettings settings;
    settings.favoriteModels = {QStringLiteral("  openai/gpt-4o  "),
                               QStringLiteral("openai/gpt-4o"),
                               QString(),
                               QStringLiteral("claude/claude-sonnet-4-5"),
                               QString(300, QLatin1Char('x'))};
    settings.sanitize();
    QCOMPARE(settings.favoriteModels.size(), 3);
    QCOMPARE(settings.favoriteModels.at(0), QStringLiteral("openai/gpt-4o"));
    QCOMPARE(settings.favoriteModels.at(1), QStringLiteral("claude/claude-sonnet-4-5"));
    QCOMPARE(settings.favoriteModels.at(2).size(), 240);
    QVERIFY(settings.save(file));
    const AppSettings loaded = AppSettings::load(file);
    QCOMPARE(loaded.favoriteModels, settings.favoriteModels);
  }

  void loopbackCallbackParsesToken()
  {
    QString token;
    QVERIFY(parseLoopbackAuthCallback(
        QUrl(QStringLiteral("http://127.0.0.1:54321/auth/callback?token=abc&state=s1")),
        QStringLiteral("s1"), &token));
    QCOMPARE(token, QStringLiteral("abc"));

    QVERIFY(parseLoopbackAuthCallback(
        QUrl(QStringLiteral("http://127.0.0.1:54321/auth/callback?access_token=xyz")), QString(), &token));
    QCOMPARE(token, QStringLiteral("xyz"));

    QVERIFY(parseLoopbackAuthCallback(
        QUrl(QStringLiteral("http://127.0.0.1:54321/auth/callback?code=code123")), QString(), &token));
    QCOMPARE(token, QStringLiteral("code123"));

    // Wrong state is rejected; missing token is rejected.
    QVERIFY(!parseLoopbackAuthCallback(
        QUrl(QStringLiteral("http://127.0.0.1:54321/auth/callback?token=abc&state=WRONG")),
        QStringLiteral("s1"), &token));
    QVERIFY(!parseLoopbackAuthCallback(
        QUrl(QStringLiteral("http://127.0.0.1:54321/auth/callback?other=1")), QString(), &token));
  }

  void agentsTabListsAndEditsProjectRoles()
  {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    const QString directory = QDir(workspace.path()).filePath(QStringLiteral(".lazycoder/agents"));
    QVERIFY(QDir().mkpath(directory));
    QFile role(QDir(directory).filePath(QStringLiteral("myrole.md")));
    QVERIFY(role.open(QIODevice::WriteOnly | QIODevice::Text));
    role.write("---\nname: myrole\ndescription: project role\n---\nDo the thing.\n");
    role.close();

    AppSettings settings;
    SettingsDialog dialog(&settings, QString(), nullptr, workspace.path());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("agents"));
    QCoreApplication::processEvents();

    bool sawRole = false;
    for (QListWidget *list : dialog.findChildren<QListWidget *>()) {
      for (int row = 0; row < list->count(); ++row) {
        if (list->item(row)->text().contains(QStringLiteral("myrole"))) sawRole = true;
      }
    }
    QVERIFY(sawRole);
    auto *editor = dialog.findChild<QPlainTextEdit *>();
    QVERIFY(editor);
    QVERIFY(editor->toPlainText().contains(QStringLiteral("name: myrole")));
  }

  void modelsTabHasEngineCardsAndTest()
  {
    AppSettings settings;
    SettingsDialog dialog(&settings, QStringLiteral("sk-test"));
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    dialog.setTab(QStringLiteral("models"));
    QCoreApplication::processEvents();

    // Engine cards + switches + sliders are present on the Models tab.
    QVERIFY(dialog.findChildren<QSlider *>().size() >= 1);
    bool sawPreset = false;
    bool sawTest = false;
    for (QLineEdit *edit : dialog.findChildren<QLineEdit *>()) {
      if (edit->placeholderText().contains(QStringLiteral("sk-ant"))) sawPreset = true;
    }
    for (QAbstractButton *button : dialog.findChildren<QAbstractButton *>()) {
      if (button->text().contains(QStringLiteral("Test connection"))) sawTest = true;
    }
    QVERIFY(sawPreset);
    QVERIFY(sawTest);

    const QPixmap shot = dialog.grab();
    QVERIFY(!shot.isNull());
    shot.save(QStringLiteral("/tmp/opencode/settings-models.png"));

    dialog.setTab(QStringLiteral("secrets"));
    QCoreApplication::processEvents();
    const QPixmap shot2 = dialog.grab();
    QVERIFY(!shot2.isNull());
    shot2.save(QStringLiteral("/tmp/opencode/settings-secrets.png"));

    dialog.setTab(QStringLiteral("permissions"));
    QCoreApplication::processEvents();
    const QPixmap shot3 = dialog.grab();
    QVERIFY(!shot3.isNull());
    shot3.save(QStringLiteral("/tmp/opencode/settings-permissions.png"));
  }

  void websiteTokenIdentityDecodes()
  {
    auto b64url = [](const QByteArray &json) {
      QString encoded = QString::fromLatin1(json.toBase64(QByteArray::Base64UrlEncoding));
      while (encoded.endsWith(QLatin1Char('='))) encoded.chop(1); // JWTs are unpadded
      return encoded;
    };
    const QString header = b64url(QByteArrayLiteral("{\"alg\":\"none\",\"typ\":\"JWT\"}"));
    const QString payload = b64url(QByteArrayLiteral(
        "{\"name\":\"Sanjai M\",\"email\":\"sanjai@example.com\","
        "\"picture\":\"https://lh3.googleusercontent.com/a/photo=s96-c\","
        "\"given_name\":\"Sanjai\"}"));
    const QString token = header + QLatin1Char('.') + payload + QStringLiteral(".sig");

    QString name, email, photoUrl;
    QVERIFY(decodeWebsiteTokenIdentity(token, &name, &email, &photoUrl));
    QCOMPARE(name, QStringLiteral("Sanjai M"));
    QCOMPARE(email, QStringLiteral("sanjai@example.com"));
    QCOMPARE(photoUrl, QStringLiteral("https://lh3.googleusercontent.com/a/photo=s96-c"));
    QVERIFY(!decodeWebsiteTokenIdentity(QStringLiteral("not-a-jwt"), &name, &email, &photoUrl));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QByteArray previous = qgetenv("LAZYCODER_USER_DATA");
    qputenv("LAZYCODER_USER_DATA", dir.path().toUtf8());
    SecretStore::put(QStringLiteral("websiteToken"), token, paths::secretsFile());

    AppSettings settings;
    applyWebsiteTokenIdentity(settings, false);
    QCOMPARE(settings.profileName, QStringLiteral("Sanjai M"));
    QCOMPARE(settings.profileEmail, QStringLiteral("sanjai@example.com"));
    QCOMPARE(settings.profilePhotoUrl,
             QStringLiteral("https://lh3.googleusercontent.com/a/photo=s96-c"));

    // Non-overwrite keeps a manually edited name; overwrite replaces it.
    settings.profileName = QStringLiteral("Custom Name");
    applyWebsiteTokenIdentity(settings, false);
    QCOMPARE(settings.profileName, QStringLiteral("Custom Name"));
    applyWebsiteTokenIdentity(settings, true);
    QCOMPARE(settings.profileName, QStringLiteral("Sanjai M"));

    if (previous.isEmpty())
      qunsetenv("LAZYCODER_USER_DATA");
    else
      qputenv("LAZYCODER_USER_DATA", previous);
  }

  void alreadySignedInSkipsDialog()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QByteArray previous = qgetenv("LAZYCODER_USER_DATA");
    qputenv("LAZYCODER_USER_DATA", dir.path().toUtf8());
    SecretStore::put(QStringLiteral("websiteToken"), QStringLiteral("tok123"), paths::secretsFile());

    AppSettings settings;
    settings.signedIn = true;
    // Already signed in with a stored token: returns immediately, no dialog.
    QVERIFY(promptForWebsiteToken(nullptr, settings));

    if (previous.isEmpty())
      qunsetenv("LAZYCODER_USER_DATA");
    else
      qputenv("LAZYCODER_USER_DATA", previous);
  }

  void apiKeySemantics()
  {
    AppSettings settings;
    SettingsDialog dialog(&settings, QStringLiteral("sk-stored"));
    QCOMPARE(dialog.apiKey(), QStringLiteral("sk-stored"));
  }

  void searchFiltersSections()
  {
    AppSettings settings;
    SettingsDialog dialog(&settings, QString());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    QLineEdit *search = nullptr;
    for (QLineEdit *edit : dialog.findChildren<QLineEdit *>()) {
      if (edit->placeholderText().contains(QStringLiteral("Search settings"))) search = edit;
    }
    QVERIFY(search);
    QListWidget *nav = nullptr;
    for (QListWidget *list : dialog.findChildren<QListWidget *>()) {
      for (int row = 0; row < list->count(); ++row) {
        if (list->item(row)->text() == QStringLiteral("General")) nav = list;
      }
    }
    QVERIFY(nav);
    const int total = nav->count();

    // A field label inside the Models page matches even though the nav
    // title does not contain the word.
    search->setText(QStringLiteral("temperature"));
    QCoreApplication::processEvents();
    int visible = 0;
    for (int row = 0; row < nav->count(); ++row) {
      if (!nav->item(row)->isHidden()) ++visible;
    }
    QCOMPARE(visible, 1);
    QVERIFY(!nav->item(1)->isHidden());
    QCOMPARE(nav->currentRow(), 1);

    // Clearing the query restores every section.
    search->clear();
    QCoreApplication::processEvents();
    visible = 0;
    for (int row = 0; row < nav->count(); ++row) {
      if (!nav->item(row)->isHidden()) ++visible;
    }
    QCOMPARE(visible, total);
  }

  void saveButtonTracksUnsavedChanges()
  {
    AppSettings settings;
    SettingsDialog dialog(&settings, QString());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    QPushButton *save = nullptr;
    for (QPushButton *button : dialog.findChildren<QPushButton *>()) {
      if (button->text().contains(QStringLiteral("Save changes"))) save = button;
    }
    QVERIFY(save);
    QVERIFY(!save->isEnabled());

    QLineEdit *baseUrl = nullptr;
    for (QLineEdit *edit : dialog.findChildren<QLineEdit *>()) {
      if (edit->text() == settings.baseUrl) baseUrl = edit;
    }
    QVERIFY(baseUrl);
    baseUrl->setText(settings.baseUrl + QStringLiteral("/x"));
    QVERIFY(save->isEnabled());

    // Reverting the value clears the dirty state again.
    baseUrl->setText(settings.baseUrl);
    QVERIFY(!save->isEnabled());
  }

  void ctrlTabCyclesSections()
  {
    AppSettings settings;
    SettingsDialog dialog(&settings, QString());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    QListWidget *nav = nullptr;
    for (QListWidget *list : dialog.findChildren<QListWidget *>()) {
      for (int row = 0; row < list->count(); ++row) {
        if (list->item(row)->text() == QStringLiteral("General")) nav = list;
      }
    }
    QVERIFY(nav);
    QCOMPARE(nav->currentRow(), 0);
    QTest::keyClick(&dialog, Qt::Key_Tab, Qt::ControlModifier);
    QCOMPARE(nav->currentRow(), 1);
    QTest::keyClick(&dialog, Qt::Key_Tab, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(nav->currentRow(), 0);
  }

  void everyTabRendersAndDeletesCleanly()
  {
    // All eight pages built, rendered and then destroyed through the event
    // loop: under ASan/LSan this catches crashes and leaks in the pages no
    // other test visits (General, MCP, Account, About).
    AppSettings settings;
    auto *dialog = new SettingsDialog(&settings, QString());
    dialog->resize(900, 700);
    dialog->show();
    QVERIFY(QTest::qWaitForWindowExposed(dialog));
    for (const char *tab : {"general", "models", "permissions", "secrets", "mcp", "agents",
                            "account", "about"}) {
      dialog->setTab(QString::fromLatin1(tab));
      QCoreApplication::processEvents();
      const QPixmap shot = dialog->grab();
      QVERIFY2(!shot.isNull(), tab);
    }
    dialog->deleteLater();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::processEvents();
  }

  void permissionPresetsDriveTheGates()
  {
    AppSettings settings; // defaults: read only
    QVERIFY(settings.permissionRead);
    QVERIFY(!settings.permissionWrite);
    QVERIFY(!settings.permissionCommands);

    SettingsDialog dialog(&settings, QString());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("permissions"));
    QCoreApplication::processEvents();

    // A named preset rewrites the three gates together.
    auto *workspaceWrite = dialog.findChild<QAbstractButton *>(
        QStringLiteral("permissionPreset_workspace-write"));
    QVERIFY(workspaceWrite);
    workspaceWrite->click();
    QCoreApplication::processEvents();
    AppSettings afterWrite;
    dialog.applyTo(&afterWrite);
    QVERIFY(afterWrite.permissionWrite);
    QVERIFY(!afterWrite.permissionCommands);

    // Full access arms the risk card first: nothing changes until the risk is
    // acknowledged and the enable action is pressed.
    auto *full = dialog.findChild<QAbstractButton *>(
        QStringLiteral("permissionPreset_danger-full-access"));
    QVERIFY(full);
    full->click();
    QCoreApplication::processEvents();
    auto *risk = dialog.findChild<QWidget *>(QStringLiteral("permissionRiskCard"));
    QVERIFY(risk && risk->isVisible());
    auto *enable = dialog.findChild<QPushButton *>(QStringLiteral("permissionRiskEnable"));
    QVERIFY(enable && !enable->isEnabled());
    AppSettings stillWrite;
    dialog.applyTo(&stillWrite);
    QVERIFY(!stillWrite.permissionCommands);

    auto *ack = dialog.findChild<QCheckBox *>(QStringLiteral("permissionRiskAck"));
    QVERIFY(ack);
    const QPixmap riskShot = risk->grab();
    QVERIFY(!riskShot.isNull());
    riskShot.save(QStringLiteral("/tmp/opencode/settings-permissions-risk.png"));
    ack->setChecked(true);
    QVERIFY(enable->isEnabled());
    enable->click();
    QCoreApplication::processEvents();
    AppSettings afterFull;
    dialog.applyTo(&afterFull);
    QVERIFY(afterFull.permissionCommands);
    QVERIFY(!risk->isVisible());

    QTest::qWait(260); // the dialog fades in for 220ms on show
    const QPixmap shot = dialog.grab();
    QVERIFY(!shot.isNull());
    shot.save(QStringLiteral("/tmp/opencode/settings-permissions-preset.png"));
  }
};

QTEST_MAIN(TestSettingsDialog)
#include "test_settingsdialog.moc"
