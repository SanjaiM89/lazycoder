#include "platform/workspace.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSet>
#include <QStack>

#include <functional>
#include <algorithm>

namespace lazycoder {

namespace {

struct GitStatusOnce {
  bool available = false;
  QString branch;
  QStringList files;
};

// One `git status --porcelain=v1 -b` fork yields repo-availability, the
// branch (from the `## …` header) and the changed-file list. This replaces
// three separate forks (rev-parse + abbrev-ref + status) per info() call.
GitStatusOnce gitStatusOnce(const QString &root)
{
  GitStatusOnce result;
  QProcess process;
  process.setProgram(QStringLiteral("git"));
  process.setArguments({QStringLiteral("-C"), root, QStringLiteral("status"),
                        QStringLiteral("--porcelain=v1"), QStringLiteral("-b")});
  process.start();
  if (!process.waitForFinished(4000)) {
    process.kill();
    return result;
  }
  if (process.exitCode() != 0) return result; // not a repo (or git failed)
  result.available = true;
  const QString status =
      QString::fromUtf8(process.readAllStandardOutput()).trimmed();
  result.available = true;
  for (const QString &line : status.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    if (line.startsWith(QStringLiteral("##"))) {
      QString header = line.mid(2).trimmed();
      if (header.startsWith(QStringLiteral("No commits yet on ")))
        header = header.mid(QStringLiteral("No commits yet on ").size());
      QString branch = header.section(QLatin1Char(' '), 0, 0);
      const int dots = branch.indexOf(QStringLiteral("..."));
      if (dots >= 0) branch = branch.left(dots);
      result.branch = branch;
      continue;
    }
    QString path = line.size() > 3 ? line.mid(3).trimmed() : QString();
    const int arrow = path.indexOf(QStringLiteral(" -> "));
    if (arrow >= 0) path = path.mid(arrow + 4).trimmed();
    if (!path.isEmpty()) result.files.append(path);
  }
  if (result.branch.isEmpty()) result.branch = QStringLiteral("main");
  return result;
}

} // namespace

WorkspaceInfo WorkspaceService::info() const
{
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (cacheValid_ && cachedInfo_.root == root_ && now - cacheStampMs_ < 3000)
    return cachedInfo_;
  WorkspaceInfo result;
  result.root = root_;
  result.exists = !root_.isEmpty() && QFileInfo(root_).isDir();
  if (result.exists) {
    const GitStatusOnce status = gitStatusOnce(root_);
    result.gitAvailable = status.available;
    result.branch = status.branch;
    result.changedFiles = status.available ? status.files.size() : 0;
  }
  cachedInfo_ = result;
  cacheStampMs_ = now;
  cacheValid_ = true;
  return result;
}

QString WorkspaceService::gitBranch(const QString &root)
{
  const GitStatusOnce status = gitStatusOnce(root);
  return status.branch.isEmpty() ? QStringLiteral("main") : status.branch;
}

QStringList WorkspaceService::gitStatusFiles(const QString &root)
{
  return gitStatusOnce(root).files;
}

int WorkspaceService::gitChangedFiles(const QString &root)
{
  return gitStatusOnce(root).files.size();
}

QStringList WorkspaceService::tree(const QString &relative, int limit) const
{
  QStringList entries;
  const QString base = relative.isEmpty() ? root_ : resolve(relative);
  if (base.isEmpty()) return entries;
  QDir dir(base);
  if (!dir.exists()) return entries;
  const QFileInfoList list = dir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden,
                                               QDir::DirsFirst | QDir::Name);
  for (const QFileInfo &entry : list) {
    if (entry.fileName() == QStringLiteral(".git")) continue;
    if (entry.isDir()) {
      static const QSet<QString> heavy = {QStringLiteral("node_modules"), QStringLiteral(".git"),
                                         QStringLiteral("build"), QStringLiteral("build-dbg"),
                                         QStringLiteral("build-asan"), QStringLiteral("dist"),
                                         QStringLiteral("__pycache__"), QStringLiteral(".venv"),
                                         QStringLiteral("target"), QStringLiteral(".next")};
      if (heavy.contains(entry.fileName())) continue;
    }
    entries << dir.relativeFilePath(entry.absoluteFilePath()) + (entry.isDir() ? QStringLiteral("/") : QString());
    if (entries.size() >= limit) break;
  }
  return entries;
}

QString WorkspaceService::readTextFile(const QString &relative, qint64 maxBytes) const
{
  const QString path = resolve(relative);
  if (path.isEmpty()) return {};
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly) || file.size() > maxBytes) return {};
  return QString::fromUtf8(file.readAll());
}

QString WorkspaceService::resolve(const QString &relative) const
{
  if (root_.isEmpty()) return {};
  const QString base = QDir::cleanPath(QFileInfo(root_).absoluteFilePath());
  const QString combined = QDir::isAbsolutePath(relative) ? relative : base + QLatin1Char('/') + relative;
  const QString resolved = QDir::cleanPath(combined);
  if (resolved == base || resolved.startsWith(base + QLatin1Char('/'))) return resolved;
  return {};
}

namespace {

const QSet<QString> &skipDirs()
{
  // workspace.js SKIP_DIRS.
  static const QSet<QString> dirs{QStringLiteral(".git"), QStringLiteral("node_modules"),
                                  QStringLiteral(".cache"), QStringLiteral("dist"), QStringLiteral("build"),
                                  QStringLiteral("out"), QStringLiteral("target"), QStringLiteral(".venv"),
                                  QStringLiteral("venv"), QStringLiteral("__pycache__"), QStringLiteral(".next"),
                                  QStringLiteral(".nuxt"), QStringLiteral("coverage")};
  return dirs;
}

// Iterative walk that prunes skip-dirs instead of descending into them
// (QDirIterator still traverses node_modules & co. and filters per file).
// Visitor returns false to stop the walk early.
void walkWorkspaceFiles(const QString &root, const std::function<bool(const QString &)> &visit)
{
  QStack<QString> pending;
  pending.push(root);
  while (!pending.isEmpty()) {
    const QDir dir(pending.pop());
    const QFileInfoList entries =
        dir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
    for (const QFileInfo &entry : entries) {
      if (entry.isDir()) {
        if (!entry.isSymLink() && !skipDirs().contains(entry.fileName()))
          pending.push(entry.absoluteFilePath());
      } else if (entry.isFile()) {
        if (!visit(entry.absoluteFilePath())) return;
      }
    }
  }
}

bool probablyBinary(const QByteArray &data)
{
  const int sample = qMin(data.size(), 8000);
  return data.left(sample).contains('\0');
}

QString readSmallText(const QString &path, qint64 maxBytes)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly) || file.size() > maxBytes) return {};
  const QByteArray data = file.readAll();
  if (probablyBinary(data)) return {};
  return QString::fromUtf8(data);
}

} // namespace

WorkspaceSnapshot WorkspaceService::snapshot() const
{
  WorkspaceSnapshot snapshot;
  snapshot.root = root_;
  if (root_.isEmpty()) return snapshot;
  constexpr qint64 maxBudget = 32 * 1024 * 1024;
  constexpr qint64 maxFileBytes = 2 * 1024 * 1024;
  qint64 budget = maxBudget;
  // No file-count cap: truncating the walk made every unsnapshotted file
  // look "created" at diff time. Content stays budget-bounded below.
  walkWorkspaceFiles(root_, [&](const QString &path) {
    const QFileInfo info(path);
    if (info.isSymLink()) return true;
    const QString rel = QDir(root_).relativeFilePath(path);
    WorkspaceSnapshot::Entry entry;
    entry.mtimeMs = info.lastModified().toMSecsSinceEpoch();
    entry.size = info.size();
    if (entry.size <= maxFileBytes && entry.size <= budget) {
      QFile file(path);
      if (file.open(QIODevice::ReadOnly)) {
        const QByteArray data = file.readAll();
        if (!probablyBinary(data)) {
          entry.content = QString::fromUtf8(data);
          entry.hasContent = true;
          budget -= data.size();
        }
      }
    }
    snapshot.files.insert(rel, entry);
    return true;
  });
  return snapshot;
}

QVector<QJsonObject> WorkspaceService::diffSince(const WorkspaceSnapshot &snapshot) const
{
  QVector<QJsonObject> changes;
  if (snapshot.root.isEmpty() || snapshot.root != root_) return changes;
  constexpr int maxChanges = 40;
  constexpr qint64 maxFileBytes = 2 * 1024 * 1024;
  QSet<QString> seen;
  walkWorkspaceFiles(root_, [&](const QString &path) {
    if (changes.size() >= maxChanges) return false;
    const QFileInfo info(path);
    if (info.isSymLink()) return true;
    const QString rel = QDir(root_).relativeFilePath(path);
    seen.insert(rel);
    const auto found = snapshot.files.constFind(rel);
    const bool existed = found != snapshot.files.constEnd();
    if (existed && found->mtimeMs == info.lastModified().toMSecsSinceEpoch() && found->size == info.size())
      return true;
    if (info.size() > maxFileBytes) return true;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return true;
    const QByteArray data = file.readAll();
    if (probablyBinary(data)) return true;
    const QString after = QString::fromUtf8(data);
    const QString prior = existed && found->hasContent ? found->content : QString();
    if (prior == after) return true;
    changes.append(QJsonObject{{QStringLiteral("path"), rel},
                               {QStringLiteral("before"), prior},
                               {QStringLiteral("after"), after},
                               {QStringLiteral("created"), !existed}});
    return changes.size() < maxChanges;
  });
  if (changes.size() < maxChanges) {
    for (auto it2 = snapshot.files.constBegin(); it2 != snapshot.files.constEnd() && changes.size() < maxChanges; ++it2) {
      if (seen.contains(it2.key()) || !it2->hasContent) continue;
      changes.append(QJsonObject{{QStringLiteral("path"), it2.key()},
                                 {QStringLiteral("before"), it2->content},
                                 {QStringLiteral("after"), QString()},
                                 {QStringLiteral("deleted"), true}});
    }
  }
  return changes;
}

QStringList WorkspaceService::searchFiles(const QString &query, int limit) const
{
  QStringList matches;
  if (root_.isEmpty() || query.trimmed().isEmpty() || limit <= 0) return matches;
  const QString needle = query.trimmed().toLower();
  const bool byPath = needle.contains(QLatin1Char('/'));
  const QString base = QDir::cleanPath(root_);
  QStack<QString> pending;
  pending.push(base);
  while (!pending.isEmpty() && matches.size() < limit) {
    const QDir dir(pending.pop());
    const QFileInfoList entries =
        dir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden,
                          QDir::DirsFirst | QDir::Name);
    for (const QFileInfo &entry : entries) {
      if (matches.size() >= limit) break;
      const QString name = entry.fileName();
      if (name == QStringLiteral(".git")) continue;
      const QString rel = dir.relativeFilePath(entry.absoluteFilePath());
      const QString haystack = (byPath ? rel : name).toLower();
      if (haystack.contains(needle)) {
        matches << rel + (entry.isDir() ? QStringLiteral("/") : QString());
      }
      if (entry.isDir() && !entry.isSymLink() && !skipDirs().contains(name)) {
        pending.push(entry.absoluteFilePath());
      }
    }
  }
  // Breadth-first order is not guaranteed by the stack walk: sort shallow
  // entries first (DSH's result order), then by path.
  std::sort(matches.begin(), matches.end(), [](const QString &a, const QString &b) {
    const int depthA = a.count(QLatin1Char('/'));
    const int depthB = b.count(QLatin1Char('/'));
    if (depthA != depthB) return depthA < depthB;
    return a < b;
  });
  return matches.mid(0, limit);
}

} // namespace lazycoder
