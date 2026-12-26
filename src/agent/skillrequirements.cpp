#include "agent/skillrequirements.h"

#include "core/paths.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace lazycoder {

namespace {

const QString kMetaFile = QStringLiteral("requirements.json");

struct SystemToolSpec {
  QString id;
  QString label;
  QStringList commands;
  bool requireAnyCommand = false;
  QHash<QString, QString> packages;
  QString npmPackage;
  int minMajorVersion = 0;
};

const QHash<QString, SystemToolSpec> &systemCatalog()
{
  static const QHash<QString, SystemToolSpec> catalog = [] {
    QHash<QString, SystemToolSpec> c;
    auto add = [&c](SystemToolSpec spec) { c.insert(spec.id, spec); };

    add(SystemToolSpec{
        QStringLiteral("libreoffice"), QStringLiteral("LibreOffice"),
        {QStringLiteral("libreoffice"), QStringLiteral("soffice")}, true,
        {{QStringLiteral("apt-get"), QStringLiteral("libreoffice")},
         {QStringLiteral("dnf"), QStringLiteral("libreoffice")},
         {QStringLiteral("yum"), QStringLiteral("libreoffice")},
         {QStringLiteral("pacman"), QStringLiteral("libreoffice-fresh")},
         {QStringLiteral("zypper"), QStringLiteral("libreoffice")}},
        {}, 0});

    add(SystemToolSpec{
        QStringLiteral("poppler-utils"), QStringLiteral("Poppler PDF tools"),
        {QStringLiteral("pdftotext"), QStringLiteral("pdftoppm"),
         QStringLiteral("pdfimages")},
        false,
        {{QStringLiteral("apt-get"), QStringLiteral("poppler-utils")},
         {QStringLiteral("dnf"), QStringLiteral("poppler-utils")},
         {QStringLiteral("yum"), QStringLiteral("poppler-utils")},
         {QStringLiteral("pacman"), QStringLiteral("poppler")},
         {QStringLiteral("zypper"), QStringLiteral("poppler-tools")}},
        {}, 0});

    add(SystemToolSpec{
        QStringLiteral("pandoc"), QStringLiteral("Pandoc"),
        {QStringLiteral("pandoc")}, false,
        {{QStringLiteral("apt-get"), QStringLiteral("pandoc")},
         {QStringLiteral("dnf"), QStringLiteral("pandoc")},
         {QStringLiteral("yum"), QStringLiteral("pandoc")},
         {QStringLiteral("pacman"), QStringLiteral("pandoc")},
         {QStringLiteral("zypper"), QStringLiteral("pandoc")}},
        {}, 0});

    add(SystemToolSpec{
        QStringLiteral("qpdf"), QStringLiteral("qpdf"),
        {QStringLiteral("qpdf")}, false,
        {{QStringLiteral("apt-get"), QStringLiteral("qpdf")},
         {QStringLiteral("dnf"), QStringLiteral("qpdf")},
         {QStringLiteral("yum"), QStringLiteral("qpdf")},
         {QStringLiteral("pacman"), QStringLiteral("qpdf")},
         {QStringLiteral("zypper"), QStringLiteral("qpdf")}},
        {}, 0});

    add(SystemToolSpec{
        QStringLiteral("tesseract"), QStringLiteral("Tesseract OCR"),
        {QStringLiteral("tesseract")}, false,
        {{QStringLiteral("apt-get"), QStringLiteral("tesseract-ocr")},
         {QStringLiteral("dnf"), QStringLiteral("tesseract")},
         {QStringLiteral("yum"), QStringLiteral("tesseract")},
         {QStringLiteral("pacman"), QStringLiteral("tesseract")},
         {QStringLiteral("zypper"), QStringLiteral("tesseract-ocr")}},
        {}, 0});

    add(SystemToolSpec{
        QStringLiteral("node"), QStringLiteral("Node.js 18+"),
        {QStringLiteral("node")}, false,
        {{QStringLiteral("apt-get"), QStringLiteral("nodejs")},
         {QStringLiteral("dnf"), QStringLiteral("nodejs")},
         {QStringLiteral("yum"), QStringLiteral("nodejs")},
         {QStringLiteral("pacman"), QStringLiteral("nodejs")},
         {QStringLiteral("zypper"), QStringLiteral("nodejs")}},
        {}, 18});

    // pnpm and the Claude CLI are distributed through npm; install them into
    // the app-managed Node prefix instead of asking the distro for them.
    add(SystemToolSpec{
        QStringLiteral("pnpm"), QStringLiteral("pnpm"),
        {QStringLiteral("pnpm")}, false, {}, QStringLiteral("pnpm"), 0});

    add(SystemToolSpec{
        QStringLiteral("claude"), QStringLiteral("Claude Code CLI"),
        {QStringLiteral("claude")}, false, {},
        QStringLiteral("@anthropic-ai/claude-code"), 0});

    add(SystemToolSpec{
        QStringLiteral("python3"), QStringLiteral("Python 3"),
        {QStringLiteral("python3"), QStringLiteral("python")}, true,
        {{QStringLiteral("apt-get"), QStringLiteral("python3")},
         {QStringLiteral("dnf"), QStringLiteral("python3")},
         {QStringLiteral("yum"), QStringLiteral("python3")},
         {QStringLiteral("pacman"), QStringLiteral("python")},
         {QStringLiteral("zypper"), QStringLiteral("python3")}},
        {}, 0});
    return c;
  }();
  return catalog;
}

QString canonicalSystemId(const QString &raw)
{
  const QString id = raw.trimmed().toLower();
  if (id == QStringLiteral("soffice") || id == QStringLiteral("libre-office"))
    return QStringLiteral("libreoffice");
  if (id == QStringLiteral("poppler") || id == QStringLiteral("pdftotext")
      || id == QStringLiteral("pdftoppm") || id == QStringLiteral("pdfimages"))
    return QStringLiteral("poppler-utils");
  if (id == QStringLiteral("tesseract-ocr")) return QStringLiteral("tesseract");
  if (id == QStringLiteral("nodejs") || id == QStringLiteral("node.js"))
    return QStringLiteral("node");
  if (id == QStringLiteral("claude-code") || id == QStringLiteral("claude-cli"))
    return QStringLiteral("claude");
  return id;
}

QString pythonImportForPackage(const QString &pkg)
{
  const QString low = pkg.trimmed().toLower();
  static const QHash<QString, QString> aliases{
      {QStringLiteral("pillow"), QStringLiteral("PIL")},
      {QStringLiteral("pyyaml"), QStringLiteral("yaml")},
      {QStringLiteral("python-pptx"), QStringLiteral("pptx")},
      {QStringLiteral("python-docx"), QStringLiteral("docx")},
      {QStringLiteral("imageio-ffmpeg"), QStringLiteral("imageio_ffmpeg")},
      {QStringLiteral("pypdf2"), QStringLiteral("PyPDF2")},
  };
  if (aliases.contains(low)) return aliases.value(low);
  QString imp = low;
  imp.replace(QLatin1Char('-'), QLatin1Char('_'));
  imp.replace(QLatin1Char('.'), QLatin1Char('_'));
  return imp;
}

QString pythonPackageForImport(const QString &importName)
{
  static const QHash<QString, QString> reverse{
      {QStringLiteral("PIL"), QStringLiteral("pillow")},
      {QStringLiteral("yaml"), QStringLiteral("PyYAML")},
      {QStringLiteral("pptx"), QStringLiteral("python-pptx")},
      {QStringLiteral("docx"), QStringLiteral("python-docx")},
      {QStringLiteral("imageio_ffmpeg"), QStringLiteral("imageio-ffmpeg")},
  };
  if (reverse.contains(importName)) return reverse.value(importName);
  return importName.toLower();
}

SkillRequirement systemRequirement(const QString &rawId, const QString &labelOverride,
                                   bool optional)
{
  const QString id = canonicalSystemId(rawId);
  SkillRequirement r;
  r.kind = SkillRequirement::Kind::SystemTool;
  r.id = id;
  r.optional = optional;
  const auto &cat = systemCatalog();
  if (cat.contains(id)) {
    const SystemToolSpec &spec = cat.value(id);
    r.label = spec.label;
    r.commands = spec.commands;
  } else {
    r.label = labelOverride.isEmpty() ? id : labelOverride;
    r.commands = {id};
  }
  if (!labelOverride.isEmpty()) r.label = labelOverride;
  if (r.commands.isEmpty()) r.commands = {id};
  return r;
}

SkillRequirement pythonRequirement(const QString &pkg, const QString &importOverride,
                                   const QString &labelOverride, bool optional)
{
  SkillRequirement r;
  r.kind = SkillRequirement::Kind::PythonPackage;
  r.id = pkg.trimmed();
  r.optional = optional;
  r.importName = importOverride.trimmed().isEmpty() ? pythonImportForPackage(r.id)
                                                    : importOverride.trimmed();
  r.label = labelOverride.trimmed().isEmpty()
      ? QStringLiteral("Python package %1").arg(r.id)
      : labelOverride.trimmed();
  return r;
}

SkillRequirement nodeRequirement(const QString &pkg, const QString &labelOverride, bool optional)
{
  SkillRequirement r;
  r.kind = SkillRequirement::Kind::NodePackage;
  r.id = pkg.trimmed();
  r.importName = r.id;
  r.optional = optional;
  r.label = labelOverride.trimmed().isEmpty()
      ? QStringLiteral("Node package %1").arg(r.id)
      : labelOverride.trimmed();
  return r;
}

SkillRequirement browserRequirement(const QString &name, const QString &labelOverride,
                                    bool optional)
{
  SkillRequirement r;
  r.kind = SkillRequirement::Kind::Browser;
  r.id = name.trimmed().toLower();
  r.importName = r.id;
  r.optional = optional;
  r.label = labelOverride.trimmed().isEmpty()
      ? QStringLiteral("Playwright browser: %1").arg(r.id)
      : labelOverride.trimmed();
  return r;
}

void addRequirement(QVector<SkillRequirement> *out, QHash<QString, int> *index,
                    const SkillRequirement &req)
{
  if (req.id.isEmpty()) return;
  const QString key = QString::number(static_cast<int>(req.kind)) + QLatin1Char('|')
      + req.id.toLower();
  if (index->contains(key)) {
    const int existing = index->value(key);
    if (!req.optional) (*out)[existing].optional = false;
    return;
  }
  index->insert(key, out->size());
  out->append(req);
}

void addJsonGroup(const QJsonObject &root, const QString &key,
                  SkillRequirement::Kind kind, bool optional,
                  QVector<SkillRequirement> *out, QHash<QString, int> *index)
{
  const QJsonValue value = root.value(key);
  if (!value.isArray()) return;
  const QJsonArray array = value.toArray();
  for (const QJsonValue &entry : array) {
    QString name;
    QString importOverride;
    QString labelOverride;
    bool entryOptional = optional;
    if (entry.isString()) {
      name = entry.toString().trimmed();
    } else if (entry.isObject()) {
      const QJsonObject obj = entry.toObject();
      if (kind == SkillRequirement::Kind::PythonPackage)
        name = obj.value(QStringLiteral("package")).toString().trimmed();
      if (name.isEmpty()) name = obj.value(QStringLiteral("name")).toString().trimmed();
      if (name.isEmpty()) name = obj.value(QStringLiteral("id")).toString().trimmed();
      importOverride = obj.value(QStringLiteral("import")).toString();
      labelOverride = obj.value(QStringLiteral("label")).toString();
      if (obj.value(QStringLiteral("optional")).toBool(false)) entryOptional = true;
    }
    if (name.isEmpty()) continue;
    switch (kind) {
    case SkillRequirement::Kind::SystemTool:
      addRequirement(out, index, systemRequirement(name, labelOverride, entryOptional));
      break;
    case SkillRequirement::Kind::PythonPackage:
      addRequirement(out, index,
                     pythonRequirement(name, importOverride, labelOverride, entryOptional));
      break;
    case SkillRequirement::Kind::NodePackage:
      addRequirement(out, index, nodeRequirement(name, labelOverride, entryOptional));
      break;
    case SkillRequirement::Kind::Browser:
      addRequirement(out, index, browserRequirement(name, labelOverride, entryOptional));
      break;
    }
  }
}

bool isStdlibPythonModule(const QString &name)
{
  static const QSet<QString> stdlib{
      QStringLiteral("abc"), QStringLiteral("argparse"), QStringLiteral("array"),
      QStringLiteral("ast"), QStringLiteral("asyncio"), QStringLiteral("base64"),
      QStringLiteral("binascii"), QStringLiteral("bisect"), QStringLiteral("builtins"),
      QStringLiteral("calendar"), QStringLiteral("cmath"), QStringLiteral("collections"),
      QStringLiteral("concurrent"), QStringLiteral("configparser"), QStringLiteral("contextlib"),
      QStringLiteral("contextvars"), QStringLiteral("copy"), QStringLiteral("csv"),
      QStringLiteral("ctypes"), QStringLiteral("dataclasses"), QStringLiteral("datetime"),
      QStringLiteral("decimal"), QStringLiteral("difflib"), QStringLiteral("dis"),
      QStringLiteral("email"), QStringLiteral("enum"), QStringLiteral("errno"),
      QStringLiteral("faulthandler"), QStringLiteral("fcntl"), QStringLiteral("fnmatch"),
      QStringLiteral("fractions"), QStringLiteral("functools"), QStringLiteral("gc"),
      QStringLiteral("getpass"), QStringLiteral("gettext"), QStringLiteral("glob"),
      QStringLiteral("gzip"), QStringLiteral("hashlib"), QStringLiteral("heapq"),
      QStringLiteral("hmac"), QStringLiteral("html"), QStringLiteral("http"),
      QStringLiteral("importlib"), QStringLiteral("inspect"), QStringLiteral("io"),
      QStringLiteral("ipaddress"), QStringLiteral("itertools"), QStringLiteral("json"),
      QStringLiteral("keyword"), QStringLiteral("logging"), QStringLiteral("lzma"),
      QStringLiteral("math"), QStringLiteral("mimetypes"), QStringLiteral("msvcrt"),
      QStringLiteral("multiprocessing"), QStringLiteral("numbers"), QStringLiteral("operator"),
      QStringLiteral("os"), QStringLiteral("pathlib"), QStringLiteral("pickle"),
      QStringLiteral("platform"), QStringLiteral("plistlib"), QStringLiteral("posixpath"),
      QStringLiteral("pprint"), QStringLiteral("queue"), QStringLiteral("quopri"),
      QStringLiteral("random"), QStringLiteral("re"), QStringLiteral("secrets"),
      QStringLiteral("select"), QStringLiteral("selectors"), QStringLiteral("shlex"),
      QStringLiteral("shutil"), QStringLiteral("signal"), QStringLiteral("site"),
      QStringLiteral("socket"), QStringLiteral("sqlite3"), QStringLiteral("ssl"),
      QStringLiteral("stat"), QStringLiteral("string"), QStringLiteral("struct"),
      QStringLiteral("subprocess"), QStringLiteral("sys"), QStringLiteral("sysconfig"),
      QStringLiteral("tarfile"), QStringLiteral("tempfile"), QStringLiteral("textwrap"),
      QStringLiteral("threading"), QStringLiteral("time"), QStringLiteral("timeit"),
      QStringLiteral("token"), QStringLiteral("tokenize"), QStringLiteral("traceback"),
      QStringLiteral("types"), QStringLiteral("typing"), QStringLiteral("unicodedata"),
      QStringLiteral("unittest"), QStringLiteral("urllib"), QStringLiteral("uuid"),
      QStringLiteral("warnings"), QStringLiteral("wave"), QStringLiteral("weakref"),
      QStringLiteral("webbrowser"), QStringLiteral("xml"), QStringLiteral("zipfile"),
      QStringLiteral("zipimport"), QStringLiteral("zlib"), QStringLiteral("zoneinfo"),
      QStringLiteral("__future__"),
  };
  return stdlib.contains(name);
}

void scanFallbackRequirements(const QString &folder, SkillRequirements *out)
{
  if (folder.isEmpty() || !QFileInfo(folder).isDir()) return;
  QHash<QString, int> index;
  QStringList files;
  QSet<QString> localModules;
  QDirIterator listIt(folder, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
  while (listIt.hasNext()) {
    const QString path = listIt.next();
    const QString rel = path.mid(folder.size() + 1);
    if (rel.contains(QStringLiteral("__pycache__/")) || rel.contains(QStringLiteral("/.git/")))
      continue;
    files.append(path);
    QFileInfo fi(path);
    if (fi.suffix().compare(QStringLiteral("py"), Qt::CaseInsensitive) == 0) {
      localModules.insert(fi.completeBaseName());
      if (fi.fileName() == QStringLiteral("__init__.py"))
        localModules.insert(fi.dir().dirName());
    }
  }

  const QRegularExpression reqLine(QStringLiteral("^([A-Za-z0-9][A-Za-z0-9_.-]*)"));
  const QRegularExpression importRe(QStringLiteral(
      R"(^\s*(?:from\s+([A-Za-z_][A-Za-z0-9_]*)|import\s+([A-Za-z_][A-Za-z0-9_]*)))"));
  const QRegularExpression shellToolRe(QStringLiteral(
      R"(\b(libreoffice|soffice|pdftotext|pdftoppm|pdfimages|pandoc|qpdf|tesseract|pnpm)\b)"));

  for (const QString &path : files) {
    const QFileInfo fi(path);
    const QString name = fi.fileName();
    const QString suffix = fi.suffix().toLower();
    if (name.startsWith(QStringLiteral("requirements"), Qt::CaseInsensitive)
        && suffix == QStringLiteral("txt")) {
      QFile file(path);
      if (!file.open(QIODevice::ReadOnly)) continue;
      const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
      for (QString line : lines) {
        const int hash = line.indexOf(QLatin1Char('#'));
        if (hash >= 0) line = line.left(hash);
        line = line.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('-'))
            || line.contains(QStringLiteral("://")) || line.startsWith(QStringLiteral("git+"))
            || line.startsWith(QStringLiteral("http")))
          continue;
        const QRegularExpressionMatch match = reqLine.match(line);
        if (!match.hasMatch()) continue;
        const QString pkg = match.captured(1);
        if (pkg.isEmpty()) continue;
        addRequirement(&out->requirements, &index, pythonRequirement(pkg, {}, {}, false));
      }
    } else if (name == QStringLiteral("package.json")) {
      QFile file(path);
      if (!file.open(QIODevice::ReadOnly)) continue;
      const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
      if (!doc.isObject()) continue;
      const QJsonObject root = doc.object();
      for (const QString &group :
           {QStringLiteral("dependencies"), QStringLiteral("optionalDependencies"),
            QStringLiteral("devDependencies")}) {
        const QJsonObject deps = root.value(group).toObject();
        for (auto it = deps.constBegin(); it != deps.constEnd(); ++it) {
          addRequirement(&out->requirements, &index, nodeRequirement(it.key(), {}, false));
        }
      }
    } else if (suffix == QStringLiteral("py")) {
      QFile file(path);
      if (!file.open(QIODevice::ReadOnly)) continue;
      const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
      for (const QString &line : lines) {
        const QRegularExpressionMatch match = importRe.match(line);
        if (!match.hasMatch()) continue;
        const QString mod = match.captured(1).isEmpty() ? match.captured(2) : match.captured(1);
        if (mod.isEmpty() || isStdlibPythonModule(mod) || localModules.contains(mod))
          continue;
        addRequirement(&out->requirements, &index,
                       pythonRequirement(pythonPackageForImport(mod), mod, {}, false));
      }
    } else if (suffix == QStringLiteral("sh")) {
      QFile file(path);
      if (!file.open(QIODevice::ReadOnly)) continue;
      const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
      for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) continue;
        auto it = shellToolRe.globalMatch(line);
        while (it.hasNext()) {
          const QString tool = it.next().captured(1);
          addRequirement(&out->requirements, &index, systemRequirement(tool, {}, false));
        }
      }
    }
  }
}

QString managedVenvPythonPath()
{
  const QString candidate = QDir(paths::skillVenvBinDir()).filePath(QStringLiteral("python"));
  const QFileInfo info(candidate);
  if (info.isFile() && info.isExecutable()) return candidate;
  return {};
}

QString findCommand(const QString &command)
{
  for (const QString &dir : {paths::skillVenvBinDir(), paths::skillNodeBinDir()}) {
    const QString candidate = QDir(dir).filePath(command);
    const QFileInfo info(candidate);
    if (info.isFile() && info.isExecutable()) return info.absoluteFilePath();
  }
  return QStandardPaths::findExecutable(command);
}

struct ProbeResult {
  bool started = false;
  bool ok = false;
  int exitCode = -1;
  QString output;
};

ProbeResult runProbe(const QString &program, const QStringList &args,
                     const QProcessEnvironment &env, int timeoutMs)
{
  ProbeResult result;
  if (program.isEmpty()) return result;
  QProcess process;
  process.setProgram(program);
  process.setArguments(args);
  process.setProcessChannelMode(QProcess::MergedChannels);
  process.setProcessEnvironment(env);
  process.start();
  if (!process.waitForStarted(5000)) {
    result.output = process.errorString();
    return result;
  }
  result.started = true;
  if (timeoutMs > 0) {
    if (!process.waitForFinished(timeoutMs)) {
      process.kill();
      process.waitForFinished(1000);
      result.output = QString::fromUtf8(process.readAll());
      return result;
    }
  } else {
    process.waitForFinished(-1);
  }
  result.output = QString::fromUtf8(process.readAll());
  result.ok = process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
  result.exitCode = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
  return result;
}

QJsonObject parseLastJsonObject(const QString &output)
{
  const QString trimmed = output.trimmed();
  const int lastNewline = trimmed.lastIndexOf(QLatin1Char('\n'));
  if (lastNewline >= 0) {
    const QJsonDocument doc = QJsonDocument::fromJson(trimmed.mid(lastNewline + 1).toUtf8());
    if (doc.isObject()) return doc.object();
  }
  const QJsonDocument doc = QJsonDocument::fromJson(trimmed.toUtf8());
  return doc.isObject() ? doc.object() : QJsonObject();
}

QHash<QString, bool> probePythonModules(const QString &python, const QStringList &modules)
{
  QHash<QString, bool> found;
  for (const QString &module : modules) found.insert(module, false);
  if (python.isEmpty() || modules.isEmpty()) return found;
  static const QString script = QStringLiteral(
      "import importlib.util, json, sys\n"
      "out = {}\n"
      "for name in sys.argv[1:]:\n"
      "    try:\n"
      "        out[name] = importlib.util.find_spec(name) is not None\n"
      "    except Exception:\n"
      "        out[name] = False\n"
      "print(json.dumps(out))\n");
  QStringList args{QStringLiteral("-c"), script};
  args += modules;
  const ProbeResult probe = runProbe(python, args, skillRuntimeEnvironment(), 10000);
  if (!probe.started) return found;
  const QJsonObject obj = parseLastJsonObject(probe.output);
  for (auto it = obj.constBegin(); it != obj.constEnd(); ++it)
    found.insert(it.key(), it.value().toBool(false));
  return found;
}

QHash<QString, bool> probeNodeModules(const QString &node, const QStringList &packages)
{
  QHash<QString, bool> found;
  for (const QString &pkg : packages) found.insert(pkg, false);
  if (node.isEmpty() || packages.isEmpty()) return found;
  static const QString script = QStringLiteral(
      "const out = {};\n"
      "for (const p of process.argv.slice(1)) {\n"
      "  try { require.resolve(p); out[p] = true; }\n"
      "  catch (e) { out[p] = false; }\n"
      "}\n"
      "process.stdout.write(JSON.stringify(out));\n");
  QStringList args{QStringLiteral("-e"), script};
  args += packages;
  const ProbeResult probe = runProbe(node, args, skillRuntimeEnvironment(), 10000);
  if (!probe.started) return found;
  const QJsonObject obj = parseLastJsonObject(probe.output);
  for (auto it = obj.constBegin(); it != obj.constEnd(); ++it)
    found.insert(it.key(), it.value().toBool(false));
  return found;
}

QHash<QString, QString> probeBrowsers(const QString &python, const QStringList &browsers,
                                      bool playwrightAvailable)
{
  QHash<QString, QString> found;
  for (const QString &browser : browsers) found.insert(browser, QString());
  if (python.isEmpty() || browsers.isEmpty() || !playwrightAvailable) return found;
  static const QString script = QStringLiteral(
      "import json, os, sys\n"
      "out = {}\n"
      "try:\n"
      "    from playwright.sync_api import sync_playwright\n"
      "    with sync_playwright() as p:\n"
      "        for name in sys.argv[1:]:\n"
      "            try:\n"
      "                browser = getattr(p, name)\n"
      "                path = browser.executable_path\n"
      "                out[name] = path if path and os.path.exists(path) else ''\n"
      "            except Exception:\n"
      "                out[name] = ''\n"
      "except Exception:\n"
      "    for name in sys.argv[1:]:\n"
      "        out[name] = ''\n"
      "print(json.dumps(out))\n");
  QStringList args{QStringLiteral("-c"), script};
  args += browsers;
  const ProbeResult probe = runProbe(python, args, skillRuntimeEnvironment(), 15000);
  if (!probe.started) return found;
  const QJsonObject obj = parseLastJsonObject(probe.output);
  for (auto it = obj.constBegin(); it != obj.constEnd(); ++it)
    found.insert(it.key(), it.value().toString());
  return found;
}

QString detectPackageManager()
{
  for (const QString &pm : {QStringLiteral("apt-get"), QStringLiteral("dnf"),
                            QStringLiteral("yum"), QStringLiteral("pacman"),
                            QStringLiteral("zypper")}) {
    if (!QStandardPaths::findExecutable(pm).isEmpty()) return pm;
  }
  return {};
}

} // namespace

QStringList SkillRequirementReport::missingRequiredLabels() const
{
  QStringList labels;
  for (const SkillRequirementStatus &status : statuses) {
    if (!status.satisfied && !status.requirement.optional)
      labels << status.requirement.label;
  }
  return labels;
}

QStringList SkillRequirementReport::missingOptionalLabels() const
{
  QStringList labels;
  for (const SkillRequirementStatus &status : statuses) {
    if (!status.satisfied && status.requirement.optional)
      labels << status.requirement.label;
  }
  return labels;
}

QVector<SkillRequirementStatus> SkillRequirementReport::missing(bool includeOptional) const
{
  QVector<SkillRequirementStatus> out;
  for (const SkillRequirementStatus &status : statuses) {
    if (status.satisfied) continue;
    if (status.requirement.optional && !includeOptional) continue;
    out.append(status);
  }
  return out;
}

bool SkillInstallPlan::isEmpty() const
{
  return systemPackages.isEmpty() && pythonPackages.isEmpty() && nodePackages.isEmpty()
      && browsers.isEmpty() && systemLabels.isEmpty();
}

QStringList SkillInstallPlan::summaryLines() const
{
  QStringList lines;
  if (!systemLabels.isEmpty()) {
    lines << QStringLiteral("System tools: ") + systemLabels.join(QStringLiteral(", "));
  } else if (!systemPackages.isEmpty()) {
    lines << QStringLiteral("System packages: ") + systemPackages.join(QStringLiteral(", "));
  }
  if (!pythonPackages.isEmpty())
    lines << QStringLiteral("Python packages: ") + pythonPackages.join(QStringLiteral(", "));
  if (!nodePackages.isEmpty())
    lines << QStringLiteral("Node packages: ") + nodePackages.join(QStringLiteral(", "));
  if (!browsers.isEmpty())
    lines << QStringLiteral("Playwright browsers: ") + browsers.join(QStringLiteral(", "));
  return lines;
}

QString SkillInstallPlan::manualCommands() const
{
  QStringList commands;
  if (!systemPackages.isEmpty()) {
    const QString prefix = QStringLiteral("sudo ");
    if (packageManager == QStringLiteral("apt-get"))
      commands << prefix + QStringLiteral("apt-get install -y ") + systemPackages.join(QLatin1Char(' '));
    else if (packageManager == QStringLiteral("dnf") || packageManager == QStringLiteral("yum"))
      commands << prefix + packageManager + QStringLiteral(" install -y ")
                      + systemPackages.join(QLatin1Char(' '));
    else if (packageManager == QStringLiteral("pacman"))
      commands << prefix + QStringLiteral("pacman -S --noconfirm ")
                      + systemPackages.join(QLatin1Char(' '));
    else if (packageManager == QStringLiteral("zypper"))
      commands << prefix + QStringLiteral("zypper --non-interactive install ")
                      + systemPackages.join(QLatin1Char(' '));
    else
      commands << QStringLiteral("# Install these with your package manager: ")
                      + systemPackages.join(QStringLiteral(", "));
  }
  if (!nodePackages.isEmpty()) {
    commands << QStringLiteral("npm install --prefix '%1' --no-audit --no-fund %2")
                    .arg(paths::skillNodePrefixDir(),
                         nodePackages.join(QLatin1Char(' ')));
  }
  if (!pythonPackages.isEmpty()) {
    const QString python = QDir(paths::skillVenvBinDir()).filePath(QStringLiteral("python"));
    commands << QStringLiteral("python3 -m venv --system-site-packages '%1' && '%2' -m pip install %3")
                    .arg(paths::skillVenvDir(), python, pythonPackages.join(QLatin1Char(' ')));
  }
  if (!browsers.isEmpty()) {
    const QString python = QDir(paths::skillVenvBinDir()).filePath(QStringLiteral("python"));
    commands << QStringLiteral("'%1' -m playwright install %2")
                    .arg(python, browsers.join(QLatin1Char(' ')));
  }
  return commands.join(QLatin1Char('\n'));
}

QString skillRuntimePython()
{
  const QString venv = managedVenvPythonPath();
  if (!venv.isEmpty()) return venv;
  const QString python3 = QStandardPaths::findExecutable(QStringLiteral("python3"));
  if (!python3.isEmpty()) return python3;
  return QStandardPaths::findExecutable(QStringLiteral("python"));
}

bool skillRuntimeReady()
{
  return !managedVenvPythonPath().isEmpty();
}

QProcessEnvironment skillRuntimeEnvironment()
{
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  applySkillRuntimeEnvironment(&env);
  return env;
}

void applySkillRuntimeEnvironment(QProcessEnvironment *env)
{
  if (!env) return;
  const QChar sep = QDir::listSeparator();
  auto prependList = [&](const QString &key, const QString &value) {
    if (value.isEmpty()) return;
    QString existing = env->value(key);
    QStringList parts = existing.isEmpty() ? QStringList{}
                                           : existing.split(sep, Qt::SkipEmptyParts);
    if (!parts.contains(value)) parts.prepend(value);
    env->insert(key, parts.join(sep));
  };
  prependList(QStringLiteral("PATH"), paths::skillVenvBinDir());
  prependList(QStringLiteral("PATH"), paths::skillNodeBinDir());
  prependList(QStringLiteral("NODE_PATH"), paths::skillNodeModulesDir());
  const QString venvPython = managedVenvPythonPath();
  if (!venvPython.isEmpty()) env->insert(QStringLiteral("VIRTUAL_ENV"), paths::skillVenvDir());
}

bool ensureSkillPythonRuntime(QString *error)
{
  const QString existing = managedVenvPythonPath();
  if (!existing.isEmpty()) return true;
  const QString python3 = QStandardPaths::findExecutable(QStringLiteral("python3"));
  if (python3.isEmpty()) {
    if (error) *error = QStringLiteral("Python 3 (python3) was not found on this system.");
    return false;
  }
  QDir().mkpath(paths::skillRuntimeDir());
  const QString venvDir = paths::skillVenvDir();
  const QProcessEnvironment env = skillRuntimeEnvironment();
  ProbeResult probe = runProbe(python3,
                               {QStringLiteral("-m"), QStringLiteral("venv"),
                                QStringLiteral("--system-site-packages"), venvDir},
                               env, 60000);
  if (!probe.ok) {
    QDir(venvDir).removeRecursively();
    probe = runProbe(python3,
                     {QStringLiteral("-m"), QStringLiteral("venv"), venvDir},
                     env, 60000);
  }
  const QString now = managedVenvPythonPath();
  if (!now.isEmpty()) return true;
  if (error) {
    *error = QStringLiteral("Could not create the skill Python runtime at %1.\n%2")
                 .arg(venvDir, probe.output.trimmed());
  }
  return false;
}

SkillRequirements loadSkillRequirements(const Skill &skill)
{
  SkillRequirements result;
  result.skillName = skill.name;
  QString folder = skill.folderPath;
  if (folder.isEmpty()) folder = QFileInfo(skill.bodyPath).absolutePath();
  if (folder.isEmpty()) return result;

  const QString metaPath = QDir(folder).filePath(kMetaFile);
  if (QFileInfo(metaPath).isFile()) {
    QFile file(metaPath);
    if (file.open(QIODevice::ReadOnly)) {
      const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
      if (doc.isObject()) {
        const QJsonObject root = doc.object();
        result.fromMetadata = true;
        QHash<QString, int> index;
        addJsonGroup(root, QStringLiteral("system"), SkillRequirement::Kind::SystemTool, false,
                     &result.requirements, &index);
        addJsonGroup(root, QStringLiteral("python"), SkillRequirement::Kind::PythonPackage, false,
                     &result.requirements, &index);
        addJsonGroup(root, QStringLiteral("node"), SkillRequirement::Kind::NodePackage, false,
                     &result.requirements, &index);
        addJsonGroup(root, QStringLiteral("browsers"), SkillRequirement::Kind::Browser, false,
                     &result.requirements, &index);
        const QJsonObject optional = root.value(QStringLiteral("optional")).toObject();
        addJsonGroup(optional, QStringLiteral("system"), SkillRequirement::Kind::SystemTool, true,
                     &result.requirements, &index);
        addJsonGroup(optional, QStringLiteral("python"), SkillRequirement::Kind::PythonPackage,
                     true, &result.requirements, &index);
        addJsonGroup(optional, QStringLiteral("node"), SkillRequirement::Kind::NodePackage, true,
                     &result.requirements, &index);
        addJsonGroup(optional, QStringLiteral("browsers"), SkillRequirement::Kind::Browser, true,
                     &result.requirements, &index);
        return result;
      }
    }
  }

  scanFallbackRequirements(folder, &result);
  return result;
}

QVector<SkillRequirementReport> checkSkillRequirements(const QVector<Skill> &skills)
{
  QVector<SkillRequirements> loaded;
  loaded.reserve(skills.size());
  QStringList pyModules;
  QStringList nodePackages;
  QStringList browsers;
  QSet<QString> seenPy;
  QSet<QString> seenNode;
  QSet<QString> seenBrowser;
  for (const Skill &skill : skills) {
    SkillRequirements reqs = loadSkillRequirements(skill);
    for (const SkillRequirement &req : reqs.requirements) {
      if (req.kind == SkillRequirement::Kind::PythonPackage && !req.importName.isEmpty()
          && !seenPy.contains(req.importName)) {
        seenPy.insert(req.importName);
        pyModules.append(req.importName);
      } else if (req.kind == SkillRequirement::Kind::NodePackage && !req.importName.isEmpty()
                 && !seenNode.contains(req.importName)) {
        seenNode.insert(req.importName);
        nodePackages.append(req.importName);
      } else if (req.kind == SkillRequirement::Kind::Browser && !req.id.isEmpty()
                 && !seenBrowser.contains(req.id)) {
        seenBrowser.insert(req.id);
        browsers.append(req.id);
      }
    }
    loaded.append(reqs);
  }

  const QString python = skillRuntimePython();
  const QHash<QString, bool> pyFound = probePythonModules(python, pyModules);
  const QString node = findCommand(QStringLiteral("node"));
  const QHash<QString, bool> nodeFound = probeNodeModules(node, nodePackages);
  const QHash<QString, QString> browserFound =
      probeBrowsers(python, browsers, pyFound.value(QStringLiteral("playwright"), false));

  QHash<QString, QPair<bool, QString>> systemCache;
  auto checkSystem = [&](const SkillRequirement &req) -> QPair<bool, QString> {
    if (systemCache.contains(req.id)) return systemCache.value(req.id);
    QStringList commands = req.commands;
    if (commands.isEmpty()) commands.append(req.id);
    const auto &cat = systemCatalog();
    const SystemToolSpec spec = cat.value(req.id);
    const bool anyCommand = spec.requireAnyCommand;
    QStringList found;
    QStringList missing;
    for (const QString &command : commands) {
      const QString path = findCommand(command);
      if (path.isEmpty()) missing.append(command);
      else found.append(path);
    }
    bool ok = anyCommand ? !found.isEmpty() : missing.isEmpty();
    QString detail;
    if (ok) {
      detail = found.first();
      if (spec.minMajorVersion > 0) {
        const ProbeResult version = runProbe(found.first(), {QStringLiteral("--version")},
                                             skillRuntimeEnvironment(), 4000);
        static const QRegularExpression versionRe(QStringLiteral("v?(\\d+)"));
        const QRegularExpressionMatch match = versionRe.match(version.output.trimmed());
        if (match.hasMatch() && match.captured(1).toInt() < spec.minMajorVersion) {
          ok = false;
          detail = QStringLiteral("found %1, need version %2+")
                       .arg(version.output.trimmed())
                       .arg(spec.minMajorVersion);
        }
      }
    } else {
      detail = anyCommand
          ? QStringLiteral("missing %1").arg(commands.join(QStringLiteral(" / ")))
          : QStringLiteral("missing %1").arg(missing.join(QStringLiteral(", ")));
    }
    const QPair<bool, QString> result(ok, detail);
    systemCache.insert(req.id, result);
    return result;
  };

  QVector<SkillRequirementReport> reports;
  reports.reserve(skills.size());
  for (int i = 0; i < skills.size(); ++i) {
    SkillRequirementReport report;
    report.skillName = skills.at(i).name;
    report.folderPath = skills.at(i).folderPath;
    report.fromMetadata = loaded.at(i).fromMetadata;
    for (const SkillRequirement &req : loaded.at(i).requirements) {
      SkillRequirementStatus status;
      status.requirement = req;
      switch (req.kind) {
      case SkillRequirement::Kind::SystemTool: {
        const auto systemResult = checkSystem(req);
        status.satisfied = systemResult.first;
        status.detail = systemResult.second;
        break;
      }
      case SkillRequirement::Kind::PythonPackage:
        status.satisfied = pyFound.value(req.importName, false);
        status.detail = status.satisfied
            ? QStringLiteral("module %1 importable").arg(req.importName)
            : (python.isEmpty()
                   ? QStringLiteral("Python 3 was not found")
                   : QStringLiteral("module %1 not importable").arg(req.importName));
        break;
      case SkillRequirement::Kind::NodePackage:
        status.satisfied = nodeFound.value(req.importName, false);
        status.detail = status.satisfied
            ? QStringLiteral("package %1 resolvable").arg(req.importName)
            : (node.isEmpty()
                   ? QStringLiteral("Node.js was not found")
                   : QStringLiteral("package %1 not resolvable").arg(req.importName));
        break;
      case SkillRequirement::Kind::Browser: {
        const QString path = browserFound.value(req.id, QString());
        status.satisfied = !path.isEmpty();
        status.detail = status.satisfied ? path
                                          : QStringLiteral("browser %1 not installed").arg(req.id);
        break;
      }
      }
      report.statuses.append(status);
    }
    reports.append(report);
  }
  return reports;
}

SkillInstallPlan buildInstallPlan(const QVector<SkillRequirementReport> &reports,
                                  bool includeOptional)
{
  SkillInstallPlan plan;
  plan.packageManager = detectPackageManager();
  QSet<QString> systemPackages;
  QSet<QString> pythonPackages;
  QSet<QString> nodePackages;
  QSet<QString> browsers;
  const auto &cat = systemCatalog();
  for (const SkillRequirementReport &report : reports) {
    for (const SkillRequirementStatus &status : report.statuses) {
      if (status.satisfied) continue;
      const SkillRequirement &req = status.requirement;
      if (req.optional && !includeOptional) continue;
      switch (req.kind) {
      case SkillRequirement::Kind::SystemTool: {
        const SystemToolSpec spec = cat.value(req.id);
        if (!spec.id.isEmpty()) {
          QString pkg = spec.packages.value(plan.packageManager);
          if (pkg.isEmpty() && plan.packageManager.isEmpty())
            pkg = spec.packages.value(QStringLiteral("apt-get"));
          if (!pkg.isEmpty()) {
            systemPackages.insert(pkg);
            plan.systemLabels.append(spec.label);
          } else if (!spec.npmPackage.isEmpty()) {
            nodePackages.insert(spec.npmPackage);
          }
        }
        break;
      }
      case SkillRequirement::Kind::PythonPackage:
        pythonPackages.insert(req.id);
        break;
      case SkillRequirement::Kind::NodePackage:
        nodePackages.insert(req.id);
        break;
      case SkillRequirement::Kind::Browser:
        browsers.insert(req.id);
        break;
      }
    }
  }
  plan.systemPackages = QStringList(systemPackages.begin(), systemPackages.end());
  plan.pythonPackages = QStringList(pythonPackages.begin(), pythonPackages.end());
  plan.nodePackages = QStringList(nodePackages.begin(), nodePackages.end());
  plan.browsers = QStringList(browsers.begin(), browsers.end());
  plan.systemPackages.sort();
  plan.pythonPackages.sort();
  plan.nodePackages.sort();
  plan.browsers.sort();
  plan.systemLabels.removeDuplicates();
  return plan;
}

SkillRequirementInstallResult installSkillRequirements(
    const SkillInstallPlan &plan, const std::function<void(const QString &)> &progress)
{
  SkillRequirementInstallResult result;
  if (plan.isEmpty()) {
    result.ok = true;
    result.message = QStringLiteral("All requirements are already installed.");
    return result;
  }
  const QProcessEnvironment baseEnv = skillRuntimeEnvironment();
  QStringList log;
  bool allOk = true;
  auto reportStep = [&](const QString &text) {
    log.append(QStringLiteral("== ") + text + QStringLiteral(" =="));
    if (progress) progress(text);
  };

  // 1. Distro packages.
  if (!plan.systemPackages.isEmpty()) {
    const QString pm = plan.packageManager;
    reportStep(QStringLiteral("Installing system packages: %1").arg(plan.systemPackages.join(
        QStringLiteral(", "))));
    if (pm.isEmpty()) {
      allOk = false;
      log.append(QStringLiteral("No supported package manager found "
                                "(apt-get, dnf, yum, pacman, zypper). Install manually:\n")
                 + plan.manualCommands());
    } else {
      QStringList pmArgs;
      if (pm == QStringLiteral("apt-get")) {
        pmArgs = {QStringLiteral("install"), QStringLiteral("-y")};
      } else if (pm == QStringLiteral("dnf") || pm == QStringLiteral("yum")) {
        pmArgs = {QStringLiteral("install"), QStringLiteral("-y")};
      } else if (pm == QStringLiteral("pacman")) {
        pmArgs = {QStringLiteral("-S"), QStringLiteral("--noconfirm"),
                  QStringLiteral("--needed")};
      } else if (pm == QStringLiteral("zypper")) {
        pmArgs = {QStringLiteral("--non-interactive"), QStringLiteral("install")};
      }
      pmArgs += plan.systemPackages;

      QString program = pm;
      QStringList args = pmArgs;
      QProcessEnvironment env = baseEnv;
      env.insert(QStringLiteral("DEBIAN_FRONTEND"), QStringLiteral("noninteractive"));
      bool elevated = false;
#ifdef Q_OS_UNIX
      elevated = ::geteuid() == 0;
#endif
      if (!elevated) {
        const QString pkexec = QStandardPaths::findExecutable(QStringLiteral("pkexec"));
        const QString sudo = QStandardPaths::findExecutable(QStringLiteral("sudo"));
        if (!pkexec.isEmpty()) {
          program = pkexec;
          args = QStringList{QStringLiteral("env"),
                             QStringLiteral("DEBIAN_FRONTEND=noninteractive"), pm}
              + pmArgs;
          elevated = true;
        } else if (!sudo.isEmpty()) {
          program = sudo;
          args = QStringList{QStringLiteral("-n"), QStringLiteral("env"),
                             QStringLiteral("DEBIAN_FRONTEND=noninteractive"), pm}
              + pmArgs;
          elevated = true;
        }
      }
      if (!elevated) {
        allOk = false;
        log.append(QStringLiteral("Administrator elevation is not available "
                                  "(pkexec/sudo not found). Install manually:\n")
                   + plan.manualCommands());
      } else {
        const ProbeResult probe = runProbe(program, args, env, 0);
        log.append(probe.output.trimmed());
        if (!probe.ok) {
          allOk = false;
          log.append(QStringLiteral("%1 exited with code %2").arg(program).arg(probe.exitCode));
        }
      }
    }
  }

  // 2. Node packages into the managed prefix.
  if (!plan.nodePackages.isEmpty()) {
    reportStep(QStringLiteral("Installing Node packages: %1").arg(plan.nodePackages.join(
        QStringLiteral(", "))));
    const QString npm = QStandardPaths::findExecutable(QStringLiteral("npm"));
    if (npm.isEmpty()) {
      allOk = false;
      log.append(QStringLiteral("npm was not found. Install Node.js/npm, then run:\n")
                 + plan.manualCommands());
    } else {
      QDir().mkpath(paths::skillNodePrefixDir());
      QStringList args{QStringLiteral("install"), QStringLiteral("--prefix"),
                       paths::skillNodePrefixDir(), QStringLiteral("--no-audit"),
                       QStringLiteral("--no-fund"), QStringLiteral("--loglevel=error")};
      args += plan.nodePackages;
      const ProbeResult probe = runProbe(npm, args, baseEnv, 0);
      log.append(probe.output.trimmed());
      if (!probe.ok) {
        allOk = false;
        log.append(QStringLiteral("npm exited with code %1").arg(probe.exitCode));
      }
    }
  }

  // 3. Python environment and pip packages.
  if (!plan.pythonPackages.isEmpty() || !plan.browsers.isEmpty()) {
    QString error;
    if (!ensureSkillPythonRuntime(&error)) {
      allOk = false;
      log.append(error);
      if (progress)
        progress(QStringLiteral("Could not prepare the Python skill runtime"));
    } else if (!plan.pythonPackages.isEmpty()) {
      reportStep(QStringLiteral("Installing Python packages: %1").arg(
          plan.pythonPackages.join(QStringLiteral(", "))));
      const QString python = managedVenvPythonPath();
      QStringList args{QStringLiteral("-m"), QStringLiteral("pip"), QStringLiteral("install"),
                       QStringLiteral("--disable-pip-version-check")};
      args += plan.pythonPackages;
      const ProbeResult probe = runProbe(python, args, baseEnv, 0);
      log.append(probe.output.trimmed());
      if (!probe.ok) {
        allOk = false;
        log.append(QStringLiteral("pip exited with code %1").arg(probe.exitCode));
      }
    }

    // 4. Playwright browsers into the user browser cache.
    if (!plan.browsers.isEmpty()) {
      const QString python = managedVenvPythonPath();
      if (python.isEmpty()) {
        allOk = false;
        log.append(QStringLiteral("The Python skill runtime is unavailable; cannot install "
                                  "Playwright browsers."));
      } else {
        reportStep(QStringLiteral("Installing Playwright browsers: %1").arg(
            plan.browsers.join(QStringLiteral(", "))));
        QStringList args{QStringLiteral("-m"), QStringLiteral("playwright"),
                         QStringLiteral("install")};
        args += plan.browsers;
        const ProbeResult probe = runProbe(python, args, baseEnv, 0);
        log.append(probe.output.trimmed());
        if (!probe.ok) {
          allOk = false;
          log.append(QStringLiteral("playwright install exited with code %1")
                         .arg(probe.exitCode));
        }
      }
    }
  }

  result.ok = allOk;
  result.log = log.join(QLatin1Char('\n'));
  result.message = allOk
      ? QStringLiteral("Requirements installed.")
      : QStringLiteral("Some requirements could not be installed. See the log below.");
  return result;
}

} // namespace lazycoder
