#pragma once

#include "agent/skills.h"

#include <QHash>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

namespace lazycoder {

// Structured description of one capability a skill needs. Requirements come
// from a per-skill requirements.json sidecar; user skills without one fall
// back to a conservative scan of requirements.txt / package.json / scripts.
struct SkillRequirement {
  enum class Kind { SystemTool, PythonPackage, NodePackage, Browser };
  Kind kind = Kind::SystemTool;
  QString id;          // canonical capability id or package name
  QString label;       // human-readable name shown in Settings
  QString importName;  // Python import name / Node package name / browser name
  QStringList commands; // executable names for SystemTool
  bool optional = false;
};

struct SkillRequirementStatus {
  SkillRequirement requirement;
  bool satisfied = false;
  QString detail;
};

struct SkillRequirementReport {
  QString skillName;
  QString folderPath;
  QVector<SkillRequirementStatus> statuses;
  bool fromMetadata = false;

  bool hasRequirements() const { return !statuses.isEmpty(); }
  QStringList missingRequiredLabels() const;
  QStringList missingOptionalLabels() const;
  QVector<SkillRequirementStatus> missing(bool includeOptional = false) const;
};

struct SkillRequirements {
  QString skillName;
  QVector<SkillRequirement> requirements;
  bool fromMetadata = false;
};

struct SkillInstallPlan {
  QString packageManager;
  QStringList systemPackages;
  QStringList systemLabels;
  QStringList unmanagedSystem; // tools with no automatic package mapping
  QStringList pythonPackages;
  QStringList nodePackages;
  QStringList browsers;

  bool isEmpty() const;
  QStringList summaryLines() const;
  QString manualCommands() const;
};

struct SkillRequirementInstallResult {
  bool ok = false;
  QString message;
  QString log;
};

// App-owned runtime paths/environment (Python venv + shared npm modules).
QString skillRuntimePython();
bool skillRuntimeReady();
bool ensureSkillPythonRuntime(QString *error = nullptr);
void applySkillRuntimeEnvironment(QProcessEnvironment *env);
QProcessEnvironment skillRuntimeEnvironment();

// Load declared requirements for one skill (metadata or conservative fallback).
SkillRequirements loadSkillRequirements(const Skill &skill);

// Check all requirements in batch (one Python probe, one Node probe) so the
// Settings UI never spawns a process per row/module on the UI thread.
QVector<SkillRequirementReport> checkSkillRequirements(const QVector<Skill> &skills);

// Build an install plan for the unsatisfied requirements in these reports.
// Missing optional requirements are only included when includeOptional is true.
SkillInstallPlan buildInstallPlan(const QVector<SkillRequirementReport> &reports,
                                  bool includeOptional = false);

// Install a plan: distro packages (with elevation), Python packages into the
// managed venv, Node packages into the managed Node directory, and Playwright
// browsers. Blocking; call from a worker thread.
SkillRequirementInstallResult installSkillRequirements(
    const SkillInstallPlan &plan,
    const std::function<void(const QString &)> &progress = {});

} // namespace lazycoder
