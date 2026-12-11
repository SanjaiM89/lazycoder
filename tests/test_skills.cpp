#include "agent/skills.h"

#include <QtTest>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

using namespace lazycoder;

namespace {

bool writeFile(const QString &path, const QString &content)
{
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly)) return false;
  file.write(content.toUtf8());
  return true;
}

bool findSkill(const QVector<Skill> &skills, const QString &name, Skill *out)
{
  for (const Skill &skill : skills) {
    if (skill.name == name) {
      *out = skill;
      return true;
    }
  }
  return false;
}

} // namespace

class TestSkills : public QObject {
  Q_OBJECT
  QTemporaryDir userDir_;

private slots:
  void init()
  {
    // Isolate the user-skills root from the developer machine's real dir.
    QVERIFY(userDir_.isValid());
    qputenv("LAZYCODER_USER_DATA", userDir_.path().toUtf8());
  }

  void discoversFrontmatterSkill()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    QVERIFY(writeFile(ws.filePath(QStringLiteral(".lazycoder/skills/code-review/SKILL.md")),
                      QStringLiteral("---\n"
                                     "name: code-review\n"
                                     "description: Reviews diffs for bugs\n"
                                     "---\n"
                                     "# Code Review\n"
                                     "Check every diff carefully.\n")));

    Skill skill;
    QVERIFY(findSkill(discoverSkills(ws.path()), QStringLiteral("code-review"), &skill));
    QCOMPARE(skill.description, QStringLiteral("Reviews diffs for bugs"));
    QVERIFY(loadSkillBody(skill).contains(QStringLiteral("Check every diff carefully.")));
  }

  void fallsBackToDirNameAndFirstProseLine()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    QVERIFY(writeFile(ws.filePath(QStringLiteral(".lazycoder/skills/plain-skill/SKILL.md")),
                      QStringLiteral("# Plain Skill\n"
                                     "Does plain things well.\n"
                                     "More body here.\n")));
    // A directory without SKILL.md is not a skill.
    QVERIFY(QDir().mkpath(ws.filePath(QStringLiteral(".lazycoder/skills/not-a-skill"))));

    const QVector<Skill> skills = discoverSkills(ws.path());
    Skill skill;
    QVERIFY(findSkill(skills, QStringLiteral("plain-skill"), &skill));
    QCOMPARE(skill.description, QStringLiteral("Does plain things well."));
    QVERIFY(!findSkill(skills, QStringLiteral("not-a-skill"), &skill));
  }

  void loadSkillBodyCapsLength()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    Skill skill;
    skill.name = QStringLiteral("big");
    skill.bodyPath = ws.filePath(QStringLiteral("big.md"));
    QVERIFY(writeFile(skill.bodyPath, QString(5000, QLatin1Char('x'))));
    QCOMPARE(loadSkillBody(skill, 100).size(), 100);
  }

  void emptyWorkspaceDiscoversNothing()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    QVERIFY(discoverSkills(ws.path()).isEmpty());
    QVERIFY(skillsPromptSection({}).isEmpty());
  }
};

QTEST_MAIN(TestSkills)
#include "test_skills.moc"
