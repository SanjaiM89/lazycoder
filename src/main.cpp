#include "core/crashguard.h"
#include "core/paths.h"
#include "core/settings.h"
#include "core/theme.h"
#include "ui/authwindow.h"
#include "ui/icons.h"
#include "agent/mcpbridge.h"
#include "ui/mainwindow.h"
#include "ide/IdePage.h"
#include "ide/ui/CodeEditor.h"
#include "ide/ui/FindReplaceBar.h"
#include "ui/snow.h"
#include "agent/skillrequirements.h"
#include "agent/skills.h"
#include <cstdio>
#include "ui/composer.h"
#include "ui/dockerpanel.h"
#include "ui/previewpanel.h"
#include "ui/widgets.h"

#include <QDir>
#include <QProcess>

#include <exception>
#include <QScreen>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

#include <QAbstractButton>

#include <QApplication>
#include <QCoreApplication>

#include <signal.h>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QTimer>
#include <QInputDialog>
#include <QMessageBox>
#include <QEventLoop>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>
#include <QPainter>
#include <QVariantAnimation>
#include <QEasingCurve>

#include "ui/glassbutton.h"
#include "ui/vaultprompt.h"

namespace {

} // namespace

int main(int argc, char *argv[])
{
#ifdef Q_OS_UNIX
  signal(SIGPIPE, SIG_IGN); // QProcess children must not kill the app on EPIPE
#endif
  for (int i = 1; i < argc; ++i) {
    if (QString::fromUtf8(argv[i]) == QStringLiteral("--mcp-bridge")) {
      QCoreApplication bridgeApp(argc, argv);
      return lazycoder::runMcpBridgeClient();
    }
  }
  // Whole-UI zoom: Qt fixes its global scale factor when the application
  // starts, so the saved UI scale (Settings > Appearance, Ctrl+= / Ctrl+-)
  // is exported here, before QApplication exists. It multiplies the screen's
  // own device pixel ratio. Automatic mode (0) fits the interface to the
  // cached screen size; the real screen is checked again after startup.
  // An explicit QT_SCALE_FACTOR from the environment wins.
  const bool relaunchedForScale = qEnvironmentVariableIsSet("LAZYCODER_UI_SCALE_APPLIED");
  const bool explicitScale = qEnvironmentVariableIsSet("QT_SCALE_FACTOR") && !relaunchedForScale;
  // paths::settingsFile() resolves from these names; the app sets the same
  // values again after construction.
  QCoreApplication::setApplicationName(QStringLiteral("LazyCoder"));
  QCoreApplication::setOrganizationName(QStringLiteral("LazyCoder"));
  const lazycoder::AppSettings early =
      lazycoder::AppSettings::load(lazycoder::paths::settingsFile());
  if (!qEnvironmentVariableIsSet("QT_SCALE_FACTOR")) {
    const int scale = early.uiScale > 0
        ? early.uiScale
        : lazycoder::metrics::automaticUiScale(early.screenLogicalWidth,
                                               early.screenLogicalHeight);
    if (scale != 100) {
      qputenv("QT_SCALE_FACTOR", QByteArray::number(scale / 100.0, 'g', 4));
    }
  }
  QApplication app(argc, argv);
  lazycoder::installBundledSkills();
  lazycoder::ensureSkillPythonRuntime();
  QApplication::setApplicationName(QStringLiteral("LazyCoder"));
  QApplication::setApplicationDisplayName(QStringLiteral("LazyCode"));
  QApplication::setApplicationVersion(QStringLiteral(LAZYCODER_VERSION));
  QApplication::setOrganizationName(QStringLiteral("LazyCoder"));
  // Keep the lowercase lazycoder desktop entry name as the stable app id.
  QApplication::setDesktopFileName(QStringLiteral("lazycoder"));
  QApplication::setWindowIcon(lazycoder::appIcon());
  QApplication::setFont(lazycoder::uiFont(13));
  lazycoder::CrashGuard::install(lazycoder::paths::userDataDir());
  // Automatic UI scale: the real screen is only known once QApplication
  // exists, while Qt fixes QT_SCALE_FACTOR at construction. If the cached
  // screen was stale (first run, monitor or resolution change), relaunch once
  // with the right factor; then remember the screen for the next start.
  if (!explicitScale) {
    if (const QScreen *screen = QGuiApplication::primaryScreen()) {
      const QRect logical = screen->availableGeometry();
      if (early.uiScale <= 0) {
        const int wanted = lazycoder::metrics::automaticUiScale(logical.width(), logical.height());
        const int applied = qEnvironmentVariableIsSet("QT_SCALE_FACTOR")
            ? qRound(qEnvironmentVariable("QT_SCALE_FACTOR").toDouble() * 100.0)
            : 100;
        if (wanted != applied && !relaunchedForScale
            && !qEnvironmentVariableIsSet("LAZYCODER_SCREENSHOT")) {
          qputenv("LAZYCODER_UI_SCALE_APPLIED", "1");
          qputenv("QT_SCALE_FACTOR", QByteArray::number(wanted / 100.0, 'g', 4));
#ifdef Q_OS_UNIX
          execv(QCoreApplication::applicationFilePath().toLocal8Bit().constData(), argv);
#endif
          QProcess::startDetached(QCoreApplication::applicationFilePath(),
                                 QCoreApplication::arguments().mid(1), QDir::currentPath());
          return 0;
        }
      }
      qunsetenv("LAZYCODER_UI_SCALE_APPLIED");
      if (early.screenLogicalWidth != logical.width()
          || early.screenLogicalHeight != logical.height()) {
        lazycoder::AppSettings updated = early;
        updated.screenLogicalWidth = logical.width();
        updated.screenLogicalHeight = logical.height();
        updated.save(lazycoder::paths::settingsFile());
      }
    }
  }
  // App-owned encrypted keychain: prompt for the master password when the
  // vault needs creating (first secret save) or unlocking (at startup).
  bool mandatoryVaultGate = false;
  lazycoder::SecretStore::setVaultPrompt(
      [&mandatoryVaultGate](bool create, const QString &title, QString *out) {
        return lazycoder::runVaultPrompt(create, mandatoryVaultGate, title, out);
      });
  // Mandatory keychain gate: the app stays locked until a master password
  // exists (first run) or the vault is unlocked. Skipped for screenshot/
  // test overrides so automation never blocks on a password dialog.
  if (!qEnvironmentVariableIsSet("LAZYCODER_SCREENSHOT")
      && qEnvironmentVariable("LAZYCODER_USER_DATA").isEmpty()) {
    mandatoryVaultGate = true;
    const QString secretsFile = lazycoder::paths::secretsFile();
    bool ok = false;
    if (lazycoder::SecretStore::vaultExists(secretsFile)) {
      (void)lazycoder::SecretStore::load(secretsFile); // prompts to unlock
      ok = lazycoder::SecretStore::vaultUnlocked(secretsFile);
    } else {
      ok = lazycoder::SecretStore::createVaultWithPrompt(secretsFile);
    }
    mandatoryVaultGate = false;
    if (!ok)
      return 0;
  }

  QCommandLineParser parser;
  parser.setApplicationDescription(QStringLiteral("LazyCode - agent workbench for human and AI software teams"));
  parser.addHelpOption();
  parser.addVersionOption();
  QCommandLineOption workspaceOption(
      QStringList{QStringLiteral("w"), QStringLiteral("workspace")},
      QStringLiteral("Project folder to open"), QStringLiteral("path"));
  parser.addOption(workspaceOption);
  parser.process(app);

  // The shipped client opens on its signed-out welcome window. The native
  // build does the same until a model endpoint has been connected once.
  const QString screenshot = qEnvironmentVariable("LAZYCODER_SCREENSHOT");
  lazycoder::AppSettings settings = lazycoder::AppSettings::load(lazycoder::paths::settingsFile());
  // The saved proxy applies to every request of this run.
  lazycoder::applyProxy(settings);
  const QString authShot = qEnvironmentVariable("LAZYCODER_AUTH_SCREENSHOT");
  if (!authShot.isEmpty()) {
    lazycoder::AuthWindow auth(&settings);
    // Render one of the three ported card states for the screenshot check.
    // LAZYCODER_AUTH_STATE=notice renders the sign-in notice dialog.
    const QString state = qEnvironmentVariable("LAZYCODER_AUTH_STATE");
    if (state == QStringLiteral("notice")) auth.showNotice(true);
    auth.show();
    QTimer::singleShot(400, &app, [&auth, authShot] {
      auth.grab().save(authShot);
      QApplication::quit();
    });
    return app.exec();
  }
  const bool hasWebsiteToken =
      !lazycoder::SecretStore::get(QStringLiteral("websiteToken"), lazycoder::paths::secretsFile()).isEmpty();
  if ((!settings.signedIn || !hasWebsiteToken) && screenshot.isEmpty()) {
    // Website-token sign-in is offered on first launch but is optional: the
    // shell and the embedded IDE work signed out, and the same sign-in flow
    // stays reachable from the account button/menu at any time.
    if (settings.loginSkipped && !hasWebsiteToken) {
      settings.signedIn = false;
    } else {
      lazycoder::AuthWindow auth(&settings);
      if (auth.exec() != QDialog::Accepted) return 0;
      if (auth.skipped()) {
        settings.signedIn = false;
        settings.loginSkipped = true;
      } else {
        settings.signedIn = true;
        settings.loginSkipped = false;
      }
      settings.onboarded = true;
      settings.save(lazycoder::paths::settingsFile());
    }
  }

  if (settings.signedIn && hasWebsiteToken) {
    // Backfill Google name/email/photo for accounts signed in before
    // identity capture existed (fills empty profile fields only).
    const QString before = settings.profileName + QLatin1Char('|') + settings.profileEmail
                           + QLatin1Char('|') + settings.profilePhotoUrl;
    lazycoder::applyWebsiteTokenIdentity(settings, false);
    const QString after = settings.profileName + QLatin1Char('|') + settings.profileEmail
                          + QLatin1Char('|') + settings.profilePhotoUrl;
    if (before != after) settings.save(lazycoder::paths::settingsFile());
  }

  lazycoder::snow::setEnabled(settings.snowTheme);
  const bool recoveredPreviousSession =
      lazycoder::CrashGuard::beginSession(lazycoder::paths::userDataDir());
  int exitCode = 0;
  try {
  lazycoder::MainWindow window(parser.value(workspaceOption));
  window.show();
  if (recoveredPreviousSession) {
    QTimer::singleShot(1200, &window, [&window] {
      window.notifyUser(
          QStringLiteral("Recovered previous session"),
          QStringLiteral("LazyCode reopened after an unexpected exit. Interrupted turns and unsaved work were restored where available."),
          QStringLiteral("success"));
    });
  }
  // Debug aid: LAZYCODER_SCREENSHOT=<file> renders the window once and exits.
  // LAZYCODER_SCREENSHOT_TAB=general|models|permissions|secrets|about opens
  // the settings overlay first so its layout can be captured too.
  const QString screenshotSession = qEnvironmentVariable("LAZYCODER_SCREENSHOT_SESSION");
  if (!screenshotSession.isEmpty()) {
    QTimer::singleShot(300, &window, [&window, screenshotSession] {
      window.openTask(screenshotSession);
    });
  }
  const QString settingsTab = qEnvironmentVariable("LAZYCODER_SCREENSHOT_TAB");
  if (!settingsTab.isEmpty()) {
    QTimer::singleShot(300, &window, [&window, settingsTab] {
      window.openSettingsTab(settingsTab);
    });
  }
  if (qEnvironmentVariableIsSet("LAZYCODER_OPEN_PICKER")) {
    QTimer::singleShot(800, &window, [&window] {
      if (auto *composer = window.findChild<lazycoder::Composer *>()) composer->showModelPopover();
    });
  }
  if (const QString previewUrl = qEnvironmentVariable("LAZYCODER_OPEN_PREVIEW_URL"); !previewUrl.isEmpty()) {
    QTimer::singleShot(900, &window, [&window, previewUrl] {
      if (auto *preview = window.findChild<lazycoder::PreviewPanel *>()) {
        preview->show();
        preview->openUrl(previewUrl);
      }
    });
  }
  if (qEnvironmentVariableIsSet("LAZYCODER_OPEN_DOCKER")) {
    QTimer::singleShot(800, &window, [&window] {
      if (auto *docker = window.findChild<lazycoder::DockerPanel *>()) {
        docker->setWorkspace(QDir::currentPath());
        docker->show();
        docker->raise();
      }
    });
  }
  if (qEnvironmentVariableIsSet("LAZYCODER_OPEN_TASK_MENU")) {
    QTimer::singleShot(1200, &window, [&window] { window.debugShowTaskMenu(); });
  }
  if (qEnvironmentVariableIsSet("LAZYCODER_SCREENSHOT_IDE")) {
    const QString ideFolder = qEnvironmentVariable("LAZYCODER_IDE_FOLDER");
    const QString ideFile = qEnvironmentVariable("LAZYCODER_IDE_FILE");
    const QString idePanel = qEnvironmentVariable("LAZYCODER_IDE_PANEL");
    const QString ideAction = qEnvironmentVariable("LAZYCODER_IDE_ACTION");
    QTimer::singleShot(300, &window, [&window, ideFolder, ideFile, idePanel, ideAction] {
      window.openIde();
      if (auto *ide = window.findChild<IdePage *>()) {
        if (!ideFolder.isEmpty()) ide->openFolderPath(ideFolder);
        if (!ideFile.isEmpty()) ide->openFilePath(ideFile);
        if (idePanel == QStringLiteral("search")) ide->showSearchPanel();
        else if (idePanel == QStringLiteral("scm")) ide->showSourceControl();
        else if (idePanel == QStringLiteral("extensions")) ide->showExtensionsPanel();
        else if (idePanel == QStringLiteral("problems")) ide->showProblems();
        else if (idePanel == QStringLiteral("output")) ide->showOutput();
        else if (idePanel == QStringLiteral("terminal")) ide->showTerminal();
        else if (idePanel == QStringLiteral("settings")) ide->showSettings();
        else if (idePanel.startsWith(QStringLiteral("settings:")))
            ide->showSettingsCategory(idePanel.mid(9));
        if (ideAction == QStringLiteral("accountMenu")) {
          QTimer::singleShot(500, ide, [ide] { ide->showAccountMenu(); });
        } else if (ideAction == QStringLiteral("appearance")) {
          ide->showSettingsCategory(QStringLiteral("accounts"));
        } else if (ideAction == QStringLiteral("closeFolder")) {
          ide->closeFolder();
        } else if (ideAction == QStringLiteral("homeNoProject")) {
          ide->closeFolder();
          QTimer::singleShot(300, ide, [ide] {
            QMetaObject::invokeMethod(ide, "backRequested");
          });
        }
        if (CodeEditor *editor = ide->activeEditor()) {
          if (ideAction == QStringLiteral("find") || ideAction == QStringLiteral("replace")) {
            editor->showFindWidget(ideAction == QStringLiteral("replace"));
            if (FindReplaceBar *bar = editor->findReplaceBar())
              bar->setSearchText(QStringLiteral("value"));
          } else if (ideAction == QStringLiteral("foldAll")) {
            editor->foldAll();
          }
        }
      }
    });
  }
  if (const QString shotTheme = qEnvironmentVariable("LAZYCODER_SCREENSHOT_THEME"); !shotTheme.isEmpty()) {
    QTimer::singleShot(200, &window, [shotTheme] {
      lazycoder::ThemeManager::instance().setTheme(
          shotTheme == QStringLiteral("light") ? QStringLiteral("charcoal-light")
                                               : QStringLiteral("charcoal-dark"));
    });
  }
  if (qEnvironmentVariableIsSet("LAZYCODER_SCREENSHOT_USAGE")) {
    QTimer::singleShot(400, &window, [&window] { window.openUsage(); });
  }
  if (!screenshot.isEmpty()) {
    const int delay = qEnvironmentVariableIsSet("LAZYCODER_SCREENSHOT_DELAY_MS")
                          ? qEnvironmentVariableIntValue("LAZYCODER_SCREENSHOT_DELAY_MS")
                          : 1600;
    QTimer::singleShot(delay, &app, [&window, screenshot] {
      window.grab().save(screenshot);
      QApplication::quit();
    });
  }
  exitCode = app.exec();
  } catch (const std::exception &error) {
    lazycoder::CrashGuard::recordException(QString::fromUtf8(error.what()));
    return 1;
  } catch (...) {
    lazycoder::CrashGuard::recordCrash(QStringLiteral("unknown unhandled exception"));
    return 1;
  }
  lazycoder::CrashGuard::endSession();
  return exitCode;
}

