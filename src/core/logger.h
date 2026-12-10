#pragma once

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

private:
  Logger();
  void write(const QString &level, const QString &message);
  QString file_;
};

inline void logInfo(const QString &message) { Logger::instance().info(message); }
inline void logWarn(const QString &message) { Logger::instance().warn(message); }
inline void logError(const QString &message) { Logger::instance().error(message); }

} // namespace lazycoder
