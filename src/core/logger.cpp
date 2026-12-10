#include "core/logger.h"

#include "core/paths.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTextStream>

#include <cstdio>

namespace lazycoder {

Logger &Logger::instance()
{
  static Logger logger;
  return logger;
}

Logger::Logger()
{
  QDir().mkpath(paths::logsDir());
  file_ = paths::logsDir() + QStringLiteral("/lazycoder.log");
}

QString Logger::filePath() const { return file_; }

void Logger::info(const QString &message) { write(QStringLiteral("INFO"), message); }
void Logger::warn(const QString &message) { write(QStringLiteral("WARN"), message); }
void Logger::error(const QString &message) { write(QStringLiteral("ERROR"), message); }

void Logger::write(const QString &level, const QString &message)
{
  const QString line = QDateTime::currentDateTime().toString(Qt::ISODate) + QLatin1Char(' ')
      + level + QLatin1Char(' ') + message + QLatin1Char('\n');

  QFile log(file_);
  if (log.size() > 2 * 1024 * 1024) {
    QFile::remove(file_ + QStringLiteral(".1"));
    QFile::rename(file_, file_ + QStringLiteral(".1"));
  }
  if (log.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
    QTextStream stream(&log);
    stream << line;
  }
  std::fputs(line.toUtf8().constData(), stderr);
}

} // namespace lazycoder
