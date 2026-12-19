#include "terminal.h"

#include <QProcess>
#include <QStandardPaths>
#include <QUrl>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <optional>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#else
#include <io.h>
#endif

namespace lazycoder {
namespace {

bool writeAllFd(int fd, const char *data, qint64 size)
{
  while (size > 0) {
#ifdef Q_OS_UNIX
    const ssize_t written = ::write(fd, data, size_t(size));
    if (written < 0 && errno == EINTR) continue;
#else
    const int written = _write(fd, data, int(size));
#endif
    if (written <= 0) return false;
    data += written;
    size -= written;
  }
  return true;
}

std::optional<QString> readLineFromFd(int fd, bool hidden, int outFd, const QString &prompt)
{
  if (!prompt.isEmpty()) {
    const QByteArray banner = prompt.toUtf8();
    writeAllFd(outFd, banner.constData(), banner.size());
  }
#ifdef Q_OS_UNIX
  struct termios saved {};
  const bool haveTermios = hidden && ::isatty(fd) && ::tcgetattr(fd, &saved) == 0;
  if (haveTermios) {
    struct termios raw = saved;
    raw.c_lflag &= ~tcflag_t(ECHO);
    ::tcsetattr(fd, TCSANOW, &raw);
  }
  QByteArray rawLine;
  bool ok = false;
  bool cancelled = false;
  bool lastWasCr = false;
  char buffer[256];
  while (true) {
#ifdef Q_OS_UNIX
    ssize_t count = -1;
    do {
      count = ::read(fd, buffer, sizeof(buffer));
    } while (count < 0 && errno == EINTR);
#else
    const int count = _read(fd, buffer, int(sizeof(buffer)));
#endif
    if (count <= 0) break;
    ok = true;
    for (ssize_t i = 0; i < count; ++i) {
      const char c = buffer[i];
      if (c == '\n' && lastWasCr) {
        lastWasCr = false;
        continue;
      }
      if (c == '\n' || c == '\r') {
        if (c == '\r') lastWasCr = true;
        goto done;
      }
      if (c == 0x7f || c == '\b') {
        // Drop one full UTF-8 code point (skip continuation bytes).
        while (!rawLine.isEmpty() && (static_cast<unsigned char>(rawLine.back()) & 0xC0) == 0x80) {
          rawLine.chop(1);
        }
        if (!rawLine.isEmpty()) rawLine.chop(1);
        continue;
      }
      if (c == 3) { // Ctrl+C byte: treat as cancel
        rawLine.clear();
        cancelled = true;
        goto done;
      }
      lastWasCr = false;
      rawLine.append(c);
    }
  }
done:
  if (haveTermios) ::tcsetattr(fd, TCSANOW, &saved);
  if (hidden) writeAllFd(outFd, "\n", 1);
  if (cancelled || !ok) return std::nullopt;
  return QString::fromUtf8(rawLine);
#else
  Q_UNUSED(fd);
  Q_UNUSED(hidden);
  Q_UNUSED(outFd);
  Q_UNUSED(prompt);
  return std::nullopt;
#endif
}

} // namespace

bool cliStdinIsTty()
{
#ifdef Q_OS_UNIX
  return ::isatty(STDIN_FILENO) != 0;
#else
  return _isatty(_fileno(stdin)) != 0;
#endif
}

bool cliStdoutIsTty()
{
#ifdef Q_OS_UNIX
  return ::isatty(STDOUT_FILENO) != 0;
#else
  return _isatty(_fileno(stdout)) != 0;
#endif
}

QByteArray cliReadStdin(int maxBytes, bool *eof)
{
  if (eof) *eof = false;
#ifdef Q_OS_UNIX
  char buffer[65536];
  const int want = qMin(maxBytes, int(sizeof(buffer)));
  ssize_t count = -1;
  do {
    count = ::read(STDIN_FILENO, buffer, size_t(want));
  } while (count < 0 && errno == EINTR);
  if (count == 0) {
    if (eof) *eof = true;
    return {};
  }
  if (count < 0) {
    if (eof && errno != EAGAIN && errno != EWOULDBLOCK) *eof = true;
    return {};
  }
  return QByteArray(buffer, int(count));
#else
  char buffer[65536];
  const int want = qMin(maxBytes, int(sizeof(buffer)));
  const int count = _read(_fileno(stdin), buffer, want);
  if (count <= 0) {
    if (eof) *eof = true;
    return {};
  }
  return QByteArray(buffer, count);
#endif
}

bool cliWriteStdout(const QByteArray &bytes)
{
#ifdef Q_OS_UNIX
  return writeAllFd(STDOUT_FILENO, bytes.constData(), bytes.size());
#else
  return writeAllFd(_fileno(stdout), bytes.constData(), bytes.size());
#endif
}

void cliWriteStdout(const QString &text)
{
  (void)cliWriteStdout(text.toUtf8());
}

std::optional<QString> cliPromptHiddenLine(const QString &prompt)
{
  return cliPromptLine(prompt, true);
}

std::optional<QString> cliPromptLine(const QString &prompt, bool hidden)
{
#ifdef Q_OS_UNIX
  // Prefer /dev/tty so the prompt works while stdin is a pipe or the TUI
  // raw reader owns fd 0 (suspended during the prompt).
  const int ttyFd = ::open("/dev/tty", O_RDWR);
  if (ttyFd >= 0) {
    auto result = readLineFromFd(ttyFd, hidden, ttyFd, prompt);
    ::close(ttyFd);
    return result;
  }
  return readLineFromFd(STDIN_FILENO, hidden, STDOUT_FILENO, prompt);
#else
  Q_UNUSED(prompt);
  Q_UNUSED(hidden);
  return std::nullopt;
#endif
}

bool cliTryOpenBrowser(const QUrl &url)
{
  const QString target = url.toString();
  const QStringList candidates = {QStringLiteral("termux-open-url"), QStringLiteral("xdg-open"),
                                  QStringLiteral("open")};
  for (const QString &program : candidates) {
    const QString exe = QStandardPaths::findExecutable(program);
    if (!exe.isEmpty()) return QProcess::startDetached(exe, {target});
  }
  return false;
}

// --------------------------------------------------------------- PosixTerminal

void PosixTerminal::enterRaw()
{
  if (rawActive_) return;
#ifdef Q_OS_UNIX
  if (!cliStdinIsTty()) return;
  struct termios original {};
  if (::tcgetattr(STDIN_FILENO, &original) != 0) return;
  savedTermios_ = QByteArray(reinterpret_cast<const char *>(&original), sizeof(original));
  struct termios raw = original;
  raw.c_iflag &= ~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
  raw.c_oflag &= ~OPOST;
  raw.c_cflag |= CS8;
  raw.c_lflag &= ~(ECHO | ICANON | IEXTEN | ISIG);
  raw.c_cc[VMIN] = 1;
  raw.c_cc[VTIME] = 0;
  if (::tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0) rawActive_ = true;
#endif
}

void PosixTerminal::leaveRaw()
{
  if (!rawActive_) return;
#ifdef Q_OS_UNIX
  if (savedTermios_.size() == int(sizeof(struct termios))) {
    ::tcsetattr(STDIN_FILENO, TCSANOW,
                reinterpret_cast<const struct termios *>(savedTermios_.constData()));
  }
#endif
  rawActive_ = false;
}

QSize PosixTerminal::screenSize() const
{
#ifdef Q_OS_UNIX
  struct winsize ws {};
  if (::ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
    return QSize(int(ws.ws_col), int(ws.ws_row));
  }
  struct winsize wsIn {};
  if (::ioctl(STDIN_FILENO, TIOCGWINSZ, &wsIn) == 0 && wsIn.ws_col > 0 && wsIn.ws_row > 0) {
    return QSize(int(wsIn.ws_col), int(wsIn.ws_row));
  }
  const QByteArray columns = qgetenv("COLUMNS");
  const QByteArray rows = qgetenv("ROWS");
  if (!columns.isEmpty() && !rows.isEmpty()) {
    return QSize(columns.toInt(), rows.toInt());
  }
#endif
  return QSize(80, 24);
}

} // namespace lazycoder
