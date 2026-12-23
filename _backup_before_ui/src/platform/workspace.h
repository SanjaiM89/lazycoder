// Workspace inspection: root, git branch/status and a bounded file tree.
#pragma once

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace lazycoder {

struct WorkspaceInfo {
  QString root;
  bool gitAvailable = false;
  QString branch;
  int changedFiles = 0;
  bool exists = false;
};

// workspace.js snapshot(): metadata for every file plus the text of files
// that fit the memory budget, so engine-side writes can be diffed afterwards.
struct WorkspaceSnapshot {
  QString root;
  struct Entry {
    qint64 mtimeMs = 0;
    qint64 size = 0;
    QString content;
    bool hasContent = false;
  };
  QHash<QString, Entry> files;
};

class WorkspaceService {
public:
  WorkspaceService() = default;
  explicit WorkspaceService(QString root) : root_(std::move(root)) {}

  void setRoot(const QString &root)
  {
    root_ = root;
    cacheValid_ = false;
  }
  QString root() const { return root_; }

  WorkspaceInfo info() const;
  QStringList tree(const QString &relative = QString(), int limit = 800) const;
  // Case-insensitive name (or relative-path, when the query contains '/')
  // search over the whole workspace, pruning the same heavy directories as
  // snapshot(). Directories carry a trailing '/'. Shallow paths come first,
  // then lexicographic order; at most `limit` entries are returned.
  QStringList searchFiles(const QString &query, int limit = 400) const;
  QString readTextFile(const QString &relative, qint64 maxBytes = 2 * 1024 * 1024) const;

  // Resolves a path inside the root, or returns an empty string when it
  // escapes (same rule as the agent tools).
  QString resolve(const QString &relative) const;

  WorkspaceSnapshot snapshot() const;
  // workspace.js diffSince: [{path, before, after, created[, deleted]}].
  QVector<QJsonObject> diffSince(const WorkspaceSnapshot &snapshot) const;

  static QString gitBranch(const QString &root);
  static int gitChangedFiles(const QString &root);
  static QStringList gitStatusFiles(const QString &root);

private:
  QString root_;
  // Short-TTL cache for info(): refreshStatus() runs on many signals and
  // each miss costs a git fork. Mutable because info() is const.
  mutable WorkspaceInfo cachedInfo_;
  mutable qint64 cacheStampMs_ = 0;
  mutable bool cacheValid_ = false;
};

} // namespace lazycoder
