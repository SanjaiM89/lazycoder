#include "documents.h"
#include "ziputil.h"

#include <QBuffer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QRegularExpression>
#include <QTextDocument>
#include <QXmlStreamReader>

#include <zlib.h>

#include <algorithm>

namespace lcweb {

namespace {

QString safeName(QString title)
{
  title = title.trimmed();
  if (title.isEmpty()) title = QStringLiteral("document");
  for (QChar &ch : title) {
    if (!ch.isLetterOrNumber() && ch != QLatin1Char('-') && ch != QLatin1Char('_'))
      ch = QLatin1Char('-');
  }
  while (title.startsWith(QLatin1Char('-'))) title.remove(0, 1);
  return title.isEmpty() ? QStringLiteral("document") : title;
}

QString cellText(const QJsonValue &value)
{
  if (value.isArray()) {
    QStringList parts;
    for (const QJsonValue &part : value.toArray()) parts << part.toString();
    return parts.join(QStringLiteral(" "));
  }
  return value.toVariant().toString();
}

QString csvCell(const QString &raw)
{
  QString text = raw;
  if (text.contains(QLatin1Char(',')) || text.contains(QLatin1Char('"'))
      || text.contains(QLatin1Char('\n')))
    text = QLatin1Char('"') + QString(text).replace(QLatin1Char('"'), QStringLiteral("\"\""))
        + QLatin1Char('"');
  return text;
}

QByteArray renderCsv(const QJsonObject &table)
{
  QString out;
  const auto rowLine = [&](const QJsonArray &row) {
    QStringList cells;
    for (const QJsonValue &value : row) cells << csvCell(cellText(value));
    return cells.join(QLatin1Char(',')) + QLatin1Char('\n');
  };
  if (!table.value(QStringLiteral("headers")).toArray().isEmpty())
    out += rowLine(table.value(QStringLiteral("headers")).toArray());
  for (const QJsonValue &row : table.value(QStringLiteral("rows")).toArray())
    out += rowLine(row.toArray());
  return out.toUtf8();
}

QString htmlTable(const QJsonObject &table)
{
  QString html = QStringLiteral("<table border='1' cellspacing='0' cellpadding='5'>");
  QStringList headers;
  for (const QJsonValue &value : table.value(QStringLiteral("headers")).toArray())
    headers << QStringLiteral("<th>%1</th>").arg(cellText(value).toHtmlEscaped());
  if (!headers.isEmpty()) html += QStringLiteral("<tr>%1</tr>").arg(headers.join(QString()));
  for (const QJsonValue &rowValue : table.value(QStringLiteral("rows")).toArray()) {
    QStringList cells;
    for (const QJsonValue &value : rowValue.toArray())
      cells << QStringLiteral("<td>%1</td>").arg(cellText(value).toHtmlEscaped());
    html += QStringLiteral("<tr>%1</tr>").arg(cells.join(QString()));
  }
  html += QStringLiteral("</table>");
  return html;
}

QByteArray renderPdf(const QJsonObject &document)
{
  QBuffer buffer;
  buffer.open(QIODevice::WriteOnly);
  QPdfWriter writer(&buffer);
  writer.setPageSize(QPageSize(QPageSize::A4));
  writer.setResolution(150);
  writer.setTitle(document.value(QStringLiteral("title")).toString());

  QTextDocument doc;
  QString html;
  html += QStringLiteral("<h1>%1</h1>").arg(
      document.value(QStringLiteral("title")).toString(QStringLiteral("Document")).toHtmlEscaped());
  for (const QJsonValue &sectionValue : document.value(QStringLiteral("sections")).toArray()) {
    const QJsonObject section = sectionValue.toObject();
    const QString heading = section.value(QStringLiteral("heading")).toString();
    if (!heading.isEmpty()) html += QStringLiteral("<h2>%1</h2>").arg(heading.toHtmlEscaped());
    QString body = section.value(QStringLiteral("body")).toString().toHtmlEscaped();
    body.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
    html += QStringLiteral("<p>%1</p>").arg(body);
  }
  const QJsonObject table = document.value(QStringLiteral("table")).toObject();
  if (!table.isEmpty()) html += htmlTable(table);
  for (const QJsonValue &sheetValue : document.value(QStringLiteral("sheets")).toArray()) {
    const QJsonObject sheet = sheetValue.toObject();
    html += QStringLiteral("<h2>%1</h2>").arg(sheet.value(QStringLiteral("name")).toString().toHtmlEscaped());
    html += htmlTable(sheet);
  }
  doc.setHtml(html);
  doc.setPageSize(QSizeF(writer.width(), writer.height()));
  doc.print(&writer);
  return buffer.data();
}

QString columnName(int index) // 0 -> A
{
  QString name;
  int n = index;
  do {
    name.prepend(QChar(QLatin1Char('A').unicode() + (n % 26)));
    n = n / 26 - 1;
  } while (n >= 0);
  return name;
}

int columnIndex(const QString &letters)
{
  int value = 0;
  for (const QChar &ch : letters) value = value * 26 + (ch.toUpper().unicode() - 'A' + 1);
  return value - 1;
}

QByteArray sheetXml(const QJsonObject &sheet)
{
  QString xml = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
                               "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
                               "<sheetData>");
  const auto rowXml = [&](int rowIndex, const QJsonArray &row) {
    xml += QStringLiteral("<row r=\"%1\">").arg(rowIndex + 1);
    for (int c = 0; c < row.size(); ++c) {
      const QString text = cellText(row.at(c));
      xml += QStringLiteral("<c r=\"%1%2\" t=\"inlineStr\"><is><t xml:space=\"preserve\">%3</t></is></c>")
                 .arg(columnName(c), QString::number(rowIndex + 1), text.toHtmlEscaped());
    }
    xml += QStringLiteral("</row>");
  };
  const QJsonArray headers = sheet.value(QStringLiteral("headers")).toArray();
  int rowIndex = 0;
  if (!headers.isEmpty()) rowXml(rowIndex++, headers);
  for (const QJsonValue &row : sheet.value(QStringLiteral("rows")).toArray())
    rowXml(rowIndex++, row.toArray());
  xml += QStringLiteral("</sheetData></worksheet>");
  return xml.toUtf8();
}

QJsonArray sheetsOf(const QJsonObject &document)
{
  QJsonArray sheets = document.value(QStringLiteral("sheets")).toArray();
  if (!sheets.isEmpty()) return sheets;
  QJsonObject sheet;
  sheet[QStringLiteral("name")] = QStringLiteral("Sheet1");
  sheet[QStringLiteral("headers")] = document.value(QStringLiteral("table")).toObject()
                                          .value(QStringLiteral("headers")).toArray();
  sheet[QStringLiteral("rows")] = document.value(QStringLiteral("table")).toObject()
                                        .value(QStringLiteral("rows")).toArray();
  return QJsonArray{sheet};
}

QByteArray renderXlsx(const QJsonObject &document)
{
  const QJsonArray sheets = sheetsOf(document);
  QString workbook = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
                                    "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
                                    "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><sheets>");
  QString workbookRels = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
                                        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
  QString contentTypes = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
                                        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                                        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
                                        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
                                        "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>");
  QHash<QString, QByteArray> entries;
  for (int i = 0; i < sheets.size(); ++i) {
    const QJsonObject sheet = sheets.at(i).toObject();
    const int number = i + 1;
    const QString name = sheet.value(QStringLiteral("name")).toString(QStringLiteral("Sheet%1").arg(number))
                             .left(31);
    workbook += QStringLiteral("<sheet name=\"%1\" sheetId=\"%2\" r:id=\"rId%3\"/>")
                    .arg(name.toHtmlEscaped(), QString::number(number), QString::number(number));
    workbookRels += QStringLiteral("<Relationship Id=\"rId%1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet%1.xml\"/>")
                        .arg(number);
    contentTypes += QStringLiteral("<Override PartName=\"/xl/worksheets/sheet%1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>")
                        .arg(number);
    entries[QStringLiteral("xl/worksheets/sheet%1.xml").arg(number)] = sheetXml(sheet);
  }
  workbook += QStringLiteral("</sheets></workbook>");
  contentTypes += QStringLiteral("</Types>");
  workbookRels += QStringLiteral("</Relationships>");
  entries[QStringLiteral("[Content_Types].xml")] = contentTypes.toUtf8();
  entries[QStringLiteral("_rels/.rels")] =
      QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
                     "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                     "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
                     "</Relationships>").toUtf8();
  entries[QStringLiteral("xl/workbook.xml")] = workbook.toUtf8();
  entries[QStringLiteral("xl/_rels/workbook.xml.rels")] = workbookRels.toUtf8();
  return zipStore(entries);
}

QByteArray renderDocx(const QJsonObject &document)
{
  const auto paragraph = [&](const QString &text, const QString &style) {
    return QStringLiteral("<w:p><w:pPr><w:pStyle w:val=\"%1\"/></w:pPr><w:r><w:t xml:space=\"preserve\">%2</w:t></w:r></w:p>")
        .arg(style, text.toHtmlEscaped());
  };
  QString body;
  body += paragraph(document.value(QStringLiteral("title")).toString(QStringLiteral("Document")), QStringLiteral("Title"));
  for (const QJsonValue &sectionValue : document.value(QStringLiteral("sections")).toArray()) {
    const QJsonObject section = sectionValue.toObject();
    if (!section.value(QStringLiteral("heading")).toString().isEmpty())
      body += paragraph(section.value(QStringLiteral("heading")).toString(), QStringLiteral("Heading1"));
    for (const QString &line : section.value(QStringLiteral("body")).toString().split(QLatin1Char('\n')))
      if (!line.trimmed().isEmpty()) body += paragraph(line, QStringLiteral("Normal"));
  }
  const auto tableXml = [&](const QJsonObject &table) {
    QString xml = QStringLiteral("<w:tbl><w:tblPr><w:tblBorders>"
                                 "<w:top w:val=\"single\" w:sz=\"4\"/><w:left w:val=\"single\" w:sz=\"4\"/>"
                                 "<w:bottom w:val=\"single\" w:sz=\"4\"/><w:right w:val=\"single\" w:sz=\"4\"/>"
                                 "<w:insideH w:val=\"single\" w:sz=\"4\"/><w:insideV w:val=\"single\" w:sz=\"4\"/>"
                                 "</w:tblBorders></w:tblPr>");
    const auto rowXml = [&](const QJsonArray &row) {
      xml += QStringLiteral("<w:tr>");
      for (const QJsonValue &cell : row)
        xml += QStringLiteral("<w:tc><w:p><w:r><w:t xml:space=\"preserve\">%1</w:t></w:r></w:p></w:tc>")
                   .arg(cellText(cell).toHtmlEscaped());
      xml += QStringLiteral("</w:tr>");
    };
    if (!table.value(QStringLiteral("headers")).toArray().isEmpty())
      rowXml(table.value(QStringLiteral("headers")).toArray());
    for (const QJsonValue &row : table.value(QStringLiteral("rows")).toArray())
      rowXml(row.toArray());
    xml += QStringLiteral("</w:tbl>");
    return xml;
  };
  const QJsonObject table = document.value(QStringLiteral("table")).toObject();
  if (!table.isEmpty()) body += tableXml(table);
  for (const QJsonValue &sheetValue : document.value(QStringLiteral("sheets")).toArray())
    body += tableXml(sheetValue.toObject());

  const QString documentXml =
      QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
                     "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"><w:body>")
      + body
      + QStringLiteral("<w:sectPr><w:pgSz w:w=\"11906\" w:h=\"16838\"/></w:sectPr></w:body></w:document>");
  const QString styles =
      QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
                     "<w:styles xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
                     "<w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\"><w:name w:val=\"Normal\"/></w:style>"
                     "<w:style w:type=\"paragraph\" w:styleId=\"Title\"><w:name w:val=\"Title\"/><w:basedOn w:val=\"Normal\"/>"
                     "<w:pPr><w:spacing w:after=\"240\"/></w:pPr><w:rPr><w:b/><w:sz w:val=\"36\"/></w:rPr></w:style>"
                     "<w:style w:type=\"paragraph\" w:styleId=\"Heading1\"><w:name w:val=\"heading 1\"/><w:basedOn w:val=\"Normal\"/>"
                     "<w:pPr><w:spacing w:before=\"240\" w:after=\"120\"/></w:pPr><w:rPr><w:b/><w:sz w:val=\"28\"/></w:rPr></w:style>"
                     "</w:styles>");
  QHash<QString, QByteArray> entries;
  entries[QStringLiteral("[Content_Types].xml")] =
      QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
                     "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                     "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
                     "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
                     "<Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/>"
                     "<Override PartName=\"/word/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml\"/>"
                     "</Types>").toUtf8();
  entries[QStringLiteral("_rels/.rels")] =
      QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
                     "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                     "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/>"
                     "</Relationships>").toUtf8();
  entries[QStringLiteral("word/document.xml")] = documentXml.toUtf8();
  entries[QStringLiteral("word/styles.xml")] = styles.toUtf8();
  entries[QStringLiteral("word/_rels/document.xml.rels")] =
      QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
                     "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                     "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
                     "</Relationships>").toUtf8();
  return zipStore(entries);
}

QByteArray renderHtml(const QJsonObject &document)
{
  QString html = QStringLiteral("<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>%1</title>"
                                "<style>body{font-family:system-ui,sans-serif;margin:40px;color:#1a1b1f}"
                                "table{border-collapse:collapse}td,th{border:1px solid #999;padding:6px 10px}</style></head><body>")
                     .arg(document.value(QStringLiteral("title")).toString().toHtmlEscaped());
  html += QStringLiteral("<h1>%1</h1>").arg(document.value(QStringLiteral("title")).toString().toHtmlEscaped());
  for (const QJsonValue &sectionValue : document.value(QStringLiteral("sections")).toArray()) {
    const QJsonObject section = sectionValue.toObject();
    html += QStringLiteral("<h2>%1</h2><p>%2</p>")
                .arg(section.value(QStringLiteral("heading")).toString().toHtmlEscaped(),
                     section.value(QStringLiteral("body")).toString().toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")));
  }
  const QJsonObject table = document.value(QStringLiteral("table")).toObject();
  if (!table.isEmpty()) html += htmlTable(table);
  html += QStringLiteral("</body></html>");
  return html.toUtf8();
}

QString sectionsText(const QJsonObject &document, const QString &headingPrefix)
{
  QString out;
  for (const QJsonValue &sectionValue : document.value(QStringLiteral("sections")).toArray()) {
    const QJsonObject section = sectionValue.toObject();
    out += headingPrefix + section.value(QStringLiteral("heading")).toString() + QStringLiteral("\n\n")
        + section.value(QStringLiteral("body")).toString() + QStringLiteral("\n\n");
  }
  return out;
}

// --- parsing (uploaded file -> editable JSON) -----------------------------------------

struct PackageRels {
  QHash<QString, QString> targets; // relationship id -> target
  QHash<QString, QString> types;   // relationship id -> relationship type
};

QString relsPathFor(const QString &part)
{
  const int slash = part.lastIndexOf(QLatin1Char('/'));
  if (slash < 0) return QStringLiteral("_rels/") + part + QStringLiteral(".rels");
  return part.left(slash + 1) + QStringLiteral("_rels/") + part.mid(slash + 1) + QStringLiteral(".rels");
}

QString resolvePart(const QString &sourcePart, const QString &target)
{
  if (target.startsWith(QLatin1Char('/'))) return target.mid(1);
  QStringList parts = sourcePart.split(QLatin1Char('/'), Qt::SkipEmptyParts);
  if (!parts.isEmpty()) parts.removeLast();
  for (const QString &segment : target.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
    if (segment == QLatin1String(".")) continue;
    if (segment == QLatin1String("..")) { if (!parts.isEmpty()) parts.removeLast(); }
    else parts << segment;
  }
  return parts.join(QLatin1Char('/'));
}

PackageRels readPackageRels(const QHash<QString, QByteArray> &entries, const QString &part)
{
  PackageRels rels;
  const QString path = relsPathFor(part);
  if (!entries.contains(path)) return rels;
  QXmlStreamReader reader(entries.value(path));
  while (!reader.atEnd()) {
    if (reader.readNext() == QXmlStreamReader::StartElement
        && reader.name() == QLatin1String("Relationship")) {
      const QString id = reader.attributes().value(QStringLiteral("Id")).toString();
      const QString target = reader.attributes().value(QStringLiteral("Target")).toString();
      const QString type = reader.attributes().value(QStringLiteral("Type")).toString();
      if (!id.isEmpty() && !target.isEmpty()) {
        rels.targets.insert(id, target);
        rels.types.insert(id, type);
      }
    }
  }
  return rels;
}

QString relTargetForType(const PackageRels &rels, const QString &typeSuffix)
{
  for (auto it = rels.types.constBegin(); it != rels.types.constEnd(); ++it)
    if (it.value().endsWith(typeSuffix)) return rels.targets.value(it.key());
  return QString();
}

QString mediaMime(const QString &path)
{
  const QString lower = path.toLower();
  if (lower.endsWith(QLatin1String(".png"))) return QStringLiteral("image/png");
  if (lower.endsWith(QLatin1String(".jpg")) || lower.endsWith(QLatin1String(".jpeg"))) return QStringLiteral("image/jpeg");
  if (lower.endsWith(QLatin1String(".gif"))) return QStringLiteral("image/gif");
  if (lower.endsWith(QLatin1String(".bmp"))) return QStringLiteral("image/bmp");
  if (lower.endsWith(QLatin1String(".webp"))) return QStringLiteral("image/webp");
  if (lower.endsWith(QLatin1String(".svg"))) return QStringLiteral("image/svg+xml");
  return QString();
}

QString mediaDataUrl(const QHash<QString, QByteArray> &entries, const QString &path)
{
  if (!entries.contains(path)) return QString();
  const QString mime = mediaMime(path);
  if (mime.isEmpty()) return QString();
  const QByteArray bytes = entries.value(path);
  if (bytes.isEmpty() || bytes.size() > 5 * 1024 * 1024) return QString();
  return QStringLiteral("data:%1;base64,%2").arg(mime, QString::fromLatin1(bytes.toBase64()));
}

QJsonArray parseCsvRows(const QString &text)
{
  QJsonArray rows;
  QStringList row;
  QString field;
  bool quoted = false;
  for (int i = 0; i < text.size(); ++i) {
    const QChar ch = text.at(i);
    if (quoted) {
      if (ch == QLatin1Char('"')) {
        if (i + 1 < text.size() && text.at(i + 1) == QLatin1Char('"')) { field += QLatin1Char('"'); ++i; }
        else quoted = false;
      } else field += ch;
    } else if (ch == QLatin1Char('"') && field.isEmpty()) {
      quoted = true;
    } else if (ch == QLatin1Char(',')) {
      row << field; field.clear();
    } else if (ch == QLatin1Char('\n') || ch == QLatin1Char('\r')) {
      if (ch == QLatin1Char('\r') && i + 1 < text.size() && text.at(i + 1) == QLatin1Char('\n')) ++i;
      row << field; field.clear();
      QJsonArray jsonRow;
      for (const QString &cell : row) jsonRow.append(cell);
      rows.append(jsonRow);
      row.clear();
    } else field += ch;
  }
  if (!field.isEmpty() || !row.isEmpty()) {
    row << field;
    QJsonArray jsonRow;
    for (const QString &cell : row) jsonRow.append(cell);
    rows.append(jsonRow);
  }
  return rows;
}

QJsonArray sharedStrings(const QByteArray &xml)
{
  QJsonArray strings;
  QXmlStreamReader reader(xml);
  QString current;
  bool inSi = false;
  while (!reader.atEnd()) {
    const QXmlStreamReader::TokenType token = reader.readNext();
    if (token == QXmlStreamReader::StartElement && reader.name() == QLatin1String("si")) {
      inSi = true; current.clear();
    } else if (token == QXmlStreamReader::EndElement && reader.name() == QLatin1String("si")) {
      strings.append(current); inSi = false;
    } else if (token == QXmlStreamReader::Characters && inSi) {
      current += reader.text().toString();
    }
  }
  return strings;
}

QJsonObject parseXlsxSheet(const QByteArray &xml, const QJsonArray &shared, const QString &name)
{
  // rows: map rowIndex -> map colIndex -> text
  QHash<int, QHash<int, QString>> cells;
  int maxRow = -1;
  int maxCol = -1;
  QXmlStreamReader reader(xml);
  QString cellRef;
  QString cellType;
  QString valueText;
  bool inValue = false;
  bool inText = false;
  while (!reader.atEnd()) {
    const QXmlStreamReader::TokenType token = reader.readNext();
    if (token == QXmlStreamReader::StartElement) {
      if (reader.name() == QLatin1String("c")) {
        cellRef = reader.attributes().value(QStringLiteral("r")).toString();
        cellType = reader.attributes().value(QStringLiteral("t")).toString();
        valueText.clear();
      } else if (reader.name() == QLatin1String("v")) {
        inValue = true;
      } else if (reader.name() == QLatin1String("t")) {
        inText = true;
      }
    } else if (token == QXmlStreamReader::Characters) {
      if (inValue) valueText += reader.text().toString();
      else if (inText) valueText += reader.text().toString();
    } else if (token == QXmlStreamReader::EndElement) {
      if (reader.name() == QLatin1String("v")) inValue = false;
      else if (reader.name() == QLatin1String("t")) inText = false;
      else if (reader.name() == QLatin1String("c") && !cellRef.isEmpty()) {
        QString letters;
        for (const QChar &ch : cellRef) {
          if (ch.isLetter()) letters += ch; else break;
        }
        const QString digits = cellRef.mid(letters.size());
        const int col = columnIndex(letters);
        const int row = digits.toInt() - 1;
        QString text = valueText;
        if (cellType == QLatin1String("s")) {
          const int idx = valueText.toInt();
          if (idx >= 0 && idx < shared.size()) text = shared.at(idx).toString();
        }
        if (row >= 0 && col >= 0) {
          cells[row][col] = text;
          maxRow = qMax(maxRow, row);
          maxCol = qMax(maxCol, col);
        }
        cellRef.clear();
      }
    }
  }
  QJsonArray rows;
  for (int r = 0; r <= maxRow; ++r) {
    QJsonArray row;
    for (int c = 0; c <= maxCol; ++c) row.append(cells.value(r).value(c));
    rows.append(row);
  }
  QJsonObject table;
  if (!rows.isEmpty()) {
    table[QStringLiteral("headers")] = rows.first();
    QJsonArray rest;
    for (int i = 1; i < rows.size(); ++i) rest.append(rows.at(i));
    table[QStringLiteral("rows")] = rest;
  }
  QJsonObject sheet;
  sheet[QStringLiteral("name")] = name;
  sheet[QStringLiteral("headers")] = table.value(QStringLiteral("headers")).toArray();
  sheet[QStringLiteral("rows")] = table.value(QStringLiteral("rows")).toArray();
  return sheet;
}

QJsonObject parseXlsx(const QByteArray &bytes)
{
  QHash<QString, QByteArray> entries;
  QJsonObject result;
  result[QStringLiteral("kind")] = QStringLiteral("xlsx");
  if (!zipRead(bytes, &entries)) {
    result[QStringLiteral("error")] = QStringLiteral("could not read XLSX archive");
    return result;
  }
  const QJsonArray shared = entries.contains(QStringLiteral("xl/sharedStrings.xml"))
      ? sharedStrings(entries.value(QStringLiteral("xl/sharedStrings.xml"))) : QJsonArray();
  // Real sheet names from workbook.xml + its relationships.
  QHash<QString, QString> sheetNamesByPath;
  if (entries.contains(QStringLiteral("xl/workbook.xml"))) {
    const PackageRels workbookRels = readPackageRels(entries, QStringLiteral("xl/workbook.xml"));
    QXmlStreamReader reader(entries.value(QStringLiteral("xl/workbook.xml")));
    while (!reader.atEnd()) {
      if (reader.readNext() == QXmlStreamReader::StartElement
          && reader.name() == QLatin1String("sheet")) {
        const QString name = reader.attributes().value(QStringLiteral("name")).toString();
        QString rid = reader.attributes().value(QStringLiteral("r:id")).toString();
        if (rid.isEmpty()) rid = reader.attributes().value(QStringLiteral("id")).toString();
        const QString target = workbookRels.targets.value(rid);
        if (!name.isEmpty() && !target.isEmpty())
          sheetNamesByPath.insert(resolvePart(QStringLiteral("xl/workbook.xml"), target), name);
      }
    }
  }
  QStringList sheetPaths;
  for (const QString &key : entries.keys())
    if (key.startsWith(QStringLiteral("xl/worksheets/sheet")) && key.endsWith(QStringLiteral(".xml")))
      sheetPaths << key;
  sheetPaths.sort();
  QJsonArray sheets;
  for (int i = 0; i < sheetPaths.size(); ++i) {
    const QString path = sheetPaths.at(i);
    const QString name = sheetNamesByPath.value(path, QStringLiteral("Sheet%1").arg(i + 1));
    sheets.append(parseXlsxSheet(entries.value(path), shared, name));
  }
  result[QStringLiteral("sheets")] = sheets;
  if (!sheets.isEmpty()) {
    result[QStringLiteral("table")] = sheets.first().toObject();
  }
  return result;
}

QString decodePdfString(const QByteArray &raw)
{
  QString out;
  for (int i = 0; i < raw.size(); ++i) {
    const char c = raw.at(i);
    if (c == '\\' && i + 1 < raw.size()) {
      const char next = raw.at(++i);
      switch (next) {
        case 'n': out += QLatin1Char('\n'); break;
        case 'r': out += QLatin1Char('\r'); break;
        case 't': out += QLatin1Char('\t'); break;
        case '(': case ')': case '\\': out += QLatin1Char(next); break;
        default:
          if (next >= '0' && next <= '7') {
            int value = next - '0';
            for (int k = 0; k < 2 && i + 1 < raw.size() && raw.at(i + 1) >= '0' && raw.at(i + 1) <= '7'; ++k)
              value = value * 8 + (raw.at(++i) - '0');
            out += QChar(value);
          } else out += QLatin1Char(next);
      }
    } else {
      out += QChar(uchar(c));
    }
  }
  return out;
}

bool inflateBytes(const QByteArray &data, int windowBits, QByteArray *out)
{
  z_stream stream{};
  stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(data.constData()));
  stream.avail_in = data.size();
  if (inflateInit2(&stream, windowBits) != Z_OK) return false;
  out->resize(qMax(8192, data.size() * 3));
  while (true) {
    if (stream.total_out >= uLong(out->size())) {
      const int used = int(stream.total_out);
      out->resize(out->size() * 2);
      stream.next_out = reinterpret_cast<Bytef *>(out->data() + used);
      stream.avail_out = out->size() - used;
    } else {
      stream.next_out = reinterpret_cast<Bytef *>(out->data() + stream.total_out);
      stream.avail_out = out->size() - stream.total_out;
    }
    const int rc = inflate(&stream, Z_NO_FLUSH);
    if (rc == Z_STREAM_END) {
      out->truncate(int(stream.total_out));
      inflateEnd(&stream);
      return true;
    }
    if (rc == Z_BUF_ERROR) {
      // No progress possible: output full (loop grows) or input exhausted.
      if (stream.avail_in == 0 && stream.avail_out != 0) break;
      if (stream.avail_out == 0) continue;
      break;
    }
    if (rc != Z_OK) break;
  }
  inflateEnd(&stream);
  return false;
}

QString inflatePdfStream(const QByteArray &data)
{
  QByteArray out;
  if (inflateBytes(data, MAX_WBITS, &out) || inflateBytes(data, -MAX_WBITS, &out))
    return QString::fromLatin1(out);
  return QString::fromLatin1(data);
}

QString hexToUtf16(const QString &hex)
{
  QString out;
  for (int i = 0; i + 4 <= hex.size(); i += 4) {
    const ushort unit = hex.mid(i, 4).toUShort(nullptr, 16);
    out += QChar(unit);
  }
  if (out.isEmpty() && hex.size() == 2)
    out += QChar(uchar(hex.toUShort(nullptr, 16)));
  return out;
}

// ToUnicode CMaps (bfchar/bfrange) from every stream: source code -> text.
// QPdfWriter subsets fonts, so content streams hold glyph codes (<0001> Tj)
// that only a CMap can decode.
QHash<quint32, QString> pdfCmapMap(const QByteArray &pdf)
{
  QHash<quint32, QString> map;
  int pos = 0;
  const QByteArray marker = QByteArrayLiteral("stream");
  while (true) {
    int start = pdf.indexOf(marker, pos);
    if (start < 0) break;
    start += marker.size();
    if (start < pdf.size() && pdf.at(start) == '\r') ++start;
    if (start < pdf.size() && pdf.at(start) == '\n') ++start;
    const int end = pdf.indexOf("endstream", start);
    if (end < 0) break;
    pos = end + 9;
    QString content = QString::fromLatin1(pdf.mid(start, end - start));
    if (!content.contains(QStringLiteral("begincmap"))) {
      const QString inflated = inflatePdfStream(pdf.mid(start, end - start));
      if (inflated.contains(QStringLiteral("begincmap"))) content = inflated;
      else continue;
    }
    static const QRegularExpression pairRe(QStringLiteral("<([0-9A-Fa-f]+)>\\s*<([0-9A-Fa-f]+)>"));
    static const QRegularExpression rangeRe(
        QStringLiteral("<([0-9A-Fa-f]+)>\\s*<([0-9A-Fa-f]+)>\\s*(?:<([0-9A-Fa-f]+)>|\\[([^\\]]+)\\])"));
    // bfchar sections: alternating pairs. Parse line by line inside the section.
    const QStringList lines = content.split(QLatin1Char('\n'));
    bool inChar = false;
    bool inRange = false;
    for (const QString &line : lines) {
      if (line.contains(QStringLiteral("beginbfchar"))) { inChar = true; continue; }
      if (line.contains(QStringLiteral("endbfchar"))) { inChar = false; continue; }
      if (line.contains(QStringLiteral("beginbfrange"))) { inRange = true; continue; }
      if (line.contains(QStringLiteral("endbfrange"))) { inRange = false; continue; }
      if (inChar) {
        const QRegularExpressionMatch match = pairRe.match(line);
        if (match.hasMatch())
          map[match.captured(1).toUInt(nullptr, 16)] = hexToUtf16(match.captured(2));
      } else if (inRange) {
        const QRegularExpressionMatch match = rangeRe.match(line);
        if (!match.hasMatch()) continue;
        const quint32 lo = match.captured(1).toUInt(nullptr, 16);
        const quint32 hi = match.captured(2).toUInt(nullptr, 16);
        if (match.captured(4).size()) {
          static const QRegularExpression hexToken(QStringLiteral("<([0-9A-Fa-f]+)>"));
          QRegularExpressionMatchIterator it = hexToken.globalMatch(match.captured(4));
          quint32 code = lo;
          while (it.hasNext() && code <= hi) {
            map[code] = hexToUtf16(it.next().captured(1));
            ++code;
          }
        } else {
          const quint32 base = match.captured(3).toUInt(nullptr, 16);
          for (quint32 code = lo; code <= hi && code - lo < 65536; ++code)
            map[code] = QChar(ushort(base + (code - lo)));
        }
      }
    }
  }
  return map;
}

QString decodePdfHex(const QString &hex, const QHash<quint32, QString> &cmap)
{
  QString out;
  // Try 2-byte codes first (subset fonts), then 4, then 1.
  for (int width : {4, 2, 8}) {
    if (hex.size() % width != 0) continue;
    bool allMapped = true;
    QString decoded;
    for (int i = 0; i < hex.size(); i += width) {
      const quint32 code = hex.mid(i, width).toUInt(nullptr, 16);
      const auto it = cmap.find(code);
      if (it == cmap.constEnd()) { allMapped = false; break; }
      decoded += it.value();
    }
    if (allMapped) { out += decoded; return out; }
  }
  // Fall back to raw codepoints.
  for (int i = 0; i + 4 <= hex.size(); i += 4)
    out += QChar(ushort(hex.mid(i, 4).toUShort(nullptr, 16)));
  return out.isEmpty() ? QString::fromLatin1(QByteArray::fromHex(hex.toLatin1())) : out;
}

QHash<quint32, QString> parseCmapContent(const QString &content)
{
  QHash<quint32, QString> map;
  static const QRegularExpression pairRe(QStringLiteral("<([0-9A-Fa-f]+)>\\s*<([0-9A-Fa-f]+)>"));
  static const QRegularExpression rangeRe(
      QStringLiteral("<([0-9A-Fa-f]+)>\\s*<([0-9A-Fa-f]+)>\\s*(?:<([0-9A-Fa-f]+)>|\\[([^\\]]+)\\])"));
  bool inChar = false;
  bool inRange = false;
  for (const QString &line : content.split(QLatin1Char('\n'))) {
    if (line.contains(QStringLiteral("beginbfchar"))) { inChar = true; continue; }
    if (line.contains(QStringLiteral("endbfchar"))) { inChar = false; continue; }
    if (line.contains(QStringLiteral("beginbfrange"))) { inRange = true; continue; }
    if (line.contains(QStringLiteral("endbfrange"))) { inRange = false; continue; }
    if (inChar) {
      const QRegularExpressionMatch match = pairRe.match(line);
      if (match.hasMatch())
        map[match.captured(1).toUInt(nullptr, 16)] = hexToUtf16(match.captured(2));
    } else if (inRange) {
      const QRegularExpressionMatch match = rangeRe.match(line);
      if (!match.hasMatch()) continue;
      const quint32 lo = match.captured(1).toUInt(nullptr, 16);
      const quint32 hi = match.captured(2).toUInt(nullptr, 16);
      if (match.captured(4).size()) {
        static const QRegularExpression hexToken(QStringLiteral("<([0-9A-Fa-f]+)>"));
        QRegularExpressionMatchIterator it = hexToken.globalMatch(match.captured(4));
        quint32 code = lo;
        while (it.hasNext() && code <= hi) { map[code] = hexToUtf16(it.next().captured(1)); ++code; }
      } else {
        const quint32 base = match.captured(3).toUInt(nullptr, 16);
        for (quint32 code = lo; code <= hi && code - lo < 65536; ++code)
          map[code] = QChar(ushort(base + (code - lo)));
      }
    }
  }
  return map;
}

// Per-font CMaps: resource name (/F11) -> cmap, via "/F11 12 0 R" resource
// entries and each font object's /ToUnicode reference. Subset fonts reuse
// glyph codes, so decoding without the current-font map garbles text.
QHash<QString, QHash<quint32, QString>> pdfFontCmaps(const QByteArray &pdf)
{
  const QString latin = QString::fromLatin1(pdf);
  QHash<int, QString> objectBodies;
  static const QRegularExpression objectRe(
      QStringLiteral("(\\d+)\\s+0\\s+obj(.*?)endobj"), QRegularExpression::DotMatchesEverythingOption);
  QRegularExpressionMatchIterator objects = objectRe.globalMatch(latin);
  while (objects.hasNext()) {
    const QRegularExpressionMatch match = objects.next();
    objectBodies[match.captured(1).toInt()] = match.captured(2);
  }
  const auto streamOfObject = [&](int objectNumber) {
    const QString body = objectBodies.value(objectNumber);
    const int streamAt = body.indexOf(QStringLiteral("stream"));
    if (streamAt < 0) return QString();
    int dataStart = streamAt + 6;
    if (dataStart < body.size() && body.at(dataStart) == QLatin1Char('\r')) ++dataStart;
    if (dataStart < body.size() && body.at(dataStart) == QLatin1Char('\n')) ++dataStart;
    const int streamEnd = body.indexOf(QStringLiteral("endstream"), dataStart);
    if (streamEnd < 0) return QString();
    const QString raw = body.mid(dataStart, streamEnd - dataStart);
    if (raw.contains(QStringLiteral("begincmap"))) return raw;
    return inflatePdfStream(raw.toLatin1());
  };
  QHash<int, QHash<quint32, QString>> cmapByObject;
  for (auto it = objectBodies.constBegin(); it != objectBodies.constEnd(); ++it) {
    const QString content = streamOfObject(it.key());
    if (content.contains(QStringLiteral("begincmap")))
      cmapByObject[it.key()] = parseCmapContent(content);
  }
  QHash<QString, QHash<quint32, QString>> result;
  static const QRegularExpression resourceRe(QStringLiteral("/(F\\w+)\\s+(\\d+)\\s+0\\s+R"));
  static const QRegularExpression toUnicodeRe(QStringLiteral("/ToUnicode\\s+(\\d+)\\s+0\\s+R"));
  QRegularExpressionMatchIterator resources = resourceRe.globalMatch(latin);
  while (resources.hasNext()) {
    const QRegularExpressionMatch match = resources.next();
    const QString fontBody = objectBodies.value(match.captured(2).toInt());
    const QRegularExpressionMatch uni = toUnicodeRe.match(fontBody);
    if (!uni.hasMatch()) continue;
    const QHash<quint32, QString> cmap = cmapByObject.value(uni.captured(1).toInt());
    if (!cmap.isEmpty()) result[match.captured(1)] = cmap;
  }
  return result;
}

QString extractPdfText(const QByteArray &pdf)
{
  const QHash<quint32, QString> globalCmap = pdfCmapMap(pdf);
  const QHash<QString, QHash<quint32, QString>> fontCmaps = pdfFontCmaps(pdf);
  const bool debugPdf = qEnvironmentVariableIsSet("LAZYCODER_DEBUG_PDF");
  if (debugPdf) qWarning("PDFDBG cmap=%d fonts=%d", int(globalCmap.size()), int(fontCmaps.size()));
  QString text;
  int pos = 0;
  const QByteArray marker = QByteArrayLiteral("stream");
  static const QRegularExpression tokenRe(
      QStringLiteral("/(F\\w+)\\s+[\\d.]+\\s+Tf"
                     "|<([0-9A-Fa-f\\s]+)>\\s*(?:Tj|TJ|'|\")"
                     "|\\((?:\\\\.|[^\\\\()])*\\)\\s*(?:Tj|TJ|'|\")"));
  while (true) {
    int start = pdf.indexOf(marker, pos);
    if (start < 0) break;
    start += marker.size();
    if (start < pdf.size() && pdf.at(start) == '\r') ++start;
    if (start < pdf.size() && pdf.at(start) == '\n') ++start;
    const int end = pdf.indexOf("endstream", start);
    if (end < 0) break;
    pos = end + 9;
    const QString content = inflatePdfStream(pdf.mid(start, end - start));
    if (debugPdf) qWarning("PDFDBG stream at=%d len=%d cmap=%d Tj=%d", start, int(content.size()), int(content.contains(QStringLiteral("begincmap"))), int(content.contains(QStringLiteral("Tj"))));
    if (content.contains(QStringLiteral("begincmap"))) continue;
    if (!content.contains(QStringLiteral("Tj")) && !content.contains(QStringLiteral("TJ"))) continue;
    const QStringList segments = content.split(QStringLiteral("BT"));
    for (const QString &segment : segments) {
      QString segmentText;
      QString currentFont;
      QRegularExpressionMatchIterator it = tokenRe.globalMatch(segment);
      while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        const QString token = match.captured(0);
        if (match.captured(1).size()) {
          currentFont = match.captured(1);
        } else if (match.captured(2).size()) {
          const QHash<quint32, QString> &cmap = fontCmaps.contains(currentFont)
              ? fontCmaps.value(currentFont) : globalCmap;
          segmentText += decodePdfHex(match.captured(2).remove(QLatin1Char(' ')), cmap);
        } else if (token.startsWith(QLatin1Char('('))) {
          const int close = token.lastIndexOf(QLatin1Char(')'));
          if (close > 0) segmentText += decodePdfString(token.mid(1, close - 1).toUtf8());
        }
      }
      if (debugPdf) qWarning("PDFDBG seg len=%d font=%s text=%.80s", int(segment.size()), qPrintable(currentFont), qPrintable(segmentText));
      segmentText = segmentText.trimmed();
      if (!segmentText.isEmpty()) {
        if (!text.isEmpty()) text += QLatin1Char('\n');
        text += segmentText;
      }
    }
  }
  return text.trimmed();
}

QString extractDocxText(const QByteArray &bytes)
{
  QHash<QString, QByteArray> entries;
  if (!zipRead(bytes, &entries) || !entries.contains(QStringLiteral("word/document.xml")))
    return QString();
  QXmlStreamReader reader(entries.value(QStringLiteral("word/document.xml")));
  QString text;
  QString current;
  while (!reader.atEnd()) {
    const QXmlStreamReader::TokenType token = reader.readNext();
    if (token == QXmlStreamReader::StartElement && reader.name() == QLatin1String("t")) {
      current += reader.readElementText();
    } else if (token == QXmlStreamReader::EndElement && reader.name() == QLatin1String("p")) {
      if (!current.trimmed().isEmpty()) text += current.trimmed() + QLatin1Char('\n');
      current.clear();
    }
  }
  return text.trimmed();
}

// ---- DOCX: styled paragraphs, runs, tables and pictures ---------------------
QString xmlAttr(const QXmlStreamReader &reader, const QString &name)
{
  const auto attrs = reader.attributes();
  const QString direct = attrs.value(name).toString();
  if (!direct.isEmpty()) return direct;
  for (const QXmlStreamAttribute &attribute : attrs)
    if (attribute.name() == name) return attribute.value().toString();
  return QString();
}

void parseDocxParagraph(QXmlStreamReader &reader, const PackageRels &rels,
                        const QHash<QString, QByteArray> &entries,
                        QJsonArray *blocks, QStringList *textLines)
{
  QJsonArray runs;
  QStringList images;
  QString paragraphText, style, align;
  bool inParagraphProps = false;
  bool inRun = false;
  bool inRunProps = false;
  QString runText, runColor;
  bool runBold = false, runItalic = false, runUnderline = false;
  double runSize = 0;
  while (!reader.atEnd()) {
    const QXmlStreamReader::TokenType token = reader.readNext();
    if (token == QXmlStreamReader::StartElement) {
      const QString name = reader.name().toString();
      if (name == QLatin1String("pPr")) inParagraphProps = true;
      else if (inParagraphProps && name == QLatin1String("pStyle"))
        style = xmlAttr(reader, QStringLiteral("val"));
      else if (inParagraphProps && name == QLatin1String("jc"))
        align = xmlAttr(reader, QStringLiteral("val"));
      else if (inParagraphProps && name == QLatin1String("outlineLvl")) {
        if (style.isEmpty()) style = QStringLiteral("Heading%1").arg(
            xmlAttr(reader, QStringLiteral("val")).toInt() + 1);
      } else if (name == QLatin1String("r")) {
        inRun = true;
        runText.clear(); runColor.clear();
        runBold = runItalic = runUnderline = false; runSize = 0;
      } else if (inRun && name == QLatin1String("rPr")) inRunProps = true;
      else if (inRunProps && inRun && name == QLatin1String("b")) {
        const QString v = xmlAttr(reader, QStringLiteral("val"));
        runBold = v.isEmpty() || v == QLatin1String("1") || v == QLatin1String("true");
      } else if (inRunProps && inRun && name == QLatin1String("i")) {
        const QString v = xmlAttr(reader, QStringLiteral("val"));
        runItalic = v.isEmpty() || v == QLatin1String("1") || v == QLatin1String("true");
      } else if (inRunProps && inRun && name == QLatin1String("u")) {
        const QString v = xmlAttr(reader, QStringLiteral("val"));
        runUnderline = v != QLatin1String("none") && v != QLatin1String("0");
      } else if (inRunProps && inRun && name == QLatin1String("sz")) {
        runSize = xmlAttr(reader, QStringLiteral("val")).toDouble() / 2.0;
      } else if (inRunProps && inRun && name == QLatin1String("color")) {
        runColor = xmlAttr(reader, QStringLiteral("val"));
      } else if (inRun && !inRunProps && name == QLatin1String("t")) {
        const QString text = reader.readElementText();
        runText += text; paragraphText += text;
      } else if (inRun && !inRunProps && name == QLatin1String("br")) {
        runText += QLatin1Char('\n'); paragraphText += QLatin1Char('\n');
      } else if (inRun && !inRunProps && name == QLatin1String("tab")) {
        runText += QLatin1Char('\t'); paragraphText += QLatin1Char('\t');
      } else if (inRun && name == QLatin1String("blip")) {
        const QString embed = xmlAttr(reader, QStringLiteral("embed"));
        if (!embed.isEmpty()) images << embed;
      }
    } else if (token == QXmlStreamReader::EndElement) {
      const QString name = reader.name().toString();
      if (name == QLatin1String("pPr")) inParagraphProps = false;
      else if (name == QLatin1String("rPr")) inRunProps = false;
      else if (name == QLatin1String("r") && inRun) {
        if (!runText.isEmpty()) {
          QJsonObject run{{QStringLiteral("text"), runText}};
          if (runBold) run[QStringLiteral("bold")] = true;
          if (runItalic) run[QStringLiteral("italic")] = true;
          if (runUnderline) run[QStringLiteral("underline")] = true;
          if (runSize > 0) run[QStringLiteral("size")] = runSize;
          if (!runColor.isEmpty()) run[QStringLiteral("color")] = runColor;
          runs.append(run);
        }
        inRun = false;
      } else if (name == QLatin1String("p")) {
        break;
      }
    }
  }
  if (!paragraphText.trimmed().isEmpty() || !runs.isEmpty()) {
    QJsonObject block{{QStringLiteral("type"), QStringLiteral("paragraph")},
                      {QStringLiteral("runs"), runs},
                      {QStringLiteral("text"), paragraphText}};
    if (!style.isEmpty()) block[QStringLiteral("style")] = style;
    if (!align.isEmpty()) block[QStringLiteral("align")] = align;
    blocks->append(block);
    if (!paragraphText.trimmed().isEmpty()) textLines->append(paragraphText.trimmed());
  }
  for (const QString &embed : images) {
    const QString target = rels.targets.value(embed);
    if (target.isEmpty()) continue;
    const QString src = mediaDataUrl(entries, resolvePart(QStringLiteral("word/document.xml"), target));
    if (!src.isEmpty())
      blocks->append(QJsonObject{{QStringLiteral("type"), QStringLiteral("image")},
                                 {QStringLiteral("src"), src}});
  }
}

QJsonObject parseDocxTable(QXmlStreamReader &reader)
{
  QJsonArray rows;
  QJsonArray row;
  QString cellText;
  bool inCell = false;
  bool inParagraphProps = false;
  while (!reader.atEnd()) {
    const QXmlStreamReader::TokenType token = reader.readNext();
    if (token == QXmlStreamReader::StartElement) {
      const QString name = reader.name().toString();
      if (name == QLatin1String("tr")) row = QJsonArray();
      else if (name == QLatin1String("tc")) { cellText.clear(); inCell = true; }
      else if (inCell && name == QLatin1String("pPr")) inParagraphProps = true;
      else if (inCell && !inParagraphProps && name == QLatin1String("t"))
        cellText += reader.readElementText();
      else if (inCell && !inParagraphProps && name == QLatin1String("br")) cellText += QLatin1Char('\n');
      else if (inCell && !inParagraphProps && name == QLatin1String("tab")) cellText += QLatin1Char('\t');
    } else if (token == QXmlStreamReader::EndElement) {
      const QString name = reader.name().toString();
      if (name == QLatin1String("pPr")) inParagraphProps = false;
      else if (name == QLatin1String("p") && inCell) {
        if (!cellText.isEmpty() && !cellText.endsWith(QLatin1Char('\n'))) cellText += QLatin1Char('\n');
      } else if (name == QLatin1String("tc")) {
        row.append(cellText.trimmed());
        cellText.clear(); inCell = false;
      } else if (name == QLatin1String("tr")) {
        if (!row.isEmpty()) rows.append(row);
      } else if (name == QLatin1String("tbl")) {
        break;
      }
    }
  }
  return QJsonObject{{QStringLiteral("type"), QStringLiteral("table")},
                     {QStringLiteral("rows"), rows}};
}

QJsonObject parseDocx(const QByteArray &bytes, const QHash<QString, QByteArray> &entries)
{
  Q_UNUSED(bytes);
  QJsonObject result;
  result[QStringLiteral("kind")] = QStringLiteral("docx");
  const PackageRels rels = readPackageRels(entries, QStringLiteral("word/document.xml"));
  QXmlStreamReader reader(entries.value(QStringLiteral("word/document.xml")));
  QJsonArray blocks;
  QStringList textLines;
  bool inBody = false;
  while (!reader.atEnd()) {
    const QXmlStreamReader::TokenType token = reader.readNext();
    if (token != QXmlStreamReader::StartElement) continue;
    const QString name = reader.name().toString();
    if (name == QLatin1String("body")) inBody = true;
    else if (inBody && name == QLatin1String("p"))
      parseDocxParagraph(reader, rels, entries, &blocks, &textLines);
    else if (inBody && name == QLatin1String("tbl")) {
      const QJsonObject table = parseDocxTable(reader);
      if (!table.value(QStringLiteral("rows")).toArray().isEmpty()) {
        blocks.append(table);
        for (const QJsonValue &row : table.value(QStringLiteral("rows")).toArray())
          for (const QJsonValue &cellValue : row.toArray())
            if (!cellValue.toString().trimmed().isEmpty()) textLines << cellValue.toString().trimmed();
      }
    }
  }
  result[QStringLiteral("blocks")] = blocks;
  result[QStringLiteral("text")] = textLines.join(QLatin1Char('\n')).trimmed();
  return result;
}

// ---- PPTX: slides with positioned text boxes, pictures and tables -----------

QHash<QString, QJsonObject> parsePlaceholderXfrms(const QByteArray &xml)
{
  QHash<QString, QJsonObject> map;
  QXmlStreamReader reader(xml);
  bool inShape = false;
  bool inShapeProps = false;
  QString phIdx, phType;
  QJsonObject xfrm;
  while (!reader.atEnd()) {
    const QXmlStreamReader::TokenType token = reader.readNext();
    if (token == QXmlStreamReader::StartElement) {
      const QString name = reader.name().toString();
      if (name == QLatin1String("sp")) {
        inShape = true; inShapeProps = false; phIdx.clear(); phType.clear(); xfrm = QJsonObject();
      } else if (inShape && name == QLatin1String("ph")) {
        phIdx = reader.attributes().value(QStringLiteral("idx")).toString();
        phType = reader.attributes().value(QStringLiteral("type")).toString();
      } else if (inShape && name == QLatin1String("spPr")) inShapeProps = true;
      else if (inShapeProps && name == QLatin1String("off")) {
        xfrm[QStringLiteral("x")] = reader.attributes().value(QStringLiteral("x")).toLongLong();
        xfrm[QStringLiteral("y")] = reader.attributes().value(QStringLiteral("y")).toLongLong();
      } else if (inShapeProps && name == QLatin1String("ext")) {
        xfrm[QStringLiteral("w")] = reader.attributes().value(QStringLiteral("cx")).toLongLong();
        xfrm[QStringLiteral("h")] = reader.attributes().value(QStringLiteral("cy")).toLongLong();
      }
    } else if (token == QXmlStreamReader::EndElement) {
      const QString name = reader.name().toString();
      if (name == QLatin1String("spPr")) inShapeProps = false;
      else if (name == QLatin1String("sp")) {
        if (inShape && xfrm.contains(QStringLiteral("w"))) {
          if (!phIdx.isEmpty()) map.insert(QStringLiteral("idx:") + phIdx, xfrm);
          if (!phType.isEmpty()) map.insert(QStringLiteral("type:") + phType, xfrm);
        }
        inShape = false;
      }
    }
  }
  return map;
}

void parsePptxTextShape(QXmlStreamReader &reader, const QByteArray &xml,
                        const PackageRels &rels, const QHash<QString, QByteArray> &entries,
                        const QHash<QString, QJsonObject> &layoutPh,
                        const QHash<QString, QJsonObject> &masterPh,
                        long long slideW, long long slideH,
                        QJsonArray *elements, QStringList *textLines)
{
  Q_UNUSED(xml);
  QString phIdx, phType;
  QJsonObject xfrm;
  bool inShapeProps = false;
  bool inTxBody = false;
  bool inParagraph = false;
  bool inRun = false;
  bool inRunProps = false;
  QString align = QStringLiteral("l");
  QJsonArray paragraphs;
  QJsonArray runs;
  QString paragraphText, runText, runColor;
  bool runBold = false, runItalic = false, runUnderline = false;
  double runSize = 0;
  while (!reader.atEnd()) {
    const QXmlStreamReader::TokenType token = reader.readNext();
    if (token == QXmlStreamReader::StartElement) {
      const QString name = reader.name().toString();
      if (name == QLatin1String("ph")) {
        phIdx = reader.attributes().value(QStringLiteral("idx")).toString();
        phType = reader.attributes().value(QStringLiteral("type")).toString();
      } else if (name == QLatin1String("spPr")) inShapeProps = true;
      else if (inShapeProps && name == QLatin1String("off")) {
        xfrm[QStringLiteral("x")] = reader.attributes().value(QStringLiteral("x")).toLongLong();
        xfrm[QStringLiteral("y")] = reader.attributes().value(QStringLiteral("y")).toLongLong();
      } else if (inShapeProps && name == QLatin1String("ext")) {
        xfrm[QStringLiteral("w")] = reader.attributes().value(QStringLiteral("cx")).toLongLong();
        xfrm[QStringLiteral("h")] = reader.attributes().value(QStringLiteral("cy")).toLongLong();
      } else if (name == QLatin1String("txBody")) inTxBody = true;
      else if (inTxBody && name == QLatin1String("p")) {
        inParagraph = true;
        align = QStringLiteral("l"); runs = QJsonArray(); paragraphText.clear();
      } else if (inParagraph && name == QLatin1String("pPr")) {
        const QString value = reader.attributes().value(QStringLiteral("algn")).toString();
        if (!value.isEmpty()) align = value;
      } else if (inParagraph && name == QLatin1String("r")) {
        inRun = true; runText.clear(); runColor.clear();
        runBold = runItalic = runUnderline = false; runSize = 0;
      } else if (inRun && name == QLatin1String("rPr")) {
        inRunProps = true;
        const auto attrs = reader.attributes();
        const QString b = attrs.value(QStringLiteral("b")).toString();
        const QString i = attrs.value(QStringLiteral("i")).toString();
        const QString u = attrs.value(QStringLiteral("u")).toString();
        const QString sz = attrs.value(QStringLiteral("sz")).toString();
        runBold = b == QLatin1String("1") || b == QLatin1String("true");
        runItalic = i == QLatin1String("1") || i == QLatin1String("true");
        runUnderline = !u.isEmpty() && u != QLatin1String("none");
        if (!sz.isEmpty()) runSize = sz.toDouble() / 100.0;
      } else if (inRunProps && name == QLatin1String("srgbClr")) {
        runColor = reader.attributes().value(QStringLiteral("val")).toString();
      } else if (inRun && !inRunProps && name == QLatin1String("t")) {
        const QString text = reader.readElementText();
        runText += text; paragraphText += text;
      } else if (inRun && !inRunProps && name == QLatin1String("br")) {
        runText += QLatin1Char('\n'); paragraphText += QLatin1Char('\n');
      }
    } else if (token == QXmlStreamReader::EndElement) {
      const QString name = reader.name().toString();
      if (name == QLatin1String("spPr")) inShapeProps = false;
      else if (name == QLatin1String("rPr")) inRunProps = false;
      else if (name == QLatin1String("r") && inRun) {
        if (!runText.isEmpty()) {
          QJsonObject run{{QStringLiteral("text"), runText}};
          if (runBold) run[QStringLiteral("bold")] = true;
          if (runItalic) run[QStringLiteral("italic")] = true;
          if (runUnderline) run[QStringLiteral("underline")] = true;
          if (runSize > 0) run[QStringLiteral("size")] = runSize;
          if (!runColor.isEmpty()) run[QStringLiteral("color")] = runColor;
          runs.append(run);
        }
        inRun = false;
      } else if (inTxBody && name == QLatin1String("p") && inParagraph) {
        if (!paragraphText.trimmed().isEmpty() || !runs.isEmpty()) {
          paragraphs.append(QJsonObject{{QStringLiteral("align"), align},
                                        {QStringLiteral("runs"), runs},
                                        {QStringLiteral("text"), paragraphText}});
          if (!paragraphText.trimmed().isEmpty()) textLines->append(paragraphText.trimmed());
        }
        inParagraph = false;
      } else if (name == QLatin1String("txBody")) inTxBody = false;
      else if (name == QLatin1String("sp")) break;
    }
  }
  if (paragraphs.isEmpty()) return;
  if (!xfrm.contains(QStringLiteral("w")) || !xfrm.contains(QStringLiteral("h")) || xfrm.value(QStringLiteral("w")).toInteger() <= 0) {
    QJsonObject inherited;
    if (!phIdx.isEmpty() && layoutPh.contains(QStringLiteral("idx:") + phIdx))
      inherited = layoutPh.value(QStringLiteral("idx:") + phIdx);
    else if (!phType.isEmpty() && layoutPh.contains(QStringLiteral("type:") + phType))
      inherited = layoutPh.value(QStringLiteral("type:") + phType);
    else if (!phIdx.isEmpty() && masterPh.contains(QStringLiteral("idx:") + phIdx))
      inherited = masterPh.value(QStringLiteral("idx:") + phIdx);
    else if (!phType.isEmpty() && masterPh.contains(QStringLiteral("type:") + phType))
      inherited = masterPh.value(QStringLiteral("type:") + phType);
    if (!inherited.isEmpty()) xfrm = inherited;
  }
  if (!xfrm.contains(QStringLiteral("w")) || xfrm.value(QStringLiteral("w")).toInteger() <= 0) {
    xfrm[QStringLiteral("x")] = slideW / 16;
    xfrm[QStringLiteral("y")] = slideH / 16;
    xfrm[QStringLiteral("w")] = slideW * 7 / 8;
    xfrm[QStringLiteral("h")] = slideH * 3 / 4;
  }
  QJsonObject element{{QStringLiteral("type"), QStringLiteral("text")},
                      {QStringLiteral("x"), xfrm.value(QStringLiteral("x"))},
                      {QStringLiteral("y"), xfrm.value(QStringLiteral("y"))},
                      {QStringLiteral("w"), xfrm.value(QStringLiteral("w"))},
                      {QStringLiteral("h"), xfrm.value(QStringLiteral("h"))},
                      {QStringLiteral("paragraphs"), paragraphs}};
  elements->append(element);
  Q_UNUSED(rels);
  Q_UNUSED(entries);
}

void parsePptxPicture(QXmlStreamReader &reader, const QString &slidePath, const PackageRels &rels,
                      const QHash<QString, QByteArray> &entries,
                      QJsonArray *elements)
{
  QJsonObject xfrm;
  QString embed;
  bool inShapeProps = false;
  while (!reader.atEnd()) {
    const QXmlStreamReader::TokenType token = reader.readNext();
    if (token == QXmlStreamReader::StartElement) {
      const QString name = reader.name().toString();
      if (name == QLatin1String("spPr")) inShapeProps = true;
      else if (inShapeProps && name == QLatin1String("off")) {
        xfrm[QStringLiteral("x")] = reader.attributes().value(QStringLiteral("x")).toLongLong();
        xfrm[QStringLiteral("y")] = reader.attributes().value(QStringLiteral("y")).toLongLong();
      } else if (inShapeProps && name == QLatin1String("ext")) {
        xfrm[QStringLiteral("w")] = reader.attributes().value(QStringLiteral("cx")).toLongLong();
        xfrm[QStringLiteral("h")] = reader.attributes().value(QStringLiteral("cy")).toLongLong();
      } else if (name == QLatin1String("blip")) {
        embed = reader.attributes().value(QStringLiteral("r:embed")).toString();
        if (embed.isEmpty()) embed = reader.attributes().value(QStringLiteral("embed")).toString();
      }
    } else if (token == QXmlStreamReader::EndElement) {
      const QString name = reader.name().toString();
      if (name == QLatin1String("spPr")) inShapeProps = false;
      else if (name == QLatin1String("pic")) break;
    }
  }
  const QString target = rels.targets.value(embed);
  if (target.isEmpty() || !xfrm.contains(QStringLiteral("w"))) return;
  const QString src = mediaDataUrl(entries, resolvePart(slidePath, target));
  if (src.isEmpty()) return;
  elements->append(QJsonObject{{QStringLiteral("type"), QStringLiteral("image")},
                               {QStringLiteral("x"), xfrm.value(QStringLiteral("x"))},
                               {QStringLiteral("y"), xfrm.value(QStringLiteral("y"))},
                               {QStringLiteral("w"), xfrm.value(QStringLiteral("w"))},
                               {QStringLiteral("h"), xfrm.value(QStringLiteral("h"))},
                               {QStringLiteral("src"), src}});
}

void parsePptxTable(QXmlStreamReader &reader, QJsonArray *elements)
{
  QJsonObject xfrm;
  QJsonArray rows;
  QJsonArray row;
  QString cellText;
  bool inCell = false;
  while (!reader.atEnd()) {
    const QXmlStreamReader::TokenType token = reader.readNext();
    if (token == QXmlStreamReader::StartElement) {
      const QString name = reader.name().toString();
      if (name == QLatin1String("off")) {
        xfrm[QStringLiteral("x")] = reader.attributes().value(QStringLiteral("x")).toLongLong();
        xfrm[QStringLiteral("y")] = reader.attributes().value(QStringLiteral("y")).toLongLong();
      } else if (name == QLatin1String("ext")) {
        xfrm[QStringLiteral("w")] = reader.attributes().value(QStringLiteral("cx")).toLongLong();
        xfrm[QStringLiteral("h")] = reader.attributes().value(QStringLiteral("cy")).toLongLong();
      } else if (name == QLatin1String("tr")) row = QJsonArray();
      else if (name == QLatin1String("tc")) { cellText.clear(); inCell = true; }
      else if (inCell && name == QLatin1String("t")) cellText += reader.readElementText();
    } else if (token == QXmlStreamReader::EndElement) {
      const QString name = reader.name().toString();
      if (name == QLatin1String("p") && inCell) {
        if (!cellText.isEmpty() && !cellText.endsWith(QLatin1Char('\n'))) cellText += QLatin1Char('\n');
      } else if (name == QLatin1String("tc")) {
        row.append(cellText.trimmed()); cellText.clear(); inCell = false;
      } else if (name == QLatin1String("tr")) {
        if (!row.isEmpty()) rows.append(row);
      } else if (name == QLatin1String("graphicFrame")) {
        break;
      }
    }
  }
  if (rows.isEmpty() || !xfrm.contains(QStringLiteral("w"))) return;
  elements->append(QJsonObject{{QStringLiteral("type"), QStringLiteral("table")},
                               {QStringLiteral("x"), xfrm.value(QStringLiteral("x"))},
                               {QStringLiteral("y"), xfrm.value(QStringLiteral("y"))},
                               {QStringLiteral("w"), xfrm.value(QStringLiteral("w"))},
                               {QStringLiteral("h"), xfrm.value(QStringLiteral("h"))},
                               {QStringLiteral("rows"), rows}});
}

QJsonObject parsePptx(const QByteArray &bytes, const QHash<QString, QByteArray> &entries)
{
  Q_UNUSED(bytes);
  QJsonObject result;
  result[QStringLiteral("kind")] = QStringLiteral("pptx");
  long long slideW = 12192000;
  long long slideH = 6858000;
  QStringList slidePaths;
  const PackageRels presRels = readPackageRels(entries, QStringLiteral("ppt/presentation.xml"));
  if (entries.contains(QStringLiteral("ppt/presentation.xml"))) {
    QXmlStreamReader reader(entries.value(QStringLiteral("ppt/presentation.xml")));
    while (!reader.atEnd()) {
      if (reader.readNext() != QXmlStreamReader::StartElement) continue;
      const QString name = reader.name().toString();
      if (name == QLatin1String("sldSz")) {
        const long long cx = reader.attributes().value(QStringLiteral("cx")).toLongLong();
        const long long cy = reader.attributes().value(QStringLiteral("cy")).toLongLong();
        if (cx > 0 && cy > 0) { slideW = cx; slideH = cy; }
      } else if (name == QLatin1String("sldId")) {
        QString rid = reader.attributes().value(QStringLiteral("r:id")).toString();
        if (rid.isEmpty()) rid = reader.attributes().value(QStringLiteral("id")).toString();
        const QString target = presRels.targets.value(rid);
        if (!target.isEmpty())
          slidePaths << resolvePart(QStringLiteral("ppt/presentation.xml"), target);
      }
    }
  }
  if (slidePaths.isEmpty()) {
    for (const QString &key : entries.keys()) {
      if (key.startsWith(QStringLiteral("ppt/slides/slide")) && key.endsWith(QStringLiteral(".xml"))
          && !key.contains(QStringLiteral("_rels/")))
        slidePaths << key;
    }
    std::sort(slidePaths.begin(), slidePaths.end(), [](const QString &a, const QString &b) {
      return a.mid(QStringLiteral("ppt/slides/slide").size()).toInt()
          < b.mid(QStringLiteral("ppt/slides/slide").size()).toInt();
    });
  }
  QJsonArray slides;
  QStringList allText;
  for (const QString &slidePath : slidePaths) {
    const PackageRels rels = readPackageRels(entries, slidePath);
    // Whiteboard background from the slide layout/master (optional, skipped).
    QHash<QString, QJsonObject> layoutPh;
    QHash<QString, QJsonObject> masterPh;
    const QString layoutTarget = relTargetForType(rels, QStringLiteral("slideLayout"));
    if (!layoutTarget.isEmpty()) {
      const QString layoutPath = resolvePart(slidePath, layoutTarget);
      if (entries.contains(layoutPath)) layoutPh = parsePlaceholderXfrms(entries.value(layoutPath));
      const PackageRels layoutRels = readPackageRels(entries, layoutPath);
      const QString masterTarget = relTargetForType(layoutRels, QStringLiteral("slideMaster"));
      if (!masterTarget.isEmpty()) {
        const QString masterPath = resolvePart(layoutPath, masterTarget);
        if (entries.contains(masterPath)) masterPh = parsePlaceholderXfrms(entries.value(masterPath));
      }
    }
    QJsonArray elements;
    const QByteArray xmlBytes = entries.value(slidePath);
    QXmlStreamReader reader(xmlBytes);
    while (!reader.atEnd()) {
      if (reader.readNext() != QXmlStreamReader::StartElement) continue;
      const QString name = reader.name().toString();
      if (name == QLatin1String("sp"))
        parsePptxTextShape(reader, xmlBytes, rels, entries, layoutPh, masterPh,
                           slideW, slideH, &elements, &allText);
      else if (name == QLatin1String("pic"))
        parsePptxPicture(reader, slidePath, rels, entries, &elements);
      else if (name == QLatin1String("graphicFrame"))
        parsePptxTable(reader, &elements);
    }
    slides.append(QJsonObject{{QStringLiteral("elements"), elements}});
  }
  result[QStringLiteral("slides")] = slides;
  result[QStringLiteral("slideWidth")] = slideW;
  result[QStringLiteral("slideHeight")] = slideH;
  result[QStringLiteral("text")] = allText.join(QLatin1Char('\n')).trimmed();
  return result;
}

} // namespace

bool renderDocument(const QJsonObject &document, QByteArray *bytes, QString *fileName,
                    QString *mimeType, QString *error)
{
  const QString kind = document.value(QStringLiteral("kind")).toString(QStringLiteral("pdf")).toLower();
  const QString base = safeName(document.value(QStringLiteral("title")).toString());
  if (kind == QLatin1String("csv") || kind == QLatin1String("tsv")) {
    QJsonObject source = document.value(QStringLiteral("table")).toObject();
    if (source.isEmpty() && !document.value(QStringLiteral("sheets")).toArray().isEmpty())
      source = document.value(QStringLiteral("sheets")).toArray().first().toObject();
    *fileName = base + QStringLiteral(".csv");
    *mimeType = QStringLiteral("text/csv");
    *bytes = renderCsv(source);
    return true;
  }
  if (kind == QLatin1String("xlsx") || kind == QLatin1String("xls")) {
    *fileName = base + QStringLiteral(".xlsx");
    *mimeType = QStringLiteral("application/vnd.openxmlformats-officedocument.spreadsheetml.sheet");
    *bytes = renderXlsx(document);
    return true;
  }
  if (kind == QLatin1String("docx")) {
    *fileName = base + QStringLiteral(".docx");
    *mimeType = QStringLiteral("application/vnd.openxmlformats-officedocument.wordprocessingml.document");
    *bytes = renderDocx(document);
    return true;
  }
  if (kind == QLatin1String("md") || kind == QLatin1String("markdown")) {
    *fileName = base + QStringLiteral(".md");
    *mimeType = QStringLiteral("text/markdown");
    *bytes = (QStringLiteral("# ") + document.value(QStringLiteral("title")).toString()
              + QStringLiteral("\n\n") + sectionsText(document, QLatin1String("## "))).toUtf8();
    return true;
  }
  if (kind == QLatin1String("txt") || kind == QLatin1String("text")) {
    *fileName = base + QStringLiteral(".txt");
    *mimeType = QStringLiteral("text/plain");
    *bytes = (document.value(QStringLiteral("title")).toString() + QStringLiteral("\n\n")
              + sectionsText(document, QString())).toUtf8();
    return true;
  }
  if (kind == QLatin1String("html") || kind == QLatin1String("htm")) {
    *fileName = base + QStringLiteral(".html");
    *mimeType = QStringLiteral("text/html");
    *bytes = renderHtml(document);
    return true;
  }
  if (kind == QLatin1String("pdf")) {
    *fileName = base + QStringLiteral(".pdf");
    *mimeType = QStringLiteral("application/pdf");
    *bytes = renderPdf(document);
    return true;
  }
  if (error)
    *error = QStringLiteral("unsupported document kind: %1").arg(kind);
  return false;
}

QJsonObject parseDocument(const QByteArray &bytes, const QString &fileName)
{
  QJsonObject result;
  const QString lower = fileName.toLower();
  const QString title = fileName.isEmpty()
      ? QStringLiteral("document")
      : fileName.left(fileName.lastIndexOf(QLatin1Char('.')) > 0
                          ? fileName.lastIndexOf(QLatin1Char('.')) : fileName.size());
  result[QStringLiteral("title")] = title;
  if (lower.endsWith(QStringLiteral(".xlsx")) || lower.endsWith(QStringLiteral(".xls"))
      || lower.endsWith(QStringLiteral(".docx")) || lower.endsWith(QStringLiteral(".doc"))
      || lower.endsWith(QStringLiteral(".pptx")) || lower.endsWith(QStringLiteral(".ppt"))
      || bytes.startsWith("PK\x03\x04")) {
    // Office Open XML files are ZIP archives; tell them apart by their parts.
    QHash<QString, QByteArray> entries;
    if (zipRead(bytes, &entries)) {
      if (entries.contains(QStringLiteral("word/document.xml"))) {
        result = parseDocx(bytes, entries);
        result[QStringLiteral("title")] = title;
        return result;
      }
      if (entries.contains(QStringLiteral("ppt/presentation.xml"))) {
        result = parsePptx(bytes, entries);
        result[QStringLiteral("title")] = title;
        return result;
      }
    }
    if (!lower.endsWith(QStringLiteral(".docx")) && !lower.endsWith(QStringLiteral(".doc"))
        && !lower.endsWith(QStringLiteral(".pptx")) && !lower.endsWith(QStringLiteral(".ppt"))) {
      result = parseXlsx(bytes);
      result[QStringLiteral("title")] = title;
      return result;
    }
    if (lower.endsWith(QStringLiteral(".docx")) || lower.endsWith(QStringLiteral(".doc"))) {
      result[QStringLiteral("kind")] = QStringLiteral("docx");
      result[QStringLiteral("text")] = extractDocxText(bytes);
      return result;
    }
    result[QStringLiteral("kind")] = QStringLiteral("pptx");
    result[QStringLiteral("slides")] = QJsonArray();
    result[QStringLiteral("text")] = QString();
    return result;
  }
  if (lower.endsWith(QStringLiteral(".png")) || lower.endsWith(QStringLiteral(".jpg"))
      || lower.endsWith(QStringLiteral(".jpeg")) || lower.endsWith(QStringLiteral(".webp"))
      || lower.endsWith(QStringLiteral(".gif")) || lower.endsWith(QStringLiteral(".bmp"))) {
    // Image attachment (e.g. a pasted screenshot): keep the bytes, no text.
    result[QStringLiteral("kind")] = QStringLiteral("image");
    result[QStringLiteral("text")] = QString();
    return result;
  }
  if (lower.endsWith(QStringLiteral(".pdf")) || bytes.startsWith("%PDF")) {
    result[QStringLiteral("kind")] = QStringLiteral("pdf");
    result[QStringLiteral("text")] = extractPdfText(bytes);
    return result;
  }
  const QString text = QString::fromUtf8(bytes);
  result[QStringLiteral("text")] = text;
  if (lower.endsWith(QStringLiteral(".csv")) || lower.endsWith(QStringLiteral(".tsv"))) {
    result[QStringLiteral("kind")] = QStringLiteral("csv");
    const QJsonArray rows = parseCsvRows(text);
    QJsonObject table;
    if (!rows.isEmpty()) {
      table[QStringLiteral("headers")] = rows.first();
      QJsonArray rest;
      for (int i = 1; i < rows.size(); ++i) rest.append(rows.at(i));
      table[QStringLiteral("rows")] = rest;
    }
    result[QStringLiteral("table")] = table;
    return result;
  }
  result[QStringLiteral("kind")] = lower.endsWith(QStringLiteral(".md"))
      ? QStringLiteral("md") : QStringLiteral("txt");
  return result;
}

void handleDocuments(const Request &request, Response &response)
{
  const QJsonObject document = QJsonDocument::fromJson(request.body).object();
  if (document.isEmpty() && !request.body.contains('{')) {
    response.begin(400, "application/json");
    response.write(R"({"error":"body must be a JSON document object"})");
    response.end();
    return;
  }
  QByteArray bytes;
  QString fileName;
  QString mimeType;
  QString error;
  if (!renderDocument(document, &bytes, &fileName, &mimeType, &error)) {
    response.begin(400, "application/json");
    response.write(QJsonDocument(QJsonObject{{QStringLiteral("error"), error}}).toJson(QJsonDocument::Compact));
    response.end();
    return;
  }
  response.begin(200, mimeType.toUtf8(), {{
      QStringLiteral("Content-Disposition"),
      QStringLiteral("attachment; filename=\"%1\"").arg(fileName)}});
  response.write(bytes);
  response.end();
}

void handleDocumentParse(const Request &request, Response &response)
{
  const QJsonObject body = QJsonDocument::fromJson(request.body).object();
  const QByteArray bytes = QByteArray::fromBase64(
      body.value(QStringLiteral("dataBase64")).toString().toUtf8());
  const QString name = body.value(QStringLiteral("name")).toString();
  if (bytes.isEmpty()) {
    response.begin(400, "application/json");
    response.write(R"({"error":"dataBase64 is required"})");
    response.end();
    return;
  }
  const QJsonObject parsed = parseDocument(bytes, name);
  response.begin(200, "application/json");
  response.write(QJsonDocument(parsed).toJson(QJsonDocument::Compact));
  response.end();
}

} // namespace lcweb
