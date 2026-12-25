#include "core/paths.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace lazycoder::paths {

namespace {

// One-time migration from the pre-rebrand config dir (~/.config/Qoder/Qoder)
// to the LazyCoder one (~/.config/LazyCoder/LazyCoder, from the org/app
// names set in main()). Same parent directory, so the rename is atomic and
// preserves settings, sessions, secrets and window state untouched. A
// pre-existing new dir only blocks migration when it holds real data
// (conversations/secrets); a stale defaults-only stub from an old
// experiment is replaced. Legacy data is never deleted when the new dir
// is in active use.
void migrateLegacyConfigDir(const QString &newDir)
{
  static bool done = false;
  if (done)
    return;
  done = true;
  if (newDir.isEmpty())
    return;
  const QString configRoot = QFileInfo(newDir).absolutePath(); // .../.config/LazyCoder
  const QString parent = QFileInfo(configRoot).absolutePath(); // .../.config
  const QString legacy = parent + QStringLiteral("/Qoder/Qoder");
  if (!QFileInfo(legacy).isDir())
    return;
  const bool newHasData = QFileInfo(newDir + QStringLiteral("/conversations.json")).exists()
      || QFileInfo(newDir + QStringLiteral("/secrets.json")).exists()
      || QFileInfo(newDir + QStringLiteral("/secrets")).isDir();
  if (newHasData)
    return;
  if (QFileInfo(newDir).exists())
    QDir(newDir).removeRecursively(); // stale stub (defaults only)
  QDir().mkpath(configRoot);          // rename() needs the destination's parent to exist
  if (QDir().rename(legacy, newDir)) {
    const QString legacyParent = parent + QStringLiteral("/Qoder");
    if (QDir(legacyParent).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty())
      QDir().rmdir(legacyParent);
  }
}

} // namespace

QString userDataDir()
{
  const QString override = qEnvironmentVariable("LAZYCODER_USER_DATA");
  if (!override.isEmpty()) return override;
  const QString config = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
  const QString dir = config.isEmpty() ? QDir::homePath() + QStringLiteral("/.config/LazyCoder/LazyCoder")
                                       : config;
  migrateLegacyConfigDir(dir);
  return dir;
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
QString backgroundsDir() { return userDataDir() + QStringLiteral("/backgrounds"); }

QString homeDir() { return QDir::homePath(); }

QString defaultWorkspace()
{
  const QString cwd = QDir::currentPath();
  return QDir(cwd).exists() ? cwd : QDir::homePath();
}

} // namespace lazycoder::paths
