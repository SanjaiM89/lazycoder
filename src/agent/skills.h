// Skill discovery (DSH skill package, bounded form): workspace and
// user-level SKILL.md bundles the model can load on demand via the
// `skill` tool. Discovery is directory-based and read-only; bodies are
// loaded on demand and capped.
#pragma once

#include <QString>
#include <QVector>

namespace lazycoder {

struct Skill {
  QString name;
  QString description;
  QString bodyPath; // absolute path to SKILL.md
};

// Scans <workspace>/.lazycoder/skills/<name>/SKILL.md and
// <userDataDir>/skills/<name>/SKILL.md (workspace wins name clashes),
// parses the --- frontmatter (name/description) with heading/dirname
// fallbacks, sorted by name.
QVector<Skill> discoverSkills(const QString &workspaceRoot);

// Full SKILL.md text, capped at maxChars.
QString loadSkillBody(const Skill &skill, int maxChars = 30000);

// One-line-per-skill system-prompt section, empty when no skills exist.
QString skillsPromptSection(const QVector<Skill> &skills);

// Cheap change fingerprint (SKILL.md paths + mtimes + sizes in both
// roots) so callers can cache discovery across rounds.
QString skillsFingerprint(const QString &workspaceRoot);

} // namespace lazycoder
