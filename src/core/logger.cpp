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
  const QByteArray bytes = line.toUtf8();

  {
    const QMutexLocker locker(&mutex_);
    if (!handle_.isOpen()) {
      handle_.setFileName(file_);
      if (handle_.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        bytesWritten_ = handle_.size();
        handle_.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
      }
    }
    if (handle_.isOpen() && bytesWritten_ > 2 * 1024 * 1024) {
      handle_.close();
      QFile::remove(file_ + QStringLiteral(".1"));
      QFile::rename(file_, file_ + QStringLiteral(".1"));
      handle_.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text);
      if (handle_.isOpen())
        handle_.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
      bytesWritten_ = handle_.isOpen() ? handle_.size() : 0;
    }
    if (handle_.isOpen()) {
      handle_.write(bytes);
      bytesWritten_ += bytes.size();
    }
    if (echoStderr_) std::fputs(bytes.constData(), stderr);
  }
}

} // namespace lazycoder
