#include "agent/skills.h"
#include "core/paths.h"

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
      if (out) *out = skill;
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
    // Explicit caps are never silent: a truncation note names the full path.
    const QString capped = loadSkillBody(skill, 100);
    QVERIFY(capped.contains(QStringLiteral("Skill body truncated")));
    QVERIFY(capped.contains(skill.bodyPath));
  }

  void parsesBlockScalarsAndQuotes()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    QDir().mkpath(ws.filePath(QStringLiteral(".lazycoder/skills/block-skill/scripts")));
    QVERIFY(writeFile(ws.filePath(QStringLiteral(".lazycoder/skills/block-skill/SKILL.md")),
                      QStringLiteral("---\nname: block-skill\ndescription: >-\n  folded line one\n  folded line two\n---\nBody\n")));
    QVERIFY(writeFile(ws.filePath(QStringLiteral(".lazycoder/skills/block-skill/scripts/run.py")),
                      QStringLiteral("print('hi')\n")));
    QDir().mkpath(ws.filePath(QStringLiteral(".lazycoder/skills/quoted-skill")));
    QVERIFY(writeFile(ws.filePath(QStringLiteral(".lazycoder/skills/quoted-skill/SKILL.md")),
                      QStringLiteral("---\nname: \"quoted-skill\"\ndescription: \"quoted description\"\n---\nBody\n")));
    QDir().mkpath(ws.filePath(QStringLiteral(".lazycoder/skills/pipe-skill")));
    QVERIFY(writeFile(ws.filePath(QStringLiteral(".lazycoder/skills/pipe-skill/SKILL.md")),
                      QStringLiteral("---\nname: pipe-skill\ndescription: |\n  first line\n  second line\n---\nBody\n")));
    const QVector<Skill> skills = discoverSkills(ws.path());
    Skill s;
    QVERIFY(findSkill(skills, QStringLiteral("block-skill"), &s));
    QCOMPARE(s.description, QStringLiteral("folded line one folded line two"));
    QVERIFY(s.files.contains(QStringLiteral("scripts/run.py")));
    QVERIFY(s.folderPath.endsWith(QStringLiteral("block-skill")));
    QVERIFY(findSkill(skills, QStringLiteral("quoted-skill"), &s));
    QCOMPARE(s.description, QStringLiteral("quoted description"));
    QVERIFY(findSkill(skills, QStringLiteral("pipe-skill"), &s));
    QVERIFY(s.description.contains(QStringLiteral("first line\nsecond line")));
  }

  void fullBodiesAreNotSilentlyCut()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    QDir().mkpath(ws.filePath(QStringLiteral(".lazycoder/skills/long-skill")));
    const QString body = QStringLiteral("---\nname: long-skill\ndescription: long\n---\n")
        + QString(60000, QLatin1Char('x')) + QStringLiteral("TAIL_MARKER");
    QVERIFY(writeFile(ws.filePath(QStringLiteral(".lazycoder/skills/long-skill/SKILL.md")), body));
    const QVector<Skill> skills = discoverSkills(ws.path());
    Skill s;
    QVERIFY(findSkill(skills, QStringLiteral("long-skill"), &s));
    const QString loaded = loadSkillBody(s);
    QVERIFY(loaded.contains(QStringLiteral("TAIL_MARKER")));
    QVERIFY(loaded.size() > 60000);
  }

  void disabledSkillsHiddenAndPromptHasOnlyNamesAndDescriptions()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    QVERIFY(writeFile(ws.filePath(QStringLiteral(".lazycoder/skills/on-skill/SKILL.md")),
                      QStringLiteral("---\nname: on-skill\ndescription: On description\n---\nSECRET_BODY\n")));
    QVERIFY(writeFile(ws.filePath(QStringLiteral(".lazycoder/skills/off-skill/SKILL.md")),
                      QStringLiteral("---\nname: off-skill\ndescription: Off description\n---\nBODY\n")));
    const QVector<Skill> visible = discoverSkills(ws.path(), {QStringLiteral("off-skill")});
    Skill s;
    QVERIFY(findSkill(visible, QStringLiteral("on-skill"), &s));
    QVERIFY(!findSkill(visible, QStringLiteral("off-skill"), &s));
    const QVector<Skill> all = discoverSkills(ws.path(), {QStringLiteral("off-skill")}, true);
    QVERIFY(findSkill(all, QStringLiteral("off-skill"), &s));
    QVERIFY(!s.enabled);
    const QString section = skillsPromptSection(visible);
    QVERIFY(section.contains(QStringLiteral("on-skill")));
    QVERIFY(section.contains(QStringLiteral("On description")));
    QVERIFY(!section.contains(QStringLiteral("SECRET_BODY")));
    QVERIFY(!section.contains(QStringLiteral("off-skill")));
    QVERIFY(section.contains(QStringLiteral("tokens")));
    QVERIFY(skillsPromptTokens(visible) > 0);
    QVERIFY(defaultDisabledSkills().contains(QStringLiteral("claude-api")));
  }

  void bundledInstallerAndOpencodeOverlay()
  {
    QTemporaryDir data;
    QVERIFY(data.isValid());
    qputenv("LAZYCODER_USER_DATA", data.path().toUtf8());
    installBundledSkills();
    const QString root = QDir(data.path()).filePath(QStringLiteral("skills"));
    QVERIFY(QFileInfo::exists(QDir(root).filePath(QStringLiteral("pdf/SKILL.md"))));
    QVERIFY(QFileInfo::exists(QDir(root).filePath(QStringLiteral("pdf/scripts"))));
    // doc-coauthoring has no LICENSE.txt and is kept out of the installer.
    QVERIFY(!QFileInfo::exists(QDir(root).filePath(QStringLiteral("doc-coauthoring"))));
    // User edits survive a re-install/update.
    const QString pdf = QDir(root).filePath(QStringLiteral("pdf/SKILL.md"));
    QFile edited(pdf);
    QVERIFY(edited.open(QIODevice::WriteOnly));
    edited.write("USER_EDITED_CONTENT");
    edited.close();
    installBundledSkills();
    QFile check(pdf);
    QVERIFY(check.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromUtf8(check.readAll()), QStringLiteral("USER_EDITED_CONTENT"));
    check.close();
    const QVector<Skill> skills = discoverSkills(QString(), defaultDisabledSkills());
    QVERIFY(findSkill(skills, QStringLiteral("pdf"), nullptr));
    QVERIFY(!findSkill(skills, QStringLiteral("claude-api"), nullptr)); // off by default
    QVERIFY(findSkill(skills, QStringLiteral("pdf"), nullptr));
    QVERIFY(skills.size() >= 14);
    const QString overlay = syncOpencodeSkillsDir(skills);
    QVERIFY(!overlay.isEmpty());
    QVERIFY(QFileInfo::exists(QDir(overlay).filePath(QStringLiteral("pdf/SKILL.md"))));
    QVERIFY(!QFileInfo::exists(QDir(overlay).filePath(QStringLiteral("claude-api"))));
  }

  void retiredMarkerHidesSkillAndIsExcludedFromOverlay()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    const QString dir = ws.filePath(QStringLiteral(".lazycoder/skills/retired-demo"));
    QVERIFY(QDir().mkpath(dir));
    QVERIFY(writeFile(dir + QStringLiteral("/SKILL.md"),
                      QStringLiteral("---\nname: retired-demo\ndescription: Retired demo\n---\nBody\n")));
    QVERIFY(writeFile(dir + QStringLiteral("/.retired"), QStringLiteral("1")));

    // Retired skills are hidden from discovery by default.
    QVERIFY(discoverSkills(ws.path()).isEmpty());
    const QVector<Skill> all = discoverSkills(ws.path(), {}, true);
    QCOMPARE(all.size(), 1);
    QVERIFY(all.first().retired);
    QVERIFY(!all.first().enabled);
    QVERIFY(!all.first().files.contains(QStringLiteral(".retired")));

    // ...and never appear in the OpenCode overlay.
    const QString overlay = syncOpencodeSkillsDir(all);
    QVERIFY(overlay.isEmpty());
    QVERIFY(!QFileInfo::exists(
        QDir(paths::userDataDir()).filePath(QStringLiteral("opencode-skills/retired-demo"))));

    // Removing the marker restores the skill.
    QVERIFY(QFile::remove(dir + QStringLiteral("/.retired")));
    const QVector<Skill> restored = discoverSkills(ws.path());
    QCOMPARE(restored.size(), 1);
    QVERIFY(!restored.first().retired);
    QVERIFY(restored.first().enabled);
    const QString restoredOverlay = syncOpencodeSkillsDir(restored);
    QVERIFY(!restoredOverlay.isEmpty());
    QVERIFY(QFileInfo::exists(
        QDir(restoredOverlay).filePath(QStringLiteral("retired-demo/SKILL.md"))));
  }

  void bundledResetClearsRetiredMarker()
  {
    QTemporaryDir data;
    QVERIFY(data.isValid());
    qputenv("LAZYCODER_USER_DATA", data.path().toUtf8());
    installBundledSkills();
    const QString marker = QDir(data.path()).filePath(QStringLiteral("skills/pdf/.retired"));
    QVERIFY(writeFile(marker, QStringLiteral("1")));
    QVERIFY(QFileInfo::exists(marker));
    // A normal re-install keeps user state (including retirement)...
    installBundledSkills(false);
    QVERIFY(QFileInfo::exists(marker));
    // ...while an explicit reset clears bundled retirement markers.
    installBundledSkills(true);
    QVERIFY(!QFileInfo::exists(marker));
    QVERIFY(findSkill(discoverSkills(QString(), defaultDisabledSkills()),
                      QStringLiteral("pdf"), nullptr));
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
