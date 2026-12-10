// Bottom terminal drawer: one persistent interactive bash session per open,
// hosted under `script` (PTY) exactly like the Electron TerminalManager.
// Closing the panel ends the shell; reopening starts a clean session.
#pragma once

#include <QByteArray>
#include <QWidget>

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProcess;


namespace lazycoder {

class TerminalPanel : public QWidget {
  Q_OBJECT
public:
  explicit TerminalPanel(QWidget *parent = nullptr);
  ~TerminalPanel() override;

  void setWorkingDirectory(const QString &path);
  void focusInput();
  void ensureStarted();
  void closeSession();
  void stopProcess();
  void runCommand(const QString &command);
  bool hasSession() const { return process_ != nullptr; }
  QString sessionCwd() const { return workingDirectory_; }

signals:
  void closeRequested();
  void toastRequested(const QString &message, bool error);

protected:
  void paintEvent(QPaintEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void startSession();
  void writeInput(const QString &data);
  void appendData(const QString &text);
  void submitLine();

  QPlainTextEdit *output_ = nullptr;
  QLineEdit *input_ = nullptr;
  QLabel *cwd_ = nullptr;
  QProcess *process_ = nullptr;
  QByteArray pendingBytes_;
  QString workingDirectory_;
  QString buffer_;
  QString pendingEscape_;
  QStringList history_;
  int historyIndex_ = -1;
  bool stopping_ = false;
};

} // namespace lazycoder
