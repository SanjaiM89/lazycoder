#pragma once

#include <QString>

namespace lazycoder {

// Filesystem locations. The C++ app keeps the same user-data layout as the
// Electron app so existing settings and conversations can be migrated in place.
namespace paths {

QString userDataDir();
QString settingsFile();
QString conversationsFile();
QString automationsFile();
QString windowStateFile();
QString secretsFile();
QString logsDir();
QString projectsFile();
QString updateStateFile();
QString updatesDir();
QString registryCacheDir();
QString backgroundsDir();
QString attachmentsDir();
// App-owned runtime used by Agent Skills (Python venv + shared npm modules).
QString skillRuntimeDir();
QString skillVenvDir();
QString skillVenvBinDir();
QString skillNodePrefixDir();
QString skillNodeModulesDir();
QString skillNodeBinDir();

QString homeDir();
QString defaultWorkspace();

} // namespace paths
} // namespace lazycoder
