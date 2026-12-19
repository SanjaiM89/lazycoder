#include "clipboardimage.h"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QStringList>

namespace lazycoder {

namespace {

// Runs a clipboard helper and returns its stdout. Clipboard probes must never
// stall the TUI: a short start timeout and a hard finish cap, then kill.
QByteArray runTool(const QString &program, const QStringList &arguments, bool *ok, int timeoutMs = 2000)
{
  if (ok) *ok = false;
  QProcess process;
  process.setStandardErrorFile(QProcess::nullDevice());
  process.start(program, arguments);
  if (!process.waitForStarted(500)) return {};
  if (!process.waitForFinished(timeoutMs)) {
    process.kill();
    process.waitForFinished(200);
    return {};
  }
  if (ok) *ok = process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
  return process.readAllStandardOutput();
}

// Picks image/png when offered, else the first image/* target.
QString pickImageType(const QString &targets)
{
  QString first;
  for (const QString &raw : targets.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const QString type = raw.trimmed();
    if (type == QStringLiteral("image/png")) return type;
    if (first.isEmpty() && type.startsWith(QStringLiteral("image/"))) first = type;
  }
  return first;
}

bool readViaWlPaste(QByteArray *bytes, QString *mime)
{
  const QString wlPaste = QStandardPaths::findExecutable(QStringLiteral("wl-paste"));
  if (wlPaste.isEmpty() || qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")) return false;
  bool ok = false;
  const QString type = pickImageType(QString::fromUtf8(
      runTool(wlPaste, {QStringLiteral("--list-types")}, &ok)));
  if (!ok || type.isEmpty()) return false;
  const QByteArray data = runTool(wlPaste, {QStringLiteral("--type"), type}, &ok, 4000);
  if (!ok || data.isEmpty()) return false;
  *bytes = data;
  *mime = type;
  return true;
}

bool readViaXclip(QByteArray *bytes, QString *mime)
{
  const QString xclip = QStandardPaths::findExecutable(QStringLiteral("xclip"));
  if (xclip.isEmpty() || qEnvironmentVariableIsEmpty("DISPLAY")) return false;
  bool ok = false;
  const QString type = pickImageType(QString::fromUtf8(runTool(
      xclip, {QStringLiteral("-selection"), QStringLiteral("clipboard"),
              QStringLiteral("-t"), QStringLiteral("TARGETS"), QStringLiteral("-o")}, &ok)));
  if (!ok || type.isEmpty()) return false;
  const QByteArray data = runTool(
      xclip, {QStringLiteral("-selection"), QStringLiteral("clipboard"),
              QStringLiteral("-t"), type, QStringLiteral("-o")}, &ok, 4000);
  if (!ok || data.isEmpty()) return false;
  *bytes = data;
  *mime = type;
  return true;
}

#if defined(Q_OS_MAC)
bool readViaPngPaste(QByteArray *bytes, QString *mime)
{
  const QString pngpaste = QStandardPaths::findExecutable(QStringLiteral("pngpaste"));
  if (pngpaste.isEmpty()) return false;
  bool ok = false;
  const QByteArray data = runTool(pngpaste, {QStringLiteral("-")}, &ok);
  if (!ok || data.isEmpty()) return false;
  *bytes = data;
  *mime = QStringLiteral("image/png");
  return true;
}
#elif defined(Q_OS_WIN)
bool readViaPowerShell(QByteArray *bytes, QString *mime)
{
  const QString path = QDir::tempPath() + QStringLiteral("/lazycoder-clipboard.png");
  QFile::remove(path);
  const QString script =
      QStringLiteral("Add-Type -AssemblyName System.Windows.Forms;"
                     "Add-Type -AssemblyName System.Drawing;"
                     "$img=[System.Windows.Forms.Clipboard]::GetImage();"
                     "if($img){$img.Save('%1',[System.Drawing.Imaging.ImageFormat]::Png)}").arg(path);
  bool ok = false;
  runTool(QStringLiteral("powershell"),
          {QStringLiteral("-NoProfile"), QStringLiteral("-Command"), script}, &ok, 4000);
  QFile file(path);
  const bool read = file.open(QIODevice::ReadOnly);
  if (read) *bytes = file.readAll();
  file.close();
  QFile::remove(path);
  if (!read || bytes->isEmpty()) return false;
  *mime = QStringLiteral("image/png");
  return true;
}
#endif

} // namespace

bool readClipboardImage(QByteArray *bytes, QString *mime, QString *error)
{
  if (!bytes || !mime) return false;
  if (readViaWlPaste(bytes, mime) || readViaXclip(bytes, mime)) return true;
#if defined(Q_OS_MAC)
  if (readViaPngPaste(bytes, mime)) return true;
  if (error) *error = QStringLiteral("No image in the clipboard (install pngpaste with `brew install pngpaste`)");
#elif defined(Q_OS_WIN)
  if (readViaPowerShell(bytes, mime)) return true;
  if (error) *error = QStringLiteral("No image in the clipboard");
#else
  if (error) *error = QStringLiteral("No image in the clipboard (install wl-clipboard or xclip to paste images)");
#endif
  return false;
}

} // namespace lazycoder
