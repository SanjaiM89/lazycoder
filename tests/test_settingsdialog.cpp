#include "ui/settingsdialog.h"

#include "agent/mcpauth.h"
#include "agent/mcpclient.h"
#include "agent/mcpregistry.h"
#include "agent/memorystore.h"
#include "agent/skilldraft.h"
#include "core/backgroundstore.h"
#include "core/paths.h"

#include "ui/authwindow.h"
#include "ui/widgets.h"

#include <QtTest>
#include <QTemporaryDir>
#include <QUrl>
#include <QAbstractButton>
#include <QBuffer>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHostAddress>
#include <QLabel>
#include <QInputDialog>
#include <QLineEdit>
#include <QListView>
#include <QMessageBox>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QScopeGuard>
#include <QPushButton>
#include <QStandardPaths>
#include <QSlider>
#include <QStackedWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTextEdit>

#include <memory>

using namespace lazycoder;

namespace {

QByteArray settingsPngBytes()
{
  QImage image(32, 18, QImage::Format_RGB32);
  image.fill(QColor(50, 120, 170));
  QByteArray bytes;
  QBuffer buffer(&bytes);
  buffer.open(QIODevice::WriteOnly);
  image.save(&buffer, "PNG");
  return bytes;
}

// Minimal one-shot OpenAI-compatible Images API stub for the Settings
// Generate button test.
class ImageApiStub : public QObject {
public:
  explicit ImageApiStub(QObject *parent = nullptr) : QObject(parent)
  {
    connect(&server_, &QTcpServer::newConnection, this, [this] {
      while (QTcpSocket *socket = server_.nextPendingConnection()) {
        auto buffer = std::make_shared<QByteArray>();
        auto done = std::make_shared<bool>(false);
        connect(socket, &QTcpSocket::readyRead, socket,
                [this, socket, buffer, done] {
                  if (*done) return;
                  buffer->append(socket->readAll());
                  const int headerEnd = int(buffer->indexOf("\r\n\r\n"));
                  if (headerEnd < 0) return;
                  const QByteArray headers = buffer->left(headerEnd);
                  int contentLength = 0;
                  for (const QByteArray &line : headers.split('\n')) {
                    if (line.toLower().startsWith("content-length:")) {
                      contentLength = line.mid(15).trimmed().toInt();
                    }
                  }
                  if (buffer->size() < headerEnd + 4 + contentLength) return;
                  *done = true;
                  headers_ = headers;
                  body_ = buffer->mid(headerEnd + 4, contentLength);
                  const QJsonObject response{
                      {QStringLiteral("data"),
                       QJsonArray{QJsonObject{{QStringLiteral("b64_json"),
                                               QString::fromLatin1(png_.toBase64())}}}}};
                  const QByteArray json =
                      QJsonDocument(response).toJson(QJsonDocument::Compact);
                  const QByteArray reply = "HTTP/1.1 200 OK\r\n"
                                           "Content-Type: application/json\r\nContent-Length: "
                      + QByteArray::number(json.size()) + "\r\nConnection: close\r\n\r\n" + json;
                  socket->write(reply);
                  socket->disconnectFromHost();
                });
      }
    });
  }

  bool listen() { return server_.listen(QHostAddress::LocalHost, 0); }
  QString baseUrl() const
  {
    return QStringLiteral("http://127.0.0.1:%1/v1").arg(server_.serverPort());
  }

  QByteArray png_ = settingsPngBytes();
  QByteArray headers_;
  QByteArray body_;

private:
  QTcpServer server_;
};

} // namespace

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

  void removedEngineMigratesToOpencode()
  {
    AppSettings settings;
    settings.agentEngine = QStringLiteral("not-an-engine");
    settings.sanitize();
    QCOMPARE(settings.agentEngine, QStringLiteral("opencode"));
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
    // Never picked anything: default to LazyCode free unlimited model.
    AppSettings fresh;
    fresh.applyDefaultHouseModel();
    QCOMPARE(fresh.agentEngine, QStringLiteral("local"));
    QCOMPARE(fresh.baseUrl, QStringLiteral("https://chat.lazyconverter.space/v1"));
    QCOMPARE(fresh.model, QStringLiteral("deepseek-v4.1-flash-1214-free"));
    QCOMPARE(fresh.maxTokens, 0);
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

  void legacyLangChainSettingsMigrateToOpencode()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString fakeOpenCode = dir.filePath(QStringLiteral("opencode"));
    QFile fake(fakeOpenCode);
    QVERIFY(fake.open(QIODevice::WriteOnly));
    fake.write("#!/bin/sh\nexit 0\n");
    fake.close();
    QFile::setPermissions(fakeOpenCode, QFileDevice::ExeOwner | QFileDevice::ReadOwner);
    QJsonObject old{{QStringLiteral("agentEngine"), QStringLiteral("langchain")},
                    {QStringLiteral("langchainProvider"), QStringLiteral("opencode")},
                    {QStringLiteral("langchainModel"), QStringLiteral("opencode/legacy-model")},
                    {QStringLiteral("langchainBaseUrl"), QStringLiteral("https://legacy.example/v1")},
                    {QStringLiteral("opencodePath"), fakeOpenCode}};
    const QString file = dir.filePath(QStringLiteral("settings.json"));
    QFile out(file);
    QVERIFY(out.open(QIODevice::WriteOnly));
    out.write(QJsonDocument(old).toJson());
    out.close();
    AppSettings migrated = AppSettings::load(file);
    QCOMPARE(migrated.agentEngine, QStringLiteral("opencode"));
    QCOMPARE(migrated.opencodeModel, QStringLiteral("opencode/legacy-model"));
    QCOMPARE(migrated.baseUrl, QStringLiteral("https://legacy.example/v1"));
    QVERIFY(migrated.disabledSkills.contains(QStringLiteral("claude-api")));
    QVERIFY(migrated.disabledSkills.contains(QStringLiteral("brand-guidelines")));
  }

  void modelPricingPersistsAndApplies()
  {
    AppSettings settings;
    settings.modelPricing = QJsonObject{
        {QStringLiteral("gpt-4o-mini"),
         QJsonObject{{QStringLiteral("input"), 1.5},
                     {QStringLiteral("output"), 2.5},
                     {QStringLiteral("cache"), 0.5}}}};
    SettingsDialog dialog(&settings, QString());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("models"));
    QCoreApplication::processEvents();

    QWidget *rowsHost = dialog.findChild<QWidget *>(QStringLiteral("pricingRowsHost"));
    QVERIFY(rowsHost);
    bool sawExisting = false;
    for (QLineEdit *edit : rowsHost->findChildren<QLineEdit *>(QStringLiteral("pricingModel"))) {
      if (edit->text() == QStringLiteral("gpt-4o-mini")) sawExisting = true;
    }
    QVERIFY(sawExisting);

    QPushButton *add = dialog.findChild<QPushButton *>(QStringLiteral("pricingAddButton"));
    QVERIFY(add);
    add->click();
    QCoreApplication::processEvents();
    QWidget *newRow = nullptr;
    for (QWidget *row : rowsHost->findChildren<QWidget *>(QStringLiteral("pricingRow"))) {
      auto *model = row->findChild<QLineEdit *>(QStringLiteral("pricingModel"));
      if (model && model->text().isEmpty()) newRow = row;
    }
    QVERIFY(newRow);
    auto *model = newRow->findChild<QLineEdit *>(QStringLiteral("pricingModel"));
    auto *input = newRow->findChild<QDoubleSpinBox *>(QStringLiteral("pricingInput"));
    auto *output = newRow->findChild<QDoubleSpinBox *>(QStringLiteral("pricingOutput"));
    auto *cache = newRow->findChild<QDoubleSpinBox *>(QStringLiteral("pricingCache"));
    QVERIFY(model && input && output && cache);
    model->setText(QStringLiteral("claude-sonnet-4-5"));
    input->setValue(3.0);
    output->setValue(15.0);
    cache->setValue(0.3);
    QCoreApplication::processEvents();

    AppSettings applied;
    dialog.applyTo(&applied);
    const QJsonObject added = applied.modelPricing.value(QStringLiteral("claude-sonnet-4-5")).toObject();
    QCOMPARE(added.value(QStringLiteral("input")).toDouble(), 3.0);
    QCOMPARE(added.value(QStringLiteral("output")).toDouble(), 15.0);
    QCOMPARE(added.value(QStringLiteral("cache")).toDouble(), 0.3);
    const QJsonObject existing = applied.modelPricing.value(QStringLiteral("gpt-4o-mini")).toObject();
    QCOMPARE(existing.value(QStringLiteral("input")).toDouble(), 1.5);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString file = dir.filePath(QStringLiteral("settings.json"));
    QVERIFY(applied.save(file));
    const AppSettings loaded = AppSettings::load(file);
    QCOMPARE(loaded.modelPricing.value(QStringLiteral("claude-sonnet-4-5")).toObject()
                 .value(QStringLiteral("output")).toDouble(),
             15.0);

    // Remove hides the row; applied pricing drops it.
    QPushButton *remove = newRow->findChild<QPushButton *>(QStringLiteral("pricingRemove"));
    QVERIFY(remove);
    remove->click();
    QCoreApplication::processEvents();
    AppSettings afterRemove;
    dialog.applyTo(&afterRemove);
    QVERIFY(!afterRemove.modelPricing.contains(QStringLiteral("claude-sonnet-4-5")));
    QVERIFY(afterRemove.modelPricing.contains(QStringLiteral("gpt-4o-mini")));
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
    QVERIFY(!nav->item(2)->isHidden());
    QCOMPARE(nav->currentRow(), 2);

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
    // All nine pages built, rendered and then destroyed through the event
    // loop: under ASan/LSan this catches crashes and leaks in the pages no
    // other test visits (General, Appearance, MCP, Account, About).
    AppSettings settings;
    auto *dialog = new SettingsDialog(&settings, QString());
    dialog->resize(900, 700);
    dialog->show();
    QVERIFY(QTest::qWaitForWindowExposed(dialog));
    for (const char *tab : {"general", "appearance", "models", "permissions", "secrets", "mcp",
                            "agents", "account", "about", "skills"}) {
      dialog->setTab(QString::fromLatin1(tab));
      QCoreApplication::processEvents();
      const QPixmap shot = dialog->grab();
      QVERIFY2(!shot.isNull(), tab);
    }
    dialog->deleteLater();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::processEvents();
  }


  void setTabMcpShowsMcpPage()
  {
    AppSettings settings;
    SettingsDialog dialog(&settings, QString());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    dialog.setTab(QStringLiteral("mcp"));
    QCoreApplication::processEvents();

    auto *stack = dialog.findChild<QStackedWidget *>();
    QVERIFY(stack);
    QCOMPARE(stack->currentIndex(), 4);
    QListWidget *nav = nullptr;
    for (QListWidget *list : dialog.findChildren<QListWidget *>()) {
      for (int row = 0; row < list->count(); ++row) {
        if (list->item(row)->text() == QStringLiteral("MCP servers")) nav = list;
      }
    }
    QVERIFY(nav);
    QCOMPARE(nav->currentRow(), 4);
    auto *add = dialog.findChild<QPushButton *>(QStringLiteral("addServer"));
    QVERIFY(add);
    QVERIFY(add->isVisible());
  }

  void mcpAddServerWritesJsonAndEnablesSave()
  {
    AppSettings settings;
    SettingsDialog dialog(&settings, QString());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("mcp"));
    QCoreApplication::processEvents();

    QPushButton *save = nullptr;
    for (QPushButton *button : dialog.findChildren<QPushButton *>()) {
      if (button->text().contains(QStringLiteral("Save changes"))) save = button;
    }
    QVERIFY(save);
    QVERIFY(!save->isEnabled());

    auto *add = dialog.findChild<QPushButton *>(QStringLiteral("addServer"));
    QVERIFY(add);
    add->click();
    QCoreApplication::processEvents();

    auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("addServerName"));
    auto *command = dialog.findChild<QLineEdit *>(QStringLiteral("addServerCommand"));
    auto *args = dialog.findChild<QPlainTextEdit *>(QStringLiteral("addServerArgs"));
    auto *env = dialog.findChild<QPlainTextEdit *>(QStringLiteral("addServerEnv"));
    auto *confirm = dialog.findChild<QAbstractButton *>(QStringLiteral("addServerConfirm"));
    QVERIFY(name && command && args && env && confirm);
    name->setText(QStringLiteral("filesystem"));
    command->setText(QStringLiteral("npx"));
    args->setPlainText(QStringLiteral("-y\n@modelcontextprotocol/server-filesystem\n/tmp"));
    env->setPlainText(QStringLiteral("DEBUG=1\nTOKEN=a=b"));
    confirm->click();
    QCoreApplication::processEvents();

    auto *editor = dialog.findChild<QTextEdit *>(QStringLiteral("mcpJsonEditor"));
    QVERIFY(editor);
    QJsonParseError parse;
    const QJsonObject root = QJsonDocument::fromJson(editor->toPlainText().toUtf8(), &parse).object();
    QCOMPARE(parse.error, QJsonParseError::NoError);
    QVERIFY(root.contains(QStringLiteral("filesystem")));
    const QJsonObject entry = root.value(QStringLiteral("filesystem")).toObject();
    QCOMPARE(entry.value(QStringLiteral("command")).toString(), QStringLiteral("npx"));
    const QJsonArray argArray = entry.value(QStringLiteral("args")).toArray();
    QCOMPARE(argArray.size(), 3);
    QCOMPARE(argArray.at(0).toString(), QStringLiteral("-y"));
    QCOMPARE(argArray.at(1).toString(), QStringLiteral("@modelcontextprotocol/server-filesystem"));
    QCOMPARE(argArray.at(2).toString(), QStringLiteral("/tmp"));
    const QJsonObject envObject = entry.value(QStringLiteral("env")).toObject();
    QCOMPARE(envObject.value(QStringLiteral("DEBUG")).toString(), QStringLiteral("1"));
    QCOMPARE(envObject.value(QStringLiteral("TOKEN")).toString(), QStringLiteral("a=b"));
    QVERIFY(save->isEnabled());
  }

  void mcpAddServerRejectsDuplicateAndInvalidForm()
  {
    AppSettings settings;
    QJsonObject existing;
    existing.insert(QStringLiteral("filesystem"),
                    QJsonObject{{QStringLiteral("command"), QStringLiteral("npx")}});
    settings.mcpServers = existing;
    SettingsDialog dialog(&settings, QString());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("mcp"));
    QCoreApplication::processEvents();

    auto *add = dialog.findChild<QPushButton *>(QStringLiteral("addServer"));
    QVERIFY(add);
    add->click();
    QCoreApplication::processEvents();

    auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("addServerName"));
    auto *command = dialog.findChild<QLineEdit *>(QStringLiteral("addServerCommand"));
    auto *env = dialog.findChild<QPlainTextEdit *>(QStringLiteral("addServerEnv"));
    auto *confirm = dialog.findChild<QAbstractButton *>(QStringLiteral("addServerConfirm"));
    auto *problem = dialog.findChild<QLabel *>(QStringLiteral("addServerError"));
    auto *editor = dialog.findChild<QTextEdit *>(QStringLiteral("mcpJsonEditor"));
    QVERIFY(name && command && env && confirm && problem && editor);

    confirm->click();
    QCOMPARE(problem->text(), QStringLiteral("Enter a name."));

    name->setText(QStringLiteral("filesystem"));
    command->setText(QStringLiteral("npx"));
    confirm->click();
    QCOMPARE(problem->text(), QStringLiteral("A server named \"filesystem\" already exists."));

    name->setText(QStringLiteral("other"));
    command->clear();
    confirm->click();
    QCOMPARE(problem->text(), QStringLiteral("Enter a command."));

    command->setText(QStringLiteral("node"));
    env->setPlainText(QStringLiteral("NO_EQUALS"));
    confirm->click();
    QCOMPARE(problem->text(), QStringLiteral("Write \"NO_EQUALS\" as KEY=value."));

    // None of the rejected submissions changed the JSON.
    const QJsonObject root =
        QJsonDocument::fromJson(editor->toPlainText().toUtf8()).object();
    QCOMPARE(root.size(), 1);
    QCOMPARE(root.value(QStringLiteral("filesystem")).toObject()
                 .value(QStringLiteral("command")).toString(),
             QStringLiteral("npx"));

    auto *cancel = dialog.findChild<QAbstractButton *>(QStringLiteral("addServerCancel"));
    QVERIFY(cancel);
    cancel->click();
    QTest::qWait(220);
    QCoreApplication::processEvents();
  }

  void mcpAddServerJsonPrefillAndValidation()
  {
    AppSettings settings;
    SettingsDialog dialog(&settings, QString());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("mcp"));
    QCoreApplication::processEvents();

    auto *add = dialog.findChild<QPushButton *>(QStringLiteral("addServer"));
    QVERIFY(add);
    add->click();
    QCoreApplication::processEvents();

    auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("addServerName"));
    auto *command = dialog.findChild<QLineEdit *>(QStringLiteral("addServerCommand"));
    auto *args = dialog.findChild<QPlainTextEdit *>(QStringLiteral("addServerArgs"));
    auto *json = dialog.findChild<QPlainTextEdit *>(QStringLiteral("addServerJson"));
    auto *confirm = dialog.findChild<QAbstractButton *>(QStringLiteral("addServerConfirm"));
    auto *problem = dialog.findChild<QLabel *>(QStringLiteral("addServerError"));
    QVERIFY(name && command && args && json && confirm && problem);

    name->setText(QStringLiteral("prefill"));
    command->setText(QStringLiteral("node"));
    args->setPlainText(QStringLiteral("server.js\n--port=0"));
    QAbstractButton *jsonMode = nullptr;
    for (QAbstractButton *button : dialog.findChildren<QAbstractButton *>()) {
      if (button->text() == QStringLiteral("JSON")) jsonMode = button;
    }
    QVERIFY(jsonMode);
    jsonMode->click();
    const QJsonObject prefilled =
        QJsonDocument::fromJson(json->toPlainText().toUtf8()).object();
    QCOMPARE(prefilled.value(QStringLiteral("prefill")).toObject()
                 .value(QStringLiteral("command")).toString(),
             QStringLiteral("node"));

    json->setPlainText(QStringLiteral("{not json"));
    confirm->click();
    QCOMPARE(problem->text(), QStringLiteral("This is not a valid JSON object."));

    json->setPlainText(QStringLiteral("{\"bad\": {\"command\": \"node\", \"args\": \"x\"}}"));
    confirm->click();
    QCOMPARE(problem->text(), QStringLiteral("\"args\" must be a list."));

    json->setPlainText(QStringLiteral("{\"bad\": {\"command\": \"node\", \"args\": [1]}}"));
    confirm->click();
    QCOMPARE(problem->text(), QStringLiteral("\"args\" must contain only strings."));

    json->setPlainText(QStringLiteral("{\"bad\": {\"command\": \"node\", \"env\": []}}"));
    confirm->click();
    QCOMPARE(problem->text(), QStringLiteral("\"env\" must be an object."));

    json->setPlainText(QStringLiteral("{\"bad\": {\"command\": \"node\", \"env\": {\"K\": 1}}}"));
    confirm->click();
    QCOMPARE(problem->text(), QStringLiteral("\"env\" values must be strings."));

    json->setPlainText(QStringLiteral("{\"added\": {\"command\": \"node\", \"args\": [\"a\"], \"env\": {\"K\": \"v\"}}}"));
    confirm->click();
    QCoreApplication::processEvents();
    auto *editor = dialog.findChild<QTextEdit *>(QStringLiteral("mcpJsonEditor"));
    QVERIFY(editor);
    const QJsonObject root = QJsonDocument::fromJson(editor->toPlainText().toUtf8()).object();
    QVERIFY(root.contains(QStringLiteral("added")));
    QCOMPARE(root.value(QStringLiteral("added")).toObject()
                 .value(QStringLiteral("env")).toObject().value(QStringLiteral("K")).toString(),
             QStringLiteral("v"));
  }

  void mcpEscapeWithAddServerOpenClosesOnlyThatDialog()
  {
    AppSettings settings;
    SettingsDialog dialog(&settings, QString());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("mcp"));
    QCoreApplication::processEvents();

    auto *add = dialog.findChild<QPushButton *>(QStringLiteral("addServer"));
    QVERIFY(add);
    add->click();
    QTest::qWait(350);
    auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("addServerName"));
    QVERIFY(name);
    QVERIFY(name->isVisible());

    QTest::keyClick(name, Qt::Key_Escape);
    QTest::qWait(250);
    QCoreApplication::processEvents();

    QVERIFY(dialog.findChild<QLineEdit *>(QStringLiteral("addServerName")) == nullptr);
    QVERIFY(dialog.isVisible());
  }

  void mcpToggleAndRemoveUpdateJson()
  {
    AppSettings settings;
    QJsonObject servers;
    servers.insert(QStringLiteral("alpha"),
                   QJsonObject{{QStringLiteral("command"), QStringLiteral("node")},
                               {QStringLiteral("args"), QJsonArray{QStringLiteral("a.js")}}});
    servers.insert(QStringLiteral("beta"),
                   QJsonObject{{QStringLiteral("command"), QStringLiteral("python")}});
    settings.mcpServers = servers;
    SettingsDialog dialog(&settings, QString());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("mcp"));
    QCoreApplication::processEvents();

    auto *editor = dialog.findChild<QTextEdit *>(QStringLiteral("mcpJsonEditor"));
    auto *list = dialog.findChild<QWidget *>(QStringLiteral("mcpServerList"));
    QVERIFY(editor && list);
    auto findToggle = [&](const QString &name) -> QAbstractButton * {
      for (QAbstractButton *button : list->findChildren<QAbstractButton *>()) {
        if (button->property("mcpListSwitch").toBool()
            && button->accessibleName() == name) return button;
      }
      return nullptr;
    };
    auto parse = [&] {
      return QJsonDocument::fromJson(editor->toPlainText().toUtf8()).object();
    };

    QAbstractButton *alpha = findToggle(QStringLiteral("alpha"));
    QVERIFY(alpha);
    alpha->click();
    QCoreApplication::processEvents();
    QVERIFY(parse().value(QStringLiteral("alpha")).toObject()
                .value(QStringLiteral("disabled")).toBool());

    // The rebuilt row reflects the disabled flag; toggling it back removes the key.
    alpha = findToggle(QStringLiteral("alpha"));
    QVERIFY(alpha);
    QVERIFY(!alpha->isChecked());
    alpha->click();
    QCoreApplication::processEvents();
    QVERIFY(!parse().value(QStringLiteral("alpha")).toObject().contains(QStringLiteral("disabled")));

    // Remove both servers one at a time.
    for (int i = 0; i < 2; ++i) {
      QPushButton *remove = nullptr;
      for (QPushButton *button : list->findChildren<QPushButton *>()) {
        if (button->text() == QStringLiteral("Remove") && button->isVisible()) {
          remove = button;
          break;
        }
      }
      QVERIFY(remove);
      remove->click();
      QCoreApplication::processEvents();
    }
    QVERIFY(parse().isEmpty());
  }

  void mcpInvalidJsonDisablesActions()
  {
    AppSettings settings;
    QJsonObject servers;
    servers.insert(QStringLiteral("alpha"),
                   QJsonObject{{QStringLiteral("command"), QStringLiteral("node")}});
    settings.mcpServers = servers;
    SettingsDialog dialog(&settings, QString());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("mcp"));
    QCoreApplication::processEvents();

    auto *editor = dialog.findChild<QTextEdit *>(QStringLiteral("mcpJsonEditor"));
    auto *list = dialog.findChild<QWidget *>(QStringLiteral("mcpServerList"));
    auto *add = dialog.findChild<QPushButton *>(QStringLiteral("addServer"));
    auto *error = dialog.findChild<QLabel *>(QStringLiteral("mcpJsonError"));
    QVERIFY(editor && list && add && error);

    editor->setPlainText(QStringLiteral("{broken"));
    QCoreApplication::processEvents();
    QVERIFY(error->isVisible());
    QVERIFY(error->text().contains(QStringLiteral("Invalid JSON")));
    QVERIFY(!add->isEnabled());
    const QList<QAbstractButton *> actions = list->findChildren<QAbstractButton *>();
    QVERIFY(!actions.isEmpty());
    for (QAbstractButton *action : actions) QVERIFY(!action->isEnabled());

    editor->setPlainText(QStringLiteral("[]"));
    QCoreApplication::processEvents();
    QVERIFY(error->text().contains(QStringLiteral("Expected a top-level JSON object")));
    QVERIFY(!add->isEnabled());

    editor->setPlainText(QStringLiteral("{\"ok\": {\"command\": \"node\"}}"));
    QCoreApplication::processEvents();
    QVERIFY(!error->isVisible());
    QVERIFY(add->isEnabled());
    for (QAbstractButton *action : list->findChildren<QAbstractButton *>()) {
      if (action->isVisible()) QVERIFY(action->isEnabled());
    }
  }

  void mcpFromSettingsSkipsDisabled()
  {
    QJsonObject servers;
    servers.insert(QStringLiteral("on"),
                   QJsonObject{{QStringLiteral("command"), QStringLiteral("node")},
                               {QStringLiteral("args"), QJsonArray{QStringLiteral("x.js")}},
                               {QStringLiteral("env"), QJsonObject{{QStringLiteral("K"), QStringLiteral("v")}}}});
    servers.insert(QStringLiteral("still-on"),
                   QJsonObject{{QStringLiteral("command"), QStringLiteral("node")},
                               {QStringLiteral("disabled"), false}});
    servers.insert(QStringLiteral("off"),
                   QJsonObject{{QStringLiteral("command"), QStringLiteral("node")},
                               {QStringLiteral("disabled"), true}});
    const QVector<McpServerConfig> configs = McpServerConfig::fromSettings(servers);
    QCOMPARE(configs.size(), 2);
    for (const McpServerConfig &config : configs) {
      QVERIFY(config.name != QStringLiteral("off"));
    }
  }

  void removingLastMcpServerPersistsThroughSaveAndLoad()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString file = dir.filePath(QStringLiteral("settings.json"));
    AppSettings settings;
    QJsonObject servers;
    servers.insert(QStringLiteral("only"),
                   QJsonObject{{QStringLiteral("command"), QStringLiteral("node")}});
    settings.mcpServers = servers;

    SettingsDialog dialog(&settings, QString());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("mcp"));
    QCoreApplication::processEvents();

    auto *list = dialog.findChild<QWidget *>(QStringLiteral("mcpServerList"));
    QVERIFY(list);
    QPushButton *remove = nullptr;
    for (QPushButton *button : list->findChildren<QPushButton *>()) {
      if (button->text() == QStringLiteral("Remove") && button->isVisible()) {
        remove = button;
        break;
      }
    }
    QVERIFY(remove);
    remove->click();
    QCoreApplication::processEvents();

    AppSettings saved;
    dialog.applyTo(&saved);
    QVERIFY(saved.mcpServers.isEmpty());
    QVERIFY(saved.save(file));

    const AppSettings loaded = AppSettings::load(file);
    QVERIFY(loaded.mcpServers.isEmpty());
    QFile raw(file);
    QVERIFY(raw.open(QIODevice::ReadOnly));
    const QJsonObject root = QJsonDocument::fromJson(raw.readAll()).object();
    QVERIFY(!root.contains(QStringLiteral("mcpServers")));
  }


  void browserMcpOneClickEntriesArePinnedAndOptIn()
  {
    AppSettings settings;
    SettingsDialog dialog(&settings, QString());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("mcp"));
    QCoreApplication::processEvents();

    auto *playwright = dialog.findChild<QPushButton *>(QStringLiteral("addPlaywrightMcp"));
    auto *chrome = dialog.findChild<QPushButton *>(QStringLiteral("addChromeDevtoolsMcp"));
    auto *editor = dialog.findChild<QTextEdit *>(QStringLiteral("mcpJsonEditor"));
    auto *error = dialog.findChild<QLabel *>(QStringLiteral("mcpJsonError"));
    auto *add = dialog.findChild<QPushButton *>(QStringLiteral("addServer"));
    QVERIFY(playwright && chrome && editor && error && add);
    QVERIFY(playwright->isVisible() && chrome->isVisible());
    // Opt-in: opening the page never inserts servers by itself.
    QVERIFY(editor->toPlainText().trimmed().isEmpty()
            || QJsonDocument::fromJson(editor->toPlainText().toUtf8()).object().isEmpty());

    const bool haveNode = !QStandardPaths::findExecutable(QStringLiteral("node")).isEmpty()
        && !QStandardPaths::findExecutable(QStringLiteral("npx")).isEmpty();
    const QByteArray oldPath = qgetenv("PATH");
    if (haveNode) {
      playwright->click();
      QCoreApplication::processEvents();
      QJsonObject root = QJsonDocument::fromJson(editor->toPlainText().toUtf8()).object();
      const QJsonObject entry = root.value(QStringLiteral("playwright")).toObject();
      QCOMPARE(entry.value(QStringLiteral("command")).toString(), QStringLiteral("npx"));
      const QJsonArray args = entry.value(QStringLiteral("args")).toArray();
      QCOMPARE(args.size(), 2);
      QCOMPARE(args.at(0).toString(), QStringLiteral("-y"));
      QCOMPARE(args.at(1).toString(), QStringLiteral("@playwright/mcp@0.0.88"));

      chrome->click();
      QCoreApplication::processEvents();
      root = QJsonDocument::fromJson(editor->toPlainText().toUtf8()).object();
      const QJsonObject chromeEntry = root.value(QStringLiteral("chrome-devtools")).toObject();
      QCOMPARE(chromeEntry.value(QStringLiteral("command")).toString(), QStringLiteral("npx"));
      const QJsonArray chromeArgs = chromeEntry.value(QStringLiteral("args")).toArray();
      QCOMPARE(chromeArgs.size(), 2);
      QCOMPARE(chromeArgs.at(0).toString(), QStringLiteral("-y"));
      QCOMPARE(chromeArgs.at(1).toString(),
               QStringLiteral("chrome-devtools-mcp@1.17.0"));
      QVERIFY(root.contains(QStringLiteral("playwright")));

      // Duplicate click is rejected without corrupting the JSON.
      playwright->click();
      QCoreApplication::processEvents();
      QVERIFY(error->isVisible());
      QVERIFY(error->text().contains(QStringLiteral("already exists")));
    }

    // Missing Node.js surfaces an actionable error instead of a broken entry.
    qputenv("PATH", QByteArrayLiteral("/nonexistent"));
    if (QStandardPaths::findExecutable(QStringLiteral("node")).isEmpty()
        || QStandardPaths::findExecutable(QStringLiteral("npx")).isEmpty()) {
      AppSettings emptySettings;
      SettingsDialog missing(&emptySettings, QString());
      missing.resize(900, 700);
      missing.show();
      QVERIFY(QTest::qWaitForWindowExposed(&missing));
      missing.setTab(QStringLiteral("mcp"));
      QCoreApplication::processEvents();
      auto *missingButton =
          missing.findChild<QPushButton *>(QStringLiteral("addPlaywrightMcp"));
      auto *missingEditor = missing.findChild<QTextEdit *>(QStringLiteral("mcpJsonEditor"));
      auto *missingError = missing.findChild<QLabel *>(QStringLiteral("mcpJsonError"));
      QVERIFY(missingButton && missingEditor && missingError);
      missingButton->click();
      QCoreApplication::processEvents();
      QVERIFY(missingError->isVisible());
      QVERIFY(missingError->text().contains(QStringLiteral("Node.js")));
      QVERIFY(QJsonDocument::fromJson(missingEditor->toPlainText().toUtf8()).object().isEmpty());
    }
    qputenv("PATH", oldPath);
  }

  void mcpStreamableHttpEntryValidationAndList()
  {
    AppSettings settings;
    SettingsDialog dialog(&settings, QString());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("mcp"));
    QCoreApplication::processEvents();

    auto *add = dialog.findChild<QPushButton *>(QStringLiteral("addServer"));
    auto *editor = dialog.findChild<QTextEdit *>(QStringLiteral("mcpJsonEditor"));
    auto *error = dialog.findChild<QLabel *>(QStringLiteral("mcpJsonError"));
    QVERIFY(add && editor && error);
    add->click();
    QCoreApplication::processEvents();
    auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("addServerName"));
    auto *command = dialog.findChild<QLineEdit *>(QStringLiteral("addServerCommand"));
    auto *url = dialog.findChild<QLineEdit *>(QStringLiteral("addServerUrl"));
    auto *headers = dialog.findChild<QPlainTextEdit *>(QStringLiteral("addServerHeaders"));
    auto *confirm = dialog.findChild<QAbstractButton *>(QStringLiteral("addServerConfirm"));
    QVERIFY(name && command && url && headers && confirm);
    name->setText(QStringLiteral("remote"));
    url->setText(QStringLiteral("https://example.test/mcp"));
    headers->setPlainText(QStringLiteral("Authorization: Bearer token\nX-Key: value"));
    confirm->click();
    QCoreApplication::processEvents();

    QJsonObject root = QJsonDocument::fromJson(editor->toPlainText().toUtf8()).object();
    QJsonObject remote = root.value(QStringLiteral("remote")).toObject();
    QCOMPARE(remote.value(QStringLiteral("url")).toString(), QStringLiteral("https://example.test/mcp"));
    QVERIFY(!remote.contains(QStringLiteral("command")));
    const QJsonObject headerObj = remote.value(QStringLiteral("headers")).toObject();
    QCOMPARE(headerObj.value(QStringLiteral("Authorization")).toString(), QStringLiteral("Bearer token"));
    QCOMPARE(headerObj.value(QStringLiteral("X-Key")).toString(), QStringLiteral("value"));
    QVERIFY(!error->isVisible());
    // Let the first add-server dialog finish closing and delete itself.
    QTest::qWait(220);
    QCoreApplication::processEvents();

    add->click();
    QCoreApplication::processEvents();
    name = dialog.findChild<QLineEdit *>(QStringLiteral("addServerName"));
    url = dialog.findChild<QLineEdit *>(QStringLiteral("addServerUrl"));
    command = dialog.findChild<QLineEdit *>(QStringLiteral("addServerCommand"));
    confirm = dialog.findChild<QAbstractButton *>(QStringLiteral("addServerConfirm"));
    auto *problem = dialog.findChild<QLabel *>(QStringLiteral("addServerError"));
    QVERIFY(name && url && command && confirm && problem);
    name->setText(QStringLiteral("bad"));
    url->setText(QStringLiteral("ftp://example.test/mcp"));
    confirm->click();
    QVERIFY(problem->text().contains(QStringLiteral("url")));

    // JSON validation checks server entries, not just JSON syntax.
    auto *cancelButton = dialog.findChild<QAbstractButton *>(QStringLiteral("addServerCancel"));
    QVERIFY(cancelButton);
    cancelButton->click();
    QTest::qWait(220);
    QCoreApplication::processEvents();

    editor->setPlainText(QStringLiteral("{\"broken\": {\"url\": \"ftp://x\"}}"));
    QCoreApplication::processEvents();
    QVERIFY(error->isVisible());
    QVERIFY(!add->isEnabled());
    editor->setPlainText(QStringLiteral("{\"ok\": {\"url\": \"http://127.0.0.1:9/mcp\", \"headers\": {\"K\": 1}}}"));
    QCoreApplication::processEvents();
    QVERIFY(error->text().contains(QStringLiteral("headers")));
    QVERIFY(!add->isEnabled());
    editor->setPlainText(QStringLiteral("{\"ok\": {\"url\": \"http://127.0.0.1:9/mcp\", \"headers\": {\"K\": \"v\"}}}"));
    QCoreApplication::processEvents();
    QVERIFY(!error->isVisible());
    QVERIFY(add->isEnabled());
    QWidget *list = dialog.findChild<QWidget *>(QStringLiteral("mcpServerList"));
    QVERIFY(list);
    bool sawHttpCaption = false;
    for (QLabel *label : list->findChildren<QLabel *>()) {
      if (label->text().contains(QStringLiteral("Streamable HTTP"))
          && label->text().contains(QStringLiteral("http://127.0.0.1:9/mcp"))) {
        sawHttpCaption = true;
        break;
      }
    }
    QVERIFY(sawHttpCaption);
  }

  void mcpTransportValidationImportButtonsAndSseCaption()
  {
    AppSettings settings;
    SettingsDialog dialog(&settings, QString());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("mcp"));
    QCoreApplication::processEvents();

    auto *importMcpb = dialog.findChild<QPushButton *>(QStringLiteral("importMcpb"));
    auto *importClaude = dialog.findChild<QPushButton *>(QStringLiteral("importClaudeConfig"));
    QVERIFY(importMcpb && importClaude);
    QVERIFY(importMcpb->isEnabled());
    QVERIFY(importClaude->isEnabled());

    auto *editor = dialog.findChild<QTextEdit *>(QStringLiteral("mcpJsonEditor"));
    auto *error = dialog.findChild<QLabel *>(QStringLiteral("mcpJsonError"));
    auto *add = dialog.findChild<QPushButton *>(QStringLiteral("addServer"));
    QVERIFY(editor && error && add);

    editor->setPlainText(QStringLiteral(
        "{\"legacy\": {\"url\": \"http://127.0.0.1:9/sse\", \"transport\": \"sse\"},"
        "\"stream\": {\"url\": \"http://127.0.0.1:9/mcp\", \"transport\": \"http+sse\"}}"));
    QCoreApplication::processEvents();
    QVERIFY(!error->isVisible());
    QVERIFY(add->isEnabled());

    QWidget *list = dialog.findChild<QWidget *>(QStringLiteral("mcpServerList"));
    QVERIFY(list);
    bool sawSseCaption = false;
    bool sawHttpCaption = false;
    for (QLabel *label : list->findChildren<QLabel *>()) {
      if (label->text().contains(QStringLiteral("SSE: http://127.0.0.1:9/sse")))
        sawSseCaption = true;
      if (label->text().contains(QStringLiteral("SSE: http://127.0.0.1:9/mcp")))
        sawHttpCaption = true;
    }
    QVERIFY(sawSseCaption);
    QVERIFY(sawHttpCaption);

    // Non-string and unknown transport values are rejected.
    editor->setPlainText(QStringLiteral(
        "{\"bad\": {\"url\": \"http://127.0.0.1:9/mcp\", \"transport\": 5}}"));
    QCoreApplication::processEvents();
    QVERIFY(error->isVisible());
    QVERIFY(error->text().contains(QStringLiteral("transport")));
    QVERIFY(!add->isEnabled());

    editor->setPlainText(QStringLiteral(
        "{\"bad\": {\"url\": \"http://127.0.0.1:9/mcp\", \"transport\": \"websocket\"}}"));
    QCoreApplication::processEvents();
    QVERIFY(error->isVisible());
    QVERIFY(error->text().contains(QStringLiteral("transport")));
    QVERIFY(!add->isEnabled());
  }

  void mcpFromSettingsReadsHttpConfig()
  {
    QJsonObject servers;
    servers.insert(QStringLiteral("remote"),
                   QJsonObject{{QStringLiteral("url"), QStringLiteral("https://example.test/mcp")},
                               {QStringLiteral("headers"),
                                QJsonObject{{QStringLiteral("Authorization"), QStringLiteral("Bearer t")}}},
                               {QStringLiteral("disabled"), false}});
    servers.insert(QStringLiteral("off"),
                   QJsonObject{{QStringLiteral("url"), QStringLiteral("https://off.test/mcp")},
                               {QStringLiteral("disabled"), true}});
    const QVector<McpServerConfig> configs = McpServerConfig::fromSettings(servers);
    QCOMPARE(configs.size(), 1);
    QVERIFY(configs.first().isHttp());
    QCOMPARE(configs.first().url, QStringLiteral("https://example.test/mcp"));
    QCOMPARE(configs.first().headers.value(QStringLiteral("Authorization")).toString(),
             QStringLiteral("Bearer t"));
  }

  void mcpAuthRowsApiKeyAndSetupStates()
  {
    QTemporaryDir userData;
    QVERIFY(userData.isValid());
    const QByteArray previous = qgetenv("LAZYCODER_USER_DATA");
    qputenv("LAZYCODER_USER_DATA", userData.path().toUtf8());
    const auto restore = [&] {
      if (previous.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
      else qputenv("LAZYCODER_USER_DATA", previous);
    };

    AppSettings settings;
    QJsonObject servers;
    servers.insert(QStringLiteral("remote"),
                   QJsonObject{{QStringLiteral("url"), QStringLiteral("https://remote.test/mcp")},
                               {QStringLiteral("authType"), QStringLiteral("oauth")},
                               {QStringLiteral("auth"),
                                QJsonObject{{QStringLiteral("vendor"), QStringLiteral("Acme")},
                                            {QStringLiteral("registrationUrl"),
                                             QStringLiteral("https://acme.test/register")},
                                            {QStringLiteral("clientApprovalRequired"), true}}}});
    servers.insert(QStringLiteral("api"),
                   QJsonObject{{QStringLiteral("url"), QStringLiteral("https://api.test/mcp")},
                               {QStringLiteral("authType"), QStringLiteral("api-key")},
                               {QStringLiteral("apiKeyUrl"),
                                QStringLiteral("https://api.test/keys")},
                               {QStringLiteral("apiKey"), QStringLiteral("plain-legacy-key")}});
    settings.mcpServers = servers;

    SettingsDialog dialog(&settings, QString());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("mcp"));
    QCoreApplication::processEvents();

    auto *keyEdit = dialog.findChild<QLineEdit *>(QStringLiteral("mcpApiKey_api"));
    QVERIFY(keyEdit);
    QCOMPARE(keyEdit->echoMode(), QLineEdit::Password);
    QVERIFY(keyEdit->text().isEmpty());
    QVERIFY(dialog.findChild<QPushButton *>(QStringLiteral("mcpApiKeyLink_api")));

    auto *remoteStatus = dialog.findChild<QLabel *>(QStringLiteral("mcpAuthStatus_remote"));
    auto *remoteSignIn = dialog.findChild<QPushButton *>(QStringLiteral("mcpSignIn_remote"));
    auto *remoteSetup = dialog.findChild<QPushButton *>(QStringLiteral("mcpAuthSetup_remote"));
    QVERIFY(remoteStatus && remoteSignIn && remoteSetup);
    QCOMPARE(remoteStatus->text(), QStringLiteral("Needs setup"));
    QVERIFY(remoteSetup->text().contains(QStringLiteral("Acme")));
    QVERIFY(remoteSignIn->isEnabled());

    QSignalSpy authSpy(&dialog, &SettingsDialog::mcpAuthRequested);
    remoteSignIn->click();
    QCOMPARE(authSpy.count(), 1);
    QCOMPARE(authSpy.takeFirst().at(0).toString(), QStringLiteral("remote"));

    dialog.setMcpAuthState(QStringLiteral("remote"), QStringLiteral("authorizing"));
    QCOMPARE(remoteStatus->text(), QStringLiteral("Waiting for browser sign-in"));
    QCOMPARE(remoteSignIn->text(), QStringLiteral("Sign in"));
    dialog.setMcpAuthState(QStringLiteral("remote"), QStringLiteral("ready"));
    QCOMPARE(remoteStatus->text(), QStringLiteral("Connected"));
    QCOMPARE(remoteSignIn->text(), QStringLiteral("Reconnect"));

    keyEdit->setFocus();
    QTest::keyClicks(keyEdit, QStringLiteral("sk-ui-secret"));
    QCoreApplication::processEvents();
    dialog.applyTo(&settings);

    const McpOAuthStore store(paths::secretsFile());
    QCOMPARE(store.apiKeyForServer(QStringLiteral("api")), QStringLiteral("sk-ui-secret"));
    const QJsonObject savedApi = settings.mcpServers.value(QStringLiteral("api")).toObject();
    QVERIFY(!savedApi.contains(QStringLiteral("apiKey")));
    QCOMPARE(savedApi.value(QStringLiteral("authType")).toString(), QStringLiteral("api-key"));
    restore();
  }

  void mcpDiscoverShowsBundledBrandLogos()
  {
    McpRegistryClient registry;
    QString registryError;
    QVERIFY2(registry.loadBundled(&registryError), qPrintable(registryError));
    QVERIFY(registry.entries().size() >= 34);
    for (const McpRegistryEntry &entry : registry.entries()) {
      QVERIFY2(!entry.icon.isEmpty(), qPrintable(entry.id));
      const QString svg = QStringLiteral(":/resources/mcp-logos/%1.svg").arg(entry.icon);
      const QString png = QStringLiteral(":/resources/mcp-logos/%1.png").arg(entry.icon);
      QVERIFY2(QFile::exists(svg) || QFile::exists(png),
               qPrintable(QStringLiteral("missing logo for %1 (%2)").arg(entry.id, entry.icon)));
      const QImage logo(QFile::exists(svg) ? svg : png);
      QVERIFY2(!logo.isNull(), qPrintable(QStringLiteral("unreadable logo for %1").arg(entry.id)));
    }

    QTemporaryDir userData;
    QVERIFY(userData.isValid());
    const QByteArray previous = qgetenv("LAZYCODER_USER_DATA");
    qputenv("LAZYCODER_USER_DATA", userData.path().toUtf8());
    const auto restoreEnv = qScopeGuard([&] {
      if (previous.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
      else qputenv("LAZYCODER_USER_DATA", previous);
    });
    Q_UNUSED(restoreEnv);

    AppSettings settings;
    SettingsDialog dialog(&settings, QString());
    dialog.setMcpRegistryBaseUrl(QStringLiteral("http://127.0.0.1:1"));
    dialog.resize(900, 780);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("mcp"));
    QCoreApplication::processEvents();
    QWidget *switcher = nullptr;
    for (QWidget *widget : dialog.findChildren<QWidget *>()) {
      if (widget->property("mcpModeSwitcher").toBool()) {
        switcher = widget;
        break;
      }
    }
    QVERIFY(switcher);
    QPushButton *discoverButton = nullptr;
    for (QPushButton *button : switcher->findChildren<QPushButton *>()) {
      if (button->text() == QStringLiteral("Discover")) {
        discoverButton = button;
        break;
      }
    }
    QVERIFY(discoverButton);
    discoverButton->click();
    QCoreApplication::processEvents();
    auto *list = dialog.findChild<QListView *>(QStringLiteral("mcpDiscoverList"));
    auto *category = dialog.findChild<QComboBox *>(QStringLiteral("mcpDiscoverCategory"));
    QVERIFY(list && category);
    QAbstractItemModel *model = list->model();
    QTRY_VERIFY_WITH_TIMEOUT(model->rowCount() >= 34, 8000);
    const int editors = category->findData(QStringLiteral("3D & game editors"));
    QVERIFY(editors >= 0);
    category->setCurrentIndex(editors);
    QCoreApplication::processEvents();
    QVERIFY(model->rowCount() >= 5);
    QTest::qWait(80);
    const QPixmap shot = list->grab();
    QVERIFY(!shot.isNull());
    shot.save(QStringLiteral("/tmp/opencode/mcp-discover-logos.png"));
  }

  void mcpDiscoverOfflineCatalogAddTestAndDetails()
  {
    QTemporaryDir userData;
    QVERIFY(userData.isValid());
    const QByteArray previous = qgetenv("LAZYCODER_USER_DATA");
    qputenv("LAZYCODER_USER_DATA", userData.path().toUtf8());
    const auto restoreEnv = qScopeGuard([&] {
      if (previous.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
      else qputenv("LAZYCODER_USER_DATA", previous);
    });
    Q_UNUSED(restoreEnv);

    AppSettings settings;
    SettingsDialog dialog(&settings, QString());
    dialog.setMcpRegistryBaseUrl(QStringLiteral("http://127.0.0.1:1"));
    dialog.resize(900, 780);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("mcp"));
    QCoreApplication::processEvents();

    QWidget *switcher = nullptr;
    for (QWidget *widget : dialog.findChildren<QWidget *>()) {
      if (widget->property("mcpModeSwitcher").toBool()) {
        switcher = widget;
        break;
      }
    }
    QVERIFY(switcher);
    QPushButton *discoverButton = nullptr;
    for (QPushButton *button : switcher->findChildren<QPushButton *>()) {
      if (button->text() == QStringLiteral("Discover")) {
        discoverButton = button;
        break;
      }
    }
    QVERIFY(discoverButton);
    discoverButton->click();
    QCoreApplication::processEvents();

    auto *pane = dialog.findChild<QWidget *>(QStringLiteral("mcpDiscoverPane"));
    auto *list = dialog.findChild<QListView *>(QStringLiteral("mcpDiscoverList"));
    auto *search = dialog.findChild<QLineEdit *>(QStringLiteral("mcpDiscoverSearch"));
    auto *category = dialog.findChild<QComboBox *>(QStringLiteral("mcpDiscoverCategory"));
    auto *status = dialog.findChild<QLabel *>(QStringLiteral("mcpDiscoverStatus"));
    auto *editor = dialog.findChild<QTextEdit *>(QStringLiteral("mcpJsonEditor"));
    QVERIFY(pane && list && search && category && status && editor);
    QVERIFY(pane->isVisible());

    QAbstractItemModel *model = list->model();
    QTRY_VERIFY_WITH_TIMEOUT(model->rowCount() >= 34, 8000);
    QTRY_VERIFY_WITH_TIMEOUT(
        status->text().contains(QStringLiteral("bundled signed catalog"), Qt::CaseInsensitive),
        8000);
    QVERIFY(status->text().contains(QStringLiteral("Registry error")));

    const auto findRow = [&](const QString &id) {
      for (int row = 0; row < model->rowCount(); ++row) {
        if (model->index(row, 0).data(Qt::UserRole + 1).toString() == id) return row;
      }
      return -1;
    };
    const auto stateOf = [&](const QString &id) {
      const int row = findRow(id);
      return row < 0 ? QString()
                     : model->index(row, 0).data(Qt::UserRole + 2).toString();
    };
    const auto clickCard = [&](const QString &id, bool action) -> bool {
      const int row = findRow(id);
      if (row < 0) return false;
      const QModelIndex index = model->index(row, 0);
      list->scrollTo(index, QAbstractItemView::PositionAtCenter);
      QCoreApplication::processEvents();
      const QRect item = list->visualRect(index);
      if (!item.isValid() || item.isEmpty()) return false;
      const QRect card = item.adjusted(0, 0, 0, -8);
      QPoint point = card.center();
      if (action) {
        const QRect actionRect(card.right() - 12 - 136,
                               card.top() + (card.height() - 30) / 2, 136, 30);
        point = actionRect.center();
      } else {
        point = QPoint(card.left() + 36, card.center().y());
      }
      QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, point);
      QCoreApplication::processEvents();
      return true;
    };
    const auto visibleDetails = [&dialog]() -> QWidget * {
      for (QWidget *widget :
           dialog.findChildren<QWidget *>(QStringLiteral("mcpRegistryDetails"))) {
        if (widget->isVisible()) return widget;
      }
      return nullptr;
    };

    QVERIFY(findRow(QStringLiteral("gdrive")) >= 0);
    QCOMPARE(stateOf(QStringLiteral("gdrive")), QStringLiteral("needs-setup"));
    QVERIFY(model->index(findRow(QStringLiteral("gdrive")), 0)
                .data(Qt::DisplayRole).toString().contains(QStringLiteral("Needs setup")));
    QCOMPARE(stateOf(QStringLiteral("exa")), QStringLiteral("add"));
    QCOMPARE(stateOf(QStringLiteral("zapier")), QStringLiteral("add"));

    // Search and category filters cover the whole bundled catalog.
    search->setText(QStringLiteral("blender"));
    QCoreApplication::processEvents();
    QVERIFY(findRow(QStringLiteral("blender")) >= 0);
    QVERIFY(model->rowCount() < 34);
    search->clear();
    QCoreApplication::processEvents();
    QCOMPARE(model->rowCount(), 34);
    const int editorCategory = category->findData(QStringLiteral("3D & game editors"));
    QVERIFY(editorCategory >= 0);
    category->setCurrentIndex(editorCategory);
    QCoreApplication::processEvents();
    QVERIFY(model->rowCount() >= 5);
    category->setCurrentIndex(0);
    QCoreApplication::processEvents();
    QCOMPARE(model->rowCount(), 34);

    QSignalSpy addSpy(&dialog, &SettingsDialog::mcpServerAddRequested);
    QSignalSpy authSpy(&dialog, &SettingsDialog::mcpAuthRequested);
    QSignalSpy testSpy(&dialog, &SettingsDialog::mcpConnectionTestRequested);

    // One-click Add for a remote no-auth server.
    QVERIFY(clickCard(QStringLiteral("exa"), true));
    QCOMPARE(addSpy.count(), 1);
    QList<QVariant> added = addSpy.takeFirst();
    QCOMPARE(added.at(0).toString(), QStringLiteral("exa"));
    QJsonObject exaConfig = added.at(1).toJsonObject();
    QCOMPARE(exaConfig.value(QStringLiteral("url")).toString(),
             QStringLiteral("https://mcp.exa.ai/mcp"));
    QVERIFY(!exaConfig.contains(QStringLiteral("command")));
    QVERIFY(QJsonDocument::fromJson(editor->toPlainText().toUtf8())
                .object().contains(QStringLiteral("exa")));
    QCOMPARE(stateOf(QStringLiteral("exa")), QStringLiteral("connecting"));
    dialog.setMcpAuthState(QStringLiteral("exa"), QStringLiteral("ready"));
    dialog.setMcpToolCount(QStringLiteral("exa"), 2);
    QCOMPARE(stateOf(QStringLiteral("exa")), QStringLiteral("connected"));
    QCOMPARE(model->index(findRow(QStringLiteral("exa")), 0).data(Qt::DisplayRole).toString(),
             QStringLiteral("Exa Search — Connected · 2 tools"));
    dialog.setMcpAuthState(QStringLiteral("exa"), QStringLiteral("failed"),
                           QStringLiteral("connection refused"));
    QCOMPARE(stateOf(QStringLiteral("exa")), QStringLiteral("failed"));
    QVERIFY(model->index(findRow(QStringLiteral("exa")), 0)
                .data(Qt::DisplayRole).toString().contains(QStringLiteral("Failed · Log")));

    // One-click Add for a remote OAuth server, then the Needs sign-in state.
    QVERIFY(clickCard(QStringLiteral("zapier"), true));
    QCOMPARE(addSpy.count(), 1);
    added = addSpy.takeFirst();
    QCOMPARE(added.at(0).toString(), QStringLiteral("zapier"));
    const QJsonObject zapierConfig = added.at(1).toJsonObject();
    QCOMPARE(zapierConfig.value(QStringLiteral("url")).toString(),
             QStringLiteral("https://mcp.zapier.com/api/v1/connect"));
    QCOMPARE(zapierConfig.value(QStringLiteral("authType")).toString(),
             QStringLiteral("oauth"));
    QCOMPARE(stateOf(QStringLiteral("zapier")), QStringLiteral("connecting"));
    dialog.setMcpAuthState(QStringLiteral("zapier"), QStringLiteral("needs-auth"),
                           QStringLiteral("Sign in required"));
    QCOMPARE(stateOf(QStringLiteral("zapier")), QStringLiteral("needs-sign-in"));
    QVERIFY(model->index(findRow(QStringLiteral("zapier")), 0)
                .data(Qt::DisplayRole).toString().contains(QStringLiteral("Needs sign-in")));
    QVERIFY(clickCard(QStringLiteral("zapier"), true));
    QCOMPARE(authSpy.count(), 1);
    QCOMPARE(authSpy.takeFirst().at(0).toString(), QStringLiteral("zapier"));

    // Local stdio one-click Add shows the exact command once before launch.
    QString shownCommand;
    const auto acceptCommandDialog = [&](QString *seen) {
      for (QWidget *widget : QApplication::topLevelWidgets()) {
        if (!widget->isVisible()) continue;
        for (QAbstractButton *confirm :
             widget->findChildren<QAbstractButton *>(QStringLiteral("mcpCommandConfirm"))) {
          if (!confirm->isVisible()) continue;
          for (QLabel *label : widget->findChildren<QLabel *>()) {
            if (label->isVisible() && label->text().contains(QStringLiteral("npx")))
              *seen = label->text();
          }
          confirm->click();
          return;
        }
      }
    };
    const auto flushDeferredDeletes = [] {
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      QCoreApplication::processEvents();
    };
    QTimer::singleShot(350, [&] { acceptCommandDialog(&shownCommand); });
    QVERIFY(clickCard(QStringLiteral("seqthink"), true));
    QVERIFY2(shownCommand.contains(
                 QStringLiteral("npx -y @modelcontextprotocol/server-sequential-thinking")),
             qPrintable(shownCommand));
    QCOMPARE(addSpy.count(), 1);
    added = addSpy.takeFirst();
    QCOMPARE(added.at(0).toString(), QStringLiteral("seqthink"));
    const QJsonObject seqConfig = added.at(1).toJsonObject();
    QCOMPARE(seqConfig.value(QStringLiteral("command")).toString(), QStringLiteral("npx"));
    QCOMPARE(seqConfig.value(QStringLiteral("args")).toArray().last().toString(),
             QStringLiteral("@modelcontextprotocol/server-sequential-thinking"));
    flushDeferredDeletes();

    // API-key entry with a required field opens details with its setup checklist.
    QVERIFY(clickCard(QStringLiteral("brave"), true));
    QWidget *details = visibleDetails();
    QVERIFY(details);
    auto *keyField = details->findChild<QLineEdit *>(
        QStringLiteral("mcpRegistryField_BRAVE_API_KEY"));
    auto *addRegistry = details->findChild<QAbstractButton *>(
        QStringLiteral("mcpRegistryAdd"));
    QVERIFY(keyField && addRegistry);
    QCOMPARE(keyField->echoMode(), QLineEdit::Password);
    bool sawChecklist = false;
    for (QLabel *label : details->findChildren<QLabel *>()) {
      if (label->text().contains(QStringLiteral("Setup checklist")))
        sawChecklist = true;
    }
    QVERIFY(sawChecklist);
    keyField->setText(QStringLiteral("BSA-test-secret"));
    QString braveCommand;
    QTimer::singleShot(350, [&] { acceptCommandDialog(&braveCommand); });
    addRegistry->click();
    QCoreApplication::processEvents();
    QVERIFY2(braveCommand.contains(QStringLiteral("@brave/brave-search-mcp-server")),
             qPrintable(braveCommand));
    QVERIFY(!braveCommand.contains(QStringLiteral("BSA-test-secret")));
    QCOMPARE(addSpy.count(), 1);
    added = addSpy.takeFirst();
    QCOMPARE(added.at(0).toString(), QStringLiteral("brave"));
    const QJsonObject braveConfig = added.at(1).toJsonObject();
    QCOMPARE(braveConfig.value(QStringLiteral("env")).toObject()
                 .value(QStringLiteral("BRAVE_API_KEY")).toString(),
             QStringLiteral("BSA-test-secret"));
    QTest::qWait(220);
    QCoreApplication::processEvents();

    // Test connection from details emits a non-destructive probe request.
    QVERIFY(clickCard(QStringLiteral("exa"), false));
    details = visibleDetails();
    QVERIFY(details);
    auto *testButton = details->findChild<QAbstractButton *>(QStringLiteral("mcpRegistryTest"));
    QVERIFY(testButton);
    testButton->click();
    QCOMPARE(testSpy.count(), 1);
    const QList<QVariant> tested = testSpy.takeFirst();
    QCOMPARE(tested.at(0).toString(), QStringLiteral("exa"));
    QCOMPARE(tested.at(1).toJsonObject().value(QStringLiteral("url")).toString(),
             QStringLiteral("https://mcp.exa.ai/mcp"));
    auto *resultLabel = details->findChild<QLabel *>(
        QStringLiteral("mcpRegistryTestResult_exa"));
    QVERIFY(resultLabel);
    QVERIFY(resultLabel->text().contains(QStringLiteral("Testing connection")));
    dialog.setMcpTestResult(QStringLiteral("exa"), true,
                            QStringLiteral("Connected. Found 2 tool(s)."));
    QCOMPARE(resultLabel->text(), QStringLiteral("Connected. Found 2 tool(s)."));
    auto *cancelDetails = details->findChild<QAbstractButton *>(
        QStringLiteral("mcpRegistryCancel"));
    QVERIFY(cancelDetails);
    cancelDetails->click();
    QTest::qWait(220);
    QCoreApplication::processEvents();

    // Editor entry details show prerequisites, safety, test guidance and alternatives.
    QVERIFY(clickCard(QStringLiteral("blender"), true));
    details = visibleDetails();
    QVERIFY(details);
    QVERIFY(details->findChild<QLineEdit *>(QStringLiteral("mcpRegistryField_BLENDER_MCP_DIR")));
    bool sawSafety = false;
    bool sawTestHint = false;
    bool sawAlternatives = false;
    bool sawEditorCheck = false;
    for (QLabel *label : details->findChildren<QLabel *>()) {
      const QString text = label->text();
      if (text.contains(QStringLiteral("Safety:"))) sawSafety = true;
      if (text.contains(QStringLiteral("Test connection:"))) sawTestHint = true;
      if (text.contains(QStringLiteral("Alternatives"))) sawAlternatives = true;
      if (text.contains(QStringLiteral("Editor check:"))) sawEditorCheck = true;
    }
    QVERIFY(sawSafety && sawTestHint && sawAlternatives && sawEditorCheck);
    cancelDetails = details->findChild<QAbstractButton *>(QStringLiteral("mcpRegistryCancel"));
    QVERIFY(cancelDetails);
    cancelDetails->click();
    QTest::qWait(220);
    QCoreApplication::processEvents();

    // Needs-setup templates show guidance and never offer an Add button.
    QVERIFY(clickCard(QStringLiteral("gdrive"), true));
    details = visibleDetails();
    QVERIFY(details);
    QVERIFY(!details->findChild<QAbstractButton *>(QStringLiteral("mcpRegistryAdd")));
    QVERIFY(!details->findChild<QAbstractButton *>(QStringLiteral("mcpRegistryTest")));
    cancelDetails = details->findChild<QAbstractButton *>(QStringLiteral("mcpRegistryCancel"));
    QVERIFY(cancelDetails);
    cancelDetails->click();
    QTest::qWait(220);
    QCoreApplication::processEvents();
  }

  void skillsTabTogglesSearchAndViewsBody()
  {
    QTemporaryDir userData;
    QTemporaryDir ws;
    QVERIFY(userData.isValid() && ws.isValid());
    qputenv("LAZYCODER_USER_DATA", userData.path().toUtf8());
    const QString skillDir = ws.filePath(QStringLiteral(".lazycoder/skills/ui-demo-skill"));
    QVERIFY(QDir().mkpath(skillDir));
    QFile skillFile(skillDir + QStringLiteral("/SKILL.md"));
    QVERIFY(skillFile.open(QIODevice::WriteOnly));
    skillFile.write("---\nname: ui-demo-skill\ndescription: Demo skill for UI checks\n---\n"
                    "# Demo\nUI_DEMO_BODY_MARKER\n");
    skillFile.close();

    AppSettings settings;
    SettingsDialog dialog(&settings, QString(), nullptr, ws.path());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("skills"));
    QCoreApplication::processEvents();

    auto findRow = [&dialog]() -> QWidget * {
      QWidget *host = dialog.findChild<QWidget *>(QStringLiteral("skillsList"));
      if (!host) return nullptr;
      for (QWidget *row : host->findChildren<QWidget *>(QStringLiteral("skillRow"))) {
        if (row->property("skillName").toString() == QStringLiteral("ui-demo-skill")) return row;
      }
      return nullptr;
    };

    auto *search = dialog.findChild<QLineEdit *>(QStringLiteral("skillsSearch"));
    QVERIFY(search);
    search->setText(QStringLiteral("ui-demo-skill"));
    QCoreApplication::processEvents();
    auto saveState = [&dialog]() -> bool {
      for (QPushButton *button : dialog.findChildren<QPushButton *>()) {
        if (button->text().contains(QStringLiteral("Save changes"))) return button->isEnabled();
      }
      return false;
    };
    QVERIFY(!saveState()); // typing a search filter is not a settings change
    QWidget *row = findRow();
    QVERIFY(row);
    QVERIFY(row->isVisible());
    // The search box hides every other skill row.
    QWidget *host = dialog.findChild<QWidget *>(QStringLiteral("skillsList"));
    for (QWidget *other : host->findChildren<QWidget *>(QStringLiteral("skillRow"))) {
      if (other != row) QVERIFY(!other->isVisible());
    }

    // Toggling off persists into disabledSkills and rebuilds the row unchecked.
    auto *toggle = row->findChild<QCheckBox *>(QStringLiteral("skillToggle"));
    QVERIFY(toggle);
    QVERIFY(toggle->isChecked());
    toggle->click();
    QCoreApplication::processEvents();
    row = findRow();
    QVERIFY(row);
    toggle = row->findChild<QCheckBox *>(QStringLiteral("skillToggle"));
    QVERIFY(toggle);
    QVERIFY(!toggle->isChecked());
    QVERIFY(saveState()); // toggling a skill is an unsaved change
    AppSettings applied;
    dialog.applyTo(&applied);
    QVERIFY(applied.disabledSkills.contains(QStringLiteral("ui-demo-skill")));

    // Viewing SKILL.md opens a read-only modal with the full body.
    auto *view = row->findChild<QPushButton *>(QStringLiteral("skillViewButton"));
    QVERIFY(view);
    QString seenBody;
    QTimer::singleShot(100, [&seenBody] {
      auto *modal = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!modal) return;
      auto *viewer = modal->findChild<QPlainTextEdit *>(QStringLiteral("skillViewer"));
      if (viewer) seenBody = viewer->toPlainText();
      modal->accept();
    });
    view->click();
    QCoreApplication::processEvents();
    QVERIFY2(seenBody.contains(QStringLiteral("UI_DEMO_BODY_MARKER")), qPrintable(seenBody));
    QVERIFY(seenBody.contains(QStringLiteral("name: ui-demo-skill")));

    // Clearing the search shows the row again; the reset button exists.
    search->setText(QString());
    QCoreApplication::processEvents();
    row = findRow();
    QVERIFY(row && row->isVisible());
    QVERIFY(dialog.findChild<QPushButton *>(QStringLiteral("skillsResetBundled")));
    QVERIFY(dialog.findChild<QPushButton *>(QStringLiteral("skillsAddFromFolder")));
    qunsetenv("LAZYCODER_USER_DATA");
  }


  void skillsTabShowsUsageUndoRetire()
  {
    QTemporaryDir userData;
    QTemporaryDir ws;
    QVERIFY(userData.isValid() && ws.isValid());
    qputenv("LAZYCODER_USER_DATA", userData.path().toUtf8());
    const QString v1 = QStringLiteral(
        "---\nname: live-demo\ndescription: Live demo skill v1\n---\n\n# Live Demo\n\n"
        "## Steps\n\n1. V1_BODY_MARKER\n\n## Checks\n\n- Pass.\n\n## Parameters\n\n"
        "- `${workspace}`: root.\n");
    const QString v2 = QStringLiteral(
        "---\nname: live-demo\ndescription: Live demo skill v2\n---\n\n# Live Demo\n\n"
        "## Steps\n\n1. V2_BODY_MARKER\n\n## Checks\n\n- Pass.\n\n## Parameters\n\n"
        "- `${workspace}`: root.\n");
    SkillInstallResult first = installSkillDraft(v1, QStringLiteral("project"), ws.path(), {}, true,
                                                 QStringLiteral("First"));
    QVERIFY2(first.ok, qPrintable(first.error));
    SkillInstallResult second = installSkillDraft(v2, QStringLiteral("project"), ws.path(), {}, true,
                                                  QStringLiteral("Second"));
    QVERIFY2(second.ok, qPrintable(second.error));
    recordSkillUse(QStringLiteral("live-demo"), ws.path());
    recordSkillUse(QStringLiteral("live-demo"), ws.path());
    recordSkillFailure(QStringLiteral("live-demo"), ws.path());
    recordSkillFailure(QStringLiteral("live-demo"), ws.path());

    AppSettings settings;
    SettingsDialog dialog(&settings, QString(), nullptr, ws.path());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("skills"));
    QCoreApplication::processEvents();

    auto findRow = [&dialog]() -> QWidget * {
      QWidget *host = dialog.findChild<QWidget *>(QStringLiteral("skillsList"));
      if (!host) return nullptr;
      for (QWidget *row : host->findChildren<QWidget *>(QStringLiteral("skillRow"))) {
        if (row->property("skillName").toString() == QStringLiteral("live-demo")) return row;
      }
      return nullptr;
    };

    QWidget *row = findRow();
    QVERIFY(row);
    auto *usageLabel = row->findChild<QLabel *>(QStringLiteral("skillUsageLabel"));
    QVERIFY(usageLabel);
    QVERIFY2(usageLabel->text().contains(QStringLiteral("Used 2 times")),
             qPrintable(usageLabel->text()));
    QVERIFY(usageLabel->text().contains(QStringLiteral("2 failures")));
    auto *attentionLabel = row->findChild<QLabel *>(QStringLiteral("skillAttentionLabel"));
    QVERIFY(attentionLabel);
    QVERIFY(attentionLabel->text().contains(QStringLiteral("failed 2 of 2 uses")));
    auto *history = row->findChild<QPushButton *>(QStringLiteral("skillHistoryButton"));
    QVERIFY(history);
    QVERIFY(history->text().contains(QStringLiteral("Versions (2)")));
    QVERIFY(row->findChild<QPushButton *>(QStringLiteral("skillUndoVersionButton")));
    QVERIFY(row->findChild<QPushButton *>(QStringLiteral("skillEditButton")));

    // Version history modal lists both versions, v2 active before undo.
    QString historyText;
    QTimer::singleShot(100, [&historyText] {
      auto *modal = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!modal) return;
      if (auto *viewer = modal->findChild<QPlainTextEdit *>(QStringLiteral("skillHistoryViewer")))
        historyText = viewer->toPlainText();
      modal->accept();
    });
    history->click();
    QCoreApplication::processEvents();
    QVERIFY2(historyText.contains(QStringLiteral("v2 (active)")), qPrintable(historyText));
    QVERIFY(historyText.contains(QStringLiteral("v1")));

    // Undo restores v1, emits skillsChanged, and removes the undo button.
    QSignalSpy skillsSpy(&dialog, &SettingsDialog::skillsChanged);
    row = findRow();
    QVERIFY(row);
    auto *undo = row->findChild<QPushButton *>(QStringLiteral("skillUndoVersionButton"));
    QVERIFY(undo);
    undo->click();
    QCoreApplication::processEvents();
    QCOMPARE(skillsSpy.count(), 1);
    const QVector<SkillVersion> afterUndo =
        skillVersions(QStringLiteral("live-demo"), QStringLiteral("project"), ws.path());
    QCOMPARE(afterUndo.size(), 2);
    QVERIFY(afterUndo.at(0).active);
    QVERIFY(!afterUndo.at(1).active);
    {
      QFile file(ws.filePath(QStringLiteral(".lazycoder/skills/live-demo/SKILL.md")));
      QVERIFY(file.open(QIODevice::ReadOnly));
      QVERIFY(QString::fromUtf8(file.readAll()).contains(QStringLiteral("V1_BODY_MARKER")));
    }
    row = findRow();
    QVERIFY(row);
    QVERIFY(!row->findChild<QPushButton *>(QStringLiteral("skillUndoVersionButton")));

    // Retire asks for confirmation, adds the marker, disables the toggle and shows Restore.
    auto *retire = row->findChild<QPushButton *>(QStringLiteral("skillRetireButton"));
    QVERIFY(retire);
    QTimer::singleShot(100, [] {
      auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
      if (!box) return;
      if (QAbstractButton *yes = box->button(QMessageBox::Yes)) yes->click();
      else box->accept();
    });
    retire->click();
    QCoreApplication::processEvents();
    QVERIFY(QFileInfo::exists(ws.filePath(QStringLiteral(".lazycoder/skills/live-demo/.retired"))));
    QVERIFY(skillsSpy.count() >= 2);
    row = findRow();
    QVERIFY(row);
    auto *source = row->findChild<QLabel *>(QStringLiteral("skillSourceLabel"));
    QVERIFY(source);
    QVERIFY(source->text().contains(QStringLiteral("retired")));
    auto *toggle = row->findChild<QCheckBox *>(QStringLiteral("skillToggle"));
    QVERIFY(toggle);
    QVERIFY(!toggle->isEnabled());
    QVERIFY(!toggle->isChecked());
    QVERIFY(row->findChild<QPushButton *>(QStringLiteral("skillRestoreButton")));
    QVERIFY(!row->findChild<QPushButton *>(QStringLiteral("skillRetireButton")));

    // Restore removes the marker and brings the skill back.
    row->findChild<QPushButton *>(QStringLiteral("skillRestoreButton"))->click();
    QCoreApplication::processEvents();
    QVERIFY(!QFileInfo::exists(ws.filePath(QStringLiteral(".lazycoder/skills/live-demo/.retired"))));
    row = findRow();
    QVERIFY(row);
    QVERIFY(row->findChild<QPushButton *>(QStringLiteral("skillRetireButton")));
    QVERIFY(!row->findChild<QPushButton *>(QStringLiteral("skillRestoreButton")));

    // Edit opens the approval dialog prefilled with the current body; cancelling changes nothing.
    auto *edit = row->findChild<QPushButton *>(QStringLiteral("skillEditButton"));
    QVERIFY(edit);
    QString editBody;
    QTimer::singleShot(100, [&editBody] {
      auto *modal = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!modal) return;
      if (auto *editor = modal->findChild<QPlainTextEdit *>(QStringLiteral("skillDraftEditor")))
        editBody = editor->toPlainText();
      if (auto *cancel = modal->findChild<QPushButton *>(QStringLiteral("skillCancelButton")))
        cancel->click();
      else
        modal->reject();
    });
    edit->click();
    QCoreApplication::processEvents();
    QVERIFY2(editBody.contains(QStringLiteral("V1_BODY_MARKER")), qPrintable(editBody));
    qunsetenv("LAZYCODER_USER_DATA");
  }

  void memorySettingsPersist()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString file = dir.filePath(QStringLiteral("settings.json"));
    AppSettings settings;
    settings.memoryBank = true;
    settings.memoryPaused = true;
    settings.memoryDisabledProjects = {dir.path(), dir.path()};
    settings.sanitize();
    QCOMPARE(settings.memoryDisabledProjects.size(), 1);
    QVERIFY(settings.save(file));
    const AppSettings loaded = AppSettings::load(file);
    QVERIFY(loaded.memoryBank);
    QVERIFY(loaded.memoryPaused);
    QVERIFY(loaded.memoryDisabledProjects.contains(QDir::cleanPath(dir.path())));
  }

  void memoryTabManagesFactsAndPersistsSettings()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    const QString dbPath = MemoryStore::databasePathFor(ws.path());
    {
      MemoryStore store(dbPath, ws.path());
      QString error;
      QVERIFY2(store.open(&error), qPrintable(error));
      MemoryNode active;
      active.type = QStringLiteral("tool-command");
      active.name = QStringLiteral("build-cmd");
      active.data = QStringLiteral("Run ninja -C build before tests");
      active.scope = ws.path();
      active.source = QStringLiteral("user: remember this");
      QVERIFY(store.remember(active, false, false, &error) > 0);
      MemoryNode closed;
      closed.type = QStringLiteral("decision");
      closed.name = QStringLiteral("old-choice");
      closed.data = QStringLiteral("Was going to use JSON");
      closed.scope = ws.path();
      closed.source = QStringLiteral("test");
      QVERIFY(store.remember(closed, false, false, &error) > 0);
      QCOMPARE(store.forget(QStringLiteral("old-choice"), ws.path()), 1);
    }

    AppSettings settings;
    settings.memoryBank = true;
    settings.memoryPaused = false;
    SettingsDialog dialog(&settings, QString(), nullptr, ws.path());
    dialog.resize(900, 700);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.setTab(QStringLiteral("memory"));
    QCoreApplication::processEvents();

    auto saveEnabled = [&dialog]() -> bool {
      for (QPushButton *button : dialog.findChildren<QPushButton *>()) {
        if (button->text().contains(QStringLiteral("Save changes"))) return button->isEnabled();
      }
      return false;
    };
    auto rows = [&dialog]() -> QVector<QWidget *> {
      QVector<QWidget *> out;
      QWidget *host = dialog.findChild<QWidget *>(QStringLiteral("memoryList"));
      if (!host) return out;
      for (QWidget *row : host->findChildren<QWidget *>(QStringLiteral("memoryRow")))
        out.append(row);
      return out;
    };
    auto rowNamed = [&](const QString &name) -> QWidget * {
      for (QWidget *row : rows()) {
        if (row->property("memoryName").toString() == name) return row;
      }
      return nullptr;
    };

    auto *enabled = dialog.findChild<QAbstractButton *>(QStringLiteral("memoryEnabled"));
    auto *paused = dialog.findChild<QAbstractButton *>(QStringLiteral("memoryPaused"));
    auto *projectOff = dialog.findChild<QAbstractButton *>(QStringLiteral("memoryProjectOff"));
    QVERIFY(enabled && paused && projectOff);
    QVERIFY(enabled->isChecked());
    QVERIFY(!paused->isChecked());
    QVERIFY(!projectOff->isChecked());

    // Local-only + provider note is shown.
    bool sawProviderNote = false;
    for (QLabel *label : dialog.findChildren<QLabel *>()) {
      if (label->text().contains(QStringLiteral("model provider"))
          && label->text().contains(QStringLiteral("SQLite"))) sawProviderNote = true;
    }
    QVERIFY(sawProviderNote);

    QVERIFY(!saveEnabled());
    auto *search = dialog.findChild<QLineEdit *>(QStringLiteral("memorySearch"));
    auto *showClosed = dialog.findChild<QCheckBox *>(QStringLiteral("memoryShowClosed"));
    QVERIFY(search && showClosed);
    QVERIFY(dialog.findChild<QPushButton *>(QStringLiteral("memoryExport")));
    QVERIFY(dialog.findChild<QPushButton *>(QStringLiteral("memoryForgetAll")));

    // Active fact is listed; closed history is hidden until requested.
    QWidget *activeRow = rowNamed(QStringLiteral("build-cmd"));
    QVERIFY(activeRow);
    QVERIFY(activeRow->findChild<QLabel *>(QStringLiteral("memoryText"))->text().contains(QStringLiteral("ninja")));
    QVERIFY(!rowNamed(QStringLiteral("old-choice")));
    showClosed->click();
    QCoreApplication::processEvents();
    QVERIFY(rowNamed(QStringLiteral("old-choice")));

    // Search filters live and does not mark settings dirty.
    search->setText(QStringLiteral("ninja"));
    QCoreApplication::processEvents();
    QVERIFY(rowNamed(QStringLiteral("build-cmd")));
    QVERIFY(!rowNamed(QStringLiteral("old-choice")));
    QVERIFY(!saveEnabled());
    search->setText(QStringLiteral("zzz-no-match"));
    QCoreApplication::processEvents();
    QVERIFY(dialog.findChild<QLabel *>(QStringLiteral("memoryEmpty")));
    search->clear();
    QCoreApplication::processEvents();

    // Why expands an explanation with source and budget metadata.
    activeRow = rowNamed(QStringLiteral("build-cmd"));
    QVERIFY(activeRow);
    auto *why = activeRow->findChild<QPushButton *>(QStringLiteral("memoryWhyButton"));
    QVERIFY(why);
    why->click();
    QCoreApplication::processEvents();
    auto *whyLabel = activeRow->findChild<QLabel *>(QStringLiteral("memoryWhy"));
    QVERIFY(whyLabel && whyLabel->isVisible());
    QVERIFY(whyLabel->text().contains(QStringLiteral("Why:")));
    QVERIFY(whyLabel->text().contains(QStringLiteral("remember")));

    // Edit creates a new active version via the store.
    QString edited;
    QTimer::singleShot(100, [&edited] {
      auto *modal = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
      if (!modal) return;
      if (auto *plain = modal->findChild<QPlainTextEdit *>())
        plain->setPlainText(QStringLiteral("Run meson compile before tests"));
      else if (auto *line = modal->findChild<QLineEdit *>())
        line->setText(QStringLiteral("Run meson compile before tests"));
      edited = QStringLiteral("offered");
      modal->accept();
    });
    activeRow->findChild<QPushButton *>(QStringLiteral("memoryEditButton"))->click();
    QCoreApplication::processEvents();
    QCOMPARE(edited, QStringLiteral("offered"));
    QCoreApplication::processEvents();
    activeRow = rowNamed(QStringLiteral("build-cmd"));
    QVERIFY(activeRow);
    QVERIFY(activeRow->findChild<QLabel *>(QStringLiteral("memoryText"))->text().contains(QStringLiteral("meson")));
    {
      MemoryStore check(dbPath, ws.path());
      QVERIFY(check.open());
      const QVector<MemoryNode> history = check.history(QStringLiteral("build-cmd"));
      QCOMPARE(history.size(), 2);
    }

    // Delete asks for confirmation and hard-deletes the row.
    bool deletePromptSeen = false;
    QTimer::singleShot(100, [&deletePromptSeen] {
      QWidget *modal = QApplication::activeModalWidget();
      if (!modal) return;
      deletePromptSeen = true;
      for (QAbstractButton *button : modal->findChildren<QAbstractButton *>()) {
        if (button->text().remove(QLatin1Char('&')).compare(QStringLiteral("Yes"), Qt::CaseInsensitive) == 0) {
          button->click();
          return;
        }
      }
      if (auto *box = qobject_cast<QMessageBox *>(modal)) {
        if (QAbstractButton *yes = box->button(QMessageBox::Yes)) yes->click();
        else box->done(QMessageBox::Yes);
      } else {
        modal->close();
      }
    });
    rowNamed(QStringLiteral("build-cmd"))
        ->findChild<QPushButton *>(QStringLiteral("memoryDeleteButton"))
        ->click();
    QCoreApplication::processEvents();
    QVERIFY(deletePromptSeen);
    QVERIFY(!rowNamed(QStringLiteral("build-cmd")));
    {
      MemoryStore check(dbPath, ws.path());
      QVERIFY(check.open());
      QVERIFY(check.search(QStringLiteral("build-cmd"), ws.path(), true, 50).isEmpty());
    }

    // Switches persist into AppSettings; turning project memory off records the root.
    paused->click();
    projectOff->click();
    QCoreApplication::processEvents();
    QVERIFY(saveEnabled());
    AppSettings applied;
    dialog.applyTo(&applied);
    QVERIFY(applied.memoryBank);
    QVERIFY(applied.memoryPaused);
    QVERIFY(applied.memoryDisabledProjects.contains(QDir::cleanPath(ws.path())));

    projectOff->click();
    enabled->click();
    QCoreApplication::processEvents();
    AppSettings applied2;
    dialog.applyTo(&applied2);
    QVERIFY(!applied2.memoryBank);
    QVERIFY(!applied2.memoryDisabledProjects.contains(QDir::cleanPath(ws.path())));

    const QPixmap shot = dialog.grab();
    QVERIFY(!shot.isNull());
    shot.save(QStringLiteral("/tmp/opencode/settings-memory.png"));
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

  void appearanceTabHasBackgroundControls()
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
    QCOMPARE(nav->item(1)->text(), QStringLiteral("Appearance"));

    dialog.setTab(QStringLiteral("appearance"));
    QCoreApplication::processEvents();
    auto *stack = dialog.findChild<QStackedWidget *>();
    QVERIFY(stack);
    QCOMPARE(stack->currentIndex(), 1);
    QCOMPARE(nav->currentRow(), 1);

    bool upload = false;
    bool builtIn = false;
    for (QPushButton *button : dialog.findChildren<QPushButton *>()) {
      if (button->text().startsWith(QStringLiteral("Upload image"))) upload = button->isVisible();
      if (button->text() == QStringLiteral("Use built-in")) builtIn = button->isVisible();
    }
    QVERIFY(upload);
    QVERIFY(builtIn);
  }

  void staleBackgroundNameFallsBackOnApply()
  {
    AppSettings settings;
    settings.backgroundImage = QStringLiteral("bg-") + QString(24, QLatin1Char('f'))
        + QStringLiteral(".webp");
    SettingsDialog dialog(&settings, QString());
    dialog.applyTo(&settings);
    QVERIFY(dialog.backgroundError().isEmpty());
    QVERIFY(settings.backgroundImage.isEmpty()); // missing file cleaned up on save
  }

  void existingManagedBackgroundSurvivesApply()
  {
    QTemporaryDir sourceDir;
    QVERIFY(sourceDir.isValid());
    QImage source(320, 180, QImage::Format_ARGB32_Premultiplied);
    source.fill(QColor(70, 90, 180));
    const QString sourcePath = sourceDir.filePath(QStringLiteral("home.png"));
    QVERIFY(source.save(sourcePath));

    QString error;
    const QString staged = BackgroundStore::instance().stageImport(sourcePath, &error);
    QVERIFY2(!staged.isEmpty(), qPrintable(error));
    const QString managed = BackgroundStore::instance().commitSelection(staged, &error);
    QVERIFY2(BackgroundStore::validManagedName(managed), qPrintable(error));

    AppSettings settings;
    settings.backgroundImage = managed;
    settings.backgroundDim = 65;
    settings.backgroundFocused = false;
    SettingsDialog dialog(&settings, QString());
    dialog.applyTo(&settings);
    QVERIFY(dialog.backgroundError().isEmpty());
    QCOMPARE(settings.backgroundImage, managed);
    QCOMPARE(settings.backgroundDim, 65);
    QVERIFY(!settings.backgroundFocused);
    QVERIFY(QFileInfo(BackgroundStore::instance().resolve(managed)).isFile());

    // Cleanup for the shared test data folder.
    BackgroundStore::instance().setFromSettings(QString(), 50, true);
    QDir(paths::backgroundsDir()).removeRecursively();
  }

  void appearanceGenerationControlsPersistAndAdoptDraft()
  {
    BackgroundStore::instance().setFromSettings(QString(), 50, true);
    QDir(paths::backgroundsDir()).removeRecursively();

    const QString staged =
        BackgroundStore::instance().stageImage(settingsPngBytes());
    QVERIFY(BackgroundStore::validStagedName(staged));

    {
      AppSettings settings;
      SettingsDialog dialog(&settings, QString());
      auto *model = dialog.findChild<QLineEdit *>(QStringLiteral("backgroundModel"));
      auto *url = dialog.findChild<QLineEdit *>(QStringLiteral("backgroundBaseUrl"));
      auto *prompt = dialog.findChild<QTextEdit *>(QStringLiteral("backgroundPrompt"));
      auto *useRef = dialog.findChild<QCheckBox *>(QStringLiteral("backgroundUseReference"));
      auto *generate = dialog.findChild<QPushButton *>(QStringLiteral("backgroundGenerate"));
      auto *status = dialog.findChild<QLabel *>(QStringLiteral("backgroundStatus"));
      QVERIFY(model);
      QVERIFY(url);
      QVERIFY(prompt);
      QVERIFY(useRef);
      QVERIFY(generate);
      QVERIFY(status);
      QCOMPARE(model->text(), QStringLiteral("gpt-image-1"));
      QVERIFY(!useRef->isEnabled()); // built-in background has no reference image
      QCOMPARE(generate->text(), QStringLiteral("Generate draft"));

      // Empty prompt fails validation without starting a network request.
      generate->click();
      QVERIFY(status->text().contains(QStringLiteral("Describe")));
      QCOMPARE(generate->text(), QStringLiteral("Generate draft"));

      model->setText(QStringLiteral("dall-e-3"));
      url->setText(QStringLiteral("https://images.example/v1"));
      prompt->setPlainText(QStringLiteral("a quiet mountain lake"));
      dialog.applyTo(&settings);
      QCOMPARE(settings.backgroundImageModel, QStringLiteral("dall-e-3"));
      QCOMPARE(settings.backgroundImageBaseUrl, QStringLiteral("https://images.example/v1"));
      QCOMPARE(settings.backgroundImagePrompt, QStringLiteral("a quiet mountain lake"));
    }
    QVERIFY(QFileInfo(BackgroundStore::instance().resolve(staged)).isFile());

    {
      AppSettings settings;
      SettingsDialog dialog(&settings, QString());
      dialog.adoptBackgroundDraft(staged, QStringLiteral("Draft ready."));
      auto *useRef = dialog.findChild<QCheckBox *>(QStringLiteral("backgroundUseReference"));
      auto *status = dialog.findChild<QLabel *>(QStringLiteral("backgroundStatus"));
      QVERIFY(useRef && useRef->isEnabled());
      QVERIFY(status && status->text().contains(QStringLiteral("Draft ready")));
      QCOMPARE(BackgroundStore::instance().activePath(),
               BackgroundStore::instance().resolve(staged));
      dialog.applyTo(&settings);
      QVERIFY(BackgroundStore::validManagedName(settings.backgroundImage));
      QVERIFY(BackgroundStore::instance().resolve(staged).isEmpty()); // promoted
      QVERIFY(QFileInfo(BackgroundStore::instance().resolve(settings.backgroundImage)).isFile());
    }

    // An adopted draft that is never saved is discarded with the dialog.
    const QString discarded =
        BackgroundStore::instance().stageImage(settingsPngBytes());
    QVERIFY(BackgroundStore::validStagedName(discarded));
    {
      AppSettings settings;
      SettingsDialog dialog(&settings, QString());
      dialog.adoptBackgroundDraft(discarded, QString());
      QVERIFY(QFileInfo(BackgroundStore::instance().resolve(discarded)).isFile());
    }
    QVERIFY(BackgroundStore::instance().resolve(discarded).isEmpty());

    BackgroundStore::instance().setFromSettings(QString(), 50, true);
    QDir(paths::backgroundsDir()).removeRecursively();
  }

  void generateButtonStagesPreviewDraft()
  {
    BackgroundStore::instance().setFromSettings(QString(), 50, true);
    QDir(paths::backgroundsDir()).removeRecursively();

    ImageApiStub stub;
    QVERIFY(stub.listen());
    AppSettings settings;
    settings.baseUrl = QStringLiteral("https://api.example/v1");
    settings.backgroundImageBaseUrl = stub.baseUrl();
    settings.backgroundImageModel = QStringLiteral("gpt-image-1");
    settings.backgroundImagePrompt = QStringLiteral("a calm lake");

    {
      SettingsDialog dialog(&settings, QStringLiteral("sk-test"));
      dialog.resize(900, 700);
      dialog.show();
      QVERIFY(QTest::qWaitForWindowExposed(&dialog));
      auto *generate = dialog.findChild<QPushButton *>(QStringLiteral("backgroundGenerate"));
      auto *status = dialog.findChild<QLabel *>(QStringLiteral("backgroundStatus"));
      QVERIFY(generate);
      QVERIFY(status);
      generate->click();
      QTRY_VERIFY_WITH_TIMEOUT(status->text().contains(QStringLiteral("Draft generated")), 10000);
      QCOMPARE(generate->text(), QStringLiteral("Generate draft"));
      QVERIFY(!BackgroundStore::instance().activePath().isEmpty());
      QVERIFY(QFileInfo(BackgroundStore::instance().activePath()).isFile());
      QVERIFY(BackgroundStore::instance().persistedManagedName().isEmpty());
      QVERIFY(stub.headers_.toLower().contains("authorization: bearer sk-test"));
      const QJsonObject body = QJsonDocument::fromJson(stub.body_).object();
      QCOMPARE(body.value(QStringLiteral("model")).toString(), QStringLiteral("gpt-image-1"));
      QCOMPARE(body.value(QStringLiteral("prompt")).toString(), QStringLiteral("a calm lake"));
      QVERIFY(!body.contains(QStringLiteral("response_format")));

      dialog.applyTo(&settings);
      QVERIFY(BackgroundStore::validManagedName(settings.backgroundImage));
      QVERIFY(QFileInfo(BackgroundStore::instance().resolve(settings.backgroundImage)).isFile());
    }

    BackgroundStore::instance().setFromSettings(QString(), 50, true);
    QDir(paths::backgroundsDir()).removeRecursively();
  }
};

QTEST_MAIN(TestSettingsDialog)
#include "test_settingsdialog.moc"
