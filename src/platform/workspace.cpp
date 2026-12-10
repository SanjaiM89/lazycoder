#include "platform/workspace.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSet>

namespace lazycoder {

namespace {

QString runGit(const QString &root, const QStringList &arguments)
{
  QProcess process;
  process.setProgram(QStringLiteral("git"));
  process.setArguments(QStringList{QStringLiteral("-C"), root} + arguments);
  process.start();
  if (!process.waitForFinished(4000)) {
    process.kill();
    return {};
  }
  if (process.exitCode() != 0) return {};
  return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
}

bool isRepository(const QString &root)
{
  QProcess process;
  process.setProgram(QStringLiteral("git"));
  process.setArguments({QStringLiteral("-C"), root, QStringLiteral("rev-parse"),
                        QStringLiteral("--is-inside-work-tree")});
  process.start();
  if (!process.waitForFinished(4000)) {
    process.kill();
    return false;
  }
  return process.exitCode() == 0;
}

} // namespace

WorkspaceInfo WorkspaceService::info() const
{
  WorkspaceInfo result;
  result.root = root_;
  result.exists = !root_.isEmpty() && QFileInfo(root_).isDir();
  if (!result.exists) return result;
  result.gitAvailable = isRepository(root_);
  if (result.gitAvailable) {
    result.branch = gitBranch(root_);
    result.changedFiles = gitChangedFiles(root_);
  }
  return result;
}

QString WorkspaceService::gitBranch(const QString &root)
{
  const QString branch = runGit(root, {QStringLiteral("rev-parse"), QStringLiteral("--abbrev-ref"),
                                       QStringLiteral("HEAD")});
  return branch.isEmpty() ? QStringLiteral("main") : branch;
}

QStringList WorkspaceService::gitStatusFiles(const QString &root)
{
  const QString status = runGit(root, {QStringLiteral("status"), QStringLiteral("--porcelain=v1")});
  QStringList files;
  for (const QString &line : status.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    if (line.startsWith(QStringLiteral("##"))) continue;
    QString path = line.size() > 3 ? line.mid(3).trimmed() : QString();
    const int arrow = path.indexOf(QStringLiteral(" -> "));
    if (arrow >= 0) path = path.mid(arrow + 4).trimmed();
    if (!path.isEmpty()) files.append(path);
  }
  return files;
}

int WorkspaceService::gitChangedFiles(const QString &root)
{
  const QString status = runGit(root, {QStringLiteral("status"), QStringLiteral("--porcelain")});
  if (status.isEmpty()) return 0;
  return status.split(QLatin1Char('\n'), Qt::SkipEmptyParts).size();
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
  QDirIterator it(root_, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
  // No file-count cap: truncating the walk made every unsnapshotted file
  // look "created" at diff time. Content stays budget-bounded below.
  while (it.hasNext()) {
    const QString path = it.next();
    const QFileInfo info(path);
    if (info.isSymLink()) continue;
    const QString rel = QDir(root_).relativeFilePath(path);
    bool skipped = false;
    for (const QString &part : rel.split(QLatin1Char('/'))) {
      if (skipDirs().contains(part)) { skipped = true; break; }
    }
    if (skipped) continue;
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
  }
  return snapshot;
}

QVector<QJsonObject> WorkspaceService::diffSince(const WorkspaceSnapshot &snapshot) const
{
  QVector<QJsonObject> changes;
  if (snapshot.root.isEmpty() || snapshot.root != root_) return changes;
  constexpr int maxChanges = 40;
  constexpr qint64 maxFileBytes = 2 * 1024 * 1024;
  QSet<QString> seen;
  QDirIterator it(root_, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
  while (it.hasNext() && changes.size() < maxChanges) {
    const QString path = it.next();
    const QFileInfo info(path);
    if (info.isSymLink()) continue;
    const QString rel = QDir(root_).relativeFilePath(path);
    bool skipped = false;
    for (const QString &part : rel.split(QLatin1Char('/'))) {
      if (skipDirs().contains(part)) { skipped = true; break; }
    }
    if (skipped) continue;
    seen.insert(rel);
    const auto found = snapshot.files.constFind(rel);
    const bool existed = found != snapshot.files.constEnd();
    if (existed && found->mtimeMs == info.lastModified().toMSecsSinceEpoch() && found->size == info.size()) continue;
    if (info.size() > maxFileBytes) continue;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) continue;
    const QByteArray data = file.readAll();
    if (probablyBinary(data)) continue;
    const QString after = QString::fromUtf8(data);
    const QString prior = existed && found->hasContent ? found->content : QString();
    if (prior == after) continue;
    changes.append(QJsonObject{{QStringLiteral("path"), rel},
                               {QStringLiteral("before"), prior},
                               {QStringLiteral("after"), after},
                               {QStringLiteral("created"), !existed}});
  }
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

} // namespace lazycoder
