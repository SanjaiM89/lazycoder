// LazyCode CLI entry point: the terminal client for the same agent loop,
// engines (local/LazyCode endpoint, Claude, OpenCode, Antigravity, generic
// CLI, ACP-hosted), tools, vault, settings and sessions as the desktop app.
// Shares the ~/.config/LazyCoder profile with the GUI build.
#include "agent/mcpbridge.h"
#include "cliapp.h"
#include "clioptions.h"
#include "core/paths.h"
#include "plainfrontend.h"
#include "terminal.h"
#include "tui.h"

#include <QCoreApplication>
#include <QProcess>

#include <cstdlib>

#include <csignal>
#include <cstdio>

#ifdef Q_OS_UNIX
#include <signal.h>
#endif

namespace {

using lazycoder::cliPromptHiddenLine;
using lazycoder::cliStdinIsTty;
using lazycoder::cliStdoutIsTty;
using lazycoder::cliWriteStdout;
using lazycoder::CliApp;
using lazycoder::CliOptions;
using lazycoder::parseCliOptions;
using lazycoder::SecretStore;

// Terminal vault prompt (create asks twice, minimum 8 chars like the GUI).
// Re-asks on a short or mismatched password instead of aborting startup so a
// typo on first run does not look like the CLI "exited after the prompt".
bool vaultPrompt(bool create, const QString &title, QString *out)
{
  const QString banner = QStringLiteral("\n%1\n").arg(title);
  if (create) {
    for (int attempt = 0; attempt < 3; ++attempt) {
      const auto first = cliPromptHiddenLine(
          banner + QStringLiteral("Create a master password for the LazyCode keychain (min 8 characters): "));
      if (!first) return false; // EOF / Ctrl+C
      if (first->size() < 8) {
        cliWriteStdout(QStringLiteral("Master password must be at least 8 characters.\n"));
        continue;
      }
      const auto second =
          cliPromptHiddenLine(QStringLiteral("Confirm master password: "));
      if (!second) return false;
      if (*second != *first) {
        cliWriteStdout(QStringLiteral("Passwords do not match. Try again.\n"));
        continue;
      }
      *out = *first;
      return true;
    }
    return false;
  }
  const auto password = cliPromptHiddenLine(banner + QStringLiteral("Master password: "));
  if (!password || password->isEmpty()) return false;
  *out = *password;
  return true;
}

// Mirror of the GUI mandatory keychain gate (main.cpp): create or unlock
// before anything else. Skipped when LAZYCODER_USER_DATA is set (tests).
bool vaultGate()
{
  if (!qEnvironmentVariable("LAZYCODER_USER_DATA").isEmpty()) return true;
  const QString secretsFile = lazycoder::paths::secretsFile();
  if (SecretStore::vaultExists(secretsFile)) {
    (void)SecretStore::load(secretsFile); // prompts to unlock (or remembered unlock)
    return SecretStore::vaultUnlocked(secretsFile);
  }
  return SecretStore::createVaultWithPrompt(secretsFile);
}

void printOut(const QString &text)
{
  lazycoder::cliWriteStdout(text);
}

} // namespace

int main(int argc, char *argv[])
{
#ifdef Q_OS_UNIX
  std::signal(SIGPIPE, SIG_IGN); // QProcess children must not kill the app on EPIPE
#endif
  for (int i = 1; i < argc; ++i) {
    if (QString::fromUtf8(argv[i]) == QStringLiteral("--mcp-bridge")) {
      QCoreApplication bridgeApp(argc, argv);
      // Same profile as the GUI (which kept "LazyCoder" for upgrade
      // compatibility): a different name splits the config dir and the CLI
      // would never find the existing keychain.
      QCoreApplication::setApplicationName(QStringLiteral("LazyCoder"));
      QCoreApplication::setOrganizationName(QStringLiteral("LazyCoder"));
      QCoreApplication::setApplicationVersion(QStringLiteral(LAZYCODER_VERSION));
      return lazycoder::runMcpBridgeClient();
    }
  }

  QCoreApplication app(argc, argv);
  // Matches the GUI's org/app id so both share ~/.config/LazyCoder (settings,
  // keychain, sessions). The user-facing brand is LazyCode; the path is not.
  QCoreApplication::setApplicationName(QStringLiteral("LazyCoder"));
  QCoreApplication::setOrganizationName(QStringLiteral("LazyCoder"));
  QCoreApplication::setApplicationVersion(QStringLiteral(LAZYCODER_VERSION));

  CliOptions options = parseCliOptions(app.arguments().mid(1));
  if (options.showHelp) {
    printOut(lazycoder::cliHelpText());
    return 0;
  }
  if (options.showVersion) {
    printOut(lazycoder::cliVersionText() + QLatin1Char('\n'));
    return 0;
  }
  if (!options.valid()) {
    printOut(QStringLiteral("lazycode: %1\n\n%2").arg(options.error, lazycoder::cliHelpText()));
    return 2;
  }

  // Only register the interactive prompt when the gate will run. With
  // LAZYCODER_USER_DATA set (tests/CI profile override) the gate is skipped
  // and secrets fall back to the legacy per-secret files — registering the
  // callback would make the first non-empty secret save (e.g. --api-key)
  // stop to offer vault creation mid-startup.
  if (qEnvironmentVariable("LAZYCODER_USER_DATA").isEmpty()) {
    SecretStore::setVaultPrompt([](bool create, const QString &title, QString *out) {
      return vaultPrompt(create, title, out);
    });
  }
  if (!vaultGate()) {
    printOut(QStringLiteral("lazycode: could not unlock or create the LazyCode keychain "
                            "(profile: %1).\n")
                 .arg(lazycoder::paths::userDataDir()));
    return 1;
  }

  CliApp cliApp(options);
  QString error;
  if (!cliApp.init(&error)) {
    printOut(QStringLiteral("lazycode: %1\n").arg(error));
    return 1;
  }

  if (options.doctor) {
    printOut(cliApp.doctorText() + QLatin1Char('\n'));
    return 0;
  }

  const bool interactiveTty = cliStdinIsTty() && cliStdoutIsTty()
      && qEnvironmentVariable("TERM") != QStringLiteral("dumb");
  const bool useTui = !options.printMode && !options.plain && interactiveTty;

  QObject *frontEnd = nullptr;
  lazycoder::PlainFrontEnd *plain = nullptr;
  lazycoder::CliTui *tui = nullptr;
  if (useTui) {
    tui = new lazycoder::CliTui(&cliApp, options, &app);
    frontEnd = tui;
  } else {
    plain = new lazycoder::PlainFrontEnd(&cliApp, options, &app);
    frontEnd = plain;
  }
  Q_UNUSED(frontEnd);

  if (useTui) tui->start();
  else plain->start();

  // Never force a sign-in at startup: the CLI stays usable with any engine or
  // custom endpoint. Choosing a LazyCode model without a session token hints
  // at /login (see selectProviderModel), and a submit that needs the hosted
  // route fails with a message pointing there.

  const int code = app.exec();
  // Fast shutdown: after the loop exits, Qt's network/process internals can
  // spend several seconds joining watcher threads (5s poll timeouts) while
  // the terminal is already restored and interactive. Flush what matters
  // explicitly, stop leftover children, then leave immediately.
  cliApp.flushForExit();
  for (QProcess *process : app.findChildren<QProcess *>()) {
    if (process->state() != QProcess::NotRunning) {
      process->kill();
      process->waitForFinished(200);
    }
  }
  std::_Exit(qMax(code, 0));
}
