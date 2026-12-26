#include "agent/skills.h"

#include "core/paths.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

namespace lazycoder {

namespace {

const QStringList kDefaultDisabled{
    QStringLiteral("academy-guide"), QStringLiteral("brand-guidelines"),
    QStringLiteral("claude-api"), QStringLiteral("discernment-nudge")};
const QStringList kBundledExcluded{QStringLiteral("doc-coauthoring")};
const QStringList kBundledNames{
    QStringLiteral("academy-guide"), QStringLiteral("algorithmic-art"),
    QStringLiteral("brand-guidelines"), QStringLiteral("canvas-design"),
    QStringLiteral("claude-api"), QStringLiteral("discernment-nudge"),
    QStringLiteral("doc-coauthoring"), QStringLiteral("docx"),
    QStringLiteral("frontend-design"), QStringLiteral("internal-comms"),
    QStringLiteral("mcp-builder"), QStringLiteral("pdf"), QStringLiteral("pptx"),
    QStringLiteral("skill-creator"), QStringLiteral("slack-gif-creator"),
    QStringLiteral("theme-factory"), QStringLiteral("web-artifacts-builder"),
    QStringLiteral("webapp-testing"), QStringLiteral("xlsx")};

QString stripQuotes(QString value)
{
  value = value.trimmed();
  if (value.size() >= 2) {
    const QChar first = value.front();
    const QChar last = value.back();
    if ((first == QLatin1Char('"') && last == QLatin1Char('"'))
        || (first == QLatin1Char('\'') && last == QLatin1Char('\''))) {
      value = value.mid(1, value.size() - 2);
      if (first == QLatin1Char('"')) {
        value.replace(QStringLiteral("\\n"), QStringLiteral("\n"));
        value.replace(QStringLiteral("\\\""), QStringLiteral("\""));
        value.replace(QStringLiteral("\\\\"), QStringLiteral("\\"));
      }
    }
  }
  return value.trimmed();
}

void collectFiles(const QString &folder, QStringList *out, const QString &prefix = {})
{
  const QFileInfoList entries = QDir(folder).entryInfoList(
      QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  for (const QFileInfo &entry : entries) {
    if (entry.fileName() == QStringLiteral(".retired")) continue;
    const QString rel = prefix.isEmpty() ? entry.fileName() : prefix + QLatin1Char('/') + entry.fileName();
    if (entry.isDir()) {
      collectFiles(entry.absoluteFilePath(), out, rel);
    } else {
      out->append(rel);
    }
  }
}

Skill parseSkillFile(const QString &dirName, const QString &path, const QString &source)
{
  Skill skill;
  skill.name = dirName;
  skill.bodyPath = path;
  skill.folderPath = QFileInfo(path).absolutePath();
  skill.source = source;
  skill.retired = QFileInfo(QDir(skill.folderPath).filePath(QStringLiteral(".retired"))).exists();
  collectFiles(skill.folderPath, &skill.files);

  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return skill;
  const QString all = QString::fromUtf8(file.readAll());
  const QStringList lines = all.split(QLatin1Char('\n'));
  int index = 0;
  bool inFrontmatter = false;
  if (!lines.isEmpty() && lines.first().trimmed() == QStringLiteral("---")) {
    inFrontmatter = true;
    index = 1;
  }
  while (inFrontmatter && index < lines.size()) {
    const QString raw = lines.at(index);
    const QString line = raw.trimmed();
    if (line == QStringLiteral("---")) { ++index; break; }
    const int colon = line.indexOf(QLatin1Char(':'));
    if (colon <= 0) { ++index; continue; }
    const QString key = line.left(colon).trimmed().toLower();
    QString value = line.mid(colon + 1).trimmed();
    const bool blockScalar = value.startsWith(QLatin1Char('>')) || value.startsWith(QLatin1Char('|'));
    if (blockScalar) {
      const bool folded = value.startsWith(QLatin1Char('>'));
      const bool stripTrailing = value.contains(QLatin1Char('-'));
      QStringList block;
      ++index;
      while (index < lines.size()) {
        const QString nextRaw = lines.at(index);
        const QString nextTrim = nextRaw.trimmed();
        if (nextTrim == QStringLiteral("---")) break;
        const bool indented = !nextRaw.isEmpty()
            && (nextRaw.startsWith(QLatin1Char(' ')) || nextRaw.startsWith(QLatin1Char('\t')));
        if (!nextTrim.isEmpty() && !indented) break;
        block.append(nextTrim);
        ++index;
      }
      while (!block.isEmpty() && block.last().isEmpty()) block.removeLast();
      value = folded ? block.join(QLatin1Char(' ')) : block.join(QLatin1Char('\n'));
      if (!stripTrailing && !value.isEmpty()) value += QLatin1Char('\n');
      value = value.trimmed();
    } else {
      value = stripQuotes(value);
      ++index;
    }
    if (key == QStringLiteral("name") && !value.isEmpty()) skill.name = value;
    else if (key == QStringLiteral("description") && !value.isEmpty()) skill.description = value;
  }
  if (skill.description.isEmpty()) {
    for (int i = index; i < lines.size(); ++i) {
      const QString line = lines.at(i).trimmed();
      if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) continue;
      skill.description = line.left(240);
      break;
    }
  }
  return skill;
}

QStringList rootsFor(const QString &workspaceRoot)
{
  QStringList roots;
  if (!workspaceRoot.isEmpty()) roots << QDir(workspaceRoot).filePath(QStringLiteral(".lazycoder/skills"));
  roots << QDir(paths::userDataDir()).filePath(QStringLiteral("skills"));
  return roots;
}

} // namespace

QStringList defaultDisabledSkills() { return kDefaultDisabled; }

QVector<Skill> discoverSkills(const QString &workspaceRoot, const QStringList &disabled,
                              bool includeDisabled)
{
  QVector<Skill> result;
  QSet<QString> seen;
  QSet<QString> disabledSet;
  for (const QString &name : disabled) disabledSet.insert(name.trimmed().toLower());
  const QStringList roots = rootsFor(workspaceRoot);
  for (int r = 0; r < roots.size(); ++r) {
    const QString &root = roots.at(r);
    if (root.isEmpty() || !QFileInfo(root).isDir()) continue;
    const QString source = (r == 0 && !workspaceRoot.isEmpty()) ? QStringLiteral("project")
                                                                 : QStringLiteral("user");
    const QFileInfoList dirs = QDir(root).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &dir : dirs) {
      const QString body = QDir(dir.absoluteFilePath()).filePath(QStringLiteral("SKILL.md"));
      if (!QFileInfo(body).isFile()) continue;
      Skill skill = parseSkillFile(dir.fileName(), body, source);
      if (skill.source != QStringLiteral("project")
          && kBundledNames.contains(skill.name, Qt::CaseInsensitive))
        skill.source = QStringLiteral("bundled");
      const QString key = skill.name.toLower();
      if (seen.contains(key)) continue;
      seen.insert(key);
      skill.enabled = !skill.retired && !disabledSet.contains(key);
      if (!skill.enabled && !includeDisabled) continue;
      result.append(skill);
    }
  }
  std::sort(result.begin(), result.end(), [](const Skill &a, const Skill &b) {
    return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
  });
  return result;
}

int installBundledSkills(bool forceReset)
{
  const QString targetRoot = QDir(paths::userDataDir()).filePath(QStringLiteral("skills"));
  QDir().mkpath(targetRoot);
  int copied = 0;
  const QString sourceRoot = QStringLiteral(":/resources/skills");
  QDirIterator it(sourceRoot, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot,
                  QDirIterator::Subdirectories);
  while (it.hasNext()) {
    it.next();
    const QString path = it.filePath();
    if (it.fileInfo().isDir()) continue;
    const QString rel = path.mid(sourceRoot.size() + 1);
    const QString skillName = rel.section(QLatin1Char('/'), 0, 0);
    if (skillName.isEmpty() || kBundledExcluded.contains(skillName)) continue;
    const QString dest = QDir(targetRoot).filePath(rel);
    QDir().mkpath(QFileInfo(dest).absolutePath());
    // Bundled requirement metadata is refreshed on update so existing user
    // installs pick up new/renamed dependencies. User-edited skill files
    // (including SKILL.md) stay untouched unless forceReset is used.
    const bool metadataSidecar = QFileInfo(rel).fileName() == QStringLiteral("requirements.json");
    if (QFileInfo::exists(dest) && !forceReset && !metadataSidecar) continue;
    QFile in(path);
    if (!in.open(QIODevice::ReadOnly)) continue;
    const QByteArray data = in.readAll();
    if (metadataSidecar && !forceReset && QFileInfo::exists(dest)) {
      QFile existing(dest);
      if (existing.open(QIODevice::ReadOnly) && existing.readAll() == data) continue;
    }
    QFile out(dest);
    if (out.open(QIODevice::WriteOnly)) {
      out.write(data);
      out.close();
      const bool executable = rel.contains(QStringLiteral("scripts/"))
          || rel.endsWith(QStringLiteral(".sh")) || rel.endsWith(QStringLiteral(".py"))
          || rel.endsWith(QStringLiteral(".js"));
      if (executable)
        QFile::setPermissions(dest, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
      ++copied;
    }
  }
  if (forceReset) {
    for (const QString &name : kBundledNames)
      QFile::remove(QDir(targetRoot).filePath(name + QStringLiteral("/.retired")));
  }
  return copied;
}

QString syncOpencodeSkillsDir(const QVector<Skill> &skills)
{
  const QString overlay = QDir(paths::userDataDir()).filePath(QStringLiteral("opencode-skills"));
  QDir dir(overlay);
  if (dir.exists()) dir.removeRecursively();
  QDir().mkpath(overlay);
  int count = 0;
  for (const Skill &skill : skills) {
    if (!skill.enabled || skill.retired || skill.folderPath.isEmpty()) continue;
    const QString link = QDir(overlay).filePath(skill.name);
    if (QFile::link(skill.folderPath, link)) { ++count; continue; }
    // Fallback: copy the folder tree when symlinks are unavailable.
    QDirIterator it(skill.folderPath, QDir::Files, QDirIterator::Subdirectories);
    const QString destRoot = link;
    while (it.hasNext()) {
      it.next();
      const QString rel = it.filePath().mid(skill.folderPath.size() + 1);
      const QString dest = QDir(destRoot).filePath(rel);
      QDir().mkpath(QFileInfo(dest).absolutePath());
      QFile::copy(it.filePath(), dest);
    }
    ++count;
  }
  return count > 0 ? overlay : QString();
}

QString skillsFingerprint(const QString &workspaceRoot)
{
  static thread_local QHash<QString, QPair<qint64, QString>> cache;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (const auto it = cache.constFind(workspaceRoot);
      it != cache.constEnd() && now - it.value().first < 15000)
    return it.value().second;
  QStringList parts;
  for (const QString &root : rootsFor(workspaceRoot)) {
    if (root.isEmpty()) continue;
    const QFileInfoList dirs = QDir(root).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &dir : dirs) {
      const QString body = QDir(dir.absoluteFilePath()).filePath(QStringLiteral("SKILL.md"));
      const QFileInfo info(body);
      const QFileInfo retired(QDir(dir.absoluteFilePath()).filePath(QStringLiteral(".retired")));
      parts.append(QStringLiteral("%1|%2|%3|%4")
                       .arg(body)
                       .arg(info.exists() ? info.lastModified().toMSecsSinceEpoch() : -1)
                       .arg(info.exists() ? info.size() : -1)
                       .arg(retired.exists() ? retired.lastModified().toMSecsSinceEpoch() : -1));
    }
    if (dirs.isEmpty()) parts.append(root + QStringLiteral("|-"));
  }
  const QString result = QString::fromLatin1(
      QCryptographicHash::hash(parts.join(QLatin1Char('\n')).toUtf8(), QCryptographicHash::Sha1).toHex());
  cache.insert(workspaceRoot, {now, result});
  return result;
}

QString loadSkillBody(const Skill &skill, int maxChars)
{
  QFile file(skill.bodyPath);
  if (!file.open(QIODevice::ReadOnly)) return {};
  const QByteArray all = file.readAll();
  if (maxChars <= 0) return QString::fromUtf8(all).trimmed();
  const QString text = QString::fromUtf8(all);
  if (text.size() <= maxChars) return text.trimmed();
  return text.left(maxChars).trimmed()
      + QStringLiteral("\n\n[Skill body truncated: %1 of %2 characters shown. Read %3 for the rest.]")
            .arg(maxChars).arg(text.size()).arg(skill.bodyPath);
}

QString skillsPromptSection(const QVector<Skill> &skills)
{
  if (skills.isEmpty()) return {};
  QStringList lines;
  for (const Skill &skill : skills) {
    if (!skill.enabled) continue;
    lines.append(QStringLiteral("- %1: %2").arg(skill.name, skill.description));
  }
  if (lines.isEmpty()) return {};
  const QString section = QStringLiteral("Available skills (load with the skill tool; ~%1 tokens):\n")
                              .arg(skillsPromptTokens(skills)) + lines.join(QLatin1Char('\n'));
  return section;
}

int skillsPromptTokens(const QVector<Skill> &skills)
{
  int chars = 0;
  for (const Skill &skill : skills) {
    if (!skill.enabled) continue;
    chars += skill.name.size() + skill.description.size() + 4;
  }
  return (chars + 3) / 4;
}

} // namespace lazycoder
