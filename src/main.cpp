#include "core/paths.h"
#include "core/settings.h"
#include "core/theme.h"
#include "ui/authwindow.h"
#include "ui/icons.h"
#include "agent/mcpbridge.h"
#include "ui/mainwindow.h"
#include <cstdio>
#include "ui/composer.h"
#include "ui/dockerpanel.h"
#include "ui/previewpanel.h"

#include <QDir>

#include <QAbstractButton>

#include <QApplication>
#include <QCoreApplication>

#include <signal.h>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QTimer>

int main(int argc, char *argv[])
{
  signal(SIGPIPE, SIG_IGN); // QProcess children must not kill the app on EPIPE
  for (int i = 1; i < argc; ++i) {
    if (QString::fromUtf8(argv[i]) == QStringLiteral("--mcp-bridge")) {
      QCoreApplication bridgeApp(argc, argv);
      return lazycoder::runMcpBridgeClient();
    }
  }
    QApplication app(argc, argv);
  QApplication::setApplicationName(QStringLiteral("LazyCoder"));
  QApplication::setApplicationDisplayName(QStringLiteral("LazyCoder"));
  QApplication::setApplicationVersion(QStringLiteral(LAZYCODER_VERSION));
  QApplication::setOrganizationName(QStringLiteral("LazyCoder"));
  // Keep the lowercase lazycoder desktop entry name as the stable app id.
  QApplication::setDesktopFileName(QStringLiteral("lazycoder"));
  QApplication::setWindowIcon(lazycoder::appIcon());
  QApplication::setFont(lazycoder::uiFont(13));

  QCommandLineParser parser;
  parser.setApplicationDescription(QStringLiteral("LazyCoder - agent workbench for human and AI software teams"));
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
    // Every user signs in with the LazyChat website account before the
    // shell opens. There is no offline/local-user bypass; a legacy
    // signedIn flag without a website token does not count.
    lazycoder::AuthWindow auth(&settings);
    if (auth.exec() != QDialog::Accepted) return 0;
    settings.signedIn = true;
    settings.onboarded = true;
    settings.save(lazycoder::paths::settingsFile());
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

  lazycoder::MainWindow window(parser.value(workspaceOption));
  window.show();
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
  if (qEnvironmentVariableIsSet("LAZYCODER_SCREENSHOT_USAGE")) {
    QTimer::singleShot(400, &window, [&window] { window.openUsage(); });
  }
  if (!screenshot.isEmpty()) {
    QTimer::singleShot(1600, &app, [&window, screenshot] {
      window.grab().save(screenshot);
      QApplication::quit();
    });
  }
  return app.exec();
}
