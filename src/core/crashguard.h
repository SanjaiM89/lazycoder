#pragma once

#include <QString>

namespace lazycoder {

// Process crash/unclean-shutdown guard. Signal handlers only write an
// async-signal-safe line to a pre-opened log before re-raising; the next
// launch sees the stale running.lock, reports the crash, and lets stores
// repair interrupted turns and editor recovery restore unsaved buffers.
class CrashGuard {
public:
  static void install(const QString &dataDir);
  // Creates the current session lock. Returns true when the previous run
  // left a stale lock (it crashed or was killed before a clean quit).
  static bool beginSession(const QString &dataDir);
  static void endSession();
  static bool recoveredFromCrash();
  static void recordCrash(const QString &reason);
  static void recordException(const QString &what);
  static QString crashLogPath(const QString &dataDir);
  static QString lockFilePath(const QString &dataDir);
  static QString lastCrashReport();
};

} // namespace lazycoder
