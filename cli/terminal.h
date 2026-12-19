// Terminal backend for the CLI front-ends: raw-mode handling and screen
// size on Unix (the TUI target platforms), cooked-mode fallback elsewhere.
// The hidden-line prompt talks to /dev/tty directly so passwords/tokens can
// be read while the TUI is suspended.
#pragma once

#include <QByteArray>
#include <QSize>
#include <QString>

#include <optional>

class QUrl;

namespace lazycoder {

bool cliStdinIsTty();
bool cliStdoutIsTty();
// Read up to `maxBytes` from stdin without blocking past what's available
// when the fd is ready (callers gate with QSocketNotifier). If `eof` is
// non-null, it is set to true only on true EOF (not EINTR/EAGAIN).
QByteArray cliReadStdin(int maxBytes = 65536, bool *eof = nullptr);
// Write all bytes to stdout; returns false on EPIPE/error.
bool cliWriteStdout(const QByteArray &bytes);
void cliWriteStdout(const QString &text);

// Prompt on /dev/tty (falling back to stdin/stdout) with echo disabled when
// on a tty. Returns nullopt on EOF/error. Used for the vault master password
// and LazyCoder token paste. The returned line has no trailing newline.
std::optional<QString> cliPromptHiddenLine(const QString &prompt);
// Same but with visible echo disabled only when `hidden`; plain otherwise.
std::optional<QString> cliPromptLine(const QString &prompt, bool hidden);

// Best-effort browser open: termux-open-url (Termux), xdg-open, open (macOS).
bool cliTryOpenBrowser(const QUrl &url);

class Terminal {
public:
  virtual ~Terminal() = default;
  virtual bool rawCapable() const { return false; }
  virtual void enterRaw() {}
  virtual void leaveRaw() {}
  virtual QSize screenSize() const { return QSize(80, 24); }
};

class PosixTerminal : public Terminal {
public:
  bool rawCapable() const override { return cliStdinIsTty() && cliStdoutIsTty(); }
  void enterRaw() override;
  void leaveRaw() override;
  QSize screenSize() const override;
  bool rawActive() const { return rawActive_; }

private:
  bool rawActive_ = false;
  QByteArray savedTermios_; // struct termios, opaque here
};

} // namespace lazycoder
