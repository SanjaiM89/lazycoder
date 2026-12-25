#include "ui/filepreview.h"
#include "ui/glass_surfaces.h"

#include "ui/fileviewer.h"

#include <QFileInfo>

namespace lazycoder {

namespace {

QString suffixOf(const QString &path)
{
  return QFileInfo(path).suffix().toLower();
}

bool inSet(const QString &suffix, std::initializer_list<const char *> values)
{
  for (const char *v : values)
    if (suffix == QLatin1String(v)) return true;
  return false;
}

bool isVideoSuffix(const QString &suffix)
{
  return inSet(suffix, {"mp4", "mov", "mkv", "webm", "avi", "m4v", "mpg", "mpeg", "wmv", "3gp",
                        "flv"});
}

bool isAudioSuffix(const QString &suffix)
{
  return inSet(suffix, {"mp3", "wav", "flac", "ogg", "oga", "m4a", "aac", "opus", "aiff", "aif"});
}

} // namespace

FileKind classifyFile(const QString &path)
{
  const QString sfx = suffixOf(path);
  if (inSet(sfx, {"png", "jpg", "jpeg", "gif", "webp", "bmp", "ico", "svg", "avif", "tif", "tiff"}))
    return FileKind::Image;
  if (sfx == QStringLiteral("pdf")) return FileKind::Pdf;
  if (isVideoSuffix(sfx) || isAudioSuffix(sfx)) return FileKind::Media;
  if (sfx == QStringLiteral("csv") || sfx == QStringLiteral("tsv")) return FileKind::Csv;
  if (sfx == QStringLiteral("xlsx") || sfx == QStringLiteral("xlsm"))
    return FileKind::Spreadsheet;
  if (sfx == QStringLiteral("docx") || sfx == QStringLiteral("pptx")) return FileKind::Document;
  if (sfx == QStringLiteral("html") || sfx == QStringLiteral("htm") || sfx == QStringLiteral("xhtml"))
    return FileKind::Html;
  if (sfx == QStringLiteral("md") || sfx == QStringLiteral("markdown"))
    return FileKind::Markdown;
  if (sfx == QStringLiteral("json") || sfx == QStringLiteral("jsonc")) return FileKind::Json;
  if (sfx == QStringLiteral("zip")) return FileKind::Zip;
  if (inSet(sfx, {"tar", "gz", "bz2", "xz", "7z", "rar", "exe", "dll", "so", "dylib", "bin",
                  "dat", "db", "sqlite", "sqlite3", "wasm", "class", "jar", "deb", "rpm", "dmg",
                  "iso", "img", "ttf", "otf", "woff", "woff2", "eot", "pyc", "pyo", "o", "a", "obj",
                  "lib", "xls", "doc", "ppt", "epub"}))
    return FileKind::Binary;
  return FileKind::Text;
}

bool isEditableTextKind(FileKind kind)
{
  return kind == FileKind::Text || kind == FileKind::Html || kind == FileKind::Markdown
      || kind == FileKind::Json;
}

QString fileKindLabel(FileKind kind)
{
  switch (kind) {
  case FileKind::Image: return QStringLiteral("Image");
  case FileKind::Pdf: return QStringLiteral("PDF document");
  case FileKind::Media: return QStringLiteral("Media");
  case FileKind::Csv: return QStringLiteral("CSV spreadsheet");
  case FileKind::Spreadsheet: return QStringLiteral("Spreadsheet");
  case FileKind::Document: return QStringLiteral("Office document");
  case FileKind::Html: return QStringLiteral("HTML page");
  case FileKind::Markdown: return QStringLiteral("Markdown document");
  case FileKind::Json: return QStringLiteral("JSON data");
  case FileKind::Zip: return QStringLiteral("ZIP archive");
  case FileKind::Binary: return QStringLiteral("Binary file");
  case FileKind::Text: return QStringLiteral("Text file");
  }
  return QStringLiteral("File");
}

QString fileTypeIcon(const QString &path, bool isDir)
{
  if (isDir) return QStringLiteral("folder");
  const QString sfx = suffixOf(path);
  switch (classifyFile(path)) {
  case FileKind::Image: return QStringLiteral("image");
  case FileKind::Media: return QStringLiteral("play");
  case FileKind::Csv:
  case FileKind::Spreadsheet:
    return QStringLiteral("grid");
  case FileKind::Pdf:
  case FileKind::Document:
    return QStringLiteral("file");
  case FileKind::Html:
  case FileKind::Markdown:
    return QStringLiteral("file");
  case FileKind::Json:
    return QStringLiteral("settings");
  case FileKind::Zip:
    return QStringLiteral("files");
  case FileKind::Binary:
    return QStringLiteral("files");
  case FileKind::Text:
    break;
  }
  if (inSet(sfx, {"yaml", "yml", "toml", "xml", "ini", "cfg", "conf", "env", "properties"}))
    return QStringLiteral("settings");
  if (inSet(sfx, {"cpp", "c", "h", "hpp", "hh", "cxx", "cc", "cs", "java", "kt", "kts", "scala",
                  "rs", "go", "py", "rb", "php", "pl", "pm", "lua", "sh", "bash", "zsh", "fish",
                  "js", "mjs", "cjs", "ts", "tsx", "jsx", "vue", "swift", "dart", "r", "jl", "sql",
                  "ex", "exs", "erl", "clj", "hs", "ml", "fs", "vb", "css", "scss", "less"}))
    return QStringLiteral("code");
  return QStringLiteral("file");
}

QString humanFileSize(qint64 bytes)
{
  if (bytes < 1024) return QStringLiteral("%1 B").arg(bytes);
  if (bytes < 1024 * 1024) return QStringLiteral("%1 KB").arg(qreal(bytes) / 1024.0, 0, 'f', 1);
  if (bytes < 1024 * 1024 * 1024)
    return QStringLiteral("%1 MB").arg(qreal(bytes) / (1024.0 * 1024.0), 0, 'f', 1);
  return QStringLiteral("%1 GB").arg(qreal(bytes) / (1024.0 * 1024.0 * 1024.0), 0, 'f', 2);
}

QWidget *makeFilePreview(const QString &path, QWidget *parent)
{
  if (QFileInfo(path).isDir()) return nullptr;
  return new FileViewer(path, parent);
}

} // namespace lazycoder
