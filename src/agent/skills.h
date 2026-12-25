#pragma once

#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

namespace lazycoder {

struct Skill {
  QString name;
  QString description;
  QString bodyPath;
  QString folderPath;
  QStringList files; // relative paths inside the skill folder
  QString source;    // "bundled" | "user" | "project"
  bool enabled = true;
  bool retired = false; // .retired marker: hidden from agents, shown in Settings
};

// Skills are discovered from the project (.lazycoder/skills), the user
// directory (userDataDir()/skills, including installed bundled skills).
// Disabled skills are hidden unless includeDisabled is true (Settings UI).
QVector<Skill> discoverSkills(const QString &workspaceRoot, const QStringList &disabled = {},
                              bool includeDisabled = false);
QStringList defaultDisabledSkills();
// Copies bundled resources/skills into userDataDir()/skills. Existing files
// are never overwritten (user edits are preserved). forceReset overwrites.
int installBundledSkills(bool forceReset = false);
// Creates/refreshes the app-owned OpenCode skill folder containing only
// enabled skills, and returns its path (empty when none enabled).
QString syncOpencodeSkillsDir(const QVector<Skill> &skills);
QString skillsFingerprint(const QString &workspaceRoot);
// Default maxChars=0 means the complete body (never cut silently).
QString loadSkillBody(const Skill &skill, int maxChars = 0);
QString skillsPromptSection(const QVector<Skill> &skills);
int skillsPromptTokens(const QVector<Skill> &skills);

} // namespace lazycoder
