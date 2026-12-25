// Shared sample builders for the Part 3/4 file parser and viewer tests.
// Everything is constructed in-process (no external tools or network) so the
// suite stays deterministic on Linux, Windows and macOS.
#pragma once

#include <QBuffer>
#include <QByteArray>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPair>
#include <QString>
#include <QVector>

#include <initializer_list>

namespace filetest {

inline bool writeBytes(const QString &path, const QByteArray &bytes)
{
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  return file.write(bytes) == bytes.size();
}

inline bool writeText(const QString &path, const QString &text)
{
  return writeBytes(path, text.toUtf8());
}

inline quint32 crc32(const QByteArray &data)
{
  quint32 crc = 0xffffffffu;
  for (unsigned char b : data) {
    crc ^= b;
    for (int k = 0; k < 8; ++k)
      crc = (crc >> 1) ^ (0xedb88320u & quint32(-(int(crc & 1u))));
  }
  return ~crc;
}

inline void appendLE16(QByteArray &out, quint16 value)
{
  out.append(char(value & 0xff));
  out.append(char((value >> 8) & 0xff));
}

inline void appendLE32(QByteArray &out, quint32 value)
{
  out.append(char(value & 0xff));
  out.append(char((value >> 8) & 0xff));
  out.append(char((value >> 16) & 0xff));
  out.append(char((value >> 24) & 0xff));
}

inline void appendBE32(QByteArray &out, quint32 value)
{
  out.append(char((value >> 24) & 0xff));
  out.append(char((value >> 16) & 0xff));
  out.append(char((value >> 8) & 0xff));
  out.append(char(value & 0xff));
}

inline void appendPngChunk(QByteArray &out, const char *type, const QByteArray &data)
{
  appendBE32(out, quint32(data.size()));
  const QByteArray typed = QByteArray(type, 4) + data;
  out.append(typed);
  appendBE32(out, crc32(typed));
}

inline QByteArray makePngBytes(int width, int height, const QColor &color)
{
  QImage image(width, height, QImage::Format_ARGB32);
  image.fill(color);
  QByteArray bytes;
  QBuffer buffer(&bytes);
  buffer.open(QIODevice::WriteOnly);
  image.save(&buffer, "PNG");
  return bytes;
}

// Valid PNG header declaring huge dimensions with no real pixel data. Readers
// inspect the IHDR dimensions before decoding; this exercises the pixel cap
// without allocating a huge image.
inline QByteArray hugePngHeader(int width = 10000, int height = 10000)
{
  QByteArray out("\x89PNG\r\n\x1a\n", 8);
  QByteArray ihdr;
  appendBE32(ihdr, quint32(width));
  appendBE32(ihdr, quint32(height));
  ihdr.append(char(8)); // bit depth
  ihdr.append(char(2)); // truecolour
  ihdr.append(char(0)); // compression
  ihdr.append(char(0)); // filter
  ihdr.append(char(0)); // interlace
  appendPngChunk(out, "IHDR", ihdr);
  appendPngChunk(out, "IDAT", QByteArray());
  appendPngChunk(out, "IEND", QByteArray());
  return out;
}

// Minimal stored (uncompressed) ZIP writer sufficient for OOXML fixtures and
// archive-security tests.
inline QByteArray makeZipStored(const QVector<QPair<QString, QByteArray>> &entries)
{
  QByteArray out;
  QVector<quint32> offsets;
  QVector<QByteArray> names;
  for (const auto &entry : entries) {
    const QByteArray name = entry.first.toUtf8();
    const QByteArray &data = entry.second;
    offsets.append(quint32(out.size()));
    names.append(name);
    appendLE32(out, 0x04034b50u);
    appendLE16(out, 20);
    appendLE16(out, 0);
    appendLE16(out, 0); // stored
    appendLE16(out, 0);
    appendLE16(out, 0);
    appendLE32(out, 0);
    appendLE32(out, quint32(data.size()));
    appendLE32(out, quint32(data.size()));
    appendLE16(out, quint16(name.size()));
    appendLE16(out, 0);
    out.append(name);
    out.append(data);
  }
  const quint32 cdOffset = quint32(out.size());
  for (int i = 0; i < entries.size(); ++i) {
    const QByteArray &name = names.at(i);
    const QByteArray &data = entries.at(i).second;
    appendLE32(out, 0x02014b50u);
    appendLE16(out, 20);
    appendLE16(out, 20);
    appendLE16(out, 0);
    appendLE16(out, 0);
    appendLE16(out, 0);
    appendLE16(out, 0);
    appendLE32(out, 0);
    appendLE32(out, quint32(data.size()));
    appendLE32(out, quint32(data.size()));
    appendLE16(out, quint16(name.size()));
    appendLE16(out, 0);
    appendLE16(out, 0);
    appendLE16(out, 0);
    appendLE16(out, 0);
    appendLE32(out, 0);
    appendLE32(out, offsets.at(i));
    out.append(name);
  }
  const quint32 cdSize = quint32(out.size()) - cdOffset;
  appendLE32(out, 0x06054b50u);
  appendLE16(out, 0);
  appendLE16(out, 0);
  appendLE16(out, quint16(entries.size()));
  appendLE16(out, quint16(entries.size()));
  appendLE32(out, cdSize);
  appendLE32(out, cdOffset);
  appendLE16(out, 0);
  return out;
}

inline QString docxBodyXml(bool deep = false)
{
  if (deep) {
    QString xml = QStringLiteral(
        "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
        "<w:body>");
    for (int i = 0; i < 140; ++i) xml += QStringLiteral("<w:p>");
    xml += QStringLiteral("<w:r><w:t>deep</w:t></w:r>");
    for (int i = 0; i < 140; ++i) xml += QStringLiteral("</w:p>");
    xml += QStringLiteral("</w:body></w:document>");
    return xml;
  }
  return QStringLiteral(
      "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" "
      "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" "
      "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\">"
      "<w:body>"
      "<w:p><w:pPr><w:pStyle w:val=\"Heading1\"/></w:pPr>"
      "<w:r><w:t>Title Text</w:t></w:r></w:p>"
      "<w:p><w:r><w:rPr><w:b/></w:rPr><w:t>Bold</w:t></w:r>"
      "<w:r><w:t> plain</w:t></w:r></w:p>"
      "<w:p><w:pPr><w:numPr/></w:pPr><w:r><w:t>Item one</w:t></w:r></w:p>"
      "<w:tbl><w:tr><w:tc><w:p><w:r><w:t>Cell A</w:t></w:r></w:p></w:tc></w:tr></w:tbl>"
      "<w:p><w:hyperlink r:id=\"rIdExternal\"><w:r><w:t>Outside</w:t></w:r></w:hyperlink></w:p>"
      "<w:p><w:r><w:drawing><a:blip r:embed=\"rIdImage\"/></w:drawing></w:r></w:p>"
      "</w:body></w:document>");
}

inline QByteArray makeDocx(bool deep = false)
{
  QByteArray rels = QStringLiteral(
      "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
      "<Relationship Id=\"rIdExternal\" Type=\"hyperlink\" Target=\"https://example.com/x\"/>"
      "<Relationship Id=\"rIdImage\" Type=\"image\" Target=\"media/image1.png\"/>"
      "</Relationships>").toUtf8();
  return makeZipStored({
      {QStringLiteral("word/document.xml"), docxBodyXml(deep).toUtf8()},
      {QStringLiteral("word/_rels/document.xml.rels"), rels},
      {QStringLiteral("word/media/image1.png"), makePngBytes(32, 24, Qt::red)},
  });
}

inline QByteArray makePptx(bool deepSlide = false, bool hugeImage = false)
{
  const QByteArray image = hugeImage ? hugePngHeader() : makePngBytes(40, 30, Qt::blue);
  const QString slide = deepSlide
      ? QStringLiteral(
            "<p:sld xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\" "
            "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" "
            "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
            "<p:cSld><p:spTree>") + QStringLiteral("<p:sp>").repeated(140)
            + QStringLiteral("</p:sp>").repeated(140)
            + QStringLiteral("</p:spTree></p:cSld></p:sld>")
      : QStringLiteral(
            "<p:sld xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\" "
            "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" "
            "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
            "<p:cSld><p:spTree>"
            "<p:sp><p:spPr><a:xfrm><a:off x=\"100\" y=\"200\"/>"
            "<a:ext cx=\"3000000\" cy=\"1000000\"/></a:xfrm></p:spPr>"
            "<p:txBody><a:p><a:r><a:t>Hello slide</a:t></a:r></a:p>"
            "<a:p><a:r><a:t>Second line</a:t></a:r></a:p></p:txBody></p:sp>"
            "<p:pic><p:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/>"
            "<a:ext cx=\"914400\" cy=\"914400\"/></a:xfrm></p:spPr>"
            "<p:blipFill><a:blip r:embed=\"rIdImage\"/></p:blipFill></p:pic>"
            "</p:spTree></p:cSld></p:sld>");
  const QByteArray slideRels = QStringLiteral(
      "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
      "<Relationship Id=\"rIdNotes\" Type=\"notesSlide\" Target=\"../notesSlides/notesSlide1.xml\"/>"
      "<Relationship Id=\"rIdImage\" Type=\"image\" Target=\"../media/image1.png\"/>"
      "</Relationships>").toUtf8();
  const QByteArray notes = QStringLiteral(
      "<p:notes xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\" "
      "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\">"
      "<p:cSld><p:spTree><p:sp><p:txBody>"
      "<a:p><a:r><a:t>Speaker notes text</a:t></a:r></a:p>"
      "</p:txBody></p:sp></p:spTree></p:cSld></p:notes>").toUtf8();
  const QByteArray presentation = QStringLiteral(
      "<p:presentation xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\">"
      "<p:sldSz cx=\"9144000\" cy=\"6858000\"/></p:presentation>").toUtf8();
  return makeZipStored({
      {QStringLiteral("ppt/presentation.xml"), presentation},
      {QStringLiteral("ppt/slides/slide1.xml"), slide.toUtf8()},
      {QStringLiteral("ppt/slides/_rels/slide1.xml.rels"), slideRels},
      {QStringLiteral("ppt/notesSlides/notesSlide1.xml"), notes},
      {QStringLiteral("ppt/media/image1.png"), image},
  });
}

inline QByteArray makeXlsx(bool deepSheet = false)
{
  if (deepSheet) {
    QString xml = QStringLiteral("<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetData>");
    for (int i = 0; i < 140; ++i) xml += QStringLiteral("<row>");
    for (int i = 0; i < 140; ++i) xml += QStringLiteral("</row>");
    xml += QStringLiteral("</sheetData></worksheet>");
    return makeZipStored({
        {QStringLiteral("xl/worksheets/sheet1.xml"), xml.toUtf8()},
    });
  }
  const QByteArray workbook = QStringLiteral(
      "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
      "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
      "<workbookPr date1904=\"0\"/><sheets>"
      "<sheet name=\"Data\" sheetId=\"1\" r:id=\"rIdSheet\"/>"
      "</sheets></workbook>").toUtf8();
  const QByteArray workbookRels = QStringLiteral(
      "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
      "<Relationship Id=\"rIdSheet\" Type=\"worksheet\" Target=\"worksheets/sheet1.xml\"/>"
      "</Relationships>").toUtf8();
  const QByteArray sharedStrings = QStringLiteral(
      "<sst xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
      "<si><t>Hello</t></si><si><t>World</t></si></sst>").toUtf8();
  const QByteArray styles = QStringLiteral(
      "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
      "<numFmts count=\"1\"><numFmt numFmtId=\"164\" formatCode=\"yyyy-mm-dd\"/></numFmts>"
      "<fonts count=\"2\"><font/><font><b/><color rgb=\"FFFF0000\"/></font></fonts>"
      "<fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill>"
      "<fill><patternFill patternType=\"solid\"><fgColor rgb=\"FF00FF00\"/></patternFill></fill>"
      "</fills>"
      "<cellXfs count=\"2\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\"/>"
      "<xf numFmtId=\"164\" fontId=\"1\" fillId=\"1\">"
      "<alignment horizontal=\"center\"/></xf></cellXfs>"
      "</styleSheet>").toUtf8();
  const QByteArray sheet = QStringLiteral(
      "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
      "<sheetViews><sheetView workbookViewId=\"0\">"
      "<pane xSplit=\"1\" ySplit=\"2\" state=\"frozen\"/></sheetView></sheetViews>"
      "<cols><col min=\"1\" max=\"2\" width=\"20\"/></cols>"
      "<sheetData>"
      "<row r=\"1\"><c r=\"A1\" t=\"s\"><v>0</v></c><c r=\"B1\"><v>2</v></c>"
      "<c r=\"C1\" s=\"1\"><v>45123</v></c></row>"
      "<row r=\"2\"><c r=\"A2\"><f>SUM(B1:B2)</f><v>5</v></c>"
      "<c r=\"B2\" t=\"b\"><v>1</v></c></row>"
      "<row r=\"3\"><c r=\"A3\" t=\"inlineStr\"><is><t>Inline</t></is></c></row>"
      "</sheetData>"
      "<mergeCells count=\"1\"><mergeCell ref=\"A1:A2\"/></mergeCells>"
      "</worksheet>").toUtf8();
  return makeZipStored({
      {QStringLiteral("xl/workbook.xml"), workbook},
      {QStringLiteral("xl/_rels/workbook.xml.rels"), workbookRels},
      {QStringLiteral("xl/sharedStrings.xml"), sharedStrings},
      {QStringLiteral("xl/styles.xml"), styles},
      {QStringLiteral("xl/worksheets/sheet1.xml"), sheet},
  });
}

inline QByteArray minimalPdf()
{
  QByteArray out("%PDF-1.4\n");
  QVector<int> offsets;
  auto addObj = [&](const QByteArray &body) {
    offsets.append(out.size());
    out += QByteArray::number(offsets.size()) + " 0 obj\n" + body + "\nendobj\n";
  };
  addObj("<< /Type /Catalog /Pages 2 0 R >>");
  addObj("<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
  addObj("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] "
         "/Resources << /Font << /F1 5 0 R >> >> /Contents 4 0 R >>");
  const QByteArray content("BT /F1 12 Tf 20 100 Td (Hello PDF) Tj ET");
  addObj("<< /Length " + QByteArray::number(content.size()) + " >>\nstream\n" + content
         + "\nendstream");
  addObj("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
  const int xref = out.size();
  out += "xref\n0 " + QByteArray::number(offsets.size() + 1) + "\n";
  out += "0000000000 65535 f \n";
  for (int off : offsets)
    out += QByteArray::number(off).rightJustified(10, '0') + " 00000 n \n";
  out += "trailer\n<< /Size " + QByteArray::number(offsets.size() + 1)
      + " /Root 1 0 R >>\nstartxref\n" + QByteArray::number(xref) + "\n%%EOF\n";
  return out;
}

inline QByteArray passwordPdfPlaceholder()
{
  // Carries an /Encrypt marker near the end (the viewer scans head and tail)
  // so the password-protected path is exercised without a real encryption
  // handler.
  QByteArray out("%PDF-1.4\n1 0 obj\n<< /Type /Catalog >>\nendobj\n");
  out += QByteArray(128, ' ');
  out += "trailer\n<< /Size 2 /Encrypt << /Filter /Standard /V 1 /R 2 >> >>\n%%EOF\n";
  return out;
}

inline QByteArray makeCsv()
{
  return QByteArray("name,note,value\n\"Ada, Lovelace\",\"line1\nline2\",10\n");
}

} // namespace filetest
