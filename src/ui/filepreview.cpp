#include "ui/filepreview.h"
#include "ui/glass_surfaces.h"

#include "ui/icons.h"
#include "ui/widgets.h"

#include <QDesktopServices>
#include <QFile>
#include <QFileInfo>
#include <QHeaderView>
#include <QImageReader>
#include <QLabel>
#include <QObject>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QTableWidget>
#include <QTextEdit>
#include <QUrl>
#include <QVBoxLayout>
#include <QHash>
#include <QXmlStreamReader>

#ifdef LAZYCODER_ZIP_SUPPORT
#include <zlib.h>
#endif

#ifdef LAZYCODER_WEBENGINE
#include <QWebEngineView>
#endif

#include <algorithm>

namespace lazycoder {

namespace {

QString suffixOf(const QString &path)
{
  return QFileInfo(path).suffix().toLower();
}

bool inSet(const QString &suffix, std::initializer_list<const char *> values)
{
  for (const char *v : values) {
    if (suffix == QLatin1String(v))
      return true;
  }
  return false;
}

bool isVideoSuffix(const QString &suffix)
{
  return inSet(suffix, {"mp4", "mov", "mkv", "webm", "avi", "m4v", "mpg", "mpeg", "wmv", "3gp", "flv"});
}

bool isAudioSuffix(const QString &suffix)
{
  return inSet(suffix, {"mp3", "wav", "flac", "ogg", "oga", "m4a", "aac", "opus", "aiff", "aif"});
}

// Centered info card for kinds that cannot be rendered in this build
// (PDF/media without WebEngine, unknown binary files): icon, name,
// type + size, and an "open externally" action.
QWidget *makeExternalCard(const QString &path, QWidget *parent, const QString &iconName,
                          const QString &title, const QString &desc)
{
  auto *card = new QWidget(parent);
  auto *layout = new QVBoxLayout(card);
  layout->setContentsMargins(24, 24, 24, 24);
  layout->setSpacing(10);
  layout->addStretch(1);
  layout->addWidget(new IconChip(iconName, ChipTone::Primary, 48, card), 0, Qt::AlignHCenter);
  auto *titleLabel = new QLabel(title, card);
  titleLabel->setAutoFillBackground(false);
  titleLabel->setFont(uiFont(13, QFont::DemiBold));
  titleLabel->setAlignment(Qt::AlignCenter);
  titleLabel->setWordWrap(true);
  {
    QPalette palette = titleLabel->palette();
    palette.setColor(QPalette::WindowText, theme().textPrimary);
    titleLabel->setPalette(palette);
  }
  layout->addWidget(titleLabel);
  auto *descLabel = new QLabel(desc, card);
  descLabel->setAutoFillBackground(false);
  descLabel->setFont(uiFont(11));
  descLabel->setAlignment(Qt::AlignCenter);
  descLabel->setWordWrap(true);
  {
    QPalette palette = descLabel->palette();
    palette.setColor(QPalette::WindowText, theme().textMuted);
    descLabel->setPalette(palette);
  }
  layout->addWidget(descLabel);
  auto *open = new QPushButton(QStringLiteral("Open externally"), card);
  open->setCursor(Qt::PointingHandCursor);
  open->setFont(uiFont(12));
  QObject::connect(open, &QPushButton::clicked, card, [path] {
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
  });
  layout->addWidget(open, 0, Qt::AlignHCenter);
  layout->addStretch(1);
  return card;
}

QWidget *makeImagePreview(const QString &path, QWidget *parent)
{
  QImageReader reader(path);
  const QSize size = reader.size();
  if (size.isValid() && size.width() > 0 && size.height() > 0) {
    const QSize scaled = size.scaled(1600, 1600, Qt::KeepAspectRatio);
    if (scaled != size)
      reader.setScaledSize(scaled);
  }
  const QImage image = reader.read();
  if (image.isNull()) {
    return makeExternalCard(path, parent, QStringLiteral("image"), QFileInfo(path).fileName(),
                            QStringLiteral("Could not display this image."));
  }
  auto *scroll = new QScrollArea(parent);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setWidgetResizable(false);
  {
    QPalette palette = scroll->palette();
    const bool glass = backdrop::active();
    palette.setColor(QPalette::Window, glass ? QColor(Qt::transparent) : theme().bgContainer);
    palette.setColor(QPalette::Base, glass ? QColor(Qt::transparent) : theme().bgContainer);
    scroll->setPalette(palette);
    scroll->viewport()->setAutoFillBackground(!glass);
    scroll->viewport()->setPalette(palette);
  }
  auto *label = new QLabel(scroll);
  label->setAutoFillBackground(false);
  label->setPixmap(QPixmap::fromImage(image));
  scroll->setWidget(label);
  label->setAutoFillBackground(false);
  return scroll;
}

// Quote-aware delimited-text parser (CSV/TSV).
QVector<QStringList> parseDelimited(const QString &text, QChar delim)
{
  QVector<QStringList> rows;
  QStringList row;
  QString field;
  bool inQuotes = false;
  bool fieldStarted = false;
  for (qsizetype i = 0; i < text.size(); ++i) {
    const QChar c = text.at(i);
    if (inQuotes) {
      if (c == QLatin1Char('"')) {
        if (i + 1 < text.size() && text.at(i + 1) == QLatin1Char('"')) {
          field += QLatin1Char('"');
          ++i;
        } else {
          inQuotes = false;
        }
      } else {
        field += c;
      }
      continue;
    }
    if (c == QLatin1Char('"') && field.isEmpty() && !fieldStarted) {
      inQuotes = true;
      fieldStarted = true;
    } else if (c == delim) {
      row.append(field);
      field.clear();
      fieldStarted = false;
    } else if (c == QLatin1Char('\n')) {
      row.append(field);
      field.clear();
      fieldStarted = false;
      rows.append(row);
      row.clear();
    } else if (c != QLatin1Char('\r')) {
      field += c;
      fieldStarted = true;
    }
  }
  if (!field.isEmpty() || !row.isEmpty() || fieldStarted) {
    row.append(field);
    rows.append(row);
  }
  while (!rows.isEmpty() && rows.last().size() == 1 && rows.last().first().isEmpty())
    rows.removeLast();
  return rows;
}

int columnIndexFromRef(const QString &ref)
{
  int col = 0;
  for (const QChar c : ref) {
    if (c < QLatin1Char('A') || c > QLatin1Char('Z'))
      break;
    col = col * 26 + (c.unicode() - QLatin1Char('A').unicode() + 1);
  }
  return col - 1;
}


#ifdef LAZYCODER_ZIP_SUPPORT
// Minimal ZIP reader (central directory + stored/deflate entries via zlib)
// for Office Open XML parts. No Qt zip API is shipped in QtCore's public
// headers. Returns entry-name -> uncompressed content (capped total size).
QHash<QString, QByteArray> unzipEntries(const QString &path)
{
  QHash<QString, QByteArray> out;
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    return out;
  if (file.size() > 128 * 1024 * 1024) return out; // whole-archive readAll bound
  const QByteArray all = file.readAll();
  if (all.size() < 22)
    return out;
  const auto u16 = [&all](qsizetype off) {
    return quint16(quint8(all.at(off)) | (quint16(quint8(all.at(off + 1))) << 8));
  };
  const auto u32 = [&all](qsizetype off) {
    return quint32(quint8(all.at(off))) | (quint32(quint8(all.at(off + 1))) << 8)
        | (quint32(quint8(all.at(off + 2))) << 16) | (quint32(quint8(all.at(off + 3))) << 24);
  };
  // End of central directory: search the tail for PK\x05\x06.
  qsizetype eocd = -1;
  for (qsizetype i = all.size() - 22; i >= qMax<qsizetype>(0, all.size() - 65557); --i) {
    if (u32(i) == 0x06054b50) {
      eocd = i;
      break;
    }
  }
  if (eocd < 0)
    return out;
  quint64 totalSize = 0;
  qsizetype cd = u32(eocd + 16);
  const int count = u16(eocd + 10);
  for (int e = 0; e < count; ++e) {
    if (cd + 46 > all.size() || u32(cd) != 0x02014b50)
      break;
    const quint16 method = u16(cd + 10);
    const quint32 compSize = u32(cd + 20);
    const quint32 uncompSize = u32(cd + 24);
    const quint16 nameLen = u16(cd + 28);
    const quint16 extraLen = u16(cd + 30);
    const quint16 commentLen = u16(cd + 32);
    const quint32 localOffset = u32(cd + 42);
    const QString name = QString::fromUtf8(all.mid(cd + 46, nameLen));
    cd += 46 + nameLen + extraLen + commentLen;
    totalSize += uncompSize;
    if (totalSize > 64u * 1024 * 1024)
      return out;
    if (localOffset + 30 > quint32(all.size()) || u32(localOffset) != 0x04034b50)
      continue;
    const qsizetype dataOff = qsizetype(localOffset) + 30 + u16(localOffset + 26) + u16(localOffset + 28);
    if (dataOff + compSize > all.size())
      continue;
    const QByteArray comp = all.mid(dataOff, compSize);
    QByteArray data;
    if (method == 0) {
      data = comp;
    } else if (method == 8) {
      data.resize(uncompSize);
      z_stream zs{};
      zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(comp.data()));
      zs.avail_in = uInt(comp.size());
      zs.next_out = reinterpret_cast<Bytef *>(data.data());
      zs.avail_out = uInt(data.size());
      if (inflateInit2(&zs, -15) != Z_OK)
        continue;
      const int rc = inflate(&zs, Z_FINISH);
      inflateEnd(&zs);
      if (rc != Z_STREAM_END && rc != Z_OK)
        continue;
      data.resize(zs.total_out);
    } else {
      continue;
    }
    out.insert(name, data);
  }
  return out;
}
#else
QHash<QString, QByteArray> unzipEntries(const QString &)
{
  return {};
}
#endif

bool parseXlsx(const QString &path, QVector<QStringList> *rows)
{
  const QHash<QString, QByteArray> parts = unzipEntries(path);
  if (parts.isEmpty())
    return false;
  QStringList shared;
  if (parts.contains(QStringLiteral("xl/sharedStrings.xml"))) {
    QXmlStreamReader r(parts.value(QStringLiteral("xl/sharedStrings.xml")));
    QString current;
    bool inSi = false;
    bool inT = false;
    while (!r.atEnd()) {
      const QXmlStreamReader::TokenType tok = r.readNext();
      if (tok == QXmlStreamReader::StartElement) {
        if (r.name() == QLatin1String("si")) {
          inSi = true;
          current.clear();
        } else if (r.name() == QLatin1String("t") && inSi) {
          inT = true;
        }
      } else if (tok == QXmlStreamReader::Characters && inT) {
        current += r.text().toString();
      } else if (tok == QXmlStreamReader::EndElement) {
        if (r.name() == QLatin1String("t"))
          inT = false;
        else if (r.name() == QLatin1String("si")) {
          shared.append(current);
          inSi = false;
        }
      }
    }
  }
  QString sheetPath = QStringLiteral("xl/worksheets/sheet1.xml");
  if (!parts.contains(sheetPath)) {
    QStringList names = parts.keys();
    names.sort();
    for (const QString &name : names) {
      if (name.startsWith(QStringLiteral("xl/worksheets/")) && name.endsWith(QStringLiteral(".xml"))) {
        sheetPath = name;
        break;
      }
    }
  }
  if (!parts.contains(sheetPath))
    return false;
  QXmlStreamReader r(parts.value(sheetPath));
  int rowIdx = -1;
  int colIdx = 0;
  QString cellType;
  QString value;
  QString inlineText;
  bool inV = false;
  bool inT = false;
  const auto ensureRow = [&rows](int idx) {
    while (rows->size() <= idx)
      rows->append(QStringList());
  };
  while (!r.atEnd()) {
    const QXmlStreamReader::TokenType tok = r.readNext();
    if (tok == QXmlStreamReader::StartElement) {
      if (r.name() == QLatin1String("row")) {
        ++rowIdx;
        ensureRow(rowIdx);
        colIdx = 0;
      } else if (r.name() == QLatin1String("c") && rowIdx >= 0) {
        const QString ref = r.attributes().value(QStringLiteral("r")).toString();
        if (!ref.isEmpty())
          colIdx = qMax(0, columnIndexFromRef(ref));
        cellType = r.attributes().value(QStringLiteral("t")).toString();
        value.clear();
        inlineText.clear();
      } else if (r.name() == QLatin1String("v")) {
        inV = true;
      } else if (r.name() == QLatin1String("t")) {
        inT = true;
      }
    } else if (tok == QXmlStreamReader::Characters) {
      if (inV)
        value += r.text().toString();
      else if (inT)
        inlineText += r.text().toString();
    } else if (tok == QXmlStreamReader::EndElement) {
      if (r.name() == QLatin1String("v")) {
        inV = false;
      } else if (r.name() == QLatin1String("t")) {
        inT = false;
      } else if (r.name() == QLatin1String("c") && rowIdx >= 0) {
        QString cell = inlineText.isEmpty() ? value : inlineText;
        if (cellType == QLatin1String("s")) {
          const int idx = value.toInt();
          cell = (idx >= 0 && idx < shared.size()) ? shared.at(idx) : QString();
        }
        QStringList &row = (*rows)[rowIdx];
        while (row.size() <= colIdx)
          row.append(QString());
        row[colIdx] = cell;
        ++colIdx;
      }
    }
  }
  return !rows->isEmpty();
}

// Paragraph text from a WordprocessingML/PowerPointML document part:
// w:p/a:p paragraphs, w:t/a:t runs.
QStringList paragraphsFromXml(const QByteArray &xml)
{
  QStringList paras;
  QXmlStreamReader r(xml);
  QString current;
  bool inP = false;
  bool inT = false;
  while (!r.atEnd()) {
    const QXmlStreamReader::TokenType tok = r.readNext();
    if (tok == QXmlStreamReader::StartElement) {
      if (r.name() == QLatin1String("p")) {
        inP = true;
        current.clear();
      } else if (r.name() == QLatin1String("t") && inP) {
        inT = true;
      } else if (inP && r.name() == QLatin1String("tab")) {
        current += QLatin1Char('\t');
      } else if (inP && r.name() == QLatin1String("br")) {
        current += QLatin1Char('\n');
      }
    } else if (tok == QXmlStreamReader::Characters && inT) {
      current += r.text().toString();
    } else if (tok == QXmlStreamReader::EndElement) {
      if (r.name() == QLatin1String("t")) {
        inT = false;
      } else if (r.name() == QLatin1String("p") && inP) {
        paras.append(current.trimmed());
        inP = false;
      }
    }
  }
  return paras;
}

QString extractDocumentText(const QString &path, FileKind kind)
{
  const QHash<QString, QByteArray> parts = unzipEntries(path);
  if (parts.isEmpty())
    return {};
  if (kind == FileKind::Document && suffixOf(path) == QStringLiteral("pptx")) {
    QStringList slideFiles;
    for (const QString &fp : parts.keys()) {
      if (fp.startsWith(QStringLiteral("ppt/slides/slide")) && fp.endsWith(QStringLiteral(".xml")))
        slideFiles.append(fp);
    }
    std::sort(slideFiles.begin(), slideFiles.end());
    QStringList blocks;
    for (int i = 0; i < slideFiles.size(); ++i) {
      const QStringList paras = paragraphsFromXml(parts.value(slideFiles.at(i)));
      QStringList kept;
      for (const QString &p : paras) {
        if (!p.isEmpty())
          kept.append(p);
      }
      if (!kept.isEmpty())
        blocks.append(QStringLiteral("Slide %1\n%2").arg(i + 1).arg(kept.join(QLatin1Char('\n'))));
    }
    return blocks.join(QStringLiteral("\n\n"));
  }
  const QStringList paras = paragraphsFromXml(parts.value(QStringLiteral("word/document.xml")));
  QStringList kept;
  for (const QString &p : paras) {
    if (!p.isEmpty())
      kept.append(p);
  }
  return kept.join(QStringLiteral("\n\n"));
}

QWidget *makeTablePreview(const QString &path, QWidget *parent, const QVector<QStringList> &rows)
{
  int cols = 0;
  for (const QStringList &row : rows)
    cols = qMax(cols, int(row.size()));
  cols = qMin(cols, 64);
  if (rows.isEmpty() || cols == 0) {
    return makeExternalCard(path, parent, QStringLiteral("grid"), QFileInfo(path).fileName(),
                            QStringLiteral("Could not read this spreadsheet."));
  }
  auto *host = new QWidget(parent);
  auto *layout = new QVBoxLayout(host);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);
  auto *table = new QTableWidget(qMin(int(rows.size()) - 1, 1000), cols, host);
  table->setFont(codeFont(10.5));
  table->setFrameShape(QFrame::NoFrame);
  table->setShowGrid(false);
  table->setAlternatingRowColors(true);
  table->setSelectionBehavior(QAbstractItemView::SelectItems);
  table->verticalHeader()->hide();
  table->verticalHeader()->setDefaultSectionSize(22);
  table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
  table->horizontalHeader()->setDefaultSectionSize(120);
  table->horizontalHeader()->setStretchLastSection(true);
  table->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
  {
    QPalette palette = table->palette();
    palette.setColor(QPalette::Base, backdrop::active() ? QColor(Qt::transparent)
                                                         : theme().bgContainer);
    palette.setColor(QPalette::Text, theme().textPrimary);
    palette.setColor(QPalette::AlternateBase, backdrop::active() ? QColor(Qt::transparent)
                                                                 : theme().bgSubtle);
    palette.setColor(QPalette::WindowText, theme().textPrimary);
    table->setPalette(palette);
    QPalette headerPalette = table->horizontalHeader()->palette();
    headerPalette.setColor(QPalette::WindowText, theme().textSecondary);
    table->horizontalHeader()->setPalette(headerPalette);
  }
  const QStringList &header = rows.first();
  for (int c = 0; c < cols; ++c) {
    table->setHorizontalHeaderItem(c, new QTableWidgetItem(c < header.size() ? header.at(c) : QString()));
  }
  const int shown = qMin(int(rows.size()) - 1, 1000);
  for (int r = 0; r < shown; ++r) {
    const QStringList &row = rows.at(r + 1);
    for (int c = 0; c < cols && c < row.size(); ++c)
      table->setItem(r, c, new QTableWidgetItem(row.at(c)));
  }
  layout->addWidget(table, 1);
  if (rows.size() - 1 > shown) {
    auto *note = new QLabel(
        QStringLiteral("Showing first %1 of %2 rows.").arg(shown).arg(rows.size() - 1), host);
    note->setAutoFillBackground(false);
    note->setFont(uiFont(10));
    QPalette palette = note->palette();
    palette.setColor(QPalette::WindowText, theme().textTertiary);
    note->setPalette(palette);
    layout->addWidget(note);
  }
  return host;
}

QWidget *makeTextPreview(const QString &html, QWidget *parent)
{
  auto *edit = new QTextEdit(parent);
  edit->setReadOnly(true);
  edit->setFrameShape(QFrame::NoFrame);
  edit->setFont(uiFont(13));
  edit->setWordWrapMode(QTextOption::WordWrap);
  edit->document()->setDocumentMargin(16);
  {
    QPalette palette = edit->palette();
    palette.setColor(QPalette::Base, backdrop::active() ? QColor(Qt::transparent)
                                                         : theme().bgContainer);
    palette.setColor(QPalette::Text, theme().textPrimary);
    edit->setPalette(palette);
  }
  edit->setPlainText(html);
  return edit;
}

} // namespace

FileKind classifyFile(const QString &path)
{
  const QString sfx = suffixOf(path);
  if (inSet(sfx, {"png", "jpg", "jpeg", "gif", "webp", "bmp", "ico", "svg", "avif", "tif", "tiff"}))
    return FileKind::Image;
  if (sfx == QStringLiteral("pdf"))
    return FileKind::Pdf;
  if (isVideoSuffix(sfx) || isAudioSuffix(sfx))
    return FileKind::Media;
  if (sfx == QStringLiteral("csv") || sfx == QStringLiteral("tsv"))
    return FileKind::Csv;
  if (sfx == QStringLiteral("xlsx") || sfx == QStringLiteral("xlsm"))
    return FileKind::Spreadsheet;
  if (sfx == QStringLiteral("docx") || sfx == QStringLiteral("pptx"))
    return FileKind::Document;
  if (inSet(sfx, {"zip", "tar", "gz", "bz2", "xz", "7z", "rar", "exe", "dll", "so", "dylib", "bin",
                  "dat", "db", "sqlite", "sqlite3", "wasm", "class", "jar", "deb", "rpm", "dmg",
                  "iso", "img", "ttf", "otf", "woff", "woff2", "eot", "pyc", "pyo", "o", "a", "obj",
                  "lib", "xls", "doc", "ppt"}))
    return FileKind::Binary;
  return FileKind::Text;
}

QString fileKindLabel(FileKind kind)
{
  switch (kind) {
  case FileKind::Image:
    return QStringLiteral("Image");
  case FileKind::Pdf:
    return QStringLiteral("PDF document");
  case FileKind::Media:
    return QStringLiteral("Media");
  case FileKind::Csv:
    return QStringLiteral("CSV spreadsheet");
  case FileKind::Spreadsheet:
    return QStringLiteral("Spreadsheet");
  case FileKind::Document:
    return QStringLiteral("Document");
  case FileKind::Binary:
    return QStringLiteral("Binary file");
  case FileKind::Text:
    return QStringLiteral("Text file");
  }
  return QStringLiteral("File");
}

QString fileTypeIcon(const QString &path, bool isDir)
{
  if (isDir)
    return QStringLiteral("folder");
  const QString sfx = suffixOf(path);
  switch (classifyFile(path)) {
  case FileKind::Image:
    return QStringLiteral("image");
  case FileKind::Media:
    return QStringLiteral("play");
  case FileKind::Csv:
  case FileKind::Spreadsheet:
    return QStringLiteral("grid");
  case FileKind::Pdf:
  case FileKind::Document:
    return QStringLiteral("file");
  case FileKind::Binary:
    return QStringLiteral("files");
  case FileKind::Text:
    break;
  }
  if (inSet(sfx, {"json", "yaml", "yml", "toml", "xml", "ini", "cfg", "conf", "env", "properties"}))
    return QStringLiteral("settings");
  if (inSet(sfx, {"cpp", "c", "h", "hpp", "hh", "cxx", "cc", "cs", "java", "kt", "kts", "scala",
                  "rs", "go", "py", "rb", "php", "pl", "pm", "lua", "sh", "bash", "zsh", "fish",
                  "js", "mjs", "cjs", "ts", "tsx", "jsx", "vue", "swift", "dart", "r", "jl", "sql",
                  "ex", "exs", "erl", "clj", "hs", "ml", "fs", "vb", "html", "htm", "css", "scss"}))
    return QStringLiteral("code");
  return QStringLiteral("file");
}

QString humanFileSize(qint64 bytes)
{
  if (bytes < 1024)
    return QStringLiteral("%1 B").arg(bytes);
  if (bytes < 1024 * 1024)
    return QStringLiteral("%1 KB").arg(qreal(bytes) / 1024.0, 0, 'f', 1);
  if (bytes < 1024 * 1024 * 1024)
    return QStringLiteral("%1 MB").arg(qreal(bytes) / (1024.0 * 1024.0), 0, 'f', 1);
  return QStringLiteral("%1 GB").arg(qreal(bytes) / (1024.0 * 1024.0 * 1024.0), 0, 'f', 2);
}

QWidget *makeFilePreview(const QString &path, QWidget *parent)
{
  const FileKind kind = classifyFile(path);
  const QFileInfo info(path);
  const QString name = info.fileName();
  const QString meta = QStringLiteral("%1 · %2").arg(fileKindLabel(kind), humanFileSize(info.size()));
  switch (kind) {
  case FileKind::Text:
    return makeExternalCard(path, parent, QStringLiteral("file"), name,
                            meta + QStringLiteral("\n\nThis text file could not be opened in the "
                                                  "editor. Open it in its default application."));
  case FileKind::Image:
    return makeImagePreview(path, parent);
  case FileKind::Pdf:
#ifdef LAZYCODER_WEBENGINE
    {
      auto *view = new QWebEngineView(parent);
      view->load(QUrl::fromLocalFile(path));
      return view;
    }
#else
    return makeExternalCard(path, parent, QStringLiteral("file"), name,
                            meta + QStringLiteral("\n\nPDF preview isn't available in this build. "
                                                  "Open it in your default PDF viewer."));
#endif
  case FileKind::Media: {
#ifdef LAZYCODER_WEBENGINE
    const bool video = isVideoSuffix(suffixOf(path));
    const QString src = QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded);
    const QString html = video
        ? QStringLiteral("<!doctype html><html><body style='margin:0;background:#111;"
                         "display:flex;align-items:center;justify-content:center;height:100vh'>"
                         "<video controls style='max-width:100%;max-height:100%' src='%1'></video>"
                         "</body></html>")
              .arg(src)
        : QStringLiteral("<!doctype html><html><body style='margin:0;background:#111;"
                         "display:flex;align-items:center;justify-content:center;height:100vh'>"
                         "<audio controls style='width:80%' src='%1'></audio></body></html>")
              .arg(src);
    auto *view = new QWebEngineView(parent);
    view->setHtml(html, QUrl::fromLocalFile(info.absolutePath() + QStringLiteral("/")));
    return view;
#else
    return makeExternalCard(path, parent, QStringLiteral("play"), name,
                            meta + QStringLiteral("\n\nMedia preview isn't available in this "
                                                  "build. Open it in your default media player."));
#endif
  }
  case FileKind::Csv: {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
      break;
    const QString text = QString::fromUtf8(file.read(4 * 1024 * 1024));
    return makeTablePreview(path, parent,
                            parseDelimited(text, suffixOf(path) == QStringLiteral("tsv")
                                                     ? QLatin1Char('\t')
                                                     : QLatin1Char(',')));
  }
  case FileKind::Spreadsheet: {
    QVector<QStringList> rows;
    if (parseXlsx(path, &rows))
      return makeTablePreview(path, parent, rows);
    break;
  }
  case FileKind::Document: {
    const QString text = extractDocumentText(path, kind);
    if (!text.isEmpty())
      return makeTextPreview(text, parent);
    break;
  }
  case FileKind::Binary:
    break;
  }
  const QString iconName = fileTypeIcon(path, false);
  return makeExternalCard(
      path, parent, iconName, name,
      meta + QStringLiteral("\n\nThis file type can't be previewed here. Open it in its "
                            "default application to view it."));
}

} // namespace lazycoder
