#include "ui/settingsdialog.h"

#include "core/paths.h"

#include "ui/authwindow.h"

#include <QtTest>
#include <QTemporaryDir>
#include <QUrl>
#include <QAbstractButton>
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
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

  void defaultHouseModelOnlyForNeverChosen()
  {
    // Never picked anything: default to LazyCoder Muse Ember 1.1.
    AppSettings fresh;
    fresh.applyDefaultHouseModel();
    QCOMPARE(fresh.agentEngine, QStringLiteral("opencode"));
    QCOMPARE(fresh.opencodeModel, QStringLiteral("opencode/muse-ember-1.1-free"));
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
    QCOMPARE(endpoint.agentEngine, QStringLiteral("local"));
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
};

QTEST_MAIN(TestSettingsDialog)
#include "test_settingsdialog.moc"
