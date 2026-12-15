#include "agent/skills.h"

#include "core/paths.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>

#include <QCryptographicHash>

#include <algorithm>

namespace lazycoder {

namespace {

Skill parseSkillFile(const QString &dirName, const QString &path)
{
  Skill skill;
  skill.name = dirName;
  skill.bodyPath = path;

  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return skill;
  const QStringList lines = QString::fromUtf8(file.readAll().left(65536)).split(QLatin1Char('\n'));

  int index = 0;
  const auto trimmedLine = [&lines](int i) { return lines[i].trimmed(); };
  if (!lines.isEmpty() && trimmedLine(0) == QStringLiteral("---")) {
    index = 1;
    for (; index < lines.size(); ++index) {
      const QString line = trimmedLine(index);
      if (line == QStringLiteral("---")) {
        ++index;
        break;
      }
      const int colon = line.indexOf(QLatin1Char(':'));
      if (colon <= 0) continue;
      const QString key = line.left(colon).trimmed().toLower();
      const QString value = line.mid(colon + 1).trimmed();
      if (key == QStringLiteral("name") && !value.isEmpty()) skill.name = value;
      else if (key == QStringLiteral("description") && !value.isEmpty()) skill.description = value;
    }
  }
  if (skill.description.isEmpty()) {
    for (int i = index; i < lines.size(); ++i) {
      const QString line = trimmedLine(i);
      if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) continue;
      skill.description = line.left(200);
      break;
    }
  }
  return skill;
}

} // namespace

QVector<Skill> discoverSkills(const QString &workspaceRoot)
{
  QVector<Skill> result;
  QSet<QString> seen;
  const QStringList roots{
      workspaceRoot.isEmpty() ? QString() : QDir(workspaceRoot).filePath(QStringLiteral(".lazycoder/skills")),
      QDir(paths::userDataDir()).filePath(QStringLiteral("skills")),
  };
  for (const QString &root : roots) {
    if (root.isEmpty() || !QFileInfo(root).isDir()) continue;
    const QFileInfoList dirs = QDir(root).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &dir : dirs) {
      const QString body = QDir(dir.absoluteFilePath()).filePath(QStringLiteral("SKILL.md"));
      if (!QFileInfo(body).isFile()) continue;
      Skill skill = parseSkillFile(dir.fileName(), body);
      const QString key = skill.name.toLower();
      if (seen.contains(key)) continue;
      seen.insert(key);
      result.append(skill);
    }
  }
  std::sort(result.begin(), result.end(),
            [](const Skill &a, const Skill &b) { return a.name.compare(b.name, Qt::CaseInsensitive) < 0; });
  return result;
}

QString skillsFingerprint(const QString &workspaceRoot)
{
  // Called per tool round; the scan+hash is worthless to repeat within a
  // few seconds (skill edits apply on the next expiry/turn boundary).
  static thread_local QHash<QString, QPair<qint64, QString>> cache;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (const auto it = cache.constFind(workspaceRoot);
      it != cache.constEnd() && now - it.value().first < 15000)
    return it.value().second;
  QStringList parts;
  const QStringList roots{
      workspaceRoot.isEmpty() ? QString() : QDir(workspaceRoot).filePath(QStringLiteral(".lazycoder/skills")),
      QDir(paths::userDataDir()).filePath(QStringLiteral("skills")),
  };
  for (const QString &root : roots) {
    if (root.isEmpty()) continue;
    const QFileInfoList dirs = QDir(root).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &dir : dirs) {
      const QString body = QDir(dir.absoluteFilePath()).filePath(QStringLiteral("SKILL.md"));
      const QFileInfo info(body);
      parts.append(QStringLiteral("%1|%2|%3")
                       .arg(body)
                       .arg(info.exists() ? info.lastModified().toMSecsSinceEpoch() : -1)
                       .arg(info.exists() ? info.size() : -1));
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
  return QString::fromUtf8(file.readAll().left(qMax(0, maxChars))).trimmed();
}

QString skillsPromptSection(const QVector<Skill> &skills)
{
  if (skills.isEmpty()) return {};
  QStringList lines;
  for (const Skill &skill : skills) {
    lines.append(QStringLiteral("- %1: %2").arg(skill.name, skill.description));
  }
  return QStringLiteral("Available skills (load with the skill tool):\n") + lines.join(QLatin1Char('\n'));
}

} // namespace lazycoder
