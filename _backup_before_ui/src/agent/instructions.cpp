#include "agent/instructions.h"

#include "core/paths.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>

namespace lazycoder {

namespace {

QString readTrimmed(const QString &path)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return {};
  return QString::fromUtf8(file.read(1024 * 1024)).trimmed();
}

InstructionFile makeInstructionFile(const QString &path)
{
  InstructionFile file;
  file.path = QDir::cleanPath(path);
  file.content = readTrimmed(file.path);
  file.digest = instructionDigest(file.content);
  return file;
}

// Candidate files that exist (non-empty after trim) in one directory,
// deduplicated by trimmed content within the directory.
QVector<InstructionFile> candidatesInDir(const QString &dir)
{
  QVector<InstructionFile> out;
  QStringList seenDigests;
  for (const QString &name : instructionCandidates()) {
    const QString path = QDir(dir).filePath(name);
    if (!QFileInfo::exists(path)) continue;
    InstructionFile file = makeInstructionFile(path);
    if (file.content.isEmpty()) continue;
    if (seenDigests.contains(file.digest)) continue;
    seenDigests.append(file.digest);
    out.append(file);
  }
  return out;
}

// Directory chain from `root` down to `dir`, both inclusive. Empty when
// dir is not at or below root.
QStringList dirChain(const QString &root, const QString &dir)
{
  const QString cleanRoot = QDir::cleanPath(root);
  const QString cleanDir = QDir::cleanPath(dir);
  if (cleanDir != cleanRoot && !cleanDir.startsWith(cleanRoot + QLatin1Char('/'))) {
    return {};
  }
  QStringList chain{cleanRoot};
  QString current = cleanRoot;
  const QString relative = QDir(cleanRoot).relativeFilePath(cleanDir);
  if (relative != QStringLiteral(".")) {
    for (const QString &part : relative.split(QLatin1Char('/'))) {
      if (part.isEmpty() || part == QStringLiteral(".")) continue;
      current = QDir(current).filePath(part);
      chain.append(current);
    }
  }
  return chain;
}

} // namespace

QString instructionDigest(const QString &trimmedContent)
{
  return QString::fromLatin1(
      QCryptographicHash::hash(trimmedContent.toUtf8(), QCryptographicHash::Sha1).toHex());
}

QString escapeInstructionContent(const QString &content)
{
  QString escaped = content;
  const QString needle = QStringLiteral("</system-reminder>");
  int at = escaped.indexOf(needle, 0, Qt::CaseInsensitive);
  while (at >= 0) {
    escaped.insert(at + 1, QLatin1Char('\\'));
    at = escaped.indexOf(needle, at + needle.size() + 1, Qt::CaseInsensitive);
  }
  return escaped;
}

QString findProjectRoot(const QString &startDir)
{
  QDir dir(QDir::cleanPath(startDir));
  while (!dir.path().isEmpty() && dir.path() != QStringLiteral("/")) {
    if (QFileInfo::exists(QDir(dir).filePath(QStringLiteral(".git")))) return dir.path();
    if (!dir.cdUp()) break;
  }
  return QDir::cleanPath(startDir);
}

QStringList ruleDirectoryNames()
{
  return {QStringLiteral(".lazycoder/rules"), QStringLiteral(".kilocode/rules"),
          QStringLiteral(".kilo/rules")};
}

InstructionChain discoverInstructions(const QString &workspaceRoot, int maxBytes)
{
  InstructionChain chain;
  const QString workspace = QDir::cleanPath(workspaceRoot);
  QStringList seenPaths;

  auto appendFile = [&](InstructionFile file) {
    if (file.content.isEmpty() || seenPaths.contains(file.path)) return;
    seenPaths.append(file.path);
    chain.files.append(file);
  };

  // User-global files first (broadest).
  const QStringList globals{
      QDir(paths::userDataDir()).filePath(QStringLiteral("AGENTS.md")),
      QDir(QDir::homePath()).filePath(QStringLiteral(".agents/AGENTS.md")),
      QDir(QDir::homePath()).filePath(QStringLiteral(".lazycoder/AGENTS.md")),
  };
  for (const QString &path : globals) {
    if (QFileInfo::exists(path)) appendFile(makeInstructionFile(path));
  }

  // Project chain: root (via .git marker) down to the workspace.
  const QString root = findProjectRoot(workspace);
  for (const QString &dir : dirChain(root, workspace)) {
    for (const InstructionFile &file : candidatesInDir(dir)) appendFile(file);
  }

  // Rule directories at the workspace root.
  for (const QString &name : ruleDirectoryNames()) {
    const QDir rulesDir(QDir(workspace).filePath(name));
    const QStringList entries =
        rulesDir.entryList({QStringLiteral("*.md")}, QDir::Files | QDir::NoSymLinks, QDir::Name);
    for (const QString &entry : entries) appendFile(makeInstructionFile(rulesDir.filePath(entry)));
  }

  // Byte budget: drop broader files first, truncate the most specific.
  const auto totalBytes = [&chain]() {
    int total = 0;
    for (const InstructionFile &file : chain.files) total += file.content.toUtf8().size();
    return total;
  };
  while (chain.files.size() > 1 && totalBytes() > maxBytes) {
    chain.omitted.append(chain.files.first().path);
    chain.files.removeFirst();
  }
  if (chain.files.size() == 1 && totalBytes() > maxBytes) {
    InstructionFile &only = chain.files.first();
    // Truncate in UTF-8 bytes directly (avoid O(n^2) char-by-char re-encoding)
    // and back up past any incomplete continuation byte.
    QByteArray utf8 = only.content.toUtf8();
    if (utf8.size() > maxBytes) {
      int cut = qMax(0, maxBytes);
      while (cut > 0 && (static_cast<unsigned char>(utf8.at(cut)) & 0xC0) == 0x80) --cut;
      only.content = QString::fromUtf8(utf8.constData(), cut);
    }
    only.digest = instructionDigest(only.content);
    chain.truncated = true;
  }
  return chain;
}

QVector<InstructionFile> nestedInstructions(const QString &ancestorDir, const QString &dir)
{
  QVector<InstructionFile> out;
  const QStringList chain = dirChain(QDir::cleanPath(ancestorDir), dir);
  for (int i = 1; i < chain.size(); ++i) { // strictly below ancestorDir
    for (const InstructionFile &file : candidatesInDir(chain.at(i))) out.append(file);
  }
  return out;
}

QString renderInstructions(const InstructionChain &chain)
{
  if (chain.files.isEmpty()) return {};
  QString out = QStringLiteral(
      "<system-reminder>\nWorkspace instructions loaded from the files below. Follow them "
      "for this project.\n");
  for (const InstructionFile &file : chain.files) {
    out += QStringLiteral("\n--- %1 ---\n%2\n").arg(file.path, escapeInstructionContent(file.content));
  }
  if (!chain.omitted.isEmpty()) {
    out += QStringLiteral("\n(Instructions omitted to fit the context budget: %1)\n")
               .arg(chain.omitted.join(QStringLiteral(", ")));
  }
  if (chain.truncated) {
    out += QStringLiteral("(The most specific instruction file was truncated to fit the "
                          "context budget.)\n");
  }
  out += QStringLiteral("</system-reminder>");
  return out;
}

QString instructionFingerprint(const QString &workspaceRoot)
{
  // Per-round caller: TTL-cache the scan+hash for 15s per workspace.
  static thread_local QHash<QString, QPair<qint64, QString>> cache;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (const auto it = cache.constFind(workspaceRoot);
      it != cache.constEnd() && now - it.value().first < 15000)
    return it.value().second;
  const QString workspace = QDir::cleanPath(workspaceRoot);
  QStringList parts;
  auto statPart = [&parts](const QString &path) {
    const QFileInfo info(path);
    parts.append(QStringLiteral("%1|%2|%3")
                     .arg(QDir::cleanPath(path))
                     .arg(info.exists() ? info.lastModified().toMSecsSinceEpoch() : -1)
                     .arg(info.exists() ? info.size() : -1));
  };
  statPart(QDir(paths::userDataDir()).filePath(QStringLiteral("AGENTS.md")));
  statPart(QDir(QDir::homePath()).filePath(QStringLiteral(".agents/AGENTS.md")));
  statPart(QDir(QDir::homePath()).filePath(QStringLiteral(".lazycoder/AGENTS.md")));
  const QString root = findProjectRoot(workspace);
  for (const QString &dir : dirChain(root, workspace)) {
    for (const QString &name : instructionCandidates()) statPart(QDir(dir).filePath(name));
  }
  for (const QString &name : ruleDirectoryNames()) {
    const QDir rulesDir(QDir(workspace).filePath(name));
    const QStringList entries =
        rulesDir.entryList({QStringLiteral("*.md")}, QDir::Files | QDir::NoSymLinks, QDir::Name);
    for (const QString &entry : entries) statPart(rulesDir.filePath(entry));
    if (entries.isEmpty()) parts.append(name + QStringLiteral("|-"));
  }
  const QString result = QString::fromLatin1(
      QCryptographicHash::hash(parts.join(QLatin1Char('\n')).toUtf8(), QCryptographicHash::Sha1).toHex());
  cache.insert(workspaceRoot, {now, result});
  return result;
}

QString renderInstructionRemoval(const QString &path)
{
  return QStringLiteral(
             "<system-reminder>\nWorkspace instructions from %1 are no longer present; "
             "stop following them.\n</system-reminder>")
      .arg(path);
}

} // namespace lazycoder
