#include "core/paths.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace lazycoder::paths {

namespace {

// A pre-existing new dir only blocks migration when it holds real user data:
// conversations, per-secret files, or the keychain vault. A stale
// defaults-only stub from an old experiment is replaced.
bool profileHasUserData(const QString &dir)
{
  return QFileInfo(dir + QStringLiteral("/conversations.json")).exists()
      || QFileInfo(dir + QStringLiteral("/secrets.json")).exists()
      || QFileInfo(dir + QStringLiteral("/secrets")).isDir()
      || QFileInfo(dir + QStringLiteral("/keychain.vault")).exists()
      || QFileInfo(dir + QStringLiteral("/keychain-remember.json")).exists()
      || QFileInfo(dir + QStringLiteral("/projects.json")).exists()
      || QFileInfo(dir + QStringLiteral("/team-projects.json")).exists()
      || QFileInfo(dir + QStringLiteral("/backgrounds")).isDir();
}

// One-time migration from the pre-rebrand config dir (~/.config/Qoder/Qoder)
// and the split profile written by earlier CLI builds
// (~/.config/LazyCode/LazyCode due to a mismatched org/app name) to the
// canonical LazyCoder dir (~/.config/LazyCoder/LazyCoder, from the org/app
// names set in main()). Same parent directory, so the rename is atomic and
// preserves settings, sessions, secrets, keychain vault and window state
// untouched. Legacy data is never deleted when the new dir is in active use.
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
  const QStringList legacyCandidates{
      parent + QStringLiteral("/LazyCode/LazyCode"),
      parent + QStringLiteral("/Qoder/Qoder"),
  };
  // Prefer a legacy profile that actually holds a keychain vault, otherwise
  // take the first existing legacy profile.
  QString legacy;
  for (const QString &candidate : legacyCandidates) {
    if (QFileInfo(candidate + QStringLiteral("/keychain.vault")).exists()) {
      legacy = candidate;
      break;
    }
  }
  if (legacy.isEmpty()) {
    for (const QString &candidate : legacyCandidates) {
      if (QFileInfo(candidate).isDir()) {
        legacy = candidate;
        break;
      }
    }
  }
  if (legacy.isEmpty())
    return;
  if (profileHasUserData(newDir))
    return;
  if (QFileInfo(newDir).exists())
    QDir(newDir).removeRecursively(); // stale stub (defaults only)
  QDir().mkpath(configRoot);          // rename() needs the destination's parent to exist
  if (QDir().rename(legacy, newDir)) {
    const QString legacyParent = QFileInfo(legacy).absolutePath();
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
QString registryCacheDir() { return userDataDir() + QStringLiteral("/registry-cache"); }
QString backgroundsDir() { return userDataDir() + QStringLiteral("/backgrounds"); }
QString attachmentsDir() { return userDataDir() + QStringLiteral("/attachments"); }

QString skillRuntimeDir() { return userDataDir() + QStringLiteral("/skill-runtime"); }
QString skillVenvDir() { return skillRuntimeDir() + QStringLiteral("/venv"); }
QString skillVenvBinDir()
{
#ifdef Q_OS_WIN
  return skillVenvDir() + QStringLiteral("/Scripts");
#else
  return skillVenvDir() + QStringLiteral("/bin");
#endif
}
QString skillNodePrefixDir() { return skillRuntimeDir() + QStringLiteral("/node"); }
QString skillNodeModulesDir() { return skillNodePrefixDir() + QStringLiteral("/node_modules"); }
QString skillNodeBinDir() { return skillNodeModulesDir() + QStringLiteral("/.bin"); }

QString homeDir() { return QDir::homePath(); }

QString defaultWorkspace()
{
  const QString cwd = QDir::currentPath();
  return QDir(cwd).exists() ? cwd : QDir::homePath();
}

} // namespace lazycoder::paths
