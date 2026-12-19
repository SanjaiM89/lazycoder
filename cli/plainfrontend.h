// Line-oriented front-end: `--plain`, non-tty stdin/stdout, and `-p/--print`
// one-shot mode. Streams deltas to stdout as they arrive (print mode: only
// assistant text on stdout, progress on stderr), reads prompt lines on
// stdin, and drives the same slash commands, pickers (numbered lists),
// approvals/questions/plans and LazyCoder sign-in as the TUI.
#pragma once

#include "clioptions.h"

#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QStringList>

class QSocketNotifier;

namespace lazycoder {

class CliApp;
struct CliPickerGroup;

class PlainFrontEnd : public QObject {
  Q_OBJECT
public:
  PlainFrontEnd(CliApp *app, const CliOptions &options, QObject *parent = nullptr);
  ~PlainFrontEnd() override;

  void start();
  int exitCode() const { return exitCode_; }

private:
  void printOut(const QString &text);
  void printErr(const QString &text);
  void banner();
  void promptIdle();
  void finish(int code);
  void handleLine(const QString &line);
  void handleSlashOutcome(const QString &command);
  void printPicker(int kind);
  void pickFromLine(const QString &line);
  void askPendingIfNeeded();
  void submitText(const QString &text);

  CliApp *app_ = nullptr;
  CliOptions opts_;
  QSocketNotifier *stdinNotifier_ = nullptr;
  QSocketNotifier *signalNotifier_ = nullptr;
  int signalReadFd_ = -1;
  void (*prevSigInt_)(int) = nullptr;
  void (*prevSigTerm_)(int) = nullptr;
  QByteArray inputBuffer_;
  bool stdinEof_ = false;
  bool started_ = false;
  bool finished_ = false;
  int exitCode_ = 0;
  QSet<QString> reasoningOpen_;

  enum class Await { None, Picker, LoginPaste, Question, PlanFeedback } await_ = Await::None;
  int pickerKind_ = 0; // SlashOutcome::Picker value
  QVector<CliPickerGroup> pickerGroups_;
  int questionIndex_ = 0;
  QJsonObject questionAnswers_;
  QStringList questionIds_;
};

} // namespace lazycoder
