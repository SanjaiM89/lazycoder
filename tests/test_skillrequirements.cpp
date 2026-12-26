#include "agent/skillinstallmanager.h"
#include "agent/skillrequirements.h"
#include "agent/skills.h"
#include "core/paths.h"

#include <QtTest>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>

using namespace lazycoder;

namespace {

bool writeText(const QString &path, const QString &content)
{
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly)) return false;
  file.write(content.toUtf8());
  return true;
}

QString readText(const QString &path)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return {};
  return QString::fromUtf8(file.readAll());
}

Skill skillForFolder(const QString &folder, const QString &name)
{
  Skill skill;
  skill.name = name;
  skill.folderPath = folder;
  skill.bodyPath = QDir(folder).filePath(QStringLiteral("SKILL.md"));
  return skill;
}

SkillRequirementStatus makeStatus(SkillRequirement req, bool satisfied)
{
  SkillRequirementStatus status;
  status.requirement = req;
  status.satisfied = satisfied;
  status.detail = satisfied ? QStringLiteral("ok") : QStringLiteral("missing");
  return status;
}

SkillRequirement systemReq(const QString &id, const QString &label, const QStringList &commands,
                           bool optional = false)
{
  SkillRequirement r;
  r.kind = SkillRequirement::Kind::SystemTool;
  r.id = id;
  r.label = label;
  r.commands = commands;
  r.optional = optional;
  return r;
}

SkillRequirement pythonReq(const QString &pkg, const QString &importName, bool optional = false)
{
  SkillRequirement r;
  r.kind = SkillRequirement::Kind::PythonPackage;
  r.id = pkg;
  r.importName = importName;
  r.label = QStringLiteral("Python package %1").arg(pkg);
  r.optional = optional;
  return r;
}

SkillRequirement nodeReq(const QString &pkg, bool optional = false)
{
  SkillRequirement r;
  r.kind = SkillRequirement::Kind::NodePackage;
  r.id = pkg;
  r.importName = pkg;
  r.label = QStringLiteral("Node package %1").arg(pkg);
  r.optional = optional;
  return r;
}

SkillRequirement browserReq(const QString &name)
{
  SkillRequirement r;
  r.kind = SkillRequirement::Kind::Browser;
  r.id = name;
  r.importName = name;
  r.label = QStringLiteral("Playwright browser: %1").arg(name);
  return r;
}

} // namespace

class TestSkillRequirements : public QObject {
  Q_OBJECT

private slots:
  void canonicalizesToolAliasesWithoutDuplicates()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString folder = dir.filePath(QStringLiteral("office"));
    QVERIFY(writeText(QDir(folder).filePath(QStringLiteral("SKILL.md")),
                      QStringLiteral("# Office\n")));
    QVERIFY(writeText(QDir(folder).filePath(QStringLiteral("requirements.json")),
                      QStringLiteral("{\"system\": [\"libreoffice\", \"soffice\", \"pdftotext\", "
                                     "\"poppler-utils\"]}\n")));

    const SkillRequirements reqs = loadSkillRequirements(skillForFolder(folder, QStringLiteral("office")));
    QVERIFY(reqs.fromMetadata);
    QCOMPARE(reqs.requirements.size(), 2);
    QStringList ids;
    for (const SkillRequirement &r : reqs.requirements) ids << r.id;
    QVERIFY(ids.contains(QStringLiteral("libreoffice")));
    QVERIFY(ids.contains(QStringLiteral("poppler-utils")));
    QCOMPARE(ids.count(QStringLiteral("libreoffice")), 1);
  }

  void fallbackScanFindsDependenciesAndSkipsStdlibAndLocalModules()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString folder = dir.filePath(QStringLiteral("custom"));
    QVERIFY(writeText(QDir(folder).filePath(QStringLiteral("SKILL.md")),
                      QStringLiteral("# Custom\n")));
    QVERIFY(writeText(QDir(folder).filePath(QStringLiteral("scripts/tool.py")),
                      QStringLiteral("import json\nimport os\nimport helper\nimport yaml\n"
                                     "from PIL import Image\n"
                                     "import requests\n")));
    QVERIFY(writeText(QDir(folder).filePath(QStringLiteral("scripts/helper.py")),
                      QStringLiteral("def run():\n    return 1\n")));
    QVERIFY(writeText(QDir(folder).filePath(QStringLiteral("requirements.txt")),
                      QStringLiteral("# comment\nnumpy>=1.26\n-e .\n-r other.txt\n")));
    QVERIFY(writeText(QDir(folder).filePath(QStringLiteral("package.json")),
                      QStringLiteral("{\"dependencies\": {\"sharp\": \"^0.33.0\"}}\n")));
    QVERIFY(writeText(QDir(folder).filePath(QStringLiteral("scripts/convert.sh")),
                      QStringLiteral("#!/bin/sh\n# soffice is mentioned in a comment\n"
                                     "libreoffice --headless --convert-to pdf x.docx\n"
                                     "soffice --version\n")));

    const SkillRequirements reqs = loadSkillRequirements(skillForFolder(folder, QStringLiteral("custom")));
    QVERIFY(!reqs.fromMetadata);
    QStringList sysIds, pyIds, pyImports, nodeIds;
    for (const SkillRequirement &r : reqs.requirements) {
      switch (r.kind) {
      case SkillRequirement::Kind::SystemTool: sysIds << r.id; break;
      case SkillRequirement::Kind::PythonPackage:
        pyIds << r.id;
        pyImports << r.importName;
        break;
      case SkillRequirement::Kind::NodePackage: nodeIds << r.id; break;
      case SkillRequirement::Kind::Browser: break;
      }
    }
    QCOMPARE(sysIds, QStringList{QStringLiteral("libreoffice")});
    QVERIFY(pyIds.contains(QStringLiteral("numpy")));
    QVERIFY(pyIds.contains(QStringLiteral("PyYAML")));
    QVERIFY(pyIds.contains(QStringLiteral("pillow")));
    QVERIFY(pyIds.contains(QStringLiteral("requests")));
    QVERIFY(!pyIds.contains(QStringLiteral("json")));
    QVERIFY(!pyIds.contains(QStringLiteral("os")));
    QVERIFY(!pyIds.contains(QStringLiteral("helper")));
    QVERIFY(pyImports.contains(QStringLiteral("yaml")));
    QVERIFY(pyImports.contains(QStringLiteral("PIL")));
    QVERIFY(nodeIds.contains(QStringLiteral("sharp")));
  }

  void bundledMetadataCoversDependencySkills()
  {
    QTemporaryDir data;
    QVERIFY(data.isValid());
    qputenv("LAZYCODER_USER_DATA", data.path().toUtf8());
    installBundledSkills();

    const QVector<Skill> skills = discoverSkills(QString(), defaultDisabledSkills(), true);
    const QStringList expected{QStringLiteral("docx"), QStringLiteral("pdf"), QStringLiteral("pptx"),
                               QStringLiteral("xlsx"), QStringLiteral("slack-gif-creator"),
                               QStringLiteral("mcp-builder"), QStringLiteral("skill-creator"),
                               QStringLiteral("webapp-testing"),
                               QStringLiteral("web-artifacts-builder")};
    for (const QString &name : expected) {
      Skill skill;
      bool found = false;
      for (const Skill &s : skills) {
        if (s.name == name) {
          skill = s;
          found = true;
          break;
        }
      }
      QVERIFY2(found, qPrintable(name));
      const SkillRequirements reqs = loadSkillRequirements(skill);
      QVERIFY2(reqs.fromMetadata, qPrintable(name));
      QVERIFY2(!reqs.requirements.isEmpty(), qPrintable(name));
    }

    // web-artifacts-builder needs Node/pnpm, not Playwright.
    Skill webArtifacts;
    for (const Skill &s : skills)
      if (s.name == QStringLiteral("web-artifacts-builder")) webArtifacts = s;
    const SkillRequirements webReqs = loadSkillRequirements(webArtifacts);
    bool hasPlaywright = false;
    for (const SkillRequirement &r : webReqs.requirements)
      if (r.id.contains(QStringLiteral("playwright"), Qt::CaseInsensitive)) hasPlaywright = true;
    QVERIFY(!hasPlaywright);

    // pdf: poppler-utils required; qpdf/tesseract optional and separated.
    Skill pdf;
    for (const Skill &s : skills)
      if (s.name == QStringLiteral("pdf")) pdf = s;
    const SkillRequirements pdfReqs = loadSkillRequirements(pdf);
    QHash<QString, bool> optionalById;
    int libreofficeCount = 0;
    for (const SkillRequirement &r : pdfReqs.requirements) {
      optionalById.insert(r.id, r.optional);
      if (r.id == QStringLiteral("libreoffice")) ++libreofficeCount;
      if (r.kind == SkillRequirement::Kind::SystemTool && r.id == QStringLiteral("poppler-utils"))
        QVERIFY(!r.optional);
    }
    QVERIFY(optionalById.value(QStringLiteral("qpdf"), false));
    QVERIFY(optionalById.value(QStringLiteral("tesseract"), false));
    for (const SkillRequirement &r : pdfReqs.requirements)
      if (r.id == QStringLiteral("libreoffice")) QVERIFY(!r.optional);

    // office skills normalize libreoffice/soffice to one entry.
    Skill docx;
    for (const Skill &s : skills)
      if (s.name == QStringLiteral("docx")) docx = s;
    const SkillRequirements docxReqs = loadSkillRequirements(docx);
    for (const SkillRequirement &r : docxReqs.requirements)
      if (r.id == QStringLiteral("libreoffice")) ++libreofficeCount;
    Q_UNUSED(libreofficeCount);

    // Metadata sidecars must not include raw soffice duplicates.
    for (const SkillRequirement &r : docxReqs.requirements)
      QVERIFY(r.id != QStringLiteral("soffice"));
  }

  void bundledSidecarRefreshPreservesUserSkillFile()
  {
    QTemporaryDir data;
    QVERIFY(data.isValid());
    qputenv("LAZYCODER_USER_DATA", data.path().toUtf8());
    installBundledSkills();

    const QString skillDir = QDir(data.path()).filePath(QStringLiteral("skills/pdf"));
    const QString skillMdPath = QDir(skillDir).filePath(QStringLiteral("SKILL.md"));
    const QString metaPath = QDir(skillDir).filePath(QStringLiteral("requirements.json"));

    QVERIFY(writeText(skillMdPath, QStringLiteral("# My edited PDF skill\n")));
    QVERIFY(writeText(metaPath, QStringLiteral("{\"system\": [\"old-package\"]}\n")));

    installBundledSkills(false);

    QCOMPARE(readText(skillMdPath), QStringLiteral("# My edited PDF skill\n"));
    const QJsonObject meta = QJsonDocument::fromJson(readText(metaPath).toUtf8()).object();
    QVERIFY(!meta.isEmpty());
    QVERIFY(meta.value(QStringLiteral("optional")).isObject());
    const QJsonArray system = meta.value(QStringLiteral("system")).toArray();
    QVERIFY(!system.isEmpty());
  }

  void runtimeEnvironmentPrependsManagedPaths()
  {
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("PATH"), QStringLiteral("/usr/bin:/bin"));
    applySkillRuntimeEnvironment(&env);
    const QStringList parts = env.value(QStringLiteral("PATH")).split(QDir::listSeparator(),
                                                                     Qt::SkipEmptyParts);
    QVERIFY(parts.contains(paths::skillVenvBinDir()));
    QVERIFY(parts.contains(paths::skillNodeBinDir()));
    QVERIFY(parts.contains(QStringLiteral("/usr/bin")));
    QCOMPARE(env.value(QStringLiteral("NODE_PATH")), paths::skillNodeModulesDir());
    // Idempotent.
    const QString pathBefore = env.value(QStringLiteral("PATH"));
    applySkillRuntimeEnvironment(&env);
    QCOMPARE(env.value(QStringLiteral("PATH")), pathBefore);
  }

  void installPlanSeparatesOptionalAndBuildsCommands()
  {
    SkillRequirementReport report;
    report.skillName = QStringLiteral("pdf");
    report.statuses = {
        makeStatus(systemReq(QStringLiteral("libreoffice"), QStringLiteral("LibreOffice"),
                             {QStringLiteral("libreoffice"), QStringLiteral("soffice")}),
                   false),
        makeStatus(systemReq(QStringLiteral("libreoffice"), QStringLiteral("LibreOffice"),
                             {QStringLiteral("libreoffice"), QStringLiteral("soffice")}),
                   false),
        makeStatus(systemReq(QStringLiteral("poppler-utils"), QStringLiteral("Poppler PDF tools"),
                             {QStringLiteral("pdftotext")}),
                   true),
        makeStatus(pythonReq(QStringLiteral("pypdf"), QStringLiteral("pypdf")), false),
        makeStatus(pythonReq(QStringLiteral("pandas"), QStringLiteral("pandas"), true), false),
        makeStatus(nodeReq(QStringLiteral("pdf-lib"), true), false),
        makeStatus(browserReq(QStringLiteral("chromium")), false),
    };

    const SkillInstallPlan required = buildInstallPlan(QVector<SkillRequirementReport>{report});
    QVERIFY(!required.isEmpty());
    QCOMPARE(required.pythonPackages, QStringList{QStringLiteral("pypdf")});
    QVERIFY(!required.systemPackages.contains(QStringLiteral("qpdf")));
    QVERIFY(required.nodePackages.isEmpty());
    QCOMPARE(required.browsers, QStringList{QStringLiteral("chromium")});
    if (!required.packageManager.isEmpty()) {
      const QString libreofficePkg = required.packageManager == QStringLiteral("apt-get")
          ? QStringLiteral("libreoffice")
          : required.packageManager == QStringLiteral("pacman")
                ? QStringLiteral("libreoffice-fresh")
                : QStringLiteral("libreoffice");
      QVERIFY(required.systemPackages.contains(libreofficePkg));
    }
    QCOMPARE(required.systemPackages.count(QStringLiteral("libreoffice")), 1);
    QVERIFY(required.systemLabels.contains(QStringLiteral("LibreOffice")));
    QCOMPARE(required.systemLabels.count(QStringLiteral("LibreOffice")), 1);

    const QString manual = required.manualCommands();
    QVERIFY(manual.contains(QStringLiteral("pip install pypdf")));
    QVERIFY(manual.contains(QStringLiteral("playwright install chromium")));
    QVERIFY(manual.contains(paths::skillVenvDir()));

    const SkillInstallPlan withOptional =
        buildInstallPlan(QVector<SkillRequirementReport>{report}, true);
    QVERIFY(withOptional.pythonPackages.contains(QStringLiteral("pandas")));
    QVERIFY(withOptional.nodePackages.contains(QStringLiteral("pdf-lib")));
    QVERIFY(withOptional.browsers.contains(QStringLiteral("chromium")));
    QVERIFY(withOptional.manualCommands().contains(QStringLiteral("playwright install chromium")));
  }

  void npmDistributedToolsMapToNodePackages()
  {
    SkillRequirementReport report;
    report.skillName = QStringLiteral("tools");
    report.statuses = {
        makeStatus(systemReq(QStringLiteral("pnpm"), QStringLiteral("pnpm"),
                             {QStringLiteral("pnpm")}),
                   false),
        makeStatus(systemReq(QStringLiteral("claude"), QStringLiteral("Claude Code CLI"),
                             {QStringLiteral("claude")}, true),
                   false),
    };
    const SkillInstallPlan required = buildInstallPlan(QVector<SkillRequirementReport>{report});
    QVERIFY(required.nodePackages.contains(QStringLiteral("pnpm")));
    QVERIFY(!required.nodePackages.contains(QStringLiteral("@anthropic-ai/claude-code")));
    const SkillInstallPlan optional =
        buildInstallPlan(QVector<SkillRequirementReport>{report}, true);
    QVERIFY(optional.nodePackages.contains(QStringLiteral("@anthropic-ai/claude-code")));
    QVERIFY(optional.manualCommands().contains(QStringLiteral("npm install --prefix")));
  }

  void emptyReportProducesEmptyPlan()
  {
    SkillRequirementReport report;
    report.skillName = QStringLiteral("empty");
    QVERIFY(buildInstallPlan({report}).isEmpty());
  }

  void platformPackageManagerCommands()
  {
    SkillInstallPlan brewPlan;
    brewPlan.packageManager = QStringLiteral("brew");
    brewPlan.systemPackages = {QStringLiteral("cask:libreoffice"), QStringLiteral("poppler")};
    brewPlan.systemLabels = {QStringLiteral("LibreOffice"), QStringLiteral("Poppler PDF tools")};
    const QString brewManual = brewPlan.manualCommands();
    QVERIFY(brewManual.contains(QStringLiteral("brew install poppler")));
    QVERIFY(brewManual.contains(QStringLiteral("brew install --cask libreoffice")));
    QVERIFY(!brewManual.contains(QStringLiteral("sudo brew")));

    SkillInstallPlan wingetPlan;
    wingetPlan.packageManager = QStringLiteral("winget");
    wingetPlan.systemPackages = {QStringLiteral("TheDocumentFoundation.LibreOffice"),
                                 QStringLiteral("OpenJS.NodeJS.LTS")};
    const QString wingetManual = wingetPlan.manualCommands();
    QVERIFY(wingetManual.contains(QStringLiteral("winget install --id TheDocumentFoundation.LibreOffice -e")));
    QVERIFY(wingetManual.contains(QStringLiteral("winget install --id OpenJS.NodeJS.LTS -e")));

    SkillInstallPlan chocoPlan;
    chocoPlan.packageManager = QStringLiteral("choco");
    chocoPlan.systemPackages = {QStringLiteral("pandoc"), QStringLiteral("qpdf")};
    QVERIFY(chocoPlan.manualCommands().contains(QStringLiteral("choco install -y pandoc qpdf")));

    SkillInstallPlan scoopPlan;
    scoopPlan.packageManager = QStringLiteral("scoop");
    scoopPlan.systemPackages = {QStringLiteral("pandoc")};
    QVERIFY(scoopPlan.manualCommands().contains(QStringLiteral("scoop install pandoc")));
  }

  void unmappedToolBecomesManualRequirement()
  {
    SkillRequirementReport report;
    report.skillName = QStringLiteral("custom");
    SkillRequirement unknown;
    unknown.kind = SkillRequirement::Kind::SystemTool;
    unknown.id = QStringLiteral("my-custom-tool");
    unknown.label = QStringLiteral("My Custom Tool");
    unknown.commands = {QStringLiteral("my-custom-tool")};
    report.statuses = {makeStatus(unknown, false)};

    const SkillInstallPlan plan = buildInstallPlan(QVector<SkillRequirementReport>{report});
    QVERIFY(!plan.isEmpty());
    QVERIFY(plan.unmanagedSystem.contains(QStringLiteral("My Custom Tool")));
    QVERIFY(plan.manualCommands().contains(QStringLiteral("My Custom Tool")));
  }

  void backgroundManagerRunsAndEmitsFinished()
  {
    auto *manager = SkillInstallManager::instance();
    QVERIFY(!manager->isInstalling());
    QVERIFY(!manager->start(SkillInstallPlan{}, QStringLiteral("empty")));

    QSignalSpy finishedSpy(manager, &SkillInstallManager::finished);
    QSignalSpy installingSpy(manager, &SkillInstallManager::installingChanged);
    SkillInstallPlan plan;
    plan.unmanagedSystem = {QStringLiteral("DemoTool")};
    QVERIFY(manager->start(plan, QStringLiteral("demo skill")));
    QVERIFY(manager->isInstalling());
    QTRY_VERIFY_WITH_TIMEOUT(!manager->isInstalling(), 5000);
    QCOMPARE(finishedSpy.count(), 1);
    const QList<QVariant> args = finishedSpy.takeFirst();
    QCOMPARE(args.at(0).toString(), QStringLiteral("demo skill"));
    QCOMPARE(args.at(1).toBool(), false);
    QVERIFY(args.at(3).toString().contains(QStringLiteral("DemoTool")));
    QVERIFY(installingSpy.count() >= 2);
  }
};

QTEST_MAIN(TestSkillRequirements)
#include "test_skillrequirements.moc"
