#pragma once

#include <QString>
#include <QVector>

namespace lazycoder {

struct EditorSnapshot {
  QString filePath;
  QString text;
  int line = 1;
  int column = 1;
  qint64 savedAt = 0;
};

// Atomic per-file unsaved editor snapshots. IdePage writes dirty buffers on a
// debounce and restores them after a restart/crash; snapshots are removed when
// the buffer is saved or matches disk again.
class EditorRecovery {
public:
  static QString directory();
  static QString snapshotPath(const QString &dir, const QString &filePath);
  static bool write(const QString &dir, const EditorSnapshot &snapshot);
  static void remove(const QString &dir, const QString &filePath);
  static QVector<EditorSnapshot> loadAll(const QString &dir);
  static void prune(const QString &dir, int maxFiles = 64,
                    qint64 maxAgeMs = 30LL * 24 * 60 * 60 * 1000);
};

} // namespace lazycoder
