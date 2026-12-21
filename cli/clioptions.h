// Command-line parsing for the LazyCode terminal client. Pure logic (no
// application state) so it can be unit-tested without a display or network.
#pragma once

#include <QString>
#include <QStringList>

namespace lazycoder {

struct CliOptions {
  QString workspace; // -w/--workspace; empty = last project or cwd
  QString model; // --model: id within the selected engine/endpoint
  QString engine; // --engine: local|claude|opencode|antigravity|cli
  QString effort; // --effort: auto|minimal|low|medium|high|xhigh|max
  QString resumeId; // --resume [id-or-title-prefix|last]; empty + hasResume = picker
  bool hasResume = false;
  bool continueLast = false; // -c/--continue
  QString prompt; // -p/--print text, or positional initial prompt
  bool printMode = false; // -p/--print: one turn, plain stdout, exit code
  bool plain = false; // --plain: line-oriented front-end instead of the TUI
  bool doctor = false; // --doctor: print diagnostics and exit
  bool showHelp = false;
  bool showVersion = false;
  QString apiKey; // --api-key (stored in the secret store for custom endpoints)
  QString baseUrl; // --base-url (persisted endpoint override)
  QString agentsFile; // --agents <file.json>: session-only agent definitions
  QString error; // non-empty = parse failure, message for the user

  bool valid() const { return error.isEmpty(); }
};

CliOptions parseCliOptions(const QStringList &args);
QString cliHelpText();
QString cliVersionText();

} // namespace lazycoder
