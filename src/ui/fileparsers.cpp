#include "ui/fileparsers.h"

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QXmlStreamReader>

#ifdef LAZYCODER_ZIP_SUPPORT
#include <zlib.h>
#endif

#include <algorithm>
#include <cmath>

namespace lazycoder {

namespace {

constexpr int kMaxXmlDepth = 128;
constexpr qint64 kMaxImagePixels = 48LL * 1000 * 1000;

bool deepXmlOk(int depth) { return depth <= kMaxXmlDepth; }

QString attrCI(const QXmlStreamAttributes &attrs, const QString &localName)
{
  for (const QXmlStreamAttribute &a : attrs) {
    if (a.name() == localName || a.qualifiedName().endsWith(QLatin1Char(':') + localName))
      return a.value().toString();
  }
  return {};
}

QString resolveTarget(const QString &baseDir, const QString &target)
{
  QString t = target;
  if (t.startsWith(QLatin1Char('/')))
    return t.mid(1);
  const QString combined = baseDir.isEmpty() ? t : baseDir + QLatin1Char('/') + t;
  return QDir::cleanPath(combined);
}

QString partDir(const QString &partPath)
{
  const int slash = partPath.lastIndexOf(QLatin1Char('/'));
  return slash < 0 ? QString() : partPath.left(slash);
}

QHash<QString, QString> parseRels(const QByteArray &xml, const QString &partPath, int *depthError = nullptr)
{
  QHash<QString, QString> rels;
  if (xml.isEmpty()) return rels;
  QXmlStreamReader r(xml);
  int depth = 0;
  const QString base = partDir(partPath);
  while (!r.atEnd()) {
    const auto tok = r.readNext();
    if (tok == QXmlStreamReader::StartElement) {
      if (!deepXmlOk(++depth)) {
        if (depthError) *depthError = 1;
        break;
      }
      if (r.name() == QLatin1String("Relationship")) {
        const QString id = r.attributes().value(QLatin1String("Id")).toString();
        const QString target = r.attributes().value(QLatin1String("Target")).toString();
        if (!id.isEmpty() && !target.isEmpty() && !target.contains(QStringLiteral("://")))
          rels.insert(id, resolveTarget(base, target));
      }
    } else if (tok == QXmlStreamReader::EndElement) {
      --depth;
    }
  }
  return rels;
}

QImage decodeBoundedImage(const QByteArray &bytes, int maxDim = 2048)
{
  QBuffer buffer;
  buffer.setData(bytes);
  buffer.open(QIODevice::ReadOnly);
  QImageReader reader(&buffer);
  const QSize size = reader.size();
  if (size.isValid() && size.width() > 0 && size.height() > 0) {
    if (qint64(size.width()) * qint64(size.height()) > kMaxImagePixels) return {};
    if (qMax(size.width(), size.height()) > maxDim)
      reader.setScaledSize(size.scaled(maxDim, maxDim, Qt::KeepAspectRatio));
  }
  const QImage image = reader.read();
  if (image.isNull()) return {};
  if (qint64(image.width()) * qint64(image.height()) > kMaxImagePixels) return {};
  return image;
}

QString escapeHtml(const QString &text)
{
  QString out;
  out.reserve(text.size() + 16);
  for (const QChar c : text) {
    if (c == QLatin1Char('&')) out += QStringLiteral("&amp;");
    else if (c == QLatin1Char('<')) out += QStringLiteral("&lt;");
    else if (c == QLatin1Char('>')) out += QStringLiteral("&gt;");
    else if (c == QLatin1Char('"')) out += QStringLiteral("&quot;");
    else if (c == QLatin1Char('\n')) out += QStringLiteral("<br/>");
    else out += c;
  }
  return out;
}

void setCellValue(QHash<qint64, QString> &map, qint64 key, const QString &value, bool *truncated,
                  qsizetype maxEntries = 2000000)
{
  if (!map.contains(key) && map.size() >= maxEntries) {
    if (truncated) *truncated = true;
    return;
  }
  map.insert(key, value);
}

qint64 cellKey(int row, int col) { return (qint64(row) << 20) | qint64(col); }

} // namespace

QString excelColumnName(int col)
{
  if (col < 0) return {};
  QString name;
  int n = col + 1;
  while (n > 0) {
    const int rem = (n - 1) % 26;
    name.prepend(QChar(QLatin1Char('A').unicode() + rem));
    n = (n - 1) / 26;
  }
  return name;
}

// ---------------------------------------------------------------------- ZIP

namespace {

struct ZipCentralEntry {
  QString name;
  quint16 flags = 0;
  quint16 method = 0;
  quint32 compSize = 0;
  quint32 uncompSize = 0;
  quint32 localOffset = 0;
};

struct ZipDirectory {
  QVector<ZipCentralEntry> entries;
  bool truncated = false;
  bool valid = false;
};

quint16 zipU16(const QByteArray &bytes, qsizetype off)
{
  if (off < 0 || off + 2 > bytes.size()) return 0;
  return quint16(quint8(bytes.at(off)) | (quint16(quint8(bytes.at(off + 1))) << 8));
}

quint32 zipU32(const QByteArray &bytes, qsizetype off)
{
  if (off < 0 || off + 4 > bytes.size()) return 0;
  return quint32(quint8(bytes.at(off))) | (quint32(quint8(bytes.at(off + 1))) << 8)
      | (quint32(quint8(bytes.at(off + 2))) << 16)
      | (quint32(quint8(bytes.at(off + 3))) << 24);
}

// Locate the end-of-central-directory record by reading only the archive
// tail (max 64 KiB + 22 bytes). Never loads the whole archive.
bool findZipEocd(QFile &file, qint64 fileSize, qint64 *tailStart, QByteArray *tail,
                 qsizetype *eocd)
{
  if (fileSize < 22) return false;
  const qint64 tailLen = qMin<qint64>(fileSize, 65557);
  const qint64 start = fileSize - tailLen;
  if (!file.seek(start)) return false;
  const QByteArray bytes = file.read(tailLen);
  if (bytes.size() < 22) return false;
  for (qsizetype i = bytes.size() - 22; i >= 0; --i) {
    if (zipU32(bytes, i) == 0x06054b50) {
      if (tailStart) *tailStart = start;
      if (tail) *tail = bytes;
      if (eocd) *eocd = i;
      return true;
    }
  }
  return false;
}

ZipDirectory readZipDirectory(const QString &path, int maxEntries)
{
  ZipDirectory dir;
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return dir;
  const qint64 fileSize = file.size();
  QByteArray tail;
  qsizetype eocd = -1;
  if (!findZipEocd(file, fileSize, nullptr, &tail, &eocd)) return dir;
  const qint64 cdOffset = zipU32(tail, eocd + 16);
  const int count = zipU16(tail, eocd + 10);
  const qint64 cdSize = zipU32(tail, eocd + 12);
  dir.valid = true;
  if (cdOffset < 0 || cdOffset >= fileSize || count <= 0) return dir;
  qint64 readLen = cdSize > 0 ? cdSize : fileSize - cdOffset;
  readLen = qMin<qint64>(readLen, fileSize - cdOffset);
  constexpr qint64 kMaxCentralDirectory = 16LL * 1024 * 1024;
  readLen = qMin<qint64>(readLen, kMaxCentralDirectory);
  if (readLen <= 0 || !file.seek(cdOffset)) return dir;
  const QByteArray cdBytes = file.read(readLen);
  if (cdBytes.size() < 46) return dir;
  qsizetype cd = 0;
  for (int e = 0; e < count; ++e) {
    if (dir.entries.size() >= maxEntries) {
      dir.truncated = true;
      break;
    }
    if (cd + 46 > cdBytes.size() || zipU32(cdBytes, cd) != 0x02014b50) break;
    ZipCentralEntry entry;
    entry.flags = zipU16(cdBytes, cd + 8);
    entry.method = zipU16(cdBytes, cd + 10);
    entry.compSize = zipU32(cdBytes, cd + 20);
    entry.uncompSize = zipU32(cdBytes, cd + 24);
    const quint16 nameLen = zipU16(cdBytes, cd + 28);
    const quint16 extraLen = zipU16(cdBytes, cd + 30);
    const quint16 commentLen = zipU16(cdBytes, cd + 32);
    entry.localOffset = zipU32(cdBytes, cd + 42);
    if (cd + 46 + nameLen > cdBytes.size()) break;
    entry.name = QString::fromUtf8(cdBytes.mid(cd + 46, nameLen));
    cd += 46 + nameLen + extraLen + commentLen;
    dir.entries.append(entry);
  }
  return dir;
}

} // namespace

QVector<ZipEntryInfo> listZip(const QString &path, int maxEntries, bool *truncated)
{
  if (truncated) *truncated = false;
  QVector<ZipEntryInfo> out;
  const ZipDirectory dir = readZipDirectory(path, maxEntries);
  if (truncated) *truncated = dir.truncated;
  out.reserve(dir.entries.size());
  for (const ZipCentralEntry &e : dir.entries) {
    out.append(ZipEntryInfo{e.name, e.compSize, e.uncompSize,
                            e.name.endsWith(QLatin1Char('/'))});
  }
  return out;
}

ArchiveContents readZipBounded(const QString &path, qint64 maxTotalBytes, int maxEntries)
{
  ArchiveContents result;
#ifndef LAZYCODER_ZIP_SUPPORT
  Q_UNUSED(path)
  Q_UNUSED(maxTotalBytes)
  Q_UNUSED(maxEntries)
  result.error = QStringLiteral("ZIP support is not available in this build.");
  return result;
#else
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    result.error = QStringLiteral("Could not open the file.");
    return result;
  }
  const qint64 fileSize = file.size();
  if (fileSize > 256LL * 1024 * 1024) {
    result.error = QStringLiteral("The archive is too large to preview.");
    return result;
  }
  QByteArray tail;
  qsizetype eocd = -1;
  if (!findZipEocd(file, fileSize, nullptr, &tail, &eocd)) {
    result.error = QStringLiteral("This is not a valid ZIP archive.");
    return result;
  }
  const qint64 cdOffset = zipU32(tail, eocd + 16);
  const int count = zipU16(tail, eocd + 10);
  const qint64 cdSize = zipU32(tail, eocd + 12);
  if (cdOffset < 0 || cdOffset >= fileSize) {
    result.error = QStringLiteral("This is not a valid ZIP archive.");
    return result;
  }
  if (count <= 0) {
    result.listing = listZip(path, maxEntries);
    return result;
  }
  qint64 cdReadLen = cdSize > 0 ? cdSize : fileSize - cdOffset;
  cdReadLen = qMin<qint64>(cdReadLen, fileSize - cdOffset);
  cdReadLen = qMin<qint64>(cdReadLen, 16LL * 1024 * 1024);
  if (cdReadLen < 46 || !file.seek(cdOffset)) {
    result.error = QStringLiteral("This is not a valid ZIP archive.");
    return result;
  }
  const QByteArray cdBytes = file.read(cdReadLen);
  qsizetype cd = 0;
  qint64 totalInflated = 0;
  int processed = 0;
  for (int e = 0; e < count; ++e) {
    if (processed >= maxEntries) break;
    ++processed;
    if (cd + 46 > cdBytes.size() || zipU32(cdBytes, cd) != 0x02014b50) break;
    const quint16 method = zipU16(cdBytes, cd + 10);
    const quint32 compSize = zipU32(cdBytes, cd + 20);
    const quint32 uncompSize = zipU32(cdBytes, cd + 24);
    const quint16 nameLen = zipU16(cdBytes, cd + 28);
    const quint16 extraLen = zipU16(cdBytes, cd + 30);
    const quint16 commentLen = zipU16(cdBytes, cd + 32);
    const quint32 localOffset = zipU32(cdBytes, cd + 42);
    if (cd + 46 + nameLen > cdBytes.size()) break;
    const QString name = QString::fromUtf8(cdBytes.mid(cd + 46, nameLen));
    cd += 46 + nameLen + extraLen + commentLen;
    if (uncompSize > quint32(maxTotalBytes) || totalInflated + uncompSize > maxTotalBytes)
      continue;
    if (compSize > quint32(maxTotalBytes)) continue;
    if (qint64(localOffset) + 30 > fileSize) continue;
    if (!file.seek(localOffset)) continue;
    const QByteArray local = file.read(30);
    if (local.size() < 30 || zipU32(local, 0) != 0x04034b50) continue;
    const qint64 dataOff = qint64(localOffset) + 30 + zipU16(local, 26) + zipU16(local, 28);
    if (dataOff < 0 || dataOff + qint64(compSize) > fileSize) continue;
    if (!file.seek(dataOff)) continue;
    const QByteArray comp = file.read(compSize);
    if (comp.size() != qsizetype(compSize)) continue;
    QByteArray data;
    if (method == 0) {
      data = comp.left(int(qMin<qint64>(comp.size(), maxTotalBytes - totalInflated)));
    } else if (method == 8) {
      const qint64 allowed = qMin<qint64>(uncompSize, maxTotalBytes - totalInflated);
      if (allowed <= 0) continue;
      data.resize(int(allowed));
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
    totalInflated += data.size();
    if (totalInflated > maxTotalBytes) break;
    result.entries.insert(name, data);
  }
  result.listing = listZip(path, maxEntries);
  return result;
#endif
}

// -------------------------------------------------------------------- DOCX

WordDocument parseDocx(const QString &path)
{
  WordDocument doc;
  const ArchiveContents archive = readZipBounded(path);
  if (!archive.entries.contains(QStringLiteral("word/document.xml"))) {
    doc.error = archive.error.isEmpty() ? QStringLiteral("This Word file is damaged or not a .docx document.")
                                        : archive.error;
    return doc;
  }
  const QHash<QString, QString> rels = parseRels(
      archive.entries.value(QStringLiteral("word/_rels/document.xml.rels")),
      QStringLiteral("word/document.xml"));

  QStringList body;
  QString paraHtml;
  QString cellHtml;
  QString rowHtml;
  QString tableHtml;
  QString runText;
  QString runLink;
  bool inTable = false;
  bool inCell = false;
  bool inRun = false;
  bool inRunProps = false;
  bool inText = false;
  bool runBold = false;
  bool runItalic = false;
  bool runUnderline = false;
  int headingLevel = 0;
  bool listItem = false;
  bool listOrdered = false;
  bool listOpen = false;
  int listKind = 0; // 1 ul, 2 ol
  QString currentLink;

  // Image media referenced from the document, bounded.
  for (auto it = archive.entries.constBegin(); it != archive.entries.constEnd(); ++it) {
    if (it.key().startsWith(QStringLiteral("word/media/")))
      doc.media.insert(it.key(), it.value());
  }

  QXmlStreamReader r(archive.entries.value(QStringLiteral("word/document.xml")));
  int depth = 0;
  const auto flushRun = [&] {
    if (!inRun || runText.isEmpty()) {
      runText.clear();
      return;
    }
    QString piece = escapeHtml(runText);
    if (!piece.isEmpty()) {
      if (runBold && runItalic) piece = QStringLiteral("<b><i>%1</i></b>").arg(piece);
      else if (runBold) piece = QStringLiteral("<b>%1</b>").arg(piece);
      else if (runItalic) piece = QStringLiteral("<i>%1</i>").arg(piece);
      else if (runUnderline) piece = QStringLiteral("<u>%1</u>").arg(piece);
      if (!runLink.isEmpty())
        piece = QStringLiteral("<a href=\"%1\">%2</a>").arg(escapeHtml(runLink), piece);
      if (inCell) cellHtml += piece;
      else paraHtml += piece;
    }
    runText.clear();
  };
  const auto closeList = [&] {
    if (!listOpen) return;
    body.append(listKind == 2 ? QStringLiteral("</ol>") : QStringLiteral("</ul>"));
    listOpen = false;
    listKind = 0;
  };
  const auto finishParagraph = [&] {
    flushRun();
    if (inCell) {
      cellHtml += QStringLiteral("<p>") + paraHtml + QStringLiteral("</p>");
      paraHtml.clear();
      headingLevel = 0;
      listItem = false;
      return;
    }
    if (headingLevel > 0) {
      closeList();
      const int level = qBound(1, headingLevel, 6);
      body.append(QStringLiteral("<h%1>%2</h%1>").arg(level).arg(paraHtml));
    } else if (listItem) {
      if (!listOpen || listKind != (listOrdered ? 2 : 1)) {
        closeList();
        listKind = listOrdered ? 2 : 1;
        body.append(listKind == 2 ? QStringLiteral("<ol>") : QStringLiteral("<ul>"));
        listOpen = true;
      }
      body.append(QStringLiteral("<li>%1</li>").arg(paraHtml));
    } else {
      closeList();
      if (!paraHtml.trimmed().isEmpty())
        body.append(QStringLiteral("<p>%1</p>").arg(paraHtml));
    }
    paraHtml.clear();
    headingLevel = 0;
    listItem = false;
    listOrdered = false;
  };

  while (!r.atEnd()) {
    const auto tok = r.readNext();
    if (tok == QXmlStreamReader::StartElement) {
      if (!deepXmlOk(++depth)) {
        doc.error = QStringLiteral("The document XML is nested too deeply to preview.");
        return doc;
      }
      const QString name = r.name().toString();
      if (name == QStringLiteral("tbl")) {
        closeList();
        inTable = true;
        tableHtml = QStringLiteral("<table border=\"1\" cellspacing=\"0\" cellpadding=\"4\">");
      } else if (name == QStringLiteral("tr")) {
        rowHtml = QStringLiteral("<tr>");
      } else if (name == QStringLiteral("tc")) {
        inCell = true;
        cellHtml.clear();
        paraHtml.clear();
      } else if (name == QStringLiteral("p")) {
        if (!inTable || inCell) {
          paraHtml.clear();
          headingLevel = 0;
          listItem = false;
          listOrdered = false;
        }
      } else if (name == QStringLiteral("pStyle")) {
        const QString val = attrCI(r.attributes(), QStringLiteral("val"));
        static const QRegularExpression headingRe(QStringLiteral("^Heading\\s*(\\d)"),
                                                  QRegularExpression::CaseInsensitiveOption);
        const auto m = headingRe.match(val);
        if (m.hasMatch()) headingLevel = m.captured(1).toInt();
        else if (val.compare(QStringLiteral("Title"), Qt::CaseInsensitive) == 0) headingLevel = 1;
        if (val.contains(QStringLiteral("ListNumber"), Qt::CaseInsensitive)) listOrdered = true;
        if (val.contains(QStringLiteral("List"), Qt::CaseInsensitive)) listItem = true;
      } else if (name == QStringLiteral("numPr")) {
        listItem = true;
      } else if (name == QStringLiteral("hyperlink")) {
        const QString id = attrCI(r.attributes(), QStringLiteral("id"));
        currentLink = rels.value(id);
      } else if (name == QStringLiteral("r")) {
        inRun = true;
        inRunProps = false;
        runBold = false;
        runItalic = false;
        runUnderline = false;
        runLink = currentLink;
        runText.clear();
      } else if (name == QStringLiteral("rPr")) {
        inRunProps = true;
      } else if (name == QStringLiteral("b") && inRunProps) {
        const QString v = attrCI(r.attributes(), QStringLiteral("val"));
        runBold = v.isEmpty() || (v != QStringLiteral("0") && v.compare(QStringLiteral("false"), Qt::CaseInsensitive) != 0);
      } else if (name == QStringLiteral("i") && inRunProps) {
        const QString v = attrCI(r.attributes(), QStringLiteral("val"));
        runItalic = v.isEmpty() || (v != QStringLiteral("0") && v.compare(QStringLiteral("false"), Qt::CaseInsensitive) != 0);
      } else if (name == QStringLiteral("u") && inRunProps) {
        const QString v = attrCI(r.attributes(), QStringLiteral("val"));
        runUnderline = v != QStringLiteral("none");
      } else if (name == QStringLiteral("t")) {
        inText = true;
      } else if (name == QStringLiteral("br") && inRun) {
        runText += QLatin1Char('\n');
      } else if (name == QStringLiteral("tab") && inRun) {
        runText += QStringLiteral("    ");
      } else if (name == QStringLiteral("blip")) {
        const QString embed = attrCI(r.attributes(), QStringLiteral("embed"));
        const QString target = rels.value(embed);
        if (!target.isEmpty() && doc.media.contains(target)) {
          const QString imgHtml =
              QStringLiteral("<img src=\"lazycoder-doc-media:%1\"/>").arg(escapeHtml(target));
          if (inCell) cellHtml += imgHtml;
          else paraHtml += imgHtml;
        }
      }
    } else if (tok == QXmlStreamReader::Characters) {
      if (inText && inRun) runText += r.text().toString();
    } else if (tok == QXmlStreamReader::EndElement) {
      --depth;
      const QString name = r.name().toString();
      if (name == QStringLiteral("r")) {
        flushRun();
        inRun = false;
      } else if (name == QStringLiteral("rPr")) {
        inRunProps = false;
      } else if (name == QStringLiteral("t")) {
        inText = false;
      } else if (name == QStringLiteral("hyperlink")) {
        currentLink.clear();
      } else if (name == QStringLiteral("p")) {
        if (!inTable || inCell) finishParagraph();
      } else if (name == QStringLiteral("tc")) {
        flushRun();
        rowHtml += QStringLiteral("<td valign=\"top\">%1</td>").arg(cellHtml.trimmed().isEmpty()
                                                                        ? QStringLiteral("&nbsp;")
                                                                        : cellHtml);
        inCell = false;
        cellHtml.clear();
      } else if (name == QStringLiteral("tr")) {
        tableHtml += rowHtml + QStringLiteral("</tr>");
        rowHtml.clear();
      } else if (name == QStringLiteral("tbl")) {
        closeList();
        tableHtml += QStringLiteral("</table>");
        body.append(tableHtml);
        tableHtml.clear();
        inTable = false;
      }
    }
  }
  if (r.hasError() && !deepXmlOk(kMaxXmlDepth)) {
    doc.error = QStringLiteral("The document XML could not be parsed.");
    return doc;
  }
  closeList();
  const QString styles = QStringLiteral(
      "<style>body{font-family:sans-serif;color:#ddd;background:transparent;}"
      "h1,h2,h3,h4,h5,h6{margin:14px 0 6px;}p{margin:6px 0;}table{border-collapse:collapse;}"
      "td,th{padding:4px 6px;border:1px solid #555;}a{color:#fcc773;}</style>");
  doc.html = QStringLiteral("<html><head>%1</head><body>%2</body></html>")
                 .arg(styles, body.join(QLatin1Char('\n')));
  return doc;
}

// -------------------------------------------------------------------- PPTX

PresentationData parsePptx(const QString &path)
{
  PresentationData pres;
  const ArchiveContents archive = readZipBounded(path);
  if (archive.entries.isEmpty()) {
    pres.error = archive.error.isEmpty() ? QStringLiteral("This PowerPoint file is damaged or not a .pptx document.")
                                         : archive.error;
    return pres;
  }
  // Slide size from presentation.xml (EMU).
  if (archive.entries.contains(QStringLiteral("ppt/presentation.xml"))) {
    QXmlStreamReader r(archive.entries.value(QStringLiteral("ppt/presentation.xml")));
    int depth = 0;
    while (!r.atEnd()) {
      const auto tok = r.readNext();
      if (tok == QXmlStreamReader::StartElement) {
        if (!deepXmlOk(++depth)) break;
        if (r.name() == QLatin1String("sldSz")) {
          const double cx = r.attributes().value(QLatin1String("cx")).toDouble();
          const double cy = r.attributes().value(QLatin1String("cy")).toDouble();
          if (cx > 0 && cy > 0) {
            pres.emuWidth = cx;
            pres.emuHeight = cy;
          }
        }
      } else if (tok == QXmlStreamReader::EndElement) {
        --depth;
      }
    }
  }
  struct SlideFile {
    int number = 0;
    QString path;
  };
  QVector<SlideFile> slideFiles;
  static const QRegularExpression slideRe(QStringLiteral("^ppt/slides/slide(\\d+)\\.xml$"));
  for (auto it = archive.entries.constBegin(); it != archive.entries.constEnd(); ++it) {
    const auto m = slideRe.match(it.key());
    if (m.hasMatch()) slideFiles.append(SlideFile{m.captured(1).toInt(), it.key()});
  }
  std::sort(slideFiles.begin(), slideFiles.end(),
            [](const SlideFile &a, const SlideFile &b) { return a.number < b.number; });
  if (slideFiles.isEmpty()) {
    pres.error = QStringLiteral("This presentation has no slides to preview.");
    return pres;
  }
  for (const SlideFile &sf : slideFiles) {
    SlideData slide;
    const QByteArray xml = archive.entries.value(sf.path);
    const QString relsPath = partDir(sf.path) + QStringLiteral("/_rels/")
        + QFileInfo(sf.path).fileName() + QStringLiteral(".rels");
    const QHash<QString, QString> rels = parseRels(archive.entries.value(relsPath), sf.path);
    QString notesPath;
    for (auto it = rels.constBegin(); it != rels.constEnd(); ++it) {
      if (it.value().contains(QStringLiteral("notesSlide"))) {
        notesPath = it.value();
        break;
      }
    }
    QXmlStreamReader r(xml);
    int depth = 0;
    bool shapeActive = false;
    bool shapeIsPic = false;
    bool inXfrm = false;
    bool inTxBody = false;
    bool inText = false;
    SlideShape shape;
    while (!r.atEnd()) {
      const auto tok = r.readNext();
      if (tok == QXmlStreamReader::StartElement) {
        if (!deepXmlOk(++depth)) {
          pres.error = QStringLiteral("The slide XML is nested too deeply to preview.");
          return pres;
        }
        const QString name = r.name().toString();
        if (name == QStringLiteral("sp") || name == QStringLiteral("pic")) {
          shapeActive = true;
          shapeIsPic = name == QStringLiteral("pic");
          shape = SlideShape{};
          shape.image = false;
          inXfrm = false;
          inTxBody = false;
        } else if (name == QStringLiteral("xfrm")) {
          inXfrm = true;
        } else if (name == QStringLiteral("off") && inXfrm) {
          shape.rect.moveTo(r.attributes().value(QLatin1String("x")).toDouble(),
                            r.attributes().value(QLatin1String("y")).toDouble());
        } else if (name == QStringLiteral("ext") && inXfrm) {
          shape.rect.setWidth(r.attributes().value(QLatin1String("cx")).toDouble());
          shape.rect.setHeight(r.attributes().value(QLatin1String("cy")).toDouble());
        } else if (name == QStringLiteral("txBody")) {
          inTxBody = true;
        } else if (name == QStringLiteral("p") && inTxBody) {
          if (!shape.text.isEmpty()) shape.text += QLatin1Char('\n');
        } else if (name == QStringLiteral("t") && inTxBody) {
          inText = true;
        } else if (name == QStringLiteral("blip")) {
          const QString embed = attrCI(r.attributes(), QStringLiteral("embed"));
          const QString target = rels.value(embed);
          if (!target.isEmpty() && archive.entries.contains(target)) {
            const QImage image = decodeBoundedImage(archive.entries.value(target));
            if (!image.isNull()) {
              shape.image = true;
              shape.picture = image;
              shapeIsPic = true;
            }
          }
        } else if (name == QStringLiteral("spPr") || name == QStringLiteral("grpSpPr")) {
          // xfrm only counts inside the shape properties, so reset on end.
        }
      } else if (tok == QXmlStreamReader::Characters) {
        if (inText && inTxBody) shape.text += r.text().toString();
      } else if (tok == QXmlStreamReader::EndElement) {
        --depth;
        const QString name = r.name().toString();
        if (name == QStringLiteral("xfrm")) {
          inXfrm = false;
        } else if (name == QStringLiteral("txBody")) {
          inTxBody = false;
        } else if (name == QStringLiteral("t")) {
          inText = false;
        } else if ((name == QStringLiteral("sp") || name == QStringLiteral("pic")) && shapeActive) {
          shapeActive = false;
          const bool hasRect = shape.rect.width() > 0 && shape.rect.height() > 0;
          if (hasRect && (shape.image || !shape.text.trimmed().isEmpty())) {
            if (!shape.image) shape.text = shape.text.trimmed();
            slide.shapes.append(shape);
          }
          Q_UNUSED(shapeIsPic);
        }
      }
    }
    if (!notesPath.isEmpty() && archive.entries.contains(notesPath)) {
      QXmlStreamReader nr(archive.entries.value(notesPath));
      int nd = 0;
      bool nt = false;
      while (!nr.atEnd()) {
        const auto tok = nr.readNext();
        if (tok == QXmlStreamReader::StartElement) {
          if (!deepXmlOk(++nd)) break;
          if (nr.name() == QLatin1String("p")) {
            if (!slide.notes.isEmpty()) slide.notes += QLatin1Char('\n');
          } else if (nr.name() == QLatin1String("t")) {
            nt = true;
          }
        } else if (tok == QXmlStreamReader::Characters) {
          if (nt) slide.notes += nr.text().toString();
        } else if (tok == QXmlStreamReader::EndElement) {
          --nd;
          if (nr.name() == QLatin1String("t")) nt = false;
        }
      }
      slide.notes = slide.notes.trimmed();
    }
    pres.slides.append(slide);
  }
  return pres;
}

// --------------------------------------------------------------- XLSX / CSV

namespace {

struct XfStyle {
  int numFmtId = 0;
  int fontId = 0;
  int fillId = 0;
  QString align;
};

struct FontInfo {
  bool bold = false;
  bool italic = false;
  bool hasColor = false;
  QColor color;
};

bool isBuiltinDateFormat(int id)
{
  return (id >= 14 && id <= 22) || (id >= 27 && id <= 36) || (id >= 45 && id <= 47)
      || (id >= 50 && id <= 58);
}

bool isDateFormatCode(const QString &code)
{
  QString stripped = code;
  stripped.remove(QRegularExpression(QStringLiteral("\"[^\"]*\"")));
  stripped.remove(QRegularExpression(QStringLiteral("\\[[^\\]]*\\]")));
  stripped.remove(QRegularExpression(QStringLiteral("\\\\.*")));
  if (stripped.contains(QLatin1Char('%')) || stripped.contains(QLatin1Char('#'))
      || stripped.contains(QLatin1Char('0')))
    return false;
  return stripped.contains(QLatin1Char('y'), Qt::CaseInsensitive)
      || stripped.contains(QLatin1Char('d'), Qt::CaseInsensitive)
      || stripped.contains(QLatin1Char('h'), Qt::CaseInsensitive)
      || stripped.contains(QLatin1Char('s'), Qt::CaseInsensitive);
}

QString formatDateSerial(double serial, const QString &code, bool date1904)
{
  if (!std::isfinite(serial) || serial < 0) return QString::number(serial);
  QDate base = date1904 ? QDate(1904, 1, 1) : QDate(1899, 12, 30);
  const int days = int(std::floor(serial));
  const double frac = serial - days;
  QDate date = base.addDays(days);
  const int totalSec = int(std::llround(frac * 86400.0));
  const QTime time = QTime(0, 0).addSecs(totalSec % 86400);
  const QString c = code.toLower();
  const bool hasTime = c.contains(QLatin1Char('h')) || c.contains(QLatin1Char('s'))
      || c.contains(QStringLiteral("am/pm"));
  const bool hasDate = c.contains(QLatin1Char('y')) || c.contains(QLatin1Char('d'))
      || (c.contains(QLatin1Char('m')) && !hasTime);
  QString out;
  if (hasDate && hasTime) out = date.toString(QStringLiteral("M/d/yy h:mm"));
  else if (hasDate) out = date.toString(QStringLiteral("MM-dd-yy"));
  else if (hasTime) {
    if (c.contains(QStringLiteral("am/pm")))
      out = time.toString(QStringLiteral("h:mm:ss AP"));
    else if (c.contains(QLatin1Char('s')))
      out = time.toString(QStringLiteral("hh:mm:ss"));
    else
      out = time.toString(QStringLiteral("h:mm"));
  } else {
    out = date.toString(QStringLiteral("MM-dd-yy"));
  }
  return out;
}

QString formatNumberValue(double value, const QString &code, int builtinId, bool isDate, bool date1904)
{
  if (isDate || isBuiltinDateFormat(builtinId)) {
    QString fmt = code;
    if (builtinId == 14) fmt = QStringLiteral("MM-dd-yy");
    else if (builtinId == 15) fmt = QStringLiteral("d-MMM-yy");
    else if (builtinId == 16) fmt = QStringLiteral("d-MMM");
    else if (builtinId == 17) fmt = QStringLiteral("MMM-yy");
    else if (builtinId == 18) fmt = QStringLiteral("h:mm AP");
    else if (builtinId == 19) fmt = QStringLiteral("h:mm:ss AP");
    else if (builtinId == 20) fmt = QStringLiteral("h:mm");
    else if (builtinId == 21) fmt = QStringLiteral("h:mm:ss");
    else if (builtinId == 22) fmt = QStringLiteral("M/d/yy h:mm");
    return formatDateSerial(value, fmt.isEmpty() ? QStringLiteral("MM-dd-yy") : fmt, date1904);
  }
  const QString fmt = code.trimmed();
  if (fmt.isEmpty() || fmt.compare(QStringLiteral("General"), Qt::CaseInsensitive) == 0)
    return QString::number(value, 'g', 12);
  if (fmt == QStringLiteral("@")) return QString::number(value);
  if (fmt.contains(QLatin1Char('%'))) {
    const int dot = fmt.indexOf(QLatin1Char('.'));
    int decimals = 0;
    if (dot >= 0) {
      for (int i = dot + 1; i < fmt.size(); ++i) {
        if (fmt.at(i) == QLatin1Char('0')) ++decimals;
        else break;
      }
    }
    return QString::number(value * 100.0, 'f', decimals) + QStringLiteral("%");
  }
  if (fmt.contains(QStringLiteral("E+")) || fmt.contains(QStringLiteral("E-")))
    return QString::number(value, 'E', 2);
  const int dot = fmt.indexOf(QLatin1Char('.'));
  int decimals = 0;
  if (dot >= 0) {
    for (int i = dot + 1; i < fmt.size(); ++i) {
      if (fmt.at(i) == QLatin1Char('0') || fmt.at(i) == QLatin1Char('#')) ++decimals;
      else break;
    }
  }
  QString out = QString::number(value, 'f', decimals);
  if (fmt.contains(QLatin1Char(',')) && !fmt.contains(QStringLiteral("0.00E"))) {
    const bool negative = out.startsWith(QLatin1Char('-'));
    if (negative) out.remove(0, 1);
    const int dotPos = out.indexOf(QLatin1Char('.'));
    const QString intPart = dotPos < 0 ? out : out.left(dotPos);
    const QString fracPart = dotPos < 0 ? QString() : out.mid(dotPos);
    QString grouped;
    for (int i = 0; i < intPart.size(); ++i) {
      if (i > 0 && (intPart.size() - i) % 3 == 0) grouped += QLatin1Char(',');
      grouped += intPart.at(i);
    }
    out = (negative ? QStringLiteral("-") : QString()) + grouped + fracPart;
  }
  return out;
}

QHash<QString, QString> sheetRels(const ArchiveContents &archive)
{
  return parseRels(archive.entries.value(QStringLiteral("xl/_rels/workbook.xml.rels")),
                   QStringLiteral("xl/workbook.xml"));
}

} // namespace

SpreadsheetData parseXlsx(const QString &path)
{
  SpreadsheetData data;
  const ArchiveContents archive = readZipBounded(path);
  if (archive.entries.isEmpty()) {
    data.error = archive.error.isEmpty() ? QStringLiteral("This spreadsheet is damaged or not a .xlsx file.")
                                         : archive.error;
    return data;
  }
  // Shared strings.
  QStringList sharedStrings;
  if (archive.entries.contains(QStringLiteral("xl/sharedStrings.xml"))) {
    QXmlStreamReader r(archive.entries.value(QStringLiteral("xl/sharedStrings.xml")));
    int depth = 0;
    QString current;
    bool inSi = false;
    bool inT = false;
    while (!r.atEnd()) {
      const auto tok = r.readNext();
      if (tok == QXmlStreamReader::StartElement) {
        if (!deepXmlOk(++depth)) {
          data.error = QStringLiteral("The shared strings XML is nested too deeply.");
          return data;
        }
        if (r.name() == QLatin1String("si")) {
          inSi = true;
          current.clear();
        } else if (r.name() == QLatin1String("t") && inSi) {
          inT = true;
        }
      } else if (tok == QXmlStreamReader::Characters && inT) {
        current += r.text().toString();
      } else if (tok == QXmlStreamReader::EndElement) {
        --depth;
        if (r.name() == QLatin1String("t")) inT = false;
        else if (r.name() == QLatin1String("si")) {
          sharedStrings.append(current);
          inSi = false;
        }
      }
    }
  }
  // Styles.
  QHash<int, QString> numFmts;
  QVector<FontInfo> fonts;
  QVector<QColor> fills;
  QVector<XfStyle> xfs;
  if (archive.entries.contains(QStringLiteral("xl/styles.xml"))) {
    QXmlStreamReader r(archive.entries.value(QStringLiteral("xl/styles.xml")));
    int depth = 0;
    bool inFonts = false, inFills = false, inCellXfs = false, inFont = false, inFill = false;
    bool inXf = false, inPattern = false;
    FontInfo font;
    QColor fillColor;
    XfStyle xf;
    while (!r.atEnd()) {
      const auto tok = r.readNext();
      if (tok == QXmlStreamReader::StartElement) {
        if (!deepXmlOk(++depth)) break;
        const QString name = r.name().toString();
        if (name == QStringLiteral("numFmt")) {
          numFmts.insert(r.attributes().value(QLatin1String("numFmtId")).toInt(),
                         r.attributes().value(QLatin1String("formatCode")).toString());
        } else if (name == QStringLiteral("fonts")) inFonts = true;
        else if (name == QStringLiteral("fills")) inFills = true;
        else if (name == QStringLiteral("cellXfs")) inCellXfs = true;
        else if (name == QStringLiteral("font") && inFonts) {
          inFont = true;
          font = FontInfo{};
        } else if (name == QStringLiteral("fill") && inFills) {
          inFill = true;
          fillColor = QColor();
        } else if (name == QStringLiteral("patternFill") && inFill) {
          inPattern = true;
        } else if (name == QStringLiteral("fgColor") && inPattern) {
          const QString rgb = r.attributes().value(QLatin1String("rgb")).toString();
          if (rgb.size() == 8) fillColor = QColor(QStringLiteral("#") + rgb.mid(2));
        } else if (inFont && name == QStringLiteral("b")) font.bold = true;
        else if (inFont && name == QStringLiteral("i")) font.italic = true;
        else if (inFont && name == QStringLiteral("color")) {
          const QString rgb = r.attributes().value(QLatin1String("rgb")).toString();
          if (rgb.size() == 8) {
            font.hasColor = true;
            font.color = QColor(QStringLiteral("#") + rgb.mid(2));
          }
        } else if (name == QStringLiteral("xf") && inCellXfs) {
          inXf = true;
          xf = XfStyle{};
          xf.numFmtId = r.attributes().value(QLatin1String("numFmtId")).toInt();
          xf.fontId = r.attributes().value(QLatin1String("fontId")).toInt();
          xf.fillId = r.attributes().value(QLatin1String("fillId")).toInt();
        } else if (name == QStringLiteral("alignment") && inXf) {
          xf.align = r.attributes().value(QLatin1String("horizontal")).toString();
        }
      } else if (tok == QXmlStreamReader::EndElement) {
        --depth;
        const QString name = r.name().toString();
        if (name == QStringLiteral("fonts")) inFonts = false;
        else if (name == QStringLiteral("fills")) inFills = false;
        else if (name == QStringLiteral("cellXfs")) inCellXfs = false;
        else if (name == QStringLiteral("font") && inFont) {
          fonts.append(font);
          inFont = false;
        } else if (name == QStringLiteral("patternFill")) inPattern = false;
        else if (name == QStringLiteral("fill") && inFill) {
          fills.append(fillColor);
          inFill = false;
        } else if (name == QStringLiteral("xf") && inXf) {
          xfs.append(xf);
          inXf = false;
        }
      }
    }
  }
  // Workbook sheets + date system.
  struct SheetRef { QString name; QString target; };
  QVector<SheetRef> sheetRefs;
  bool date1904 = false;
  if (archive.entries.contains(QStringLiteral("xl/workbook.xml"))) {
    const QHash<QString, QString> rels = sheetRels(archive);
    QXmlStreamReader r(archive.entries.value(QStringLiteral("xl/workbook.xml")));
    int depth = 0;
    while (!r.atEnd()) {
      const auto tok = r.readNext();
      if (tok == QXmlStreamReader::StartElement) {
        if (!deepXmlOk(++depth)) break;
        if (r.name() == QLatin1String("workbookPr")) {
          const QString v = r.attributes().value(QLatin1String("date1904")).toString();
          date1904 = v == QStringLiteral("1") || v.compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0;
        } else if (r.name() == QLatin1String("sheet")) {
          const QString name = r.attributes().value(QLatin1String("name")).toString();
          const QString rid = attrCI(r.attributes(), QStringLiteral("id"));
          QString target = rels.value(rid);
          if (target.isEmpty()) target = QStringLiteral("xl/worksheets/sheet%1.xml").arg(sheetRefs.size() + 1);
          if (!target.startsWith(QStringLiteral("xl/"))) target = QStringLiteral("xl/") + target;
          sheetRefs.append(SheetRef{name.isEmpty() ? QStringLiteral("Sheet%1").arg(sheetRefs.size() + 1)
                                                   : name,
                                    target});
        }
      } else if (tok == QXmlStreamReader::EndElement) {
        --depth;
      }
    }
  }
  if (sheetRefs.isEmpty()) {
    for (auto it = archive.entries.constBegin(); it != archive.entries.constEnd(); ++it) {
      if (it.key().startsWith(QStringLiteral("xl/worksheets/"))
          && it.key().endsWith(QStringLiteral(".xml"))) {
        sheetRefs.append(SheetRef{QFileInfo(it.key()).completeBaseName(), it.key()});
      }
    }
    std::sort(sheetRefs.begin(), sheetRefs.end(),
              [](const SheetRef &a, const SheetRef &b) { return a.target < b.target; });
  }
  static const QRegularExpression refRe(QStringLiteral("^([A-Za-z]+)([0-9]+)$"));
  const auto parseRef = [](const QString &ref, int *row, int *col) {
    const auto m = refRe.match(ref);
    if (!m.hasMatch()) return false;
    int c = 0;
    for (const QChar ch : m.captured(1).toUpper())
      c = c * 26 + (ch.unicode() - QLatin1Char('A').unicode() + 1);
    *col = c - 1;
    *row = m.captured(2).toInt() - 1;
    return *row >= 0 && *col >= 0;
  };
  constexpr int kMaxRows = 1000000;
  constexpr int kMaxCols = 16384;
  for (const SheetRef &ref : sheetRefs) {
    SheetData sheet;
    sheet.name = ref.name;
    if (!archive.entries.contains(ref.target)) {
      data.sheets.append(sheet);
      continue;
    }
    QXmlStreamReader r(archive.entries.value(ref.target));
    int depth = 0;
    int curRow = -1, curCol = -1;
    qint64 lastKey = -1;
    QString cellType, sAttr;
    QString cellValue, formulaText, inlineText;
    bool inV = false, inF = false, inIs = false, inT = false;
    QHash<int, int> xfToStyle;
    int maxRow = 0, maxCol = 0;
    bool truncated = false;
    while (!r.atEnd()) {
      const auto tok = r.readNext();
      if (tok == QXmlStreamReader::StartElement) {
        if (!deepXmlOk(++depth)) {
          data.error = QStringLiteral("The worksheet XML is nested too deeply to preview.");
          return data;
        }
        const QString name = r.name().toString();
        if (name == QStringLiteral("pane")) {
          const QString state = r.attributes().value(QLatin1String("state")).toString();
          if (state == QStringLiteral("frozen") || state == QStringLiteral("frozenSplit")) {
            sheet.frozenRows = qBound(0, r.attributes().value(QLatin1String("ySplit")).toInt(), 50);
            sheet.frozenCols = qBound(0, r.attributes().value(QLatin1String("xSplit")).toInt(), 50);
          }
        } else if (name == QStringLiteral("col")) {
          const int minCol = r.attributes().value(QLatin1String("min")).toInt();
          const int maxC = qMin(r.attributes().value(QLatin1String("max")).toInt(), minCol + 300);
          const double width = r.attributes().value(QLatin1String("width")).toDouble();
          if (width > 0) {
            const int px = qBound(24, int(width * 7.0 + 5.0), 800);
            for (int c = minCol; c <= maxC; ++c) sheet.colWidths.insert(c - 1, px);
          }
        } else if (name == QStringLiteral("mergeCell")) {
          const QString range = r.attributes().value(QLatin1String("ref")).toString();
          if (!range.isEmpty()) sheet.merges.append(range);
        } else if (name == QStringLiteral("c")) {
          const QString cellRef = r.attributes().value(QLatin1String("r")).toString();
          int rr = curRow < 0 ? 0 : curRow;
          int cc = curCol + 1;
          if (!cellRef.isEmpty() && parseRef(cellRef, &rr, &cc)) {
            // parsed
          }
          if (rr >= kMaxRows || cc >= kMaxCols) {
            truncated = true;
            lastKey = -1;
            continue;
          }
          curRow = rr;
          curCol = cc;
          lastKey = cellKey(rr, cc);
          cellType = r.attributes().value(QLatin1String("t")).toString();
          sAttr = r.attributes().value(QLatin1String("s")).toString();
          cellValue.clear();
          formulaText.clear();
          inlineText.clear();
        } else if (name == QStringLiteral("v") && lastKey >= 0) {
          inV = true;
        } else if (name == QStringLiteral("f") && lastKey >= 0) {
          inF = true;
        } else if (name == QStringLiteral("is") && lastKey >= 0) {
          inIs = true;
        } else if (name == QStringLiteral("t") && inIs) {
          inT = true;
        }
      } else if (tok == QXmlStreamReader::Characters) {
        if (inV) cellValue += r.text().toString();
        else if (inF) formulaText += r.text().toString();
        else if (inT) inlineText += r.text().toString();
      } else if (tok == QXmlStreamReader::EndElement) {
        --depth;
        const QString name = r.name().toString();
        if (name == QStringLiteral("v")) inV = false;
        else if (name == QStringLiteral("f")) inF = false;
        else if (name == QStringLiteral("t")) inT = false;
        else if (name == QStringLiteral("is")) inIs = false;
        else if (name == QStringLiteral("c") && lastKey >= 0) {
          maxRow = qMax(maxRow, curRow + 1);
          maxCol = qMax(maxCol, curCol + 1);
          QString raw;
          if (cellType == QStringLiteral("s")) {
            const int idx = cellValue.toInt();
            raw = (idx >= 0 && idx < sharedStrings.size()) ? sharedStrings.at(idx) : QString();
          } else if (cellType == QStringLiteral("inlineStr")) {
            raw = inlineText;
          } else if (cellType == QStringLiteral("b")) {
            raw = cellValue == QStringLiteral("1") ? QStringLiteral("TRUE") : QStringLiteral("FALSE");
          } else if (cellType == QStringLiteral("str") || cellType == QStringLiteral("e")) {
            raw = cellValue;
          } else {
            raw = cellValue;
          }
          CellStyle style;
          const int xfIndex = sAttr.toInt();
          if (xfIndex >= 0 && xfIndex < xfs.size()) {
            const XfStyle &xf = xfs.at(xfIndex);
            style.numFmt = numFmts.value(xf.numFmtId);
            style.isDate = isBuiltinDateFormat(xf.numFmtId)
                || (!style.numFmt.isEmpty() && isDateFormatCode(style.numFmt));
            if (xf.fontId >= 0 && xf.fontId < fonts.size()) {
              style.bold = fonts.at(xf.fontId).bold;
              style.italic = fonts.at(xf.fontId).italic;
              style.hasColor = fonts.at(xf.fontId).hasColor;
              style.color = fonts.at(xf.fontId).color;
            }
            if (xf.fillId >= 0 && xf.fillId < fills.size() && fills.at(xf.fillId).isValid()) {
              style.hasFill = true;
              style.fill = fills.at(xf.fillId);
            }
            style.align = xf.align;
          }
          QString display = raw;
          if (cellType.isEmpty() || cellType == QStringLiteral("n")) {
            bool ok = false;
            const double number = raw.toDouble(&ok);
            if (ok && !raw.isEmpty()) {
              const int builtinId = (xfIndex >= 0 && xfIndex < xfs.size()) ? xfs.at(xfIndex).numFmtId : 0;
              display = formatNumberValue(number, style.numFmt, builtinId, style.isDate, date1904);
            }
          }
          setCellValue(sheet.values, lastKey, raw, &truncated);
          setCellValue(sheet.displays, lastKey, display, &truncated);
          if (!formulaText.isEmpty()) setCellValue(sheet.formulas, lastKey, formulaText, &truncated);
          int mapped = xfToStyle.value(xfIndex, -1);
          if (mapped < 0) {
            mapped = sheet.styles.size();
            sheet.styles.append(style);
            xfToStyle.insert(xfIndex, mapped);
          }
          sheet.cellStyles.insert(lastKey, mapped);
          lastKey = -1;
        }
      }
    }
    sheet.rowCount = qBound(0, maxRow, kMaxRows);
    sheet.colCount = qBound(0, maxCol, 1024);
    sheet.truncated = truncated;
    data.sheets.append(sheet);
  }
  if (data.sheets.isEmpty()) data.error = QStringLiteral("No readable sheets in this workbook.");
  return data;
}

SpreadsheetData parseCsvFile(const QString &path, bool tsv)
{
  SpreadsheetData data;
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    data.error = QStringLiteral("Could not open the file.");
    return data;
  }
  const QByteArray bytes = file.read(32LL * 1024 * 1024);
  const QString text = QString::fromUtf8(bytes);
  SheetData sheet;
  sheet.name = QFileInfo(path).completeBaseName();
  const QChar delim = tsv ? QLatin1Char('\t') : QLatin1Char(',');
  constexpr int kMaxCols = 1024;
  int row = 0, col = 0;
  QString field;
  bool inQuotes = false;
  bool fieldStarted = false;
  bool truncated = false;
  const auto commitField = [&] {
    if (col < kMaxCols && sheet.values.size() < 2000000) {
      const qint64 key = cellKey(row, col);
      sheet.values.insert(key, field);
      sheet.displays.insert(key, field);
      sheet.colCount = qMax(sheet.colCount, col + 1);
    } else {
      truncated = true;
    }
    field.clear();
    fieldStarted = false;
    ++col;
  };
  const auto commitRow = [&] {
    commitField();
    sheet.rowCount = qMax(sheet.rowCount, row + 1);
    col = 0;
    ++row;
  };
  for (qsizetype i = 0; i < text.size() && row < 200000; ++i) {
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
      commitField();
    } else if (c == QLatin1Char('\n')) {
      commitRow();
    } else if (c != QLatin1Char('\r')) {
      field += c;
      fieldStarted = true;
    }
  }
  if (row > 0 && (fieldStarted || !field.isEmpty() || col > 0)) commitRow();
  else if (row == 0 && !field.isEmpty()) commitRow();
  while (sheet.rowCount > 0) {
    bool empty = true;
    for (int c = 0; c < sheet.colCount; ++c) {
      if (!sheet.displays.value(cellKey(sheet.rowCount - 1, c)).isEmpty()) {
        empty = false;
        break;
      }
    }
    if (!empty) break;
    --sheet.rowCount;
  }
  sheet.truncated = truncated || text.size() >= 32LL * 1024 * 1024;
  data.sheets.append(sheet);
  return data;
}

QJsonDocument parseJsonBounded(const QString &path, qint64 maxBytes, QString *error)
{
  if (error) error->clear();
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    if (error) *error = QStringLiteral("Could not open the file.");
    return {};
  }
  if (file.size() > maxBytes) {
    if (error) *error = QStringLiteral("This JSON file is too large to display as a tree.");
    return {};
  }
  const QByteArray bytes = file.read(maxBytes + 1);
  if (bytes.size() > maxBytes) {
    if (error) *error = QStringLiteral("This JSON file is too large to display as a tree.");
    return {};
  }
  QJsonParseError parseError;
  const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
  if (parseError.error != QJsonParseError::NoError && error)
    *error = QStringLiteral("Invalid JSON: %1 (offset %2)").arg(parseError.errorString()).arg(parseError.offset);
  return doc;
}

} // namespace lazycoder
