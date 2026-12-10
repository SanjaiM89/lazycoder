#include "core/paths.h"

#include <QDir>
#include <QStandardPaths>

namespace lazycoder::paths {

QString userDataDir()
{
  const QString override = qEnvironmentVariable("LAZYCODER_USER_DATA");
  if (!override.isEmpty()) return override;
  const QString config = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
  return config.isEmpty() ? QDir::homePath() + QStringLiteral("/.config/LazyCoder") : config;
}

QString settingsFile() { return userDataDir() + QStringLiteral("/settings.json"); }
QString conversationsFile() { return userDataDir() + QStringLiteral("/conversations.json"); }
QString automationsFile() { return userDataDir() + QStringLiteral("/automations.json"); }
QString windowStateFile() { return userDataDir() + QStringLiteral("/window-state.json"); }
QString secretsFile() { return userDataDir() + QStringLiteral("/secrets.json"); }
QString logsDir() { return userDataDir() + QStringLiteral("/logs"); }
QString projectsFile() { return userDataDir() + QStringLiteral("/projects.json"); }
QString updateStateFile() { return userDataDir() + QStringLiteral("/update-state.json"); }
QString updatesDir() { return userDataDir() + QStringLiteral("/updates"); }

QString homeDir() { return QDir::homePath(); }

QString defaultWorkspace()
{
  const QString cwd = QDir::currentPath();
  return QDir(cwd).exists() ? cwd : QDir::homePath();
}

} // namespace lazycoder::paths
