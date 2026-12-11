#include "ui/settingsdialog.h"

#include "ui/authwindow.h"

#include <QtTest>
#include <QUrl>
#include <QAbstractButton>
#include <QLineEdit>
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

  void apiKeySemantics()
  {
    AppSettings settings;
    SettingsDialog dialog(&settings, QStringLiteral("sk-stored"));
    QCOMPARE(dialog.apiKey(), QStringLiteral("sk-stored"));
  }
};

QTEST_MAIN(TestSettingsDialog)
#include "test_settingsdialog.moc"
