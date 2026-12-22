#pragma once

#include <QFile>
#include <QMutex>
#include <QString>

namespace lazycoder {

// Minimal file + stderr logger. Rotates at 2 MB so long agent runs cannot
// grow the log without bound.
class Logger {
public:
  static Logger &instance();
  void info(const QString &message);
  void warn(const QString &message);
  void error(const QString &message);
  QString filePath() const;
  // Terminal front-ends (CLI TUI) share stderr with the screen: disable
  // the stderr echo there so log lines can't corrupt the frame. The
  // rotating file sink is unaffected.
  void setEchoToStderr(bool on) { echoStderr_ = on; }

private:
  Logger();
  void write(const QString &level, const QString &message);
  QString file_;
  // Persistent handle (callers include worker threads, hence the mutex):
  // previously every line paid open+stat+close syscalls.
  QFile handle_;
  QMutex mutex_;
  qint64 bytesWritten_ = 0;
  bool echoStderr_ = true;
};

inline void logInfo(const QString &message) { Logger::instance().info(message); }
inline void logWarn(const QString &message) { Logger::instance().warn(message); }
inline void logError(const QString &message) { Logger::instance().error(message); }

} // namespace lazycoder
