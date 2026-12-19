#include "plainfrontend.h"

#include "agent/agentloop.h"
#include "cliapp.h"
#include "pickeritems.h"
#include "terminal.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QSocketNotifier>
#include <QUrl>

#ifdef Q_OS_UNIX
#include <csignal>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace lazycoder {
namespace {

#ifdef Q_OS_UNIX
volatile sig_atomic_t signalPipeWriteFd = -1;
void onSignal(int)
{
  if (signalPipeWriteFd >= 0) {
    const char byte = 1;
    (void)::write(int(signalPipeWriteFd), &byte, 1);
  }
}

int makeSignalPipe(int *readFd)
{
  int fds[2];
  if (::pipe(fds) != 0) return -1;
  ::fcntl(fds[0], F_SETFL, O_NONBLOCK);
  ::fcntl(fds[1], F_SETFL, O_NONBLOCK);
  ::fcntl(fds[0], F_SETFD, FD_CLOEXEC);
  ::fcntl(fds[1], F_SETFD, FD_CLOEXEC);
  *readFd = fds[0];
  signalPipeWriteFd = fds[1];
  return fds[1];
}
#endif

bool colorEnabled()
{
  return cliStdoutIsTty() && !qEnvironmentVariableIsSet("NO_COLOR");
}

QString violet(const QString &text)
{
  return colorEnabled() ? QStringLiteral("\x1b[38;2;139;92;246m%1\x1b[0m").arg(text) : text;
}

QString toolLabel(const ToolCall &call)
{
  const QJsonObject &input = call.input;
  const QString path = input.value(QStringLiteral("path")).toString();
  const QString command = input.value(QStringLiteral("command")).toString();
  const QString pattern = input.value(QStringLiteral("pattern")).toString();
  const QString query = input.value(QStringLiteral("query")).toString();
  QString what = !path.isEmpty() ? path
      : !command.isEmpty() ? command.left(60)
      : !pattern.isEmpty() ? pattern
      : !query.isEmpty() ? query
                         : QString();
  const QString verb = call.name == QStringLiteral("read_file") ? QStringLiteral("Read")
      : call.name == QStringLiteral("write_file") ? QStringLiteral("Write")
      : call.name == QStringLiteral("edit_file") ? QStringLiteral("Edit")
      : call.name == QStringLiteral("run_command") ? QStringLiteral("Run")
      : call.name == QStringLiteral("search_files") ? QStringLiteral("Search")
      : call.name == QStringLiteral("glob_files") ? QStringLiteral("Glob")
      : call.name == QStringLiteral("list_files") ? QStringLiteral("List")
                                                  : call.name;
  return what.isEmpty() ? verb : verb + QLatin1Char(' ') + what;
}

} // namespace

PlainFrontEnd::PlainFrontEnd(CliApp *app, const CliOptions &options, QObject *parent)
    : QObject(parent), app_(app), opts_(options)
{
}

PlainFrontEnd::~PlainFrontEnd()
{
#ifdef Q_OS_UNIX
  if (signalReadFd_ >= 0) {
    std::signal(SIGINT, prevSigInt_ ? prevSigInt_ : SIG_DFL);
    std::signal(SIGTERM, prevSigTerm_ ? prevSigTerm_ : SIG_DFL);
    if (signalPipeWriteFd >= 0) {
      ::close(int(signalPipeWriteFd));
      signalPipeWriteFd = -1;
    }
    ::close(signalReadFd_);
    signalReadFd_ = -1;
  }
#endif
}

void PlainFrontEnd::printOut(const QString &text)
{
  cliWriteStdout(text);
}

void PlainFrontEnd::printErr(const QString &text)
{
  // stderr via fd 2 (cliWriteStdout is fd 1 only).
#ifdef Q_OS_UNIX
  const QByteArray bytes = text.toUtf8();
  const char *data = bytes.constData();
  qint64 left = bytes.size();
  while (left > 0) {
    const ssize_t written = ::write(STDERR_FILENO, data, size_t(left));
    if (written <= 0) break;
    data += written;
    left -= written;
  }
#else
  Q_UNUSED(text);
#endif
}

void PlainFrontEnd::banner()
{
  printOut(QStringLiteral("◆ LazyCoder CLI %1 — %2\n")
               .arg(QStringLiteral(LAZYCODER_VERSION), app_->workspaceRoot()));
  printOut(QStringLiteral("  %1 · %2 · effort %3 · mode %4\n")
               .arg(app_->engineDisplay(), app_->effectiveModelDisplay(),
                    app_->settings().reasoningEffort, app_->mode()));
  if (!app_->hasWebsiteToken()) {
    printOut(QStringLiteral("  Not signed in — run /login for LazyCoder models (or use --engine/--model).\n"));
  }
  printOut(QStringLiteral("  Type /help for commands. Ctrl+C stops the turn.\n"));
}

void PlainFrontEnd::promptIdle()
{
  if (opts_.printMode || !cliStdinIsTty()) return;
  if (await_ != Await::None || app_->hasPendingApproval() || app_->hasPendingQuestion()
      || app_->hasPendingPlan()) {
    return;
  }
  printOut(violet(QStringLiteral("> ")));
}

void PlainFrontEnd::finish(int code)
{
  if (finished_) return;
  finished_ = true;
  exitCode_ = code;
  QCoreApplication::exit(code);
}

void PlainFrontEnd::start()
{
  if (started_) return;
  started_ = true;

#ifdef Q_OS_UNIX
  int signalReadFd = -1;
  if (makeSignalPipe(&signalReadFd) >= 0) {
    signalReadFd_ = signalReadFd;
    prevSigInt_ = std::signal(SIGINT, onSignal);
    prevSigTerm_ = std::signal(SIGTERM, onSignal);
    signalNotifier_ = new QSocketNotifier(signalReadFd, QSocketNotifier::Read, this);
    connect(signalNotifier_, &QSocketNotifier::activated, this, [this, signalReadFd] {
      char buffer[64];
      (void)::read(signalReadFd, buffer, sizeof(buffer));
      if (app_->isRunning()) {
        app_->cancelActive();
      } else {
        finish(130);
      }
    });
  }
#endif

  connect(app_, &CliApp::toast, this, [this](const QString &message, bool error) {
    if (opts_.printMode) {
      printErr(message + QLatin1Char('\n'));
    } else {
      printOut(QStringLiteral("%1 %2\n").arg(error ? QStringLiteral("✗") : violet(QStringLiteral("•")), message));
    }
  });
  connect(app_, &CliApp::streamedText, this, [this](const QString &, const QString &delta) {
    printOut(delta);
  });
  connect(app_, &CliApp::streamedReasoning, this, [this](const QString &requestId, const QString &delta) {
    printErr(reasoningOpen_.contains(requestId) ? delta
                                                 : QStringLiteral("\n[thinking] ") + delta);
    reasoningOpen_.insert(requestId);
  });
  connect(app_, &CliApp::streamedToolStarted, this, [this](const QString &requestId, const ToolCall &call) {
    reasoningOpen_.remove(requestId);
    printErr(QStringLiteral("\n• %1\n").arg(toolLabel(call)));
  });
  connect(app_, &CliApp::streamedToolFinished, this, [this](const QString &requestId, const ToolCall &call) {
    reasoningOpen_.remove(requestId);
    printErr(QStringLiteral("%1 %2\n").arg(call.status == QStringLiteral("failed")
                                                ? QStringLiteral("✗")
                                                : QStringLiteral("✓"),
                                        toolLabel(call)));
  });
  connect(app_, &CliApp::turnDone, this, [this](const QString &, const QString &requestId) {
    reasoningOpen_.remove(requestId);
    printOut(QStringLiteral("\n"));
    if (opts_.printMode) {
      finish(0);
      return;
    }
    if (stdinEof_ && !app_->isRunning() && app_->queuedCount() == 0) finish(0);
    else promptIdle();
  });
  connect(app_, &CliApp::turnError, this,
          [this](const QString &, const QString &requestId, const QString &message, bool aborted) {
            reasoningOpen_.remove(requestId);
            if (opts_.printMode) {
              printErr(message + QLatin1Char('\n'));
              finish(aborted ? 130 : 1);
              return;
            }
            if (!aborted) printErr(QStringLiteral("✗ %1\n").arg(message));
            if (stdinEof_ && app_->queuedCount() == 0) finish(aborted ? 130 : 1);
            else promptIdle();
          });
  connect(app_, &CliApp::signInUrlReady, this, [this](const QUrl &url) {
    printOut(QStringLiteral("\nOpen this URL to sign in to LazyCoder:\n  %1\n").arg(url.toString()));
    (void)cliTryOpenBrowser(url);
  });
  connect(app_, &CliApp::usageReady, this, [this](const QString &text) {
    printOut(text + QLatin1Char('\n'));
    promptIdle();
  });
  connect(app_, &CliApp::pendingChanged, this, [this] { askPendingIfNeeded(); });

  if (!opts_.printMode) {
#ifndef Q_OS_WIN
    // No fd notification for console stdin on Windows (see tui.cpp).
    stdinNotifier_ = new QSocketNotifier(STDIN_FILENO, QSocketNotifier::Read, this);
    connect(stdinNotifier_, &QSocketNotifier::activated, this, [this] {
      bool eof = false;
      const QByteArray chunk = cliReadStdin(65536, &eof);
      if (chunk.isEmpty()) {
        if (eof) {
          stdinEof_ = true;
          stdinNotifier_->setEnabled(false);
          if (!app_->isRunning() && app_->queuedCount() == 0) finish(0);
        }
        return;
      }
      inputBuffer_.append(chunk);
      while (true) {
        const int newline = inputBuffer_.indexOf('\n');
        if (newline < 0) break;
        QString line = QString::fromUtf8(inputBuffer_.left(newline));
        inputBuffer_.remove(0, newline + 1);
        if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
        handleLine(line);
        if (finished_) return;
      }
    });
#endif
  }

  app_->startDeferred();
  if (!opts_.printMode) banner();
  if (!opts_.prompt.isEmpty()) {
    submitText(opts_.prompt);
  } else if (!opts_.printMode) {
    // Explicit resume flags (see the TUI): -c reopens the last task,
    // --resume [id] opens a session or the picker.
    if (opts_.continueLast || opts_.hasResume) {
      handleSlashOutcome(opts_.continueLast ? QStringLiteral("/continue")
                                            : QStringLiteral("/resume ") + opts_.resumeId);
      if (await_ == Await::None) promptIdle();
    } else {
      promptIdle();
    }
  }
}

void PlainFrontEnd::submitText(const QString &text)
{
  const MentionExpansion expansion = app_->expandMentions(text);
  (void)app_->submit(expansion.content, expansion.attachments);
}

void PlainFrontEnd::askPendingIfNeeded()
{
  if (opts_.printMode) {
    // In print mode there is no human to ask: deny approvals, dismiss
    // questions, reject plans so the turn completes deterministically.
    if (app_->hasPendingApproval()) app_->answerApproval(AgentLoop::ApprovalDecision::Deny);
    if (app_->hasPendingQuestion()) app_->answerQuestion({}, true);
    if (app_->hasPendingPlan()) app_->answerPlan(false, QStringLiteral("Rejected in print mode."));
    return;
  }
  if (app_->hasPendingQuestion() && await_ == Await::None) {
    const PendingQuestionUi pending = app_->pendingQuestion();
    questionIndex_ = 0;
    questionAnswers_ = QJsonObject();
    questionIds_.clear();
    printOut(QStringLiteral("\nThe agent needs input:\n"));
    await_ = Await::Question;
    // Print question 0 now; subsequent questions print as answers arrive.
    const QJsonArray questions = pending.questions;
    if (!questions.isEmpty()) {
      const QJsonObject first = questions.at(0).toObject();
      questionIds_.append(first.value(QStringLiteral("id")).toString());
      printOut(QStringLiteral("%1) %2\n").arg(questionIndex_ + 1)
                   .arg(first.value(QStringLiteral("question")).toString()));
      const QJsonArray options = first.value(QStringLiteral("options")).toArray();
      for (int i = 0; i < options.size(); ++i) {
        const QJsonObject option = options.at(i).toObject();
        printOut(QStringLiteral("   %1. %2%3\n")
                     .arg(i + 1)
                     .arg(option.value(QStringLiteral("label")).toString(),
                          option.value(QStringLiteral("description")).toString().isEmpty()
                              ? QString()
                              : QStringLiteral(" — ") + option.value(QStringLiteral("description")).toString()));
      }
      printOut(QStringLiteral("Answer by number(s), text, \"q\" to dismiss: "));
    }
    return;
  }
  if (app_->hasPendingPlan() && await_ == Await::None) {
    printOut(QStringLiteral("\nPlan proposal:\n%1\n[y] approve · [n] reject with feedback: ")
                 .arg(app_->pendingPlan().planMarkdown));
    await_ = Await::PlanFeedback; // reused: next line is the verdict/feedback
    return;
  }
  if (app_->hasPendingApproval() && await_ == Await::None) {
    printOut(QStringLiteral("\nPermission needed: %1\n[y] allow once · [a] allow for session · [n] deny: ")
                 .arg(app_->pendingApproval().description));
    return;
  }
}

void PlainFrontEnd::handleLine(const QString &line)
{
  const QString trimmed = line.trimmed();
  if (await_ == Await::LoginPaste) {
    await_ = Await::None;
    if (!trimmed.isEmpty()) (void)app_->completeSignInWithToken(trimmed);
    promptIdle();
    return;
  }
  if (await_ == Await::PlanFeedback && app_->hasPendingPlan()) {
    await_ = Await::None;
    if (questionIndex_ == 1) {
      questionIndex_ = 0;
      app_->answerPlan(false, trimmed);
      promptIdle();
      return;
    }
    const QString lower = trimmed.toLower();
    if (lower == QStringLiteral("y") || lower == QStringLiteral("yes")) {
      app_->answerPlan(true, QString());
    } else if (lower == QStringLiteral("n") || lower.startsWith(QStringLiteral("no"))) {
      printOut(QStringLiteral("Feedback (Enter for none): "));
      await_ = Await::PlanFeedback;
      questionIndex_ = 1;
      return;
    } else {
      app_->answerPlan(false, trimmed);
    }
    promptIdle();
    return;
  }
  if (await_ == Await::Question && app_->hasPendingQuestion()) {
    const PendingQuestionUi pending = app_->pendingQuestion();
    const QJsonArray questions = pending.questions;
    if (questions.isEmpty() || trimmed.isEmpty() || trimmed == QStringLiteral("q")
        || trimmed == QStringLiteral("cancel")) {
      await_ = Await::None;
      questionAnswers_ = QJsonObject();
      app_->answerQuestion({}, true);
      promptIdle();
      return;
    }
    const QJsonObject current = questions.at(qMin(questionIndex_, int(questions.size()) - 1)).toObject();
    const QString id = current.value(QStringLiteral("id")).toString();
    const QJsonArray options = current.value(QStringLiteral("options")).toArray();
    QString answer;
    bool numeric = true;
    QStringList labels;
    for (const QString &part : trimmed.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
      const QString token = part.trimmed();
      bool ok = false;
      const int number = token.toInt(&ok);
      if (!ok || number < 1 || number > options.size()) {
        numeric = false;
        break;
      }
      labels.append(options.at(number - 1).toObject().value(QStringLiteral("label")).toString());
    }
    answer = numeric ? labels.join(QStringLiteral(", ")) : trimmed;
    questionAnswers_[id] = answer;
    ++questionIndex_;
    if (questionIndex_ >= questions.size()) {
      await_ = Await::None;
      app_->answerQuestion(questionAnswers_, false);
      questionAnswers_ = QJsonObject();
      promptIdle();
      return;
    }
    const QJsonObject next = questions.at(questionIndex_).toObject();
    printOut(QStringLiteral("%1) %2\n").arg(questionIndex_ + 1)
                 .arg(next.value(QStringLiteral("question")).toString()));
    const QJsonArray nextOptions = next.value(QStringLiteral("options")).toArray();
    for (int i = 0; i < nextOptions.size(); ++i) {
      const QJsonObject option = nextOptions.at(i).toObject();
      printOut(QStringLiteral("   %1. %2\n").arg(i + 1).arg(option.value(QStringLiteral("label")).toString()));
    }
    printOut(QStringLiteral("Answer by number(s), text, \"q\" to dismiss: "));
    return;
  }
  if (await_ == Await::PlanFeedback && !app_->hasPendingPlan()) {
    await_ = Await::None;
    return;
  }
  if (await_ == Await::None && app_->hasPendingPlan()) {
    // Verdict line when the prompt was printed but await was consumed above.
    const QString lower = trimmed.toLower();
    if (lower == QStringLiteral("y") || lower == QStringLiteral("yes")) {
      app_->answerPlan(true, QString());
    } else if (lower == QStringLiteral("n") || lower.startsWith(QStringLiteral("no"))) {
      printOut(QStringLiteral("Feedback (Enter for none): "));
      await_ = Await::PlanFeedback;
      questionIndex_ = 1;
    } else {
      app_->answerPlan(false, trimmed);
    }
    promptIdle();
    return;
  }
  if (await_ == Await::None && app_->hasPendingApproval()) {
    const QString lower = trimmed.toLower();
    if (lower.startsWith(QStringLiteral("y"))) {
      app_->answerApproval(AgentLoop::ApprovalDecision::AllowOnce);
    } else if (lower.startsWith(QStringLiteral("a"))) {
      app_->answerApproval(AgentLoop::ApprovalDecision::AllowSession);
    } else if (lower.startsWith(QStringLiteral("n"))) {
      app_->answerApproval(AgentLoop::ApprovalDecision::Deny);
    } else {
      printOut(QStringLiteral("[y] allow once · [a] allow for session · [n] deny: "));
      return;
    }
    promptIdle();
    return;
  }
  if (await_ == Await::Picker) {
    pickFromLine(trimmed);
    return;
  }
  if (trimmed.isEmpty()) {
    promptIdle();
    return;
  }
  if (trimmed.startsWith(QLatin1Char('/'))) {
    handleSlashOutcome(trimmed);
    return;
  }
  submitText(trimmed);
}

void PlainFrontEnd::handleSlashOutcome(const QString &line)
{
  const QString command = line.section(QLatin1Char(' '), 0, 0);
  // /skill:<name> keeps the whole first token as the command.
  QString argument = line.section(QLatin1Char(' '), 1).trimmed();
  const SlashOutcome outcome = app_->dispatchSlash(command, argument);
  if (!outcome.handled) return;
  if (outcome.exitRequested) {
    finish(0);
    return;
  }
  if (outcome.picker != SlashOutcome::Picker::None) {
    pickerKind_ = int(outcome.picker);
    printPicker(pickerKind_);
    return;
  }
  if (outcome.showHelp) {
    printOut(CliApp::slashHelpText() + QLatin1Char('\n'));
    promptIdle();
    return;
  }
  if (!outcome.payloadText.isEmpty()) {
    if (outcome.payloadText.startsWith(QChar(0x01))) {
      await_ = Await::LoginPaste;
      printOut(QStringLiteral("Paste your LazyCoder token (echoed in plain mode; use the TUI to hide it): "));
      return;
    }
    printOut(outcome.payloadText + QLatin1Char('\n'));
    promptIdle();
    return;
  }
  if (!outcome.submitContent.isEmpty()) {
    if (!outcome.submitMode.isEmpty() && app_->activeSession()) app_->setMode(outcome.submitMode);
    (void)app_->submit(outcome.submitContent, outcome.submitAttachments);
  }
}

void PlainFrontEnd::printPicker(int kind)
{
  switch (SlashOutcome::Picker(kind)) {
  case SlashOutcome::Picker::Model: pickerGroups_ = cliModelGroups(*app_); break;
  case SlashOutcome::Picker::Effort: pickerGroups_ = cliEffortGroups(*app_); break;
  case SlashOutcome::Picker::Session: pickerGroups_ = cliSessionGroups(*app_); break;
  case SlashOutcome::Picker::Permissions: pickerGroups_ = cliPermissionGroups(*app_); break;
  default: pickerGroups_.clear(); break;
  }
  await_ = Await::Picker;
  int index = 0;
  for (const CliPickerGroup &group : pickerGroups_) {
    printOut(QStringLiteral("\n%1%2\n").arg(group.label,
                                             group.note.isEmpty() ? QString()
                                                                  : QStringLiteral(" (%1)").arg(group.note)));
    for (const CliPickerItem &item : group.items) {
      ++index;
      printOut(QStringLiteral("  %1.%2 %3%4\n")
                   .arg(index)
                   .arg(item.current ? QStringLiteral("*") : QStringLiteral(" "))
                   .arg(item.label, item.note.isEmpty() ? QString()
                                                         : QStringLiteral(" — ") + item.note));
    }
  }
  printOut(QStringLiteral("Enter a number (or 'q' to cancel): "));
}

void PlainFrontEnd::pickFromLine(const QString &line)
{
  await_ = Await::None;
  if (line.isEmpty() || line == QStringLiteral("q") || line == QStringLiteral("cancel")) {
    promptIdle();
    return;
  }
  // Flatten items in display order.
  QVector<CliPickerItem> flat;
  for (const CliPickerGroup &group : pickerGroups_) {
    for (const CliPickerItem &item : group.items) flat.append(item);
  }
  const CliPickerItem *chosen = nullptr;
  bool ok = false;
  const int number = line.toInt(&ok);
  if (ok && number >= 1 && number <= flat.size()) {
    chosen = &flat.at(number - 1);
  } else {
    for (const CliPickerItem &item : flat) {
      if (item.label.contains(line, Qt::CaseInsensitive)) {
        chosen = &item;
        break;
      }
    }
  }
  if (!chosen) {
    emit app_->toast(QStringLiteral("No match: %1").arg(line), true);
    promptIdle();
    return;
  }
  switch (SlashOutcome::Picker(pickerKind_)) {
  case SlashOutcome::Picker::Model:
    app_->selectProviderModel(chosen->provider, chosen->model);
    break;
  case SlashOutcome::Picker::Effort:
    app_->selectEffort(chosen->value);
    break;
  case SlashOutcome::Picker::Session:
    if (!chosen->value.isEmpty()) (void)app_->openSession(chosen->value);
    break;
  case SlashOutcome::Picker::Permissions: {
    bool read = app_->settings().permissionRead;
    bool write = app_->settings().permissionWrite;
    bool commands = app_->settings().permissionCommands;
    if (chosen->value == QStringLiteral("read")) read = !read;
    else if (chosen->value == QStringLiteral("write")) write = !write;
    else if (chosen->value == QStringLiteral("commands")) commands = !commands;
    app_->setPermissions(read, write, commands);
    emit app_->toast(QStringLiteral("Permissions: read=%1 write=%2 commands=%3")
                         .arg(read ? QStringLiteral("on") : QStringLiteral("off"),
                              write ? QStringLiteral("on") : QStringLiteral("off"),
                              commands ? QStringLiteral("on") : QStringLiteral("off")));
    break;
  }
  default:
    break;
  }
  promptIdle();
}

} // namespace lazycoder
