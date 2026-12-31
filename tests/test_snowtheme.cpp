#include "core/paths.h"
#include "core/settings.h"
#include "ui/composer.h"
#include "ui/chatview.h"
#include "ui/mainwindow.h"
#include "ui/settingsdialog.h"
#include "ui/snow.h"

#include <QAbstractButton>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLayout>
#include <QPushButton>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

using namespace lazycoder;

namespace lazycoder {

// Same friend name as the other MainWindow tests (separate executable).
struct MainWindowPerfProbe {
  static AppSettings &settings(MainWindow &w) { return w.settings_; }
};

} // namespace lazycoder

class SnowThemeTest : public QObject {
  Q_OBJECT
private slots:
  void settingsRoundTrip()
  {
    QTemporaryDir dataDir;
    QVERIFY(dataDir.isValid());
    const QByteArray previousData = qgetenv("LAZYCODER_USER_DATA");
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
    const auto restoreData = QScopeGuard([&] {
      if (previousData.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
      else qputenv("LAZYCODER_USER_DATA", previousData);
    });

    AppSettings defaults;
    QVERIFY(defaults.snowTheme);
    const QString file = dataDir.filePath(QStringLiteral("settings.json"));
    defaults.snowTheme = false;
    QVERIFY(defaults.save(file));

    QFile handle(file);
    QVERIFY(handle.open(QIODevice::ReadOnly));
    const QJsonObject raw = QJsonDocument::fromJson(handle.readAll()).object();
    QCOMPARE(raw.value(QStringLiteral("snowTheme")).toBool(), false);
    QVERIFY(!AppSettings::load(file).snowTheme);
  }

  void composerMarginFollowsSetting()
  {
    const bool previous = snow::enabled();
    const auto restoreSnow = QScopeGuard([&] { snow::setEnabled(previous); });

    snow::setEnabled(false);
    Composer off;
    QCOMPARE(off.layout()->contentsMargins().top(), 0);

    snow::setEnabled(true);
    off.applySnow();
    QCOMPARE(off.layout()->contentsMargins().top(), snow::kCapRise);

    Composer on;
    QCOMPARE(on.layout()->contentsMargins().top(), snow::kCapRise);
    snow::setEnabled(false);
    on.applySnow();
    QCOMPARE(on.layout()->contentsMargins().top(), 0);
  }

  void appearanceSwitchUpdatesComposersAndSnowfall()
  {
    QTemporaryDir dataDir;
    QVERIFY(dataDir.isValid());
    const QByteArray previousData = qgetenv("LAZYCODER_USER_DATA");
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
    const auto restore = QScopeGuard([&] {
      snow::setEnabled(true);
      if (previousData.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
      else qputenv("LAZYCODER_USER_DATA", previousData);
    });
    snow::setEnabled(true);

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();

    auto *homeSnow = window.findChild<QWidget *>(QStringLiteral("snowfall"));
    QVERIFY(homeSnow);
    QVERIFY(!homeSnow->isHidden());
    Composer *homeComposer = window.modelComposer();
    QVERIFY(homeComposer);
    QCOMPARE(homeComposer->layout()->contentsMargins().top(), snow::kCapRise);

    // Any Composer in the window tree must follow the switch.
    Composer extra(&window);
    extra.show();
    QCOMPARE(extra.layout()->contentsMargins().top(), snow::kCapRise);

    window.openSettingsTab(QStringLiteral("appearance"));
    QCoreApplication::processEvents();
    auto *dialog = window.findChild<SettingsDialog *>();
    QVERIFY(dialog);
    auto *toggle = dialog->findChild<QAbstractButton *>(QStringLiteral("snowThemeSwitch"));
    QVERIFY(toggle);
    QVERIFY(toggle->isChecked());

    toggle->setChecked(false);
    QVERIFY(!snow::enabled());
    QCOMPARE(homeComposer->layout()->contentsMargins().top(), 0);
    QCOMPARE(extra.layout()->contentsMargins().top(), 0);
    QVERIFY(homeSnow->isHidden());

    // Cancel restores the saved setting and UI immediately.
    QVERIFY(QMetaObject::invokeMethod(dialog, "cancelled"));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(snow::enabled());
    QCOMPARE(homeComposer->layout()->contentsMargins().top(), snow::kCapRise);
    QCOMPARE(extra.layout()->contentsMargins().top(), snow::kCapRise);
    QVERIFY(!homeSnow->isHidden());

    // Turning it off and saving persists false and keeps the UI updated.
    window.openSettingsTab(QStringLiteral("appearance"));
    QCoreApplication::processEvents();
    auto *dialog2 = window.findChild<SettingsDialog *>();
    QVERIFY(dialog2);
    auto *toggle2 = dialog2->findChild<QAbstractButton *>(QStringLiteral("snowThemeSwitch"));
    QVERIFY(toggle2);
    toggle2->setChecked(false);
    QVERIFY(!snow::enabled());
    QPushButton *save = nullptr;
    for (QPushButton *button : dialog2->findChildren<QPushButton *>()) {
      if (button->text() == QStringLiteral("Save changes")) {
        save = button;
        break;
      }
    }
    QVERIFY(save);
    QVERIFY(save->isEnabled());
    save->click();
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    QVERIFY(!MainWindowPerfProbe::settings(window).snowTheme);
    QVERIFY(!AppSettings::load(paths::settingsFile()).snowTheme);
    QVERIFY(!snow::enabled());
    QCOMPARE(homeComposer->layout()->contentsMargins().top(), 0);
    QCOMPARE(extra.layout()->contentsMargins().top(), 0);
    QVERIFY(homeSnow->isHidden());
  }

  void chatAndIdeComposersOmitSnowCap()
  {
    QTemporaryDir dataDir;
    QVERIFY(dataDir.isValid());
    const QByteArray previousData = qgetenv("LAZYCODER_USER_DATA");
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
    const bool previousSnow = snow::enabled();
    snow::setEnabled(true);
    const auto restore = QScopeGuard([&] {
      snow::setEnabled(previousSnow);
      if (previousData.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
      else qputenv("LAZYCODER_USER_DATA", previousData);
    });
    const QString project = dataDir.path() + QStringLiteral("/project");
    QDir().mkpath(project);

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();

    Composer *homeComposer = window.modelComposer();
    QVERIFY(homeComposer);
    QCOMPARE(homeComposer->layout()->contentsMargins().top(), snow::kCapRise);

    QWidget host;
    ChatView *view = window.createIdeChatView(project, &host);
    QVERIFY(view);
    QVERIFY(view->composer());
    QCOMPARE(view->composer()->layout()->contentsMargins().top(), 0);
    if (view->sideComposer())
      QCOMPARE(view->sideComposer()->layout()->contentsMargins().top(), 0);
    view->composer()->applySnow();
    QCOMPARE(view->composer()->layout()->contentsMargins().top(), 0);
    if (view->sideComposer()) {
      view->sideComposer()->applySnow();
      QCOMPARE(view->sideComposer()->layout()->contentsMargins().top(), 0);
    }
  }
};

QTEST_MAIN(SnowThemeTest)
#include "test_snowtheme.moc"
